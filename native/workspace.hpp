#pragma once
#include "link.hpp"

namespace dct3::ui {
// Names for automatically generated desktop output only. An explicit output
// filename remains exact and the command-line host owns its own paths.
struct Workspace {
  fs::path directory;
  std::string stamp;
  static std::string folderName(const Model& model, std::string_view owner, bool emulated);
  Workspace(const fs::path& root, const Model& model, std::string_view owner,
            bool emulated, std::string time = now());
  // Files and operation directories share the same chronological sort order.
  fs::path fresh(std::string_view action, std::string_view extension = {}) const;
};
std::string outputScope(Scope scope);
}  // namespace dct3::ui
