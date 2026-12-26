#include "imagecheck.hpp"
#include <algorithm>
#include <iomanip>
#include <sstream>

namespace dct3 {
namespace {
constexpr uint32_t BlockMagic = 0xF0F0FFF8u;
constexpr uint16_t PmmBlockStart = 0x55FFu;
constexpr uint16_t PmmEnd = 0xFFFFu;
constexpr uint8_t PmmSecurityCodeId = 0x4Au;
constexpr uint8_t PmmSecurityCounterId = 0x48u;
constexpr uint32_t PpmBlockHeader = 4;
constexpr uint32_t PmmFirstOffset = 0x20;

uint16_t be16(View data, size_t pos) {
  require(pos + 2 <= data.size(), "Image is truncated");
  return uint16_t((uint16_t(data[pos]) << 8) | data[pos + 1]);
}
uint32_t be32(View data, size_t pos) {
  require(pos + 4 <= data.size(), "Image is truncated");
  return (uint32_t(data[pos]) << 24) | (uint32_t(data[pos + 1]) << 16) |
         (uint32_t(data[pos + 2]) << 8) | data[pos + 3];
}
void put16(Bytes& data, size_t pos, uint16_t value) {
  require(pos + 2 <= data.size(), "Image is truncated");
  data[pos] = uint8_t(value >> 8);
  data[pos + 1] = uint8_t(value);
}
void put32(Bytes& data, size_t pos, uint32_t value) {
  require(pos + 4 <= data.size(), "Image is truncated");
  data[pos] = uint8_t(value >> 24);
  data[pos + 1] = uint8_t(value >> 16);
  data[pos + 2] = uint8_t(value >> 8);
  data[pos + 3] = uint8_t(value);
}
size_t offsetOf(uint32_t address) { return size_t(address - Base); }
ImageRange inclusiveRange(uint32_t start, uint32_t endExclusive) {
  return {start, endExclusive ? endExclusive - 1 : start};
}
bool magicAt(View image, uint32_t address, uint16_t blockType, const char* tag) {
  if (address < Base) return false;
  const size_t off = offsetOf(address);
  if (off + 16 > image.size()) return false;
  if (be32(image, off) != BlockMagic) return false;
  if (be16(image, off + 4) != blockType) return false;
  return std::equal(tag, tag + 4, image.begin() + ptrdiff_t(off + 6));
}
uint16_t sum16Words(View data, uint32_t start, uint32_t endInclusive) {
  if (start < Base || endInclusive < start) return 0;
  const size_t lo = offsetOf(start);
  const size_t hi = offsetOf(endInclusive);
  require(hi < data.size(), "Image range outside flash");
  uint16_t sum = 0;
  for (size_t i = lo; i + 1 <= hi; i += 2)
    sum = uint16_t(sum + uint16_t((uint16_t(data[i]) << 8) | data[i + 1]));
  return sum;
}
uint32_t sum32Words(View data, uint32_t start, uint32_t endInclusive) {
  if (start < Base || endInclusive < start) return 0;
  const size_t lo = offsetOf(start);
  const size_t hi = offsetOf(endInclusive);
  require(hi < data.size(), "Image range outside flash");
  uint32_t sum = 0;
  for (size_t i = lo; i + 3 <= hi; i += 4)
    sum += (uint32_t(data[i]) << 24) | (uint32_t(data[i + 1]) << 16) |
           (uint32_t(data[i + 2]) << 8) | data[i + 3];
  return sum;
}
uint16_t sum16Bytes(View data, size_t start, size_t length) {
  require(start + length <= data.size(), "Image range outside flash");
  uint16_t sum = 0;
  for (size_t i = 0; i < length; ++i) sum = uint16_t(sum + data[start + i]);
  return sum;
}
std::string securityCodeText(const std::array<uint8_t, 3>& code) {
  std::ostringstream out;
  out << std::uppercase << std::hex << std::setfill('0') << std::setw(2) << unsigned(code[0])
      << std::setw(2) << unsigned(code[1]) << std::setw(2) << unsigned(code[2]);
  auto text = out.str();
  return text.substr(0, 5);
}
std::vector<uint32_t> findBlockStarts(View image) {
  std::vector<uint32_t> result;
  for (size_t off = 0; off + 16 <= image.size(); off += 0x1000) {
    View imageView = image;
    const uint32_t address = Base + uint32_t(off);
    if (magicAt(imageView, address, 1, "EEPR") || magicAt(imageView, address, 2, "PMM\0"))
      result.push_back(address);
  }
  return result;
}
uint32_t nextBlockEnd(uint32_t start, const std::vector<uint32_t>& starts, uint32_t flashEnd) {
  for (uint32_t s : starts)
    if (s > start) return s;
  return flashEnd;
}

struct ParseContext {
  const Model& model;
  View image;
  ImageReport report;
  uint32_t flashEnd = 0;
  std::vector<uint32_t> blockStarts;
};

void parseMcu(ParseContext& ctx) {
  const auto& image = ctx.image;
  require(image.size() >= 128, "Image is too small for the MCU header");
  static constexpr std::array<uint8_t, 6> killedMcuEntry = {0x20, 0x00, 0x22,
                                                            0x20, 0x00, 0x23};
  const bool killedMcu =
      be16(image, 0x22) == 0xDEADu &&
      std::equal(killedMcuEntry.begin(), killedMcuEntry.end(), image.begin() + 0x24);
  ctx.report.mcuChecksumKilled = killedMcu;
  const uint32_t headerEnd = killedMcu ? Base + 0x24 : (be32(image, 0x24) >> 8);
  require(headerEnd > Base && headerEnd <= Base + uint32_t(image.size()),
          "Invalid first MCU block address");
  ctx.report.mcuBlocks.push_back(inclusiveRange(Base, headerEnd));
  uint32_t endOfMcu = headerEnd - 1;
  for (size_t i = 0;; ++i) {
    const size_t off = 0x24 + i * 6;
    require(off + 6 <= image.size(), "MCU block table is truncated");
    const uint32_t start = be32(image, off) >> 8;
    const uint32_t end = be32(image, off + 3) >> 8;
    if (start == 0xFFFFFFu || end == 0xFFFFFFu) break;
    // kill_mcu_check overwrites the first real block entry with a
    // pseudo-block [0x200022..0x200023] covering the stored checksum.
    // Ignore that entry; any later real entries remain in their slots.
    if (killedMcu && i == 0 && start == Base + 0x22 && end == Base + 0x23) continue;
    require(start >= Base && start <= end && end < ctx.flashEnd, "Invalid MCU block range");
    ctx.report.mcuBlocks.push_back({start, end});
    endOfMcu = end;
    if (i > 64) throw Error("Too many MCU blocks");
  }
  // Knoklin probes for a hidden tail block if the PPM marker is later than the table end.
  const uint32_t mcuEnd = endOfMcu;
  uint32_t ppmPattern = (mcuEnd & 0xFF0000u) - 2;
  bool foundPpm = false;
  while (ppmPattern < ctx.flashEnd) {
    const size_t off = offsetOf(ppmPattern);
    if (off + 128 <= image.size()) {
      for (size_t j = 0; j + 6 <= 128; ++j) {
        if (image[off + j] == 0xFF && image[off + j + 1] == 0xFF &&
            image[off + j + 2] == 'P' && image[off + j + 3] == 'P' &&
            image[off + j + 4] == 'M' && image[off + j + 5] == 0) {
          foundPpm = true;
          const uint32_t pp = ppmPattern + uint32_t(j);
          const uint32_t realEnd = pp + 1;
          if (realEnd != mcuEnd) {
            require(realEnd > mcuEnd, "Invalid hidden MCU block");
            ctx.report.mcuBlocks.push_back({mcuEnd + 1, realEnd});
            endOfMcu = realEnd;
          }
          break;
        }
      }
    }
    if (foundPpm) break;
    ppmPattern += 0x1000;
  }
  require(!ctx.report.mcuBlocks.empty(), "Legacy MCU block missing");
  // NokiX kill_faid_check stores this sentinel in the flash-seed
  // comparison literal. The sentinel can live anywhere in the MCU blocks.
  const uint32_t scanStart = ctx.report.mcuBlocks.size() > 1 ? ctx.report.mcuBlocks[1].start
                                                             : Base + 0x40;
  if (endOfMcu >= scanStart) {
    const size_t begin = offsetOf(scanStart), end = offsetOf(endOfMcu) + 1;
    if (end >= KilledFaidFlashSeed.size())
      for (size_t pos = begin; pos + KilledFaidFlashSeed.size() <= end; pos += 2)
        if (std::equal(KilledFaidFlashSeed.begin(), KilledFaidFlashSeed.end(),
                       image.begin() + pos)) {
          ctx.report.faidCheckKilled = true;
          break;
        }
  }
  ctx.report.mcuChecksumStored = be16(image, 0x22);
  const uint32_t sumStart = ctx.report.mcuBlocks.size() > 1 ? ctx.report.mcuBlocks[1].start
                                                            : ctx.report.mcuBlocks[0].start;
  ctx.report.mcuChecksumComputed = sum16Words(image, sumStart, endOfMcu);
}

void parsePpm(ParseContext& ctx) {
  const auto& image = ctx.image;
  const uint32_t ppmStart = ctx.report.mcuBlocks.back().end + 1;
  require(ppmStart >= Base && offsetOf(ppmStart) + 44 <= image.size(), "PPM header missing");
  const size_t ppmOff = offsetOf(ppmStart);
  require(std::equal(image.begin() + ptrdiff_t(ppmOff), image.begin() + ptrdiff_t(ppmOff + 4),
                     "PPM\0"),
          "PPM marker missing");
  uint32_t blockStart = ppmStart + 44;
  for (unsigned index = 0; index < 64; ++index) {
    require(blockStart >= Base && offsetOf(blockStart) + 24 <= image.size(),
            "PPM block header missing");
    const size_t off = offsetOf(blockStart);
    const uint32_t next = be32(image, off + 20);
    const uint32_t count = be32(image, off + 4);
    const uint32_t stored = be32(image, off);
    require(count >= PpmBlockHeader + 4 && blockStart + count <= ctx.flashEnd,
            "Invalid PPM block size");
    if (next == 0) break;  // trailing sentinel block is not part of the checked set
    ImagePpmBlock block;
    block.range = inclusiveRange(blockStart, blockStart + count);
    block.storedChecksum = stored;
    block.computedChecksum = sum32Words(image, blockStart + PpmBlockHeader,
                                        blockStart + count - 1);
    block.checksumOk = block.storedChecksum == block.computedChecksum;
    if (!block.checksumOk)
      ctx.report.issues.push_back("PPM block 0x" + hex(block.range.start) +
                                  " checksum stored " + hex(block.storedChecksum, 8) +
                                  " expected " + hex(block.computedChecksum, 8));
    ctx.report.ppmBlocks.push_back(block);
    blockStart += count;
  }
  require(!ctx.report.ppmBlocks.empty(), "No PPM blocks found");
  ctx.report.safeEnd = ctx.report.ppmBlocks.back().range.end;
  // Search for the six-byte MCU footer at the end of the PPM area.
  uint32_t ptr = (ctx.report.safeEnd & 0xFF0000u) + 0x80000u - 6;
  if (ptr > ctx.flashEnd) ptr = ctx.flashEnd - 6;
  const uint32_t mcuEndStart = ctx.report.mcuBlocks.back().end + 1;
  while (ptr > mcuEndStart && ptr >= Base + 6) {
    if (be16(image, offsetOf(ptr)) == ctx.report.mcuChecksumStored) {
      ctx.report.footerFound = true;
      ctx.report.mcuChecksumFooter = be16(image, offsetOf(ptr));
      ctx.report.endOfPpm = ptr + 6;
      break;
    }
    if (ptr < 0x10000 + mcuEndStart) break;
    ptr -= 0x10000;
  }
  if (!ctx.report.footerFound) {
    if (!ctx.report.mcuChecksumBypassed())
      ctx.report.issues.push_back("MCU/PPM end footer not found");
    // kill_mcu_check points the checksum reader at 0x200022 and removes
    // the end footer. The real settings/NOR boundary still gives the PPM
    // end used by the image layout.
    ctx.report.endOfPpm = ctx.model.settings ? ctx.model.settings
                                             : Base + uint32_t(image.size());
  } else if (ctx.report.mcuChecksumFooter != ctx.report.mcuChecksumStored &&
             !ctx.report.mcuChecksumBypassed()) {
    ctx.report.issues.push_back("MCU footer checksum mismatch");
  }
  if (ctx.report.faidCheckKilled && ctx.report.endOfPpm >= Base + 4) {
    static constexpr std::array<uint8_t, 4> erased = {0xFF, 0xFF, 0xFF, 0xFF};
    const size_t off = offsetOf(ctx.report.endOfPpm - 4);
    if (off + 4 <= image.size() &&
        std::equal(erased.begin(), erased.end(), image.begin() + off))
      ctx.report.ppmEndChecksumKilled = true;
  }
  ctx.report.mcuChecksumOk = ctx.report.mcuChecksumStored == ctx.report.mcuChecksumComputed;
  if (!ctx.report.mcuChecksumOk && !ctx.report.mcuChecksumBypassed())
    ctx.report.issues.push_back("MCU checksum stored " + hex(ctx.report.mcuChecksumStored, 4) +
                                " expected " + hex(ctx.report.mcuChecksumComputed, 4));
}

void parsePmmEntry(ParseContext& ctx, ImagePmmBlock& block, size_t dataOff, size_t blockOff,
                   uint16_t offset) {
  const size_t pos = blockOff + offset;
  require(pos + 12 <= dataOff, "PMM entry outside block");
  ImagePmmEntry entry;
  entry.start = block.range.start + offset;
  entry.end = entry.start + 12 + uint16_t((uint16_t(ctx.image[pos + 8]) << 8) | ctx.image[pos + 9]) - 1;
  entry.enableCode = ctx.image[pos];
  entry.blockType = ctx.image[pos + 1];
  entry.blockIndex = be16(ctx.image, pos + 2);
  entry.beginStructure = be16(ctx.image, pos + 4);
  entry.storedChecksum = be16(ctx.image, pos + 6);
  entry.dataLength = be16(ctx.image, pos + 8);
  entry.nextOffset = be16(ctx.image, pos + 10);
  require(uint32_t(pos) + 12 + entry.dataLength <= blockOff + (block.range.end - block.range.start + 1),
          "PMM entry data outside block");
  entry.computedChecksum = sum16Bytes(ctx.image, pos + 12, entry.dataLength);
  entry.checksumOk = entry.storedChecksum == entry.computedChecksum;
  if (!entry.checksumOk)
    ctx.report.issues.push_back("PMM entry 0x" + hex(entry.start) + " checksum stored " +
                                hex(entry.storedChecksum, 4) + " expected " +
                                hex(entry.computedChecksum, 4));
  block.entries.push_back(entry);
}

void parsePmmBlocks(ParseContext& ctx) {
  const auto& starts = ctx.blockStarts;
  for (uint32_t start : starts) {
    if (!magicAt(ctx.image, start, 2, "PMM\0")) continue;
    const uint32_t endExclusive = nextBlockEnd(start, starts, ctx.flashEnd);
    if (endExclusive <= start) continue;
    ImagePmmBlock block{inclusiveRange(start, endExclusive), {}};
    const size_t blockOff = offsetOf(start);
    const size_t blockEnd = offsetOf(endExclusive);
    uint16_t offset = PmmFirstOffset;
    for (unsigned i = 0; i < 512; ++i) {
      if (offset == 0) break;
      const size_t pos = blockOff + offset;
      require(pos + 12 <= blockEnd, "PMM chain went outside block");
      const uint16_t begin = be16(ctx.image, pos + 4);
      if (begin == PmmEnd) break;
      if (begin != PmmBlockStart) break;
      parsePmmEntry(ctx, block, blockEnd, blockOff, offset);
      offset = be16(ctx.image, pos + 10);
    }
    ctx.report.pmmBlocks.push_back(std::move(block));
  }
}

uint16_t firstEepromSum(View data, const ImageEepromBlock& block) {
  return sum16Bytes(data, offsetOf(block.range.start) + 0x26, block.checksum1Offset - 0x26 - 1);
}
uint16_t secondEepromSum(View data, const ImageEepromBlock& block) {
  const size_t first = block.checksum1Offset + 2;
  return uint16_t(sum16Bytes(data, offsetOf(block.range.start) + first,
                              block.checksum2Offset - first - 1) - block.endSum);
}
void parseEepromBlocks(ParseContext& ctx) {
  const auto& starts = ctx.blockStarts;
  const bool nse5 = std::string_view(ctx.model.product) == "NSE-5";
  for (uint32_t start : starts) {
    if (!magicAt(ctx.image, start, 1, "EEPR")) continue;
    const uint32_t endExclusive = nextBlockEnd(start, starts, ctx.flashEnd);
    if (endExclusive <= start) continue;
    ImageEepromBlock block;
    block.range = inclusiveRange(start, endExclusive);
    block.checksum1Offset = nse5 ? 0x64 : 0x144;
    block.checksum2Offset = nse5 ? 0x18A : 0x27A;
    block.endSum = nse5 ? 0x00 : 0x1FE;
    const size_t off = offsetOf(start);
    const size_t len = offsetOf(endExclusive) - off;
    require(len >= size_t(block.checksum2Offset + 2 + 8), "EEPROM block too short");
    block.storedChecksum1 = be16(ctx.image, off + block.checksum1Offset);
    block.expectedChecksum1 = firstEepromSum(ctx.image, block);
    block.checksum1Ok = block.storedChecksum1 == block.expectedChecksum1;
    if (!block.checksum1Ok)
      ctx.report.issues.push_back("EEPROM block 0x" + hex(start) + " checksum 1 stored " +
                                  hex(block.storedChecksum1, 4) + " expected " +
                                  hex(block.expectedChecksum1, 4));
    block.storedChecksum2 = be16(ctx.image, off + block.checksum2Offset);
    block.expectedChecksum2 = secondEepromSum(ctx.image, block);
    block.checksum2Ok = block.storedChecksum2 == block.expectedChecksum2;
    if (!block.checksum2Ok)
      ctx.report.issues.push_back("EEPROM block 0x" + hex(start) + " checksum 2 stored " +
                                  hex(block.storedChecksum2, 4) + " expected " +
                                  hex(block.expectedChecksum2, 4));
    std::copy_n(ctx.image.begin() + ptrdiff_t(off + 0x32), 6, block.imei.begin());
    for (size_t i = 0; i < 6; ++i)
      block.securityImei[i] = uint8_t(ctx.image[off + 0x162 + i] ^ 0x65u);
    std::copy_n(ctx.image.begin() + ptrdiff_t(off + 0x136), 3, block.securityCode.begin());
    block.securityCodeText = securityCodeText(block.securityCode);
    block.imeiMirrorOk = block.securityImei == block.imei;
    if (!block.imeiMirrorOk)
      ctx.report.issues.push_back("EEPROM block 0x" + hex(start) + " security IMEI mirror mismatch");
    for (const auto& pmm : ctx.report.pmmBlocks) {
      for (const auto& entry : pmm.entries) {
        if (entry.blockType != PmmSecurityCodeId) continue;
        block.hasPmmSecurityCode = true;
        if (entry.dataLength != 6) {
          ctx.report.issues.push_back("PMM security code entry 0x" + hex(entry.start) +
                                      " has invalid length");
          block.pmmSecurityCodeOk = false;
          continue;
        }
        const size_t pos = offsetOf(entry.start) + 12;
        std::string stored(reinterpret_cast<const char*>(ctx.image.data() + pos), 6);
        while (!stored.empty() && stored.back() == '\0') stored.pop_back();
        if (stored != block.securityCodeText) {
          block.pmmSecurityCodeOk = false;
          ctx.report.issues.push_back("PMM security code entry 0x" + hex(entry.start) +
                                      " is " + stored + " expected " + block.securityCodeText);
        }
      }
    }
    ctx.report.eepromBlocks.push_back(block);
  }
}
}  // namespace

void refreshEepromChecksums(Bytes& image, const ImageReport& before, uint32_t settingsStart) {
  // A provision must leave unrelated MCU/PPM/PMM data and pre-existing
  // mismatches alone. An explicit image repair can handle those separately.
  for (const auto& block : before.eepromBlocks) {
    if (block.range.start < settingsStart) continue;
    const size_t off = offsetOf(block.range.start);
    if (block.checksum1Ok && be16(image, off + block.checksum1Offset) == block.storedChecksum1)
      put16(image, off + block.checksum1Offset, firstEepromSum(image, block));
    if (block.checksum2Ok && be16(image, off + block.checksum2Offset) == block.storedChecksum2)
      put16(image, off + block.checksum2Offset, secondEepromSum(image, block));
  }
}

ImageReport analyzeImage(const Model& model, View image) {
  require(image.size() == model.end() - Base, "Image size must match the selected model");
  ParseContext ctx{model, image, {}, Base + uint32_t(image.size()), {}};
  ctx.blockStarts = findBlockStarts(image);
  parseMcu(ctx);
  parsePpm(ctx);
  parsePmmBlocks(ctx);
  parseEepromBlocks(ctx);
  return std::move(ctx.report);
}

std::optional<std::array<uint8_t, 4>> imageFlashSeed(const Model& model, View image,
                                                    const ImageReport& report,
                                                    uint32_t programEnd) {
  if (report.faidCheckKilled) return KilledFaidFlashSeed;
  const auto end = report.footerFound ? report.endOfPpm : programEnd ? programEnd : model.settings;
  if (end < Base + 4 || end - Base > image.size()) return {};
  const auto bytes = image.subspan(end - Base - 4, 4);
  if (std::all_of(bytes.begin(), bytes.end(), [](auto b) { return b == 0xff; }) ||
      std::all_of(bytes.begin(), bytes.end(), [](auto b) { return b == 0; }))
    return {};
  std::array<uint8_t, 4> seed{};
  std::copy(bytes.begin(), bytes.end(), seed.begin());
  return seed;
}

std::optional<std::array<uint8_t, 4>> readImageFlashSeed(const Model& model, View image,
                                                        uint32_t programEnd) {
  checkSize(model, image);
  ImageReport report;
  try {
    report = analyzeImage(model, image);
  } catch (const Error&) {
    // A custom image may have a valid seed without a recognised MCU header.
  }
  return imageFlashSeed(model, image, report, programEnd);
}

std::vector<std::string> imageChecksumMismatches(const ImageReport& report) {
  std::vector<std::string> out;
  if (!report.mcuChecksumOk && !report.mcuChecksumBypassed())
    out.push_back("MCU checksum stored " + hex(report.mcuChecksumStored, 4) + " expected " +
                  hex(report.mcuChecksumComputed, 4));
  if (!report.footerFound && !report.mcuChecksumBypassed())
    out.push_back("MCU/PPM end footer not found");
  else if (report.footerFound && report.mcuChecksumFooter != report.mcuChecksumStored &&
           !report.mcuChecksumBypassed())
    out.push_back("MCU footer checksum mismatch");
  for (const auto& block : report.ppmBlocks)
    if (!block.checksumOk)
      out.push_back("PPM block 0x" + hex(block.range.start) + " checksum stored " +
                    hex(block.storedChecksum, 8) + " expected " + hex(block.computedChecksum, 8));
  for (const auto& block : report.eepromBlocks) {
    if (!block.checksum1Ok)
      out.push_back("EEPROM block 0x" + hex(block.range.start) + " checksum 1 stored " +
                    hex(block.storedChecksum1, 4) + " expected " +
                    hex(block.expectedChecksum1, 4));
    if (!block.checksum2Ok)
      out.push_back("EEPROM block 0x" + hex(block.range.start) + " checksum 2 stored " +
                    hex(block.storedChecksum2, 4) + " expected " +
                    hex(block.expectedChecksum2, 4));
  }
  for (const auto& block : report.pmmBlocks)
    for (const auto& entry : block.entries)
      if (!entry.checksumOk)
        out.push_back("PMM entry 0x" + hex(entry.start) + " checksum stored " +
                      hex(entry.storedChecksum, 4) + " expected " +
                      hex(entry.computedChecksum, 4));
  return out;
}

ImageRepairResult repairImage(const Model& model, View image,
                                     const ImageRepairOptions& options) {
  ImageRepairResult result;
  result.before = analyzeImage(model, image);
  require(!result.before.mcuBlocks.empty() && !result.before.ppmBlocks.empty(),
          "Cannot repair an unrecognised image");
  result.data.assign(image.begin(), image.end());
  auto& out = result.data;
  auto changed = [&](const std::string& text) { result.changes.push_back(text); };
  (void)model;
  bool eepromMutation = false;

  if (options.imeiMirror) {
    for (const auto& block : result.before.eepromBlocks) {
      const size_t off = offsetOf(block.range.start);
      bool differs = false;
      for (size_t i = 0; i < 6; ++i)
        if (out[off + 0x162 + i] != uint8_t(out[off + 0x32 + i] ^ 0x65u)) differs = true;
      if (!differs) continue;
      for (size_t i = 0; i < 6; ++i) out[off + 0x162 + i] = uint8_t(out[off + 0x32 + i] ^ 0x65u);
      eepromMutation = true;
      changed("EEPROM 0x" + hex(block.range.start) + " security IMEI mirror repaired");
    }
  }

  auto repairedPmmData = [&](uint32_t entryStart, uint8_t* data, uint16_t length) {
    const size_t pos = offsetOf(entryStart) + 6;
    put16(out, pos, sum16Bytes(out, offsetOf(entryStart) + 12, length));
    (void)data;
  };

  if (options.securityCode || options.clearCounter) {
    for (const auto& block : result.before.eepromBlocks) {
      if (options.securityCode && !block.pmmSecurityCodeOk) {
        const size_t eepromOff = offsetOf(block.range.start);
        std::array<uint8_t, 6> expected{};
        const auto text = block.securityCodeText;
        for (size_t i = 0; i < 5; ++i) expected[i] = uint8_t(text[i]);
        expected[5] = 0;
        for (const auto& pmm : result.before.pmmBlocks) {
          for (const auto& entry : pmm.entries) {
            if (entry.blockType != PmmSecurityCodeId || entry.dataLength != 6) continue;
            const size_t pos = offsetOf(entry.start) + 12;
            if (std::equal(expected.begin(), expected.end(), out.begin() + ptrdiff_t(pos))) continue;
            std::copy(expected.begin(), expected.end(), out.begin() + ptrdiff_t(pos));
            changed("PMM entry 0x" + hex(entry.start) + " security code set to " + text);
            repairedPmmData(entry.start, out.data() + pos, entry.dataLength);
          }
        }
        (void)eepromOff;
      }
    }
    if (options.clearCounter) {
      for (const auto& pmm : result.before.pmmBlocks) {
        for (const auto& entry : pmm.entries) {
          if (entry.blockType != PmmSecurityCounterId) continue;
          require(entry.dataLength == 1, "Invalid PMM security counter entry length");
          const size_t pos = offsetOf(entry.start) + 12;
          if (out[pos] == 0) continue;
          out[pos] = 0;
          changed("PMM entry 0x" + hex(entry.start) + " security counter cleared");
          repairedPmmData(entry.start, out.data() + pos, entry.dataLength);
        }
      }
    }
  }

  if (options.checksums) {
    for (const auto& block : result.before.ppmBlocks) {
      const auto computed = sum32Words(out, block.range.start + PpmBlockHeader, block.range.end);
      const size_t pos = offsetOf(block.range.start);
      if (be32(out, pos) == computed) continue;
      put32(out, pos, computed);
      changed("PPM block 0x" + hex(block.range.start) + " checksum updated to " +
              hex(computed, 8));
    }
    if (result.before.mcuBlocks.size() > 1 && !result.before.mcuChecksumBypassed()) {
      const auto start = result.before.mcuBlocks[1].start;
      const auto end = result.before.mcuBlocks.back().end;
      const auto computed = sum16Words(out, start, end);
      if (be16(out, 0x22) != computed) {
        put16(out, 0x22, computed);
        changed("MCU header checksum updated to " + hex(computed, 4));
      }
      if (result.before.footerFound && result.before.endOfPpm >= Base + 6) {
        const size_t footer = offsetOf(result.before.endOfPpm - 6);
        if (be16(out, footer) != computed) {
          put16(out, footer, computed);
          changed("MCU footer checksum updated to " + hex(computed, 4));
        }
      }
    }
    for (const auto& block : result.before.eepromBlocks) {
      const size_t off = offsetOf(block.range.start);
      const uint16_t c1 = firstEepromSum(out, block);
      if (be16(out, off + block.checksum1Offset) != c1) {
        put16(out, off + block.checksum1Offset, c1);
        changed("EEPROM block 0x" + hex(block.range.start) + " checksum 1 updated to " +
                hex(c1, 4));
      }
      const uint16_t c2 = secondEepromSum(out, block);
      if (be16(out, off + block.checksum2Offset) != c2) {
        put16(out, off + block.checksum2Offset, c2);
        changed("EEPROM block 0x" + hex(block.range.start) + " checksum 2 updated to " +
                hex(c2, 4));
      }
    }
    for (const auto& pmm : result.before.pmmBlocks) {
      for (const auto& entry : pmm.entries) {
        const uint16_t sum = sum16Bytes(out, offsetOf(entry.start) + 12, entry.dataLength);
        if (be16(out, offsetOf(entry.start) + 6) == sum) continue;
        put16(out, offsetOf(entry.start) + 6, sum);
        changed("PMM entry 0x" + hex(entry.start) + " checksum updated to " + hex(sum, 4));
      }
    }
  } else {
    // Any PMM data edits above keep their entry checksums coherent even when
    // the caller asked for a narrower repair.
    for (const auto& pmm : result.before.pmmBlocks)
      for (const auto& entry : pmm.entries) {
        const uint16_t sum = sum16Bytes(out, offsetOf(entry.start) + 12, entry.dataLength);
        if (be16(out, offsetOf(entry.start) + 6) != sum)
          put16(out, offsetOf(entry.start) + 6, sum);
      }
    if (eepromMutation) {
      for (const auto& block : result.before.eepromBlocks) {
        const size_t off = offsetOf(block.range.start);
        const uint16_t c1 = firstEepromSum(out, block);
        put16(out, off + block.checksum1Offset, c1);
        const uint16_t c2 = secondEepromSum(out, block);
        put16(out, off + block.checksum2Offset, c2);
      }
    }
  }
  result.after = analyzeImage(model, result.data);
  return result;
}

void imageCommand(const Options& options, const Observer& obs) {
  require(!options.files.empty() && options.files.size() == 1,
          "Supply one flash image");
  require(options.request.model, "Select a model with --model");
  const auto& model = *options.request.model;
  const auto image = readFile(options.files.front(), model.end() - Base);
  const auto report = analyzeImage(model, image);
  auto printReport = [&](const ImageReport& r) {
    std::string mcuState = r.mcuChecksumOk ? "  OK" : "  MISMATCH";
    if (r.mcuChecksumKilled) mcuState = "  BYPASSED (NokiX kill_mcu_check)";
    else if (r.faidCheckKilled) mcuState += "  FAID bypass (NokiX kill_faid_check)";
    obs.say("MCU blocks " + std::to_string(r.mcuBlocks.size()) + "  checksum stored " +
            hex(r.mcuChecksumStored, 4) + " computed " + hex(r.mcuChecksumComputed, 4) + mcuState);
    obs.say("End of PPM " + hex(r.endOfPpm) +
            (r.footerFound ? "" : r.mcuChecksumBypassed() ? "  footer bypassed"
                                                           : "  footer missing") +
            (r.ppmEndChecksumKilled ? "  end checksum erased" : ""));
    for (const auto& block : r.ppmBlocks)
      obs.say("PPM " + hex(block.range.start) + "-" + hex(block.range.end) + "  checksum " +
              hex(block.storedChecksum, 8) +
              (block.checksumOk ? "  OK" : "  expected " + hex(block.computedChecksum, 8)));
    for (const auto& block : r.eepromBlocks) {
      obs.say("EEPROM " + hex(block.range.start) + "-" + hex(block.range.end) + "  checksum1 " +
              hex(block.storedChecksum1, 4) + (block.checksum1Ok ? " OK" : " MISMATCH") +
              "  checksum2 " + hex(block.storedChecksum2, 4) +
              (block.checksum2Ok ? " OK" : " MISMATCH"));
      obs.say("  IMEI " + encode(View(block.imei.data(), block.imei.size())) + "  security IMEI " +
              encode(View(block.securityImei.data(), block.securityImei.size())) +
              (block.imeiMirrorOk ? "  OK" : "  MISMATCH") + "  security code " +
              block.securityCodeText);
    }
    for (const auto& block : r.pmmBlocks)
      obs.say("PMM " + hex(block.range.start) + "-" + hex(block.range.end) + "  entries " +
              std::to_string(block.entries.size()));
    for (const auto& issue : r.issues) obs.say("Issue: " + issue);
  };
  printReport(report);
  if (options.imageAction == "check") {
    require(report.ok(), "Image checks did not all pass");
    return;
  }
  ImageRepairOptions repair;
  repair.checksums = options.imageChecksums;
  repair.imeiMirror = options.imageImei;
  repair.securityCode = options.imageSeccode;
  repair.clearCounter = options.imageClearCounter;
  if (!repair.checksums && !repair.imeiMirror && !repair.securityCode && !repair.clearCounter) {
    repair.checksums = repair.imeiMirror = repair.securityCode = true;
  }
  require(!options.output.empty(), "Supply -o FILE for image fix");
  const auto fixed = repairImage(model, image, repair);
  for (const auto& change : fixed.changes) obs.say("Fixed: " + change);
  saveNew(options.output, fixed.data);
  obs.say("Saved " + pathText(options.output) + "  SHA-256 " + hash(fixed.data));
  if (!fixed.after.ok()) printReport(fixed.after);
}
}  // namespace dct3
