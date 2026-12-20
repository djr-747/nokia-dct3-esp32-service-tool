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
  require(!filter || m->mib == filter->mib, "Different flash chip capacity");
  Part part;
  part.file = path;
  part.product = info.tags.front().product;
  part.version = version(info.tags.front().version);
  part.lo = info.spans.front().start;
  part.hi = info.spans.back().end();
  require(part.hi <= m->end(), "Data outside flash");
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
Release combined(View data) {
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
  if (languages < 2) return {};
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

std::string FiascoPackage::summary() const {
  std::string label =
      product + "  v" + version + "  PPM " + (pack.empty() ? "?" : pack) + "  " + hex(ppm);
  for (const auto& path : files) label += "   " + pathText(path.filename());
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
        const auto& selected = embedded.front();
        bool compatible = !model;
        for (const auto& m : models)
          if (m.product == selected.product && model && model->mib == m.mib) compatible = true;
        if (!compatible) continue;
        require(result.packages.size() + embedded.size() <= 4096, "Too many language packs");
        result.components += unsigned(embedded.size()) + 1;
        result.packages.insert(result.packages.end(), embedded.begin(), embedded.end());
        continue;
      }
      auto info = inspect(bytes);
      if (model && !info.matches.empty() && info.matches.front()->mib != model->mib) continue;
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
