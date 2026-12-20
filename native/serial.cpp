#include "link.hpp"
#include <algorithm>
#include <thread>
#include <ctime>
#include <cstring>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>
#endif
namespace dct3 {
using Clock = std::chrono::steady_clock;
void Link::pause(unsigned ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
void Link::command(std::string text) {
  require(text.size() < 700 && text.find_first_of("\r\n") == std::string::npos,
          "Invalid bridge command");
  text += '\n';
  write(View(reinterpret_cast<const uint8_t*>(text.data()), text.size()));
}
std::string Link::line(unsigned ms, size_t limit, const Observer* wait) {
  std::string text;
  auto deadline = Clock::now() + std::chrono::milliseconds(ms);
  while (text.size() < limit) {
    auto left =
        std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
    require(left >= 0, "ESP32 response timeout");
    // An idle button prompt can last 90 seconds. Allow Stop here without
    // making a page transfer or an erase block interruptible.
    if (wait) wait->checkpoint();
    unsigned slice = unsigned(left) + 1;
    if (wait) slice = std::min(slice, 200u);
    uint8_t c;
    try {
      c = read(1, slice).at(0);
    } catch (const Error& e) {
      if (wait && std::string_view(e.what()) == "ESP32 response timeout") continue;
      throw;
    }
    if (c == '\n') return text;
    if (c != '\r') text.push_back(char(c));
  }
  throw Error("ESP32 line too long");
}
std::string now() {
  std::time_t t = std::time(nullptr);
  std::tm tm{};
#ifdef _WIN32
  gmtime_s(&tm, &t);
#else
  gmtime_r(&t, &tm);
#endif
  char s[32];
  std::strftime(s, sizeof(s), "%Y%m%d-%H%M%SZ", &tm);
  return s;
}

std::vector<std::string> ports() {
  std::vector<std::string> names;
#ifdef _WIN32
  wchar_t target[2048];
  for (unsigned i = 1; i <= 256; ++i) {
    auto port = L"COM" + std::to_wstring(i);
    if (QueryDosDeviceW(port.c_str(), target, 2048)) names.push_back("COM" + std::to_string(i));
  }
#else
  std::error_code ec;
  for (auto& p : fs::directory_iterator("/dev", ec)) {
    auto base = p.path().filename().string();
    if (base.starts_with("ttyUSB") || base.starts_with("ttyACM") || base.starts_with("cu.usb"))
      names.push_back(p.path().string());
  }
  std::sort(names.begin(), names.end());
#endif
  return names;
}
#ifdef _WIN32
class Serial final : public Link {
  HANDLE port = INVALID_HANDLE_VALUE;

 public:
  explicit Serial(std::string name) {
    require(name.size() >= 4 && lower(name.substr(0, 3)) == "com" &&
                name.find_first_not_of("0123456789", 3) == std::string::npos,
            "Select a Windows COM port");
    auto device = fromText("\\\\.\\" + name);
    port = CreateFileW(device.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0,
                       nullptr);
    require(port != INVALID_HANDLE_VALUE, "Cannot open " + name + " (busy or disconnected)");
    DCB d{};
    d.DCBlength = sizeof d;
    d.BaudRate = 921600;
    d.fBinary = TRUE;
    d.ByteSize = 8;
    d.Parity = NOPARITY;
    d.StopBits = ONESTOPBIT;
    d.fDtrControl = DTR_CONTROL_DISABLE;
    d.fRtsControl = RTS_CONTROL_DISABLE;
    COMMTIMEOUTS tm{MAXDWORD, MAXDWORD, 100, 0, 6000};
    if (!SetCommState(port, &d) || !SetCommTimeouts(port, &tm)) {
      CloseHandle(port);
      throw Error("Cannot set 921600 8N1 on " + name);
    }
    SetupComm(port, 65536, 32768);
    pause(650);
    PurgeComm(port, PURGE_RXCLEAR);
  }
  ~Serial() { CloseHandle(port); }
  void write(View d) override {
    DWORD sent = 0;
    require(WriteFile(port, d.data(), DWORD(d.size()), &sent, nullptr) && sent == d.size(),
            "Short USB write");
  }
  Bytes read(size_t count, unsigned timeoutMs) override {
    Bytes d(count);
    auto limit = Clock::now() + std::chrono::milliseconds(timeoutMs);
    size_t done = 0;
    while (done < count) {
      require(Clock::now() < limit, "ESP32 response timeout");
      DWORD n = 0;
      require(ReadFile(port, d.data() + done, DWORD(count - done), &n, nullptr),
              "USB disconnected");
      done += n;
    }
    return d;
  }
};
#else
class Serial final : public Link {
  int fd = -1;
  void ready(short action, Clock::time_point limit) {
    for (;;) {
      pollfd p = {fd, action, 0};
      auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(limit - Clock::now()).count();
      require(ms >= 0, "ESP32 response timeout");
      int n = ::poll(&p, 1, int(ms + 1));
      if (n < 0 && errno == EINTR) continue;
      require(n != 0, "ESP32 response timeout");
      require(n > 0 && (p.revents & action), "USB disconnected");
      return;
    }
  }

 public:
  explicit Serial(const std::string& name) {
    require(!name.empty() && fs::is_character_file(name), "Select a serial port");
    fd = ::open(name.c_str(), O_RDWR | O_NONBLOCK | O_NOCTTY | O_CLOEXEC);
    require(fd >= 0, "Cannot open " + name + " (" + std::strerror(errno) + ")");
    try {
      require(flock(fd, LOCK_EX | LOCK_NB) == 0, "Port is in use");
      termios term{};
      require(tcgetattr(fd, &term) == 0, "Expected a serial device");
      cfmakeraw(&term);
      cfsetispeed(&term, B921600);
      cfsetospeed(&term, B921600);
      term.c_cflag &= ~(CSIZE | PARENB | CSTOPB | CRTSCTS);
      term.c_cflag |= CS8 | CREAD | CLOCAL;
      term.c_cc[VMIN] = 0;
      term.c_cc[VTIME] = 0;
      require(tcsetattr(fd, TCSANOW, &term) == 0, "Cannot set 921600 8N1");
      int bits = TIOCM_DTR | TIOCM_RTS;
      ioctl(fd, TIOCMBIC, &bits);
      pause(650);
      tcflush(fd, TCIFLUSH);
    } catch (...) {
      ::close(fd);
      throw;
    }
  }
  ~Serial() { ::close(fd); }
  void write(View data) override {
    auto deadline = Clock::now() + std::chrono::seconds(6);
    while (!data.empty()) {
      ready(POLLOUT, deadline);
      auto n = ::write(fd, data.data(), data.size());
      if (n < 0 && (errno == EINTR || errno == EAGAIN)) continue;
      require(n > 0, "USB write failed");
      data = data.subspan(size_t(n));
    }
  }
  Bytes read(size_t count, unsigned timeoutMs) override {
    Bytes d(count);
    auto limit = Clock::now() + std::chrono::milliseconds(timeoutMs);
    size_t done = 0;
    while (done < count) {
      ready(POLLIN, limit);
      auto n = ::read(fd, d.data() + done, count - done);
      if (n < 0 && (errno == EINTR || errno == EAGAIN)) continue;
      require(n > 0, "Short USB read or disconnect");
      done += size_t(n);
    }
    return d;
  }
};
#endif
std::unique_ptr<Link> openPort(const std::string& name) {
  if (emulatorPort(name)) return connectEmulator(name);
  return std::make_unique<Serial>(name);
}
}  // namespace dct3
