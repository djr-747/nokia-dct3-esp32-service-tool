#include "app.hpp"
#include <csignal>
#include <iostream>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
namespace {
volatile std::sig_atomic_t interrupt = 0;
extern "C" void requestStop(int) { interrupt = 1; }
int launch(const std::vector<std::string>& args) {
  using namespace dct3;
  try {
    auto o = parse(args);
#ifdef DCT3_USB_ONLY
    require(o.command != "gui", "Use the desktop build for the graphical interface");
    require(!emulatorPort(o.request.port), "Use the desktop build for an emulator connection");
#else
    if (o.command == "gui") return desktop(o);
#endif
    std::signal(SIGINT, requestStop);
    std::signal(SIGTERM, requestStop);
    std::string lastProgress;
    Observer obs{[](const auto& s) { std::cout << s << std::endl; },
                 [&](const std::string& what, uint32_t i, uint32_t n) {
                   auto line = what + "  " + std::to_string(i) + "/" + std::to_string(n);
                   if (i <= n && line != lastProgress) std::cerr << line << "\n";
                   lastProgress = std::move(line);
                 },
                 [] { return interrupt != 0; }};
    run(o, obs);
    return 0;
  } catch (const std::exception& e) {
#if defined(_WIN32) && !defined(DCT3_USB_ONLY)
    if (!GetConsoleWindow() && args.empty())
      MessageBoxW(nullptr, fromText(e.what()).c_str(), L"DCT3 Flasher", MB_ICONERROR | MB_OK);
#endif
    std::cerr << "Error: " << e.what() << "\n";
    return interrupt ? 130 : 1;
  }
}
}  // namespace
#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
  std::vector<std::string> args;
  for (int i = 1; i < argc; ++i) args.push_back(dct3::pathText(argv[i]));
  return launch(args);
}
#else
int main(int argc, char** argv) { return launch({argv + 1, argv + argc}); }
#endif
