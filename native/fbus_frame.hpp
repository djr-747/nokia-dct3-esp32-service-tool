#pragma once
#include "core.hpp"
#include <algorithm>

namespace dct3::fbus {
inline constexpr uint8_t Phone = 0x00, Pc = 0x0C, Ack = 0x7F;

struct Frame {
  uint8_t dst = 0, src = 0, type = 0;
  Bytes body;
};

inline Bytes packet(uint8_t dst, uint8_t src, uint8_t type, View body) {
  Bytes raw = {0x1E, dst, src, type, uint8_t(body.size() >> 8), uint8_t(body.size())};
  append(raw, body);
  if (body.size() & 1u) raw.push_back(0);
  uint8_t c0 = 0, c1 = 0;
  for (size_t i = 0; i < raw.size(); ++i) (i & 1u ? c1 : c0) ^= raw[i];
  raw.push_back(c0);
  raw.push_back(c1);
  return raw;
}

inline Bytes request(uint8_t kind, View data, uint8_t seq) {
  Bytes body(data.begin(), data.end());
  body.push_back(1);
  body.push_back(seq);
  return packet(Phone, Pc, kind, body);
}

inline Bytes acknowledge(uint8_t kind, uint8_t seq) {
  return packet(Phone, Pc, Ack, std::array<uint8_t, 2>{kind, uint8_t(seq & 7)});
}

inline bool singleFragment(View body) {
  if (body.size() < 2 || body[body.size() - 2] != 1) return false;
  // A complete message has the first-fragment flag, an optional sequence
  // reset and a three-bit sequence number.
  const auto flags = body.back() & 0xf8;
  return flags == 0x40 || flags == 0x60;
}

class Reader {
 public:
  void feed(View data) { buf_.insert(buf_.end(), data.begin(), data.end()); }
  bool buffered() const { return !buf_.empty(); }
  std::optional<Frame> next() {
    for (;;) {
      auto it = std::find(buf_.begin(), buf_.end(), uint8_t(0x1E));
      if (it == buf_.end()) {
        buf_.clear();
        return std::nullopt;
      }
      if (it != buf_.begin()) buf_.erase(buf_.begin(), it);
      if (buf_.size() < 6) return std::nullopt;
      const size_t n = (size_t(buf_[4]) << 8) | buf_[5];
      if (!n || n >= 492) {
        buf_.erase(buf_.begin());
        continue;
      }
      const size_t total = 8 + n + (n & 1u);
      if (buf_.size() < total) return std::nullopt;
      uint8_t c0 = 0, c1 = 0;
      for (size_t i = 0; i < total; ++i) (i & 1u ? c1 : c0) ^= buf_[i];
      if (c0 || c1 || ((n & 1u) && buf_[6 + n] != 0)) {
        buf_.erase(buf_.begin());
        continue;
      }
      Frame f{buf_[1], buf_[2], buf_[3], Bytes(buf_.begin() + 6, buf_.begin() + 6 + n)};
      buf_.erase(buf_.begin(), buf_.begin() + ptrdiff_t(total));
      return f;
    }
  }

 private:
  Bytes buf_;
};
}  // namespace dct3::fbus
