#pragma once
#include "store.hpp"

namespace dct3::ui {
// Each item has a stable identifier independent of display names and counts.
// Browsing the library never changes the programmer's target.
enum class LibraryKind {
  Root, Board, Recovery, Hardware, Identities, Revision, Snapshots, Snapshot,
  History, Event, Model, Product, Recipe
};
enum class FieldStyle { Property, Code, Section, Note, Verified, Caution, Link };
struct ProfileField {
  std::string label, value;
  FieldStyle style;
  int target = -1;
};
struct ProfileNode {
  std::string label, owner, id, title, subtitle;
  LibraryKind kind = LibraryKind::Root;
  int depth = 0, parent = -1;
  int missingComponentsAt = -1;  // Older FIASCO recipes have no component index.
  bool expanded = false, bound = false, recovery = false;
  const Model* importModel = nullptr;
  bool canOpenImage = false;
  bool canBind = false, canWrite = false, canCompose = false, verifiedBase = false;
  std::vector<int> children;
  std::vector<ProfileField> fields;
  bool hasChildren() const { return !children.empty(); }
  std::string key() const;
  std::string text() const;
};
std::string timestamp(const std::string& id);
std::string formatLabel(const std::string& format);
void loadLibraryComponents(const Store& store, ProfileNode& node);
ProfileNode modelProfile(const Model& model);
std::vector<ProfileNode> buildLibrary(const Store& store);
bool canUseRecipe(const Json& recipe, bool forWrite, bool fromSnapshot = false);
}  // namespace dct3::ui
