#pragma once
// Shared by the desktop and ESP bridge. All addresses are CPU byte addresses.
// PPM values are examples from release images, never hardware restrictions.
#include <stdint.h>
#include "legacy.h"
namespace dct3 {
constexpr uint32_t LegacyChip = DCT3_LEGACY_JEDEC;
constexpr uint32_t Base = 0x200000, MiB = 0x100000, Page = 4096, Main = 65536, Param = 8192;
// RS_READ and RS_READX can both spend this long waiting for the ARM.
// The host must also allow the bridge time to clock and check a full page.
constexpr unsigned ResidentPageWaitMs = 8000;
// Display wiring is independent of flash capacity, ASIC and the PPM split.
// The packer selects constant, separately linked ARM code for each wiring.
enum class Panel : uint8_t {
  None,
  Legacy,
  Classic,
  Split,
  Gen84,
  Wide,
  Mirror84,
  Mirror96,
  Business,
  Rom4,
  Navi
};
struct RamImage {
  const uint8_t* data;
  unsigned size;
};
// Many separately linked ARM writers share identical code and data. Only
// the station stores this dictionary. Expand one image before uploading it.
// The index and dictionary are generated at build time, never sent by USB.
struct PackedWriter {
  static constexpr unsigned Block = 32, Limit = 8192;
  const uint8_t* index;
  unsigned indexSize, size;
  uint32_t checksum;

