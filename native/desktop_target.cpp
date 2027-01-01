// Only explicit target selection changes the active board, identity and Base.
#include "desktop.hpp"
#include <algorithm>

namespace dct3::ui {
void Desktop::changePhone(const Model& m) {
  if (options.request.model != &m) {
    if (!options.powerSpecified && model().board.chargerStart != m.board.chargerStart) {
      if (!m.board.chargerStart) {
        handsetPower = options.request.power;
        options.request.power = Power::Button;
      } else {
        options.request.power = handsetPower;
      }
    }
    clearBoard();
    options.target.bounds = {};
  }
  options.request.model = &m;
  options.geometry = nullptr;
  first = hex(Base);
  last = hex(m.end() - 1);
  say(std::string("Nokia ") + m.name + "  /  " + m.product + "   " + range(Base, m.end()) + "   " +
          profileStatus(m),
      Blue);
  if (*m.note) say(m.note);
  advise();
}
std::string Desktop::latestVerifiedBackup(std::string_view owner, const Model* fitted) const {
  try {
    auto store = profileStore();
    if (!store.initialized() || !store.boardExists(owner)) return {};
    auto snaps = store.snapshots(std::string(owner));
    for (auto it = snaps.rbegin(); it != snaps.rend(); ++it)
      if (it->settings != SettingsReadback::Incomplete && it->emulated == emulated() &&
          snapshotUsableAsBase(*it) &&
          (!fitted || &it->profile() == fitted)) return it->id;
  } catch (const Error&) {
  }
  return {};
}
void Desktop::refreshActiveBoardState() {
  if (activeBoard.empty()) {
    activeBoardModel.clear();
    activeBoardProduct.clear();
    activeBoardBackup.clear();
    return;
  }
  try {
    auto store = profileStore();
    if (!store.initialized() || !store.boardExists(activeBoard)) {
      clearBoard();
      return;
    }
    auto profile = store.board(activeBoard);
    activeBoardModel = profile["hardware"]["model"].stringOr();
    activeBoardProduct = profile["hardware"]["product"].stringOr();
    activeBoardBackup = latestVerifiedBackup(activeBoard, &model());
  } catch (const Error&) {
    activeBoardBackup.clear();
  }
}
void Desktop::saveUiPreference(Control changed) {
  try {
    auto store = profileStore();
    if (!store.initialized()) store.init();
    auto prefs = store.preferences();
    // A command-line override, a profile without an LCD or another open
    // window must not change unrelated settings when the operator picks power.
    switch (changed) {
      case PowerList: prefs["power"] = powerArgument(options.request.power); break;
      case CompressRead: prefs["compress_read"] = options.request.compressRead; break;
      case CompressWrite: prefs["compress_write"] = options.request.compressWrite; break;
      case Lcd: prefs["lcd"] = lcd(); break;
      default: return;
    }
    store.savePreferences(prefs);
  } catch (const std::exception& e) {
    say("Preference applies to this session only. " + std::string(e.what()), Red);
  }
}
void Desktop::forgetStagedInput() {
  stagedIdentityDecision.clear();
  if (boardInput || !options.recipe.empty()) {
    options.target = {};
    options.request.overwrite = false;
  }
  boardInput = false;
  options.recipe.clear();
}
void Desktop::clearBoard() {
  if (!activeBoard.empty() || source.starts_with("board://")) source.clear();
  if (boardInput || !options.recipe.empty()) {
    options.files.clear();
    options.packageCode.clear();
    marker = 0;
    summary.clear();
  }
  forgetStagedInput();
  activeBoard.clear();
  activeBoardModel.clear();
  activeBoardProduct.clear();
  activeBoardBackup.clear();
  options.cobba.clear();
  options.imei.clear();
  options.allowIdentityChange = false;
  serviceForm = {};
  provisionForm = {};
  inFlashForm = {};
  eepromForm = {};
}
void Desktop::fillBoardForms(const IdentityRecord& id) {
  provisionForm.cobba = serviceForm.cobba = eepromForm.cobba = activeBoard;
  provisionForm.imei = serviceForm.imei = eepromForm.imei = id.imei;
  provisionForm.originalImei = id.originalImei.empty() ? id.imei : id.originalImei;
  provisionForm.serial = id.serial;
  provisionForm.seccode = eepromForm.seccode = id.seccode.empty() ? "12345" : id.seccode;
  serviceForm.msid = id.msid;
  serviceForm.flashCrc = eepromForm.flashCrc = id.flashCrc;
}

void Desktop::activateBoard(std::string_view owner, TargetSelection selection, const Model* fitted) {
  auto store = profileStore();
  auto cobba = normalizeCobba(owner);
  auto profile = store.board(cobba);
  auto modelName = profile["hardware"]["model"].stringOr();
  auto id = store.boardIdentity(cobba);
  const bool announce = selection != TargetSelection::Startup;
  const bool switching = activeBoard != cobba;
  if (!fitted && !switching && modelName == model().name) fitted = &model();
  const auto& m = store.boardModel(cobba, fitted);
  auto backup = latestVerifiedBackup(cobba, &m);
  // Resolve everything first. A missing profile must leave the current target intact.
  const bool setBase = selection == TargetSelection::Use ||
                       (announce && (switching || options.request.model != &m)) ||
                       (source.empty() && !options.geometry);
  if (switching && announce) {
    clearBoard();
    options.target.bounds = {};
  }
  if (options.request.model != &m) {
    if (announce) changePhone(m);
    else options.request.model = &m;
  }
  options.storeRoot = store.root;
  options.cobba = activeBoard = cobba;
  activeBoardModel = modelName;
  activeBoardProduct = profile["hardware"]["product"].stringOr();
  activeBoardBackup = backup;
  fillBoardForms(id);
  if (setBase) {
    source = backup.empty() ? "" : boardSnapshotReference(cobba, backup);
    options.geometry = nullptr;
  }
  if (announce)
    say("Active handset " + cobba + "   " + modelName + " " + activeBoardProduct +
            (backup.empty() ? "   No verified backup. Use Backup to create one."
                            : "   Verified backup " + backup),
        backup.empty() ? Red : Good);
}
void Desktop::stageWrite(std::string_view owner, const fs::path& path,
                         std::string_view scope, std::string recipe, const Model* fitted) {
  // Old snapshots did not record a write scope. Default to program only.
  Target target;
  if (scope == "mcu") target.scope = Scope::Mcu;
  else if (scope == "ppm") target.scope = Scope::Ppm;
  else if (scope == "eeprom") target.scope = Scope::Eeprom;
  else if (scope == "full") target.scope = Scope::Full;
  else require(scope.empty() || scope == "program", "Unknown snapshot write scope");
  // The library has already removed package headers and applied record addresses.
  target.custom = target.scope == Scope::Full;
  activateBoard(owner, TargetSelection::Prepare, fitted);
  target.bounds = options.target.bounds;
  options.target = target;
  options.files = {path};
  options.packageCode.clear();
  options.recipe = std::move(recipe);
  options.request.overwrite = false;
  boardInput = true;
  advise();
  modal = Modal::Closed;
  this->owner = Nil;
  error.clear();
  setFocus(Mode);
  reviewSelectedIdentity();
  dirty = true;
}

Workspace Desktop::workspace(const Model& m, std::string_view owner, bool emulator) const {
  auto root = fromText(output);
  if (root.empty()) root = options.output;
  if (!fs::is_directory(root)) root = fs::current_path() / "dct3-output";
  return Workspace(root, m, owner, emulator);
}
fs::path Desktop::destination(const Options& job, Control operation) const {
  // Supplying an exact new name still opts out of the folder convention.
  if (!output.empty() && !fs::is_directory(fromText(output))) return fromText(output);
  const auto work = workspace();
  switch (operation) {
    case Backup: return work.fresh("NOR-backup");
    case Read: return work.fresh("NOR-read") / "read.fls";
    case Write: {
      auto name = std::string(job.recovery ? "recovery" : job.fast ? "fast-write" : "write");
      return work.fresh(name + "-" + outputScope(job.target.scope)) / "readback.fls";
    }
    case Split: return work.fresh("split");
    case Assemble: return work.fresh("assembled", ".fls");
    case Join: return work.fresh("joined", ".fls");
    case Simulate: return work.fresh("simulated-" + outputScope(job.target.scope), ".fls");
    default: throw Error("No output path for this action");
  }
}
void Desktop::loadActiveBoard(const Model* requestedModel) {
  try {
    auto store = profileStore();
    if (!store.initialized()) return;
    options.storeRoot = store.root;
    std::string pick;
    if (!options.cobba.empty())
      pick = normalizeCobba(options.cobba);
    else if (source.starts_with("board://"))
      pick = normalizeCobba(source.substr(8, source.find('/', 8) - 8));
    else {
      const auto boards = store.boards();
      if (boards.size() == 1) pick = boards.front();
    }
    if (pick.empty() || !store.boardExists(pick)) return;
    auto name = store.board(pick)["hardware"]["model"].stringOr();
    if (requestedModel && name != requestedModel->name) return;
    activateBoard(pick, TargetSelection::Startup, requestedModel);
  } catch (const std::exception& e) {
    say(std::string("Handset store unavailable. ") + e.what(), Red);
  }
}
std::string Desktop::normalizeBaseInput(std::string input) const {
  if (input.empty() || input.starts_with("board://") || input.starts_with("recipe://")) return input;
  std::error_code ec;
  auto root = fs::absolute(options.storeRoot.empty() ? defaultStoreRoot() : options.storeRoot, ec)
                  .lexically_normal();
  auto boardsDir = (root / "boards").lexically_normal();
  auto p = fs::absolute(fromText(input), ec).lexically_normal();
  auto rel = p.lexically_relative(boardsDir);
  if (rel.empty() || *rel.begin() == "..") return input;
  auto ownerText = rel.begin()->string();
  std::string owner;
  try {
    owner = normalizeCobba(ownerText);
  } catch (const Error&) {
    return input;
  }
  Store store(root);
  require(store.initialized(), "No store at " + pathText(root));
  require(store.boardExists(owner), "Board profile " + owner + " is not in store " + pathText(root));
  auto backup = latestVerifiedBackup(owner);
  require(!backup.empty(),
          "Board " + owner + " has no verified backup snapshot. Run Backup first, or choose a backup pair file/folder.");
  return boardSnapshotReference(owner, backup);
}
void Desktop::chooseActiveBoard() {
  try {
    auto store = profileStore();
    if (!store.initialized() || store.boards().empty()) {
      openStore();
      if (modal == Modal::Profiles) perform(TreeAddHandset);
      return;
    }
    treeBoardList.clear();
    std::vector<Item> rows;
    for (const auto& owner : store.boards()) {
      auto profile = store.board(owner);
      auto backup = latestVerifiedBackup(owner);
      std::string label = std::string(owner == activeBoard ? "* " : "  ") + owner + "   " +
                          profile["hardware"]["model"].stringOr() + " " +
                          profile["hardware"]["product"].stringOr();
      if (backup.empty())
        label += "   no verified backup";
      else
        label += "   backup " + backup;
      treeBoardList.push_back(owner);
      rows.push_back({label, ActiveBoardPick, int(treeBoardList.size() - 1)});
    }
    int current = 0;
    for (int i = 0; i < int(rows.size()); ++i)
      if (treeBoardList[size_t(i)] == activeBoard) current = i;
    rows.push_back({"Add handset...", ActiveBoardPick, -1});
    if (!activeBoard.empty()) rows.push_back({"Clear active handset", ActiveBoardPick, -2});
    popup(ActiveBoardPick, std::move(rows), current, std::min(700, w - 60));
  } catch (const Error& e) {
    alert("Select handset", e.what());
  }
}
void Desktop::selectBase(std::string value) {
  source = std::move(value);
  // Raw files can use the operator's offline geometry. Paired backups
  // and board snapshots supply their own chip and memory map.
  std::error_code ec;
  if (source.empty() || source.starts_with("board://") ||
      fromText(source).filename() == "pair.txt" || fs::is_directory(fromText(source), ec))
    options.geometry = nullptr;
  say(source.empty() ? "Base cleared" : "Base set to " + source, source.empty() ? Blue : Good);
  reviewSelectedIdentity();
  dirty = true;
}
void Desktop::chooseBase() {
  if (activeBoard.empty()) {
    browse(PickSource);
    return;
  }
  try {
    auto store = profileStore();
    require(store.initialized(), "No store at " + pathText(store.root));
    treeBaseList.clear();
    std::vector<Item> rows;
    auto snaps = store.snapshots(activeBoard);
    bool firstBackup = true;
    for (auto it = snaps.rbegin(); it != snaps.rend(); ++it) {
      if (it->emulated != emulated() || !snapshotUsableAsBase(*it) ||
          &it->profile() != &model()) continue;
      auto ref = boardSnapshotReference(activeBoard, it->id);
      bool current = source == ref;
      std::string kind = it->settings == SettingsReadback::Incomplete ? "Check settings" :
                         it->trust == "verified-readback" ? "Verified readback" : "Verified backup";
      std::string label = std::string(current ? "* " : "  ") + kind + "   " +
                          it->id + "   " + it->model + "   " + it->audit +
                          (firstBackup ? "   latest" : "");
      firstBackup = false;
      treeBaseList.push_back(ref);
      rows.push_back({label, BasePick, int(treeBaseList.size() - 1)});
    }
    if (rows.empty())
      rows.push_back({"No verified backup stored for board " + activeBoard +
                          " - run Backup first",
                      BasePick, -3});
    rows.push_back({"Browse backup folder, pair.txt or image file...", BasePick, -1});
    rows.push_back({"Clear base", BasePick, -2});
    int selected = 0;
    for (int i = 0; i < int(rows.size()); ++i)
      if (rows[size_t(i)].v >= 0) {
        selected = i;
        break;
      }
    for (int i = 0; i < int(rows.size()); ++i)
      if (rows[size_t(i)].v >= 0 &&
          treeBaseList[size_t(rows[size_t(i)].v)] == source) {
        selected = i;
        break;
      }
    popup(BasePick, std::move(rows), selected, std::min(700, w - 60));
  } catch (const Error& e) {
    alert("Choose base", e.what());
  }
}
}  // namespace dct3::ui
