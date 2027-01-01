#pragma once
#include "app.hpp"
#include "library.hpp"
#include "workspace.hpp"
#include "viewer.hpp"
#include <future>
#include <mutex>
#include <deque>
#include <set>

namespace dct3::ui {
constexpr int DefaultW = 888, DefaultH = 650, MinW = 836, MinH = 552;
struct Rect {
  int x, y, w, h;
  bool has(int a, int b) const { return x <= a && a < x + w && y <= b && b < y + h; }
  Rect inset(int i) const { return {x + i, y + i, w - 2 * i, h - 2 * i}; }
};
enum class Face { Normal, Bold, Fixed, Large, Small };
using Color = uint32_t;  // 00RRGGBB
inline constexpr Color Red = 0x9c1111, Good = 0x006026, Blue = 0x0000a0;
enum class Key {
  Other,
  Escape,
  Enter,
  DeleteKey,
  Back,
  Left,
  Right,
  Home,
  End,
  Up,
  Down,
  PgUp,
  PgDn,
  Tab,
  Space,
  F1,
  F2,
  F3,
  F4,
  F5,
  F6,
  F7,
  F8,
  F9,
  F10
};
struct Canvas {
  virtual ~Canvas() = default;
  virtual void fill(Rect rect, Color color) = 0;
  virtual void text(int x, int centerY, const std::string& s, Face face, Color color) = 0;
  virtual int measure(const std::string& s, Face face) = 0;
  virtual void clip(Rect rect) = 0;
  virtual void unclip() = 0;
  virtual Color pixel(int x, int y) = 0;
  void capture(const fs::path& path, int width, int height);
};
enum Control {
  Nil,
  Menu,
  Open,
  Add,
  Package,
  Inspect,
  Identify,
  Read,
  Backup,
  PlanIt,
  Write,
  Verify,
  Stop,
  ReleasePower,
  Port,
  PortList,
  Refresh,
  Phone,
  PowerList,
  State,
  ImageFile,
  Source,
  Output,
  PickSource,
  PickOutput,
  Mode,
  First,
  Last,
  Custom,
  Region,
  Simulate,
  ClearLog,
  SaveLog,
  Audit,
  Compare,
  Split,
  Join,
  Assemble,
  Preflight,
  About,
  Help,
  Exit,
  ClearFiles,
  Chips,
  Choice,
  ParentChoice,
  SelectChoice,
  TextValue,
  UpOne,
  Folder,
  NewFolder,
  PathInput,
  SelectPath,
  Cancel,
  Confirm,
  FileItem,
  LogArea,
  StatusArea,
  PageUp,
  PageDown,
  ScrollTrack,
  DetailPageUp,
  DetailPageDown,
  DetailScrollTrack,
  ChipList,
  FlashLayout,
  FlashCapacity,
  FlashA21,
  FlashMcu,
  FlashPpm,
  FlashLast,
  FlashDefaults,
  FlashFlat,
  FlashApply,
  ClearBase,
  ClearOutput,
  Profile,
  ActiveBoard,
  Emulator,
  Resume,
  Lcd,
  Stay,
  Provision,
  Service,
  WakePhone,
  PowerOffPhone,
  Passthrough,
  BridgeFbus,
  BridgeMbus,
  BridgeDsp,
  BridgeEcho,
  BridgePair,
  BridgePath,
  BridgeStart,
  RecoveryMode,
  StoreProfiles,
  TreeRow,
  TreeLink,
  TreeSection,
  TreeUseBase,
  TreeToggle,
  TreeRefresh,
  TreeActivate,
  TreeAddHandset,
  TreeAddRecipe,
  TreeImportBundle,
  TreeExportBundle,
  TreeAddIdentity,
  TreeDeleteIdentity,
  TreeBindRecovery,
  TreeCompose,
  TreePostCheck,
  TreeReadIdentity,
  TreeViewSnapshot,
  TreeEditSnapshot,
  TreeDiffSnapshot,
  TreeComposeSnapshot,
  TreeWriteSnapshot,
  TreeDiffIdentity,
  TreeFlashRecipe,
  TreeOpenImage,
  TreeSnapshotPick,
  TreeIdentityPick,
  TreeBoardPick,
  TreeFiascoScopePick,
  TreeFiascoPartPick,
  TreeFiascoEepromPick,
  TreeRecipePick,
  ActiveBoardPick,
  BasePick,
  ProvBasePick,
  ProvRecipePick,
  IdentityLibraryPick,
  TreePathBrowse,
  TreeRecipeBrowse,
  TreeBundleBrowse,
  TreeExportBrowse,
  ThModel,
  ThPath,
  ThBrowse,
  ThCobba,
  ThImei,
  ThOriginalImei,
  ThSeccode,
  ThSerial,
  ThLabel,
  ThFbus,
  ThSramFailed,
  ThIdentify,
  ThReadIdentity,
  ThImport,
  IdImei,
  IdOriginalImei,
  IdSeccode,
  IdSerial,
  IdLabel,
  IdSource,
  IdSave,
  IdLibraryIdentity,
  BindCobba,
  BindSave,
  IdentityReprovision,
  IdentityWrite,
  MemoryRow,
  MemoryEditImei,
  MemoryEditOriginalImei,
  MemoryEditSeccode,
  MemoryEditSerial,
  MemoryEditCobba,
  MemoryEditMsid,
  MemoryEditFlashCrc,
  MemoryEditSimlock,
  MemoryEditClearCounter,
  MemoryEditFixSimlock,
  MemoryEditPreview,
  MemoryEditSave,
  SerialMemoryMenu,
  EeRead,
  EeBackup,
  EeCheck,
  EeRepair,
  EeVerify,
  EeRestore,
  EeProvision,
  EepInput,
  EepInputBrowse,
  EepImei,
  EepCobba,
  EepReadCobba,
  EepSeccode,
  EepFlashCrc,
  EepOutput,
  EepReadIdentity,
  EepFbus,
  EepBuild,
  ProvBase,
  ProvMcu,
  ProvPpm,
  ProvEeprom,
  ProvImei,
  ProvOriginalImei,
  ProvCobba,
  ProvSeccode,
  ProvSerial,
  ProvOutput,
  ProvBaseBrowse,
  ProvMcuBrowse,
  ProvPpmBrowse,
  ProvEepromBrowse,
  ProvReadCobba,
  ProvReadIdentity,
  ProvFbus,
  ProvBuild,
  ProvLibraryIdentity,
  InFlashImei,
  InFlashOriginalImei,
  InFlashCobba,
  InFlashSeccode,
  InFlashSerial,
  InFlashFlashCrc,
  InFlashOutput,
  InFlashLibraryIdentity,
  InFlashBuild,
  SvcImei,
  SvcCobba,
  SvcMsid,
  SvcFlashCrc,
  SvcReadCobba,
  SvcRead,
  SvcWrite,
  SvcLibraryIdentity,
  SvcSimlock,
  SvcVerifyOnly,
  SvcFbus,
  SvcReset,
  FastWrite,
  VerifyFull,
  CompressRead,
  CompressWrite,
  ChecksumFix,
  ChecksumContinue
};
struct Hit {
  Rect box;
  Control id;
  int v = 0, group = 0;
  Face font = Face::Normal;
};
struct Item {
  std::string title;
  Control id;
  int v = 0;
  bool enabled = true;
};
enum class ClipboardAction { Copy, Paste, SelectAll };
struct TextMenu {
  Rect box;
  bool canCopy, canPaste;
  int selected = 0;
  int itemAt(int x, int y) const;
  bool enabled(int index) const;
};
struct ParentMenu {
  Rect box;
  int selected;
  std::vector<Item> entries;
};
constexpr bool submenu(Control id) { return id == SerialMemoryMenu || id == ChipList; }
constexpr bool dropdown(Control id) {
  return id == Phone || id == ThModel || id == PortList || id == PowerList || id == Mode ||
         id == BridgeEcho || id == FlashCapacity;
}
struct Entry {
  std::string name;
  bool dir;
};
constexpr bool eepromInput(Control id) {
  return id == EeCheck || id == EeRepair || id == EeVerify || id == EeRestore;
}
enum class Question { Write, Identity, Checksum, Service, PostCheck, DeleteIdentity, BatteryRead };
enum class Modal {
  Closed,
  Popup,
  Browser,
  FlashLayout,
  Passthrough,
  Question,
  Info,
  Provision,
  InFlashEeprom,
  Service,
  EepromProvision,
  Profiles,
  TreeHandset,
  IdentityEdit,
  BindRecovery,
  MemoryView,
  MemoryEdit,
  MemoryDiff,
  IdentityDiff
};
enum class ServiceAction { Read, Write, Provision, External, Library };
struct BatteryRead {
  Modal parent = Modal::Closed;
  Control focus = Nil;
  ServiceAction action = ServiceAction::Read;
  bool handset = false;
  std::string postCheckOwner, readOwner;
};
enum class TargetSelection { Startup, Use, Prepare };
enum class SnapshotAction { View, Edit, Compare, CompareWith, Compose, Write };
struct Completion {
  std::string error, digest, review, sourceDigest;
  std::string cobba, imei, originalImei, msid, flashCrc, seccode, serial;
  fs::path provisioned, eepromImage;
  bool refreshTreeAfter = false, passthrough = false;
  bool wokePhone = false;
  std::string settingsReset;
  bool resetUnconfirmed = false, resetRejected = false;
  std::optional<IdentityReview> identityPrompt;
  WriteVerification write = WriteVerification::None;
  SettingsReadback settings = SettingsReadback::Unmapped;
  bool handsetIdentify = false, handsetSramFailed = false, invalidServiceImei = false;
  std::string readOwner, librarySummary, retryBus;
  ServiceAction readAction = ServiceAction::Read;
  std::string postCheckOwner, postCheckSummary;
  std::string handsetIdentifyText, handsetCobba;
  bool forProvision = false;
  bool forEepromProvision = false;
  bool overwrite = false;
  const Model* detected = nullptr;
  std::string capturedBase, captureOwner;
  std::vector<FiascoPackage> packages;
  std::vector<std::string> checksumIssues;
  bool checksumPrompt = false;
  Options pending;
};
struct ProvisionForm {
  std::string base, mcu, ppm, eeprom, imei, originalImei, cobba, seccode = "12345", serial,
      output;
  bool fbus = false;
};
struct InFlashEepromForm {
  std::string recipeId, recipeName, recipeModel, output;
  std::string imei, originalImei, cobba, seccode = "12345", serial, flashCrc;
};
struct FlashLayoutForm {
  const Model* fitted = nullptr;
  std::string mcu, ppm, last;
  bool flat = false;
  ProgramBounds bounds() const;
};
struct BridgeForm {
  Control mode = BridgeFbus;
  std::string echo = "wire", tty, link, error;
#ifdef _WIN32
  bool pair = true;
#else
  bool pair = false;
#endif
  BridgeStatus status;
};
struct ServiceForm {
  std::string imei, cobba, msid, flashCrc;
  bool simlock = false, verifyOnly = false, fbus = false, resetSettings = true;
};
struct EepromProvisionForm {
  std::string input, imei, cobba, seccode = "12345", flashCrc, output;
  bool fbus = false;
};
struct HandsetImportForm {
  const Model* model = nullptr;
  std::string path, cobba, imei, originalImei, seccode, serial, label, identifyNote;
  bool sramFailed = false, fbus = false, identified = false;
};
struct IdentityEditForm {
  std::string imei, originalImei, seccode, serial, label, source = "user-asserted";
};
struct BindRecoveryForm {
  std::string cobba;
};
struct Notice {
  std::string message;
  uint32_t done = 0, total = 0;
  std::optional<PowerPrompt> prompt{};
};
struct Row {
  std::string line;
  Color color;
  Face face = Face::Normal;
};
struct TextPoint {
  int row = 0;
  size_t byte = 0;
  auto operator<=>(const TextPoint&) const = default;
};
struct Desktop {
  int w = DefaultW, h = DefaultH;
  Options options;
  Power handsetPower = Power::BatteryRelay;
  std::string first, last, source, output, port, browserText, progress = "Ready",
                                                              lastResult = "Idle";
  std::vector<std::string> available;
  std::vector<Hit> controls;
  std::deque<Row> log;
  unsigned percent = 0;
  uint32_t marker = 0;
  static constexpr int LogHeight = 16;
  int logFromEnd = 0, logRows = 10;
  TextPoint anchor, extent;
  Rect textBox{};
  int statusPart = 0;
  std::string statusSnapshot;
  int mouseX = -1, mouseY = -1;
  Control focus = Nil, down = Nil;
  int downValue = 0;
  size_t inputStart = 0, dragOrigin = 0;
  Face dragFont = Face::Normal;
  bool close = false, busy = false, exitPending = false, dirty = true;
  Question question = Question::Write;
  BatteryRead batteryRead;
  bool previousFast = false, previousVerify = true;
  Modal modal = Modal::Closed;
  Control owner = Nil;
  Rect pop = {0, 0, 0, 0};
  std::vector<Item> items;
  std::optional<ParentMenu> parentMenu;
  int menuIndex = -1, pendingSubmenu = -1;
  std::chrono::steady_clock::time_point submenuAt{};
  bool foreground(Modal page) const {
    return (!busy || powerPrompt == PowerPrompt::None) &&
           page == (modal == Modal::Popup ? popupReturn : modal);
  }
  bool showsText() const {
    return modal == Modal::Question || modal == Modal::Info || modal == Modal::IdentityDiff ||
           modal == Modal::MemoryEdit || modal == Modal::MemoryDiff;
  }
  bool picking() const { return modal == Modal::Popup && owner != Menu && !submenu(owner) &&
                                !dropdown(owner); }
  std::vector<std::string> textValues;
  std::string selectedText;
  int selectedGroup = 0;
  bool selectedDocument = false;
  std::optional<TextMenu> textMenu;
  std::function<void()> copySelection, requestPaste;
  int highlight = 0, top = 0, visibleRows = 0;
  fs::path folder;
  std::vector<Entry> entries;
  std::vector<FiascoPackage> packages;
  std::string title, body, error, summary;
  ProvisionForm provisionForm;
  InFlashEepromForm inFlashForm;
  ServiceForm serviceForm;
  BridgeForm bridge;
  FlashLayoutForm layoutForm;
  EepromProvisionForm eepromForm;
  HandsetImportForm handsetForm;
  IdentityEditForm identityForm;
  BindRecoveryForm bindForm;
  MemoryEditOptions memoryEditForm;
  std::vector<SnapshotRecord> treeSnapshotList;
  std::vector<std::string> treeBoardList;
  std::vector<std::string> treeFiascoEepromChoices;
  std::vector<FiascoComponent> treeFiascoComponents;
  struct FiascoPartChoice {
    std::string scope, pack, version, product, label;
  };
  std::vector<FiascoPartChoice> treeFiascoPartChoices;
  SnapshotAction treeSnapshotAction = SnapshotAction::View;
  std::string treeDiffBase, treeComposeSnapshot;
  std::string treeFlashRecipe, treeFiascoOwner, treeFiascoRecipeId;
  std::string treeFiascoScope, treeFiascoPack, treeFiascoVersion;
  bool boardInput = false;
  std::string activeBoard, activeBoardModel, activeBoardProduct, activeBoardBackup;
  std::vector<std::string> treeBaseList;
  std::vector<std::string> provRecipeList;
  std::string libraryStatus;
  std::vector<IdentityCandidate> identityCandidates;
  Modal infoReturn = Modal::Closed, popupReturn = Modal::Closed, browserReturn = Modal::Closed;
  Control popupFocus = Nil, infoFocus = Nil, browserFocus = Nil;
  std::string browserCaption;
  bool treeComposeForWrite = false;
  std::vector<IdentityRecord> treeIdentityList;
  IdentityRecord pendingDeletion;
  std::string treeIdentityAction, treeIdentityBase, treeIdentityOwner, identityDiffTitle;
  IdentityDiff identityDiff;
  MemoryView memoryView;
  std::vector<ViewField> memoryFields;
  std::vector<std::string> memoryFieldSections, memoryHexLines;
  Bytes memoryData;
  std::string memoryTitle, memoryOwner, memorySnapshotId, memoryModel;
  bool memoryEeprom = false;
  int memorySel = 0, memoryTop = 0, memoryRows = 10;
  uint32_t memoryHexStart = 0;
  int memoryHexRows = 12, memoryColumns = 16;
  Rect memoryHexRect{};
  // Wrapped messages, comparisons and edit previews have independent scrolling.
  int messageTop = 0, messageRows = 1, messageLines = 0;
  std::string messageText;
  MemoryDiff memoryDiff;
  MemoryEditResult memoryEditResult;
  bool memoryEditPreviewed = false;
  std::string memoryEditError;
  std::string postCheckOwner;
  std::string treeOwner;
  std::vector<std::string> treeRecipes;
  std::vector<ProfileNode> treeNodes;
  std::vector<int> treeVisible;
  std::string storePathText;
  int treeSel = 0, treeTop = 0, treeRows = 10, treeDetailTop = 0;
  int treeDetailLines = 0, treeDetailRows = 1;
  Rect treeDetailRect{};
  Options approved;
  IdentityReview identityReview;
  std::string stagedIdentityDecision;
  std::future<Completion> task;
  std::atomic<bool> stopping = false;
  std::atomic<bool> releasePower = false;
  std::mutex mutex;
  std::deque<Notice> pending;
  PowerPrompt powerPrompt = PowerPrompt::None;
  std::optional<BridgeStatus> pendingBridge;
  explicit Desktop(const Options& o);
  ~Desktop();
  const Model& model() const { return *options.request.model; }
  bool emulated() const { return emulatorPort(port); }
  bool offlineEeprom() const { return !model().config && model().board.i2c.kib; }
  bool supports(Control id) const;
  bool lcd() const { return model().panel != Panel::None && options.request.lcd.value_or(true); }
  void paint(Canvas& canvas);
  void resize(int width, int height);
  void mouse(Canvas& c, int x, int y);
  void context(Canvas& c, int x, int y);
  void clipboard(ClipboardAction action);
  void press(Canvas& c, int x, int y, bool twice = false);
  void release(Canvas& c, int x, int y);
  void wheel(int direction);
  void key(Key key, const std::string& utf8 = "", bool ctrl = false, bool shift = false,
           bool alt = false);
  void paste(std::string utf8);
  std::string copyText();
  void drop(std::vector<fs::path> files);
  void tick();
  void quit();
  void perform(Control id, int value = 0);
  void say(const std::string& line, Color c = 0x000040);

