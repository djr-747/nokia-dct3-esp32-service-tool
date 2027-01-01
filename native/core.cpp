#include "core.hpp"
#include "bench.hpp"
#include <algorithm>
#include <bit>
#include <cctype>
#include <charconv>
#include <cstdio>
#include <fstream>
#include <system_error>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif
namespace dct3 {
void require(bool ok, const std::string& message) {
  if (!ok) throw Error(message);
}
std::string quantity(size_t count, std::string_view unit, std::string_view suffix) {
  auto result = std::to_string(count) + " ";
  result += unit;
  if (count != 1) result += suffix;
  return result;
}
std::string lower(std::string s) {
  for (char& c : s) c = char(std::tolower((unsigned char)c));
  return s;
}
std::string hex(uint32_t n, unsigned width) {
  char buf[16];
  std::snprintf(buf, sizeof buf, "%0*X", int(std::min(8u, width)), unsigned(n));
  return buf;
}
std::string encode(View d) {
  static const char table[] = "0123456789abcdef";
  std::string out(d.size() * 2, '0');
  for (size_t i = 0; i < d.size(); ++i) {
    out[2 * i] = table[d[i] >> 4];
    out[2 * i + 1] = table[d[i] & 15];
  }
  return out;
}
uint32_t number(std::string_view text, int base) {
  if (text.starts_with("0x") || text.starts_with("0X")) {
    text.remove_prefix(2);
    base = 16;
  }
  uint32_t n = 0;
  auto result = std::from_chars(text.data(), text.data() + text.size(), n, base);
  require(result.ec == std::errc{} && result.ptr == text.data() + text.size(),
          "Invalid number '" + std::string(text) + "'");
  return n;
}
Bytes decode(std::string_view text) {
  require(text.size() % 2 == 0, "Odd number of hex digits");
  Bytes out;
  out.reserve(text.size() / 2);
  for (size_t i = 0; i < text.size(); i += 2) out.push_back(uint8_t(number(text.substr(i, 2), 16)));
  return out;
}
uint32_t be(View data, size_t pos, unsigned width) {
  require(width <= 4 && pos <= data.size() && width <= data.size() - pos, "Truncated integer");
  uint32_t n = 0;
  for (unsigned i = 0; i < width; ++i) n = n * 256 + data[pos + i];
  return n;
}
void add32(Bytes& b, uint32_t n) {
  for (int i = 24; i >= 0; i -= 8) b.push_back(uint8_t(n >> i));
}
void append(Bytes& b, View d) { b.insert(b.end(), d.begin(), d.end()); }
uint32_t crc(View data) {
  static const auto tab = [] {
    std::array<uint32_t, 256> t{};
    for (unsigned i = 0; i < t.size(); ++i) {
      uint32_t c = i;
      for (int k = 0; k < 8; k++) c = (c >> 1) ^ ((c & 1) ? 0xedb88320U : 0);
      t[i] = c;
    }
    return t;
  }();
  uint32_t c = ~0U;
  for (auto byte : data) c = (c >> 8) ^ tab[(c ^ byte) & 255];
  return ~c;
}
// FIPS 180-4 SHA-256, kept local so no OpenSSL or OS-specific hash provider
// is required. The test suite compares these digests with independent tools.
Digest sha(View data) {
  using std::rotr;
  static constexpr uint32_t k[] = {
      0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4,
      0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe,
      0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f,
      0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7,
      0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc,
      0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
      0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116,
      0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
      0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7,
      0xc67178f2};
  std::array<uint32_t, 8> h = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                               0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
  auto compress = [&](const uint8_t* p) {
    uint32_t w[64];
    for (unsigned i = 0; i < 16; ++i, p += 4)
      w[i] = uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
    for (unsigned i = 16; i < 64; ++i) {
      auto a = w[i - 15], b = w[i - 2];
      w[i] = w[i - 16] + (rotr(a, 7) ^ rotr(a, 18) ^ (a >> 3)) + w[i - 7] +
             (rotr(b, 17) ^ rotr(b, 19) ^ (b >> 10));
    }
    auto [a, b, c, d, e, f, g, x] = h;
    for (unsigned i = 0; i < 64; ++i) {
      uint32_t t =
          x + (rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25)) + ((e & f) ^ (~e & g)) + k[i] + w[i];
      uint32_t u = (rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
      x = g;
      g = f;
      f = e;
      e = d + t;
      d = c;
      c = b;
      b = a;
      a = t + u;
    }
    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
    h[4] += e;
    h[5] += f;
    h[6] += g;
    h[7] += x;
  };
  const auto len = uint64_t(data.size()) * 8;
  while (data.size() >= 64) {
    compress(data.data());
    data = data.subspan(64);
  }
  uint8_t last[128] = {};
  std::copy(data.begin(), data.end(), last);
  last[data.size()] = 0x80;
  size_t count = data.size() < 56 ? 64 : 128;
  for (unsigned i = 0; i < 8; ++i) last[count - 1 - i] = uint8_t(len >> (8 * i));
  compress(last);
  if (count == 128) compress(last + 64);
  Digest out{};
  for (unsigned i = 0; i < 32; ++i) out[i] = uint8_t(h[i / 4] >> (24 - 8 * (i % 4)));
  return out;
}
std::string pathText(const fs::path& path) {
  auto s = path.u8string();
  return {reinterpret_cast<const char*>(s.data()), s.size()};
}
fs::path fromText(const std::string& text) {
  return fs::path(std::u8string(text.begin(), text.end()));
}
Bytes readFile(const fs::path& path, size_t expected) {
  require(fs::is_regular_file(path), "Not a regular file: " + pathText(path));
  const auto size = fs::file_size(path);
  require(size && size <= 32 * MiB && (!expected || size == expected),
          "Invalid file size " + std::to_string(size) + " for " + pathText(path));
  std::ifstream f(path, std::ios::binary);
  Bytes data(size, 0);
  require(bool(f.read(reinterpret_cast<char*>(data.data()), std::streamsize(size))) &&
              f.peek() == std::char_traits<char>::eof(),
          "Short read or changing file: " + pathText(path));
  return data;
}
void saveNew(const fs::path& path, View data) {
  require(!path.empty() && !data.empty(), "Empty output path or data");
  if (path.has_parent_path()) fs::create_directories(path.parent_path());
  fs::path temp = path;
  temp += ".partial";
  require(!fs::exists(path), "Destination exists: " + pathText(path));
#ifdef _WIN32
  HANDLE f = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL,
                         nullptr);
  require(f != INVALID_HANDLE_VALUE, "Cannot create " + pathText(temp));
  DWORD n = 0;
  bool good = WriteFile(f, data.data(), DWORD(data.size()), &n, nullptr) && n == data.size() &&
              FlushFileBuffers(f);
  CloseHandle(f);
  require(good && MoveFileW(temp.c_str(), path.c_str()), "Cannot finish " + pathText(path));
#else
  int fd = ::open(temp.c_str(), O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0600);
  require(fd >= 0, "Cannot create " + pathText(temp));
  size_t pos = 0;
  while (pos < data.size()) {
    auto n = ::write(fd, data.data() + pos, data.size() - pos);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) break;
    pos += size_t(n);
  }
  bool good = pos == data.size() && ::fsync(fd) == 0;
  good = (::close(fd) == 0) && good;
  require(good, "Incomplete output: " + pathText(temp));
