#pragma once
#include "app.hpp"
#include <future>
#include <mutex>
#include <deque>

namespace dct3::ui {
constexpr int DefaultW = 888, DefaultH = 650, MinW = 836, MinH = 552;
struct Rect {
  int x, y, w, h;
  bool has(int a, int b) const { return x <= a && a < x + w && y <= b && b < y + h; }
  Rect inset(int i) const { return {x + i, y + i, w - 2 * i, h - 2 * i}; }
};
enum class Face { Normal, Bold, Fixed, Large, Small };
using Color = uint32_t;  // 00RRGGBB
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
  F9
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
  Port,
  PortList,
  Refresh,
  Phone,
  Relay,
  Button,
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
  ChipList,
  ClearBase,
  ClearOutput,
  Profile,
  Emulator,
  Resume,
  Lcd,
  Stay,
  Provision,
  Service,
  PowerOffPhone,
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
  SvcImei,
  SvcCobba,
  SvcMsid,
  SvcFlashCrc,
  SvcReadCobba,
  SvcRead,
  SvcWrite,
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
  int v = 0;
};
struct Item {
  std::string title;
  Control id;
  int v = 0;
};
struct Entry {
  std::string name;
  bool dir;
};
constexpr bool eepromInput(Control id) {
  return id == EeCheck || id == EeRepair || id == EeVerify || id == EeRestore;
}
enum class Modal { Closed, Popup, Browser, Question, Info, Provision, Service, EepromProvision };
struct Completion {
  std::string error, digest, review, sourceDigest;
  std::string cobba, imei, msid, flashCrc, seccode, serial;
  fs::path provisioned, eepromImage;
  bool cobbaForService = false;
  bool forProvision = false;
  bool forEepromProvision = false;
  bool overwrite = false;
  const Model* detected = nullptr;
  fs::path pair;
  std::vector<FiascoPackage> packages;
  std::vector<std::string> checksumIssues;
  bool checksumPrompt = false;
  Options pending;
};
struct ProvisionForm {
  std::string base, mcu, ppm, eeprom, imei, cobba, seccode = "12345", serial, output;
  bool fbus = false;
};
struct ServiceForm {
  std::string imei, cobba, msid, flashCrc;
  bool simlock = false, verifyOnly = false, fbus = false, resetSettings = true;
};
struct EepromProvisionForm {
  std::string input, imei, cobba, seccode = "12345", flashCrc, output;
  bool fbus = false;
};
struct Notice {
  std::string message;
  uint32_t done = 0, total = 0;
};
struct Row {
  std::string line;
  Color color;
};
struct TextPoint {
  int row = 0;
  size_t byte = 0;
  auto operator<=>(const TextPoint&) const = default;
};
struct Desktop {
  int w = DefaultW, h = DefaultH;
  Options options;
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
  int downValue = 0, caret = 0;
  bool selectedAll = false, close = false, busy = false, exitPending = false, dirty = true;
  bool checksumQuestion = false;
  Modal modal = Modal::Closed;
  Control owner = Nil;
  Rect pop = {0, 0, 0, 0};
  std::vector<Item> items;
  int highlight = 0, top = 0, visibleRows = 0;
  fs::path folder;
  std::vector<Entry> entries;
  std::vector<FiascoPackage> packages;
  std::string title, body, error, summary;
  ProvisionForm provisionForm;
  ServiceForm serviceForm;
  EepromProvisionForm eepromForm;
  Options approved;
  std::future<Completion> task;
  std::atomic<bool> stopping = false;
  std::mutex mutex;
  std::deque<Notice> pending;
  explicit Desktop(const Options& o);
  ~Desktop();
  const Model& model() const { return *options.request.model; }
  bool emulated() const { return emulatorPort(port); }
  bool lcd() const { return model().panel != Panel::None && options.request.lcd.value_or(true); }
  void paint(Canvas& canvas);
  void resize(int width, int height);
  void mouse(Canvas& c, int x, int y);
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
  void chooseMenu(int i);
  void popup(Control id, std::vector<Item> options, int selected, int width);
  void selectItem(int v);
  void dismiss();
  void alert(const std::string& title, const std::string& message);
  void browse(Control id);
  void readFolder(const fs::path& path);
  void chooseFile(bool useFolder);
  void scanRelease(const fs::path& path);
  void readCobba(bool forService);
  void buildProvision();
  void buildEepromProvision();
  void runService(bool write, bool forProvision = false, bool forEepromProvision = false);
  void changePhone(const Model& m);
  void advise();
  void rangePreset(int v);
  void start(Control operation);
  void startEeprom(Control operation, const fs::path& input = {});
  void launch(Options o, bool ask);
  void endTask(Completion result);
  void emit(Notice notice);
  void doAction(Control id, int value);
  std::string* editing(Control id);
  Hit hit(int x, int y) const;
  void setFocus(Control id, bool selectAll = true);
  void changeCaret(int delta);
  void editKey(Key k);
  void selectScroll(int v);
  void extendText(Canvas& c, int x, int y);
  std::string statusText(int part) const;
};
std::string clipped(const std::string& s, int width, Canvas& canvas, Face face, bool tail = false);
size_t previous(const std::string& s, size_t pos);
size_t following(const std::string& s, size_t pos);
void parseServiceIdentityLine(const std::string& line, Completion& result);
void applyProvisionIdentity(ProvisionForm& form, const Completion& result);
void applyEepromProvisionIdentity(EepromProvisionForm& form, const Completion& result);
}  // namespace dct3::ui
