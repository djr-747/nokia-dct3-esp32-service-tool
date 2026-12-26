// Serial endpoint for tools that expect a raw Nokia service cable.
#include "app.hpp"
#include "service.hpp"
#include "power.hpp"
#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#ifdef _WIN32
#include "com_port.hpp"
#else
#include <fcntl.h>
#include <poll.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>
#endif

namespace dct3 {
namespace {
#ifdef _WIN32
struct Endpoint {
  ComPort port;
  std::string name;

  explicit Endpoint(const Options& o) : port(pathText(o.tty)), name(pathText(o.tty)) {
    const bool mbus = o.bus == "mbus";
    // Read what is available without blocking polls of the handset UART.
    port.configure(mbus ? 9600 : 115200, mbus, {MAXDWORD, 0, 0, 0, 1500}, true);
  }
  size_t receive(std::span<uint8_t> buffer) const {
    DWORD n = 0;
    require(ReadFile(port.get(), buffer.data(), DWORD(buffer.size()), &n, nullptr),
            "Cannot read from serial client");
    return n;
  }
  void send(View bytes) const {
    if (bytes.empty()) return;
    DWORD n = 0;
    require(WriteFile(port.get(), bytes.data(), DWORD(bytes.size()), &n, nullptr) &&
                n == bytes.size(), "Cannot write to serial client");
  }
};
#else
constexpr int flags = O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC;
void checked(int result, const std::string& action) {
  if (result < 0) throw Error(action + ": " + std::strerror(errno));
}

struct Terminal {
  int fd = -1;
  termios original{};
  bool restore = false;
  Terminal() = default;
  Terminal(const Terminal&) = delete;
  Terminal& operator=(const Terminal&) = delete;
  ~Terminal() {
    if (restore) tcsetattr(fd, TCSANOW, &original);
    if (fd >= 0) close(fd);
  }
  void raw(speed_t speed) {
    checked(tcgetattr(fd, &original), "Read terminal settings");
    auto config = original;
    cfmakeraw(&config);
    config.c_cflag &= ~(CSTOPB | CRTSCTS);
    config.c_cflag |= CLOCAL | CREAD;
    checked(cfsetspeed(&config, speed), "Set terminal baud rate");
    checked(tcsetattr(fd, TCSANOW, &config), "Set raw terminal mode");
    restore = true;
  }
  void send(View data) const {
    while (!data.empty()) {
      auto n = ::write(fd, data.data(), data.size());
      if (n < 0 && errno == EINTR) continue;
      if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
        pollfd out{fd, POLLOUT, 0};
        int ready = poll(&out, 1, 1500);
        if (ready < 0 && errno == EINTR) continue;
        require(ready > 0 && (out.revents & POLLOUT), "Serial client stopped reading");
        continue;
      }
      require(n > 0, "Cannot write to serial client");
      data = data.subspan(size_t(n));
    }
  }
};

// Never replace an existing Wine COM mapping, even a dangling symlink.
// Leave the entry alone if somebody changes it while the bridge runs.
struct Mapping {
  fs::path path;
  struct stat created{};
  void make(const fs::path& name, const char* slave) {
    if (name.empty()) return;
    path = name;
    checked(symlink(slave, name.c_str()), "Create link " + pathText(name));
    checked(lstat(name.c_str(), &created), "Check new terminal link");
  }
  ~Mapping() {
    struct stat current{};
    if (!path.empty() && lstat(path.c_str(), &current) == 0 && S_ISLNK(current.st_mode) &&
        current.st_dev == created.st_dev && current.st_ino == created.st_ino)
      unlink(path.c_str());
  }
};
struct Endpoint {
  Terminal peer, hold;
  Mapping mapping;
  std::string name;

  explicit Endpoint(const Options& o) {
    const auto speed = o.bus == "mbus" ? B9600 : B115200;
    if (o.tty.empty()) {
      peer.fd = posix_openpt(flags);
      checked(peer.fd, "Open PTY");
      checked(grantpt(peer.fd), "Grant PTY");
      checked(unlockpt(peer.fd), "Unlock PTY");
      char slave[128];
      require(ptsname_r(peer.fd, slave, sizeof slave) == 0, "Cannot resolve PTY name");
      // Hold the slave open across COM close/reopen and before the first client.
      hold.fd = open(slave, flags);
      checked(hold.fd, "Open PTY slave");
      hold.raw(speed);
      name = slave;
      mapping.make(o.portLink, slave);
    } else {
      require(fs::is_character_file(o.tty) && !fs::equivalent(o.tty, o.request.port),
              "Choose the bridge end of a separate serial pair");
      peer.fd = open(o.tty.c_str(), flags);
      checked(peer.fd, "Open bridge terminal");
      checked(flock(peer.fd, LOCK_EX | LOCK_NB), "Lock bridge terminal");
      peer.raw(speed);
      name = pathText(o.tty);
    }
  }
  size_t receive(std::span<uint8_t> buffer) const {
    auto n = ::read(peer.fd, buffer.data(), buffer.size());
    if (n < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) return 0;
    checked(int(n), "Read serial client");
    return size_t(n);
  }
  void send(View bytes) const { peer.send(bytes); }
};
#endif

struct Trace {
  FILE* file = nullptr;
  Trace() = default;
  Trace(const Trace&) = delete;
  Trace& operator=(const Trace&) = delete;
  ~Trace() {
    if (file) fclose(file);
  }
  void open(const char* path) {
    if (!path || !*path) return;
    file = fopen(path, "w");
    require(file != nullptr, std::string("Open bridge trace ") + path + ": " +
                                    std::strerror(errno));
  }
  void tx(View data) {
    if (!file) return;
    for (uint8_t byte : data)
      fprintf(file, "[mbus-bridge]   ->phone 0x%02X\n", byte);
    fflush(file);
  }
  void rx(View data) {
    if (!file) return;
    for (uint8_t byte : data)
      fprintf(file, "[mbus-bridge] tool<-phone 0x%02X\n", byte);
    fflush(file);
  }
};
}  // namespace

