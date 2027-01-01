// Exercise the desktop controller without a window server or a real serial port.
#include "desktop.hpp"
#include "eeprom.hpp"
#include "service.hpp"
#include "provision.hpp"
#include "image_fixture.hpp"
#include "store.hpp"
#include "imagecheck.hpp"
#include "json.hpp"
#include <algorithm>
#include <fstream>
#include <iostream>
#include <unistd.h>

using namespace dct3;
using namespace dct3::ui;
namespace {
void pick(Desktop& app, Control id);
void openMemory(Desktop& app);
struct TestCanvas final : Canvas {
  std::vector<std::pair<Rect, Color>> fills;
  std::vector<std::string> texts;
  void fill(Rect r, Color col) override { fills.push_back({r, col}); }
  void text(int, int, const std::string& s, Face, Color) override { texts.push_back(s); }
  int measure(const std::string& s, Face) override {
    return 8 * std::count_if(s.begin(), s.end(), [](unsigned char c) { return (c & 0xc0) != 0x80; });
  }
  void clip(Rect) override {}
  void unclip() override {}
  Color pixel(int, int) override { return 0; }
};

bool menuOffers(Desktop& app, int menu, Control command) {
  app.perform(Menu, menu);
  bool found = std::any_of(app.items.begin(), app.items.end(),
                           [&](const Item& item) { return item.id == command && item.enabled; });
  app.key(Key::Escape);
  require(app.modal == Modal::Profiles, "Closing a library menu lost the library");
  return found;
}

void selectRecord(Desktop& app, std::string_view owner, std::string_view id) {
  for (int i = 0; i < int(app.treeNodes.size()); ++i)
    if (app.treeNodes[i].owner == owner && app.treeNodes[i].id == id)
      return app.perform(TreeRow, i);
  throw Error("Missing test record " + std::string(id));
}

void reselectFull(Desktop& app) {
  app.perform(Mode);
  app.perform(Choice, int(Scope::Program));
  app.perform(Mode);
  app.perform(Choice, int(Scope::Full));
}

void testWorkspace(const fs::path& dir) {
  const auto& m = modelOf("8210");
  const Workspace work(dir, m, "00ab82f1", false, "20261226-123456Z");
  const auto path = work.fresh("NOR-backup");
  require(path == dir / "8210-NSM-3_00AB82F1" / "2026-12-26_12-34-56Z_NOR-backup",
          "Incorrect default handset output name");
  fs::create_directories(path);
  require(work.fresh("NOR-backup").filename() == "2026-12-26_12-34-56Z_NOR-backup-2",
          "Two jobs in the same second reused a folder");
  saveText(work.fresh("prepared-image", ".fls.partial"), "incomplete");
  require(work.fresh("prepared-image", ".fls").filename().string().ends_with("-2.fls"),
          "Automatic output reused an interrupted file");
  require(Workspace(dir, m, "", false).directory != work.directory &&
              Workspace(dir, m, "00AB82F1", true).directory != work.directory,
          "Unassigned or emulated files mixed with physical handset data");
}

void testModelProfiles() {
  for (const auto& m : models) {
    const auto description = modelProfile(m).text();
    require(description.find(m.name) != std::string::npos &&
                description.find(range(Base, m.end())) != std::string::npos &&
                description.find("Flash chips") != std::string::npos,
            "Incomplete catalogue entry for " + std::string(m.name));
    if (m.board.i2c.kib)
      require(description.find("External I2C") != std::string::npos &&
                  description.find("0x0701    0x" + hex(eepromLayout(m).secStateOff, 4)) != std::string::npos &&
                  description.find("ROM4") != std::string::npos,
              "Wrong external EEPROM record map for " + std::string(m.name));
  }
  auto nsm3 = modelProfile(modelOf("8210")).text();
  require(nsm3.find("Internal, in flash") != std::string::npos &&
              nsm3.find("ROM6") != std::string::npos &&
              nsm3.find("0x0701    0x0568") != std::string::npos &&
              nsm3.find("0x013C") != std::string::npos &&
              nsm3.find("00B00048") != std::string::npos,
          "8210 model details lack Store A records or bench chip");
  require(modelProfile(modelOf("5110")).text().find("0x0704    0x0304") != std::string::npos,
          "5110 record ID or offset missing");
}

void testProfileTree(const fs::path& dir) {
  auto root = dir / "tree-store";
  Store store(root);
  store.init();
  store.ensureBoard("00821042", "8210", "NSM-3", "user-asserted");
  IdentityRecord rec;
  rec.imei = "490154208210015";
  rec.originalImei = "490154208210015";
  rec.source = "service-read";
  rec.status = "partial";
  rec.provenance["imei"] = "service-read";
  store.addIdentity("00821042", rec);
  auto recovery = store.createRecovery("8210", "NSM-3", "", "", "dead phone");
  Desktop app(parse({"gui", "--port", "emu:8210", "--store", pathText(root)}));
  TestCanvas canvas;
  app.perform(Menu, 3);
  require(app.modal == Modal::Popup &&
              std::any_of(app.items.begin(), app.items.end(),
                          [](const Item& i) { return i.id == StoreProfiles; }),
          "Tools menu lacks Board profiles / library");
  app.perform(Cancel);
  app.perform(Menu, 2);
  require(app.modal == Modal::Popup &&
              std::any_of(app.items.begin(), app.items.end(),
                          [](const Item& i) { return i.id == RecoveryMode; }) &&
              std::none_of(app.items.begin(), app.items.end(),
                           [](const Item& i) { return i.title.find("Allow donor") != std::string::npos; }),
          "Flash menu must keep recovery separate from one-shot identity approval");
  app.perform(Cancel);
  app.perform(RecoveryMode);
  require(app.options.recovery && app.options.fast && app.options.verify,
          "Recovery toggle did not enable fast + verified mode");
  app.perform(VerifyFull);
  app.perform(FastWrite);
  require(app.options.fast && app.options.verify, "Recovery toggles defeated verification");
  app.perform(RecoveryMode);
  require(!app.options.recovery && !app.options.fast && app.options.verify,
          "Recovery toggle did not restore the safe write settings");
  app.perform(StoreProfiles);
  require(app.modal == Modal::Profiles && !app.treeNodes.empty() &&
              app.storePathText == pathText(root),
          "Classic profile tree did not open the selected store");
  app.paint(canvas);
  require(std::count_if(app.controls.begin(), app.controls.end(),
                        [](const Hit& h) { return h.id == TreeRow; }) >= 3 &&
              std::any_of(app.controls.begin(), app.controls.end(),
                          [](const Hit& h) { return h.id == TreeToggle; }) &&
              std::any_of(app.controls.begin(), app.controls.end(),
                          [&](const Hit& h) { return h.id == Cancel && h.box.w > 0; }),
          "Profile tree lacks classic rows, expanders or Close");
  int board = -1, recoveryNode = -1;
  for (int i = 0; i < int(app.treeNodes.size()); ++i) {
    if (app.treeNodes[i].kind == LibraryKind::Board && app.treeNodes[i].owner == "00821042") board = i;
    if (app.treeNodes[i].kind == LibraryKind::Recovery && app.treeNodes[i].owner == recovery)
      recoveryNode = i;
  }
  require(board >= 0 && recoveryNode >= 0 && app.treeNodes[board].hasChildren(),
          "Profile tree lacks board or unbound recovery nodes");
  app.treeSel = board;
  app.key(Key::Right);
  require(app.treeNodes[board].expanded &&
              std::find(app.treeVisible.begin(), app.treeVisible.end(), board + 1) !=
                  app.treeVisible.end(),
          "Right arrow did not expand the board node");
  app.key(Key::Down);
  require(app.treeSel != board && app.treeNodes[app.treeSel].kind == LibraryKind::Hardware,
          "Down arrow did not descend into board sections");
  auto identityIdx = board + 2;
  app.treeSel = identityIdx;
  require(app.treeNodes[identityIdx].kind == LibraryKind::Identities &&
              app.treeNodes[identityIdx].text().find("490154208210015") != std::string::npos &&
              app.treeNodes[identityIdx].text().find("Service read") != std::string::npos,
          "Tree identity detail lacks provenance or IMEI");
  app.perform(TreeToggle, board);
  require(!app.treeNodes[board].expanded &&
              std::find(app.treeVisible.begin(), app.treeVisible.end(), identityIdx) ==
                  app.treeVisible.end(),
          "Tree expander did not collapse the board node");
  app.perform(TreeRow, recoveryNode);
  require(app.treeSel == recoveryNode &&
              app.treeNodes[recoveryNode].text().find("Awaiting COBBA") != std::string::npos,
          "Selecting the recovery tree row did not show its detail");
  // The single active board supplies the forms independently of the tree selection.
  for (int i = 0; i < int(app.treeNodes.size()); ++i)
    if (app.treeNodes[i].kind == LibraryKind::Board && app.treeNodes[i].owner == "00821042") board = i;
  app.perform(TreeRow, board);
  require(app.options.cobba == "00821042" && app.provisionForm.cobba == "00821042" &&
              app.provisionForm.imei == "490154208210015" &&
              app.serviceForm.imei == "490154208210015",
          "Tree board selection did not populate form identity context");
  app.paint(canvas);
  auto hasAction = [&](Control id) {
    return std::any_of(app.controls.begin(), app.controls.end(),
                       [&](const auto& hit) { return hit.id == id; });
  };
  require(hasAction(Menu) && !hasAction(TreeAddHandset) && !hasAction(TreeExportBundle) &&
              menuOffers(app, 0, TreeAddHandset) && menuOffers(app, 0, TreeAddRecipe) &&
              menuOffers(app, 0, TreeImportBundle) && menuOffers(app, 0, TreeExportBundle) &&
              menuOffers(app, 3, TreeCompose) && menuOffers(app, 1, TreePostCheck) &&
              !menuOffers(app, 1, TreeBindRecovery) && !menuOffers(app, 2, TreeEditSnapshot),
          "Handset menu actions do not match the selected board");
  app.perform(TreeRow, recoveryNode);
  app.paint(canvas);
  require(hasAction(TreeBindRecovery) && !hasAction(TreeCompose) &&
              app.activeBoard == "00821042" && app.options.cobba == app.activeBoard,
          "Browsing a recovery changed the active handset or showed board actions");
  app.perform(TreeRow, identityIdx);
  app.paint(canvas);
  require(hasAction(TreeAddIdentity) && hasAction(TreeReadIdentity) && !hasAction(TreeDiffIdentity),
          "Identity section should offer adding and reading before comparison is available");
  // Identity add/edit dialog saves a new revision.
  auto beforeIds = store.identities("00821042").size();
  app.perform(TreeAddIdentity);
  require(app.modal == Modal::IdentityEdit && app.identityForm.imei == "490154208210015",
          "Identity dialog did not open with the latest revision");
  app.identityForm.imei = "490154208210015";
  app.identityForm.source = "fbus-service";
  app.perform(IdSave);
  require(app.modal == Modal::Profiles &&
              store.identities("00821042").size() == beforeIds + 1 &&
              store.identities("00821042").back().source == "fbus-service",
          "Identity dialog did not add a revision");
  // Identity revision diff from the tree: pick two revisions and inspect fields.
  IdentityRecord changed = store.identities("00821042").back();
  auto firstRevisionId = store.identities("00821042").front().id;
  changed.imei = "490154203310018";
  changed.originalImei = "490154203237518";
  changed.cobba = "00160010";
  changed.msid = "0102030405060708090a0b0c0d";
  changed.flashCrc = "11223344";
  changed.seccode = "54321";
  changed.simlock = "open";
  changed.serial = "NEWSER123";
  changed.faid = "aabbcc";
  changed.source = "user-asserted";
  changed.provenance["imei"] = "user-asserted";
  changed.provenance["msid"] = "service-read";
  auto changedRevisionId = store.addIdentity("00821042", changed);
  app.perform(TreeRefresh);
  for (int i = 0; i < int(app.treeNodes.size()); ++i)
    if (app.treeNodes[i].kind == LibraryKind::Board && app.treeNodes[i].owner == "00821042") board = i;
  app.perform(TreeRow, board + 2);
  app.paint(canvas);
  require(menuOffers(app, 1, TreeDiffIdentity), "Handset menu lacks Compare revisions");
  app.perform(TreeDiffIdentity);
  require(app.modal == Modal::Popup && app.owner == TreeIdentityPick &&
              app.treeIdentityList.size() >= 3,
          "Identity diff did not list board identity revisions");
  int firstRev = -1, changedRev = -1;
  for (int i = 0; i < int(app.treeIdentityList.size()); ++i) {
    if (app.treeIdentityList[i].id == firstRevisionId) firstRev = i;
    if (app.treeIdentityList[i].id == changedRevisionId) changedRev = i;
  }
  require(firstRev >= 0 && changedRev >= 0, "Identity picker lost a revision");
  app.perform(Choice, firstRev);
  require(app.modal == Modal::Popup && app.owner == TreeIdentityPick,
          "Identity diff did not ask for the second revision");
  changedRev = -1;
  for (int i = 0; i < int(app.treeIdentityList.size()); ++i) {
    require(app.treeIdentityList[i].id != firstRevisionId, "Cannot compare a revision to itself");
    if (app.treeIdentityList[i].id == changedRevisionId) changedRev = i;
  }
  require(changedRev >= 0, "Second identity selection dropped the changed revision");
  app.perform(Choice, changedRev);
  canvas = TestCanvas{};
  app.paint(canvas);
  bool identityFieldsShown = true;
  for (const auto* name : {"IMEI", "Original IMEI", "COBBA", "MSID", "Flash CRC",
                           "Security code", "SIMlock"}) {
    if (!std::any_of(app.identityDiff.fields.begin(), app.identityDiff.fields.end(),
                     [&](const IdentityFieldDiff& f) {
                       return f.name == name && f.changed;
                     }))
      identityFieldsShown = false;
  }
  require(app.modal == Modal::IdentityDiff && identityFieldsShown &&
              std::any_of(app.identityDiff.provenance.begin(),
                          app.identityDiff.provenance.end(),
                          [](const IdentityFieldDiff& f) {
                            return f.name == "imei" && f.changed;
                          }) &&
              std::any_of(canvas.texts.begin(), canvas.texts.end(),
                          [](const std::string& t) {
                            return t.find("IMEI") != std::string::npos &&
                                   t.find("->") != std::string::npos;
                          }) &&
              std::any_of(canvas.texts.begin(), canvas.texts.end(),
                          [](const std::string& t) {
                            return t.find("Field sources") != std::string::npos;
                          }),
          "Identity diff modal did not show changed fields and provenance");
  app.perform(Cancel);
  require(app.modal == Modal::Profiles,
          "Closing identity diff did not return to the profile tree");
  // Handset import dialog creates a profile snapshot or unbound recovery.
  auto image = image_fixture::make();
  auto treeImage = dir / "tree-handsets.fls";
  saveNew(treeImage, image);
  app.perform(TreeAddHandset);
  require(app.modal == Modal::TreeHandset, "Add handset dialog did not open");
  app.paint(canvas);
  require(std::any_of(app.controls.begin(), app.controls.end(),
                      [](const Hit& h) { return h.id == ThIdentify; }),
          "Recovery intake lacks flash-path Identify phone action");
  app.perform(ThIdentify);
  require(app.modal == Modal::TreeHandset && !app.busy &&
              app.handsetForm.identifyNote.find("physical ESP32") != std::string::npos,
          "Flash-path identify should explain physical bridge requirement in the form");
  app.perform(TreeReadIdentity);
  require(app.modal == Modal::Info && app.title == "Read identity",
          "Tree Read identity without a board/context should explain the requirement");
  app.perform(Cancel);
  app.perform(StoreProfiles);
  app.perform(TreeAddHandset);
  app.handsetForm.path = pathText(treeImage);
  app.handsetForm.cobba = "00821044";
  app.handsetForm.imei = "490154208210015";
  app.handsetForm.label = "tree-import";
  app.perform(ThImport);
  require(app.modal == Modal::Profiles && store.boardExists("00821044") &&
              store.snapshots("00821044").size() == 1,
          "Handset import dialog did not create a board snapshot");
  // Identify-only handset creates the board workspace with no backup needed.
  app.perform(StoreProfiles);
  app.perform(TreeAddHandset);
  require(app.modal == Modal::TreeHandset, "Add handset dialog did not reopen");
  app.paint(canvas);
  require(std::any_of(app.controls.begin(), app.controls.end(),
                      [](const Hit& h) { return h.id == ThFbus; }),
          "Add handset dialog lacks FBUS service identity choice");
  app.handsetForm.cobba = "00ab82f1";
  app.handsetForm.imei = "490154208210015";
  app.handsetForm.label = "new-workspace";
  app.handsetForm.identified = true;
  app.perform(ThImport);
  require(app.modal == Modal::Profiles && store.boardExists("00AB82F1") &&
              store.snapshots("00AB82F1").empty() &&
              store.identities("00AB82F1").size() == 1 &&
              store.identities("00AB82F1")[0].source == "service-read" &&
              app.treeSel >= 0 && app.treeNodes[app.treeSel].owner == "00AB82F1" &&
              app.options.cobba == "00AB82F1",
          "Add handset without a backup did not create and select the board workspace");
  // Bind recovery dialog merges into a canonical board.
  for (int i = 0; i < int(app.treeNodes.size()); ++i)
    if (app.treeNodes[i].kind == LibraryKind::Recovery && app.treeNodes[i].owner == recovery)
      recoveryNode = i;
  app.perform(TreeRow, recoveryNode);
  app.perform(TreeBindRecovery);
  require(app.modal == Modal::BindRecovery, "Bind recovery dialog did not open");
  app.bindForm.cobba = "00511042";
  app.perform(BindSave);
  require(app.modal == Modal::Profiles && store.boardExists("00511042") &&
              store.recovery(recovery)["status"].asString() == "bound",
          "Bind recovery dialog did not bind the recovery record");
  // Recipe import browser and export browser.
  for (int i = 0; i < int(app.treeNodes.size()); ++i)
    if (app.treeNodes[i].kind == LibraryKind::Board && app.treeNodes[i].owner == "00821042") board = i;
  app.perform(TreeRow, board);
  require(app.activeBoard == "00AB82F1" && app.options.cobba == app.activeBoard,
          "Browsing the old profile silently changed the newly activated handset");
  app.perform(TreeActivate);
  require(app.modal == Modal::Closed && app.activeBoard == "00821042" &&
              app.options.cobba == app.activeBoard, "Use handset failed to change target");
  app.perform(StoreProfiles);
  app.perform(TreeAddRecipe);
  require(app.modal == Modal::Browser && app.owner == TreeRecipeBrowse,
          "Recipe import browser did not open");
  app.browserText = pathText(treeImage);
  app.perform(SelectPath);
  require(app.modal == Modal::Profiles && !store.recipes().empty(),
          "Recipe import from the tree failed");
  bool modelGroup = false, codeGroup = false, groupedRecipe = false;
  int recipeNode = -1;
  for (int i = 0; i < int(app.treeNodes.size()); ++i) {
    if (app.treeNodes[i].kind != LibraryKind::Model || app.treeNodes[i].label != "8210") continue;
    modelGroup = true;
    for (int c : app.treeNodes[i].children) {
      if (app.treeNodes[c].kind != LibraryKind::Product || app.treeNodes[c].label != "NSM-3") continue;
      codeGroup = true;
      for (int r : app.treeNodes[c].children)
        if (app.treeNodes[r].kind == LibraryKind::Recipe) {
          groupedRecipe = true;
          recipeNode = r;
        }
    }
  }
  require(modelGroup && codeGroup && groupedRecipe,
          "Library tree is not grouped by model and product code");
  app.paint(canvas);
  require(std::any_of(app.controls.begin(), app.controls.end(),
                      [](const Hit& h) { return h.id == TreeFlashRecipe; }),
          "Profile tree lacks Flash recipe action");
  // Stage the untouched recipe first. Applying the active identity is a choice.
  auto& m8210 = modelOf("8210");
  app.options.output = pathText(dir);
  store.ensureBoard("00112233", "3310", "NHM-5", "user-asserted");
  require(app.activeBoard == "00821042",
          "Single-board store did not auto-select the active handset");
  app.perform(TreeRow, recipeNode);
  const auto recipeId = app.treeNodes.at(recipeNode).owner;
  auto original = readFile(treeImage);
  auto snapsBeforeOpen = store.snapshots(app.activeBoard).size();
  app.options.target.bounds.ppm = 0x34d358;
  app.perform(TreeOpenImage);
  require(app.modal == Modal::Closed && app.activeBoard == "00821042" &&
              app.options.files.size() == 1 && readFile(app.options.files.front()) == original &&
              app.options.target.scope == Scope::Program && app.options.target.custom &&
              app.options.target.bounds.ppm == 0x34d358 && !app.options.allowIdentityChange &&
              store.snapshots(app.activeBoard).size() == snapsBeforeOpen,
          "Opening the original modified firmware, wrote a snapshot or lost the active layout");
  app.options.target.bounds = {};
  app.perform(StoreProfiles);
  selectRecord(app, recipeId, "");
  app.perform(TreeWriteSnapshot);
  require(app.modal == Modal::Question && app.question == Question::Identity &&
              app.focus == Cancel && app.options.files.size() == 1 &&
              readFile(app.options.files.front()) == original &&
              store.snapshots(app.activeBoard).size() == snapsBeforeOpen,
          "Library recipe changed donor settings or saved a snapshot before the choice");
  app.perform(IdentityReprovision);
  require(app.modal == Modal::Closed && !app.busy && app.options.files.size() == 1 &&
              fs::is_regular_file(app.options.files.front()) && readFile(treeImage) == original,
          "Choosing the saved identity modified the original or started an operation");
  auto composed = readFile(app.options.files.front(), m8210.size());
  require(imageChecksumMismatches(analyzeImage(m8210, composed)).empty() &&
              inspectRom6Identity(m8210, composed).imei ==
                  store.boardIdentity("00821042").imei &&
              store.snapshots("00821042").size() == snapsBeforeOpen,
          "Library recipe flash target was not composed with board identity");
  app.perform(StoreProfiles);
  require(app.modal == Modal::Profiles, "Tree did not reopen after library flash composition");
  // FIASCO library recipe opens part-selection and EEPROM-selection popups.
  {
    auto rec = [](uint32_t address, View data) {
      Bytes out{11, uint8_t(address >> 16), uint8_t(address >> 8), uint8_t(address),
                0, uint8_t(data.size() >> 16), uint8_t(data.size() >> 8), uint8_t(data.size()),
                255};
      for (auto v : data) out[4] -= v;
      for (int i = 1; i < 8; ++i) out[8] -= out[i];
      append(out, data);
      return out;
    };
    Bytes mcu(4096, 0xFF);
    mcu[0] = 0x20;
    mcu[1] = 0x65;
    std::copy_n("V 5.31\n28-06-01\nNSM-3\n", 23, mcu.begin() + 0x100);
    Bytes ppm(128, 0xFF);
    std::copy_n("PPM\0", 4, ppm.begin());
    std::copy_n("V 05.31\n28-06-01\nNSM-3\n", 24, ppm.begin() + 4);
    ppm[40] = 'A';
    auto fiascoDir = dir / "desktop-fiasco";
    fs::create_directories(fiascoDir);
    saveNew(fiascoDir / "mcu.fiasco", rec(0x200000, mcu));
    saveNew(fiascoDir / "ppm.fiasco", rec(0x340000, ppm));
    Bytes pmm{0xF0, 0xF0, 0xFF, 0xF8, 0, 2, 'P', 'M', 'M', 0};
    pmm.resize(128, 0xFF);
    saveNew(fiascoDir / "part.007", rec(m8210.settings, pmm));
    saveNew(fiascoDir / "unknown.dat", Bytes{0x0B, 0xFF});
    auto combined = rec(Base, mcu);
    append(combined, rec(0x340000, ppm));
    auto parts = inspectFiascoFile(&m8210, "combined", combined);
    require(parts.size() == 2 && parts[0].role() == "MCU" && parts[1].role() == "PPM (A)",
            "Single-pack combined release lost one of its roles");
    ppm[40] = 'J';
    append(combined, rec(0x340000, ppm));
    parts = inspectFiascoFile(&m8210, "combined", combined);
    require(parts.size() == 3 && parts[2].role() == "PPM (J)", "Embedded pack not listed");
    LibraryImportOptions fopt;
    fopt.model = &m8210;
    fopt.name = "8210/NSM-3/v5.31-desktop";
    auto frec = importLibraryAsset(store, fiascoDir, fopt);
    require(frec.format == "fiasco-folder", "Desktop FIASCO fixture import failed");
    app.perform(StoreProfiles);
    app.paint(canvas);
    int fnode = -1;
    for (int i = 0; i < int(app.treeNodes.size()); ++i)
      if (app.treeNodes[i].kind == LibraryKind::Recipe && app.treeNodes[i].owner == frec.id) fnode = i;
    require(fnode >= 0, "FIASCO recipe missing from library tree");
    require(app.treeNodes[fnode].label.rfind("[FIASCO]", 0) == 0,
            "Library tree recipe label does not lead with compact format tag");
    const auto product = app.treeNodes.at(fnode).parent;
    app.perform(TreeRow, app.treeNodes.at(product).parent);
    require(app.copyText().find("0x0701    0x0568") != std::string::npos,
            "Selecting a model does not expose EEPROM records");
    app.perform(TreeRow, fnode);
    auto details = app.copyText();
    require(details.find("MCU  v5.31\tmcu.fiasco") != std::string::npos &&
                details.find("PPM (A)  v5.31\tppm.fiasco") != std::string::npos &&
                details.find("PMM\tpart.007") != std::string::npos &&
                details.find("Unknown\tunknown.dat") != std::string::npos,
            "The selected release lacks per-file component labels\n" + details);
    Json legacy = Json::makeObject();
    legacy["model"] = "8210";
    legacy["name"] = "Legacy package";
    legacy["format"] = "fiasco";
    auto oldId = store.addRecipe("firmware", legacy, {{"source", "parts.bin", combined}});
    app.perform(TreeRefresh);
    selectRecord(app, oldId, "");
    require(app.copyText().find("PPM (J)  v5.31\tparts.bin") != std::string::npos &&
                !store.recipe(oldId).contains("detected"),
            "A legacy FIASCO recipe requires reimport or was modified on selection");
    selectRecord(app, frec.id, "");
    app.perform(TreeFlashRecipe);
    require(app.modal == Modal::Popup && app.owner == TreeFiascoScopePick &&
                !app.items.empty(),
            "FIASCO flash did not target active board and show scope picker");
    bool mcuOnly = false, ppmOnly = false, both = false, packA = false;
    int bothChoice = -1;
    for (int i = 0; i < int(app.items.size()); ++i) {
      const auto& label = app.items[i].title;
      if (label.find("MCU only") != std::string::npos) mcuOnly = true;
      if (label.find("PPM only") != std::string::npos) ppmOnly = true;
      if (label.find("MCU + PPM") != std::string::npos) {
        both = true;
        bothChoice = i;
      }
      if (label.find("v5.31") != std::string::npos && label.find("pack A") != std::string::npos)
        packA = true;
    }
    require(mcuOnly && ppmOnly && both && packA,
            "FIASCO scope picker lacks MCU/PPM/MCU+PPM or version/pack labels");
    app.perform(Choice, bothChoice);
    require(app.modal == Modal::Popup && app.owner == TreeFiascoPartPick &&
                !app.items.empty(),
            "FIASCO MCU+PPM scope did not show PPM pack picker");
    bool packLabel = false;
    for (const auto& item : app.items)
      if (item.title.find("MCU + PPM") != std::string::npos &&
          item.title.find("v5.31") != std::string::npos &&
          item.title.find("pack A") != std::string::npos)
        packLabel = true;
    require(packLabel, "FIASCO PPM pack picker lacks actual version/pack labels");
    app.perform(Choice, 0);
    require(app.modal == Modal::Popup && app.owner == TreeFiascoEepromPick &&
                !app.items.empty(),
            "FIASCO MCU+PPM selection did not show EEPROM choice");
    bool noEeprom = false;
    for (const auto& item : app.items)
      if (item.title.find("No EEPROM") != std::string::npos) noEeprom = true;
    require(noEeprom, "FIASCO EEPROM picker lacks No EEPROM choice");
    app.perform(Choice, 0);
    require(app.modal == Modal::Closed && app.options.files.size() == 1 &&
                app.options.target.scope == Scope::Program &&
                std::any_of(app.log.begin(), app.log.end(), [](const Row& row) {
                  return row.line.find("FIASCO PPM v5.31") != std::string::npos &&
                         row.line.find("pack A") != std::string::npos;
                }),
            "FIASCO MCU+PPM selection did not compose/load for program write review");
    auto composedSnaps = store.snapshots("00821042");
    require(!composedSnaps.empty() &&
                composedSnaps.back().writeScope == "program" &&
                composedSnaps.back().audit == "not-run",
            "Partial FIASCO snapshot did not record program write scope and audit state");
    // Reopening the library restores expansion/selection, an alert returns to
    // the library, and snapshot write restores its recorded write scope.
    app.options.target.scope = Scope::Full;
    app.perform(StoreProfiles);
    app.paint(canvas);
    require(app.modal == Modal::Profiles && app.treeSel >= 0 &&
                app.treeSel < int(app.treeNodes.size()) &&
                app.treeNodes[app.treeSel].owner == frec.id &&
                app.treeNodes[app.treeSel].label.rfind("[FIASCO]", 0) == 0,
            "Library tree lost selection/expansion or compact FIASCO label");
    app.perform(TreePostCheck);
    require(app.modal == Modal::Info, "Post-check from library did not show alert");
    app.perform(Cancel);
    require(app.modal == Modal::Profiles,
            "Closing a library alert did not return to the library tree");
    int boardNode = -1;
    for (int i = 0; i < int(app.treeNodes.size()); ++i)
      if (app.treeNodes[i].kind == LibraryKind::Board && app.treeNodes[i].owner == "00821042")
        boardNode = i;
    require(boardNode >= 0, "Board node missing from restored library tree");
    app.perform(TreeRow, boardNode);
    app.perform(TreeWriteSnapshot);
    require(app.modal == Modal::Popup && app.owner == TreeSnapshotPick,
            "Write snapshot picker did not open for board");
    int scopeChoice = -1;
    for (int i = 0; i < int(app.treeSnapshotList.size()); ++i)
      if (app.treeSnapshotList[i].writeScope == "program") scopeChoice = i;
    require(scopeChoice >= 0, "Composed snapshot lost write scope in picker");
    app.perform(Choice, scopeChoice);
    require(app.modal == Modal::Closed && app.options.target.scope == Scope::Program &&
                std::any_of(app.log.begin(), app.log.end(), [](const Row& row) {
                  return row.line.find("scope MCU + PPM") != std::string::npos;
                }),
            "Using a partial FIASCO snapshot did not restore its write scope");
    // The EEPROM component is a separate file. Retain its bytes until the
    // operator chooses an identity, even for a multipart release.
    auto completePpm = rec(0x340000, ppm);
    append(completePpm, rec(m8210.settings - 4, Bytes{0x11, 0xff, 0x33, 0x44}));
    auto ee = rec(m8210.settings, View(original).subspan(m8210.settings - Base));
    legacy["name"] = "Release including EEPROM";
    legacy["format"] = "fiasco-folder";
    const auto fullId = store.addRecipe("firmware", legacy, {{"source", "mcu", rec(Base, mcu)},
        {"source", "ppm", completePpm}, {"source", "settings", ee}});
    app.perform(StoreProfiles);
    selectRecord(app, fullId, "");
    app.perform(TreeFlashRecipe);
    require(app.owner == TreeFiascoScopePick && app.items.size() == 3, "Missing FIASCO pair");
    app.perform(Choice, 2);
    app.perform(Choice, 0);
    require(app.owner == TreeFiascoEepromPick && app.items.size() == 2,
            "Missing EEPROM component in complete FIASCO package");
    app.perform(Choice, 1);
    require(app.modal == Modal::Question && app.question == Question::Identity &&
                app.identityReview.canProvision() && app.options.target.scope == Scope::Full,
            "FIASCO with EEPROM did not offer to provision from the active handset");
    const auto staged = app.options.files.front();
    const auto pending = readFile(staged);
    require(std::equal(pending.begin() + (m8210.settings - Base), pending.end(),
                       original.begin() + (m8210.settings - Base)),
            "Selecting a FIASCO EEPROM changed the supplied settings before the choice");
    app.perform(IdentityReprovision);
    const auto provisioned = readFile(app.options.files.front());
    require(app.modal == Modal::Closed && !app.busy && app.options.files.front() != staged &&
                readFile(staged) == pending &&
                inspectRom6Identity(m8210, provisioned).imei == store.boardIdentity("00821042").imei &&
                std::equal(pending.begin(), pending.begin() + (m8210.settings - Base),
                           provisioned.begin()),
            "Provisioning a FIASCO copy changed the firmware or began writing");
    reselectFull(app);
    require(app.modal == Modal::Closed, "Matching FIASCO identity prompted again");
    app.perform(StoreProfiles);
    app.paint(canvas);
  }
  for (int i = 0; i < int(app.treeNodes.size()); ++i)
    if (app.treeNodes[i].kind == LibraryKind::Board && app.treeNodes[i].owner == "00821042") board = i;
  app.perform(TreeRow, board);
  app.perform(TreeCompose);
  require(app.modal == Modal::Popup && app.owner == TreeRecipePick && !app.items.empty(),
          "Compose recipe picker did not open");
  app.perform(Cancel);
  app.perform(TreeRow, board);
  app.perform(TreeExportBundle);
  require(app.modal == Modal::Browser && app.owner == TreeExportBrowse,
          "Export bundle browser did not open");
  auto exported = dir / "tree-00821042.dct3profile";
  app.browserText = pathText(exported);
  app.perform(SelectPath);
  require(app.modal == Modal::Profiles && fs::is_regular_file(exported),
          "Export bundle from the tree failed");
  // Import bundle walks a component folder and adds detected recipes.
  auto bundleFolder = dir / "desktop-component-tree";
  fs::create_directories(bundleFolder / "8210");
  saveNew(bundleFolder / "8210" / "8210-tree.fls", image_fixture::make());
  saveText(bundleFolder / "notes.txt", "ignored");
  auto recipesBeforeTree = store.recipes().size();
  app.perform(TreeImportBundle);
  require(app.modal == Modal::Browser && app.owner == TreeBundleBrowse,
          "Import bundle browser did not open");
  app.paint(canvas);
  require(std::any_of(app.controls.begin(), app.controls.end(),
                      [](const Hit& h) { return h.id == Folder; }),
          "Component folder import browser lacks Use folder");
  app.browserText = pathText(bundleFolder);
  app.perform(Folder);
  require(app.busy && app.task.valid(), "Bundle folder import did not run asynchronously");
  app.task.wait();
  app.tick();
  require(!app.busy && app.modal == Modal::Profiles && app.lastResult == "Done" &&
              store.recipes().size() == recipesBeforeTree + 1,
          "Import bundle folder did not import the classified component into the library");
  require(app.progress.find("/") != std::string::npos ||
              app.log.size() > 5,
          "Bundle folder import did not report progress");
  app.paint(canvas);
  for (int i = 0; i < int(app.treeNodes.size()); ++i)
    if (app.treeNodes[i].kind == LibraryKind::Board && app.treeNodes[i].owner == "00821042") board = i;
  app.perform(TreeRow, board);
  app.perform(TreePostCheck);
  require(app.modal == Modal::Info && app.title == "Post-boot check",
          "Post-check without a physical port should explain the requirement");
  app.perform(Cancel);
  // Refresh preserves the selected node.
  app.perform(StoreProfiles);
  for (int i = 0; i < int(app.treeNodes.size()); ++i)
    if (app.treeNodes[i].kind == LibraryKind::Board && app.treeNodes[i].owner == "00821042") board = i;
  app.perform(TreeRow, board);
  app.perform(TreeRefresh);
  require(app.modal == Modal::Profiles && app.treeNodes[app.treeSel].owner == "00821042",
          "Refresh lost the selected board node");
  app.perform(Cancel);
  require(app.modal == Modal::Closed, "Close did not dismiss the profile tree");
}

void testEepromCrossFlashPrompt(const fs::path& dir) {
  auto root = dir / "ee-cross-store";
  Store store(root);
  store.init();
  store.ensureBoard("00511044", "5110", "NSE-1", "user-asserted");
  IdentityRecord rec;
  rec.imei = "490154208210015";
  rec.originalImei = "490154208210015";
  rec.seccode = "12345";
  rec.source = "eeprom-image";
  rec.provenance["imei"] = "eeprom-image";
  store.addIdentity("00511044", rec);
  auto& m = modelOf("5110");
  Bytes ee(m.board.i2c.bytes());
  for (size_t i = 0; i < ee.size(); ++i) ee[i] = uint8_t(i * 29u + 7u);
  auto id = buildIdentity(m, "490154203310018", decode("00511044"));
  provisionEeprom(ee, m, id, "12345");
  auto eePath = dir / "5110-cross-eeprom.bin";
  saveNew(eePath, ee);
  auto appOpts = parse({"gui", "--model", "5110", "--port", pathText(dir / "absent"),
                        "--store", pathText(root)});
  Desktop app(appOpts);
  app.options.cobba = "00511044";
  app.output = pathText(dir / "ee-cross-out");
  TestCanvas canvas;
  openMemory(app);
  pick(app, EeRestore);
  require(app.modal == Modal::Browser && app.owner == EeRestore, "Restore picker did not open");
  app.browserText = pathText(fs::absolute(eePath));
  app.perform(SelectPath);
  require(app.modal == Modal::Question && app.title.find("external EEPROM") != std::string::npos,
          "EEPROM restore did not reach the classic confirmation");
  app.perform(Confirm);
  require(app.busy && app.task.valid(), "EEPROM restore task did not start");
  app.task.wait();
  app.tick();
  require(app.modal == Modal::Question && app.question == Question::Identity &&
              app.title == "Identity mismatch" &&
              app.body.find("490154203310018") != std::string::npos &&
              app.body.find("00511044") != std::string::npos,
          "External EEPROM cross-flash did not open the identity mismatch dialog");
  app.paint(canvas);
  require(std::any_of(app.controls.begin(), app.controls.end(),
                      [](const Hit& h) { return h.id == IdentityWrite; }) &&
              std::any_of(app.controls.begin(), app.controls.end(),
                          [](const Hit& h) { return h.id == IdentityReprovision; }),
          "External EEPROM mismatch dialog lacks identity actions");
  app.perform(Confirm);
  require(!app.busy && app.question == Question::Identity,
          "Generic confirmation bypassed the identity decision");
  app.perform(IdentityWrite);
  require(!app.busy && app.modal == Modal::Question && app.question == Question::Write &&
              app.approved.command == "eeprom" && app.approved.eepromAction == "restore" &&
              app.approved.allowIdentityChange && !app.options.allowIdentityChange &&
              app.approved.approval == hash(ee),
          "Review as-is did not return to the correct one-shot external EEPROM review");
  app.perform(Cancel);
  require(!app.options.allowIdentityChange && app.approved.approval.empty(),
          "EEPROM approval survived cancellation");
  app.output = pathText(dir);
  SnapshotRecord snapshot;
  snapshot.kind = "eeprom-pair";
  snapshot.model = "5110";
  snapshot.trust = "verified-pair";
  snapshot.handset = hash(decode("00511044"));
  std::string manifest = "DCT3-I2C/1 5110 " + std::to_string(ee.size()) + " " + hash(ee) +
                         " " + snapshot.handset + "\n";
  Options captured;
  captured.command = "eeprom";
  captured.eepromAction = "backup";
  captured.request.model = &m;
  captured.cobba = "00511044";
  captured.storeRoot = root;
  captured.output = dir / "new-EEPROM-pair";
  saveNew(captured.output / "A.bin", ee);
  saveNew(captured.output / "B.bin", ee);
  saveText(captured.output / "pair.txt", manifest);
  auto result = recordCapture(captured, "00511044", {});
  require(store.identities("00511044").size() == 1 &&
              store.boardIdentity("00511044").imei == rec.imei,
          "Capturing a donor image changed the target identity before review");
  auto saved = store.snapshots("00511044");
  require(result.capturedBase.empty() && result.stored && result.captureOwner == "00511044" && !saved.empty() &&
              saved.back().kind == "eeprom-pair" && !snapshotUsableAsBase(saved.back()) &&
              store.recipes().empty(), "External backup overwrote NOR Base or created a recipe");
  auto snapId = saved.back().id;
  app.perform(StoreProfiles);
  auto node = std::find_if(app.treeNodes.begin(), app.treeNodes.end(), [&](const auto& n) {
    return n.kind == LibraryKind::Snapshot && n.id == snapId && n.owner == "00511044";
  });
  require(node != app.treeNodes.end(), "Missing stored EEPROM backup");
  app.perform(TreeRow, int(node - app.treeNodes.begin()));
  app.perform(TreeWriteSnapshot);
  require(!app.busy && app.modal == Modal::Question && app.approved.command == "eeprom" &&
              app.approved.eepromAction == "restore" && app.approved.approval == hash(ee) &&
              fs::is_directory(app.approved.files.front()) &&
              reviewEeprom(m, app.approved.files.front()).handsetBound &&
              app.options.files.empty(), "Library EEPROM pair lost binding or entered NOR workflow");
  const auto selected = app.approved.files.front();
  app.perform(Confirm);
  require(app.busy, "EEPROM pair review did not check the identity");
  app.task.wait();
  app.tick();
  require(app.modal == Modal::Question && app.question == Question::Identity,
          "A bound EEPROM pair skipped the identity decision");
  app.perform(IdentityReprovision);
  require(!app.busy && app.modal == Modal::Question && app.question == Question::Write &&
              app.focus == Cancel && !app.approved.allowIdentityChange &&
              app.approved.source == selected && app.approved.files.size() == 1 &&
              app.approved.files.front() != selected && app.approved.approval != hash(ee),
          "Re-provisioning must keep the original pair and review the new EEPROM copy");
  auto prepared = readFile(app.approved.files.front());
  require(hash(prepared) == app.approved.approval &&
              decodeEepromIdentity(m, prepared).imei == rec.imei &&
              readFile(selected / "A.bin") == ee && readFile(selected / "B.bin") == ee,
          "Re-provisioning replaced the wrong identity or changed the paired source");
  app.perform(Cancel);
}

void testViewerWorkspace(const fs::path& dir) {
  auto root = dir / "viewer-store";
  Store store(root);
  store.init();
  store.ensureBoard("00821042", "8210", "NSM-3", "user-asserted");
  const auto& m = modelOf("8210");
  auto source = image_fixture::make();
  auto id = buildIdentity(m, "490154203310018", decode("00821042"));
  provisionRom6Image(source, m, id, "12345", "OLDSER123");
  ImageRepairOptions repair;
  repair.checksums = true;
  repair.securityCode = true;
  source = repairImage(m, source, repair).data;
  require(analyzeImage(m, source).ok(), "Desktop viewer fixture is checksum-clean");
  IdentityRecord rec;
  rec.imei = "490154208210015";
  rec.originalImei = "490154208210015";
  rec.seccode = "54321";
  rec.serial = "NEWSER123";
  rec.source = "user-asserted";
  rec.provenance["imei"] = "user-asserted";
  store.addIdentity("00821042", rec);
  auto recipeSource = dir / "viewer-recipe.fls";
  saveNew(recipeSource, source);
  LibraryImportOptions lib;
  lib.model = &m;
  lib.kind = "firmware";
  lib.name = "viewer-recipe";
  auto recipe = importLibraryAsset(store, recipeSource, lib);
  SnapshotRecord base;
  base.kind = "service-read";
  base.trust = "service-read";
  base.model = "8210";
  base.digest = hash(source);
  base.source = "desktop-test";
  auto baseId = store.addBoardSnapshot("00821042", base, {{"source", "8210.fls", source}});
  Desktop app(parse({"gui", "--port", "emu:8210", "--store", pathText(root)}));
  app.options.output = pathText(dir);
  app.perform(StoreProfiles);
  require(app.modal == Modal::Profiles, "Profile tree did not open for viewer test");
  int board = -1;
  for (int i = 0; i < int(app.treeNodes.size()); ++i)
    if (app.treeNodes[i].kind == LibraryKind::Board && app.treeNodes[i].owner == "00821042") board = i;
  require(board >= 0, "Viewer test board node missing");
  app.perform(TreeRow, board);
  TestCanvas canvas;
  app.paint(canvas);
  auto has = [&](Control want) {
    return std::any_of(app.controls.begin(), app.controls.end(),
                       [want](const Hit& h) { return h.id == want; });
  };
  require(!has(TreeViewSnapshot) && !has(TreeEditSnapshot), "Board exposes snapshot-only commands");
  auto leaf = std::find_if(app.treeNodes.begin(), app.treeNodes.end(),
                           [&](const ProfileNode& n) { return n.kind == LibraryKind::Snapshot &&
                                                              n.id == baseId; });
  require(leaf != app.treeNodes.end(), "Snapshot has no tree entry");
  int index = int(leaf - app.treeNodes.begin());
  app.perform(TreeRow, index);
  app.paint(canvas);
  require(has(TreeViewSnapshot) && !has(TreeEditSnapshot) && !has(TreeComposeSnapshot) &&
              has(TreeWriteSnapshot) && menuOffers(app, 2, TreeEditSnapshot) &&
              !menuOffers(app, 2, TreeDiffSnapshot) && menuOffers(app, 2, TreeComposeSnapshot),
          "The snapshot menu and primary actions do not match the selection");
  app.paint(canvas);
  bool copiedHash = false;
  for (auto h : app.controls)
    if (h.id == TextValue && app.textValues.at(h.v) == base.digest) {
      app.press(canvas, h.box.x + 5, h.box.y + 7);
      app.release(canvas, h.box.x + 5, h.box.y + 7);
      copiedHash = app.copyText() == base.digest;
      break;
    }
  require(copiedHash, "Selecting a wrapped checksum did not copy all 64 digits");
  app.key(Key::Other, "a", true);
  require(app.copyText().find("SHA-256\t" + base.digest) != std::string::npos,
          "Copying the entire record omitted a stored checksum");
  app.perform(TreeRow, index);
  app.key(Key::Enter);
  require(app.modal == Modal::MemoryView && app.memorySnapshotId == baseId,
          "Enter did not directly open the selected snapshot");
  app.perform(Cancel);
  app.perform(TreeRow, board);
  // View snapshot: tree fields, selection and synchronized hex highlight.
  app.perform(TreeViewSnapshot);
  require(app.modal == Modal::Popup && app.owner == TreeSnapshotPick &&
              app.items.size() == 1,
          "View snapshot did not list stored snapshots");
  app.perform(Choice, 0);
  require(app.modal == Modal::MemoryView && app.memoryOwner == "00821042" &&
              !app.memoryFields.empty() && app.memorySel == 0,
          "View snapshot did not open the decoded viewer");
  int imeiIndex = -1, cksIndex = -1;
  for (int i = 0; i < int(app.memoryFields.size()); ++i) {
    if (app.memoryFields[i].name == "IMEI BCD") imeiIndex = i;
    if (app.memoryFields[i].name.find("checksum") != std::string::npos && cksIndex < 0)
      cksIndex = i;
  }
  require(imeiIndex >= 0 && cksIndex >= 0,
          "In-flash viewer lacks identity or checksum fields");
  require(app.memoryFields[imeiIndex].origin == "service-read",
          "Viewer did not propagate snapshot service-read provenance");
  bool hasDecodedCobba = false;
  for (const auto& f : app.memoryFields)
    if (f.name == "COBBA" && f.value == "00821042" && f.origin == "derived")
      hasDecodedCobba = true;
  require(hasDecodedCobba, "Viewer did not decode COBBA from snapshot context");
  app.perform(MemoryRow, imeiIndex);
  canvas = TestCanvas{};
  app.paint(canvas);
  uint32_t expectedStart = (app.memoryFields[imeiIndex].start / 16) * 16;
  require(app.memorySel == imeiIndex && app.memoryHexStart == expectedStart &&
              !app.memoryHexLines.empty() &&
              std::any_of(canvas.fills.begin(), canvas.fills.end(),
                          [](const auto& f) { return f.second == 0xcfe0ff; }) &&
              std::any_of(canvas.texts.begin(), canvas.texts.end(), [](const std::string& t) {
                return t.find(" |") != std::string::npos && t.size() > 20;
              }),
          "Viewer field selection did not synchronize the hex pane highlight");
  app.key(Key::Down);
  require(app.memorySel == std::min(imeiIndex + 1, int(app.memoryFields.size()) - 1),
          "Viewer Down key did not change field selection");
  app.perform(MemoryRow, cksIndex);
  app.paint(canvas);
  require(app.memoryHexStart == (app.memoryFields[cksIndex].start / 16) * 16,
          "Viewer selection did not move the hex pane to the checksum field");
  app.key(Key::Home, "", true);
  app.paint(canvas);
  const auto beforeLog = app.logFromEnd;
  const auto beforeFields = app.memoryTop;
  app.mouse(canvas, app.memoryHexRect.x + 5, app.memoryHexRect.y + 5);
  app.wheel(1);
  require(app.memoryHexStart == 3u * app.memoryColumns && app.memoryTop == beforeFields &&
              app.logFromEnd == beforeLog, "Hex wheel moved another pane");
  app.key(Key::End, "", true);
  app.paint(canvas);
  require(app.memoryHexLines.size() <= size_t(app.memoryHexRows) &&
              app.memoryHexStart + app.memoryHexLines.size() * app.memoryColumns >= app.memoryData.size(),
          "Hex pane failed to reach the end of the snapshot");
  app.perform(Cancel);
  require(app.modal == Modal::Profiles, "Closing the viewer did not return to the profile tree");
  // Edit copy: staged preview, source blob unchanged, new snapshot and history event.
  app.perform(TreeEditSnapshot);
  app.perform(Choice, 0);
  require(app.modal == Modal::MemoryEdit && app.memoryEditForm.imei == "490154203310018" &&
              app.memoryEditForm.seccode == "12345" && app.memoryEditForm.cobba == "00821042",
          "Edit copy did not prefill the semantic editor");
  app.memoryEditForm.imei = "490154208210015";
  app.memoryEditForm.originalImei = "490154208210015";
  app.memoryEditForm.seccode = "54321";
  app.memoryEditForm.serial = "NEWSER123";
  std::array<uint8_t, 24> slotBytes{};
  for (size_t i = 0; i < slotBytes.size(); ++i) slotBytes[i] = uint8_t(i * 5 + 3);
  app.memoryEditForm.simlockSlot =
      "2:" + encode(View(slotBytes.data(), slotBytes.size()));
  app.perform(MemoryEditPreview);
  require(app.memoryEditPreviewed && app.memoryEditError.empty() &&
              app.memoryEditResult.diff.identityChanged && !app.memoryEditResult.data.empty() &&
              std::any_of(app.memoryEditResult.changes.begin(),
                          app.memoryEditResult.changes.end(), [](const std::string& c) {
                            return c.find("SIMlock pair 2") != std::string::npos;
                          }),
          "Semantic edit preview failed: " + app.memoryEditError);
  canvas = TestCanvas{};
  app.paint(canvas);
  require(has(MemoryEditPreview) && has(MemoryEditSave) && has(MemoryEditSimlock) &&
              std::any_of(canvas.texts.begin(), canvas.texts.end(), [](const std::string& t) {
                return t.find("IMEI 490154203310018 -> 490154208210015") != std::string::npos;
              }),
          "Edit dialog did not show the preview diff before saving");
  app.focus = MemoryEditSerial;
  app.clipboard(ClipboardAction::SelectAll);
  app.paste("NEWSER123");
  app.paint(canvas);
  require(!app.memoryEditPreviewed && !has(MemoryEditSave), "Paste left an old edit preview valid");
  app.perform(MemoryEditPreview);
  app.perform(MemoryEditSave);
  require(app.modal == Modal::Profiles, "Save as snapshot did not return to the tree");
  auto snaps = store.snapshots("00821042");
  require(snaps.size() == 2 && snaps.back().kind == "edited-copy" &&
              snaps.back().writeScope == "eeprom" &&
              snaps.back().source == baseId && snaps.back().digest != base.digest,
          "Edited output was not stored as a linked board snapshot");
  require(store.readBlob(base.digest) == source &&
              inspectRom6Identity(m, store.readBlob(snaps.back().digest)).imei ==
                  "490154208210015",
          "Edited snapshot changed the source blob or has the wrong identity");
  bool savedFile = false;
  for (const auto& e : fs::directory_iterator(dir / "8210-NSM-3_00821042"))
    if (e.path().filename().string().ends_with("_NOR-edited.fls") &&
        readFile(e.path()) == store.readBlob(snaps.back().digest))
      savedFile = true;
  require(savedFile, "Edited output file was not written as a new file");
  bool historyEdit = false;
  for (const auto& e : fs::directory_iterator(root / "boards" / "00821042" / "history")) {
    auto bytes = readFile(e.path());
    auto ev = parseJson(std::string(bytes.begin(), bytes.end()));
    if (ev["type"].stringOr() == "edit" && ev["source_snapshot"].stringOr() == baseId &&
        ev["snapshot"].stringOr() == snaps.back().id)
      historyEdit = true;
  }
  require(historyEdit, "Edit history event was not linked to the source and new snapshot");
  // Diff with: compare the source snapshot against the edited copy.
  for (int i = 0; i < int(app.treeNodes.size()); ++i)
    if (app.treeNodes[i].kind == LibraryKind::Board && app.treeNodes[i].owner == "00821042") board = i;
  app.perform(TreeRow, board);
  app.perform(TreeDiffSnapshot);
  require(app.modal == Modal::Popup && app.treeSnapshotList.size() == 2,
          "Diff with did not list both board snapshots");
  int first = -1, second = -1;
  for (int i = 0; i < int(app.treeSnapshotList.size()); ++i) {
    if (app.treeSnapshotList[i].id == baseId) first = i;
    if (app.treeSnapshotList[i].id == snaps.back().id) second = i;
  }
  require(first >= 0 && second >= 0, "Diff snapshot picker lost a snapshot");
  app.perform(Choice, first);
  require(app.modal == Modal::Popup && app.owner == TreeSnapshotPick,
          "Diff with did not ask for the second snapshot");
  require(app.treeSnapshotList.size() == 1 && app.treeSnapshotList[0].id == snaps.back().id,
          "Second snapshot selection should omit the first snapshot");
  app.perform(Choice, 0);
  canvas = TestCanvas{};
  app.paint(canvas);
  require(app.modal == Modal::MemoryDiff && app.memoryDiff.identityChanged &&
              !app.memoryDiff.ranges.empty() &&
              std::any_of(canvas.texts.begin(), canvas.texts.end(), [](const std::string& t) {
                return t.find("Identity changes") != std::string::npos;
              }) &&
              std::any_of(canvas.texts.begin(), canvas.texts.end(), [](const std::string& t) {
                return t.find("490154203310018 -> 490154208210015") != std::string::npos;
              }),
          "Diff modal did not show changed ranges and identity delta");
  app.perform(Cancel);
  require(app.modal == Modal::Profiles, "Closing the diff did not return to the tree");
  auto editedId = snaps.back().id;
  // Compose snapshot: feed the edited snapshot into board composition.
  for (int i = 0; i < int(app.treeNodes.size()); ++i)
    if (app.treeNodes[i].kind == LibraryKind::Board && app.treeNodes[i].owner == "00821042") board = i;
  app.perform(TreeRow, board);
  app.perform(TreeComposeSnapshot);
  require(app.modal == Modal::Popup && app.treeSnapshotList.size() == 2,
          "Compose snapshot did not list stored snapshots");
  int composedChoice = -1;
  for (int i = 0; i < int(app.treeSnapshotList.size()); ++i)
    if (app.treeSnapshotList[i].id == editedId) composedChoice = i;
  require(composedChoice >= 0, "Compose snapshot picker lost the edited snapshot");
  app.perform(Choice, composedChoice);
  require(app.modal == Modal::Popup && app.owner == TreeRecipePick &&
              app.items.size() == 1,
          "Compose snapshot did not continue to recipe selection");
  app.perform(Choice, 0);
  auto composedSnaps = store.snapshots("00821042");
  require(composedSnaps.size() == 3 &&
              composedSnaps.back().kind == "composed-target" &&
              readFile(recipeSource) == source,
          "Edited snapshot did not feed board composition");
  bool composeHistory = false;
  for (const auto& e : fs::directory_iterator(root / "boards" / "00821042" / "history")) {
    auto bytes = readFile(e.path());
    auto ev = parseJson(std::string(bytes.begin(), bytes.end()));
    if (ev["type"].stringOr() == "compose" &&
        ev["source_snapshot"].stringOr() == editedId &&
        ev["recipe"].stringOr() == recipe.id)
      composeHistory = true;
  }
  require(composeHistory, "Compose from snapshot event was not linked to the source snapshot");
  // Write snapshot: export the edited snapshot as a normal write-review input.
  app.perform(StoreProfiles);
  require(app.modal == Modal::Profiles, "Tree did not reopen for write snapshot flow");
  for (int i = 0; i < int(app.treeNodes.size()); ++i)
    if (app.treeNodes[i].kind == LibraryKind::Board && app.treeNodes[i].owner == "00821042") board = i;
  store.ensureBoard("00511042", "5110", "NSE-1", "user-asserted");
  auto selectBoard = [&](std::string_view cobba) {
    auto node = std::find_if(app.treeNodes.begin(), app.treeNodes.end(), [&](const auto& n) {
      return n.kind == LibraryKind::Board && n.owner == cobba;
    });
    require(node != app.treeNodes.end(), "Handset missing from library");
    app.perform(TreeRow, int(node - app.treeNodes.begin()));
  };
  app.perform(TreeRefresh);
  selectBoard("00511042");
  app.perform(TreeActivate);
  app.perform(StoreProfiles);
  selectBoard("00821042");
  app.source = "board://00511042/old-backup";
  app.options.recipe = "previous-recipe";
  app.options.target.scope = Scope::Full;
  app.options.target.custom = true;
  app.perform(TreeWriteSnapshot);
  int writeChoice = -1;
  for (int i = 0; i < int(app.treeSnapshotList.size()); ++i)
    if (app.treeSnapshotList[i].id == editedId) writeChoice = i;
  require(writeChoice >= 0, "Write snapshot picker lost the edited snapshot");
  app.perform(Choice, writeChoice);
  require(app.modal == Modal::Closed && app.options.files.size() == 1 &&
              fs::is_regular_file(app.options.files.front()) &&
              readFile(app.options.files.front()) == store.readBlob(snaps.back().digest),
          "Edited snapshot did not load into the normal write review input");
  require(app.activeBoard == "00821042" && app.options.cobba == app.activeBoard &&
              &app.model() == &modelOf("8210") && app.options.recipe.empty() &&
              app.options.target.scope == Scope::Eeprom && !app.options.target.custom &&
              !app.source.starts_with("board://00511042/"),
          "Preparing a settings edit lost its scope or retained the previous target or recipe");
  app.perform(StoreProfiles);
  selectBoard("00511042");
  app.perform(TreeActivate);
  require(app.options.files.empty(), "A staged snapshot leaked to the next handset");
}

void testIdentityPrompt(const fs::path& dir) {
  auto root = dir / "identity-store";
  Store store(root);
  store.init();
  store.ensureBoard("00821042", "8210", "NSM-3", "user-asserted");
  IdentityRecord rec;
  rec.imei = "490154208210015";
  rec.originalImei = "490154208210015";
  rec.seccode = "12345";
  rec.source = "user-asserted";
  rec.provenance["imei"] = "user-asserted";
  store.addIdentity("00821042", rec);
  auto& m = modelOf("8210");
  auto donor = image_fixture::make();
  auto donorId = buildIdentity(m, "490154203210010", decode("00160010"));
  provisionRom6Image(donor, m, donorId, "12345");
  ImageRepairOptions repair;
  repair.checksums = true;
  donor = repairImage(m, donor, repair).data;
  require(analyzeImage(m, donor).ok(), "Donor fixture is checksum-clean");
  image_fixture::put16(donor, m.calibCksum - Base, m.calibStale);
  auto donorPath = dir / "identity-donor.fls";
  saveNew(donorPath, donor);
  auto o = parse({"write", "--fast", "--model", "8210", "--port", "COM1", "--scope", "full",
                  "--custom", "--overwrite-eeprom", "--store", pathText(root), "--cobba",
                  "00821042", pathText(donorPath)});
  Desktop app(parse({"gui", "--port", "COM1", "--store", pathText(root)}));
  app.options = o;
  app.port = "COM1";
  app.output = pathText(dir / "identity-prompt-out.fls");
  app.options.request.overwrite = true;
  app.perform(Write);
  require(app.busy && app.task.valid(), "Identity prompt write task did not start");
  app.task.wait();
  app.tick();
  require(app.modal == Modal::Question && app.question == Question::Identity &&
              app.title == "Identity mismatch" &&
              app.body.find("490154203210010") != std::string::npos,
          "Identity mismatch did not open the explicit prompt");
  TestCanvas canvas;
  app.paint(canvas);
  require(std::any_of(app.controls.begin(), app.controls.end(),
                      [](const Hit& h) { return h.id == IdentityReprovision; }) &&
              std::any_of(app.controls.begin(), app.controls.end(),
                          [](const Hit& h) { return h.id == IdentityWrite; }),
          "Identity mismatch prompt lacks Re-provision or Write as-is");
  app.perform(IdentityWrite);
  require(app.busy && app.task.valid(), "Write-as-is did not re-enter review");
  app.task.wait();
  app.tick();
  require(app.modal == Modal::Question && app.question != Question::Identity &&
              app.approved.allowIdentityChange,
          "Write-as-is did not preserve the explicit identity override");
  app.perform(Cancel);
  require(app.modal == Modal::Closed && !app.options.allowIdentityChange,
          "Cancel did not clear the one-shot identity override");
  app.port = pathText(dir / "absent");
  app.output = pathText(dir);
  app.perform(Write);
  require(app.busy, "Repeat NOR review did not start");
  app.task.wait();
  app.tick();
  require(app.question == Question::Identity, "A prior donor decision leaked into a new review");
  app.perform(IdentityReprovision);
  require(app.busy, "NOR prepared copy was not reviewed");
  app.task.wait();
  app.tick();
  require(app.modal == Modal::Question && app.question == Question::Write &&
              app.focus == Cancel && !app.approved.allowIdentityChange &&
              app.approved.files.size() == 1 && app.approved.files.front() != donorPath,
          "Re-provisioned NOR was not returned to a fresh non-donor review. " +
          app.title + " " + app.progress + " " + app.body.substr(0, 170));
  auto copy = readFile(app.approved.files.front());
  require(inspectRom6Identity(m, copy).imei == rec.imei && readFile(donorPath) == donor,
          "NOR re-provisioning lost the board identity or modified the source");
  require(copy[m.calibCksum - Base] == uint8_t(m.calibValue >> 8) &&
              copy[m.calibCksum - Base + 1] == uint8_t(m.calibValue),
          "Re-provisioning left a stale stock calibration checksum");
  app.perform(Cancel);

  // Same handset with a different PPM footer. The last service CRC belongs
  // to the old release, and settings unrelated to identity must survive.
  rec.flashCrc = "11223344";
  store.addIdentity("00821042", rec);
  auto updated = copy;
  const auto footer = analyzeImage(m, copy).endOfPpm - Base - 4;
  updated[footer + 1] = 0xff;
  const auto updatePath = dir / "new-release.fls";
  saveNew(updatePath, updated);
  app.perform(ClearFiles);
  app.options.target.custom = true;
  app.drop({updatePath});
  app.task.wait();
  app.tick();
  require(app.modal == Modal::Closed, "Program-only selection prompted about EEPROM");
  app.perform(Mode);
  app.perform(Choice, int(Scope::Full));
  require(app.modal == Modal::Question && app.question == Question::Identity &&
              app.focus == Cancel && app.identityReview.repair == IdentityRepair::FaidOnly &&
              app.body.find("FAID does not match") != std::string::npos,
          "Matching IMEI concealed a stale FAID when selecting full flash");
  app.perform(IdentityWrite);
  require(!app.busy && !app.stagedIdentityDecision.empty() && app.modal == Modal::Closed,
          "Selecting as-is should neither start an operation nor grant a general override");
  app.perform(Write);
  app.task.wait();
  app.tick();
  require(app.question == Question::Write && app.approved.allowIdentityChange &&
              app.approved.approval == hash(updated) && app.stagedIdentityDecision.empty(),
          "As-is selection did not reach a one-shot review of the original bytes");
  app.perform(Cancel);
  reselectFull(app);
  app.perform(IdentityWrite);
  // An edit at the same path must invalidate the one-shot decision.
  updated[footer + 2] ^= 1;
  {
    std::ofstream stream(updatePath, std::ios::binary | std::ios::trunc);
    stream.write(reinterpret_cast<const char*>(updated.data()), updated.size());
  }
  app.perform(Write);
  app.task.wait();
  app.tick();
  require(app.question == Question::Identity && app.identityReview.repair == IdentityRepair::FaidOnly,
          "A changed target inherited an earlier as-is approval");
  app.perform(IdentityReprovision);
  app.task.wait();
  app.tick();
  require(app.question == Question::Write && app.focus == Cancel && !app.approved.allowIdentityChange,
          "FAID update skipped write review or kept a donor override");
  const auto refreshed = readFile(app.approved.files.front());
  require(readFile(updatePath) == updated && refreshed != updated && analyzeImage(m, refreshed).ok(),
          "FAID repair modified the input or damaged checksums");
  uint32_t payload = 0;
  require(locateRom6Identity(View(refreshed).subspan(m.settings - Base), payload),
          "Updated FAID lost the identity block");
  const auto pos = m.settings - Base + payload;
  const auto expected = buildIdentity(m, rec.imei, decode("00821042"),
                                      View(updated).subspan(footer, 4));
  require(std::equal(expected.faid.begin(), expected.faid.end(), refreshed.begin() + pos + 0x14),
          "FAID used the old service CRC or rejected a seed with one FF byte");
  for (size_t i = 0; i < refreshed.size(); ++i) {
    if (refreshed[i] == updated[i]) continue;
    require((i >= pos + 0x14 && i < pos + 0x20) ||
                (i >= pos + Rom6IdentitySecCsumOff && i < pos + Rom6IdentitySecCsumOff + 4),
            "FAID-only repair changed unrelated settings or program bytes");
  }
  app.perform(Cancel);
  reselectFull(app);
  require(app.modal == Modal::Closed, "Valid FAID with a different last service CRC prompted");

  // A release without an EEPROM frame needs a real calibration source.
  auto factory = updated;
  std::fill(factory.begin() + (m.settings - Base), factory.end(), 0xff);
  const auto factoryPath = dir / "factory-empty.fls";
  saveNew(factoryPath, factory);
  app.perform(ClearFiles);
  app.options.target.scope = Scope::Full;
  app.options.target.custom = true;
  app.source.clear();
  app.drop({factoryPath});
  app.task.wait();
  app.tick();
  require(app.question == Question::Identity && !app.identityReview.canProvision(),
          "An empty settings partition offered to invent calibration without a Base");
  app.perform(Cancel);
  SnapshotRecord snapshot;
  snapshot.kind = "nor-pair";
  snapshot.trust = "verified-pair";
  snapshot.setProfile(m);
  snapshot.chip = hex(exampleChip(m).id, 8);
  snapshot.digest = hash(copy);
  const auto saved = store.addBoardSnapshot("00821042", snapshot,
                                             {{"A", "A.fls", copy}, {"B", "B.fls", copy}});
  app.source = boardSnapshotReference("00821042", saved);
  reselectFull(app);
  require(app.question == Question::Identity &&
              app.identityReview.repair == IdentityRepair::SavedEeprom,
          "Empty EEPROM with a verified handset backup did not offer saved settings");
  app.perform(IdentityReprovision);
  require(app.modal == Modal::Closed && !app.busy && readFile(app.options.files.front()) == refreshed &&
              readFile(factoryPath) == factory,
          "Saved EEPROM did not restore the original settings with an updated FAID");

  // With the original settings unchanged, only Fast will rewrite the stale FAID.
  if (app.options.fast) app.perform(FastWrite);
  app.perform(ClearFiles);
  app.options.target.scope = Scope::Full;
  app.options.target.custom = true;
  app.drop({updatePath});
  app.task.wait();
  app.tick();
  require(app.modal == Modal::Closed, "Differential write prompted for unchanged EEPROM");
  app.perform(FastWrite);
  require(app.modal == Modal::Question && app.question == Question::Identity &&
              app.identityReview.repair == IdentityRepair::FaidOnly,
          "Switching to Fast did not review newly included EEPROM");
  app.perform(Cancel);

  app.perform(ClearFiles);
  app.options.target.scope = Scope::Program;
  app.options.target.custom = true;
  app.options.target.bounds.end = m.end();
  const auto shortPatch = dir / "short-mcu.bin";
  saveNew(shortPatch, Bytes(128, 0x5a));
  app.drop({shortPatch});
  app.task.wait();
  app.tick();
  require(app.modal == Modal::Closed, "Short MCU patch triggered an EEPROM choice");
  app.drop({donorPath});
  app.task.wait();
  app.tick();
  require(app.modal == Modal::Question && app.question == Question::Identity &&
              app.body.find("settings area") != std::string::npos &&
              !app.identityReview.canProvision(),
          "Extended program range missed the identity warning or offered to overwrite program data");
  app.perform(Cancel);
}

void testDialogNavigation(const fs::path& dir) {
  Options opt;
  opt.storeRoot = dir / "menus";
  opt.request.model = &modelOf("5110");
  Desktop app(opt);
  TestCanvas canvas;
  app.resize(MinW, MinH);
  auto box = [&](Control id, int value = 0) {
    canvas = {};
    app.paint(canvas);
    auto hit = std::find_if(app.controls.begin(), app.controls.end(),
                            [&](const Hit& h) { return h.id == id && h.v == value; });
    require(hit != app.controls.end(), "Missing control " + std::to_string(int(id)));
    return hit->box;
  };
  auto click = [&](Control id, int value = 0) {
    auto rect = box(id, value);
    app.press(canvas, rect.x + rect.w / 2, rect.y + rect.h / 2);
    app.release(canvas, rect.x + rect.w / 2, rect.y + rect.h / 2);
  };
  auto copyValue = [&](const std::string& original) {
    app.paint(canvas);
    for (auto h : app.controls)
      if (h.id == TextValue && app.textValues.at(h.v) == original) {
        click(TextValue, h.v);
        require(app.copyText() == original, "Clipped text reached the clipboard");
        return;
      }
    throw Error("No selectable row for long text");
  };
  Store powers(opt.storeRoot);
  powers.init();
  auto mainPort = box(Port);
  const auto choosePower = [&](Power setup) {
    click(PowerList);
    require(app.items.at(size_t(setup)).title == powerName(setup), "Wrong power setup label");
    click(Choice, int(setup));
    require(!app.emulated() && app.options.request.power == setup, "Power choice lost");
  };
  choosePower(Power::DualRelay);
  require(cutsSupply(app.options.request.power), "Coupled battery relay must cold-start");
  choosePower(Power::RelayOnly);
  require(app.options.request.power == Power::RelayOnly &&
              Desktop(opt).options.request.power == Power::RelayOnly, "Relay-only setup lost");
  auto manual = parse({"gui", "--power", "button", "--store", pathText(opt.storeRoot)});
  require(Desktop(manual).options.request.power == Power::Button,
          "A stored setup overrode an explicit power choice");
  choosePower(Power::Button);
  require(app.options.request.power == Power::Button, "Manual power selection");
  choosePower(Power::BatteryRelay);
  require(app.options.request.power == Power::BatteryRelay, "Battery + relay selection");
  for (auto state : {PowerPrompt::SwitchOff, PowerPrompt::PressPower, PowerPrompt::StartingService,
                     PowerPrompt::HoldingPower, PowerPrompt::SavingSettings,
                     PowerPrompt::ReleaseAfterReset}) {
    app.busy = true;
    app.powerPrompt = state;
    if (state == PowerPrompt::SavingSettings) {
      app.paint(canvas);
      require(std::none_of(app.controls.begin(), app.controls.end(), [](const Hit& h) {
                return h.id == Stop || h.id == ReleasePower;
              }), "Save wait presented a way to cut power");
    } else (void)box(state == PowerPrompt::ReleaseAfterReset ? ReleasePower : Stop);
    const auto text = state == PowerPrompt::SwitchOff ? "WAIT" :
                      state == PowerPrompt::PressPower ? "ARMED" :
                      state == PowerPrompt::SavingSettings ? "Identity verified" :
                      state == PowerPrompt::ReleaseAfterReset ? "Reset reported" :
                      state == PowerPrompt::HoldingPower ? "Phone restarted" : "Starting the phone";
    require(std::any_of(canvas.texts.begin(), canvas.texts.end(),
                        [=](const auto& line) { return line.starts_with(text); }),
            "Power prompt lost its visible instructions");
    require(std::none_of(app.controls.begin(), app.controls.end(),
                         [](const Hit& h) { return h.id == Write || h.id == PowerList; }),
            "Background controls active while waiting for power");
    if (state == PowerPrompt::ReleaseAfterReset)
      require(std::find(canvas.texts.begin(), canvas.texts.end(), "Release charger") !=
                  canvas.texts.end(),
              "Fitted battery prompt obscured which relay would be released");
    app.busy = false;
    app.powerPrompt = PowerPrompt::None;
  }
  for (auto dropdown : {Phone, Mode, PortList, PowerList}) {
    auto control = box(dropdown == PortList ? Port : dropdown);
    click(dropdown);
    app.paint(canvas);
    require(app.modal == Modal::Popup && app.pop.x == control.x &&
                app.pop.y == control.y + control.h && app.pop.w >= control.w,
            "Dropdown detached from the input after painting");
    app.resize(1180, 724);
    app.paint(canvas);
    require(app.pop.x == control.x && app.pop.y == control.y + control.h &&
                (dropdown != PortList || app.pop.w == control.w + 20 + 1180 - MinW),
            "Resizing detached a dropdown or left a stale port width");
    app.key(Key::Escape);
    app.resize(MinW, MinH);
  }
  std::string clipboard;
  app.copySelection = [&] { clipboard = app.copyText(); };
  app.requestPaste = [&] { app.paste(clipboard); };
  click(FlashLayout);
  require(app.modal == Modal::FlashLayout, "Missing layout editor");
  const auto fitted = box(FlashCapacity);
  click(FlashCapacity);
  app.paint(canvas);
  require(app.modal == Modal::Popup && app.pop.x == fitted.x && app.pop.y == fitted.y + fitted.h,
          "Fitted NOR list opened away from its control");
  auto four = std::find_if(app.items.begin(), app.items.end(), [](const Item& item) {
    return item.v == 4;
  });
  require(four != app.items.end(), "Fitted capacity missing");
  app.perform(Choice, int(four - app.items.begin()));
  click(FlashA21);
  click(FlashFlat);
  click(FlashMcu);
  app.paste("0x210001");
  click(FlashPpm);
  app.paste("42ef19");
  click(FlashLast);
  app.paste("41FFFF");
  click(FlashApply);
  require(app.modal == Modal::Info && app.model().mib == 1, "Invalid layout changed live settings");
  app.key(Key::Escape);
  click(FlashLast);
  app.paste("57ffff");
  click(FlashApply);
  require(app.modal == Modal::Closed && app.model().mib == 4 && app.model().invertedA21() &&
              app.options.target.custom && app.options.target.bounds.ppm == 0x42ef19 &&
              app.options.target.bounds.end == 0x580000 && app.last == "5FFFFF",
          "Flash layout lost capacity, mapping or boundaries");
  click(Region, 1);
  require(app.first == "210001" && app.last == "42EF18", "MCU map ignored manual limits");
  click(Region, 2);
  require(app.first == "42EF19" && app.last == "57FFFF", "PPM map ignored manual limits");
  click(FlashLayout);
  click(FlashDefaults);
  app.key(Key::Escape);
  require(app.model().mib == 4, "Cancel committed a draft flash layout");
  click(FlashLayout);
  click(FlashDefaults);
  click(FlashApply);
  require(&app.model() == &modelOf("5110") && !app.options.target.bounds.specified() &&
              !app.options.target.custom && app.last == "2FFFFF",
          "Restore defaults left a custom program area or fitted NOR");
  app.key(Key::F10);
  require(app.owner == Menu && app.menuIndex == 0, "F10 did not open File");
  app.key(Key::Escape);
  require(box(VerifyFull).x + box(VerifyFull).w <= box(Simulate).x, "Verify overlaps Simulate");
  click(Menu, 1);
  auto menu = app.pop;
  require(std::any_of(app.items.begin(), app.items.end(), [](const Item& item) {
            return item.id == WakePhone && item.title.find("FBUS") != std::string::npos;
          }), "FBUS charge wake missing from the Phone menu");
  auto item = std::find_if(app.items.begin(), app.items.end(),
                           [](const Item& i) { return i.id == SerialMemoryMenu; });
  require(item != app.items.end(), "EEPROM menu missing");
  const int row = int(item - app.items.begin());
  auto entry = box(Choice, row);
  app.mouse(canvas, entry.x + 4, entry.y + 4);
  app.submenuAt = {};
  app.tick();
  require(app.parentMenu && app.owner == SerialMemoryMenu, "Hover did not open the submenu");
  app.resize(1180, 724);
  app.paint(canvas);
  require(app.pop.x + app.pop.w < app.w && app.pop.y + app.pop.h < app.h &&
              app.pop.x >= app.parentMenu->box.x + app.parentMenu->box.w - 3,
          "Resize left the submenu detached or offscreen");
  app.resize(MinW, MinH);
  app.paint(canvas);
  app.key(Key::Left);
  click(Choice, row);
  require(app.parentMenu && app.owner == SerialMemoryMenu && app.pop.x >= menu.x + menu.w - 3 &&
              app.pop.y == entry.y && box(ParentChoice, row).x == entry.x,
          "EEPROM submenu detached from its parent");
  app.key(Key::Left);
  require(!app.parentMenu && app.owner == Menu && app.highlight == row,
          "Left arrow did not restore parent selection");
  app.key(Key::Right);
  app.key(Key::Escape);
  require(app.modal == Modal::Popup && app.owner == Menu, "Escape dropped both menu levels");
  app.key(Key::Escape);
  require(app.modal == Modal::Closed, "Menu did not close");
  app.key(Key::Other, "L", true);
  require(app.modal == Modal::Profiles, "Library shortcut");
  click(TreeAddHandset);
  auto intake = box(ThModel);
  click(ThModel);
  app.paint(canvas);
  require(app.modal == Modal::Popup && app.owner == ThModel && app.pop.x == intake.x &&
              app.pop.y == intake.y + intake.h, "Add handset model dropdown detached");
  auto modelRow = std::find_if(app.items.begin(), app.items.end(), [](const Item& item) {
    return item.title.starts_with("8210");
  });
  require(modelRow != app.items.end(), "Missing alternate handset profile");
  app.perform(Choice, int(modelRow - app.items.begin()));
  require(app.modal == Modal::TreeHandset && app.handsetForm.model == &modelOf("8210") &&
              &app.model() == &modelOf("5110"), "Intake model picker changed main target");
  click(ThLabel);
  app.paste("Work");
  app.key(Key::Space, " ");
  app.paste("phone");
  require(app.handsetForm.label == "Work phone" && !app.handsetForm.sramFailed,
          "Space in a handset label changed SRAM settings");
  app.perform(Cancel);
  app.perform(Cancel);
  app.perform(Service);
  auto a = box(SvcLibraryIdentity), b = box(SvcFbus);
  require(a.x + a.w <= b.x || b.x + b.w <= a.x || a.y + a.h <= b.y || b.y + b.h <= a.y,
          "Service controls overlap");
  app.perform(SvcLibraryIdentity);
  require(app.modal == Modal::Info, "No identity should show an explanation");
  app.key(Key::Escape);
  require(app.modal == Modal::Service, "Error dialog discarded the parent form");
  app.port = "COM1";
  app.serviceForm.imei = "490154203310018";
  click(SvcWrite);
  require(!app.busy && app.modal == Modal::Question && app.question == Question::Service &&
              app.body.find(app.serviceForm.imei) != std::string::npos,
          "Service write skipped confirmation or did not identify the phone");
  app.key(Key::Escape);
  require(app.modal == Modal::Service && !app.busy && app.serviceForm.imei == "490154203310018",
          "Cancel discarded the service form");
  app.perform(Cancel);
  const std::string longText = "C:\\folder\\é-" + std::string(480, 'x') + ".fls";
  const auto output = box(Output);
  app.press(canvas, output.x + 2, output.y + 4);
  app.paste(longText);
  require(app.copyText() == longText, "Paste into a long path lost characters");
  app.context(canvas, output.x + 10, output.y + 9);
  require(app.textMenu && app.textMenu->canPaste, "Missing context menu on editable text");
  app.key(Key::Enter);
  require(!app.textMenu && clipboard == longText, "Copy menu truncated an editable path");
  clipboard = "clipboard.fls";
  app.clipboard(ClipboardAction::SelectAll);
  app.context(canvas, output.x + 10, output.y + 9);
  app.key(Key::Down);
  app.key(Key::Enter);
  require(app.output == clipboard && !app.textMenu, "Paste menu did not replace the selection");
  app.key(Key::Other, "a", true);
  app.paste("new.fls");
  require(app.output == "new.fls", "Paste did not replace selection");
  app.clipboard(ClipboardAction::SelectAll);
  app.paste("aéΩz");
  app.key(Key::Left);
  app.key(Key::Left, "", false, true);
  app.key(Key::Left, "", false, true);
  require(app.copyText() == "éΩ", "Shift+Left split a UTF-8 character");
  app.context(canvas, output.x + 10, output.y + 9);
  app.key(Key::Enter);
  require(clipboard == "éΩ", "Context menu discarded a partial selection");
  app.paste("xy");
  require(app.output == "axyz", "Paste did not replace just the selected range");
  app.key(Key::Home, "", false, true);
  require(app.copyText() == "axy", "Shift+Home missed the prefix");
  app.key(Key::DeleteKey);
  require(app.output == "z", "Delete did not remove the selected range");
  app.paste("aéΩ");
  app.paint(canvas);
  app.press(canvas, output.x + 5 + 8, output.y + 10);
  app.mouse(canvas, output.x + 5 + 24, output.y + 10);
  app.release(canvas, output.x + 5 + 24, output.y + 10);
  require(app.copyText() == "éΩ", "Mouse drag split a UTF-8 character");
  app.key(Key::Left);
  app.key(Key::End, "", false, true);
  require(app.copyText() == "éΩz", "Shift+End lost characters");
  app.clipboard(ClipboardAction::SelectAll);
  const auto veryLong = std::string(6500, 'x') + "Ω.fls";
  app.paste(veryLong);
  app.paint(canvas);
  app.key(Key::Home);
  app.paint(canvas);
  require(app.copyText() == veryLong && !app.inputStart, "Long field selection was truncated");
  app.clipboard(ClipboardAction::SelectAll);
  app.paste("new.fls");
  app.perform(About);
  app.title = "Example";
  app.body = longText;
  for (int i = 0; i < 70; ++i) app.body += "\nRow " + std::to_string(i);
  copyValue(longText);
  auto paragraph = box(TextValue, 0);
  app.context(canvas, paragraph.x + 5, paragraph.y + 6);
  require(app.textMenu && !app.textMenu->canPaste && app.textMenu->canCopy,
          "Read-only text offered destructive clipboard actions");
  auto menuBox = app.textMenu->box;
  app.press(canvas, menuBox.x + 22, menuBox.y + 14);
  app.release(canvas, menuBox.x + 22, menuBox.y + 14);
  require(clipboard == longText && app.modal == Modal::Info,
          "Wrapped line context menu did not copy the whole value");
  app.key(Key::End);
  copyValue("Row 69");
  app.key(Key::Other, "a", true);
  require(app.copyText() == app.body && app.logFromEnd == 0, "Copy all or dialog scrolling failed");
  app.perform(Cancel);
  require(mainPort.w > 0, "USB port hidden");
  auto file = dir / "test clipboard.fls";
  saveNew(file, image_fixture::make());
  click(ImageFile);
  clipboard = "\"" + pathText(file) + "\"\r\n";
  app.clipboard(ClipboardAction::Paste);
  require(app.busy && app.task.valid(), "Paste of flash image did not start inspection");
  app.task.wait();
  app.tick();
  require(app.options.files.size() == 1 && app.options.files.front() == file &&
              app.copyText() == pathText(file), "Quoted file path failed to round trip");
}

void testSelection() {
  Desktop app({});
  TestCanvas canvas;
  auto box = [&](Control id, int part = 0) {
    app.paint(canvas);
    for (auto& hit : app.controls)
      if (hit.id == id && hit.v == part) return hit.box;
    throw Error("Missing selectable text");
  };
  app.perform(ClearLog);
  app.say("AéB\nsecond line\nthird");
  auto pane = box(LogArea);
  auto x = pane.x, y = pane.y + 8, h = Desktop::LogHeight;
  app.press(canvas, x + 8, y);
  app.mouse(canvas, x + 16, y);
  app.release(canvas, x + 16, y);
  require(app.copyText() == "é", "Selection split a UTF-8 character");
  app.press(canvas, x + 24, y + h);
  app.release(canvas, x + 8, y);
  require(app.copyText() == "éB\nsec", "Backwards multiline selection");
  app.press(canvas, x + 16, y + h, true);
  app.release(canvas, x + 16, y + h);
  require(app.copyText() == "second line", "Double click should copy one line");
  app.key(Key::Other, "a", true);
  require(app.copyText() == "AéB\nsecond line\nthird", "Select entire log");
  app.port = "COM33";
  app.progress = "Selected board " + std::string(128, 'x');
  app.busy = true;
  auto status = box(StatusArea);
  app.press(canvas, status.x, status.y);
  app.release(canvas, status.x, status.y);
  auto before = app.progress;
  app.progress = "new status";
  require(app.copyText() == before, "Lost or truncated the selected live status");
  auto port = box(StatusArea, 1);
  app.press(canvas, port.x + 24, port.y);
  app.release(canvas, port.x + 40, port.y);
  require(app.copyText() == "33", "Status substring selection");
  app.key(Key::Other, "A", true);
  require(app.copyText() == "COM33", "Select complete status field");
  for (int i = 0; i < 3000; ++i) app.say("line " + std::to_string(i));
  pane = box(LogArea);
  app.press(canvas, pane.x, pane.y + 8, true);
  app.release(canvas, pane.x, pane.y + 8);
  auto first = app.copyText();
  app.say("new output");
  app.paint(canvas);
  require(first == "line " + std::to_string(3000 - app.logRows) && app.copyText() == first &&
              app.logFromEnd == 1, "Selection moved when the live log rolled over");
  app.key(Key::Home);
  require(app.logFromEnd == 3000 - app.logRows, "Log Home");
  app.key(Key::End);
  app.say("following");
  require(app.logFromEnd == 0, "End should resume following new messages");
  app.busy = false;
  app.key(Key::F1);
  require(app.modal == Modal::Info && app.title == "Quick start", "Help shortcut");
  app.key(Key::Escape);
  app.perform(ClearLog);
  require(app.copyText().empty(), "Clear retained selected text");
  auto input = box(Port);
  app.press(canvas, input.x + 1, input.y + 1);
  app.release(canvas, input.x + 1, input.y + 1);
  require(app.copyText() == "COM33", "Field copy changed");
}

void pick(Desktop& app, Control id) {
  const auto item = std::find_if(app.items.begin(), app.items.end(),
                                 [id](const Item& entry) { return entry.id == id; });
  require(app.modal == Modal::Popup && item != app.items.end(), "Missing desktop menu entry");
  app.perform(Choice, int(item - app.items.begin()));
}
void openMemory(Desktop& app) {
  app.perform(Menu, 1);
  pick(app, SerialMemoryMenu);
}
void selectInput(Desktop& app, Control op, const fs::path& file) {
  openMemory(app);
  pick(app, op);
  require(app.modal == Modal::Browser && app.owner == op, "No EEPROM file picker");
  app.browserText = pathText(fs::absolute(file));
  app.perform(fs::is_directory(file) ? Folder : SelectPath);
}
void finishOffline(Desktop& app) {
  require(app.busy && app.task.valid(), "Offline task did not start");
  app.task.wait();
  app.tick();
  require(!app.busy && app.lastResult == "Done", "Offline EEPROM task failed: " + app.progress);
}
void test(const fs::path& dir) {
  Options options;
  options.request.port = pathText(dir / "no-device");
  for (const auto& m : models) {
    // Each profile starts in a new workspace. Selecting LCD persists the
    // opt-out for subsequent sessions in that workspace.
    options.storeRoot = dir / ("lcd-default-" + std::string(m.name));
    options.request.model = &m;
    Desktop app(options);
    require(app.lcd() == (m.panel != Panel::None), "Incorrect default LCD state");
    if (app.lcd()) {
      app.perform(Lcd);
      require(!app.lcd(), "LCD opt-out failed");
    }
    openMemory(app);
    if (!m.board.i2c.kib) {
      require(app.modal == Modal::Popup && app.owner == Menu && !app.busy &&
                  std::any_of(app.items.begin(), app.items.end(), [](const auto& item) {
                    return item.id == SerialMemoryMenu && !item.enabled;
                  }), "Serial EEPROM offered on NOR-only model");
      continue;
    }
    if (!m.config) {
      require(app.items.size() == 3 && app.items.front().title.find("8 KiB") != std::string::npos &&
                  app.items[0].id == EeCheck && app.items[1].id == EeRepair &&
                  app.items[2].id == EeProvision, "NME-3 menu must offer only offline actions");
      continue;
    }
    require(app.items.size() == 7 && app.items.front().title.find(
                std::to_string(m.board.i2c.kib) + " KiB") != std::string::npos,
            "Wrong menu capacity");
    for (const auto action : {EeBackup, EeRead, EeCheck, EeRepair, EeProvision,
                              EeVerify, EeRestore})
      require(std::count_if(app.items.begin(), app.items.end(), [action](const Item& item) {
                return item.id == action;
              }) == 1, "Missing EEPROM action");
  }
  const auto& m = modelOf("5110");
  options.request.model = &m;
  options.output = dir;
  options.fast = true;  // The EEPROM menu must not inherit NOR fast-write mode.
  options.request.power = Power::Button;
  Desktop app(options);
  Bytes original(m.board.i2c.bytes());
  for (unsigned i = 0; i < original.size(); ++i) original[i] = uint8_t(i * 13);
  const auto valid = checkEeprom(m, original).corrected;
  const auto pair = dir / "backup";
  require(fs::create_directory(pair), "Cannot make test directory");
  saveNew(pair / "A.bin", valid);
  saveNew(pair / "B.bin", valid);
  saveText(pair / "pair.txt", "DCT3-I2C/1 5110 2048 " + hash(valid) + " " + hash(Bytes{1}) + "\n");
  selectInput(app, EeCheck, pair / "pair.txt");
  finishOffline(app);
  auto damaged = valid;
  damaged[0x3e] ^= 1;
  saveNew(dir / "bad.bin", damaged);
  selectInput(app, EeRepair, dir / "bad.bin");
  finishOffline(app);
  unsigned repaired = 0;
  for (const auto& entry : fs::directory_iterator(dir / "5110-NSE-1_unassigned")) {
    if (!entry.path().filename().string().ends_with("_EEPROM-repair.bin")) continue;
    ++repaired;
    require(readFile(entry.path()) == valid, "Repaired copy incorrect");
  }
  require(repaired == 1 && readFile(dir / "bad.bin") == damaged, "Repair altered the input");
  for (const auto& source : {pair, pair / "pair.txt", pair / "A.bin"}) {
    selectInput(app, EeRestore, source);
    const bool raw = source.filename() == "A.bin";
    const auto& o = app.approved;
    require(app.modal == Modal::Question && !app.busy && o.eepromAction == "restore" &&
                !o.fast && o.request.power == Power::Button && o.request.overwrite &&
                o.files.size() == 1 && o.files.front() == (raw ? source : pair) &&
                o.approval == hash(valid) && app.body.find(o.approval) != std::string::npos &&
                (app.body.find("Raw file") != std::string::npos) == raw,
            "Incorrect whole-chip restore review");
    app.perform(Cancel);
    require(!app.busy && app.approved.approval.empty() && app.modal == Modal::Closed,
            "Cancel retained EEPROM write approval");
  }
}

void testCarEeprom(const fs::path& dir) {
  Options options;
  const auto& m = modelOf("6090");
  options.request.model = &m;
  options.output = dir;
  Desktop app(options);
  app.port.clear();

  TestCanvas canvas;
  auto has = [&](Control id) {
    return std::any_of(app.controls.begin(), app.controls.end(),
                       [id](const Hit& h) { return h.id == id; });
  };
  app.resize(MinW, MinH);
  app.paint(canvas);
  require(has(Phone) && has(EeCheck) && has(EeRepair) && has(EeProvision) &&
              !has(Port) && !has(Identify) && !has(Read) && !has(Backup) && !has(Write) &&
              !has(Verify) && !has(Passthrough) && app.offlineEeprom(),
          "6090 must show file actions instead of station controls");
  for (Control id : {Identify, Read, Backup, Write, Verify, Preflight, Passthrough, Service}) {
    app.perform(id);
    require(!app.busy && app.modal == Modal::Closed && app.lastResult != "Error",
            "6090 accepted an unsupported station shortcut");
  }
  app.perform(Menu, 1);
  auto enabled = [&](Control id) {
    return std::any_of(app.items.begin(), app.items.end(),
                       [id](const Item& item) { return item.id == id && item.enabled; });
  };
  require(enabled(SerialMemoryMenu) && !enabled(Identify) && !enabled(Service),
          "6090 phone menu must keep file operations available");
  app.perform(Cancel);
  auto choosePhone = [&](std::string_view name) {
    app.perform(Phone);
    auto row = std::find_if(app.items.begin(), app.items.end(),
                            [&](const Item& item) { return name == models[item.v].name; });
    require(row != app.items.end(), "Missing phone profile");
    app.perform(Choice, int(row - app.items.begin()));
  };
  choosePhone("6110");
  app.paint(canvas);
  require(has(Port) && has(Identify) && has(Read) && has(Backup) && !has(EeCheck),
          "Switching from 6090 to 6110 must restore the station controls");
  choosePhone("6090");
  app.perform(EeCheck);
  require(app.modal == Modal::Browser && app.owner == EeCheck, "6090 file button did not open");
  app.perform(Cancel);

  // A same-size 6110 repair would alter a different pair of bytes.
  Bytes image(m.board.i2c.bytes());
  for (unsigned i = 0; i < image.size(); ++i) image[i] = uint8_t(13 * i + 7);
  const auto valid = checkEeprom(m, image).corrected;
  auto damaged = valid;
  damaged[0x3c] ^= 1;
  damaged[0x14b] ^= 1;
  const auto input = dir / "d601.bin";
  saveNew(input, damaged);
  selectInput(app, EeRepair, input);
  finishOffline(app);
  fs::path copy;
  for (const auto& file : fs::directory_iterator(dir / "6090-NME-3_unassigned")) {
    if (!file.path().filename().string().ends_with("_EEPROM-repair.bin")) continue;
    require(copy.empty(), "Repair should produce exactly one D601 file");
    copy = file.path();
  }
  require(!copy.empty() && readFile(copy) == valid && readFile(input) == damaged,
          "6090 repair must correct both sums in a new copy");
  selectInput(app, EeCheck, copy);
  finishOffline(app);

  openMemory(app);
  pick(app, EeProvision);
  app.paint(canvas);
  require(app.modal == Modal::EepromProvision && !app.busy, "6090 offline form missing");
  require(has(EepInputBrowse) && has(EepCobba) && has(EepBuild) &&
              !has(EepReadCobba) && !has(EepReadIdentity) && !has(EepFbus),
          "6090 file dialog must not offer physical reads");
  for (Control id : {EepReadCobba, EepReadIdentity, EepFbus, EeRead, EeBackup, EeVerify, EeRestore}) {
    app.perform(id);
    require(!app.busy && !app.eepromForm.fbus && app.modal == Modal::EepromProvision,
            "6090 file dialog accepted an inactive hardware action");
  }
}

void testEepromProvision(const fs::path& dir) {
  const auto& m = modelOf("5110");
  Options options;
  options.request.model = &m;
  options.output = dir;
  Desktop app(options);
  openMemory(app);
  pick(app, EeProvision);
  require(app.modal == Modal::EepromProvision, "EEPROM provision dialog did not open");
  TestCanvas canvas;
  app.paint(canvas);
  auto has = [&](Control id) {
    return std::count_if(app.controls.begin(), app.controls.end(),
                         [id](const Hit& h) { return h.id == id; }) == 1;
  };
  require(has(EepInput) && has(EepInputBrowse) && has(EepImei) && has(EepCobba) &&
              has(EepReadCobba) && has(EepSeccode) && has(EepFlashCrc) && has(EepOutput) &&
              has(EepReadIdentity) && has(EepFbus) && has(EepBuild),
          "EEPROM provision dialog lacks identity fields");
  app.perform(EepFbus);
  require(app.eepromForm.fbus, "EEPROM provision FBUS selector did not enable");
  app.perform(EepFbus);
  require(!app.eepromForm.fbus, "EEPROM provision FBUS selector did not disable");
  app.eepromForm.input = pathText(dir / "browse-start.bin");
  app.perform(EepInputBrowse);
  require(app.modal == Modal::Browser && app.owner == EepInputBrowse,
          "EEPROM file chooser did not open");
  app.browserText.clear();
  app.perform(NewFolder);
  require(app.modal == Modal::Browser && app.error.find("Enter a new folder name") != std::string::npos,
          "New folder without a name should report an error");
  app.browserText = "created-eeprom-folder";
  app.perform(NewFolder);
  const auto created = fs::canonical(dir / "created-eeprom-folder");
  require(fs::is_directory(created) && fs::equivalent(app.folder, created),
          "New folder did not create and enter the folder");
  app.perform(Cancel);
  require(app.modal == Modal::EepromProvision, "Cancel from EEPROM chooser did not return to form");
  app.port.clear();
  app.perform(EepReadIdentity);
  require(!app.busy && app.modal == Modal::Info && app.infoReturn == Modal::EepromProvision &&
              app.lastResult == "Error" &&
              app.progress.find("Select a port") != std::string::npos,
          "EEPROM identity read without a port should stay in the dialog");
  app.perform(Cancel);
  app.perform(EepReadCobba);
  require(!app.busy && app.modal == Modal::Info && app.infoReturn == Modal::EepromProvision &&
              app.lastResult == "Error" &&
              app.progress.find("Select a port") != std::string::npos,
          "EEPROM COBBA read without a port should stay in the dialog");
  app.perform(Cancel);
  Desktop emu(options);
  emu.port = "emu:8210";
  emu.perform(EeProvision);
  emu.perform(EepReadIdentity);
  require(!emu.busy && emu.modal == Modal::Info && emu.infoReturn == Modal::EepromProvision &&
              emu.lastResult == "Error" &&
              emu.progress.find("physical ESP32 bridge") != std::string::npos,
          "EEPROM identity read rejects an emulator port");
  Bytes image(m.board.i2c.bytes());
  for (size_t i = 0; i < image.size(); ++i) image[i] = uint8_t(i * 13u + 5u);
  const auto source = dir / "eeprom-provision-source.bin";
  const auto target = dir / "eeprom-provision-result.bin";
  saveNew(source, image);
  app.eepromForm.input = pathText(source);
  app.eepromForm.imei = "490154208210015";
  app.eepromForm.cobba = "00160010";
  app.eepromForm.seccode = "12345";
  app.eepromForm.output = pathText(target);
  app.perform(EepBuild);
  finishOffline(app);
  const auto cobba = decode("00160010");
  auto id = buildIdentity(m, "490154208210015", View(cobba));
  auto expected = image;
  provisionEeprom(expected, m, id, "12345");
  require(readFile(target) == expected && readFile(source) == image &&
              checkEeprom(m, readFile(target)).changes == 0,
          "Desktop EEPROM provisioning produced an incorrect or damaged image");
}

void testChecksumPrompt(const fs::path& dir) {
  auto good = image_fixture::make();
  auto bad = good;
  bad[0x200100 - 0x200000] ^= 0x5A;  // breaks the MCU checksum
  const auto goodPath = dir / "image-good.fls";
  const auto badPath = dir / "image-bad.fls";
  saveNew(goodPath, good);
  saveNew(badPath, bad);
  auto makeOptions = [&] {
    auto o = parse({"write", "--fast", "--model", "8210", "--port", "COM1", "--scope", "full",
                    "--custom", "--base", pathText(goodPath), pathText(badPath)});
    return o;
  };
  auto waitTask = [](Desktop& app) {
    require(app.busy && app.task.valid(), "Desktop task did not start");
    app.task.wait();
    app.tick();
  };
  {
    Desktop app({});
    app.options = makeOptions();
    app.port = "COM1";
    app.source = pathText(goodPath);
    app.output = pathText(dir / "prompt-fixed.fls");
    app.perform(Write);
    waitTask(app);
    require(app.modal == Modal::Question && app.question == Question::Checksum &&
                app.title == "Image checksum mismatch" &&
                app.body.find("MCU checksum") != std::string::npos,
            "GUI did not prompt on an image checksum mismatch");
    TestCanvas canvas;
    app.paint(canvas);
    require(std::count_if(app.controls.begin(), app.controls.end(),
                          [](const Hit& h) { return h.id == ChecksumFix; }) == 1 &&
                std::count_if(app.controls.begin(), app.controls.end(),
                              [](const Hit& h) { return h.id == ChecksumContinue; }) == 1,
            "Checksum prompt lacks fix/continue choices");
    app.perform(ChecksumFix);
    waitTask(app);
    require(app.modal == Modal::Question && app.question != Question::Checksum &&
                app.approved.fixChecksums && app.approved.approval.size() == 64 &&
                app.body.find("WARNING: Image checksum mismatch") == std::string::npos,
            "Fix checksums did not re-enter the normal write review");
    app.perform(Cancel);
    require(app.modal == Modal::Closed && !app.busy && app.approved.approval.empty(),
            "Cancel after checksum fix kept write approval");
  }
  {
    Desktop app({});
    app.options = makeOptions();
    app.port = "COM1";
    app.source = pathText(goodPath);
    app.output = pathText(dir / "prompt-kept.fls");
    app.perform(Write);
    waitTask(app);
    require(app.modal == Modal::Question && app.question == Question::Checksum,
            "Second GUI checksum prompt missing");
    app.perform(ChecksumContinue);
    waitTask(app);
    require(app.modal == Modal::Question && app.question != Question::Checksum &&
                app.approved.allowChecksumMismatch && !app.approved.fixChecksums &&
                app.body.find("WARNING: Image checksum mismatch") != std::string::npos,
            "Continue anyway did not keep the mismatch warning in write review");
    app.perform(Cancel);
  }
}

void testProvisionIdentity() {
  Completion result;
  // Synthetic fields exercise formatting without embedding a service capture.
  ServiceResult phone;
  phone.imei15 = phone.originalImei = "490154208250763";
  phone.cobba = {0x00, 0xAB, 0x82, 0xF1};
  phone.haveMsid = true;
  phone.msid = {0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xAA, 0xBB, 0xCC};
  phone.flashCrc = {0xA1, 0xB2, 0xC3, 0xD4};
  phone.securityCode = "12345";
  phone.productSerial = "DEMO08210   ";
  applyServiceResult(phone, result);
  require(result.imei == "490154208250763" &&
              result.originalImei == "490154208250763" && result.cobba == "00AB82F1" &&
              result.msid == "00112233445566778899aabbcc" &&
              result.flashCrc == "a1b2c3d4" && result.seccode == "12345" &&
              result.serial == "DEMO08210",
          "Typed service result lost an identity field");
  Completion partial;
  phone.haveMsid = false;
  phone.cobba = {};
  applyServiceResult(phone, partial);
  require(partial.cobba.empty() && partial.msid.empty() && partial.flashCrc.empty(),
          "Unavailable service fields became zero values");

  ProvisionForm form;
  form.imei = "old";
  form.cobba = "old";
  form.seccode = "00000";
  form.serial = "OLDSERIAL";
  applyProvisionIdentity(form, result);
  require(form.imei == result.imei && form.originalImei == result.originalImei &&
              form.cobba == result.cobba &&
              form.seccode == "12345" && form.serial == "DEMO08210",
          "Provision identity fields are prepopulated");
  Completion invalid;
  invalid.imei = "000000000000000";
  invalid.originalImei = "490154208250764";
  invalid.seccode = "?????";
  invalid.serial = "????????";
  const auto saved = form;
  applyProvisionIdentity(form, invalid);
  require(form.imei == saved.imei && form.originalImei == saved.originalImei &&
              form.cobba == saved.cobba &&
              form.seccode == saved.seccode && form.serial == saved.serial,
          "Invalid service identity values do not overwrite provision fields");
  EepromProvisionForm eform;
  eform.imei = "old";
  eform.cobba = "old";
  eform.seccode = "00000";
  eform.flashCrc = "old";
  applyEepromProvisionIdentity(eform, result);
  require(eform.imei == result.imei && eform.cobba == result.cobba &&
              eform.seccode == "12345" && eform.flashCrc == result.flashCrc,
          "EEPROM provision identity fields are prepopulated");
  const auto savedEeprom = eform;
  applyEepromProvisionIdentity(eform, invalid);
  require(eform.imei == savedEeprom.imei && eform.cobba == savedEeprom.cobba &&
              eform.seccode == savedEeprom.seccode && eform.flashCrc == savedEeprom.flashCrc,
          "Invalid service identity values do not overwrite EEPROM fields");

  Desktop app({});
  app.port.clear();
  Completion badRead;
  phone.imei15 = "000000000000000";
  phone.cobba = {0, 0xab, 0xcd, 0xef};
  phone.haveMsid = true;
  badRead.forProvision = true;
  applyServiceResult(phone, badRead);
  app.provisionForm = saved;
  app.serviceForm.cobba = saved.cobba;
  std::promise<Completion> read;
  app.task = read.get_future();
  app.busy = true;
  read.set_value(std::move(badRead));
  app.tick();
  require(app.provisionForm.cobba == saved.cobba && app.provisionForm.imei == saved.imei &&
              app.serviceForm.cobba == saved.cobba && app.serviceForm.msid.empty() &&
              app.lastResult == "Partial" && app.progress.find("EEPROM layout") != std::string::npos,
          "A failed service identity read mixed a new board with an old IMEI");
  app.perform(Provision);
  require(app.modal == Modal::Provision, "Provision dialog did not open");
  TestCanvas canvas;
  app.paint(canvas);
  auto has = [&](Control id) {
    return std::count_if(app.controls.begin(), app.controls.end(),
                         [id](const Hit& h) { return h.id == id; }) == 1;
  };
  require(has(ProvReadIdentity) && has(ProvFbus) && has(ProvReadCobba) && has(ProvBuild),
          "Provision dialog lacks MBUS/FBUS identity controls");
  app.perform(ProvFbus);
  require(app.provisionForm.fbus, "Provision FBUS selector did not enable");
  app.perform(ProvFbus);
  require(!app.provisionForm.fbus, "Provision FBUS selector did not disable");
  app.perform(ProvReadIdentity);
  require(!app.busy && app.modal == Modal::Info && app.infoReturn == Modal::Provision &&
              app.lastResult == "Error" &&
              app.progress.find("Select a port") != std::string::npos,
          "Provision identity read without a port should stay in the dialog");
  Desktop emu({});
  emu.port = "emu:8210";
  emu.perform(Provision);
  emu.perform(ProvReadIdentity);
  require(!emu.busy && emu.modal == Modal::Info && emu.infoReturn == Modal::Provision &&
              emu.lastResult == "Error" &&
              emu.progress.find("physical ESP32 bridge") != std::string::npos,
          "Provision identity read rejects an emulator port");
}

void testBoardFirst(const fs::path& dir) {
  auto root = dir / "board-first-store";
  Store store(root);
  store.init();
  store.ensureBoard("00AB82F1", "8210", "NSM-3", "service-read");
  IdentityRecord rec;
  rec.imei = "490154208210767";
  rec.originalImei = "490154208210767";
  rec.cobba = "00AB82F1";
  rec.seccode = "12345";
  rec.serial = "DEMO08210";
  rec.source = "service-read";
  rec.status = "partial";
  store.addIdentity("00AB82F1", rec);
  auto& m8210 = modelOf("8210");
  Bytes image = image_fixture::make();
  SnapshotRecord baseSnap;
  baseSnap.kind = "nor-pair";
  baseSnap.trust = "verified-pair";
  baseSnap.model = "8210";
  baseSnap.chip = hex(exampleChip(m8210).id, 8);
  baseSnap.asic = "A1";
  baseSnap.audit = "verified";
  baseSnap.digest = hash(image);
  auto snapId = store.addBoardSnapshot("00AB82F1", baseSnap,
                                       {{"A", "A.fls", image}, {"B", "B.fls", image}});
  auto ref = boardSnapshotReference("00AB82F1", snapId);
  auto backupPath = dir / "board-first-backup.fls";
  saveNew(backupPath, image);
  LibraryImportOptions backupOpt;
  backupOpt.model = &m8210;
  backupOpt.kind = "backup";
  backupOpt.name = "8210/NSM-3/00AB82F1-backup.fls";
  auto backupRecipe = importLibraryAsset(store, backupPath, backupOpt);
  require(backupRecipe.type == "backup", "Board-first backup library fixture failed");
  auto stockPath = dir / "board-first-8210-stock.fls";
  Bytes stockImage = image_fixture::make();
  std::copy_n("V 5.31\n28-06-01\nNSM-3\n", 23, stockImage.begin() + 0x100);
  ImageRepairOptions stockRepair;
  stockRepair.checksums = true;
  stockRepair.imeiMirror = true;
  stockRepair.securityCode = true;
  stockImage = repairImage(m8210, stockImage, stockRepair).data;
  saveNew(stockPath, stockImage);
  LibraryImportOptions stockOpt;
  stockOpt.model = &m8210;
  stockOpt.name = "8210/NSM-3/v5.31-stock.fls";
  auto stockRecipe = importLibraryAsset(store, stockPath, stockOpt);
  require(stockRecipe.format == "flat-nor", "Board-first stock firmware fixture failed");

  const auto physicalPort = pathText(dir / "no-device");
  Desktop app(parse({"gui", "--port", physicalPort, "--store", pathText(root)}));
  require(app.activeBoard == "00AB82F1" && app.activeBoardBackup == snapId &&
              app.source == ref,
          "Single-board store did not activate handset and select its verified backup as Base");
  require(app.options.request.compressRead && app.options.request.compressWrite,
          "LZ4 did not default on in both directions");
  TestCanvas canvas;
  app.paint(canvas);
  require(std::any_of(app.controls.begin(), app.controls.end(),
                      [](const Hit& h) { return h.id == ActiveBoard; }) &&
              std::any_of(canvas.texts.begin(), canvas.texts.end(),
                          [](const std::string& t) {
                            return t.find("8210  00AB82F1") != std::string::npos;
                          }),
          "Main window lacks first-class active board selection");
  app.perform(ActiveBoard);
  require(app.modal == Modal::Popup && app.owner == ActiveBoardPick &&
              app.items.size() == 3 &&
              app.items[0].title.find("00AB82F1") != std::string::npos &&
              app.items[0].title.find("backup " + snapId) != std::string::npos,
          "Active board picker lacks board or verified backup state");
  app.perform(Choice, 0);
  require(app.activeBoard == "00AB82F1" && app.source == ref &&
              app.options.cobba == "00AB82F1",
          "Selecting active board lost its backup Base reference");
  app.perform(ClearBase);
  require(app.source.empty(), "Clear base did not clear the board Base");
  app.perform(PickSource);
  require(app.modal == Modal::Popup && app.owner == BasePick && !app.items.empty() &&
              app.items[0].title.find("Verified backup") != std::string::npos &&
              app.items[0].title.find(snapId) != std::string::npos,
          "Base picker does not list the active board verified backup");
  app.perform(Choice, 0);
  require(app.source == ref, "Base picker did not select the board backup reference");
  app.perform(StoreProfiles);
  app.paint(canvas);
  bool backupRoot = false, backupNode = false;
  for (int i = 0; i < int(app.treeNodes.size()); ++i) {
    if (app.treeNodes[i].kind == LibraryKind::Root && app.treeNodes[i].label == "Backup library")
      backupRoot = true;
    if (app.treeNodes[i].kind == LibraryKind::Recipe && app.treeNodes[i].owner == backupRecipe.id)
      backupNode = true;
  }
  require(!backupRoot && !backupNode, "A saved backup was duplicated as a separate library");
  selectRecord(app, "00AB82F1", snapId);
  const auto& backup = app.treeNodes.at(app.treeSel);
  const auto& group = app.treeNodes.at(backup.parent);
  require(backup.kind == LibraryKind::Snapshot && backup.verifiedBase &&
              group.kind == LibraryKind::Snapshots && group.label.starts_with("Backups") &&
              app.treeNodes.at(group.parent).kind == LibraryKind::Board &&
              app.treeNodes.at(group.parent).owner == "00AB82F1",
          "The verified backup did not appear under its handset");
  app.perform(Cancel);
  require(app.modal == Modal::Closed, "Close did not dismiss profile tree");

  // Offline provision integrates active board identity and a library recipe.
  app.perform(Provision);
  require(app.modal == Modal::Provision,
          "Provision dialog did not open");
  require(app.provisionForm.imei == "490154208210767" &&
              app.provisionForm.originalImei == "490154208210767" &&
              app.provisionForm.cobba == "00AB82F1" &&
              app.provisionForm.seccode == "12345" &&
              app.provisionForm.serial == "DEMO08210" &&
              app.provisionForm.base.empty(),
          "Provision dialog did not prefill active board identity");
  app.perform(ProvBaseBrowse);
  require(app.modal == Modal::Popup && app.owner == ProvBasePick &&
              !app.items.empty() &&
              app.items[0].title.find("library firmware recipe") != std::string::npos,
          "Provision base chooser lacks library recipe entry");
  app.perform(Choice, 0);
  require(app.modal == Modal::Popup && app.owner == ProvRecipePick &&
              !app.items.empty(),
          "Provision recipe picker did not open");
  int stockChoice = -1;
  for (int i = 0; i < int(app.items.size()); ++i)
    if (app.items[i].title.find("v5.31-stock") != std::string::npos &&
        app.items[i].title.find("[NOR]") != std::string::npos)
      stockChoice = i;
  require(stockChoice >= 0, "Provision recipe picker lost matching flat-nor recipe");
  app.perform(Choice, stockChoice);
  require(app.modal == Modal::Provision &&
              app.provisionForm.base == "recipe://" + stockRecipe.id,
          "Provision recipe selection did not return to form with recipe Base");
  app.options.allowChecksumMismatch = true;
  app.perform(ProvBuild);
  require(app.busy && app.task.valid(), "Offline provision did not start");
  app.task.wait();
  app.tick();
  require(app.busy && app.task.valid(),
          "Provision did not continue into write review");
  app.task.wait();
  app.tick();
  require(app.modal == Modal::Question &&
              app.title.find("Program the connected phone") != std::string::npos,
          "Provisioned image did not open normal write review");
  require(!app.options.files.empty() && fs::is_regular_file(app.options.files.front()) &&
              app.options.recipe == stockRecipe.id,
          "Provisioned write review lost output provenance recipe");
  auto provisionedData = readFile(app.options.files.front(), m8210.size());
  auto identity = inspectRom6Identity(m8210, provisionedData);
  require(identity.valid() && identity.imei == "490154208210767" &&
              identity.originalImei == "490154208210767" &&
              identity.seccode == "12345" && identity.serial == "DEMO08210",
          "Offline provisioned image did not bake active board identity");
  app.perform(Cancel);
  require(app.modal == Modal::Closed, "Provision write review did not cancel");

  // Post-write MBUS verification prompt renders and can be skipped.
  app.modal = Modal::Question;
  app.question = Question::PostCheck;
  app.postCheckOwner = "00AB82F1";
  TestCanvas promptCanvas;
  app.paint(promptCanvas);
  require(std::any_of(promptCanvas.texts.begin(), promptCanvas.texts.end(),
                      [](const std::string& t) {
                        return t.find("Run MBUS verify") != std::string::npos;
                      }),
          "Post-write MBUS verification prompt lacks action label");
  app.perform(Cancel);
  require(app.modal == Modal::Closed && app.question != Question::PostCheck,
          "Skipping MBUS post-check did not dismiss prompt");
  app.perform(CompressRead);
  require(!app.options.request.compressRead,
          "Compressed-read toggle did not turn off");
  Desktop persisted(parse({"gui", "--port", physicalPort, "--store", pathText(root)}));
  require(!persisted.options.request.compressRead && persisted.options.request.compressWrite,
          "Independent read/write preferences were not persisted");
  persisted.perform(CompressWrite);
  Desktop raw(parse({"gui", "--port", physicalPort, "--store", pathText(root)}));
  require(!raw.options.request.compressRead && !raw.options.request.compressWrite,
          "Both raw preferences should persist");
  Desktop explicitMode(parse({"gui", "--port", physicalPort, "--store", pathText(root),
                              "--compress-read", "--compress-write"}));
  require(explicitMode.options.request.compressRead && explicitMode.options.request.compressWrite,
          "Command-line LZ4 settings did not take precedence over the saved preferences");

  explicitMode.perform(PowerList);
  explicitMode.perform(Choice, int(Power::DualRelay));
  Desktop afterPower(parse({"gui", "--port", physicalPort, "--store", pathText(root)}));
  require(afterPower.options.request.power == Power::DualRelay &&
              !afterPower.options.request.compressRead && !afterPower.options.request.compressWrite,
          "Changing power persisted unrelated transfer overrides");
  const auto firstRoot = dir / "first-run-settings";
  Desktop fresh(parse({"gui", "--store", pathText(firstRoot)}));
  fresh.perform(CompressWrite);
  Desktop reopened(parse({"gui", "--store", pathText(firstRoot)}));
  require(reopened.options.request.compressRead && !reopened.options.request.compressWrite &&
              Store(firstRoot).initialized(),
          "The first preference was lost when the Library had not been opened");

  // Newer verified readback snapshots become selectable and default Base.
  SnapshotRecord readbackSnap;
  readbackSnap.kind = "write-readback";
  readbackSnap.trust = "verified-readback";
  readbackSnap.model = "8210";
  readbackSnap.chip = hex(exampleChip(m8210).id, 8);
  readbackSnap.asic = "A1";
  readbackSnap.audit = "verified";
  readbackSnap.digest = hash(image);
  auto readbackId = store.addBoardSnapshot(
      "00AB82F1", readbackSnap, {{"readback", "readback.fls", image}});
  Desktop afterWrite(parse({"gui", "--port", physicalPort, "--store", pathText(root)}));
  require(afterWrite.activeBoardBackup == readbackId &&
              afterWrite.source == boardSnapshotReference("00AB82F1", readbackId),
          "Verified readback snapshot was not promoted to default Base");
  afterWrite.perform(PickSource);
  require(afterWrite.modal == Modal::Popup && afterWrite.owner == BasePick &&
              !afterWrite.items.empty() &&
              afterWrite.items[0].title.find("Verified readback") != std::string::npos &&
              afterWrite.items[0].title.find(readbackId) != std::string::npos,
          "Base picker does not label verified readback snapshots");
  afterWrite.perform(Cancel);

  // A pair can be byte-identical during a rotation. Keep the image
  // selectable for recovery without replacing the last sound Base.
  baseSnap.settings = SettingsReadback::Incomplete;
  auto interrupted = store.addBoardSnapshot(
      "00AB82F1", baseSnap, {{"A", "A.fls", image}, {"B", "B.fls", image}});
  Desktop afterRotation(parse({"gui", "--port", physicalPort, "--store", pathText(root)}));
  require(afterRotation.activeBoardBackup == readbackId &&
              afterRotation.source == boardSnapshotReference("00AB82F1", readbackId),
          "A backup with incomplete settings replaced the previous Base");
  afterRotation.perform(PickSource);
  require(!afterRotation.items.empty() &&
              afterRotation.items.front().title.find("Check settings") != std::string::npos &&
              afterRotation.items.front().title.find(interrupted) != std::string::npos,
          "The recovery copy was hidden or listed without its warning");
  afterRotation.perform(Cancel);
}

void testLibraryIdentityEeprom(const fs::path& dir) {
  auto root = dir / "identity-eeprom-store";
  Store store(root);
  store.init();
  store.ensureBoard("00AB82F1", "8210", "NSM-3", "service-read");
  IdentityRecord good;
  good.imei = "490154208210767";
  good.originalImei = "490154208210767";
  good.cobba = "00AB82F1";
  good.seccode = "12345";
  good.serial = "DEMO08210";
  good.source = "service-read";
  good.status = "partial";
  store.addIdentity("00AB82F1", good);
  IdentityRecord broken;
  broken.imei = "000000000000000";
  broken.originalImei = "656565656565656";
  broken.cobba = "00AB82F1";
  broken.seccode = "99999";
  broken.serial = "BROKEN123";
  broken.flashCrc = "9abcdef0";
  broken.source = "mbus-service";
  broken.status = "partial";
  const auto badRevision = store.addIdentity("00AB82F1", broken);
  auto& m8210 = modelOf("8210");
  auto& m8290 = modelOf("8290");
  Bytes image = image_fixture::make();
  SnapshotRecord baseSnap;
  baseSnap.kind = "nor-pair";
  baseSnap.trust = "verified-pair";
  baseSnap.model = "8210";
  baseSnap.chip = hex(exampleChip(m8210).id, 8);
  baseSnap.asic = "A1";
  baseSnap.audit = "verified";
  baseSnap.digest = hash(image);
  auto snapId = store.addBoardSnapshot("00AB82F1", baseSnap,
                                       {{"A", "A.fls", image}, {"B", "B.fls", image}});
  Bytes backupImage = image_fixture::make();
  auto provisionId = buildIdentity(m8210, "490154208210767", decode("00AB82F1"),
                                   std::nullopt, std::nullopt, true);
  provisionRom6Image(backupImage, m8210, provisionId, "12345", "DEMO08210",
                     "490154208210767");
  ImageRepairOptions repair;
  repair.checksums = true;
  repair.imeiMirror = true;
  repair.securityCode = true;
  backupImage = repairImage(m8210, backupImage, repair).data;
  auto backupPath = dir / "identity-backup.fls";
  saveNew(backupPath, backupImage);
  LibraryImportOptions backupOpt;
  backupOpt.model = &m8210;
  backupOpt.kind = "backup";
  backupOpt.name = "8210/NSM-3/00AB82F1-backup.fls";
  auto backupRecipe = importLibraryAsset(store, backupPath, backupOpt);
  require(backupRecipe.type == "backup", "Identity backup library fixture failed");

  // In-flash 8290 EEPROM fixture: copy the fixture settings partition.
  Bytes eeprom(image.begin() + (m8210.settings - Base), image.end());
  auto eePath = dir / "8290-factory-default.fls";
  saveNew(eePath, eeprom);
  LibraryImportOptions eeOpt;
  eeOpt.model = &m8290;
  eeOpt.kind = "eeprom";
  eeOpt.name = "8290/NSB-7/nvram/factory-default.fls";
  auto eeRecipe = importLibraryAsset(store, eePath, eeOpt);
  require(eeRecipe.format == "in-flash-nvram", "8290 in-flash EEPROM fixture failed");

  auto candidates = collectIdentityCandidates(store, "00AB82F1");
  require(!candidates.empty() && candidates[0].source == "board" &&
              candidates[0].imei == "490154208210767" &&
              candidates[0].originalImei == "490154208210767" &&
              candidates[0].seccode == "12345" &&
              candidates[0].serial == "DEMO08210" &&
              candidates[0].flashCrc == "9abcdef0",
          "Identity catalogue did not merge latest good board identity");
  auto backupCandidate = std::find_if(candidates.begin(), candidates.end(),
                                      [&](const IdentityCandidate& c) {
                                        return c.id == backupRecipe.id;
                                      });
  require(backupCandidate != candidates.end() &&
              backupCandidate->label.find("Library backup") == 0 &&
              backupCandidate->imei == "490154208210767" &&
              backupCandidate->seccode == "12345" &&
              backupCandidate->serial == "DEMO08210",
          "Library backup recipe lacks complete identity candidate");

  const auto physicalPort = pathText(dir / "no-device");
  Desktop app(parse({"gui", "--port", physicalPort, "--store", pathText(root)}));
  require(app.activeBoard == "00AB82F1" &&
              app.source == boardSnapshotReference("00AB82F1", snapId),
          "Identity test app did not activate board/base");
  app.perform(Provision);
  require(app.provisionForm.imei == "490154208210767" &&
              app.provisionForm.originalImei == "490154208210767" &&
              app.provisionForm.seccode == "12345",
          "Provision dialog did not use good board identity over broken revision");
  app.perform(ProvLibraryIdentity);
  require(app.modal == Modal::Popup && app.owner == IdentityLibraryPick &&
              !app.items.empty(),
          "Provision identity picker did not open");
  int backupChoice = -1;
  for (int i = 0; i < int(app.items.size()); ++i)
    if (app.items[i].title.find("Library backup") == 0) backupChoice = i;
  require(backupChoice >= 0, "Provision identity picker lost library backup identity");
  app.perform(Choice, backupChoice);
  require(app.modal == Modal::Provision &&
              app.provisionForm.imei == "490154208210767" &&
              app.provisionForm.cobba == "00AB82F1" &&
              app.provisionForm.seccode == "12345",
          "Library identity picker did not fill Provision dialog");
  app.perform(Cancel);

  app.perform(Service);
  app.perform(SvcLibraryIdentity);
  require(app.modal == Modal::Popup && app.owner == IdentityLibraryPick,
          "Service identity picker did not open");
  int boardChoice = -1;
  for (int i = 0; i < int(app.items.size()); ++i)
    if (app.items[i].title.find("Board 00AB82F1") == 0) boardChoice = i;
  require(boardChoice >= 0, "Service identity picker lost board identity");
  app.perform(Choice, boardChoice);
  require(app.modal == Modal::Service &&
              app.serviceForm.imei == "490154208210767" &&
              app.serviceForm.cobba == "00AB82F1" &&
              app.serviceForm.flashCrc == "9abcdef0" &&
              app.serviceForm.msid.empty(),
          "Service identity picker did not fill MBUS rewrite fields");
  app.perform(Cancel);

  app.modal = Modal::IdentityEdit;
  app.identityForm = IdentityEditForm{};
  app.perform(IdLibraryIdentity);
  require(app.modal == Modal::Popup && app.owner == IdentityLibraryPick,
          "Identity revision library picker did not open");
  app.perform(Choice, boardChoice);
  require(app.modal == Modal::IdentityEdit &&
              app.identityForm.imei == "490154208210767" &&
              app.identityForm.originalImei == "490154208210767" &&
              app.identityForm.seccode == "12345" &&
              app.identityForm.serial == "DEMO08210" &&
              app.identityForm.source == "library-identity",
          "Identity revision dialog did not fill from library");
  app.perform(Cancel);

  // Selecting an in-flash EEPROM recipe provisions it with library identity
  // and opens EEPROM-scope write review.
  app.perform(StoreProfiles);
  TestCanvas treeCanvas;
  app.paint(treeCanvas);
  int eeNode = -1;
  for (int i = 0; i < int(app.treeNodes.size()); ++i)
    if (app.treeNodes[i].kind == LibraryKind::Recipe && app.treeNodes[i].owner == eeRecipe.id)
      eeNode = i;
  require(eeNode >= 0, "8290 EEPROM recipe missing from library tree");
  app.perform(TreeRow, eeNode);
  app.perform(TreeFlashRecipe);
  require(app.modal == Modal::InFlashEeprom &&
              app.inFlashForm.recipeModel == "8290" &&
              app.inFlashForm.imei == "490154208210767" &&
              app.inFlashForm.originalImei == "490154208210767" &&
              app.inFlashForm.cobba == "00AB82F1" &&
              app.inFlashForm.seccode == "12345" &&
              app.inFlashForm.serial == "DEMO08210" &&
              app.inFlashForm.flashCrc == "11223344",
          "In-flash EEPROM must use the retained Base firmware and valid handset identity");
  app.perform(InFlashBuild);
  require(app.busy && app.task.valid(), "In-flash EEPROM build did not start write review");
  app.task.wait();
  app.tick();
  require(app.modal == Modal::Question &&
              app.title.find("Program the connected phone") != std::string::npos &&
              app.options.target.scope == Scope::Eeprom &&
              app.options.recipe == eeRecipe.id && !app.options.files.empty(),
          "In-flash EEPROM write did not open EEPROM-scope write review");
  auto built = readFile(app.options.files.front());
  require(built.size() == m8290.end() - m8290.settings,
          "Provisioned EEPROM output size differs from settings partition");
  Bytes full(m8290.size(), 0xFF);
  std::copy(built.begin(), built.end(), full.begin() + (m8290.settings - Base));
  auto baked = inspectRom6Identity(m8290, full);
  require(baked.valid() && baked.imei == "490154208210767" &&
              baked.originalImei == "490154208210767" &&
              baked.seccode == "12345" && baked.serial == "DEMO08210",
          "Provisioned 8290 EEPROM did not bake library identity");
  app.perform(Cancel);

  const auto oldBundle = dir / "before-cleanup.dct3profile";
  exportProfileBundle(store, "00AB82F1", oldBundle, false);
  const auto historySize = store.history("00AB82F1").size();
  store.ensureBoard("00821001", "8210", "NSM-3", "service-read");
  broken.id = badRevision;
  broken.cobba = "00821001";
  store.addIdentity("00821001", broken);
  app.perform(StoreProfiles);
  selectRecord(app, "00AB82F1", badRevision);
  require(app.copyText().find("Invalid IMEI") != std::string::npos,
          "Invalid identity missing its warning");
  require(menuOffers(app, 1, TreeDeleteIdentity), "No Delete command for selected identity");
  app.key(Key::DeleteKey);
  require(app.modal == Modal::Question && app.focus == Cancel &&
              app.question == Question::DeleteIdentity && app.body.find(badRevision) != std::string::npos &&
              app.body.find(broken.imei) != std::string::npos,
          "Delete needs a specific confirmation with a safe default");
  app.key(Key::Enter);
  require(app.modal == Modal::Profiles && store.identities("00AB82F1").size() == 2,
          "Enter should cancel deletion by default");
  app.perform(TreeDeleteIdentity);
  app.perform(Confirm);
  const auto remaining = store.identities("00AB82F1");
  require(app.modal == Modal::Profiles &&
              app.treeNodes.at(app.treeSel).kind == LibraryKind::Identities &&
              remaining.size() == 1 && remaining.front().imei == good.imei &&
              store.identities("00821001").size() == 1 &&
              store.snapshot("00AB82F1", snapId).image() &&
              store.history("00AB82F1").size() == historySize &&
              app.serviceForm.flashCrc.empty() && app.serviceForm.imei == good.imei &&
              app.activeBoard == "00AB82F1",
          "Identity deletion leaked across records or left stale active values");
  app.key(Key::DeleteKey);
  require(app.modal == Modal::Profiles, "Delete on the identity folder should do nothing");
  importProfileBundle(store, oldBundle);
  require(store.identities("00AB82F1").size() == 1,
          "Importing a previous bundle restored a discarded identity");
  selectRecord(app, "00821001", badRevision);
  app.key(Key::DeleteKey);
  require(app.body.find("last identity") != std::string::npos, "Missing last revision warning");
  app.perform(Confirm);
  require(store.identities("00821001").empty() && store.boardExists("00821001") &&
              app.activeBoard == "00AB82F1" && app.serviceForm.imei == good.imei,
          "Deleting the last revision removed a board or changed another handset");
  require(store.addIdentity("00821001", broken) != badRevision,
          "A new revision reused a deleted record ID");
}

}  // namespace

int main() {
  char workspace[] = "build/native/desktop-XXXXXX";
  try {
    require(mkdtemp(workspace) != nullptr, "Cannot make test workspace");
    const auto dir = fs::absolute(workspace);
    const auto previous = fs::current_path();
    fs::current_path(dir);
    require(unsetenv("DCT3_STORE") == 0, "Cannot isolate the test Library");
    testSelection();
    testDialogNavigation(dir);
    test(dir);
    testChecksumPrompt(dir);
    testProvisionIdentity();
    testCarEeprom(dir);
    testEepromProvision(dir);
    testWorkspace(dir);
    testModelProfiles();
    testProfileTree(dir);
    testViewerWorkspace(dir);
    testIdentityPrompt(dir);
    testEepromCrossFlashPrompt(dir);
    testBoardFirst(dir);
    testLibraryIdentityEeprom(dir);
    fs::current_path(previous);
    fs::remove_all(dir);
    std::cout << "Desktop text selection, LCD defaults, I2C menus, offline repair and restore review passed\n";
  } catch (const std::exception& e) {
    std::cerr << e.what() << "\n";
    return 1;
  }
}
