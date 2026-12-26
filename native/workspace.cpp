#include "workspace.hpp"
#include "store.hpp"

namespace dct3::ui {
std::string Workspace::folderName(const Model& model, std::string_view owner, bool emulated) {
  // Use catalogue names and normalized COBBA only. Labels, IMEIs and imported
  // filenames can be private, ambiguous or invalid as Windows path components.
  const auto target = emulated ? "emulator" : owner.empty() ? "unassigned" : normalizeCobba(owner);
  return std::string(model.name) + "-" + model.product + "_" + target;
}
Workspace::Workspace(const fs::path& root, const Model& model, std::string_view owner,
                     bool emulated, std::string time)
    : directory(root / folderName(model, owner, emulated)) {
  // now() is UTC, YYYYMMDD-HHMMSSZ. Keep Explorer's name sort chronological.
  stamp = time.substr(0, 4) + "-" + time.substr(4, 2) + "-" + time.substr(6, 2) +
          "_" + time.substr(9, 2) + "-" + time.substr(11, 2) + "-" + time.substr(13);
}

fs::path Workspace::fresh(std::string_view action, std::string_view extension) const {
  const auto stem = stamp + "_" + std::string(action);
  for (unsigned n = 1; n <= 999; ++n) {
    const auto suffix = n == 1 ? std::string() : "-" + std::to_string(n);
    const auto path = directory / (stem + suffix + std::string(extension));
    auto partial = path;
    partial += ".partial";
    if (!fs::exists(path) && !fs::exists(partial)) return path;
  }
  throw Error("Choose a different workspace folder.");
}

std::string outputScope(Scope scope) {
  switch (scope) {
    case Scope::Program: return "MCU-PPM";
    case Scope::Mcu: return "MCU";
    case Scope::Ppm: return "PPM";
    case Scope::Eeprom: return "EEPROM";
    case Scope::Full: return "full";
    case Scope::Erase: return "erase";
    case Scope::Range: return "range";
  }
  throw Error("Unknown write scope");
}
}  // namespace dct3::ui