// renameat2 supports FAT-mounted backup drives and does not overwrite.
#ifdef __linux__
  require(::renameat2(AT_FDCWD, temp.c_str(), AT_FDCWD, path.c_str(), RENAME_NOREPLACE) == 0,
          "Cannot finish " + pathText(path));
#else
  fs::create_hard_link(temp, path);
  fs::remove(temp);
#endif
#endif
}
void saveText(const fs::path& path, const std::string& text) {
  saveNew(path, View(reinterpret_cast<const uint8_t*>(text.data()), text.size()));
}
const Model& modelOf(std::string_view key) {
  std::string name(key);
  const Model* found = nullptr;
  for (const auto& m : models) {
    if (lower(m.name) == lower(name)) return m;
    if (lower(m.product) == lower(name)) {
      require(!found, "Shared product code " + name + ". Select the model by number.");
      found = &m;
    }
  }
  require(found, "Unknown DCT3 model " + name);
  return *found;
}
std::string profileKey(const Model& model) {
  const auto& stock = modelOf(model.name);
  if (model.mib == stock.mib && model.flashMap() == stock.flashMap()) return model.name;
  return std::string(model.name) + "@" + std::to_string(model.mib) +
         (model.invertedA21() ? "I" : "D");
}
const Model& flashProfile(std::string_view key) {
  auto model = findFlashProfile(std::string(key).c_str());
  require(model && profileKey(*model) == key, "Unrecognised flash profile " + std::string(key));
  return *model;
}
const Model& configuredWindow(const Model& board, unsigned mib, FlashMap map) {
  const auto* fitted = flashWindow(board, mib, map);
  require(fitted, "Unsupported flash capacity or A21 mapping for " + std::string(board.name));
  return *fitted;
}
const Chip& chipOf(std::string_view key) {
  std::string name(key);
  name.erase(std::remove(name.begin(), name.end(), ':'), name.end());
  auto c = findChip(number(name, 16));
  require(c, "Unknown flash ID " + name);
  return *c;
}
const Chip& exampleChip(const Model& m) {
  for (const auto& c : chips)
    if (c.size() == m.size() && c.family == Family::C3 && !c.bottom) return c;
  throw Error("No example geometry for this flash window");
}
std::string panelName(Panel type) {
  switch (type) {
#define STYLE(t) case Panel::t: return #t
    STYLE(Legacy);
    STYLE(Classic);
    STYLE(Split);
    STYLE(Gen84);
    STYLE(Wide);
    STYLE(Mirror84);
    STYLE(Mirror96);
    STYLE(Business);
    STYLE(Rom4);
    STYLE(Navi);
#undef STYLE
    case Panel::None: break;
  }
  throw Error("No wiring for this profile");
}
bool displayTested(const Model& m) {
  for (const auto& row : bench)
    if (row.display && std::string_view(row.model) == m.name) return true;
  return false;
}
bool norTested(const Model& m, const Chip& c) {
  for (const auto& row : bench)
    if (row.norWritten && row.id == c.id && std::string_view(row.model) == m.name) return true;
  return false;
}
std::string norBenchModels(const Chip& c) {
  std::string names;
  for (const auto& m : models)
    if (norTested(m, c)) {
      if (!names.empty()) names += ", ";
      names += m.name;
    }
  return names;
}
std::string profileStatus(const Model& m) {
  if (!m.config) return m.board.i2c.kib ? "Offline EEPROM only" : "Catalogue only";
  if (m.vpp()) return "Read only - external VPP";
  if (m.dualBankRisk) return "Read only - check chip count";
  std::string ids;
  for (const auto& row : bench)
    if (std::string_view(row.model) == m.name) {
      if (!ids.empty()) ids += ", ";
      ids += (row.norWritten ? "Bench " : "Bench read ") + hex(row.id, 8);
    }
  return ids.empty() ? "Experimental" : ids;
}
std::string range(uint32_t a, uint32_t end) { return hex(a) + "-" + hex(end - 1); }
void checkSize(const Model& m, View image) {
  require(image.size() == m.size(),
          std::string(m.name) + " needs a " + std::to_string(m.mib) + " MiB image");
}
void checkBanks(View data) {
  require(data.size() == MiB || data.size() == 2 * MiB || data.size() == 4 * MiB,
          "Unknown flash capacity");
  for (size_t width = MiB / 2; width < data.size(); width *= 2) {
    bool same = true;
    for (size_t i = 0; i < data.size(); i += width * 2) {
      if (!std::equal(data.begin() + i, data.begin() + i + width, data.begin() + i + width)) {
        same = false;
        break;
      }
    }
    require(!same,
            "Mirrored " + std::to_string(width / 1024) + " KiB banks. Check the address lines.");
  }
}
void identical(View a, View b, uint32_t origin) {
  require(a.size() == b.size(),
          "Different lengths: " + std::to_string(a.size()) + " and " + std::to_string(b.size()));
  auto it = std::mismatch(a.begin(), a.end(), b.begin());
  if (it.first != a.end())
    throw Error("First difference at 0x" + hex(origin + uint32_t(it.first - a.begin())));
}
}  // namespace dct3
