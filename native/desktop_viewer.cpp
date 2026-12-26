#include "desktop.hpp"
#include "eeprom.hpp"
#include <algorithm>

namespace dct3::ui {
namespace {
struct LoadedSnapshot {
  SnapshotRecord meta;
  const Model* model = nullptr;
  bool eeprom = false;
  Bytes data;
};
std::string snapshotOrigin(const SnapshotRecord& meta) {
  if (meta.trust == "verified-pair" || meta.trust == "verified-readback")
    return "hardware-read";
  if (meta.trust == "user-asserted") return "user-asserted";
  if (meta.kind.find("service") != std::string::npos ||
      meta.source.find("service") != std::string::npos)
    return "service-read";
  if (meta.trust == "generated" || meta.kind == "edited-copy" ||
      meta.kind == "composed-target")
    return "derived";
  return "image-read";
}
MemoryContext snapshotContext(Store& store, std::string_view owner,
                              const SnapshotRecord& meta) {
  MemoryContext context;
  context.origin = snapshotOrigin(meta);
  if (store.boardExists(owner)) {
    try {
      auto cobba = decode(std::string(owner));
      if (cobba.size() == 4)
        context.cobba = encode(View(cobba.data(), cobba.size()));
    } catch (const Error&) {
    }
    auto ids = store.identities(owner);
    if (!ids.empty() && !ids.back().msid.empty()) context.msid = ids.back().msid;
  }
  return context;
}
LoadedSnapshot loadSnapshot(Store& store, std::string_view owner, std::string_view id) {
  LoadedSnapshot out;
  out.meta = store.snapshot(owner, id);
  auto modelName = out.meta.model;
  if (modelName.empty()) {
    const auto profile = store.boardExists(owner) ? store.board(owner) : store.recovery(owner);
    modelName = profile["hardware"]["model"].stringOr();
  }
  require(!modelName.empty(), "Snapshot or board profile has no model");
  out.model = out.meta.model.empty() ? &modelOf(modelName) : &out.meta.profile();
  out.data = store.readSnapshot(out.meta);
  out.eeprom = out.model->board.i2c.kib && out.data.size() == out.model->board.i2c.bytes();
  return out;
}
}  // namespace

void Desktop::useSnapshot(const std::string& id) {
  switch (treeSnapshotAction) {
    case SnapshotAction::View: openSnapshotViewer(memoryOwner, id); break;
    case SnapshotAction::Edit: openSnapshotEditor(memoryOwner, id); break;
    case SnapshotAction::Compare:
      treeDiffBase = id;
      chooseTreeSnapshot(SnapshotAction::CompareWith);
      break;
    case SnapshotAction::CompareWith: openSnapshotDiff(memoryOwner, treeDiffBase, id); break;
    case SnapshotAction::Compose:
      treeOwner = memoryOwner;
      treeComposeSnapshot = id;
      treeComposeForWrite = false;
      chooseTreeRecipe();
      break;
    case SnapshotAction::Write: loadSnapshotForWrite(memoryOwner, id); break;
  }
}

void Desktop::chooseTreeSnapshot(SnapshotAction action) {
  try {
    const auto& node = treeNodes.at(treeSel);
    require(node.bound || node.recovery, "Select a handset or recovery record first");
    require(node.bound || action == SnapshotAction::View || action == SnapshotAction::Compare ||
                action == SnapshotAction::CompareWith,
            "Bind this recovery record to a board first");
    memoryOwner = node.owner;
    treeSnapshotAction = action;
    if (node.kind == LibraryKind::Snapshot && action != SnapshotAction::CompareWith) {
      useSnapshot(node.id);
      return;
    }
    treeSnapshotList = profileStore().snapshots(node.owner);
    if (action == SnapshotAction::CompareWith)
      std::erase_if(treeSnapshotList, [&](const auto& snap) { return snap.id == treeDiffBase; });
    require(!treeSnapshotList.empty(), action == SnapshotAction::CompareWith ?
                "Choose a handset with two snapshots to compare." : "No stored snapshots");
    std::vector<Item> rows;
    for (size_t i = 0; i < treeSnapshotList.size(); ++i) {
      const auto& s = treeSnapshotList[i];
      std::string label = s.id + "   " + s.kind + "   " + s.trust;
      if (!s.writeScope.empty()) label += "   write " + s.writeScope;
      label += "   " + s.model;
      rows.push_back({label, TreeSnapshotPick, int(i)});
    }
    popup(TreeSnapshotPick, rows, 0, 620);
  } catch (const Error& e) {
    alert("Snapshot", e.what());
  }
}

void Desktop::loadSnapshotForWrite(std::string_view owner, std::string_view snapshotId) {
  try {
    auto store = profileStore();
    require(store.initialized(), "No store at " + pathText(store.root));
    auto loaded = loadSnapshot(store, owner, snapshotId);
    require(store.boardExists(owner), "Bind the recovery record to a handset first.");
    require(store.board(owner)["hardware"]["model"].stringOr() == loaded.model->name,
            "The snapshot and target handset use different models.");
    const auto work = workspace(*loaded.model, owner);
    if (loaded.eeprom) {
      require(!port.empty() && !emulated(), "Choose an ESP32 port for the external EEPROM.");
      const bool paired = loaded.meta.kind == "eeprom-pair";
      auto path = work.fresh("EEPROM-snapshot", paired ? "" : ".bin");
      if (paired) {
        // Retain both reads and the original handset binding. A raw .bin loses both.
        auto bytes = [&](std::string_view role) {
          auto& files = loaded.meta.files;
          auto it = std::find_if(files.begin(), files.end(),
                                 [&](const auto& file) { return file.role == role; });
          require(it != files.end(), "Incomplete paired EEPROM snapshot.");
          return store.readBlob(it->sha256);
        };
        auto second = bytes("B"), manifest = bytes("manifest");
        require(loaded.data == second, "EEPROM pair differs.");
        require(fs::create_directories(path), "Choose a new EEPROM target directory.");
        saveNew(path / "A.bin", loaded.data);
        saveNew(path / "B.bin", second);
        saveNew(path / "pair.txt", manifest);
      } else {
        saveNew(path, loaded.data);
      }
      reviewEeprom(*loaded.model, path);
      activateBoard(owner, TargetSelection::Prepare);
      startEeprom(EeRestore, path);
      return;
    }
    checkSize(*loaded.model, loaded.data);
    auto out = work.fresh("NOR-snapshot", ".fls");
    saveNew(out, loaded.data);
    stageWrite(owner, out, loaded.meta.writeScope, {}, loaded.model);
    say("Loaded snapshot " + loaded.meta.id + " as write input  " + pathText(out) +
            "   scope " + ScopeLabels[int(options.target.scope)] + "  SHA-256 " + hash(loaded.data),
        0x006026);
  } catch (const Error& e) {
    alert("Write snapshot", e.what());
  }
}
void Desktop::memoryRefreshHex() {
  const auto offset = memorySel >= 0 && memorySel < int(memoryFields.size())
                          ? memoryFields[memorySel].start : 0;
  memoryHexStart = (offset / memoryColumns) * memoryColumns;
  scrollHex(0);
}
void Desktop::scrollHex(int rows) {
  const auto total = int((memoryData.size() + memoryColumns - 1) / memoryColumns);
  const int start = std::clamp(int(memoryHexStart / memoryColumns) + rows,
                               0, std::max(0, total - memoryHexRows));
  memoryHexStart = uint32_t(start * memoryColumns);
  memoryHexLines = hexDumpLines(memoryData, memoryHexStart, memoryColumns * memoryHexRows,
                                memoryColumns);
  dirty = true;
}
void Desktop::memorySelectField(int index) {
  setFocus(MemoryRow);
  if (memoryFields.empty()) {
    memorySel = 0;
    memoryRefreshHex();
    dirty = true;
    return;
  }
  memorySel = std::clamp(index, 0, int(memoryFields.size()) - 1);
  if (memorySel < memoryTop) memoryTop = memorySel;
  if (memorySel >= memoryTop + std::max(1, memoryRows)) memoryTop = memorySel - memoryRows + 1;
  memoryRefreshHex();
  dirty = true;
}
void Desktop::openSnapshotViewer(std::string_view owner, std::string_view snapshotId) {
  try {
    auto store = profileStore();
    require(store.initialized(), "No store at " + pathText(store.root));
    auto loaded = loadSnapshot(store, owner, snapshotId);
    memoryOwner = std::string(owner);
    memorySnapshotId = std::string(snapshotId);
    memoryModel = profileKey(*loaded.model);
    memoryEeprom = loaded.eeprom;
    memoryData = std::move(loaded.data);
    auto context = snapshotContext(store, owner, loaded.meta);
    memoryView = inspectMemory(*loaded.model, memoryData, memoryEeprom, context);
    memoryFields.clear();
    memoryFieldSections.clear();
    for (const auto& sec : memoryView.sections)
      for (const auto& f : sec.fields) {
        memoryFields.push_back(f);
        memoryFieldSections.push_back(sec.name);
      }
    memoryTitle = std::string(snapshotId) + "   " + loaded.meta.kind + "   " +
                  std::string(loaded.model->name) +
                  (memoryEeprom ? "   external EEPROM" : "   in-flash");
    memorySel = 0;
    memoryTop = 0;
    modal = Modal::MemoryView;
    this->owner = Nil;
    memoryRefreshHex();
    setFocus(Nil);
    dirty = true;
  } catch (const Error& e) {
    alert("View snapshot", e.what());
  }
}
void Desktop::openSnapshotEditor(std::string_view owner, std::string_view snapshotId) {
  try {
    auto store = profileStore();
    require(store.initialized(), "No store at " + pathText(store.root));
    auto loaded = loadSnapshot(store, owner, snapshotId);
    memoryOwner = std::string(owner);
    memorySnapshotId = std::string(snapshotId);
    memoryModel = profileKey(*loaded.model);
    memoryEeprom = loaded.eeprom;
    memoryData = loaded.data;
    memoryView = inspectMemory(*loaded.model, memoryData, memoryEeprom);
    memoryEditForm = {};
    for (const auto& sec : memoryView.sections)
      for (const auto& f : sec.fields) {
        if (f.name == "IMEI BCD" || f.name == "IMEI record") memoryEditForm.imei = f.value;
        if (f.name == "Original IMEI mirror") memoryEditForm.originalImei = f.value;
        if (f.name == "Security code" || f.name == "Security state 0x0701")
          memoryEditForm.seccode = f.value.starts_with("code ") ? f.value.substr(5) : f.value;
        if (f.name == "Device serial") memoryEditForm.serial = f.value;
      }
    memoryEditForm.cobba = store.boardExists(owner) ? normalizeCobba(owner) : "";
    auto ids = store.boardExists(owner) ? store.identities(owner) : std::vector<IdentityRecord>{};
    if (!ids.empty()) {
      if (memoryEditForm.imei.empty()) memoryEditForm.imei = ids.back().imei;
      if (memoryEditForm.seccode.empty()) memoryEditForm.seccode = ids.back().seccode;
      memoryEditForm.flashCrc = ids.back().flashCrc;
    }
    memoryEditPreviewed = false;
    memoryEditError.clear();
    memoryEditResult = MemoryEditResult{};
    memoryTitle = "Edit copy of " + std::string(snapshotId);
    modal = Modal::MemoryEdit;
    this->owner = Nil;
    setFocus(MemoryEditImei);
    dirty = true;
  } catch (const Error& e) {
    alert("Edit snapshot", e.what());
  }
}
void Desktop::openSnapshotDiff(std::string_view owner, std::string_view beforeId,
                               std::string_view afterId) {
  try {
    auto store = profileStore();
    require(store.initialized(), "No store at " + pathText(store.root));
    auto a = loadSnapshot(store, owner, beforeId);
    auto b = loadSnapshot(store, owner, afterId);
    require(a.model == b.model && a.eeprom == b.eeprom && a.data.size() == b.data.size(),
            "Snapshots must belong to the same model and image size");
    Json recipeJson;
    const Json* recipe = nullptr;
    if (store.boardExists(owner)) {
      auto profile = store.board(owner);
      if (profile.contains("recipes") && profile["recipes"].isArray() &&
          !profile["recipes"].array().empty() &&
          profile["recipes"].array().front().isString()) {
        try {
          recipeJson = store.recipe(profile["recipes"].array().front().asString());
          recipe = &recipeJson;
        } catch (const Error&) {
        }
      }
    }
    auto context = snapshotContext(store, owner, b.meta);
    memoryDiff = diffMemory(*a.model, a.data, b.data, a.eeprom, recipe, context);
    memoryOwner = std::string(owner);
    memoryModel = profileKey(*a.model);
    memoryEeprom = a.eeprom;
    memoryTitle = std::string(beforeId) + "   ->   " + std::string(afterId) + "   " +
                  std::string(a.model->name) +
                  (a.eeprom ? "   external EEPROM" : "   in-flash");
    modal = Modal::MemoryDiff;
    this->owner = Nil;
    setFocus(Nil);
    dirty = true;
  } catch (const Error& e) {
    alert("Diff snapshots", e.what());
  }
}
void Desktop::memoryPreviewEdit() {
  try {
    const auto& m = flashProfile(memoryModel);
    memoryEditResult = editMemory(m, memoryData, memoryEeprom, memoryEditForm);
    memoryEditPreviewed = true;
    memoryEditError.clear();
    say("Edit preview  " + memoryEditResult.diff.summary, 0x000040);
    for (const auto& w : memoryEditResult.warnings) say("WARNING: " + w, 0xa00000);
    dirty = true;
  } catch (const Error& e) {
    memoryEditPreviewed = false;
    memoryEditError = e.what();
    dirty = true;
  }
}
void Desktop::memorySaveEdit() {
  try {
    require(memoryEditPreviewed, "Preview the semantic edit before saving");
    require(!memoryOwner.empty() && !memorySnapshotId.empty(), "No source snapshot selected");
    const auto& m = flashProfile(memoryModel);
    auto store = profileStore();
    require(store.initialized(), "No store at " + pathText(store.root));
    auto out = workspace(m, memoryOwner).fresh(memoryEeprom ? "EEPROM-edited" : "NOR-edited",
                                              memoryEeprom ? ".bin" : ".fls");
    saveNew(out, memoryEditResult.data);
    SnapshotRecord snap;
    snap.kind = "edited-copy";
    snap.trust = "generated";
    snap.setProfile(m);
    snap.digest = hash(memoryEditResult.data);
    // Preserve the intent of a semantic edit when it is loaded later.
    // Settings-only edits must not be discarded by the default MCU+PPM mode.
    if (!memoryEeprom && changesSettings(m, memoryData, memoryEditResult.data)) {
      const bool sameProgram = std::equal(memoryData.begin(), memoryData.begin() + (m.settings - Base),
                                          memoryEditResult.data.begin());
      snap.writeScope = sameProgram ? "eeprom" : "full";
    }
    snap.source = memorySnapshotId;
    snap.audit = memoryEditResult.after.warnings.empty() ? "checksums-ok" : "plausibility-warning";
    snap.notes = "edited from " + memorySnapshotId;
    for (const auto& c : memoryEditResult.changes)
      snap.notes += "  " + c;
    std::vector<SnapshotInput> inputs{
        {"source", pathText(out.filename()), memoryEditResult.data}};
    auto newId = store.addBoardSnapshot(memoryOwner, snap, inputs);
    Json event = Json::makeObject();
    event["type"] = "edit";
    event["source_snapshot"] = memorySnapshotId;
    event["snapshot"] = newId;
    event["output"] = pathText(out);
    event["sha256"] = snap.digest;
    event["summary"] = memoryEditResult.diff.summary;
    Json changes = Json::makeArray();
    for (const auto& c : memoryEditResult.changes) changes.push(c);
    event["changes"] = changes;
    Json warnings = Json::makeArray();
    for (const auto& w : memoryEditResult.warnings) warnings.push(w);
    event["warnings"] = warnings;
    Json delta = Json::makeArray();
    for (const auto& d : memoryEditResult.diff.identityDelta) delta.push(d);
    event["identity_delta"] = delta;
    store.addBoardEvent(memoryOwner, event);
    say("Saved edited snapshot " + newId + "  " + pathText(out), 0x006026);
    memorySnapshotId = newId;
    memoryData = memoryEditResult.data;
    memoryView = memoryEditResult.after;
    modal = Modal::Profiles;
    this->owner = Nil;
    refreshTree();
    selectLibraryRecord(memoryOwner, newId);
  } catch (const Error& e) {
    memoryEditError = e.what();
    dirty = true;
  }
}
}  // namespace dct3::ui
