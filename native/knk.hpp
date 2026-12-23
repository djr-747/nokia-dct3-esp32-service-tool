#pragma once
#include "app.hpp"

namespace dct3 {
// Legacy KNK container: a 16-byte little-endian header written by the
// older DCT3 tools, followed by flat flash bytes. The header records the
// CPU start address, whether the payload is partial or full flash, and an
// 8-bit complement checksum stored in the low byte of the final word.
inline constexpr uint32_t KnkHeaderId = 0x4b4f4e4b;
inline constexpr size_t KnkHeaderSize = 16;
enum class KnkKind : uint32_t { Partial = 1, Full = 2 };
struct KnkFile {
  uint32_t start = 0;
  KnkKind kind = KnkKind::Partial;
  Bytes data;
};
bool hasKnkHeader(View data);
KnkFile parseKnk(View data);
Bytes makeKnk(uint32_t start, KnkKind kind, View data);
std::string knkKindName(KnkKind kind);
void knkCommand(const Options& options, const Observer& obs);
}  // namespace dct3
