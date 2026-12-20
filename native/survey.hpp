#pragma once
#include "core.hpp"
#include <algorithm>
#include <map>
#include <set>
#include <sstream>

namespace dct3 {
// Stock firmware contains data tables with a local driver index and a
// pair of x16 ID words. A selector is only meaningful within its table.
class FirmwareSurvey {
  using Table = std::vector<std::pair<unsigned, uint32_t>>;
  struct Evidence {
    std::set<unsigned> selectors;
    std::set<std::string> boards;
  };
  std::map<uint32_t, Evidence> parts;
  std::set<Table> tables;
  std::set<std::string> boards;
  size_t images = 0, matched = 0;

  static bool row(View v, size_t pos, unsigned step) {
    if (pos + step > v.size() || (step == 8 && v[pos])) return false;
    const size_t p = pos + step - 7;
    if (!v[p] || v[p] > 5 || v[p + 5] != 0xff || v[p + 6] != 0xff) return false;
    const auto maker = be(v, p + 1, 2);
    return std::any_of(std::begin(chips), std::end(chips),
                       [maker](const Chip& c) { return (c.id >> 16) == maker; });
  }
  template<class T> static std::string list(const std::set<T>& items) {
    std::ostringstream out;
    const char* separator = "";
    for (const auto& item : items) {
      out << separator << item;
      separator = ", ";
    }
    return out.str();
  }

 public:
  void inspect(const std::string& model, View data) {
    ++images;
    bool hit = false;
    for (const unsigned step : {7u, 8u}) {
      for (size_t pos = 0; pos + 2 * step <= data.size();) {
        if (!row(data, pos, step)) {
          ++pos;
          continue;
        }
        Table table;
        std::set<uint32_t> anchors;
        while (row(data, pos, step)) {
          const auto id = be(data, pos + step - 6);
          table.emplace_back(data[pos + step - 7], id);
          if (findChip(id)) anchors.insert(id);
          pos += step;
        }
        // A repeated part or a wildcard by itself is weak evidence.
        if (anchors.size() < 2) continue;
        tables.insert(table);
        boards.insert(model);
        hit = true;
        for (auto [selector, id] : table) {
          if ((id & 0xffff) == 0xffff) continue;
          parts[id].selectors.insert(selector);
          parts[id].boards.insert(model);
        }
      }
    }
    if (hit) ++matched;
  }

  std::string report() const {
    std::ostringstream s;
    s << images << " images, " << matched << " with tables, " << tables.size()
      << " distinct tables, " << boards.size() << " models\n\n"
         "| ID | Selector | Models with a matching table entry |\n"
         "| --- | --- | --- |\n";
    for (const auto& [id, evidence] : parts)
      s << "| `" << hex(id, 8) << "` | " << list(evidence.selectors) << " | "
        << list(evidence.boards) << " |\n";
    return s.str();
  }
};

inline std::string surveyFirmware(const fs::path& dir) {
  require(fs::is_directory(dir), "Supply a firmware directory containing model folders");
  FirmwareSurvey survey;
  size_t count = 0;
  for (const auto& folder : fs::directory_iterator(dir)) {
    const auto name = pathText(folder.path().filename());
    if (name.empty() || name.front() < '0' || name.front() > '9' ||
        folder.is_symlink() || !folder.is_directory()) continue;
    for (const auto& file : fs::recursive_directory_iterator(folder)) {
      if (file.is_symlink() || !file.is_regular_file()) continue;
      const auto ext = file.path().extension();
      if (ext == ".fls" || ext == ".FLS") {
        survey.inspect(name, readFile(file.path()));
        ++count;
      }
    }
  }
  require(count, "No flat firmware files under the model folders");
  return survey.report();
}
}  // namespace dct3
