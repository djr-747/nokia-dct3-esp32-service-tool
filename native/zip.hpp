#pragma once
#include "core.hpp"
#include <string>
#include <vector>

namespace dct3 {
struct ZipEntry {
  std::string name;
  Bytes data;
};
// Minimal stored (uncompressed) ZIP archive writer and reader. The writer
// produces ordinary ZIP files readable by standard unzip tools; the reader
// accepts stored entries and rejects unsupported compression or corruption.
Bytes makeZip(const std::vector<ZipEntry>& entries);
std::vector<ZipEntry> readZip(View archive);
}  // namespace dct3
