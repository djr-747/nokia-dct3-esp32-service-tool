// Linux serial endpoint for tools that expect a raw Nokia service cable.
#include "app.hpp"
#include "service.hpp"
#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>

namespace dct3 {
namespace {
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

void passthrough(const Options& o, const Observer& obs) {
  const bool mbus = o.bus == "mbus";
  const auto speed = mbus ? B9600 : B115200;
  Terminal peer, hold;
  Mapping mapping;
  Trace trace;
  trace.open(std::getenv("DCT3_BRIDGE_TRACE"));
  std::string endpoint;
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
    endpoint = slave;
    mapping.make(o.portLink, slave);
  } else {
    require(fs::is_character_file(o.tty) && !fs::equivalent(o.tty, o.request.port),
            "Choose the bridge end of a separate serial pair");
    peer.fd = open(o.tty.c_str(), flags);
    checked(peer.fd, "Open bridge terminal");
    checked(flock(peer.fd, LOCK_EX | LOCK_NB), "Lock bridge terminal");
    peer.raw(speed);
    endpoint = pathText(o.tty);
  }

  auto port = openPort(o.request.port);
  BridgeServiceLink phone(*port, false, 0, mbus ? ServiceBus::Mbus : ServiceBus::Fbus);
  obs.say(std::string(mbus ? "MBUS 9600 8O1  echo " + o.echo : "FBUS 115200 8N1") +
          "  " + endpoint + (mapping.path.empty() ? "" : "  " + pathText(mapping.path)));
  obs.say("Service cable ready. Ctrl+C closes the bus.");
  while (!obs.stopping()) {
    uint8_t data[256];
    ssize_t n = ::read(peer.fd, data, sizeof data);
    if (n < 0 && errno == EINTR) continue;
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) n = 0;
    checked(int(n), "Read serial client");
    View tx(data, size_t(n));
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
  }
}
}  // namespace dct3
