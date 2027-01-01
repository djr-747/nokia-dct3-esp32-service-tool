#include "provision.hpp"
#include <algorithm>
#include <cstring>

namespace dct3 {
namespace {
constexpr std::array<uint8_t, 12> EncodTabl = {0xB1, 0x73, 0xE6, 0x5A, 0xAB, 0x47,
                                               0x8E, 0x0D, 0x1A, 0x34, 0x68, 0x0B};
constexpr std::array<uint8_t, 12> DecodTabl = {0xD0, 0x16, 0x2C, 0x58, 0xB0, 0x71,
                                               0xE2, 0xD5, 0x5A, 0x67, 0xCE, 0x8D};
constexpr std::array<std::array<uint8_t, 12>, 3> MsidDec = {{
    {0x83, 0xCB, 0x74, 0x24, 0xDF, 0xF1, 0xE9, 0x97, 0x68, 0x71, 0xDB, 0x44},
    {0x9F, 0x7A, 0xAD, 0x34, 0xE7, 0x79, 0x27, 0x73, 0x4E, 0x41, 0x0D, 0x26},
    {0x50, 0xF3, 0x65, 0x25, 0xD2, 0xB1, 0xC1, 0xB6, 0x09, 0xAE, 0xFF, 0x4C},
}};
constexpr std::array<std::array<uint8_t, 12>, 3> FlidEnc = {{
    {0x2C, 0x03, 0x6F, 0x34, 0x5D, 0x23, 0xC6, 0x58, 0x03, 0x09, 0x52, 0xC4},
    {0x4F, 0xB9, 0x6C, 0x27, 0x02, 0xDD, 0x77, 0xDD, 0x06, 0xE3, 0xE2, 0xDF},
    {0xB8, 0x33, 0x80, 0x04, 0xB8, 0x48, 0x85, 0x1A, 0x2D, 0xCE, 0xA1, 0x28},
}};
constexpr std::array<std::array<uint8_t, 12>, 3> LockEnc = {{
    {0x7B, 0xB4, 0xD0, 0xEF, 0x9E, 0xB2, 0x0A, 0xBE, 0x73, 0xDA, 0xD3, 0x35},
    {0xD1, 0xA2, 0x5F, 0xEB, 0x4F, 0xF0, 0x2D, 0x7B, 0x0F, 0x4C, 0xE1, 0xC3},
    {0x7B, 0xB4, 0xD0, 0xEF, 0x9E, 0xB2, 0x0A, 0xBE, 0x73, 0xDA, 0xD3, 0x35},
}};
constexpr std::array<std::array<uint8_t, 12>, 3> ImeiEnc = {{
    {0xCA, 0x63, 0x5A, 0xE7, 0x19, 0xFA, 0xA6, 0x4C, 0x0D, 0x78, 0xFC, 0x16},
    {0x0B, 0xAE, 0xFC, 0x8C, 0xC7, 0xFC, 0x79, 0x2A, 0xC1, 0x94, 0xC2, 0x37},
    {0xCA, 0x63, 0x5A, 0xE7, 0x19, 0xFA, 0xA6, 0x4C, 0x0D, 0x78, 0xFC, 0x16},
}};
constexpr std::array<uint8_t, 12> Lock1Def = {0x00, 0x10, 0x10, 0x00, 0x00, 0x00,
                                              0x00, 0x10, 0x00, 0x79, 0x54, 0xC2};
constexpr std::array<uint8_t, 12> Lock2Def = {0x00, 0x00, 0x00, 0x00, 0x29, 0x00,
                                              0x00, 0x00, 0x00, 0x00, 0x54, 0xC2};
constexpr std::array<uint8_t, 12> Rom6Lock2Def = {0x00, 0x00, 0x00, 0x00, 0x29, 0x00,
                                                  0x00, 0x00, 0x08, 0x00, 0x54, 0xC2};
// Stock factory/EEPROM identity records and EepromTools write byte 9 = 0x00.
// NokTool's older 0x4F form used 0xFF there; ROM6 firmware accepts either, but
// 0x00 matches the hardware-stored layout.
constexpr std::array<uint8_t, 12> ImeiDef = {0x79, 0x29, 0, 0, 0, 0, 0, 0, 0, 0x00, 0, 0};
constexpr std::array<uint8_t, 4> PpmMask = {0x17, 0xCA, 0x60, 0x89};
constexpr std::array<std::array<uint8_t, 5>, 12> Perm = {{
    {1, 4, 8, 9, 11}, {5, 6, 10, 8, 9}, {3, 1, 6, 10, 11}, {0, 7, 8, 10, 11},
    {0, 1, 3, 5, 8}, {2, 0, 1, 9, 10}, {2, 3, 5, 7, 10}, {0, 2, 3, 4, 11},
    {0, 4, 5, 7, 9}, {1, 2, 4, 5, 6}, {2, 6, 7, 9, 11}, {3, 4, 6, 7, 8},
}};
constexpr std::array<uint16_t, 12> PermInv = {
    0x4ED, 0x89F, 0x3B5, 0x27E, 0xED4, 0x9F8, 0xB53, 0x7E2, 0xD4E, 0xF89, 0x53B, 0xE27,
};
constexpr std::array<uint8_t, 8> XorInvMap = {7, 4, 1, 6, 2, 3, 5, 0};

int algoIndex(uint8_t algo) {
  return algo == 0x81 ? 0 : algo == 0x82 ? 1 : algo == 0x83 ? 2 : -1;
}
const uint8_t* cobbaSig(uint8_t algo) {
  static constexpr uint8_t s81[3] = {0xA5, 0xA6, 0xA7};
  static constexpr uint8_t s82[3] = {0xA8, 0xA9, 0xAA};
  static constexpr uint8_t s83[3] = {0xAC, 0xAD, 0xAB};
  return algo == 0x81 ? s81 : algo == 0x82 ? s82 : algo == 0x83 ? s83 : nullptr;
}
bool selAlg(uint8_t algo, uint8_t mode, View cobba12, std::array<uint8_t, 12>& out) {
  const int a = algoIndex(algo);
  if (a < 0) return false;
  if (mode == 0) {
    out = MsidDec[size_t(a)];
    return true;
  }
  const auto* tab = mode == 1 ? &FlidEnc[size_t(a)] : mode == 2 ? &LockEnc[size_t(a)]
                     : mode == 3 ? &ImeiEnc[size_t(a)] : nullptr;
  if (!tab) return false;
  for (size_t i = 0; i < 12; ++i) out[i] = uint8_t((*tab)[i] ^ cobba12[i]);
  return true;
}
uint8_t revByte(uint8_t b) {
  uint8_t r = 0;
  for (int i = 0; i < 8; ++i)
    if (b & (1u << i)) r |= uint8_t(1u << (7 - i));
  return r;
}
void revBuf(std::array<uint8_t, 12>& buf) {
  auto c = buf;
  for (size_t i = 0; i < 12; ++i) buf[i] = revByte(c[11 - i]);
}
void crr32k(std::array<uint8_t, 12>& buf, size_t p, unsigned k) {
  uint32_t x = (uint32_t(buf[p]) << 24) | (uint32_t(buf[p + 1]) << 16) |
               (uint32_t(buf[p + 2]) << 8) | buf[p + 3];
  k %= 32;
  if (k) x = (x >> k) | (x << (32 - k));
  buf[p] = uint8_t(x >> 24);
  buf[p + 1] = uint8_t(x >> 16);
  buf[p + 2] = uint8_t(x >> 8);
  buf[p + 3] = uint8_t(x);
}
void xorOrB(std::array<uint8_t, 12>& buf) {
  const auto c = buf;
  for (size_t i = 0; i < 12; ++i)
    buf[i] = uint8_t(c[i] ^ (c[(i + 4) % 12] | uint8_t(~c[(i + 8) % 12])));
}
void scrStt(std::array<uint8_t, 12>& buf, const std::array<uint8_t, 12>& tab1,
            const std::array<uint8_t, 12>& key, size_t p) {
  for (size_t i = 0; i < 12; ++i) buf[i] ^= tab1[i];
  buf[2] ^= key[p];
  buf[3] ^= key[p];
  buf[8] ^= key[p];
  buf[9] ^= key[p];
}
void permut(std::array<uint8_t, 12>& buf) {
  std::array<uint8_t, 12> w{}, seen{};
  uint8_t x = 0;
  for (size_t src = 0; src < 12; ++src) {
    const uint8_t v = buf[src];
    x ^= v;
    for (uint8_t d : Perm[src]) {
      w[d] = seen[d] ? uint8_t(v ^ w[d]) : v;
      seen[d] = 1;
    }
  }
  for (size_t i = 0; i < 12; ++i) buf[i] = uint8_t(w[i] ^ x);
}
void codecN(std::array<uint8_t, 12>& buf, const std::array<uint8_t, 12>& tab,
            const std::array<uint8_t, 12>& key) {
  for (size_t i = 0; i < 11; ++i) {
    scrStt(buf, tab, key, i);
    permut(buf);
    crr32k(buf, 0, 10);
    crr32k(buf, 8, 31);
    xorOrB(buf);
    crr32k(buf, 8, 10);
    crr32k(buf, 0, 31);
  }
  scrStt(buf, tab, key, 11);
  permut(buf);
  revBuf(buf);
}
void permutInv(std::array<uint8_t, 12>& buf) {
  std::array<uint8_t, 12> out{};
  for (size_t src = 0; src < 12; ++src) {
    uint16_t mask = PermInv[src];
    uint8_t v = 0;
    for (size_t j = 0; j < 12; ++j)
      if (mask & uint16_t(1u << j)) v ^= buf[j];
    out[src] = v;
  }
  buf = out;
}
void xorOrBInv(std::array<uint8_t, 12>& buf) {
  std::array<uint8_t, 12> out{};
  for (size_t base = 0; base < 4; ++base) {
    const size_t i0 = base, i1 = base + 4, i2 = base + 8;
    for (unsigned bit = 0; bit < 8; ++bit) {
      const unsigned b = (((unsigned(buf[i0]) >> bit) & 1u) << 2) |
                         (((unsigned(buf[i1]) >> bit) & 1u) << 1) |
                         ((unsigned(buf[i2]) >> bit) & 1u);
      const unsigned c = XorInvMap[b];
      out[i0] |= uint8_t(((c >> 2) & 1u) << bit);
      out[i1] |= uint8_t(((c >> 1) & 1u) << bit);
      out[i2] |= uint8_t((c & 1u) << bit);
    }
  }
  buf = out;
}
void codecNInv(std::array<uint8_t, 12>& buf, const std::array<uint8_t, 12>& tab,
               const std::array<uint8_t, 12>& key) {
  revBuf(buf);
  permutInv(buf);
  scrStt(buf, tab, key, 11);
  for (int i = 10; i >= 0; --i) {
    crr32k(buf, 0, 32 - 31);
    crr32k(buf, 8, 32 - 10);
    xorOrBInv(buf);
    crr32k(buf, 8, 32 - 31);
    crr32k(buf, 0, 32 - 10);
    permutInv(buf);
    scrStt(buf, tab, key, size_t(i));
  }
}
uint32_t fnv1a32(std::string_view s) {
  uint32_t h = 0x811C9DC5u;
  for (unsigned char c : s) h = (h ^ c) * 0x01000193u;
  return h;
}
std::array<uint8_t, 4> be32(uint32_t v) {
  return {uint8_t(v >> 24), uint8_t(v >> 16), uint8_t(v >> 8), uint8_t(v)};
}
bool allErased(View slot) {
  bool all00 = true, allff = true;
  for (uint8_t b : slot) {
    if (b != 0x00) all00 = false;
    if (b != 0xFF) allff = false;
  }
  return all00 || allff;
}
bool ffsHeaderAt(View part, size_t pos) {
  return pos + 4 <= part.size() && part[pos] == 0x60 && part[pos + 2] == 0x00;
}
bool ffsSteps(View part, size_t a, size_t b) {
  return uint8_t(part[a + 1] + 0x18u) == part[b + 1] &&
         uint8_t(part[a + 3] + 0x18u) == part[b + 3];
}
bool imeiBlockSum(std::string_view imei14, uint32_t& sum) {
  if (imei14.size() != 14) return false;
  const int check = luhnDigit(imei14);
  if (check < 0) return false;
  uint32_t s = 0;
  for (char c : imei14) s += uint8_t(c);
  s += uint8_t('0' + check);
  sum = s & 0xFFFFu;
  return true;
}
uint16_t rd16be(const uint8_t* p) {
  return uint16_t((uint16_t(p[0]) << 8) | p[1]);
}
uint8_t storeACheck(uint16_t off, const uint8_t* data, size_t len) {
  unsigned sum = unsigned(off >> 8) + unsigned(off & 0xFFu);
  for (size_t i = 0; i < len; ++i) sum += data[i];
  return uint8_t(sum);
}
struct StoreABlock {
  Bytes* bytes = nullptr;
  uint32_t frame = 0;
  size_t end = 0;
  uint16_t flatLen = 0;
  bool ok = false;
};
StoreABlock storeAOpen(Bytes& eeprom, uint32_t payload) {
  StoreABlock s;
  if (payload < 0x26 || payload > eeprom.size()) return s;
  const uint32_t frame = payload - 0x26;
  if (size_t(frame) + 0x26 > eeprom.size()) return s;
  const uint8_t* f = eeprom.data() + frame;
  static constexpr std::array<uint8_t, 6> magic = {0xF0, 0xF0, 0xFF, 0xF8, 0x00, 0x01};
  if (!std::equal(magic.begin(), magic.end(), f) || std::memcmp(f + 6, "EEPROM", 6) != 0)
    return s;
  s.bytes = &eeprom;
  s.frame = frame;
  s.end = std::min<size_t>(0x10000, eeprom.size() - frame);
  for (size_t p = 0x800; p + 3 <= s.end; p += 0x800)
    if (f[p] == 0xF0 && f[p + 1] == 0xF0 && f[p + 2] == 0xFF) {
      s.end = p;
      break;
    }
  s.flatLen = rd16be(f + 0x22);
  if (!s.flatLen || size_t(0x26) + s.flatLen > s.end) return StoreABlock{};
  s.ok = true;
  return s;
}
bool storeARead(const StoreABlock& s, uint16_t off, uint8_t* out, size_t len,
                bool requireCommitted = false) {
  if (!s.ok || size_t(off) + len > s.flatLen) return false;
  const uint8_t* f = s.bytes->data() + s.frame;
  std::memcpy(out, f + 0x26 + off, len);
  // Legacy images can have unrelated or superseded entries with stale
  // check bytes. Only the last writer of each requested byte contributes.
  Bytes suspect(requireCommitted ? len : 0);
  size_t p = 0x26 + s.flatLen;
  while (p < s.end && f[p] != 0xFF) {
    const size_t hdr = f[p] ? 4 : 6;
    if (p + hdr > s.end) return false;
    const size_t n = hdr == 6 ? ((size_t(f[p + 2]) << 8) | f[p + 3]) : (f[p] >> 2);
    const uint16_t start = hdr == 6 ? rd16be(f + p + 4) : rd16be(f + p + 2);
    if (!n || n > s.end - p - hdr || start > s.flatLen ||
        n > size_t(s.flatLen - start))
      return false;
    const uint8_t* data = f + p + hdr;
    // A backup can catch a journal entry after its payload was programmed
    // but before the final header write. Be stricter for storage evidence
    // than for the existing firmware-compatible viewer.
    if (requireCommitted && (f[p] & 3u)) return false;
    // The firmware's boot EEPROM reader applies the latest structurally
    // framed update for a logical offset; the store-A check byte is written
    // by our new records but is not a read gate on this path.
    const size_t lo = std::max<size_t>(start, off);
    const size_t hi = std::min<size_t>(size_t(start) + n, size_t(off) + len);
    if (lo < hi) {
      std::memcpy(out + (lo - off), data + (lo - start), hi - lo);
      if (requireCommitted)
        std::fill_n(suspect.begin() + (lo - off), hi - lo, f[p + 1] != storeACheck(start, data, n));
    }
    p += hdr + n + ((hdr + n) & 1u);
  }
  // A journal append can also stop before the length byte was written.
  // A strict read must not silently fall back to the previous field value.
  if (p > s.end) return false;
  return !requireCommitted ||
         (std::find(suspect.begin(), suspect.end(), 1) == suspect.end() &&
          std::all_of(f + p, f + s.end, [](uint8_t value) { return value == 0xff; }));
}
bool storeAJournalEnd(const StoreABlock& s, size_t& endOut) {
  if (!s.ok) return false;
  const uint8_t* f = s.bytes->data() + s.frame;
  size_t p = 0x26 + s.flatLen;
  while (p < s.end && f[p] != 0xFF) {
    const size_t hdr = f[p] ? 4 : 6;
    if (p + hdr > s.end) return false;
    const size_t n = hdr == 6 ? ((size_t(f[p + 2]) << 8) | f[p + 3]) : (f[p] >> 2);
    const uint16_t start = hdr == 6 ? rd16be(f + p + 4) : rd16be(f + p + 2);
    if (!n || n > s.end - p - hdr || start > s.flatLen ||
        n > size_t(s.flatLen - start))
      return false;
    p += hdr + n + ((hdr + n) & 1u);
  }
  if (p > s.end) return false;
  endOut = p;
  return true;
}
bool storeAWrite(StoreABlock& s, uint16_t off, const uint8_t* data, size_t len) {
  if (!s.ok || !len || len > 0xFFFFu || size_t(off) + len > s.flatLen) return false;
  std::vector<uint8_t> old(len);
  if (!storeARead(s, off, old.data(), len)) return false;
  if (std::equal(old.begin(), old.end(), data)) return true;
  uint8_t* f = s.bytes->data() + s.frame;
  size_t end = 0;
  if (!storeAJournalEnd(s, end)) return false;
  const size_t hdr = len > 63 ? 6 : 4;
  const size_t span = hdr + len + (len & 1u);
  bool space = end + span <= s.end;
  if (space)
    for (size_t i = 0; i < span; ++i)
      if (f[end + i] != 0xFF) {
        space = false;
        break;
      }
  if (space) {
    uint8_t* r = f + end;
    r[0] = hdr == 6 ? 0 : uint8_t(len << 2);
    r[1] = storeACheck(off, data, len);
    if (hdr == 6) {
      r[2] = uint8_t(len >> 8);
      r[3] = uint8_t(len);
      r[4] = uint8_t(off >> 8);
      r[5] = uint8_t(off);
    } else {
      r[2] = uint8_t(off >> 8);
      r[3] = uint8_t(off);
    }
    std::memcpy(r + hdr, data, len);
    if (len & 1u) r[hdr + len] = 0xFF;
    return true;
  }
  // A full journal may still be updated flat only when no valid record shadows it.
  size_t p = 0x26 + s.flatLen;
  while (p < s.end && f[p] != 0xFF) {
    const size_t h = f[p] ? 4 : 6;
    if (p + h > s.end) return false;
    const size_t n = h == 6 ? ((size_t(f[p + 2]) << 8) | f[p + 3]) : (f[p] >> 2);
    const uint16_t start = h == 6 ? rd16be(f + p + 4) : rd16be(f + p + 2);
    if (!n || n > s.end - p - h || start > s.flatLen ||
        n > size_t(s.flatLen - start))
      return false;
    if (f[p + 1] == storeACheck(start, f + p + h, n) && size_t(start) < size_t(off) + len &&
        size_t(start) + n > off)
      return false;
    p += h + n + ((h + n) & 1u);
  }
  std::memcpy(f + 0x26 + off, data, len);
  return true;
}
bool storeASum(const StoreABlock& s, uint16_t off, size_t len, uint32_t& sum) {
  std::vector<uint8_t> view(len);
  if (!storeARead(s, off, view.data(), len)) return false;
  uint32_t total = 0;
  for (uint8_t b : view) total += b;
  sum = total & 0xFFFFu;
  return true;
}
void faidComplete(Bytes& eeprom, uint32_t payload, std::string_view imei14) {
  uint32_t bsum = 0;
  if (!imeiBlockSum(imei14, bsum)) return;
  StoreABlock sa = storeAOpen(eeprom, payload);
  auto* base = eeprom.data() + payload;
  const size_t avail = sa.ok ? sa.flatLen : eeprom.size() - payload;
  auto get16 = [](const uint8_t* p) { return (uint32_t(p[0]) << 8) | p[1]; };
  auto put16 = [](uint8_t* p, uint32_t v) {
    p[0] = uint8_t(v >> 8);
    p[1] = uint8_t(v);
  };
  static constexpr std::array<uint8_t, 8> nsmSkel = {0x00, 0x00, 0x01, 0x00,
                                                     0x00, 0x01, 0x18, 0x00};
  static constexpr std::array<uint8_t, 3> nsmTail = {0x01, 0x01, 0x00};
  static constexpr std::array<uint8_t, 8> nsmrSkel = {0x00, 0x01, 0x00, 0x00,
                                                      0x00, 0x00, 0x00, 0x00};
  static constexpr std::array<uint8_t, 8> nsmsSkel = {0x01, 0x00, 0x01, 0x00,
                                                      0x00, 0x01, 0x18, 0x01};
  static constexpr std::array<uint8_t, 8> cellRec = {0x00, 0x3C, 0x00, 0x00,
                                                     0x08, 0x3A, 0x06, 0x7A};
  static constexpr std::array<uint8_t, 6> hdrRec = {0xD8, 0x3B, 0x30,
                                                    0xD8, 0x00, 0x00};
  static constexpr std::array<uint8_t, 8> anchor = {0x01, 0x00, 0x01, 0x00,
                                                    0x00, 0x01, 0x18, 0x01};
  static constexpr std::array<uint8_t, 4> anchorTail = {0x01, 0x01, 0x00, 0x11};
  uint8_t* cell = nullptr;
  unsigned addend = 0;
  bool multipleCells = false;
  std::vector<size_t> cells;
  if (avail >= 0x590 && std::equal(nsmSkel.begin(), nsmSkel.end(), base + 0x570) &&
      std::equal(nsmTail.begin(), nsmTail.end(), base + 0x58C)) {
    cell = base + 0x56E;
    addend = base[0x58F];
  } else if (avail >= 0x692 &&
             (base[0x66C] | base[0x66D] | base[0x66E] | base[0x66F]) != 0 &&
             base[0x670] == 0 && base[0x671] == 0) {
    cell = base + 0x672;
    addend = base[0x691];
  } else if (avail >= 0x578 && base[0x56C] == 0 && base[0x56D] == 0 &&
             std::equal(nsmrSkel.begin(), nsmrSkel.end(), base + 0x570)) {
    cell = base + 0x56E;
    addend = 0x11;
  } else if (avail >= 0x57C && base[0x570] == 0 && base[0x571] == 0 &&
             std::equal(nsmsSkel.begin(), nsmsSkel.end(), base + 0x574)) {
    cell = base + 0x572;
    addend = 0x11;
  } else {
    const size_t cap = std::min<size_t>(avail, 0x40000);
    for (size_t i = 0; i + 9 <= cap; ++i) {
      if (std::equal(hdrRec.begin(), hdrRec.end(), base + i) && base[i + 8] == 0x20) {
        cell = base + i + 6;
        if (avail < 0x69A) return;
        addend = base[0x699];
        if (addend == 0 || addend == 0xFF) addend = 0x11;
        break;
      }
    }
    if (!cell) {
      for (size_t i = 0; i + 11 <= cap && cells.size() < 8; ++i) {
        if (std::equal(cellRec.begin(), cellRec.end(), base + i) && base[i + 10] == 0xB0)
          cells.push_back(i + 8);
      }
      if (!cells.empty()) {
        if (avail < 0x69A) return;
        addend = base[0x699];
        if (addend == 0 || addend == 0xFF) return;
        multipleCells = true;
      } else if (avail >= 0x69A && avail >= 0x67C && base[0x699] != 0 &&
                 base[0x699] != 0xFF && base[0x678] == 0 && base[0x679] == 0 &&
                 (base[0x67A] | base[0x67B]) != 0 &&
                 (base[0x67A] & base[0x67B]) != 0xFF) {
        cell = base + 0x67A;
        addend = base[0x699];
      } else if (avail >= 0x9DC && avail >= 0x521 &&
                 std::equal(anchor.begin(), anchor.end(), base + 0x500) &&
                 std::equal(anchorTail.begin(), anchorTail.end(), base + 0x51D) &&
                 std::all_of(base + 0x9D4, base + 0x9DC,
                             [](uint8_t b) { return b == 0xFF; })) {
        cell = base + 0x9DA;
        addend = 0x11;
      }
    }
  }
  if (!addend || addend == 0xFF) return;
  const uint32_t computed = (bsum + addend) & 0xFFFFu;
  if (multipleCells) {
    for (size_t off : cells) {
      uint8_t* c = base + off;
      if (get16(c) != computed) {
        put16(c, computed);
        if (sa.ok) require(storeAWrite(sa, uint16_t(off), c, 2),
                           "Cannot update Store-A FAID completion");
      }
    }
    return;
  }
  if (cell && get16(cell) != computed) {
    put16(cell, computed);
    if (sa.ok) require(storeAWrite(sa, uint16_t(cell - base), cell, 2),
                       "Cannot update Store-A FAID completion");
  }
}
void provisionVirginPairSlots(uint8_t* base, size_t avail, View pair) {
  if (avail < 0x110) return;
  for (uint32_t off = 0x38; off + 24 <= 0x110; off += 24)
    if (!allErased(View(base + off, 24))) return;
  for (uint32_t off = 0x38; off + 24 <= 0x110; off += 24)
    std::copy(pair.begin(), pair.end(), base + off);
}
void ffsRefresh(Bytes& eeprom, uint32_t payload, uint8_t algo, View cobba) {
  StoreABlock sa = storeAOpen(eeprom, payload);
  auto* base = eeprom.data() + payload;
  const size_t len = sa.ok ? sa.flatLen : eeprom.size() - payload;
  const auto p1 = encodeRecord(Lock1Def, algo, 2, cobba);
  const auto p2 = encodeRecord(Rom6Lock2Def, algo, 2, cobba);
  std::array<uint8_t, 24> pair{};
  std::copy(p1.begin(), p1.end(), pair.begin());
  std::copy(p2.begin(), p2.end(), pair.begin() + 12);
  const View part(base, len);
  size_t i = 0;
  while (i + 28 * 2 <= len) {
    size_t stride = 0;
    if (ffsHeaderAt(part, i)) {
      if (ffsHeaderAt(part, i + 28) && ffsSteps(part, i, i + 28)) stride = 28;
      else if (i + 36 + 4 <= len && ffsHeaderAt(part, i + 36) && ffsSteps(part, i, i + 36))
        stride = 36;
    }
    if (!stride) {
      ++i;
      continue;
    }
    size_t j = i;
    for (; j + 4 + 24 <= len; j += stride) {
      if (!ffsHeaderAt(part, j)) break;
      if (j > i && !ffsSteps(part, j - stride, j)) break;
      uint8_t* pay = base + j + 4;
      View slot(pay, 24);
      if (!allErased(slot) && !std::equal(pair.begin(), pair.end(), slot.begin())) {
        std::copy(pair.begin(), pair.end(), pay);
        if (sa.ok) require(storeAWrite(sa, uint16_t(j + 4), pair.data(), pair.size()),
                           "Cannot update Store-A FFS pair");
      }
    }
    i = j;
  }
}
void ckdirRefresh(Bytes& eeprom, uint32_t payload, uint32_t sum) {
  static constexpr std::array<uint8_t, 4> hdr = {0x10, 0xB0, 0x01, 0x1C};
  StoreABlock sa = storeAOpen(eeprom, payload);
  auto* base = eeprom.data() + payload;
  const size_t avail = sa.ok ? sa.flatLen : eeprom.size() - payload;
  if (avail < 284) return;
  const size_t cap = std::min<size_t>(avail, 0x40000);
  for (size_t i = 0; i + 8 <= cap; ++i) {
    if (!std::equal(hdr.begin(), hdr.end(), base + i)) continue;
    uint8_t* cell = base + i + 4;
    if (cell[0] != 0 || cell[1] != 0) return;
    cell[2] = uint8_t(sum >> 8);
    cell[3] = uint8_t(sum);
    if (sa.ok) require(storeAWrite(sa, uint16_t(i + 6), cell + 2, 2),
                       "Cannot update Store-A checksum directory");
    return;
  }
}
void refreshIdentityChecksum(Bytes& eeprom, uint32_t payload, StoreABlock& sa) {
  auto* base = eeprom.data() + payload;
  uint32_t sum = 0;
  if (sa.ok) {
    require(storeASum(sa, 0, Rom6IdentitySecCsumOff, sum), "Cannot sum Store-A identity block");
  } else {
    for (uint32_t i = 0; i < Rom6IdentitySecCsumOff; ++i) sum += base[i];
    sum &= 0xFFFFu;
  }
  base[Rom6IdentitySecCsumOff + 0] = uint8_t(sum >> 24);
  base[Rom6IdentitySecCsumOff + 1] = uint8_t(sum >> 16);
  base[Rom6IdentitySecCsumOff + 2] = uint8_t(sum >> 8);
  base[Rom6IdentitySecCsumOff + 3] = uint8_t(sum);
  if (sa.ok)
    require(storeAWrite(sa, Rom6IdentitySecCsumOff, base + Rom6IdentitySecCsumOff, 4),
            "Cannot update the active identity checksum");
  ckdirRefresh(eeprom, payload, sum);
}
}  // namespace

uint8_t algoForModel(const Model& m) {
  return m.board.i2c.kib || m.board.layout == Layout::FlashRom4 ? AlgoRom4 : AlgoRom6;
}

int luhnDigit(std::string_view imei14) {
  if (imei14.size() != 14) return -1;
  int total = 0;
  for (size_t i = 0; i < 14; ++i) {
    if (imei14[i] < '0' || imei14[i] > '9') return -1;
    int d = imei14[i] - '0';
    if (i & 1u) {
      d *= 2;
      if (d > 9) d -= 9;
    }
    total += d;
  }
  return (10 - total % 10) % 10;
}

bool parseImei(std::string_view input, std::string& imei14, std::string& imei15) {
  if (input.size() != 14 && input.size() != 15) return false;
  imei14.assign(input.substr(0, 14));
  for (char c : imei14)
    if (c < '0' || c > '9') return false;
  const int check = luhnDigit(imei14);
  if (check < 0) return false;
  if (input.size() == 15 && input[14] - '0' != check) return false;
  imei15 = imei14 + char('0' + check);
  return true;
}

std::array<uint8_t, 4> defaultFlashCrc(std::string_view model) {
  if (model == "5110") return {0x05, 0x4B, 0x7D, 0x89};
  // Stock NME-3 5.13 A, as reported by the development radio on ROM4.
  if (model == "6090") return {0x94, 0x53, 0x45, 0x0B};
  return be32(fnv1a32(model));
}

std::array<uint8_t, 4> defaultHash4(std::string_view model, uint8_t algo) {
  const uint8_t* sig = cobbaSig(algo);
  require(sig != nullptr, "Unsupported DCT3 algorithm selector");
  if (model == "5110" && algo == 0x82) return {0xA8, 0xA9, 0xAA, 0x60};
  std::string tag(model);
  tag += ":tail";
  return {sig[0], sig[1], sig[2], uint8_t(fnv1a32(tag) & 0xFF)};
}

std::array<uint8_t, 13> mintMsid(uint8_t algo, View flashCrc, View cobba, View hash4) {
  require(flashCrc.size() == 4 && cobba.size() == 4 && hash4.size() == 4,
          "MSID fields must be four bytes");
  std::array<uint8_t, 12> tab{}, buf{};
  const std::array<uint8_t, 12> zero{};
  require(selAlg(algo, 0, zero, tab), "Unsupported DCT3 algorithm selector");
  std::copy(flashCrc.begin(), flashCrc.end(), buf.begin());
  std::copy(cobba.begin(), cobba.end(), buf.begin() + 4);
  std::copy(hash4.begin(), hash4.end(), buf.begin() + 8);
  codecNInv(buf, tab, DecodTabl);
  std::array<uint8_t, 13> out{};
  out[0] = algo;
  std::copy(buf.begin(), buf.end(), out.begin() + 1);
  return out;
}

void decodeMsid(View msid, std::array<uint8_t, 4>& flashCrc,
                std::array<uint8_t, 4>& cobba, std::array<uint8_t, 4>& hash) {
  require(msid.size() == 13, "MSID must be 13 bytes");
  std::array<uint8_t, 12> tab{}, buf{};
  const std::array<uint8_t, 12> zero{};
  require(selAlg(msid[0], 0, zero, tab), "Unsupported MSID algorithm selector");
  std::copy(msid.begin() + 1, msid.end(), buf.begin());
  codecN(buf, tab, DecodTabl);
  std::copy(buf.begin(), buf.begin() + 4, flashCrc.begin());
  std::copy(buf.begin() + 4, buf.begin() + 8, cobba.begin());
  std::copy(buf.begin() + 8, buf.end(), hash.begin());
}

void ppmCrc(std::array<uint8_t, 12>& buf) {
  for (size_t i = 0; i < 4; ++i) buf[i] ^= PpmMask[i];
  for (size_t i = 0; i < 4; ++i) buf[4 + i] = uint8_t(buf[i] ^ 0xFF);
  for (size_t i = 8; i < 12; ++i) buf[i] = 0;
}

std::array<uint8_t, 4> decodeFaidFlashCrc(const Model& m, View record, View cobba) {
  require(record.size() == 12 && cobba.size() == 4,
          "FLID/FAID record and COBBA must match the identity layout");
  auto plain = decodeRecord(record, algoForModel(m), 1, cobba);
  for (size_t i = 0; i < 4; ++i)
    require(plain[4 + i] == uint8_t(plain[i] ^ 0xFF) && plain[8 + i] == 0,
            "FLID/FAID record does not decode with this COBBA");
  std::array<uint8_t, 4> out{};
  for (size_t i = 0; i < 4; ++i) out[i] = uint8_t(plain[i] ^ PpmMask[i]);
  return out;
}

std::array<uint8_t, 12> encodeRecord(View plain, uint8_t algo, uint8_t mode, View cobba) {
  require(plain.size() == 12 && cobba.size() == 4, "Invalid security record input");
  std::array<uint8_t, 12> cobba12{}, tab{}, buf{};
  std::copy(cobba.begin(), cobba.end(), cobba12.begin());
  require(selAlg(algo, mode, cobba12, tab), "Unsupported security record mode");
  std::copy(plain.begin(), plain.end(), buf.begin());
  codecN(buf, tab, EncodTabl);
  return buf;
}

std::array<uint8_t, 12> decodeRecord(View record, uint8_t algo, uint8_t mode, View cobba) {
  require(record.size() == 12 && cobba.size() == 4, "Invalid security record input");
  std::array<uint8_t, 12> cobba12{}, tab{}, buf{};
  std::copy(cobba.begin(), cobba.end(), cobba12.begin());
  require(selAlg(algo, mode, cobba12, tab), "Unsupported security record mode");
  std::copy(record.begin(), record.end(), buf.begin());
  codecNInv(buf, tab, EncodTabl);
  return buf;
}

std::array<uint8_t, 12> encodeImeiRecord(std::string_view imei14, uint8_t algo, View cobba,
                                         uint8_t defByte9) {
  require(imei14.size() == 14, "IMEI must have 14 digits");
  std::array<uint8_t, 12> plain = ImeiDef;
  plain[9] = defByte9;
  for (size_t i = 0; i < 7; ++i) {
    require(imei14[2 * i] >= '0' && imei14[2 * i] <= '9' && imei14[2 * i + 1] >= '0' &&
                imei14[2 * i + 1] <= '9',
            "IMEI must have 14 digits");
    plain[2 + i] = uint8_t(((imei14[2 * i] - '0') << 4) | (imei14[2 * i + 1] - '0'));
  }
  return encodeRecord(View(plain), algo, 3, cobba);
}

std::array<uint8_t, 12> encodeRom6Lock2(uint8_t algo, View cobba) {
  return encodeRecord(Rom6Lock2Def, algo, 2, cobba);
}

ProvisionIdentity buildIdentity(const Model& m, std::string_view imei, View cobba,
                                std::optional<View> flashCrc, std::optional<View> hash4,
                                bool rom6LockPair) {
  ProvisionIdentity id;
  id.algo = algoForModel(m);
  require(parseImei(imei, id.imei14, id.imei15), "IMEI must be 14 or 15 digits with valid Luhn");
  require(cobba.size() == 4, "COBBA serial must be four bytes");
  std::copy(cobba.begin(), cobba.end(), id.cobba.begin());
  if (flashCrc) {
    require(flashCrc->size() == 4, "Flash CRC field must be four bytes");
    std::copy(flashCrc->begin(), flashCrc->end(), id.flashCrc.begin());
  } else {
    id.flashCrc = defaultFlashCrc(m.name);
  }
  if (hash4) {
    require(hash4->size() == 4, "MSID hash field must be four bytes");
    std::copy(hash4->begin(), hash4->end(), id.hash.begin());
  } else {
    id.hash = defaultHash4(m.name, id.algo);
  }
  id.msid = mintMsid(id.algo, id.flashCrc, id.cobba, id.hash);
  std::array<uint8_t, 12> flidPlain{};
  std::copy(id.flashCrc.begin(), id.flashCrc.end(), flidPlain.begin());
  std::copy(id.cobba.begin(), id.cobba.end(), flidPlain.begin() + 4);
  std::copy(id.hash.begin(), id.hash.end(), flidPlain.begin() + 8);
  ppmCrc(flidPlain);
  id.faid = encodeRecord(flidPlain, id.algo, 1, id.cobba);
  id.lock1 = encodeRecord(Lock1Def, id.algo, 2, id.cobba);
  id.lock2 = encodeRecord(rom6LockPair && id.algo == AlgoRom6 ? Rom6Lock2Def : Lock2Def,
                          id.algo, 2, id.cobba);
  for (size_t i = 0; i < 7; ++i) {
    const uint8_t hi = uint8_t(id.imei14[2 * i] - '0');
    const uint8_t lo = uint8_t(id.imei14[2 * i + 1] - '0');
    id.imeiBcd[i] = uint8_t((hi << 4) | lo);
  }
  id.imei = encodeImeiRecord(id.imei14, id.algo, View(id.cobba.data(), id.cobba.size()),
                             ImeiDef[9]);
  return id;
}

std::string identitySummary(const ProvisionIdentity& id) {
  std::string s;
  s += "MSID " + encode(View(id.msid.data(), id.msid.size())) + "  algo 0x" +
       hex(id.algo, 2) + "\n";
  s += "COBBA " + encode(View(id.cobba.data(), id.cobba.size())) + "  IMEI " + id.imei15 +
       "  flash CRC " + encode(View(id.flashCrc.data(), id.flashCrc.size())) + "\n";
  s += "FAID " + encode(View(id.faid.data(), id.faid.size())) + "\n";
  s += "SIMlock1 " + encode(View(id.lock1.data(), id.lock1.size())) + "\n";
  s += "SIMlock2 " + encode(View(id.lock2.data(), id.lock2.size())) + "\n";
  s += "IMEI record " + encode(View(id.imei.data(), id.imei.size()));
  return s;
}

bool locateRom6Identity(View eeprom, uint32_t& payloadOff) {
  static constexpr std::array<uint8_t, 6> prefix = {0xF0, 0xF0, 0xFF, 0xF8, 0x00, 0x01};
  static constexpr std::array<uint8_t, 6> magic = {'E', 'E', 'P', 'R', 'O', 'M'};
  if (eeprom.size() < 0x26 + Rom6IdentitySecCsumOff + 4) return false;
  uint32_t found = 0;
  for (size_t i = 0; i + 0x26 + Rom6IdentitySecCsumOff + 4 <= eeprom.size(); ++i) {
    if (std::equal(prefix.begin(), prefix.end(), eeprom.begin() + i) &&
        std::equal(magic.begin(), magic.end(), eeprom.begin() + i + 6))
      found = uint32_t(i + 0x26);
  }
  if (!found) return false;
  payloadOff = found;  // Prefer the last/highest frame: 3610 relocates its active frame to 0x5F0000.
  return true;
}

bool resolveRom6Field(View eeprom, uint32_t payloadOff, uint16_t off, uint8_t* out,
                      size_t len) {
  Bytes copy(eeprom.begin(), eeprom.end());
  StoreABlock sa = storeAOpen(copy, payloadOff);
  return storeARead(sa, off, out, len);
}

namespace {
struct StoredField {
  bool mapped = false;
  std::optional<std::array<uint8_t, 8>> value;
};

StoredField storedUiField(const Model& model, View image) {
  if (!model.settings || image.size() != model.size()) return {};
  const auto offset = rom6SecurityCodeOffset(settingsProfile(model, image));
  if (!offset) return {};
  const auto eeprom = image.subspan(model.settings - Base);
  // The normal viewer can prefer a candidate in a damaged image. A storage
  // check requires one live generation and a complete, committed journal.
  uint32_t payload = 0;
  StoredField result;
  for (size_t i = 0; i + 0x26 <= eeprom.size(); i += 0x800) {
    const auto* header = eeprom.data() + i;
    if (rd16be(header) != 0xf0f0 || rd16be(header + 4) != 1 ||
        std::memcmp(header + 6, "EEPROM", 6) != 0) continue;
    result.mapped = true;
    if (rd16be(header + 2) != 0xfff8) continue;
    if (payload) return result;
    payload = uint32_t(i + 0x26);
  }
  if (!payload) return result;
  Bytes copy(eeprom.begin(), eeprom.end());
  const auto block = storeAOpen(copy, payload);
  std::array<uint8_t, 8> field{};
  if (storeARead(block, offset, field.data(), field.size(), true) &&
      std::any_of(field.begin(), field.end(), [](auto byte) { return byte != 0xff; }))
    result.value = field;
  return result;
}
}  // namespace

SettingsReadback checkStoredSettings(const Model& model, View first, View second) {
  const auto a = storedUiField(model, first);
  const auto b = storedUiField(model, second);
  if (!a.mapped && !b.mapped) return SettingsReadback::Unmapped;
  if (!a.value || !b.value) return SettingsReadback::Incomplete;
  return *a.value == *b.value ? SettingsReadback::Matched : SettingsReadback::Different;
}

struct OrigImeiField {
  uint16_t offset = 0;
  explicit operator bool() const { return offset != 0; }
};
// Original IMEI mirror slots live in the model's resolved EEPROM identity
// layout. The offsets are logical within the Store-A flat view. Firmware
// writes the 8-byte encoded record (BCD14 XOR 0x65, check digit nibble plus
// zero low nibble, XOR 0x65) directly at the service slot offset.
OrigImeiField locateOrigImeiField(const Model& m) {
  const std::string_view product = m.product;
  if (product == "NSM-5" || product == "NSM-4" ||
      product == "NAM-1" || product == "NAM-2") return {0x15C};
  if (product == "NHM-2" || product == "NHM-3" || product == "NHM-5" ||
      product == "NHM-6" || product == "NHM-9" || product == "NPM-5" ||
      product == "NPE-3" || product == "NPB-1" || product == "NPB-1BB" ||
      product == "NSB-6" || product == "NSB-7" ||
      product == "NSM-2" || product == "NSM-3" || product == "NSM-3D")
    return {0x13C};
  return {};
}

// Encrypted security-code record field 0x0701: [cipher:4][00 00][FAID:2].
// Firmware's menu verify compares this ciphertext, so it must follow both the
// IMEI (ASCII cipher key) and the provisioned security code.
constexpr std::array<uint8_t, 4> SecCodeKey = {0xE2, 0x16, 0x3B, 0xBC};
struct SecCodeField {
  uint16_t offset = 0;
  explicit operator bool() const { return offset != 0; }
};
SecCodeField locateSecCodeField(const Model& m) {
  const std::string_view product = m.product;
  if (product == "NHM-5") return {0x66C};
  if (product == "NHM-2") return {0x644};
  if (product == "NHM-6" || product == "NHM-9" || product == "NPM-5") return {0x674};
  if (product == "NAM-2") return {0x664};
  if (product == "NSM-2" || product == "NSM-3" || product == "NSM-3D") return {0x568};
  if (product == "NSM-5" || product == "NSM-4") return {0x680};
  if (product == "NAM-1") return {0x674};
  if (product == "NSB-6") return {0x56C};
  if (product == "NSB-7") return {0x9D4};
  if (product == "NPB-1") return {0x510};
  if (product == "NPB-1BB") return {0x60C};
  return {};
}

Rom6IdentityView inspectRom6Identity(const Model& m, View image) {
  Rom6IdentityView out;
  if (!m.settings || image.size() != m.size()) return out;
  const auto& fields = settingsProfile(m, image);
  out.originalOffset = rom6OriginalImeiOffset(fields);
  out.securityOffset = rom6SecurityCodeOffset(fields);
  const View eeprom = image.subspan(m.settings - Base);
  uint32_t payload = 0;
  if (!locateRom6Identity(eeprom, payload)) return out;
  auto decodeBcd = [](const uint8_t* p, size_t n, std::string& digits) {
    digits.clear();
    for (size_t i = 0; i < n; ++i) {
      const unsigned hi = p[i] >> 4, lo = p[i] & 15;
      if (hi > 9 || lo > 9) return false;
      digits.push_back(char('0' + hi));
      digits.push_back(char('0' + lo));
    }
    return !digits.empty();
  };
  std::array<uint8_t, 7> bcd{};
  std::string digits;
  if (resolveRom6Field(eeprom, payload, 0x0C, bcd.data(), bcd.size()) &&
      decodeBcd(bcd.data(), bcd.size(), digits)) {
    const int check = luhnDigit(digits);
    if (check >= 0) out.imei = digits + char('0' + check);
  }
  if (out.originalOffset) {
    std::array<uint8_t, 8> encoded{};
    if (resolveRom6Field(eeprom, payload, out.originalOffset, encoded.data(), encoded.size())) {
      for (auto& b : encoded) b = uint8_t(b ^ 0x65u);
      if (decodeBcd(encoded.data(), 7, digits)) {
        const int check = luhnDigit(digits);
        if (check >= 0) out.originalImei = digits + char('0' + check);
      }
    }
  }
  {
    std::array<uint8_t, 9> serial{};
    if (resolveRom6Field(eeprom, payload, 0x128, serial.data(), serial.size())) {
      bool ok = true;
      std::string text;
      for (uint8_t c : serial) {
        if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))) {
          ok = false;
          break;
        }
        text.push_back(char(c));
      }
      if (ok) out.serial = text;
    }
  }
  if (!out.imei.empty()) {
    if (out.securityOffset) {
      std::array<uint8_t, 4> cipher{};
      if (resolveRom6Field(eeprom, payload, out.securityOffset, cipher.data(), cipher.size())) {
        std::array<uint8_t, 4> packed{};
        for (size_t i = 0; i < 4; ++i)
          packed[i] = uint8_t(cipher[i] ^ uint8_t(out.imei[11 + i]) ^ SecCodeKey[i]);
        if (packed[0] == 5) {
          std::string code;
          auto push = [&](unsigned v) {
            if (v > 9 || code.size() >= 5) {
              code.clear();
              return;
            }
            code.push_back(char('0' + v));
          };
          push(packed[1] >> 4);
          push(packed[1] & 15);
          push(packed[2] >> 4);
          push(packed[2] & 15);
          push(packed[3] >> 4);
          if (code.size() == 5 && code.front() != '\0') out.seccode = code;
        }
      }
    }
  }
  return out;
}

