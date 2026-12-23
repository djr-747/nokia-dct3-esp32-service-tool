#pragma once
// The station's verification code may request chip ID and geometry.
// A programming, erase or unlock command during a probe is a test failure.
template<class Wire>
void flashProbe(uc_engine* arm, uc_mem_type type, uint64_t a, int n, int64_t value, Wire& b) {
  const auto offset = unsigned(a - Base);
  const Chip* chip = b.chipId ? dct3::findChip(b.chipId) : nullptr;
  if ((n == 1 || n == 4) && type == UC_MEM_READ && b.mode == 0xff &&
      offset + n <= b.array.size()) {
    if (uc_mem_write(arm, a, &b.array[offset], n) != UC_ERR_OK) b.invalid = true;
    return;
  }
  if (n != 2 || offset + 2 > b.array.size() || offset % 2) {
    b.invalid = true;
    return;
  }
  const bool jedec = chip && (chip->family == Family::Amd || chip->family == Family::Atmel);
  if (type == UC_MEM_WRITE) {
    if (jedec) {
      const uint32_t u1 = (chip->family == Family::Atmel && chip->shape == SectorMap::Atmel8192)
                              ? 0xAAAAu
                              : 0x0AAAu;
      const uint32_t u2 = (chip->family == Family::Atmel && chip->shape == SectorMap::Atmel8192)
                              ? 0x5554u
                              : 0x0554u;
      if (offset == 0 && value == 0xF0) {
        b.mode = 0xff;
        b.jedecStep = 0;
        return;
      }
      if (offset == u1 && value == 0xAA) {
        b.jedecStep = 1;
        return;
      }
      if (offset == u2 && value == 0x55 && b.jedecStep == 1) {
        b.jedecStep = 2;
        return;
      }
      if (offset == u1 && value == 0x90 && b.jedecStep == 2) {
        b.mode = 0x90;
        b.jedecStep = 0;
        return;
      }
      b.invalid = true;
      return;
    }
    if (!((offset == 0 && (value == 0x90 || value == 0xff)) ||
          (offset == 0xaa && value == 0x98))) {
      b.invalid = true;
      if (value == 0x98) {
        if ((chip && chip->family == Family::B3) || b.device == 0x0048) b.invalid = true;
        ++b.probes;
      }
      b.mode = unsigned(value);
      return;
    }
    if (value == 0x98) {
      if (b.device == 0x0048 || (chip && chip->family == Family::B3) ||
          (chip && chip->family != Family::C3 && chip->family != Family::ST))
        b.invalid = true;
      ++b.probes;
    }
    b.mode = unsigned(value);
    return;
  }
  uint8_t word[2] = {0, 0};
  if (b.mode == 0x90) {
    if (chip) {
      const uint32_t id = chip->id;
      if (offset == 0) {
        word[0] = uint8_t(id >> 24);
        word[1] = uint8_t(id >> 16);
      } else if (offset == 2) {
        word[0] = uint8_t(id >> 8);
        word[1] = uint8_t(id);
      } else
        b.invalid = true;
    } else if (b.device == 0x0090 || b.device == 0x0048) {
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
    uint8_t cfi[] = {'Q', 'R', 'Y', 3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                               0,   0,   0,   0, 21, 1, 0, 0, 0, 2, 30, 0, 0, 1, 7, 0, 32, 0};
    const uint32_t size = chip ? chip->size() : 2 * MiB;
    const unsigned logMiB = size == 1 * MiB ? 0u : size == 2 * MiB ? 1u : 2u;
    cfi[0x27 - 0x10] = uint8_t(20 + logMiB);
    cfi[0x2d - 0x10] = uint8_t(size / 0x10000u - 2);
    if (chip ? chip->bottom : (b.device != 0x0090 && (b.device & 1)))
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
