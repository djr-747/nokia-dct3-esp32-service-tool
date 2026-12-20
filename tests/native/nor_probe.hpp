#pragma once
// The station's verification code may request chip ID and geometry.
// A programming, erase or unlock command during a probe is a test failure.
template<class Wire>
void flashProbe(uc_engine* arm, uc_mem_type type, uint64_t a, int n, int64_t value, Wire& b) {
  const auto offset = unsigned(a - Base);
  if ((n==1 || n==4) && type == UC_MEM_READ && b.mode == 0xff && offset+n <= b.array.size()) {
    if (uc_mem_write(arm, a, &b.array[offset], n) != UC_ERR_OK) b.invalid = true;
    return;
  }
  if (n != 2 || offset + 2 > b.array.size() || offset % 2) {
    b.invalid = true;
    return;
  }
  if (type == UC_MEM_WRITE) {
    if (!((offset == 0 && (value == 0x90 || value == 0xff)) || (offset == 0xaa && value == 0x98)))
      b.invalid = true;
    if (value == 0x98) {
      if (b.device == 0x0048 || (b.device & 0xfff0) == 0x8890) b.invalid = true;
      ++b.probes;
    }
    b.mode = unsigned(value);
    return;
  }
  uint8_t word[2] = {0, 0};
  if (b.mode == 0x90) {
    if (b.device == 0x0090 || b.device == 0x0048) {
      if (offset == 0)
        word[1] = b.device == 0x0090 ? 0x20 : 0xb0;
      else if (offset == 2)
        word[1] = uint8_t(b.device);
      else
        b.invalid = true;
    } else if (offset == 0)
      word[1] = 0x89;
    else if (offset == 2) {
      word[0] = 0x88;
      word[1] = uint8_t(b.device);
    } else
      b.invalid = true;
  } else if (b.mode == 0x98) {
    uint8_t cfi[] = {'Q', 'R', 'Y', 3, 0,  0, 0, 0, 0, 0, 0,  0, 0, 0, 0, 0, 0,  0, 0,
                               0,   0,   0,   0, 21, 1, 0, 0, 0, 2, 30, 0, 0, 1, 7, 0, 32, 0};
    auto sizeCode = b.device == 0x0090 ? 1u : (b.device - 0x88c0) / 2;
    cfi[0x27-0x10] = uint8_t(20 + sizeCode);
    cfi[0x2d-0x10] = uint8_t((16u << sizeCode) - 2);
    if (b.device != 0x0090 && (b.device & 1))
      std::swap_ranges(cfi + 0x1d, cfi + 0x21, cfi + 0x21);
    unsigned index = offset / 2;
    if (index < 0x10 || index >= 0x10 + sizeof cfi)
      b.invalid = true;
    else
      word[1] = cfi[index - 0x10];
  } else {
    word[0] = b.array[offset];
    word[1] = b.array[offset + 1];
  }
  if (uc_mem_write(arm, a, word, 2) != UC_ERR_OK) b.invalid = true;
}
