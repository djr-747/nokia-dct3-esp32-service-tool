#pragma once
#include "bench.hpp"
#include "core.hpp"
#include <map>
#include <set>
#include <sstream>
#include <tuple>

namespace dct3 {
inline std::string ledger() {
  using Group = std::tuple<std::string, std::string, std::string, std::string>;
  std::map<Group, std::map<unsigned, std::string>> rows;
  for (const auto& c : chips) {
    const std::string name = c.name;
    const std::string maker = name.substr(0, name.find(' '));
    std::string family;
    switch (c.family) {
      case Family::C3: family = "C3"; break;
      case Family::B3: family = "B3"; break;
      case Family::ST: family = "M28W160T"; break;
      case Family::Sharp:
        family = name.substr(maker.size() + 1);
        family = family.substr(0, family.find(' '));
        break;
      case Family::Amd: family = "29LV"; break;
      case Family::Atmel: family = "49BV"; break;
      case Family::I28F008: family = "28F008"; break;
      case Family::Array: family = "Array only"; break;
    }
    if (c.stationWritable()) family += c.bottom ? " bottom" : " top";
    auto& cell = rows[{maker, family, c.stationWritable() ? "Yes" : "No",
                       c.emulatorWritable() ? "Yes" : "No"}][c.kib ? c.kib : c.mib * 1024u];
    if (!cell.empty()) cell += " ";
    cell += "`" + hex(c.id, 8) + "`";
  }
  std::ostringstream s;
  s << "<!-- BEGIN generated ledger -->\n"
       "### Flash catalogue\n\n"
       "The catalogue recognises " << std::size(chips) << " manufacturer and device IDs. "
       "Each ID contains two big-endian 16-bit words. The last two columns show which "
       "writers are compiled for the physical station and the emulator.\n\n"
       "| Maker | Part family | 128 KiB | 256 KiB | 512 KiB | 1 MiB | 2 MiB | 4 MiB | RS01 write | D3FP write |\n"
       "| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |\n";
  for (auto& [key, columns] : rows) {
    const auto& [maker, family, physical, guest] = key;
    s << "| " << maker << " | " << family;
    for (unsigned size : {128u, 256u, 512u, 1024u, 2048u, 4096u})
      s << " | " << (columns[size].empty() ? "—" : columns[size]);
    s << " | " << physical << " | " << guest << " |\n";
  }
  s << "\n### Physical handset tests\n\n"
       "| Phone | Board or unit | Flash ID | Completed on the bench | Observations |\n"
       "| --- | --- | --- | --- | --- |\n";
  std::set<std::pair<std::string, uint32_t>> seen;
  for (const auto& b : bench) {
    const auto& m = modelOf(b.model);
    const auto* chip = findChip(b.id);
    require(chip && chip->size() == m.size() && seen.emplace(b.model, b.id).second,
            "Invalid or duplicate bench entry for " + std::string(b.model));
    s << "| " << m.name << " | " << b.unit << " | `" << hex(b.id, 8) << "` | " << b.result
      << " | " << b.limit << " |\n";
  }
  s << "<!-- END generated ledger -->";
  return s.str();
}

inline std::string ledgerDocument(const fs::path& path) {
  const auto file = readFile(path);
  std::string text(file.begin(), file.end());
  const std::string begin = "<!-- BEGIN generated ledger -->", end = "<!-- END generated ledger -->";
  const auto first = text.find(begin), last = text.find(end);
  require(first != std::string::npos && last != std::string::npos && first < last &&
              first == text.rfind(begin) && last == text.rfind(end), "Missing or duplicate ledger markers");
  text.replace(first, last + end.size() - first, ledger());
  const std::string eb = "<!-- BEGIN serial capacities -->", ee = "<!-- END serial capacities -->";
  const auto p = text.find(eb), q = text.find(ee);
  require(p != std::string::npos && q != std::string::npos && p < q &&
              p == text.rfind(eb) && q == text.rfind(ee), "Missing or duplicate EEPROM markers");
  std::map<unsigned, std::set<std::string>> capacities;
  for (const auto& m : models)
    if (m.board.i2c.kib) capacities[m.board.i2c.kib].insert(m.name);
  std::ostringstream table;
  table << eb << "\n| EEPROM size | Handsets |\n| --- | --- |\n";
  for (const auto& [kib, names] : capacities) {
    table << "| " << kib << " KiB | ";
    for (const auto& name : names) table << (name == *names.begin() ? "" : ", ") << name;
    table << " |\n";
  }
  text.replace(p, q - p, table.str());
  return text;
}
}  // namespace dct3
