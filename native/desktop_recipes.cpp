#include "desktop.hpp"
#include "knk.hpp"
#include "eeprom.hpp"
#include "imagecheck.hpp"
#include "provision.hpp"
#include <algorithm>

namespace dct3::ui {
ComposeOptions Desktop::compositionOptions(const Store& store, std::string_view owner) const {
  ComposeOptions opt;
  opt.fitted = &store.boardModel(owner, owner == activeBoard ? &model() : nullptr);
  opt.fixChecksums = true;
  if (owner == activeBoard) opt.bounds = options.target.bounds;
  return opt;
}

// Opening the original leaves all firmware and identity bytes intact. The
// programmer's ordinary scope, Base, review and confirmation still apply.
void Desktop::openOriginalFirmware(const ProfileNode& node) {
  require(node.canOpenImage, "Select a flat firmware image or KNK file");
  auto store = profileStore();
  const auto recipe = store.recipe(node.owner);
  const auto& files = recipe["files"].array();
  require(files.size() == 1, "Select a single firmware image");
  auto image = store.readBlob(files.front()["sha256"].asString());
  Target target{.custom = true, .bounds = options.target.bounds};
  if (recipe["format"].stringOr() == "knk") {
    auto knk = parseKnk(image);
    if (knk.kind == KnkKind::Partial) {
      target.scope = Scope::Range;
      target.start = knk.start;
    }
    image = std::move(knk.data);
  } else if (image.size() > 4 && image[0] == 'P' && image[1] == 'P' &&
             image[2] == 'M' && image[3] == 0) {
    target.scope = Scope::Ppm;
  }
  const auto path = workspace().fresh("library-original", ".fls");
  saveNew(path, image);
  forgetStagedInput();
  options.files = {path};
  options.packageCode.clear();
  options.recipe = node.owner;
  options.allowIdentityChange = false;
  options.request.overwrite = false;
  options.target = target;
  if (target.scope == Scope::Range) {
    first = hex(target.start);
    last = hex(target.start + uint32_t(image.size()) - 1);
  }
  advise();
  dismiss();
  setFocus(Mode);
  say("Opened original firmware   " + node.title + "   " + pathText(path), Good);
  say("Check Layout and write mode before planning. Original firmware bytes are unchanged.", Blue);
  const auto warning = firmwareWarning(model(), image);
  if (!warning.empty()) say(warning, Red);
  if (image.size() > model().size()) say("Image exceeds the selected flash capacity.", Red);
}

void Desktop::composeTreeRecipe(const std::string& recipeId) {
  if (busy) return;
  try {
    auto store = profileStore();
    require(store.initialized(), "No store at " + pathText(store.root));
    require(!treeOwner.empty() && store.boardExists(treeOwner), "Select a board node first");
    auto opt = compositionOptions(store, treeOwner);
    opt.sourceSnapshot = treeComposeSnapshot;
    auto out = workspace(*opt.fitted, treeOwner).fresh("composed", ".fls");
    auto result = composeBoardRecipe(store, treeOwner, recipeId, out, opt);
    treeComposeSnapshot.clear();
    for (const auto& warning : result.warnings) say("WARNING: " + warning, 0xa00000);
    say("Composed " + pathText(out) + " for board " + result.owner + "  snapshot " +
            result.snapshot,
        0x006026);
    if (modal == Modal::Profiles) {
      refreshTree();
      selectLibraryRecord(result.owner, result.snapshot);
    }
  } catch (const Error& e) {
    alert("Compose target", e.what());
  }
}

void Desktop::chooseTreeBoardForRecipe() {
  try {
    auto store = profileStore();
    require(store.initialized(), "No store at " + pathText(store.root));
    auto recipe = store.recipe(treeFlashRecipe);
    std::string recipeModel = recipe["model"].stringOr();
    treeBoardList.clear();
    std::vector<Item> rows, crossRows;
    auto addBoardRow = [&](const std::string& owner, bool cross) {
      auto profile = store.board(owner);
      std::string model = profile["hardware"]["model"].stringOr();
      treeBoardList.push_back(owner);
      std::string row = std::string(cross ? "CROSS-FLASH   " : "") + owner + "   " + model +
                        "   " + profile["hardware"]["product"].stringOr();
      if (!store.identities(owner).empty()) row += "   identity";
      if (cross && !recipeModel.empty()) row += "   (recipe " + recipeModel + ")";
      auto& target = cross ? crossRows : rows;
      target.push_back({row, TreeBoardPick, int(treeBoardList.size() - 1)});
    };
    for (const auto& owner : store.boards()) {
      auto profile = store.board(owner);
      std::string model = profile["hardware"]["model"].stringOr();
      bool cross = !recipeModel.empty() && !model.empty() && recipeModel != model;
      addBoardRow(owner, cross);
    }
    if (rows.empty() && crossRows.empty()) {
      alert("Flash recipe", "Create a board profile first (Add handset).");
      return;
    }
    rows.insert(rows.end(), crossRows.begin(), crossRows.end());
    int selected = 0;
    if (!options.cobba.empty()) {
      try {
        auto cobba = normalizeCobba(options.cobba);
        for (int i = 0; i < int(rows.size()); ++i)
          if (rows[size_t(i)].v >= 0 &&
              rows[size_t(i)].v < int(treeBoardList.size()) &&
              treeBoardList[size_t(rows[size_t(i)].v)] == cobba)
            selected = i;
      } catch (const Error&) {
      }
    }
    popup(TreeBoardPick, rows, selected, 620);
  } catch (const Error& e) {
    alert("Flash recipe", e.what());
  }
}
void Desktop::flashTreeRecipe(std::string_view recipeId) {
  treeFlashRecipe = std::string(recipeId);
  if (!activeBoard.empty()) {
    chooseRecipeWriteOptions(activeBoard, recipeId);
    return;
  }
  chooseTreeBoardForRecipe();
}

void Desktop::openInFlashEeprom(std::string_view recipeId, std::string_view owner) {
  try {
    auto store = profileStore();
    require(store.initialized(), "No store at " + pathText(store.root));
    auto targetOwner = normalizeCobba(owner);
    require(store.boardExists(targetOwner), "Unknown board profile " + targetOwner);
    auto recipe = store.recipe(recipeId);
    require(recipe["type"].stringOr() == "eeprom",
            "In-flash EEPROM write requires an EEPROM library recipe");
    require(recipe["format"].stringOr() == "in-flash-nvram",
            "Only in-flash NVRAM/EEPROM recipes can be written to the handset");
    auto recipeModelName = recipe["model"].stringOr();
    require(!recipeModelName.empty(), "EEPROM recipe has no model");
    const auto& rm = modelOf(recipeModelName);
    const auto& bm = *compositionOptions(store, targetOwner).fitted;
    require(rm.settings && bm.settings &&
                rm.end() - rm.settings == bm.end() - bm.settings,
            "EEPROM recipe settings size differs from board " + targetOwner);
    activateBoard(targetOwner, TargetSelection::Prepare);
    inFlashForm = InFlashEepromForm{};
    inFlashForm.recipeId = std::string(recipeId);
    inFlashForm.recipeName = recipe["name"].stringOr();
    inFlashForm.recipeModel = recipeModelName;
    const auto id = store.boardIdentity(activeBoard);
    inFlashForm.imei = id.imei;
    inFlashForm.originalImei = id.originalImei.empty() ? id.imei : id.originalImei;
    inFlashForm.cobba = activeBoard;
    inFlashForm.seccode = id.seccode.empty() ? "12345" : id.seccode;
    inFlashForm.serial = id.serial;
    inFlashForm.flashCrc = id.flashCrc;
    if (source.empty()) {
      auto backup = latestVerifiedBackup(activeBoard, &model());
      if (!backup.empty()) source = boardSnapshotReference(activeBoard, backup);
    }
    if (!source.empty()) {
      try {
        Options input = options;
        input.source = fromText(source);
        const auto image = readBaseImage(input);
        if (auto seed = readImageFlashSeed(bm, image, input.target.bounds.end))
          inFlashForm.flashCrc = encode(*seed);
      } catch (const Error& e) {
        say("Could not read the firmware seed from Base. " + std::string(e.what()), Red);
      }
    }
    if (recipeModelName != std::string(bm.name))
      say("WARNING: Cross-model EEPROM: " + recipeModelName + " settings for board " +
              activeBoard + " (" + std::string(bm.name) +
              "). The upcoming write uses EEPROM scope and preserves the current program.",
          0xa00000);
    modal = Modal::InFlashEeprom;
    this->owner = Nil;
    setFocus(InFlashImei);
    dirty = true;
  } catch (const Error& e) {
    alert("EEPROM recipe write", e.what());
  }
}
void Desktop::buildInFlashEeprom() {
  if (busy) return;
  try {
    require(!inFlashForm.imei.empty(), "Enter the IMEI");
    require(!inFlashForm.cobba.empty(), "Enter the COBBA");
    auto store = profileStore();
    require(store.initialized(), "No store at " + pathText(store.root));
    auto recipe = store.recipe(inFlashForm.recipeId);
    require(recipe.contains("files") && recipe["files"].isArray() &&
                !recipe["files"].array().empty(),
            "EEPROM recipe has no source image");
    auto blob = store.readBlob(recipe["files"].array().front()["sha256"].asString());
    const auto& rm = modelOf(inFlashForm.recipeModel);
    const auto& bm = model();
    require(rm.settings && bm.settings &&
                rm.end() - rm.settings == bm.end() - bm.settings,
            "EEPROM recipe settings size differs from board " + activeBoard);
    const uint32_t settingsBytes = rm.end() - rm.settings;
    Bytes eeprom;
    if (blob.size() == rm.size())
      eeprom.assign(blob.begin() + (rm.settings - Base), blob.end());
    else {
      require(blob.size() == settingsBytes, "EEPROM recipe size differs from model settings");
      eeprom = std::move(blob);
    }
    auto cobbaBytes = decode(inFlashForm.cobba);
    require(cobbaBytes.size() == 4, "COBBA serial must be four bytes");
    std::array<uint8_t, 4> crcBytes{};
    bool haveCrc = false;
    if (!inFlashForm.flashCrc.empty()) {
      auto v = decode(inFlashForm.flashCrc);
      require(v.size() == 4, "Flash CRC must be four bytes");
      std::copy(v.begin(), v.end(), crcBytes.begin());
      haveCrc = true;
    }
    std::optional<View> crcView;
    if (haveCrc) crcView = View(crcBytes.data(), crcBytes.size());
    auto id = buildIdentity(rm, inFlashForm.imei, View(cobbaBytes.data(), cobbaBytes.size()),
                            crcView, std::nullopt, true);
    auto code = inFlashForm.seccode.empty() ? std::string("12345") : inFlashForm.seccode;
    bakeRom6Identity(eeprom, rm, id, code, inFlashForm.serial, inFlashForm.originalImei);
    Bytes check(rm.size(), 0xFF);
    std::copy(eeprom.begin(), eeprom.end(), check.begin() + (rm.settings - Base));
    auto view = inspectRom6Identity(rm, check);
    require(view.imei == inFlashForm.imei,
            "Provisioned EEPROM identity failed IMEI validation");
    if (!code.empty() && !view.seccode.empty() && view.seccode != code)
      throw Error("Provisioned EEPROM security code failed validation");
    if (!inFlashForm.serial.empty() && !view.serial.empty() &&
        view.serial != inFlashForm.serial)
      throw Error("Provisioned EEPROM serial failed validation");
    // Some archived in-flash EEPROM images carry stale/zero block checksums.
    // Repair them against the current Base image before opening write review.
    try {
      if (!source.empty()) {
        Options input = options;
        input.source = fromText(source);
        auto fullBase = readBaseImage(input);
        std::copy(eeprom.begin(), eeprom.end(), fullBase.begin() + (bm.settings - Base));
        const auto report = analyzeImage(bm, fullBase);
        if (!imageChecksumMismatches(report).empty()) {
          ImageRepairOptions repair;
          repair.checksums = true;
          auto fixed = repairImage(bm, fullBase, repair);
          if (imageChecksumMismatches(fixed.after).empty()) {
            eeprom.assign(fixed.data.begin() + (bm.settings - Base), fixed.data.end());
            say("Repaired in-flash EEPROM checksums before writing.", Good);
          }
        }
      }
    } catch (const Error& e) {
      say("WARNING   Could not validate against the current Base. " + std::string(e.what()), 0xa00000);
    }
    const auto out = inFlashForm.output.empty()
                         ? workspace().fresh("in-flash-EEPROM", ".fls")
                         : fromText(inFlashForm.output);
    saveNew(out, eeprom);
    inFlashForm.output = pathText(out);
    stageWrite(activeBoard, out, "eeprom", inFlashForm.recipeId);
    say("Provisioned in-flash EEPROM " + pathText(out) + " for " + inFlashForm.recipeModel +
            " identity " + inFlashForm.imei,
        0x006026);
    if (source.empty()) {
      alert("Write EEPROM", "No verified Base/readback is stored for board " + activeBoard +
                                ". Choose a Base before writing the EEPROM image.");
      return;
    }
    if (modal == Modal::Closed) start(Write);
  } catch (const Error& e) {
    alert("Provision in-flash EEPROM", e.what());
  }
}
void Desktop::chooseProvisionBase() {
  std::vector<Item> rows;
  rows.push_back({"Use library firmware recipe...", ProvBasePick, 0});
  auto backup = activeBoard.empty() ? std::string() : latestVerifiedBackup(activeBoard, &model());
  if (!backup.empty())
    rows.push_back({"Use handset backup    " + timestamp(backup) + " UTC    " + activeBoard,
                    ProvBasePick, 1});
  rows.push_back({"Browse file or backup folder...", ProvBasePick, 2});
  rows.push_back({"Clear base", ProvBasePick, 3});
  popup(ProvBasePick, std::move(rows), 0, std::min(720, w - 60));
}
void Desktop::chooseProvisionRecipe() {
  try {
    auto store = profileStore();
    require(store.initialized(), "No store at " + pathText(store.root));
    provRecipeList.clear();
    std::vector<Item> rows;
    std::string currentModel = model().name;
    std::string prefix = currentModel + "/" + std::string(model().product) + "/";
    for (const auto& r : store.recipes()) {
      if (r["type"].stringOr() != "firmware") continue;
      auto format = r["format"].stringOr();
      if (format != "flat-nor" && format != "flat") continue;
      auto recipeModel = r["model"].stringOr();
      if (!r.contains("files") || !r["files"].isArray() || r["files"].array().empty()) continue;
      const auto& file = r["files"].array().front();
      if (file["size"].asInt() != model().size()) continue;
      std::string label = r["name"].stringOr();
      if (label.empty()) label = r["id"].asString();
      if (label.rfind(prefix, 0) == 0 && label.size() > prefix.size())
        label = label.substr(prefix.size());
      label = "[" + formatLabel(format) + "] " + label;
      if (!recipeModel.empty() && recipeModel != currentModel)
        label = "Cross-flash    " + recipeModel + "    " + label;
      provRecipeList.push_back(r["id"].asString());
      rows.push_back({label, ProvRecipePick, int(provRecipeList.size() - 1)});
    }
    if (rows.empty()) {
      alert("Provision base", "No full-image firmware recipes for model " + currentModel +
                                 " in the library.");
      return;
    }
    popup(ProvRecipePick, std::move(rows), 0, std::min(700, w - 60));
  } catch (const Error& e) {
    alert("Provision base", e.what());
  }
}

void Desktop::chooseRecipeWriteOptions(std::string_view owner, std::string_view recipeId) {
  try {
    auto store = profileStore();
    require(store.initialized(), "No store at " + pathText(store.root));
    require(store.boardExists(owner), "Select a board profile first");
    auto recipe = store.recipe(recipeId);
    auto format = recipe["format"].stringOr();
    if (recipe["type"].stringOr() == "eeprom") {
      require(format == "in-flash-nvram",
              "Only in-flash NVRAM/EEPROM recipes can be written to the handset; "
              "use Phone > External EEPROM for I2C images");
      openInFlashEeprom(recipeId, owner);
      return;
    }
    require(recipe["type"].stringOr() == "firmware",
            "Flash recipe requires a firmware or in-flash EEPROM library recipe");
    if (format != "fiasco" && format != "fiasco-folder") {
      composeRecipeForWrite(owner, recipeId);
      return;
    }
    const auto& m = *compositionOptions(store, owner).fitted;
    std::vector<std::pair<std::string, Bytes>> blobs;
    require(recipe.contains("files") && recipe["files"].isArray(),
            "FIASCO recipe has no source files");
    for (const auto& f : recipe["files"].array())
      blobs.push_back({f["name"].stringOr(), store.readBlob(f["sha256"].asString())});
    auto inventory = scanFiascoComponents(&m, blobs);
    for (const auto& warning : inventory.warnings) say("FIASCO note: " + warning, 0xa00000);
    treeFiascoComponents = inventory.components;
    std::vector<const FiascoComponent*> mcus, ppms, programPpms;
    for (const auto& c : treeFiascoComponents) {
      if (c.kind == "mcu") mcus.push_back(&c);
      else if (c.kind == "ppm") ppms.push_back(&c);
    }
    for (const auto* p : ppms)
      for (const auto* mcu : mcus)
        if (mcu->product == p->product && mcu->version == p->version) {
          programPpms.push_back(p);
          break;
        }
    treeFiascoOwner = std::string(owner);
    treeFiascoRecipeId = std::string(recipeId);
    treeFiascoPartChoices.clear();
    auto describe = [](const std::vector<const FiascoComponent*>& parts) {
      std::set<std::string> versions, packs, products;
      for (const auto* c : parts) {
        if (!c->version.empty()) versions.insert(c->version);
        if (!c->pack.empty()) packs.insert(c->pack);
        if (!c->product.empty()) products.insert(c->product);
      }
      std::string out;
      if (versions.size() == 1)
        out += "v" + *versions.begin();
      else if (versions.size() > 1)
        out += std::to_string(versions.size()) + " versions";
      if (!packs.empty()) {
        out += out.empty() ? "" : "   ";
        if (packs.size() <= 4) {
          std::string list;
          for (const auto& p : packs) list += (list.empty() ? "" : ", ") + p;
          out += "pack" + std::string(packs.size() == 1 ? " " : "s ") + list;
        } else {
          auto it = packs.begin();
          std::string first = *it++;
          if (it != packs.end()) ++it;
          std::string last = *packs.rbegin();
          out += std::to_string(packs.size()) + " packs (" + first + ", ... " + last + ")";
        }
      }
      if (products.size() == 1) {
        if (!out.empty()) out += "   ";
        out += *products.begin();
      } else if (products.size() > 1) {
        if (!out.empty()) out += "   ";
        out += std::to_string(products.size()) + " products";
      }
      return out;
    };
    std::vector<Item> rows;
    if (!mcus.empty()) rows.push_back({"MCU only   " + describe(mcus), TreeFiascoScopePick, 0});
    if (!ppms.empty()) rows.push_back({"PPM only   " + describe(ppms), TreeFiascoScopePick, 1});
    if (!programPpms.empty())
      rows.push_back({"MCU + PPM   " + describe(programPpms), TreeFiascoScopePick, 2});
    if (rows.empty()) {
      alert("Flash recipe", "FIASCO recipe has no usable MCU, PPM or EEPROM components.");
      return;
    }
    popup(TreeFiascoScopePick, rows, 0, std::min(720, w - 60));
  } catch (const Error& e) {
    alert("Flash recipe", e.what());
  }
}
void Desktop::chooseFiascoComponent(std::string_view mode) {
  try {
    std::vector<const FiascoComponent*> mcus, ppms;
    for (const auto& c : treeFiascoComponents) {
      if (c.kind == "mcu") mcus.push_back(&c);
      else if (c.kind == "ppm") ppms.push_back(&c);
    }
    treeFiascoPartChoices.clear();
    std::vector<Item> rows;
    auto add = [&](std::string scope, const FiascoComponent& c, const std::string& prefix) {
      std::string tag = "v" + c.version;
      if (!c.pack.empty()) tag += "   pack " + c.pack;
      if (!c.product.empty()) tag += "   " + c.product;
      if (c.address) tag += "   " + hex(c.address);
      if (!c.source.empty()) tag += "   [" + c.source + "]";
      std::string label = prefix + "   " + tag;
      treeFiascoPartChoices.push_back({scope, c.pack, c.version, c.product, label});
      rows.push_back({label, TreeFiascoPartPick, int(treeFiascoPartChoices.size() - 1)});
    };
    if (mode == "mcu") {
      for (const auto* c : mcus) add("mcu", *c, "MCU");
    } else if (mode == "ppm") {
      for (const auto* p : ppms) add("ppm", *p, "PPM");
    } else {
      for (const auto* p : ppms) {
        bool match = false;
        for (const auto* mcu : mcus)
          if (mcu->product == p->product && mcu->version == p->version) {
            match = true;
            break;
          }
        if (match) add("program", *p, "MCU + PPM");
      }
    }
    if (rows.empty()) {
      alert("Flash recipe", "FIASCO recipe has no matching " +
                                std::string(mode == "mcu" ? "MCU" : "PPM") +
                                " component for this selection.");
      return;
    }
    popup(TreeFiascoPartPick, rows, 0, std::min(720, w - 60));
  } catch (const Error& e) {
    alert("Flash recipe", e.what());
  }
}
void Desktop::chooseFiascoEeprom() {
  try {
    auto store = profileStore();
    require(store.initialized(), "No store at " + pathText(store.root));
    const auto& m = *compositionOptions(store, treeFiascoOwner).fitted;
    treeFiascoEepromChoices.clear();
    std::vector<Item> rows;
    treeFiascoEepromChoices.push_back("none");
    rows.push_back({"No EEPROM - preserve settings on phone", TreeFiascoEepromPick, 0});
    unsigned eepromIndex = 0;
    for (const auto& c : treeFiascoComponents) {
      if (c.kind != "eeprom") continue;
      treeFiascoEepromChoices.push_back("fiasco:" + std::to_string(eepromIndex));
      rows.push_back({"FIASCO   " + c.label(), TreeFiascoEepromPick,
                      int(treeFiascoEepromChoices.size() - 1)});
      ++eepromIndex;
    }
    for (const auto& r : store.recipes()) {
      if (r["type"].stringOr() != "eeprom") continue;
      if (r["format"].stringOr() != "in-flash-nvram") continue;
      auto model = r["model"].stringOr();
      if (!model.empty() && model != m.name) {
        try {
          const auto& donor = modelOf(model);
          if (!donor.settings || !m.settings || donor.end() - donor.settings != m.end() - m.settings)
            continue;
        } catch (const Error&) {
          continue;
        }
      }
      std::string label = "Library EEPROM   " + r["name"].stringOr();
      if (!model.empty()) label += "   model " + model;
      treeFiascoEepromChoices.push_back(r["id"].asString());
      rows.push_back({label, TreeFiascoEepromPick, int(treeFiascoEepromChoices.size() - 1)});
    }
    popup(TreeFiascoEepromPick, rows, 0, std::min(720, w - 60));
  } catch (const Error& e) {
    alert("Flash recipe", e.what());
  }
}
void Desktop::composeRecipeForWrite(std::string_view owner, std::string_view recipeId,
                                    std::string_view scope, std::string_view pack,
                                    std::string_view version, std::string_view eepromChoice) {
  try {
    auto store = profileStore();
    require(store.initialized(), "No store at " + pathText(store.root));
    require(store.boardExists(owner), "Select a board profile first");
    auto recipe = store.recipe(recipeId);
    require(recipe["type"].stringOr() == "firmware",
            "Flash recipe requires a firmware library recipe");
    auto opt = compositionOptions(store, owner);
    opt.fiascoScope = scope;
    opt.fiascoPack = pack;
    opt.fiascoVersion = version;
    opt.eepromChoice = eepromChoice;
    opt.stageForReview = true;
    auto out = workspace(*opt.fitted, owner).fresh("prepared-image", ".fls");
    auto result = composeBoardRecipe(store, owner, recipeId, out, opt);
    for (const auto& warning : result.warnings) {
      if (warning.rfind("FIASCO ", 0) == 0 || warning.rfind("Library EEPROM ", 0) == 0 ||
          warning.rfind("No EEPROM selected", 0) == 0)
        say(warning, 0x006026);
      else
        say("WARNING: " + warning, 0xa00000);
    }
    stageWrite(result.owner, out, result.writeScope, std::string(recipeId), opt.fitted);
    say("Prepared " + std::string(recipeId) + " for handset " + result.owner + "   " +
            result.writeScope + "   " + pathText(out), Good);
    say("Loaded recipe into write review. Choose a verified Base or enable Fast write, then Write.",
        0x006026);
    dirty = true;
  } catch (const Error& e) {
    alert("Flash recipe", e.what());
  }
}

void Desktop::chooseTreeRecipe() {
  try {
    auto store = profileStore();
    require(store.initialized(), "No store at " + pathText(store.root));
    treeRecipes.clear();
    std::vector<Item> rows;
    for (const auto& r : store.recipes()) {
      if (!canUseRecipe(r, treeComposeForWrite, !treeComposeSnapshot.empty())) continue;
      treeRecipes.push_back(r["id"].asString());
      rows.push_back({r["id"].asString() + "  " + r["type"].stringOr() + "  " +
                          r["model"].stringOr() + "  " + r["name"].stringOr(),
                      TreeRecipePick, int(treeRecipes.size() - 1)});
    }
    if (rows.empty()) {
      alert("Compose target", "Import a firmware or EEPROM recipe first.");
      return;
    }
    popup(TreeRecipePick, rows, 0, std::min(620, w - 80));
  } catch (const Error& e) {
    alert("Compose target", e.what());
  }
}
}  // namespace dct3::ui