 private:
  void paintTextMenu(Canvas& c);
  void textMenuKey(Key key);
  void chooseMenu(int i);
  void positionPopup();
  void restoreParentMenu();
  void paintModal(Canvas& c, Modal page);
  void paintPopup(Canvas& c);
  std::string pickerTitle() const;
  void bridgeAction(Control id);
  void startBridge();
  void paintBridge(Canvas& c);
  void layoutAction(Control id);
  void paintLayout(Canvas& c);
  void paintMap(Canvas& c);
  uint32_t displayedPpm() const;
  void advanceFocus(bool reverse);
  void popup(Control id, std::vector<Item> options, int selected, int width);
  void selectItem(int v);
  void dismiss();
  void alert(const std::string& title, const std::string& message);
  void browse(Control id);
  void readFolder(const fs::path& path);
  void chooseFile(bool useFolder);
  void scanRelease(const fs::path& path);
  void openStore();
  void paintLibrary(Canvas& canvas);
  void paintViewer(Canvas& canvas, Modal page);
  std::string documentText() const;
  void openTreeItem(int index);
  Rect libraryRect() const;
  Rect menuBox(int index, bool library) const;
  int treeSection(LibraryKind kind) const;
  std::vector<Item> libraryActions() const;
  std::vector<Item> libraryMenu(int index) const;
  void selectLibraryRecord(std::string_view owner, std::string_view record);
  void refreshTree();
  void rebuildTreeSelection();
  std::vector<int> visibleTree() const;
  void toggleTree(int node);
  void moveTree(int delta, bool page = false);
  void scrollDetail(int v);
  void selectTreeNode(int node);
  Store profileStore() const { return Store(options.storeRoot.empty() ? defaultStoreRoot() : options.storeRoot); }
  void clearBoard();
  void fillBoardForms(const IdentityRecord& record);
  void startPostCheck(std::string_view ownerOverride = {});
  void composeTreeRecipe(const std::string& recipeId);
  void readCobba();
  void buildProvision();
  void buildEepromProvision();
  void runService(ServiceAction action);
  void offerBatteryRead(const Completion& result);
  void finishBatteryPrompt(bool retry);
  void startHandsetIdentify(bool serviceOnly = false);
  void chooseTreeSnapshot(SnapshotAction action);
  void useSnapshot(const std::string& id);
  void askDeleteIdentity();
  void confirmDeleteIdentity();
  void chooseTreeIdentity(std::string_view action);
  void openIdentityDiff(std::string_view owner, std::string_view beforeId,
                        std::string_view afterId);
  void chooseTreeRecipe();
  void chooseTreeBoardForRecipe();
  void flashTreeRecipe(std::string_view recipeId);
  ComposeOptions compositionOptions(const Store& store, std::string_view owner) const;
  void openOriginalFirmware(const ProfileNode& node);
  void loadActiveBoard(const Model* requestedModel);
  void activateBoard(std::string_view owner, TargetSelection selection = TargetSelection::Use,
                     const Model* fitted = nullptr);
  void forgetStagedInput();
  void stageWrite(std::string_view owner, const fs::path& path, std::string_view scope,
                  std::string recipe = {}, const Model* fitted = nullptr);
  Workspace workspace(const Model& model, std::string_view owner, bool emulator = false) const;
  Workspace workspace() const { return workspace(model(), activeBoard, emulated()); }
  fs::path destination(const Options& job, Control operation) const;
  void refreshActiveBoardState();
  void chooseActiveBoard();
  void chooseBase();
  void selectBase(std::string value);
  void saveUiPreference(Control changed);
  void chooseProvisionBase();
  void chooseProvisionRecipe();
  void chooseLibraryIdentity();
  void applyIdentityCandidate(const IdentityCandidate& candidate);
  std::string latestBoardFlashCrc(std::string_view owner) const;
  void openInFlashEeprom(std::string_view recipeId, std::string_view owner);
  void buildInFlashEeprom();
  std::string latestVerifiedBackup(std::string_view owner, const Model* fitted = nullptr) const;
  std::string normalizeBaseInput(std::string input) const;
  void chooseRecipeWriteOptions(std::string_view owner, std::string_view recipeId);
  void chooseFiascoComponent(std::string_view mode);
  void chooseFiascoEeprom();
  void composeRecipeForWrite(std::string_view owner, std::string_view recipeId,
                             std::string_view scope = "program",
                             std::string_view pack = {}, std::string_view version = {},
                             std::string_view eepromChoice = "none");
  void loadSnapshotForWrite(std::string_view owner, std::string_view snapshotId);
  void importBundleFolder(const fs::path& path);
  void openSnapshotViewer(std::string_view owner, std::string_view snapshotId);
  void openSnapshotEditor(std::string_view owner, std::string_view snapshotId);
  void openSnapshotDiff(std::string_view owner, std::string_view beforeId,
                        std::string_view afterId);
  void memorySelectField(int index);
  void memoryPreviewEdit();
  void memorySaveEdit();
  void memoryRefreshHex();
  void scrollHex(int rows);
  void fieldChanged();
  void changePhone(const Model& m);
  void advise();
  void rangePreset(int v);
  void start(Control operation);
  void startEeprom(Control operation, const fs::path& input = {});
  void reviewEepromRestore(Options o);
  void reviewSelectedIdentity();
  void askIdentity(Options job, IdentityReview review);
  void resolveIdentity(bool reprovision);
  void confirmReview();
  using Task = std::function<void(Completion&, const Observer&)>;
  void startTask(std::string label, Task work);
  void launch(Options o, bool ask);
  void endTask(Completion result);
  void emit(Notice notice);
  void doAction(Control id, int value);
  bool libraryAction(Control id, int value);
  std::string* editing(Control id);
  Hit hit(int x, int y) const;
  void setFocus(Control id, bool selectAll = true);
  void editKey(Key k, bool shift);
  size_t inputPosition(Canvas& canvas, int x);
  void selectScroll(int v);
  void extendText(Canvas& c, int x, int y);
  std::string statusText(int part) const;
};
std::string clipped(const std::string& s, int width, Canvas& canvas, Face face, bool tail = false);
size_t textPosition(Canvas& canvas, const std::string& text, Face font, int x);
size_t previous(const std::string& s, size_t pos);
size_t following(const std::string& s, size_t pos);
void applyServiceResult(const ServiceResult& service, Completion& result, bool read = true);
void applyProvisionIdentity(ProvisionForm& form, const Completion& result);
void applyEepromProvisionIdentity(EepromProvisionForm& form, const Completion& result);
}  // namespace dct3::ui
