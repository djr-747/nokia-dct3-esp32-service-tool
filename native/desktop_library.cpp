#include "desktop.hpp"
#include <algorithm>

namespace dct3::ui {
using Kind = LibraryKind;

std::vector<int> Desktop::visibleTree() const {
  std::vector<int> out;
  auto walk = [&](auto&& self, int index) -> void {
    out.push_back(index);
    const auto& node = treeNodes[index];
    if (node.expanded)
      for (int child : node.children) self(self, child);
  };
  for (int i = 0; i < int(treeNodes.size()); ++i)
    if (treeNodes[i].parent < 0) walk(walk, i);
  return out;
}

void Desktop::rebuildTreeSelection() {
  treeVisible = visibleTree();
  if (treeVisible.empty()) return;
  auto it = std::find(treeVisible.begin(), treeVisible.end(), treeSel);
  if (it == treeVisible.end()) {
    it = treeVisible.begin();
    treeSel = *it;
  }
  const int pos = int(it - treeVisible.begin());
  treeTop = std::clamp(treeTop, std::max(0, pos - treeRows + 1), pos);
  treeTop = std::min(treeTop, std::max(0, int(treeVisible.size()) - treeRows));
  treeDetailTop = 0;
  setFocus(TreeRow);
}
void Desktop::selectTreeNode(int node) {
  if (node < 0 || node >= int(treeNodes.size())) return;
  treeSel = node;
  libraryStatus.clear();
  if (treeNodes[node].missingComponentsAt >= 0)
    loadLibraryComponents(profileStore(), treeNodes[node]);
  for (int i = treeNodes[node].parent; i >= 0; i = treeNodes[i].parent)
    treeNodes[i].expanded = true;
  rebuildTreeSelection();
}
void Desktop::selectLibraryRecord(std::string_view owner, std::string_view record) {
  for (int i = 0; i < int(treeNodes.size()); ++i) {
    const auto& n = treeNodes[i];
    if (n.owner == owner && n.id == record) {
      selectTreeNode(i);
      return;
    }
  }
}
void Desktop::toggleTree(int node) {
  if (node < 0 || node >= int(treeNodes.size()) || !treeNodes[node].hasChildren()) return;
  treeNodes[node].expanded = !treeNodes[node].expanded;
  selectTreeNode(node);
}
void Desktop::openTreeItem(int node) {
  selectTreeNode(node);
  const auto& n = treeNodes.at(treeSel);
  if (n.hasChildren()) toggleTree(treeSel);
  else if (n.kind == Kind::Snapshot) perform(TreeViewSnapshot);
  else if (n.kind == Kind::Recipe && n.canWrite) perform(TreeFlashRecipe);
}

void Desktop::moveTree(int delta, bool page) {
  if (treeVisible.empty()) return;
  auto pos = std::find(treeVisible.begin(), treeVisible.end(), treeSel) - treeVisible.begin();
  const int step = page ? std::max(1, treeRows - 1) : 1;
  selectTreeNode(treeVisible[std::clamp(int(pos) + delta * step, 0, int(treeVisible.size()) - 1)]);
}
void Desktop::openStore() {
  try {
    auto store = profileStore();
    if (!store.initialized()) store.init();
    auto next = buildLibrary(store);
    std::string selection;
    std::map<std::string, bool> expanded;
    if (treeSel >= 0 && treeSel < int(treeNodes.size())) selection = treeNodes[treeSel].key();
    for (const auto& node : treeNodes) expanded[node.key()] = node.expanded;
    treeSel = 0;
    for (int i = 0; i < int(next.size()); ++i) {
      auto& n = next[i];
      const auto key = n.key();
      if (auto it = expanded.find(key); it != expanded.end()) n.expanded = it->second;
      if (key == selection || (selection.empty() && n.kind == Kind::Board && n.owner == activeBoard))
        treeSel = i;
    }
    treeNodes = std::move(next);
    options.storeRoot = store.root;
    storePathText = pathText(store.root);
    modal = Modal::Profiles;
    owner = Nil;
    selectTreeNode(treeSel);
  } catch (const std::exception& e) {
    alert("Handset library", e.what());
  }
}
void Desktop::refreshTree() {
  if (modal == Modal::Profiles) openStore();
}

int Desktop::treeSection(Kind kind) const {
  if (treeSel < 0 || treeSel >= int(treeNodes.size())) return -1;
  int root = treeSel;
  while (root >= 0 && treeNodes[root].kind != Kind::Board && treeNodes[root].kind != Kind::Recovery)
    root = treeNodes[root].parent;
  if (root < 0) return -1;
  for (int child : treeNodes[root].children)
    if (treeNodes[child].kind == kind) return child;
  return -1;
}

std::vector<Item> Desktop::libraryMenu(int index) const {
  const auto& n = treeNodes.at(treeSel);
  const auto count = [&](Kind kind) {
    int group = treeSection(kind);
    return group < 0 ? size_t(0) : treeNodes[group].children.size();
  };
  const auto snapshots = count(Kind::Snapshots);
  const bool record = n.bound || n.recovery;
  const bool image = n.kind == Kind::Snapshot;
  switch (index) {
    case 0:
      return {{"Add handset...\tCtrl+N", TreeAddHandset},
              {"Add recipe...", TreeAddRecipe},
              {"Import bundle...\tCtrl+I", TreeImportBundle},
              {"Export bundle...\tCtrl+E", TreeExportBundle, 0, record},
              {"Close\tEsc", Cancel}};
    case 1:
      return {{"Use handset", TreeActivate, 0, n.bound && n.owner != activeBoard},
              {"Add identity revision...", TreeAddIdentity, 0, record},
              {"Read identity", TreeReadIdentity, 0, n.bound},
              {"Compare revisions...", TreeDiffIdentity, 0, count(Kind::Identities) > 1},
              {"Delete identity revision...\tDel", TreeDeleteIdentity, 0, n.kind == Kind::Revision},
              {"Post-boot check", TreePostCheck, 0, n.bound},
              {"Bind to board...", TreeBindRecovery, 0, n.canBind}};
    case 2:
      return {{image ? "View snapshot" : "View snapshot...", TreeViewSnapshot, 0, snapshots > 0},
              {"Edit a copy...", TreeEditSnapshot, 0, n.bound && snapshots > 0},
              {"Compare snapshots...", TreeDiffSnapshot, 0, snapshots > 1},
              {"Compose from snapshot...", TreeComposeSnapshot, 0,
               n.bound && snapshots > 0 && (!image || n.canCompose)},
              {"Use as Base", TreeUseBase, 0, n.bound && n.verifiedBase},
              {"Prepare write...", TreeWriteSnapshot, 0,
               n.bound && snapshots > 0 && (!image || n.canWrite)}};
    case 3:
      return {{"Add recipe...", TreeAddRecipe},
              {"Open original image", TreeOpenImage, 0, n.canOpenImage},
              {"Compose for handset...", TreeCompose, 0, n.bound},
              {"Prepare write...", TreeFlashRecipe, 0, n.bound || (n.kind == Kind::Recipe && n.canWrite)}};
    case 4:
      return {{"Hardware", TreeSection, int(Kind::Hardware), record},
              {"Identity revisions", TreeSection, int(Kind::Identities), record},
              {"Backups and snapshots", TreeSection, int(Kind::Snapshots), record},
              {"History", TreeSection, int(Kind::History), record},
              {"Refresh\tF5", TreeRefresh}};
    default: return {};
  }
}

void Desktop::askDeleteIdentity() {
  if (modal != Modal::Profiles) return;
  const auto& node = treeNodes.at(treeSel);
  if (node.kind != Kind::Revision) return;
  const auto ids = profileStore().identities(node.owner);
  auto it = std::find_if(ids.begin(), ids.end(), [&](const auto& r) { return r.id == node.id; });
  require(it != ids.end(), "Revision no longer available. Refresh the library.");
  treeIdentityOwner = node.owner;
  pendingDeletion = *it;
  title = "Delete this identity revision?";
  body = treeNodes.at(treeNodes.at(node.parent).parent).label + "\n" +
         "Revision    " + it->id + "\nSource    " + it->source;
  if (!it->label.empty()) body += "\nLabel    " + it->label;
  if (!it->imei.empty()) body += "\nIMEI    " + it->imei;
  if (!it->originalImei.empty()) body += "\nOriginal IMEI    " + it->originalImei;
  if (!it->serial.empty()) body += "\nSerial    " + it->serial;
  body += "\n\nThis permanently removes the selected revision from the library.\n"
          "The handset, backups, other revisions and service history will stay intact.";
  if (ids.size() == 1) body += "\nWARNING   This is the last identity revision for this record.";
  question = Question::DeleteIdentity;
  modal = Modal::Question;
  setFocus(Cancel);
}

void Desktop::confirmDeleteIdentity() {
  auto store = profileStore();
  store.deleteIdentity(treeIdentityOwner, pendingDeletion);
  say("Deleted identity revision " + pendingDeletion.id + " from " + treeIdentityOwner);
  dismiss();
  identityCandidates.clear();
  treeIdentityList.clear();
  identityForm = {};
  if (activeBoard == treeIdentityOwner) {
    options.imei.clear();
    inFlashForm = {};
    fillBoardForms(store.boardIdentity(activeBoard));
  }
  // Keep the handset expanded and select its identity folder, even when empty.
  selectTreeNode(treeSection(Kind::Identities));
  refreshTree();
}

// Keep only the main next steps visible. The menu bar exposes the full set.
std::vector<Item> Desktop::libraryActions() const {
  const auto& n = treeNodes.at(treeSel);
  switch (n.kind) {
    case Kind::Root:
      if (n.owner == "handsets") return {{"Add handset...", TreeAddHandset}};
      if (n.owner == "recovery") return {{"Import bundle...", TreeImportBundle}};
      return {{"Add recipe...", TreeAddRecipe}};
    case Kind::Board:
    case Kind::Hardware:
      if (n.bound && n.owner != activeBoard) return {{"Use handset", TreeActivate}};
      if (n.bound) return {{"Snapshots", TreeSection, int(Kind::Snapshots)},
                           {"Prepare write...", TreeFlashRecipe}};
      break;
    case Kind::Identities:
    case Kind::Revision:
      if (n.bound) return {{"Read identity", TreeReadIdentity}, {"Add revision...", TreeAddIdentity}};
      return {{"Add revision...", TreeAddIdentity}};
    case Kind::Snapshots:
      if (!n.children.empty()) return {{"View snapshot...", TreeViewSnapshot}};
      break;
    case Kind::Snapshot:
      if (n.canWrite) return {{"View snapshot", TreeViewSnapshot}, {"Prepare write...", TreeWriteSnapshot}};
      return {{"View snapshot", TreeViewSnapshot}};
    case Kind::Recipe:
      if (n.canOpenImage) return {{"Open original image", TreeOpenImage},
                                  {"Prepare write...", TreeFlashRecipe}};
      if (n.canWrite) return {{"Prepare write...", TreeFlashRecipe}};
      break;
    case Kind::Product:
    case Kind::Model:
      return {{"Add recipe...", TreeAddRecipe}};
    case Kind::History:
    case Kind::Event:
      break;
    case Kind::Recovery:
      if (n.canBind) return {{"Bind to board...", TreeBindRecovery}};
      break;
  }
  return {};
}

void Desktop::chooseTreeIdentity(std::string_view action) {
  try {
    std::string owner = action == "diff-second" ? treeIdentityOwner
                                                : (treeSel >= 0 && treeSel < int(treeNodes.size())
                                                       ? treeNodes[treeSel].owner
                                                       : std::string());
    if (owner.empty()) throw Error("Select a board node first");
    auto store = profileStore();
    require(store.initialized(), "No store at " + pathText(store.root));
    const auto& node = treeNodes.at(treeSel);
    require(node.bound || node.recovery, "Select a handset or recovery record");
    if (action != "diff-second" && node.kind == LibraryKind::Revision) {
      treeIdentityBase = node.id;
      action = "diff-second";
    }
    treeIdentityList = store.identities(owner);
    if (treeIdentityList.size() < 2)
      throw Error("Board " + owner + " has fewer than two identity revisions to compare");
    if (action == "diff-second")
      std::erase_if(treeIdentityList, [&](const auto& r) { return r.id == treeIdentityBase; });
    treeIdentityOwner = owner;
    treeIdentityAction = std::string(action);
    std::vector<Item> rows;
    for (size_t i = 0; i < treeIdentityList.size(); ++i) {
      const auto& r = treeIdentityList[i];
      std::string text = r.id + "   " + r.source + "   " + r.status;
      if (!r.imei.empty()) text += "   IMEI " + r.imei;
      rows.push_back({text, TreeIdentityPick, int(i)});
    }
    popup(TreeIdentityPick, rows, 0, 650);
  } catch (const Error& e) {
    alert("Identity diff", e.what());
  }
}
void Desktop::openIdentityDiff(std::string_view owner, std::string_view beforeId,
                               std::string_view afterId) {
  try {
    auto store = profileStore();
    require(store.initialized(), "No store at " + pathText(store.root));
    auto ids = store.identities(owner);
    const IdentityRecord* before = nullptr;
    const IdentityRecord* after = nullptr;
    for (const auto& r : ids) {
      if (r.id == beforeId) before = &r;
      if (r.id == afterId) after = &r;
    }
    require(before && after, "Identity revision is no longer present on the board");
    identityDiff = diffIdentities(*before, *after);
    identityDiffTitle = std::string(owner) + "   " + identityDiff.beforeId + " -> " +
                        identityDiff.afterId;
    modal = Modal::IdentityDiff;
    this->owner = Nil;
    setFocus(Nil);
    dirty = true;
  } catch (const Error& e) {
    alert("Identity diff", e.what());
  }
}

bool Desktop::libraryAction(Control id, int value) {
  switch (id) {
    case StoreProfiles:
      openStore();
      return true;
    case TreeRow:
    case TreeLink:
      selectTreeNode(value);
      return true;
    case TreeSection:
      selectTreeNode(treeSection(LibraryKind(value)));
      return true;
    case TreeUseBase: {
      const auto& node = treeNodes.at(treeSel);
      require(node.bound && node.verifiedBase, "Choose a verified backup");
      auto store = profileStore();
      const auto snapshot = store.snapshot(node.owner, node.id);
      require(snapshotUsableAsBase(snapshot), "This backup is no longer usable as Base");
      activateBoard(node.owner);
      modal = Modal::Closed;
      setFocus(Nil);
      selectBase(boardSnapshotReference(activeBoard, node.id));
      return true;
    }
    case TreeToggle:
      toggleTree(value);
      return true;
    case TreeRefresh:
      refreshTree();
      return true;
    case TreeActivate:
      activateBoard(treeNodes.at(treeSel).owner);
      modal = Modal::Closed;
      setFocus(ActiveBoard);
      reviewSelectedIdentity();
      return true;
    case TreeAddHandset:
      handsetForm = {};
      handsetForm.model = &model();
      modal = Modal::TreeHandset;
      owner = Nil;
      setFocus(ThPath);
      dirty = true;
      return true;
    case TreeOpenImage:
      openOriginalFirmware(treeNodes.at(treeSel));
      return true;
    case TreeAddRecipe:
      browse(TreeRecipeBrowse);
      return true;
    case TreeImportBundle:
      browse(TreeBundleBrowse);
      return true;
    case TreeExportBundle: {
      if (treeSel < 0 || treeSel >= int(treeNodes.size()) || treeNodes[treeSel].owner.empty()) {
        alert("Export bundle", "Select a board or recovery node first.");
        return true;
      }
      auto& node = treeNodes[treeSel];
      treeOwner = node.owner;
      browse(TreeExportBrowse);
      return true;
    }
    case TreeDeleteIdentity:
      askDeleteIdentity();
      return true;
    case TreeAddIdentity: {
      if (treeSel < 0 || treeSel >= int(treeNodes.size()) || treeNodes[treeSel].owner.empty()) {
        alert("Identity revision", "Select a board or recovery node first.");
        return true;
      }
      treeOwner = treeNodes[treeSel].owner;
      identityForm = IdentityEditForm{};
      auto ids = profileStore().identities(treeOwner);
      if (!ids.empty()) {
        const auto& selected = treeNodes[treeSel];
        auto it = std::find_if(ids.begin(), ids.end(), [&](const auto& r) {
          return selected.kind == LibraryKind::Revision && r.id == selected.id;
        });
        const auto& record = it == ids.end() ? ids.back() : *it;
        identityForm.imei = record.imei;
        identityForm.originalImei = record.originalImei;
        identityForm.seccode = record.seccode;
        identityForm.serial = record.serial;
        identityForm.label = record.label;
      }
      modal = Modal::IdentityEdit;
      owner = Nil;
      setFocus(IdImei);
      dirty = true;
      return true;
    }
    case TreeBindRecovery: {
      if (treeSel < 0 || treeSel >= int(treeNodes.size())) return true;
      auto& node = treeNodes[treeSel];
      if (node.owner.empty()) return true;
      if (!node.canBind) {
        alert("Bind recovery", "Select a recovery record first.");
        return true;
      }
      treeOwner = node.owner;
      bindForm.cobba.clear();
      modal = Modal::BindRecovery;
      owner = Nil;
      setFocus(BindCobba);
      dirty = true;
      return true;
    }
    case TreeCompose: {
      if (treeSel < 0 || treeSel >= int(treeNodes.size()) || treeNodes[treeSel].owner.empty()) {
        alert("Compose target", "Select a board node first.");
        return true;
      }
      auto& node = treeNodes[treeSel];
      if (!node.bound) {
        alert("Compose target", "Select a board node first.");
        return true;
      }
      treeOwner = node.owner;
      treeComposeSnapshot.clear();
      treeComposeForWrite = false;
      chooseTreeRecipe();
      return true;
    }
    case TreeComposeSnapshot:
      chooseTreeSnapshot(SnapshotAction::Compose);
      return true;
    case TreeWriteSnapshot:
      if (treeSel >= 0 && treeSel < int(treeNodes.size()) &&
          treeNodes[treeSel].kind == LibraryKind::Recipe) {
        flashTreeRecipe(treeNodes[treeSel].owner);
        return true;
      }
      chooseTreeSnapshot(SnapshotAction::Write);
      return true;
    case TreeFlashRecipe:
      if (treeSel < 0 || treeSel >= int(treeNodes.size())) {
        alert("Flash recipe", "Select a library recipe or board profile first.");
        return true;
      }
      if (treeNodes[treeSel].kind == LibraryKind::Recipe) {
        flashTreeRecipe(treeNodes[treeSel].owner);
        return true;
      }
      if (treeNodes[treeSel].owner.empty()) {
        alert("Flash recipe", "Select a library recipe or board profile first.");
        return true;
      }
      try {
        auto store = profileStore();
        if (!store.initialized() || !store.boardExists(treeNodes[treeSel].owner)) {
          alert("Flash recipe", "Select a library recipe or board profile first.");
          return true;
        }
        treeOwner = treeNodes[treeSel].owner;
        treeComposeSnapshot.clear();
        treeComposeForWrite = true;
        chooseTreeRecipe();
      } catch (const Error& e) {
        alert("Flash recipe", e.what());
      }
      return true;
    case TreePostCheck:
      startPostCheck();
      return true;
    case TreeDiffIdentity:
      chooseTreeIdentity("diff-first");
      return true;
    case TreeViewSnapshot:
      chooseTreeSnapshot(SnapshotAction::View);
      return true;
    case TreeEditSnapshot:
      chooseTreeSnapshot(SnapshotAction::Edit);
      return true;
    case TreeDiffSnapshot:
      chooseTreeSnapshot(SnapshotAction::Compare);
      return true;
    case MemoryRow:
      memorySelectField(value);
      return true;
    case MemoryEditClearCounter:
      memoryEditForm.clearCounter = !memoryEditForm.clearCounter;
      memoryEditPreviewed = false;
      dirty = true;
      return true;
    case MemoryEditFixSimlock:
      memoryEditForm.fixSimlock = !memoryEditForm.fixSimlock;
      memoryEditPreviewed = false;
      dirty = true;
      return true;
    case MemoryEditPreview:
      memoryPreviewEdit();
      return true;
    case MemoryEditSave:
      memorySaveEdit();
      return true;
    case TreeReadIdentity:
      try {
        if (treeSel < 0 || treeSel >= int(treeNodes.size()) || treeNodes[treeSel].owner.empty())
          throw Error("Select a board node first");
        auto& node = treeNodes[treeSel];
        if (!node.bound)
          throw Error("Select a board node first");
        auto owner = normalizeCobba(node.owner);
        if (emulated())
          throw Error("Read identity needs a physical ESP32 bridge");
        require(!port.empty(), "Select a port");
        treeOwner = owner;
        runService(ServiceAction::Library);
      } catch (const Error& e) {
        alert("Read identity", e.what());
      }
      return true;
    case ThBrowse:
      browse(TreePathBrowse);
      return true;
    case ThReadIdentity:
    case ThIdentify:
      startHandsetIdentify(id == ThReadIdentity);
      return true;
    case ThFbus:
      handsetForm.fbus = !handsetForm.fbus;
      dirty = true;
      return true;
    case ThSramFailed:
      handsetForm.sramFailed = !handsetForm.sramFailed;
      dirty = true;
      return true;
    case ThImport: {
      try {
        auto store = profileStore();
        require(store.initialized(), "No store at " + pathText(store.root));
        BoardImportOptions opt;
        opt.cobba = handsetForm.cobba;
        opt.label = handsetForm.label;
        opt.imei = handsetForm.imei;
        opt.originalImei = handsetForm.originalImei;
        opt.seccode = handsetForm.seccode;
        opt.serial = handsetForm.serial;
        opt.source = handsetForm.identified
                         ? (handsetForm.imei.empty() ? "hardware-read" : "service-read")
                         : "user-asserted";
        opt.notes = "guided handset/recovery intake";
        opt.sramFailed = handsetForm.sramFailed;
        opt.model = handsetForm.model;
        std::string ownerText;
        if (handsetForm.path.empty()) {
          require(!handsetForm.cobba.empty(),
                  "Identify the phone COBBA or choose a backup folder, pair.txt or image");
          auto r = ensureHandsetProfile(store, opt);
          ownerText = r.owner;
          treeOwner = r.owner;
          say(std::string(r.created ? "Created" : "Updated") + " board workspace " +
                  r.owner + "  model " + handsetForm.model->name + "  " +
                  (r.identity.empty() ? std::string("no identity revision")
                                      : "identity " + r.identity),
              Good);
        } else {
          auto path = fromText(handsetForm.path);
          if (fs::is_regular_file(path) && handsetForm.model->board.i2c.kib &&
              fs::file_size(path) == handsetForm.model->board.i2c.bytes())
            opt.eeprom = true;
          auto r = importBoardAsset(store, path, opt);
          if (r.detected.contains("identity_conflict"))
            say("Image identity differs. Skipped automatic identity import.", Red);
          ownerText = r.owner;
          treeOwner = r.owner;
          say(r.bound ? "Imported snapshot " + r.snapshot + " into board " + r.board
                      : "Imported unbound recovery " + r.recovery + " snapshot " + r.snapshot,
              Good);
        }
        modal = Modal::Profiles;
        owner = Nil;
        refreshTree();
        if (store.boardExists(ownerText)) activateBoard(ownerText);
        for (int i = 0; i < int(treeNodes.size()); ++i)
          if (treeNodes[i].owner == ownerText &&
              (treeNodes[i].kind == LibraryKind::Board || treeNodes[i].kind == LibraryKind::Recovery)) {
            selectTreeNode(i);
            break;
          }
      } catch (const Error& e) {
        alert("Add handset", e.what());
      }
      return true;
    }
    case IdSave: {
      try {
        require(!treeOwner.empty(), "Select a board or recovery record");
        auto store = profileStore();
        require(store.initialized(), "No store at " + pathText(store.root));
        bool bound = store.boardExists(treeOwner);
        IdentityRecord rec;
        rec.imei = identityForm.imei;
        rec.originalImei = identityForm.originalImei;
        rec.seccode = identityForm.seccode;
        rec.serial = identityForm.serial;
        rec.label = identityForm.label;
        rec.source = identityForm.source.empty() ? "user-asserted" : identityForm.source;
        rec.cobba = bound ? normalizeCobba(treeOwner) : "";
        if (!rec.imei.empty() || !rec.originalImei.empty() || !rec.seccode.empty() ||
            !rec.serial.empty()) {
          for (const auto& [name, value] : std::vector<std::pair<const char*, std::string>>{
                   {"imei", rec.imei}, {"original_imei", rec.originalImei},
                   {"seccode", rec.seccode}, {"serial", rec.serial}})
            if (!value.empty()) rec.provenance[name] = rec.source;
        } else {
          throw Error("Supply at least one identity field");
        }
        auto id = bound ? store.addIdentity(treeOwner, rec)
                        : store.addRecoveryIdentity(treeOwner, rec);
        say("Identity revision " + id + " added to " + treeOwner, Good);
        modal = Modal::Profiles;
        owner = Nil;
        refreshTree();
        if (treeOwner == activeBoard) fillBoardForms(store.boardIdentity(treeOwner));
        selectLibraryRecord(treeOwner, id);
      } catch (const Error& e) {
        alert("Identity revision", e.what());
      }
      return true;
    }
    case BindSave: {
      try {
        require(!treeOwner.empty(), "Select a recovery record");
        auto store = profileStore();
        require(store.initialized(), "No store at " + pathText(store.root));
        auto cobba = normalizeCobba(bindForm.cobba);
        store.bindRecovery(treeOwner, cobba);
        say("Recovery " + treeOwner + " bound to board " + cobba, Good);
        treeOwner = cobba;
        modal = Modal::Profiles;
        owner = Nil;
        refreshTree();
        for (int i = 0; i < int(treeNodes.size()); ++i)
          if (treeNodes[i].owner == cobba && treeNodes[i].kind == LibraryKind::Board) {
            selectTreeNode(i);
            break;
          }
      } catch (const Error& e) {
        alert("Bind recovery", e.what());
      }
      return true;
    }
    default: return false;
  }
}
}  // namespace dct3::ui
