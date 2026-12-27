// Drive the real DCT3 MBUS and FBUS service protocols against the development
// emulator's PTY bridge. No Wine and no legacy tool are involved.
#include "service.hpp"
#include <cerrno>
#include <fcntl.h>
#include <iostream>
#include <poll.h>
#include <termios.h>
#include <unistd.h>

using namespace dct3;

namespace {
class PtyLink final : public ServiceLink {
 public:
  explicit PtyLink(const char* path, bool fbus = false) {
    fd_ = ::open(path, O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
    require(fd_ >= 0, std::string("Cannot open PTY ") + path);
    termios t{};
    require(tcgetattr(fd_, &t) == 0, "Cannot read PTY settings");
    cfmakeraw(&t);
    cfsetispeed(&t, fbus ? B115200 : B9600);
    cfsetospeed(&t, fbus ? B115200 : B9600);
    require(tcsetattr(fd_, TCSANOW, &t) == 0, "Cannot configure PTY");
    tcflush(fd_, TCIFLUSH);
  }
  ~PtyLink() override {
    if (fd_ >= 0) ::close(fd_);
  }
  void write(View data) override {
    size_t done = 0;
    while (done < data.size()) {
      const ssize_t n = ::write(fd_, data.data() + done, data.size() - done);
      if (n > 0) {
        done += size_t(n);
        continue;
      }
      require(n < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK),
              "PTY write failed");
      pollfd p{fd_, POLLOUT, 0};
      require(::poll(&p, 1, 1000) > 0, "PTY write timeout");
    }
  }
  Bytes read(unsigned timeoutMs) override {
    pollfd p{fd_, POLLIN, 0};
    const int ready = ::poll(&p, 1, int(timeoutMs));
    if (ready == 0 || (ready < 0 && errno == EINTR)) return {};
    require(ready > 0 && (p.revents & POLLIN), "Emulator PTY disconnected");
    Bytes out(512);
    const ssize_t n = ::read(fd_, out.data(), out.size());
    if (n < 0 && (errno == EAGAIN || errno == EINTR)) return {};
    require(n > 0, "Emulator PTY disconnected");
    out.resize(size_t(n));
    return out;
  }

 private:
  int fd_ = -1;
};
}  // namespace

int main(int argc, char** argv) {
  try {
    bool fbus = argc > 1 && std::string_view(argv[1]) == "--fbus";
    const int base = fbus ? 1 : 0;
    require(argc >= base + 5,
            "test-service-emu [--fbus] PTY MODEL IMEI COBBA|- [verify-only] [simlock] [no-reset]");
    auto& model = modelOf(argv[base + 2]);
    std::optional<Bytes> cobba;
    if (std::string_view(argv[base + 4]) != "-") {
      cobba = decode(argv[base + 4]);
      require(cobba->size() == 4, "COBBA must be four bytes");
    }
    ServiceOptions options;
    options.timeoutMs = 12000;
    for (int i = base + 5; i < argc; ++i) {
      if (!std::string_view(argv[i]).compare("verify-only")) options.verifyOnly = true;
      else if (!std::string_view(argv[i]).compare("simlock")) options.writeSimlock = true;
      else if (!std::string_view(argv[i]).compare("no-reset")) options.resetSettings = false;
      else throw Error(std::string("Unknown option ") + argv[i]);
    }
    PtyLink link(argv[base + 1], fbus);
    auto log = [](const std::string& line) {
      std::cerr << "[service] " << line << "\n";
    };
    std::optional<View> cobbaView;
    if (cobba) cobbaView = View(*cobba);
    auto result =
        fbus ? runFbusServiceProvision(link, model, argv[base + 3], cobbaView, std::nullopt,
                                       std::nullopt, options, log)
             : runServiceProvision(link, model, argv[base + 3], cobbaView, std::nullopt,
                                   std::nullopt, options, log);
    if (!result.resetSummary().empty()) log(result.resetSummary());
    if (!result.resetIssue.empty()) return 2;
    std::cout << "SERVICE OK  IMEI " << result.imei15 << "  MSID "
              << encode(View(result.msid.data(), result.msid.size())) << "\n";
    return 0;
  } catch (const std::exception& e) {
    std::cerr << "SERVICE FAIL: " << e.what() << "\n";
    return 1;
  }
}
