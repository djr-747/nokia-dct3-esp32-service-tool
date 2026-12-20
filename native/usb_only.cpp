// The USB client has no socket backend or embedded emulator payloads.
#include "link.hpp"

namespace dct3 {
namespace {
[[noreturn]] void unavailable() {
  throw Error("This build supports USB and offline commands. Use the desktop build for D3FP.");
}
}  // namespace

std::unique_ptr<Link> connectEmulator(const std::string&) { unavailable(); }
std::string Session::emuStatus() { unavailable(); }
Identity Session::emuBoot() { unavailable(); }
Bytes Session::emuRead(uint32_t, unsigned, uint32_t, bool) { unavailable(); }
void Session::emuJob(unsigned, const Batch&, uint32_t, bool) { unavailable(); }
void Session::resume() { unavailable(); }
}  // namespace dct3
