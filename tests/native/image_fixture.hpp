#pragma once
// Synthetic recognised DCT3 in-flash layout for offline checksum tests.
#include "core.hpp"

namespace image_fixture {
using namespace dct3;
inline void put16(Bytes& b, size_t off, uint16_t v) {
  b[off] = uint8_t(v >> 8);
  b[off + 1] = uint8_t(v);
}
inline void put32(Bytes& b, size_t off, uint32_t v) {
  b[off] = uint8_t(v >> 24);
  b[off + 1] = uint8_t(v >> 16);
  b[off + 2] = uint8_t(v >> 8);
  b[off + 3] = uint8_t(v);
}
inline uint16_t sum16(View b, size_t start, size_t length) {
  uint16_t s = 0;
  for (size_t i = 0; i < length; i += 2)
    s = uint16_t(s + uint16_t((uint16_t(b[start + i]) << 8) | b[start + i + 1]));
  return s;
}
inline uint16_t sumBytes(View b, size_t start, size_t length) {
  uint16_t s = 0;
  for (size_t i = 0; i < length; ++i) s = uint16_t(s + b[start + i]);
  return s;
}
inline Bytes make() {
  constexpr size_t imageSize = 2 * MiB;
  Bytes d(imageSize, 0xFF);
  d[0] = 0x20;
  d[1] = 0x65;
  for (size_t i = 0x24; i < 0x240000 - 0x200000; ++i)
    d[i] = uint8_t((i * 37 + 11) & 0xFF);
  const uint8_t entry[6] = {0x20, 0x00, 0x24, 0x23, 0xFF, 0xFF};
  std::copy(entry, entry + 6, d.begin() + 0x24);
  for (size_t i = 0x2a; i < 0x30; ++i) d[i] = 0xFF;
  d[0x23fffe - 0x200000] = 0xFF;
  d[0x23ffff - 0x200000] = 0xFF;
  const size_t ppmOff = 0x240000 - 0x200000;
  std::copy_n("PPM\0", 4, d.begin() + ptrdiff_t(ppmOff));
  d[ppmOff + 0x28] = 'A';
  const size_t ppmBlock = ppmOff + 44;
  const size_t ppmCount = 0x2c1ce4 - 0x24002c;
  put32(d, ppmBlock + 4, uint32_t(ppmCount));
  put32(d, ppmBlock + 20, 1);
  for (size_t i = 0; i < ppmCount; ++i)
    if (!((i >= 4 && i < 8) || (i >= 20 && i < 24)))
      d[ppmBlock + i] = uint8_t((i * 19 + 7) & 0xFF);
  uint32_t ppmSum = 0;
  for (size_t i = ppmBlock + 4; i < ppmBlock + ppmCount; i += 4)
    ppmSum += (uint32_t(d[i]) << 24) | (uint32_t(d[i + 1]) << 16) |
              (uint32_t(d[i + 2]) << 8) | d[i + 3];
  put32(d, ppmBlock, ppmSum);
  const size_t sentinel = ppmBlock + ppmCount;
  put32(d, sentinel + 4, 0x24);
  put32(d, sentinel + 20, 0);
  const size_t ee = 0x3e0000 - 0x200000;
  const uint8_t eePrefix[12] = {0xF0, 0xF0, 0xFF, 0xF8, 0x00, 0x01,
                                'E',  'E',  'P',  'R',  'O',  'M'};
  std::copy(eePrefix, eePrefix + 12, d.begin() + ptrdiff_t(ee));
  for (size_t i = 0x20; i < 0x27c; ++i) d[ee + i] = uint8_t((i * 13 + 3) & 0xFF);
  const uint8_t imei[6] = {0x35, 0x01, 0x04, 0x20, 0x95, 0x32};
  for (size_t i = 0; i < 6; ++i) {
    d[ee + 0x32 + i] = imei[i];
    d[ee + 0x162 + i] = uint8_t(imei[i] ^ 0x65u);
  }
  d[ee + 0x136] = 0x12;
  d[ee + 0x137] = 0x34;
  d[ee + 0x138] = 0x50;
  put16(d, ee + 0x144, sumBytes(d, ee + 0x26, 0x144 - 0x26 - 1));
  put16(d, ee + 0x27a, uint16_t(sumBytes(d, ee + 0x146, 0x27a - 0x146 - 1) - 0x1FE));
  const size_t pmm = 0x3f0000 - 0x200000;
  const uint8_t pmmPrefix[10] = {0xF0, 0xF0, 0xFF, 0xF8, 0x00,
                                 0x02, 'P',  'M',  'M',  0x00};
  std::copy(pmmPrefix, pmmPrefix + 10, d.begin() + ptrdiff_t(pmm));
  auto addPmm = [&](size_t off, uint8_t enable, uint8_t id, uint16_t len,
                    uint16_t next, std::string_view value) {
    d[pmm + off] = enable;
    d[pmm + off + 1] = id;
    put16(d, pmm + off + 4, 0x55FF);
    put16(d, pmm + off + 8, len);
    put16(d, pmm + off + 10, next);
    std::copy(value.begin(), value.end(), d.begin() + ptrdiff_t(pmm + off + 12));
    put16(d, pmm + off + 6, sumBytes(d, pmm + off + 12, len));
  };
  addPmm(0x20, 0xF4, 0x4A, 6, 0x32, std::string_view("12345\0", 6));
  addPmm(0x32, 0xF4, 0x48, 1, 0x3F, std::string_view("\0", 1));
  put16(d, pmm + 0x3F + 4, 0xFFFF);
  const uint16_t mcu = sum16(d, 0x24, 0x240000 - 0x200024);
  put16(d, 0x22, mcu);
  const size_t footer = 0x2cfffa - 0x200000;
  put16(d, footer, mcu);
  put32(d, footer + 2, 0x11223344u);
  return d;
}
}  // namespace image_fixture
