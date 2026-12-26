#pragma once
#include "app.hpp"

namespace dct3 {
inline constexpr std::array<uint8_t, 4> KilledFaidFlashSeed = {0xDE, 0xAD, 0xFA, 0x1D};
struct ImageRange {
  uint32_t start = 0, end = 0;  // inclusive CPU addresses
};
struct ImagePpmBlock {
  ImageRange range;
  uint32_t storedChecksum = 0, computedChecksum = 0;
  bool checksumOk = false;
};
struct ImagePmmEntry {
  uint32_t start = 0, end = 0;
  uint8_t enableCode = 0, blockType = 0;
  uint16_t blockIndex = 0, beginStructure = 0, storedChecksum = 0, dataLength = 0,
           nextOffset = 0;
  uint16_t computedChecksum = 0;
  bool checksumOk = false;
};
struct ImagePmmBlock {
  ImageRange range;
  std::vector<ImagePmmEntry> entries;
};
struct ImageEepromBlock {
  ImageRange range;
  uint16_t checksum1Offset = 0x144, checksum2Offset = 0x27A, endSum = 0x1FE;
  uint16_t storedChecksum1 = 0, expectedChecksum1 = 0, storedChecksum2 = 0,
           expectedChecksum2 = 0;
  bool checksum1Ok = false, checksum2Ok = false;
  std::array<uint8_t, 6> imei{}, securityImei{};
  std::array<uint8_t, 3> securityCode{};
  std::string securityCodeText;
  bool imeiMirrorOk = false;
  bool hasPmmSecurityCode = false, pmmSecurityCodeOk = true;
};
struct ImageReport {
  std::vector<ImageRange> mcuBlocks;
  std::vector<ImagePpmBlock> ppmBlocks;
  std::vector<ImagePmmBlock> pmmBlocks;
  std::vector<ImageEepromBlock> eepromBlocks;
  uint32_t safeEnd = 0, endOfPpm = 0;
  uint16_t mcuChecksumStored = 0, mcuChecksumFooter = 0, mcuChecksumComputed = 0;
  bool footerFound = false, mcuChecksumOk = false;
  // NokiX kill_faid_check writes the 0xDEADFA1D sentinel into the flash
  // comparison literal and DSP FAID routine, and erases the four-byte
  // PPM-end flash seed. The MCU checksum header/footer still verify the
  // patched MCU bytes, so a real flasher or image fix must update them.
  // Its companion kill_mcu_check replaces the first MCU block entry with a
  // pseudo-block covering the stored checksum at 0x200022 and writes
  // 0xDEAD there; that patch genuinely bypasses the MCU checksum check.
  bool faidCheckKilled = false, mcuChecksumKilled = false, ppmEndChecksumKilled = false;
  bool mcuChecksumBypassed() const { return mcuChecksumKilled; }
  bool faidBypassed() const { return faidCheckKilled || mcuChecksumKilled; }
  std::vector<std::string> issues;
  bool ok() const { return issues.empty(); }
};
struct ImageRepairOptions {
  bool checksums = false, imeiMirror = false, securityCode = false, clearCounter = false;
};
struct ImageRepairResult {
  Bytes data;
  ImageReport before, after;
  std::vector<std::string> changes;
};
ImageReport analyzeImage(const Model& model, View image);
// Prefer the detected PPM footer. Use the selected exclusive CPU boundary
// for unrecognised custom firmware, then the board default.
std::optional<std::array<uint8_t, 4>> imageFlashSeed(const Model& model, View image,
                                                    const ImageReport& report,
                                                    uint32_t programEnd = 0);
std::optional<std::array<uint8_t, 4>> readImageFlashSeed(const Model& model, View image,
                                                        uint32_t programEnd = 0);
// Keep verified EEPROM checksums consistent when provisioning a settings copy.
void refreshEepromChecksums(Bytes& image, const ImageReport& before, uint32_t settingsStart);
std::vector<std::string> imageChecksumMismatches(const ImageReport& report);
ImageRepairResult repairImage(const Model& model, View image,
                                     const ImageRepairOptions& options);
void imageCommand(const Options& options, const Observer& obs);
}  // namespace dct3
