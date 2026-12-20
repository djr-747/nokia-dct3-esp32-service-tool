// No physical serial port. Exercise both sides of the Linux bridge,
// including the full 512-byte station response and binary control bytes.
#include <array>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>
namespace {
using Data = std::vector<uint8_t>;
const Data message{0, 0x1f, 0x0a, 0x0d, 'm', 'b', 'u', 's', ' ', 'c', 'l', 'o', 's', 'e',
                   0x0a, 0xff, 0x11, 0x13, 0x7f, 0};
Data response(bool mbus) {
  Data data = mbus ? message : Data{};
  while (data.size() < 512) data.push_back(uint8_t(data.size()));
  return data;
}
}  // namespace

#ifdef _WIN32
#include <windows.h>
int main(int argc, char** argv) {
  if (argc != 2) return 1;
  const bool mbus = std::string(argv[1]) == "mbus";
  HANDLE port = CreateFileA("\\\\.\\COM246", GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                            OPEN_EXISTING, 0, nullptr);
  if (port == INVALID_HANDLE_VALUE) return 2;
  DCB cfg{};
  cfg.DCBlength = sizeof(cfg);
  if (!GetCommState(port, &cfg)) return 3;
  cfg.BaudRate = mbus ? CBR_9600 : CBR_115200;
  cfg.ByteSize = 8;
  cfg.Parity = mbus ? ODDPARITY : NOPARITY;
  cfg.fParity = mbus;
  cfg.StopBits = ONESTOPBIT;
  cfg.fOutX = cfg.fInX = cfg.fOutxCtsFlow = cfg.fOutxDsrFlow = 0;
  if (!SetCommState(port, &cfg)) return 4;
  COMMTIMEOUTS limits{0, 0, 4000, 0, 3000};
  if (!SetCommTimeouts(port, &limits)) return 5;
  DWORD n = 0;
  if (!WriteFile(port, message.data(), DWORD(message.size()), &n, nullptr) || n != message.size())
    return 6;
  Data got(512);
  if (!ReadFile(port, got.data(), DWORD(got.size()), &n, nullptr) || n != got.size()) return 7;
  CloseHandle(port);
  return got == response(mbus) ? 0 : 8;
}
#else
#include "core.hpp"
#include <csignal>
#include <cstdlib>
#include <fcntl.h>
#include <poll.h>
#include <pty.h>
#include <sys/wait.h>
#include <unistd.h>

