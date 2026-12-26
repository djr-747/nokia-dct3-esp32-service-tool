#pragma once
// Win32 serial settings shared by the station USB link and passthrough peer.
#include "core.hpp"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace dct3 {
class ComPort {
 public:
  explicit ComPort(const std::string& name) {
    require(name.size() >= 4 && lower(name.substr(0, 3)) == "com" && name[3] != '0' &&
                name.find_first_not_of("0123456789", 3) == std::string::npos,
            "Select a Windows COM port");
    auto device = fromText("\\\\.\\" + name);
    port_ = CreateFileW(device.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                        0, nullptr);
    require(port_ != INVALID_HANDLE_VALUE, "Cannot open " + name + " (busy or disconnected)");
  }
  ComPort(const ComPort&) = delete;
  ComPort& operator=(const ComPort&) = delete;
  ~ComPort() {
    if (restore_) {
      SetCommState(port_, &original_);
      SetCommTimeouts(port_, &timeouts_);
    }
    CloseHandle(port_);
  }
  HANDLE get() const { return port_; }
  void configure(DWORD baud, bool oddParity, COMMTIMEOUTS limits, bool restore = false) {
    if (restore) {
      original_.DCBlength = sizeof original_;
      require(GetCommState(port_, &original_) && GetCommTimeouts(port_, &timeouts_),
              "Cannot read COM port settings");
      restore_ = true;
    }
    DCB d{};
    d.DCBlength = sizeof d;
    d.BaudRate = baud;
    d.fBinary = TRUE;
    d.ByteSize = 8;
    d.Parity = oddParity ? ODDPARITY : NOPARITY;
    d.fParity = oddParity;
    d.StopBits = ONESTOPBIT;
    d.fDtrControl = DTR_CONTROL_DISABLE;
    d.fRtsControl = RTS_CONTROL_DISABLE;
    require(SetCommState(port_, &d) && SetCommTimeouts(port_, &limits),
            "Cannot set " + std::to_string(baud) + (oddParity ? " 8O1" : " 8N1"));
  }

 private:
  HANDLE port_ = INVALID_HANDLE_VALUE;
  DCB original_{};
  COMMTIMEOUTS timeouts_{};
  bool restore_ = false;
};
}  // namespace dct3
