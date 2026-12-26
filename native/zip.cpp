#include "zip.hpp"
#include <algorithm>
#include <set>

namespace dct3 {
namespace {
void put16(Bytes& b, uint16_t v) {
  b.push_back(uint8_t(v));
  b.push_back(uint8_t(v >> 8));
}
void put32(Bytes& b, uint32_t v) {
  put16(b, uint16_t(v));
  put16(b, uint16_t(v >> 16));
}
uint16_t get16(View b, size_t& p) {
  require(p + 2 <= b.size(), "Truncated ZIP archive");
  uint16_t v = uint16_t(b[p]) | uint16_t(uint16_t(b[p + 1]) << 8);
  p += 2;
  return v;
}
uint32_t get32(View b, size_t& p) {
  require(p + 4 <= b.size(), "Truncated ZIP archive");
  uint32_t v = uint32_t(b[p]) | (uint32_t(b[p + 1]) << 8) | (uint32_t(b[p + 2]) << 16) |
               (uint32_t(b[p + 3]) << 24);
  p += 4;
  return v;
}
constexpr uint16_t DosDate = uint16_t(((2026 - 1980) << 9) | (12 << 5) | 24);
bool safeName(std::string_view name) {
  if (name.empty() || name.front() == '/' || name.find('\\') != std::string_view::npos) return false;
  size_t start = 0;
  while (start <= name.size()) {
    auto slash = name.find('/', start);
    auto part = name.substr(start, slash == std::string_view::npos ? name.size() - start : slash - start);
    if (part.empty() || part == "." || part == "..") return false;
    if (slash == std::string_view::npos) break;
    start = slash + 1;
  }
  return true;
}
}  // namespace

Bytes makeZip(const std::vector<ZipEntry>& entries) {
  require(entries.size() <= 65535, "Too many ZIP entries");
  std::vector<ZipEntry> sorted = entries;
  std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) {
    return a.name < b.name;
  });
  Bytes out;
  struct Central {
    std::string name;
    uint32_t crc, size, offset;
  };
  std::vector<Central> central;
  std::set<std::string> names;
  for (const auto& e : sorted) {
    require(safeName(e.name), "Unsafe ZIP entry name: " + e.name);
    require(names.insert(e.name).second, "Duplicate ZIP entry: " + e.name);
    require(e.data.size() <= 0xFFFFFFFFull && out.size() <= 0xFFFFFFFFull,
            "ZIP archive exceeds 32-bit limits");
    uint32_t crc32 = crc(e.data);
    uint32_t offset = uint32_t(out.size());
    put32(out, 0x04034b50);
    put16(out, 20);
    put16(out, 0);
    put16(out, 0);
    put16(out, 0);
    put16(out, DosDate);
    put32(out, crc32);
    put32(out, uint32_t(e.data.size()));
    put32(out, uint32_t(e.data.size()));
    put16(out, uint16_t(e.name.size()));
    put16(out, 0);
    out.insert(out.end(), e.name.begin(), e.name.end());
    append(out, View(e.data));
    central.push_back({e.name, crc32, uint32_t(e.data.size()), offset});
  }
  uint32_t cdOffset = uint32_t(out.size());
  for (const auto& e : central) {
    put32(out, 0x02014b50);
    put16(out, 20);
    put16(out, 20);
    put16(out, 0);
    put16(out, 0);
    put16(out, 0);
    put16(out, DosDate);
    put32(out, e.crc);
    put32(out, e.size);
    put32(out, e.size);
    put16(out, uint16_t(e.name.size()));
    put16(out, 0);
    put16(out, 0);
    put16(out, 0);
    put16(out, 0);
    put32(out, 0);
    put32(out, e.offset);
    out.insert(out.end(), e.name.begin(), e.name.end());
  }
  uint32_t cdSize = uint32_t(out.size()) - cdOffset;
  put32(out, 0x06054b50);
  put16(out, 0);
  put16(out, 0);
  put16(out, uint16_t(central.size()));
  put16(out, uint16_t(central.size()));
  put32(out, cdSize);
  put32(out, cdOffset);
  put16(out, 0);
  return out;
}