// A firmware change can leave only the FAID stale. Keep the rest of the
// handset's identity, security settings, pair slots and calibration intact.
void updateRom6Faid(Bytes& eeprom, const ProvisionIdentity& identity) {
  uint32_t payload = 0;
  constexpr uint16_t off = 0x14;
  const auto& faid = identity.faid;
  require(locateRom6Identity(eeprom, payload) &&
              size_t(payload) + Rom6IdentitySecCsumOff + 4 <= eeprom.size(),
          "Missing or truncated EEPROM identity block");
  auto block = storeAOpen(eeprom, payload);
  std::copy(faid.begin(), faid.end(), eeprom.begin() + payload + off);
  if (block.ok)
    require(storeAWrite(block, off, faid.data(), faid.size()), "Cannot update the active FAID");
  refreshIdentityChecksum(eeprom, payload, block);
}

void bakeRom6Identity(Bytes& eeprom, const Model& m, const ProvisionIdentity& id,
                      std::string_view seccode, std::string_view serial,
                      std::string_view originalImei) {
  require(m.settings != 0 && m.end() > m.settings,
          "This model has no in-flash EEPROM partition");
  require(!eeprom.empty() && eeprom.size() <= m.end() - m.settings,
          "EEPROM image is larger than the model's settings partition");
  uint32_t payload = 0;
  require(locateRom6Identity(View(eeprom), payload),
          "No active ROM6 EEPROM identity block found");
  require(size_t(payload) + Rom6IdentitySecCsumOff + 4 <= eeprom.size(),
          "EEPROM identity block is truncated");
  if (seccode.empty()) seccode = "12345";
  require(seccode.size() == 5, "Security code must be five digits");
  std::array<uint8_t, 3> code{};
  for (size_t i = 0; i < 5; ++i) {
    require(seccode[i] >= '0' && seccode[i] <= '9', "Security code must be digits");
    if (i < 4) code[i / 2] |= uint8_t((seccode[i] - '0') << (i % 2 ? 0 : 4));
    else code[2] |= uint8_t((seccode[i] - '0') << 4);
  }
  auto* base = eeprom.data() + payload;
  StoreABlock sa = storeAOpen(eeprom, payload);
  std::vector<uint16_t> csumFields;
  if (sa.ok) {
    uint8_t exp[2]{};
    if (storeARead(sa, 0x154, exp, 2)) {
      const uint16_t limit = uint16_t(std::min<size_t>(sa.flatLen, 0x2A0u));
      for (uint16_t field = 0x122; field + 2 <= limit; field = uint16_t(field + 2)) {
        uint32_t win = 0;
        uint8_t fld[2]{};
        if (!storeASum(sa, 0x120, size_t(field) - 0x120, win) ||
            !storeARead(sa, field, fld, 2))
          continue;
        const uint32_t computed = (win - exp[0] - exp[1]) & 0xFFFFu;
        const uint32_t stored = (uint32_t(fld[0]) << 8) | fld[1];
        if (stored != 0 && stored != 0xFFFFu && computed == stored)
          csumFields.push_back(field);
      }
    }
  }
  std::copy(id.imei.begin(), id.imei.end(), base);
  std::copy(id.imeiBcd.begin(), id.imeiBcd.end(), base + 0x0C);
  base[0x13] = 0xFF;
  std::copy(id.faid.begin(), id.faid.end(), base + 0x14);
  std::copy(id.lock1.begin(), id.lock1.end(), base + 0x20);
  std::copy(id.lock2.begin(), id.lock2.end(), base + 0x2C);
  std::array<uint8_t, 24> pair{};
  std::copy(id.lock1.begin(), id.lock1.end(), pair.begin());
  std::copy(id.lock2.begin(), id.lock2.end(), pair.begin() + 12);
  if (id.customSimlock) {
    for (unsigned slot = 0; slot < 10; ++slot)
      std::copy(id.simlockPairs[slot].begin(), id.simlockPairs[slot].end(),
                base + 0x20 + slot * 24u);
  } else if (std::all_of(base + 0x38, base + 0x110, [](uint8_t b) { return b == 0x00; }) ||
      std::all_of(base + 0x38, base + 0x110, [](uint8_t b) { return b == 0xFF; })) {
    provisionVirginPairSlots(base, eeprom.size() - payload, View(pair));
  } else {
    for (uint32_t off = 0x38; off + 24 <= 0x110; off += 24) {
      View slot(base + off, 24);
      if (allErased(slot)) continue;
      if (!std::equal(pair.begin(), pair.end(), slot.begin()))
        std::copy(pair.begin(), pair.end(), base + off);
    }
  }
  std::copy(code.begin(), code.end(), base + Rom6IdentitySecCodeOff);
  if (!serial.empty()) {
    require(serial.size() == 9, "Device serial must be 9 uppercase letters or digits");
    for (char c : serial)
      require((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'),
              "Device serial must be 9 uppercase letters or digits");
    require(size_t(payload) + 0x128 + 9 <= eeprom.size(),
            "EEPROM identity block is too short for the device serial");
    std::copy(serial.begin(), serial.end(), base + 0x128);
  }
  auto syncResolved = [&](uint16_t off, const uint8_t* data, size_t len) {
    if (!sa.ok) return;
    std::vector<uint8_t> current(len);
    require(storeARead(sa, off, current.data(), len), "Cannot read Store-A field");
    if (!std::equal(current.begin(), current.end(), data))
      require(storeAWrite(sa, off, data, len), "Cannot update Store-A field");
  };
  if (sa.ok) {
    syncResolved(0x000, base, 0x38);
    syncResolved(0x038, base + 0x38, 0xD8);
    syncResolved(Rom6IdentitySecCodeOff, base + Rom6IdentitySecCodeOff, 3);
    if (!serial.empty()) syncResolved(0x128, base + 0x128, 9);
  }
  if (const OrigImeiField orig = locateOrigImeiField(m)) {
    require(size_t(orig.offset) + 8 <= (sa.ok ? sa.flatLen : eeprom.size() - payload),
            "EEPROM identity block is too short for the original IMEI record");
    std::string orig14 = id.imei14;
    if (!originalImei.empty()) {
      std::string orig15;
      require(parseImei(originalImei, orig14, orig15),
              "Original IMEI must be 14 or 15 digits");
    }
    std::array<uint8_t, 8> encoded{};
    for (size_t i = 0; i < 7; ++i) {
      const uint8_t hi = uint8_t(orig14[2 * i] - '0');
      const uint8_t lo = uint8_t(orig14[2 * i + 1] - '0');
      encoded[i] = uint8_t(uint8_t((hi << 4) | lo) ^ 0x65u);
    }
    const int check = luhnDigit(orig14);
    require(check >= 0, "IMEI must be 14 digits");
    encoded[7] = uint8_t(uint8_t(check << 4) ^ 0x65u);
    std::copy(encoded.begin(), encoded.end(), base + orig.offset);
    if (sa.ok) syncResolved(orig.offset, base + orig.offset, encoded.size());
  }
  if (const SecCodeField secEnc = locateSecCodeField(m)) {
    require(size_t(secEnc.offset) + 4 <= (sa.ok ? sa.flatLen : eeprom.size() - payload),
            "EEPROM identity block is too short for the security-code record");
    require(id.imei15.size() == 15 && seccode.size() == 5,
            "Invalid IMEI or security code for encrypted record");
    const std::array<uint8_t, 4> packed = {uint8_t(seccode.size()), code[0], code[1], code[2]};
    std::array<uint8_t, 4> cipher{};
    for (size_t i = 0; i < 4; ++i)
      cipher[i] = uint8_t(packed[i] ^ uint8_t(id.imei15[11 + i]) ^ SecCodeKey[i]);
    std::copy(cipher.begin(), cipher.end(), base + secEnc.offset);
    if (sa.ok) syncResolved(secEnc.offset, base + secEnc.offset, cipher.size());
    // The 8-byte security-state record is [cipher:4][00 00][identity ck:2].
    // Virgin stores can leave the reserved middle bytes erased; the firmware's
    // own write zeroes them, and some models refuse the record otherwise.
    require(size_t(secEnc.offset) + 8 <= (sa.ok ? sa.flatLen : eeprom.size() - payload),
            "EEPROM identity block is too short for the security-code record");
    base[secEnc.offset + 4] = 0;
    base[secEnc.offset + 5] = 0;
    uint32_t identSum = 0x11;
    for (char c : id.imei15) identSum += uint8_t(c);
    base[secEnc.offset + 6] = uint8_t((identSum >> 8) & 0xFF);
    base[secEnc.offset + 7] = uint8_t(identSum & 0xFF);
    if (sa.ok) syncResolved(secEnc.offset + 4, base + secEnc.offset + 4, 4);
  }
  for (uint16_t field : csumFields) {
    uint32_t win = 0;
    uint8_t exp[2]{};
    require(storeASum(sa, 0x120, size_t(field) - 0x120, win) &&
                storeARead(sa, 0x154, exp, 2),
            "Cannot sum Store-A original-IMEI region");
    const uint32_t value = (win - exp[0] - exp[1]) & 0xFFFFu;
    uint8_t be[2] = {uint8_t(value >> 8), uint8_t(value)};
    base[field] = be[0];
    base[field + 1] = be[1];
    require(storeAWrite(sa, field, be, 2),
            "Cannot update Store-A original-IMEI checksum");
  }
  refreshIdentityChecksum(eeprom, payload, sa);
  faidComplete(eeprom, payload, id.imei14);
  if (sa.ok && m.board.layout == Layout::ReservedTail) {
    uint32_t bsum = 0;
    require(imeiBlockSum(id.imei14, bsum), "Cannot sum IMEI for FAID completion");
    uint8_t addByte = 0x11;
    require(storeARead(sa, 0x699, &addByte, 1), "Cannot read Store-A FAID addend");
    const uint32_t addend = (addByte == 0 || addByte == 0xFF) ? 0x11u : addByte;
    const uint32_t expected = (bsum + addend) & 0xFFFFu;
    uint8_t be[2] = {uint8_t(expected >> 8), uint8_t(expected)};
    require(storeAWrite(sa, 0x686, be, 2), "Cannot update Store-A FAID expected value");
  }
  ffsRefresh(eeprom, payload, id.algo, View(id.cobba));
}

void provisionRom6Image(Bytes& image, const Model& m, const ProvisionIdentity& id,
                        std::string_view seccode, std::string_view serial,
                        std::string_view originalImei) {
  checkSize(m, image);
  require(m.settings != 0 && m.end() > m.settings,
          "This model has no in-flash EEPROM partition");
  const auto& fields = settingsProfile(m, image);
  repairCalibration(image, fields);
  Bytes eeprom(image.begin() + (m.settings - Base), image.end());
  bakeRom6Identity(eeprom, fields, id, seccode, serial, originalImei);
  std::copy(eeprom.begin(), eeprom.end(), image.begin() + (m.settings - Base));
}
uint32_t rom6OriginalImeiOffset(const Model& m) {
  auto field = locateOrigImeiField(m);
  return field ? field.offset : 0;
}
uint32_t rom6SecurityCodeOffset(const Model& m) {
  auto field = locateSecCodeField(m);
  return field ? field.offset : 0;
}

bool repairCalibration(Bytes& image, const Model& m) {
  if (!m.calibCksum) return false;
  require(m.calibCksum >= Base && size_t(m.calibCksum - Base) + 2 <= image.size(),
          "Model calibration checksum lies outside the image");
  auto* p = image.data() + (m.calibCksum - Base);
  const uint16_t stored = uint16_t((uint16_t(p[0]) << 8) | p[1]);
  if (stored != m.calibStale) return false;
  p[0] = uint8_t(m.calibValue >> 8);
  p[1] = uint8_t(m.calibValue & 0xFF);
  return true;
}

Bytes mbusFrame(uint8_t dst, uint8_t src, uint8_t type, View payload, uint8_t seq) {
  require(payload.size() <= 0xFFFF, "MBUS payload too large");
  Bytes f;
  f.reserve(8 + payload.size());
  f.push_back(0x1F);
  f.push_back(dst);
  f.push_back(src);
  f.push_back(type);
  f.push_back(uint8_t(payload.size() >> 8));
  f.push_back(uint8_t(payload.size()));
  append(f, payload);
  f.push_back(seq);
  uint8_t x = 0;
  for (uint8_t b : f) x ^= b;
  f.push_back(x);
  return f;
}

Bytes mbusAck(uint8_t dst, uint8_t src, uint8_t seq) {
  Bytes f = {0x1F, dst, src, 0x7F, seq};
  uint8_t x = 0;
  for (uint8_t b : f) x ^= b;
  f.push_back(x);
  return f;
}

Bytes mbusSecurity(uint8_t cmd, View data, uint8_t seq, uint8_t selector, View after) {
  Bytes p = {0x00, 0x01, cmd, selector};
  append(p, data);
  uint32_t sum = 0;
  for (size_t i = 1; i < p.size(); ++i) sum += p[i];
  p.push_back(uint8_t((sum - 1) & 0xFF));
  append(p, after);
  return mbusFrame(0x00, 0x10, 0x40, p, seq);
}

Bytes mbusCommand(uint8_t cmd, uint8_t sub, bool includeSub, View arg, uint8_t seq) {
  Bytes p = {0x00, 0x01, cmd};
  if (includeSub) p.push_back(sub);
  append(p, arg);
  return mbusFrame(0x00, 0x10, 0x40, p, seq);
}

Bytes mbusPrologue(unsigned step, uint8_t seq) {
  switch (step) {
    case 0:
      return mbusCommand(0x64, 0x02, true, {}, seq);
    case 1: {
      const std::array<uint8_t, 5> p = {0x00, 0x01, 0x00, 0x03, 0x00};
      return mbusFrame(0x00, 0x10, 0xD1, p, seq);
    }
    case 2:
      return mbusCommand(0xC8, 0x09, true, {}, seq);
    case 3:
      return mbusCommand(0x66, 0x00, false, {}, seq);
    case 4:
      return mbusCommand(0xCC, 0x01, true, {}, seq);
    case 5:
      return mbusCommand(0x6E, 0x01, true, {}, seq);
    default:
      throw Error("Invalid MBUS prologue step");
  }
}

std::optional<MbusParsed> parseMbusFrame(View frame) {
  if (frame.size() < 6 || frame[0] != 0x1F) return std::nullopt;
  if (frame[3] == 0x7F) {
    if (frame.size() != 6) return std::nullopt;
    uint8_t x = 0;
    for (size_t i = 0; i < 5; ++i) x ^= frame[i];
    if (x != frame[5]) return std::nullopt;
    return MbusParsed{frame[1], frame[2], 0x7F, frame[4], {}};
  }
  const size_t len = (size_t(frame[4]) << 8) | frame[5];
  const size_t total = 6 + len + 2;
  if (frame.size() != total) return std::nullopt;
  uint8_t x = 0;
  for (size_t i = 0; i + 1 < total; ++i) x ^= frame[i];
  if (x != frame[total - 1]) return std::nullopt;
  return MbusParsed{frame[1], frame[2], frame[3], frame[total - 2],
                    Bytes(frame.begin() + 6, frame.begin() + 6 + len)};
}
}  // namespace dct3