namespace {
using namespace dct3;
using std::string;
struct Process {
  pid_t pid = -1;
  ~Process() {
    if (pid > 0) {
      kill(pid, SIGKILL);
      waitpid(pid, nullptr, 0);
    }
  }
  void start(std::vector<string> args) {
    std::vector<char*> v;
    for (auto& s : args) v.push_back(s.data());
    v.push_back(nullptr);
    pid = fork();
    require(pid >= 0, "fork");
    if (!pid) {
      execvp(v[0], v.data());
      _exit(127);
    }
  }
  bool done() {
    int status = 0;
    auto child = waitpid(pid, &status, WNOHANG);
    require(child >= 0, "waitpid");
    if (!child) return false;
    pid = -1;
    require(WIFEXITED(status) && WEXITSTATUS(status) == 0,
            "child status " + std::to_string(status));
    return true;
  }
};
struct PairPty {
  int master = -1, slave = -1;
  char name[128]{};
  PairPty() {
    require(openpty(&master, &slave, name, nullptr, nullptr) == 0, "openpty");
    for (auto fd : {master, slave})
      require(fcntl(fd, F_SETFD, FD_CLOEXEC) == 0, "close-on-exec");
  }
  ~PairPty() { close(slave); close(master); }
};
void send(int fd, View b) {
  require(write(fd, b.data(), b.size()) == ssize_t(b.size()), "PTY write");
}
void client(int fd, bool mbus, bool drop) {
  send(fd, message);
  auto expected = response(mbus);
  if (drop) expected.erase(expected.begin(), expected.begin() + message.size());
  Data received;
  while (received.size() < expected.size()) {
    pollfd p{fd, POLLIN, 0};
    require(poll(&p, 1, 4000) == 1, "client read timeout");
    uint8_t bytes[1024];
    auto n = read(fd, bytes, sizeof bytes);
    require(n > 0, "client read");
    received.insert(received.end(), bytes, bytes + n);
  }
  require(received == expected, "binary round trip");
}

void runTest(const string& bus, const string& echo, bool wine, bool cable = false) {
  const bool mbus = bus == "mbus";
  const string upper = mbus ? "MBUS" : "FBUS";
  PairPty station, pair;
  fs::path mapping = fs::path("build/native") / ("com-" + std::to_string(getpid()));
  if (wine) {
    const char* prefix = getenv("DCT3_TEST_WINEPREFIX");
    require(prefix && *prefix && fs::is_directory(fs::path(prefix) / "dosdevices"),
            "Set DCT3_TEST_WINEPREFIX to an isolated Wine prefix");
    auto dir = fs::canonical(prefix);
    require(setenv("WINEPREFIX", dir.c_str(), 1) == 0, "select Wine prefix");
    mapping = dir / "dosdevices/com246";
  }
  require(fs::symlink_status(mapping).type() == fs::file_type::not_found, "COM mapping exists");
  Process bridge, tool;
  std::vector<string> args{"dist/cli/dct3", "bridge", "--port", station.name, "--bus", bus};
  if (mbus) args.insert(args.end(), {"--echo", echo});
  if (cable) args.insert(args.end(), {"--tty", pair.name});
  else args.insert(args.end(), {"--link", mapping.string()});
  bridge.start(args);
  bool opened = false, transferred = false, stop = false, closed = false;
  const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(25);
  string pending;
  while (std::chrono::steady_clock::now() < end && !closed) {
    require(!bridge.done(), "Bridge quit early");
    if (tool.pid > 0 && tool.done()) {
      stop = true;
      kill(bridge.pid, SIGINT);
    }
    pollfd input{station.master, POLLIN, 0};
    if (!poll(&input, 1, 100)) continue;
    char buf[1024];
    auto n = read(station.master, buf, sizeof buf);
    require(n > 0, "station read");
    pending.append(buf, size_t(n));
    auto pos = pending.find('\n');
    if (pos == string::npos) continue;
    auto cmd = pending.substr(0, pos);
    pending.erase(0, pos + 1);
    string reply = upper;
    if (!opened) {
      require(cmd == bus + " open", "open without charger");
      opened = true;
      reply += " OPEN gpio21=0";
      if (wine)
        tool.start({"wine64", "build/native/test-com.exe", bus});
      else {
        tool.pid = fork();
        require(tool.pid >= 0, "fork client");
        if (!tool.pid) {
          try {
            auto fd = cable ? pair.master : open(mapping.c_str(), O_RDWR | O_NOCTTY);
            require(fd >= 0, "open client");
            client(fd, mbus, echo == "off");
            _exit(0);
          } catch (const std::exception& e) {
            std::cerr << e.what() << '\n';
            _exit(9);
          }
        }
      }
    } else if (cmd == bus + " close") {
      require(stop, "premature close");
      closed = true;
      reply += " CLOSED gpio21=0";
    } else if (cmd != bus + " read 4") {
      require(!transferred && cmd == bus + " xact " + encode(message) + " 4", "binary request");
      transferred = true;
      for (auto b : response(mbus)) reply += " " + hex(b, 2);
    } else {
      usleep(4000);
    }
    reply += "\r\n";
    send(station.master, View(reinterpret_cast<const uint8_t*>(reply.data()), reply.size()));
  }
  require(closed && transferred, "missing transfer or close");
  for (int i = 0; i < 100 && !bridge.done(); ++i) usleep(10000);
  require(bridge.pid == -1 && !fs::is_symlink(mapping), "bridge shutdown or link cleanup");
  std::cout << "PASS " << bus << " " << echo << (wine ? " Wine COM246" : " PTY") << std::endl;
}
}  // namespace

int main(int argc, char** argv) {
  try {
    bool wine = argc == 2 && std::string(argv[1]) == "--wine";
    runTest("mbus", "wire", wine);
    runTest("fbus", "wire", wine);
    if (!wine) {
      runTest("mbus", "local", false);
      runTest("mbus", "off", false, true);
    }
  } catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
#endif
