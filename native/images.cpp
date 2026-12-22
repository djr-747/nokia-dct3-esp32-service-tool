#include "core.hpp"
#include <algorithm>
#include <sstream>
#include <set>
#include <cstring>

namespace dct3 {
namespace {
bool digit(uint8_t c) { return c >= '0' && c <= '9'; }
bool alnum(uint8_t c) { return digit(c) || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }
bool nl(uint8_t c) { return c == '\r' || c == '\n'; }
bool begins(View data, size_t off, std::string_view tag) {
  return off <= data.size() && tag.size() <= data.size() - off &&
         std::equal(tag.begin(), tag.end(), data.begin() + off);
}
std::string text(View data, size_t i, size_t n) {
  return {reinterpret_cast<const char*>(data.data() + i), n};
}
uint8_t sum8(View bytes) {
  uint8_t n = 0;
  for (auto c : bytes) n += c;
  return n;
}
std::vector<Span> join(std::vector<Span> spans) {
  require(!spans.empty(), "No image data");
  std::sort(spans.begin(), spans.end(),
            [](const Span& x, const Span& y) { return x.start < y.start; });
  std::vector<Span> result;
  for (auto& s : spans) {
    require(s.start >= Base && !s.data.empty() && s.start < Base + 4 * MiB &&
                s.data.size() <= Base + 4 * MiB - s.start,
            "Invalid range at 0x" + hex(s.start));
    if (!result.empty()) {
      auto& prev = result.back();
      require(s.start >= prev.end(), "Overlapping records at 0x" + hex(s.start));
      if (s.start == prev.end()) {
        append(prev.data, s.data);
        continue;
      }
    }
    result.push_back(std::move(s));
  }
  return result;
}
std::vector<Tag> allMarkers(const std::vector<Span>& spans) {
  std::vector<Tag> tags;
  for (const auto& s : spans) {
    auto t = markers(s.data, s.start);
    tags.insert(tags.end(), t.begin(), t.end());
  }
  return tags;
}
void agree(const Model& m, const std::vector<Tag>& tags, bool allowUnknown, bool checkVersion) {
  require(allowUnknown || !tags.empty(),
          "No product marker. Select Custom for a known unlabelled file.");
  std::set<std::string> versions;
  for (const auto& tag : tags) {
    // The ID is a property of the installed software. It does not select
    // a panel, a loader or the erase geometry on the receiving phone.
    if (checkVersion && !tag.ppm)
      for (const auto& donor : models)
        if (tag.product == donor.product)
          require(donor.mib == m.mib, "Different flash capacity for " + tag.product + " and " +
                                          m.name + ". Use Raw for an explicit partial image.");
    versions.insert(tag.version.starts_with('0') ? tag.version.substr(1) : tag.version);
  }
  require(!checkVersion || versions.size() <= 1, "MCU and PPM version mismatch");
}
void overlay(const Model& m, Bytes& out, const std::vector<Span>& spans, bool settings = false) {
  checkSize(m, out);
  for (const auto& s : spans) {
    require(s.start >= Base && s.start < m.end() && !s.data.empty() &&
                s.data.size() <= m.end() - s.start,
            "Range outside chip at 0x" + hex(s.start));
    require(settings || s.end() <= m.preserve(),
            "Range reaches protected settings starting at 0x" + hex(m.preserve()));
    std::copy(s.data.begin(), s.data.end(), out.begin() + (s.start - Base));
  }
}
}  // namespace

// Some early DCT3 releases place their version strings far into the MCU.
// A literal PPM alone can occur in code, so require its full version record.
std::vector<Tag> markers(View data, uint32_t address) {
  std::vector<Tag> result;
  for (size_t pos = 0; pos + 18 <= data.size(); ++pos) {
    if (data[pos] != 'V') continue;
    size_t i = pos + 1;
    while (i < data.size() && (data[i] == ' ' || data[i] == '\t')) i++;
    if (i + 16 > data.size()) continue;
    const size_t ver = i;
    // Some releases include the P prefix in both the MCU and PPM version.
    if (data[i] == 'P') ++i;
    if (!digit(data[i++])) continue;
    if (digit(data[i])) ++i;
    if (data[i++] != '.' || !digit(data[i]) || !digit(data[i + 1])) continue;
    i += 2;
    std::string version = text(data, ver, i - ver);
    if (!nl(data[i])) continue;
    while (i < data.size() && nl(data[i])) ++i;
    if (i + 9 > data.size()) continue;
    bool valid = true;
    for (unsigned j = 0; j < 8; ++j)
      valid &= (j == 2 || j == 5) ? data[i + j] == '-' : digit(data[i + j]);
    if (!valid || !nl(data[i + 8])) continue;
    i += 8;
    while (i < data.size() && nl(data[i])) ++i;
    auto first = i;
    while (i < data.size() && alnum(data[i])) ++i;
    if (i != first + 3 || i >= data.size() || data[i++] != '-') continue;
    auto suffix = i;
    while (i < data.size() && alnum(data[i])) ++i;
    if (i == suffix || i - suffix > 5 || (i < data.size() && !nl(data[i]) && data[i] != 0))
      continue;
    bool isppm = pos >= 4 && begins(data, pos - 4, {"PPM\0", 4});
    size_t offset = pos - (isppm ? 4 : 0);
    std::string pack;
    if (isppm && offset + 44 <= data.size()) {
      size_t j = offset + 40;
      while (j < offset + 43 && alnum(data[j])) pack += char(data[j++]);
    }
    result.push_back(
        {address + uint32_t(offset), isppm, text(data, first, i - first), version, pack});
    require(result.size() <= 128, "Ambiguous firmware tags");
  }
  return result;
}
std::vector<Span> unpack(View bytes) {
  std::vector<Span> result;
  for (size_t i = 0; i < bytes.size();) {
    require(result.size() < 8192 && bytes.size() - i >= 9, "Excess or truncated FIASCO 0B records");
    auto h = bytes.subspan(i, 9);
    require(h[0] == 11 && sum8(h.subspan(1)) == 255,
            "Bad 0B header checksum at file offset 0x" + hex(uint32_t(i)));
    auto addr = be(h, 1, 3), n = be(h, 5, 3);
    require(addr >= Base && addr < Base + 4 * MiB && n > 0 && n <= Base + 4 * MiB - addr &&
                n <= bytes.size() - i - 9,
            "Bad 0B record length at 0x" + hex(addr));
    auto d = bytes.subspan(i + 9, n);
    require(uint8_t(sum8(d) + h[4]) == 0, "Bad 0B payload checksum at 0x" + hex(addr));
    result.push_back({addr, Bytes(d.begin(), d.end())});
    i += 9 + n;
  }
  require(!result.empty(), "Empty FIASCO file");
  return result;
}

Inspection inspect(View data, bool forceRaw) {
  require(!data.empty(), "Empty image");
  Inspection out;
  out.packed = !forceRaw && data[0] == 11;
  auto records =
      out.packed ? unpack(data) : std::vector<Span>{{Base, Bytes(data.begin(), data.end())}};
  out.records = unsigned(records.size());
  out.spans = join(std::move(records));
  out.tags = allMarkers(out.spans);
  bool standalone = !out.packed && begins(data, 0, {"PPM\0", 4});
  if (standalone)
    for (auto& tag : out.tags) tag.address -= Base;
  for (const auto& m : models) {
    if (!out.tags.empty() && std::all_of(out.tags.begin(), out.tags.end(),
                                         [&](const Tag& t) { return t.product == m.product; }))
      out.matches.push_back(&m);
  }
  return out;
}
std::string Inspection::summary() const {
  std::ostringstream os;
  bool relative = !packed && begins(spans.front().data, 0, {"PPM\0", 4});
  os << (packed     ? "DCT3 FIASCO 0B"
         : relative ? "Raw PPM"
                    : "Flat image")
     << "  " << quantity(records, "record");
  for (auto p : matches) os << "  " << p->name;
  if (matches.size() > 1) os << "  (shared product code)";
  if (matches.empty()) os << "  (model unresolved)";
  for (const auto& s : spans)
    os << "\n"
       << (relative ? "Relative " : "CPU ")
       << range(relative ? 0 : s.start, relative ? uint32_t(s.data.size()) : s.end()) << "  "
       << s.data.size() << " bytes";
  for (auto& tag : tags) {
    os << "\n"
       << (tag.ppm ? "PPM" : "MCU tag") << "  " << hex(tag.address) << "  " << tag.product << "  V "
       << tag.version;
    if (!tag.pack.empty()) os << "  Pack " << tag.pack;
    if (tag.ppm && tag.address && !matches.empty() &&
        std::none_of(matches.begin(), matches.end(), [&](auto m) {
          return std::find(std::begin(m->ppm), std::end(m->ppm), tag.address) != std::end(m->ppm);
        }))
      os << "  (custom offset)";
  }
  return os.str();
}
void checkProduct(const Model& m, View data, bool allowUnknown) {
  checkSize(m, data);
  agree(m, markers(data), allowUnknown, false);
  if (!allowUnknown)
    require(data[0] == 0x20 && (data[1] == 0x61 || data[1] == 0x65),
            "Unknown boot configuration. Use Custom for a flat image.");
}
std::string firmwareWarning(const Model& hardware, View image) {
  std::set<std::string> products;
  for (const auto& t : markers(image))
    if (t.product != hardware.product) products.insert(t.product);
  if (products.empty()) return {};
  std::string donor;
  for (const auto& product : products) {
    if (!donor.empty()) donor += ", ";
    std::string names;
    for (const auto& m : models)
      if (m.product == product) {
        if (!names.empty()) names += "/";
        names += m.name;
      }
    donor += names.empty() ? product : names + " (" + product + ")";
  }
  return "WARNING   " + donor + " on " + hardware.name + " (" + hardware.product +
         ") may not boot.";
}
uint32_t ppmStart(const Model& m, View data) {
  uint32_t found = 0;
  for (const auto& t : markers(data))
    if (t.ppm && t.address > Base && t.address < m.end()) {
      require(!found, "Multiple PPM markers. Use an explicit address.");
      found = t.address;
    }
  require(found, "PPM marker missing. Use an explicit address.");
  return found;
}
std::vector<Span> addressed(const Model& m, const std::vector<Bytes>& packs) {
  std::vector<Span> pieces;
  for (auto& data : packs) {
    require(embeddedPacks(data, {}).empty(),
            "Combined FIASCO release. Select a language with --pack or File > FIASCO package.");
    for (auto& s : unpack(data)) pieces.push_back(std::move(s));
  }
  auto spans = join(std::move(pieces));
  require(spans.back().end() <= m.end(), "FIASCO address exceeds flash capacity");
  agree(m, allMarkers(spans), true, true);
  return spans;
}
Bytes assemble(const Model& m, const std::vector<Bytes>& packs) {
  auto spans = addressed(m, packs);
  Bytes output(m.size(), 255);
  overlay(m, output, spans, true);
  return output;
}
Bytes compose(const Model& m, View current, const std::vector<Bytes>& inputs,
              const Target& target) {
  checkSize(m, current);
  Bytes out(current.begin(), current.end());
  if (target.scope == Scope::Erase) {
    require(inputs.empty() && target.start >= Base && target.start < target.end &&
                target.end <= m.end(),
            "Invalid blank range");
    std::fill(out.begin() + (target.start - Base), out.begin() + (target.end - Base), 0xff);
    return out;
  }
  require(!inputs.empty() && !inputs[0].empty(), "Select a target image first");
  auto& raw = inputs[0];
  if (target.scope == Scope::Range) {
    require(inputs.size() == 1 && target.start >= Base,
            "Raw placement needs one file and a CPU address");
    overlay(m, out, {{target.start, raw}}, true);
    return out;
  }
  if (!target.custom) checkProduct(m, current, true);
  if (target.scope == Scope::Full && (target.custom || raw.front() != 11)) {
    require(inputs.size() == 1, "One full image required");
    checkSize(m, raw);
    if (!target.custom) checkProduct(m, raw);
    return raw;
  }
  if (target.custom && target.scope == Scope::Program) {
    require(inputs.size() == 1 && raw.size() <= m.size(),
            "Custom program needs one flat image fitting the chip");
    std::copy_n(raw.begin(), std::min<size_t>(raw.size(), m.preserve() - Base), out.begin());
    return out;
  }
  if (target.scope == Scope::Eeprom) {
    require(m.settings && m.end() > m.settings,
            "This model has no in-flash EEPROM partition; use External EEPROM");
    const uint32_t settingsStart = m.settings - Base;
    const uint32_t settingsBytes = m.end() - m.settings;
    if (raw.front() == 11 && !target.custom) {
      auto records = addressed(m, inputs);
      for (const auto& r : records)
        require(r.start >= m.settings && r.end() <= m.end(),
                "EEPROM scope accepts only settings-addressed records");
      overlay(m, out, records, true);
    } else {
      require(inputs.size() == 1, "EEPROM scope needs one settings image");
      if (raw.size() == m.size()) {
        std::copy(raw.begin() + settingsStart, raw.end(), out.begin() + settingsStart);
      } else {
        require(raw.size() == settingsBytes,
                "EEPROM image must contain the settings partition (" +
                    hex(settingsBytes, 6) + " bytes) or a full flash image");
        std::copy(raw.begin(), raw.end(), out.begin() + settingsStart);
      }
    }
    return out;
  }
  if (raw.front() == 11 && !target.custom) {
    auto records = addressed(m, inputs);
    auto tags = allMarkers(records);
    agree(m, tags, false, true);
    bool ppm = false, mcu = false;
    for (auto& t : tags) {
      ppm |= t.ppm;
      mcu |= !t.ppm;
    }
    if (target.scope == Scope::Mcu) require(mcu && !ppm, "Choose a standalone MCU component");
    if (target.scope == Scope::Ppm) require(ppm && !mcu, "Choose a standalone PPM component");
    if (ppm && mcu && records.front().start == Base) {
      std::fill_n(out.begin(), m.preserve() - Base, 255);
    }
    // An addressed component can cross a conventional firmware partition.
    // Program preserves the handset tail even if the donor has a longer PPM.
    // Full applies all supplied records. Missing EEPROM bytes stay intact.
    if (target.scope != Scope::Full) {
      while (!records.empty() && records.back().start >= m.preserve()) records.pop_back();
      require(!records.empty(), "All supplied records fall in protected settings");
      if (records.back().end() > m.preserve())
        records.back().data.resize(m.preserve() - records.back().start);
    }
    overlay(m, out, records, target.scope == Scope::Full);
  } else {
    require(inputs.size() == 1, "Multiple files must be addressed 0B packs");
    const bool whole = raw.size() == m.size() || raw.size() == m.preserve() - Base;
    if (!target.custom) agree(m, markers(raw), false, true);
    uint32_t lo = Base, hi = m.preserve();
    if (target.scope == Scope::Program)
      require(whole, "Program needs a full image or MCU+PPM. Use Raw for explicit placement.");
    else {
      auto split = ppmStart(m, current);
      require(split < m.preserve(), "PPM marker outside the protected program range. Use Raw.");
      if (whole)
        require(ppmStart(m, raw) == split, "MCU and PPM boundaries differ. Load both or use Raw.");
      if (target.scope == Scope::Mcu)
        hi = split;
      else
        lo = split;
    }
    if (!whole)
      require(raw.size() == hi - lo, "Partition length mismatch. Use Raw for a shorter patch.");
    std::copy_n(raw.begin() + (whole ? lo - Base : 0), hi - lo, out.begin() + (lo - Base));
  }
  if (!target.custom) {
    checkProduct(m, out);
    agree(m, markers(out), false, true);
  }
  return out;
}
void split(const Model& m, View data, const fs::path& directory, uint32_t ppm) {
  checkSize(m, data);
  if (!ppm) ppm = ppmStart(m, data);
  require(ppm > Base && ppm < m.preserve(), "PPM start outside program area");
  require(fs::create_directories(directory), "Output directory exists");
  auto part = [&](std::string kind, uint32_t lo, uint32_t hi) {
    saveNew(directory / (kind + "-" + hex(lo) + ".bin"), data.subspan(lo - Base, hi - lo));
  };
  part("mcu", Base, ppm);
  part("ppm", ppm, m.preserve());
  if (m.settings) part("settings", m.preserve(), m.end());
}
}  // namespace dct3