void passthrough(const Options& o, const Observer& obs, const BridgeUpdate& update) {
  const bool mbus = o.bus == "mbus";
  const bool dsp = o.bus == "5510-dsp";
  require(mbus || dsp || o.bus == "fbus", "Choose a passthrough mode");
  require(!o.request.port.empty() && !emulatorPort(o.request.port), "Choose the ESP32 port");
  require(o.echo == "wire" || (mbus && (o.echo == "local" || o.echo == "off")),
          "Echo is an MBUS option");
  const auto station = resolvePort(o.request.port);
#ifdef _WIN32
  require(!o.tty.empty() && o.portLink.empty() && lower(station) != lower(pathText(o.tty)),
          "Use one end of a separate COM port pair for the bridge");
#else
  require(o.tty.empty() || o.portLink.empty(), "Choose a link or a serial pair");
  std::error_code error;
  require(o.tty.empty() || !fs::equivalent(fromText(station), o.tty, error),
          "Use a separate serial port for the passthrough client");
#endif
  if (obs.stopping()) return;
  Endpoint peer(o);
  Trace trace;
  trace.open(std::getenv("DCT3_BRIDGE_TRACE"));
  auto port = openPort(station);
  if (obs.stopping()) return;
  const auto bus = mbus ? ServiceBus::Mbus : (dsp ? ServiceBus::Dsp5510 : ServiceBus::Fbus);
  obs.say(dsp ? "Power the 5510 DSP separately. The charger relay stays off."
              : bridgePowerHint(o.request.power));
  BridgeServiceLink phone(*port, bus, o.request.power);
  BridgeStatus status{peer.name};
  const auto mode = mbus ? "MBUS 9600 8O1  echo " + o.echo
                         : (dsp ? "5510 music DSP 115200 8N1 (TX/RX swapped)" : "FBUS 115200 8N1");
  obs.say(mode + "  " + peer.name + (o.portLink.empty() ? "" : "  " + pathText(o.portLink)));
  if (update) update(status);
  else obs.say("Service cable ready. Ctrl+C closes the bus.");
  using Clock = std::chrono::steady_clock;
  auto nextUpdate = Clock::now();
  bool changed = false;
  auto exchange = [&](View tx) {
    trace.tx(tx);
    if (o.echo == "local") peer.send(tx);
    // Poll even when the client is quiet. Never pass serial data to the
    // station command parser except as encoded bytes in a bus transaction.
    const auto response = phone.transfer(tx, 4);
    View received(response);
    const bool echoed = mbus && !tx.empty() && received.size() >= tx.size() &&
                        std::equal(tx.begin(), tx.end(), received.begin());
    if (mbus && o.echo != "wire" && echoed) received = received.subspan(tx.size());
    // Log only the handset-facing side of a single-wire echo so the trace
    // contains the same tool/phone frames as the emulator MBUSLOG format.
    trace.rx(echoed ? View(response).subspan(tx.size()) : View(response));
    peer.send(received);
    status.sent += tx.size();
    status.received += received.size();
    changed |= !tx.empty() || !received.empty();
  };
  while (!obs.stopping()) {
    uint8_t data[256];
    View tx(data, peer.receive(data));
    // A PTY or virtual COM port can deliver the six-byte ACK and the next
    // MBUS request in a single read. Give the phone the same turnaround as
    // two separate sends. Never synthesize bytes or wait for a partial frame.
    if (mbus && tx.size() > 6 && tx[3] == 0x7f && tx[6] == 0x1f &&
        parseMbusFrame(tx.first(6))) {
      exchange(tx.first(6));
      tx = tx.subspan(6);
    }
    exchange(tx);
    if (update && changed && Clock::now() >= nextUpdate) {
      update(status);
      changed = false;
      nextUpdate = Clock::now() + std::chrono::milliseconds(150);
    }
  }
  phone.close();
  obs.say(usesRelay(o.request.power)
              ? std::string("Passthrough stopped. ") + relayReleased(o.request.power)
              : "Passthrough stopped. Switch off the phone before a flash operation.");
  if (update && changed) update(status);
}
}  // namespace dct3