  template <unsigned N>
  RamImage unpack(const uint8_t (&dictionary)[N], uint8_t (&out)[Limit]) const {
    static_assert(N % Block == 0, "Unaligned writer dictionary");
    if (!index || !size || size > Limit || indexSize != 2 * ((size + Block - 1) / Block))
      return {};
    for (unsigned i = 0; i < indexSize; i += 2) {
      const unsigned word = (unsigned(index[i]) << 8) | index[i + 1];
      if (word >= N / Block) return {};
      for (unsigned j = 0; j < Block; ++j) out[i / 2 * Block + j] = dictionary[word * Block + j];
    }
    return {out, size};
  }
};
// Checksum locations describe a firmware record format, not a chip size.
enum class RecordMap : uint8_t { None, Nse1, Nse2, Nse3, Nse8, Nsm1, Nsb, Nme3 };
struct SerialMemory {
  uint8_t kib = 0, scl = 0;
  RecordMap records = RecordMap::None;
  uint8_t writeControl = 0;  // Optional GENIO bit. Zero means no controlled WC pin.
  constexpr uint32_t bytes() const { return uint32_t(kib) * 1024; }
  constexpr bool banked() const { return kib == 2; }
};
// Inverting CPU A21 translates the 0x200000..0x5fffff window to a
// contiguous 4 MiB array. A direct connection swaps the two 2 MiB halves.
enum class FlashMap : uint8_t { Direct, Linear };
enum class LinkPreset : uint8_t { Standard, Slow, FastC3 };
enum class Supply : uint8_t { Direct, Settle, Ramp56C3, Ramp54 };
enum class Layout : uint8_t { Standard, Journal, ReservedTail, FlashRom4 };
struct BoardOptions {
  SerialMemory i2c{};
  LinkPreset link = LinkPreset::Standard;
  Supply supply = Supply::Direct;
  Layout layout = Layout::Standard;
  FlashMap flash = FlashMap::Direct;
  bool genOut1Vpp = false;  // MAD2 pin 7 drives the external regulator enable.
  bool earlyHpi = false;  // DSP 0x0800 is at MCU 0x10000 instead of 0x11000.
  bool fixedWindow = false;  // Only the fitted NOR capacity is supported.
  bool chargerStart = true;  // VCHAR can signal a start to CCONT.
};
struct Model {
  const char* name;
  const char* product;
  uint8_t mib, config;
  Panel panel;
  uint32_t settings;
  uint32_t ppm[3];
  bool externalVpp, dualBankRisk;
  const char* note;
  // Stock flash header BusC (MCUIF 0x40000) init word, byte-reversed from the
  // first four image bytes, and the profile's confirmed main-SRAM capacity
  // in KiB. ramKib < 128 cannot hold the high transfer buffers and uses raw
  // RS01. A board override may replace either value at runtime.
  uint32_t busc = 0;
  uint16_t ramKib = 0;
  BoardOptions board{};
  // Known stale DSP-calibration checksum in the stock/virgin EEPROM
  // (flash device address + stored/expected BE halfwords), 0 = none.
  uint32_t calibCksum = 0;
  uint16_t calibStale = 0, calibValue = 0;
  constexpr uint32_t size() const { return uint32_t(mib) * MiB; }
  constexpr uint32_t end() const { return Base + size(); }
  constexpr uint32_t preserve() const { return settings ? settings : end(); }
  constexpr uint8_t mask() const { return mib == 4 ? 12 : mib == 2 ? 4 : 0; }
  constexpr FlashMap flashMap(bool emulated = false) const {
    return emulated ? FlashMap::Linear : board.flash;
  }
  constexpr bool apiRecovery() const {
    return board.earlyHpi && panel == Panel::Legacy && (config == 0x61 || config == 0x65) &&
           (mib == 1 || mib == 2);
  }
  constexpr bool invertedA21() const { return mib == 4 && board.flash == FlashMap::Linear; }
  constexpr bool vpp() const { return externalVpp; }
  // Per-batch writers have neither the A21 mapping nor the GENOUT1 switch.
  constexpr bool needsResidentWriter() const { return invertedA21() || board.genOut1Vpp; }
  constexpr bool compressed() const { return busc != 0 && ramKib >= 128 && config != 0; }
};
// Host code passes catalogue entries between translation units by address.
inline constexpr Model models[] = {
#include "boards.inc"
};
enum class Family : uint8_t { C3, B3, ST, Sharp, Amd, Atmel, I28F008, Array };
enum class SectorMap : uint8_t {
  Param,        // 8 x 8 KiB boot/parameter blocks + 64 KiB main blocks
  AmdBoot,      // 16 KiB + 2 x 8 KiB + 32 KiB + 64 KiB main blocks
  IntelBoot,    // 16 KiB boot + 2 x 8 KiB + 96 KiB + 128 KiB main blocks
  IntelBoot128, // 8 KiB boot + 2 x 4 KiB + 112 KiB main (28F001)
  IntelUniform, // 64 KiB uniform blocks (28F008SA family)
  Atmel8192     // 16 KiB boot + 2 x 16 KiB parameter + 976 KiB main
};
struct Chip {
  uint32_t id;
  const char* name;
  uint8_t mib;
  Family family;
  bool bottom;
  SectorMap shape = SectorMap::Param;
  uint16_t kib = 0;  // exact capacity for sub-1 MiB catalogue IDs
  constexpr uint32_t size() const { return kib ? uint32_t(kib) * 1024u : uint32_t(mib) * MiB; }
  constexpr uint32_t end() const { return Base + size(); }
  // The older per-batch bridge has no B3 algorithm. RS01 links the
  // detected chip's algorithm to the selected board's panel and VPP driver.
  constexpr bool standaloneWritable() const {
    return family == Family::C3 || family == Family::ST || family == Family::Sharp ||
           family == Family::Amd || family == Family::Atmel || family == Family::I28F008;
  }
  constexpr bool stationWritable() const { return standaloneWritable() || family == Family::B3; }
  constexpr bool emulatorWritable() const {
    return !bottom && (family == Family::C3 || family == Family::B3);
  }
  constexpr uint32_t chipOffset(uint32_t a, FlashMap map) const {
    return map == FlashMap::Linear ? a - Base : a & (size() - 1u);
  }
  constexpr uint32_t sectorSizeOffset(uint32_t offset) const {
    const uint32_t total = size();
    switch (shape) {
      case SectorMap::Param:
        return (bottom ? offset < Main : offset >= total - Main) ? Param : Main;
      case SectorMap::AmdBoot:
        if (bottom) {
          if (offset < 0x4000u) return 0x4000u;
          if (offset < 0x6000u) return 0x2000u;
          if (offset < 0x8000u) return 0x2000u;
          if (offset < 0x10000u) return 0x8000u;
          return Main;
        } else {
          if (offset < total - 0x10000u) return Main;
          const uint32_t tail = offset - (total - 0x10000u);
          if (tail < 0x8000u) return 0x8000u;
          if (tail < 0xA000u) return 0x2000u;
          if (tail < 0xC000u) return 0x2000u;
          return 0x4000u;
        }
      case SectorMap::IntelBoot:
        if (bottom) {
          if (offset < 0x4000u) return 0x4000u;
          if (offset < 0x6000u) return 0x2000u;
          if (offset < 0x8000u) return 0x2000u;
          if (offset < 0x20000u) return 0x18000u;
          return 0x20000u;
        } else {
          if (offset >= total - 0x4000u) return 0x4000u;
          if (offset >= total - 0x6000u) return 0x2000u;
          if (offset >= total - 0x8000u) return 0x2000u;
          if (offset >= total - 0x20000u) return 0x18000u;
          return 0x20000u;
        }
      case SectorMap::IntelBoot128:
        if (bottom) {
          if (offset < 0x2000u) return 0x2000u;
          if (offset < 0x3000u) return 0x1000u;
          if (offset < 0x4000u) return 0x1000u;
          return 0x1C000u;
        } else {
          if (offset >= total - 0x2000u) return 0x2000u;
          if (offset >= total - 0x3000u) return 0x1000u;
          if (offset >= total - 0x4000u) return 0x1000u;
          return 0x1C000u;
        }
      case SectorMap::IntelUniform:
        return Main;
      case SectorMap::Atmel8192:
        if (bottom) {
          if (offset < 0x4000u) return 0x4000u;
          if (offset < 0x8000u) return 0x4000u;
          if (offset < 0xC000u) return 0x4000u;
          return total - 0xC000u;
        } else {
          if (offset >= total - 0x4000u) return 0x4000u;
          if (offset >= total - 0x8000u) return 0x4000u;
          if (offset >= total - 0xC000u) return 0x4000u;
          return total - 0xC000u;
        }
    }
    return Main;
  }
  constexpr uint32_t sectorStartOffset(uint32_t offset) const {
    uint32_t at = 0;
    while (at < size()) {
      const uint32_t n = sectorSizeOffset(at);
      if (offset < at + n) return at;
      at += n;
    }
    return at;
  }
  constexpr uint32_t offsetFromChip(uint32_t offset, FlashMap map) const {
    if (map == FlashMap::Linear) return Base + offset;
    const uint32_t base = Base % size();
    return Base + (offset + size() - base) % size();
  }
  constexpr uint32_t sectorSize(uint32_t a, FlashMap map = FlashMap::Direct) const {
    return sectorSizeOffset(chipOffset(a, map));
  }
  constexpr uint32_t sectorStart(uint32_t a, FlashMap map = FlashMap::Direct) const {
    return offsetFromChip(sectorStartOffset(chipOffset(a, map)), map);
  }
};
inline constexpr Chip chips[] = {
#include "flash_chips.inc"
};
inline const Chip* findChip(uint32_t id) {
  for (const auto& c : chips)
    if (c.id == id) return &c;
  return nullptr;
}
}  // namespace dct3