std::vector<ZipEntry> readZip(View archive) {
  require(archive.size() >= 22, "ZIP archive is too short");
  size_t eocd = std::string_view::npos;
  const size_t minPos = archive.size() > 65557 ? archive.size() - 65557 : 0;
  for (size_t p = archive.size() - 22;; --p) {
    if (archive[p] == 0x50 && archive[p + 1] == 0x4b && archive[p + 2] == 0x05 &&
        archive[p + 3] == 0x06) {
      size_t q = p + 4;
      uint16_t disk = get16(archive, q);
      uint16_t cdDisk = get16(archive, q);
      uint16_t diskCount = get16(archive, q);
      uint16_t count = get16(archive, q);
      uint32_t cdSize = get32(archive, q);
      uint32_t cdOffset = get32(archive, q);
      uint16_t comment = get16(archive, q);
      if (disk == 0 && cdDisk == 0 && diskCount == count && count != 0xFFFF &&
          cdSize != 0xFFFFFFFFu && cdOffset != 0xFFFFFFFFu && p + 22 + comment == archive.size()) {
        eocd = p;
        break;
      }
    }
    if (p == minPos) break;
  }
  require(eocd != std::string_view::npos, "ZIP end-of-central-directory record not found");
  size_t q = eocd + 4;
  (void)get16(archive, q);
  (void)get16(archive, q);
  (void)get16(archive, q);
  const uint16_t count = get16(archive, q);
  const uint32_t cdSize = get32(archive, q);
  const uint32_t cdOffset = get32(archive, q);
  require(size_t(cdOffset) + cdSize <= eocd, "Invalid ZIP central directory offset");
  std::vector<ZipEntry> out;
  std::set<std::string> names;
  size_t p = cdOffset;
  for (uint16_t i = 0; i < count; ++i) {
    require(p + 46 <= archive.size() && archive[p] == 0x50 && archive[p + 1] == 0x4b &&
                archive[p + 2] == 0x01 && archive[p + 3] == 0x02,
            "Invalid ZIP central directory entry");
    p += 4;
    (void)get16(archive, p);  // made by
    const uint16_t needed = get16(archive, p);
    const uint16_t flags = get16(archive, p);
    const uint16_t method = get16(archive, p);
    (void)get16(archive, p);  // time
    (void)get16(archive, p);  // date
    const uint32_t expectedCrc = get32(archive, p);
    const uint32_t compSize = get32(archive, p);
    const uint32_t uncompSize = get32(archive, p);
    const uint16_t nameLen = get16(archive, p);
    const uint16_t extraLen = get16(archive, p);
    const uint16_t commentLen = get16(archive, p);
    (void)get16(archive, p);  // disk
    (void)get16(archive, p);  // internal attr
    (void)get32(archive, p);  // external attr
    const uint32_t localOffset = get32(archive, p);
    require(needed <= 20 && flags == 0 && method == 0 && compSize == uncompSize &&
                compSize != 0xFFFFFFFFu && uncompSize != 0xFFFFFFFFu,
            "ZIP entry uses unsupported compression or flags");
    require(p + nameLen + extraLen + commentLen <= archive.size(), "Truncated ZIP entry name");
    std::string name(reinterpret_cast<const char*>(archive.data() + p), nameLen);
    p += nameLen + extraLen + commentLen;
    require(safeName(name), "Unsafe ZIP entry name: " + name);
    require(names.insert(name).second, "Duplicate ZIP entry: " + name);
    size_t h = localOffset;
    require(h + 30 <= archive.size() && archive[h] == 0x50 && archive[h + 1] == 0x4b &&
                archive[h + 2] == 0x03 && archive[h + 3] == 0x04,
            "Invalid ZIP local header for " + name);
    h += 4;
    (void)get16(archive, h);  // needed
    const uint16_t lflags = get16(archive, h);
    const uint16_t lmethod = get16(archive, h);
    (void)get16(archive, h);  // time
    (void)get16(archive, h);  // date
    const uint32_t lcrc = get32(archive, h);
    (void)get32(archive, h);  // comp size
    (void)get32(archive, h);  // uncomp size
    const uint16_t lnameLen = get16(archive, h);
    const uint16_t lextraLen = get16(archive, h);
    require(lflags == 0 && lmethod == 0 && lcrc == expectedCrc &&
                h + lnameLen + lextraLen + compSize <= archive.size(),
            "Invalid ZIP local entry for " + name);
    std::string lname(reinterpret_cast<const char*>(archive.data() + h), lnameLen);
    require(lname == name, "ZIP local name differs from central name");
    h += lnameLen + lextraLen;
    Bytes data(archive.begin() + ptrdiff_t(h), archive.begin() + ptrdiff_t(h + compSize));
    require(data.size() == uncompSize && crc(data) == expectedCrc,
            "ZIP entry CRC or size mismatch: " + name);
    out.push_back({std::move(name), std::move(data)});
  }
  require(p == size_t(cdOffset) + cdSize, "ZIP central directory size mismatch");
  return out;
}
}  // namespace dct3
