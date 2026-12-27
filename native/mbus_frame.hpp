#pragma once
#include "provision.hpp"
#include <algorithm>

namespace dct3::mbus {
class Reader {
 public:
  void feed(View data) {
    if (data.empty()) return;
    buf_.insert(buf_.end(), data.begin(), data.end());
  }
  // A shutdown can truncate a frame in its length bytes. A subsequent D0
  // burst must not be consumed as the tail of that reply. At 9600 8O1, 48 ms
  // of idle spans over 40 character times. Keep ordinary USB fragments.
  void poll(View data) {
    if (data.empty()) {
      if (++idleReads_ >= 4) clear();
    } else {
      idleReads_ = 0;
      feed(data);
    }
  }
  void clear() { buf_.clear(); idleReads_ = 0; }
  std::optional<MbusParsed> next() {
    for (;;) {
      auto it = std::find(buf_.begin(), buf_.end(), uint8_t(0x1F));
      if (it == buf_.end()) {
        buf_.clear();
        return std::nullopt;
      }
      if (it != buf_.begin()) buf_.erase(buf_.begin(), it);
      if (buf_.size() < 6) return std::nullopt;
      size_t total = 0;
      if (buf_[3] == 0x7F) {
        total = 6;
      } else {
        const size_t len = (size_t(buf_[4]) << 8) | buf_[5];
        total = 6 + len + 2;
      }
      if (total > 4096) {
        buf_.erase(buf_.begin());
        continue;
      }
      if (buf_.size() < total) return std::nullopt;
      View candidate(buf_.data(), total);
      auto parsed = parseMbusFrame(candidate);
      if (!parsed) {
        buf_.erase(buf_.begin());
        continue;
      }
      buf_.erase(buf_.begin(), buf_.begin() + ptrdiff_t(total));
      return parsed;
    }
  }

 private:
  unsigned idleReads_ = 0;
  Bytes buf_;
};
}  // namespace dct3::mbus
