// Feature of the desktop and CLI only. No serial traffic and no installer execution.
#include "core.hpp"
#include <algorithm>
#include <fstream>
#include <tuple>
#include <set>

namespace dct3 {
namespace {
struct Part {
  fs::path file;
  std::string product, version, pack;
  bool mcu = false;
  uint32_t lo = 0, hi = 0, ppm = 0;
};
std::string version(std::string s) {
  if (s.size() > 4 && s[0] == '0') s.erase(0, 1);
  return s;
}
Part classify(const fs::path& path, const Inspection& info, const Model* filter) {
  require(info.packed && !info.matches.empty(), "Missing or inconsistent FIASCO product markers");
  auto m = info.matches.front();
  Part part;
  part.file = path;
  part.product = info.tags.front().product;
  part.version = version(info.tags.front().version);
  part.lo = info.spans.front().start;
  part.hi = info.spans.back().end();
  require(!filter || part.hi <= filter->end(), "Data outside the selected flash window");
  for (const auto& tag : info.tags) {
    require(tag.product == m->product && version(tag.version) == part.version,
            "Conflicting product or version in FIASCO component");
    if (tag.ppm) {
      require(!part.ppm, "Multiple PPM headers");
      part.ppm = tag.address;
      part.pack = tag.pack;
    } else
      part.mcu = true;
  }
  if (part.mcu) {
    const auto& first = info.spans.front().data;
    require(part.lo == Base && first.size() >= 2 && first[0] == 0x20 &&
                (!m->config || first[1] == m->config),
            "Unexpected MCU start or boot configuration");
  } else
    require(part.ppm == part.lo && part.lo > Base, "PPM does not start at its own header");
  return part;
}

// Offsets preserve every checked header and every original byte. Only a
// *complete* PPM opening at an actual record boundary can start a variant.
struct Member {
  Part part;
  View bytes;
};
struct Release {
  Member common;
  std::vector<Member> languages;
};
Release combined(View data, bool splitSingle = false) {
  std::vector<size_t> offsets;
  size_t cursor = 0;
  unsigned languages = 0;
  for (const auto& record : unpack(data)) {
    bool ppm = record.data.size() >= 4 && record.data[0] == 'P' && record.data[1] == 'P' &&
               record.data[2] == 'M' && !record.data[3];
    if (ppm) ++languages;
    if (ppm || record.start == Base) offsets.push_back(cursor);
    cursor += 9 + record.data.size();
  }
  if (languages < 2 && !(splitSingle && languages == 1 && offsets.size() == 2)) return {};
  require(languages <= 128 && offsets.front() == 0 && offsets.size() == languages + 1,
          "A combined release needs one MCU and a header per language");
  offsets.push_back(data.size());
  Release result;
  std::set<std::string> codes;
  for (size_t i = 1; i < offsets.size(); ++i) {
    auto view = data.subspan(offsets[i - 1], offsets[i] - offsets[i - 1]);
    auto info = inspect(view);
    auto part = classify({}, info, nullptr);
    if (part.mcu) {
      require(!part.ppm && result.common.bytes.empty(), "Conflicting MCUs in combined release");
      result.common = {part, view};
    } else {
      require(info.spans.size() == 1 && !part.pack.empty() && codes.insert(lower(part.pack)).second,
              "Duplicate, unnamed or fragmented PPM in combined release");
      result.languages.push_back({part, view});
    }
  }
  const auto& mcu = result.common.part;
  require(mcu.mcu && result.languages.size() == languages, "Missing common MCU");
  const auto start = result.languages.front().part.ppm;
  for (const auto& item : result.languages) {
    const auto& p = item.part;
    require(
        p.ppm == start && mcu.hi <= start && p.product == mcu.product && p.version == mcu.version,
        "Inconsistent PPM address, product or version in combined release");
  }
  return result;
}
}  // namespace

std::vector<FiascoPackage> embeddedPacks(View data, const fs::path& path) {
  std::vector<FiascoPackage> packages;
  for (auto& language : combined(data).languages) {
    const auto& p = language.part;
    packages.push_back({p.product, p.version, p.pack, p.ppm, {path}, true});
  }
  return packages;
}
Bytes selectEmbedded(View data, std::string_view code) {
  auto release = combined(data);
  for (const auto& language : release.languages) {
    if (lower(language.part.pack) != lower(std::string(code))) continue;
    Bytes selected;
    append(selected, release.common.bytes);
    append(selected, language.bytes);
    return selected;
  }
  throw Error("The selected language is missing from this combined release");
}

std::string FiascoComponent::role() const {
  if (kind == "mcu") return "MCU";
  if (kind == "ppm") return pack.empty() ? "PPM" : "PPM (" + pack + ")";
  if (kind == "eeprom") return settingsType.empty() ? "Settings" : settingsType;
  return "Unknown";
}
std::string FiascoComponent::label() const {
  std::string out = role();
  if (!version.empty()) out += " v" + version;
  if (!product.empty()) out += "  " + product;
  if (address) out += "  " + hex(address);
  if (!source.empty()) out += "  [" + source + "]";
  return out;
}

namespace {
// Settings can be bundled together. Check the unpacked block headers, including
// headers crossing two adjacent 0B records, before assigning a display role.
std::string settingsType(const Inspection& info) {
  static constexpr std::array<uint8_t, 10> eeprom = {
      0xF0, 0xF0, 0xFF, 0xF8, 0x00, 0x01, 'E', 'E', 'P', 'R'};
  static constexpr std::array<uint8_t, 10> pmm = {
      0xF0, 0xF0, 0xFF, 0xF8, 0x00, 0x02, 'P', 'M', 'M', 0};
  bool haveEeprom = false, havePmm = false;
  for (const auto& span : info.spans) {
    auto contains = [&](const auto& header) {
      return std::search(span.data.begin(), span.data.end(), header.begin(), header.end()) !=
             span.data.end();
    };
    haveEeprom |= contains(eeprom);
    havePmm |= contains(pmm);
  }
  if (haveEeprom && havePmm) return "EEPROM + PMM";
  if (haveEeprom) return "EEPROM";
  return havePmm ? "PMM" : "";
}
std::string versionFromFiName(std::string_view name) {
  for (size_t i = 0; i + 4 < name.size(); ++i) {
    if ((name[i] == 'v' || name[i] == 'V') && name[i + 1] >= '0' && name[i + 1] <= '9') {
      size_t j = i + 1;
      bool dot = false;
      while (j < name.size() && ((name[j] >= '0' && name[j] <= '9') || name[j] == '.')) {
        if (name[j] == '.') dot = true;
        ++j;
      }
      if (dot) return version(std::string(name.substr(i + 1, j - i - 1)));
      break;
    }
  }
  return {};
}
}  // namespace

std::vector<FiascoComponent> inspectFiascoFile(const Model* model, std::string_view name, View data) {
  require(!data.empty() && data.front() == 0x0B, "Expected a DCT3 FIASCO 0B stream");
  std::vector<FiascoComponent> result;
  auto add = [&](const Part& part, View bytes) {
    auto& comp = result.emplace_back();
    comp.kind = part.mcu ? "mcu" : "ppm";
    comp.product = part.product;
    comp.version = part.version;
    comp.pack = part.pack;
    comp.address = part.mcu ? part.lo : part.ppm;
    comp.source = name;
    comp.data.assign(bytes.begin(), bytes.end());
  };
  const auto release = combined(data, true);
  if (!release.languages.empty()) {
    add(release.common.part, release.common.bytes);
    for (const auto& language : release.languages) add(language.part, language.bytes);
    return result;
  }
  const auto info = inspect(data);
  const bool settings = model && info.spans.back().end() > model->preserve();
  // A program may contain literal copies of header signatures. Do not infer
  // a settings component just because a string occurs in an MCU.
  auto blocks = settings || info.tags.empty() ? settingsType(info) : "";
  if (settings || !blocks.empty()) {
    auto& c = result.emplace_back();
    c.kind = "eeprom";
    c.settingsType = blocks;
    c.source = name;
    c.version = info.tags.empty() ? versionFromFiName(name) : version(info.tags.front().version);
    c.product = info.tags.empty() ? (model && model->product ? model->product : "")
                                  : info.tags.front().product;
    c.address = info.spans.front().start;
    c.data.assign(data.begin(), data.end());
  } else {
    const auto part = classify({}, info, model);
    require(!part.mcu || !part.ppm, "MCU and PPM must start on separate record boundaries");
    add(part, data);
  }
  return result;
}

FiascoInventory scanFiascoComponents(
    const Model* model, const std::vector<std::pair<std::string, Bytes>>& files) {
  FiascoInventory out;
  std::set<std::string> seen;
  for (const auto& [name, bytes] : files) {
    if (bytes.empty() || bytes[0] != 0x0B) continue;
    try {
      for (auto& comp : inspectFiascoFile(model, name, bytes)) {
        auto key = comp.kind + "|" + comp.product + "|" + comp.version + "|" + comp.pack + "|" +
                   std::to_string(comp.address) + "|" + hash(View(comp.data));
        if (seen.insert(key).second) out.components.push_back(std::move(comp));
      }
    } catch (const Error& e) {
      out.warnings.push_back(name + "  " + e.what());
    }
  }
  std::sort(out.components.begin(), out.components.end(),
            [](const FiascoComponent& a, const FiascoComponent& b) {
              return std::tie(a.kind, a.version, a.pack, a.product, a.source) <
                     std::tie(b.kind, b.version, b.pack, b.product, b.source);
            });
  return out;
}

std::string FiascoPackage::summary() const {
  std::string label =
      product + "  v" + version + "  PPM " + (pack.empty() ? "?" : pack) + "  " + hex(ppm);
  if (files.size() == 2)
    label += "   MCU  " + pathText(files[0].filename()) + "   PPM  " + pathText(files[1].filename());
  else if (files.size() == 1)
    label += "   MCU + PPM  " + pathText(files.front().filename());
  return label;
}

FiascoPackage FiascoFolder::select(std::string_view requested) const {
  const FiascoPackage* selected = nullptr;
  for (auto& item : packages) {
    if (!requested.empty() && lower(item.pack) != lower(std::string(requested))) continue;
    require(!selected,
            "Ambiguous FIASCO selection. Choose one release and pack or supply exact files.");
    selected = &item;
  }
  require(selected, "No matching FIASCO package. Use 'fiasco DIR' to list verified packs.");
  return *selected;
}

FiascoFolder readFiascoFolder(const fs::path& dir, const Model* model,
                              const std::function<void()>& checkpoint) {
  bool single = fs::is_regular_file(dir);
  require(single || fs::is_directory(dir), "Select a FIASCO file or release folder");
  FiascoFolder result;
  std::vector<Part> mcus, languages;
  std::vector<fs::path> paths;
  if (single)
    paths.push_back(dir);
  else
    for (const auto& entry : fs::directory_iterator(dir)) {
      if (checkpoint) checkpoint();
      if (entry.is_regular_file()) paths.push_back(entry.path());
    }
  std::sort(paths.begin(), paths.end());
  for (const auto& path : paths) {
    if (checkpoint) checkpoint();
    try {
      // Also support names like NHM2NX05.460 and NHM2NX05.46E.
      std::ifstream in(path, std::ios::binary);
      const auto ext = lower(pathText(path.extension()));
      if (in.peek() != 11) {
        require(!single && ext != ".fiasco" && ext != ".pkg", "Expected a DCT3 FIASCO 0B stream");
        continue;
      }
      auto bytes = readFile(path);
      auto embedded = embeddedPacks(bytes, path);
      if (!embedded.empty()) {
        if (model) {
          for (const auto& span : unpack(bytes))
            require(span.end() <= model->end(), "Package exceeds the selected flash window");
        }
        require(result.packages.size() + embedded.size() <= 4096, "Too many language packs");
        result.components += unsigned(embedded.size()) + 1;
        result.packages.insert(result.packages.end(), embedded.begin(), embedded.end());
        continue;
      }
      auto info = inspect(bytes);
      auto part = classify(path, info, model);
      ++result.components;
      if (part.mcu && part.ppm)
        result.packages.push_back({part.product, part.version, part.pack, part.ppm, {path}});
      else if (part.mcu)
        mcus.push_back(std::move(part));
      else
        languages.push_back(std::move(part));
    } catch (const Error& e) {
      if (single) throw;
      result.warnings.push_back(pathText(path.filename()) + "  " + e.what());
    }
  }
  for (const auto& language : languages) {
    bool matched = false;
    for (const auto& code : mcus) {
      if (code.product != language.product || code.version != language.version ||
          code.hi > language.lo)
        continue;
      require(result.packages.size() < 4096,
              "Too many FIASCO combinations. Select one release folder.");
      result.packages.push_back(
          {code.product, code.version, language.pack, language.ppm, {code.file, language.file}});
      matched = true;
    }
    if (!matched)
      result.warnings.push_back(pathText(language.file.filename()) + "  No compatible MCU");
  }
  std::sort(result.packages.begin(), result.packages.end(), [](const auto& a, const auto& b) {
    return std::tie(a.product, a.version, a.pack, a.files) <
           std::tie(b.product, b.version, b.pack, b.files);
  });
  return result;
}
}  // namespace dct3
