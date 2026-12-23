#include "desktop.hpp"
#include <algorithm>
#include <cctype>

namespace dct3::ui {
size_t previous(const std::string& s, size_t pos) {
  if (pos) do {
      --pos;
    } while (pos && (s[pos] & 0xc0) == 0x80);
  return pos;
}
size_t following(const std::string& s, size_t pos) {
  if (pos < s.size()) do {
      ++pos;
    } while (pos < s.size() && (s[pos] & 0xc0) == 0x80);
  return pos;
}
void Desktop::chooseMenu(int i) {
  static const std::vector<Item> menus[] = {
      {{"Open image...     Ctrl+O", Open},
       {"FIASCO package...", Package},
       {"Add another file...", Add},
       {"Clear images", ClearFiles},
       {"Choose base...", PickSource},
       {"Clear base", ClearBase},
       {"Set output...", PickOutput},
       {"Reset output", ClearOutput},
       {"Save log...        Ctrl+S", SaveLog},
       {"Exit", Exit}},
      {{"Profile details", Profile},
       {"Check bridge", State},
       {"Service / identity...", Service},
       {"Power off phone (MBUS)", PowerOffPhone},
       {"External EEPROM...", SerialMemoryMenu},
       {"Refresh ports", Refresh},
       {"Identify              F2", Identify},
       {"Read range       F3", Read},
       {"Backup twice    F4", Backup},
       {"Local emulator", Emulator},
       {"Run emulator", Resume},
       {"LCD + lights", Lcd}},
      {{"Plan                      F5", PlanIt},
       {"Simulate              F6", Simulate},
       {"Verify                   F7", Verify},
       {"Toggle compressed reads", CompressRead},
       {"Toggle compressed writes", CompressWrite},
       {"Writer preflight", Preflight},
       {"Provision image...", Provision},
       {"Write...", Write},
       {"Stop                    Esc", Stop}},
      {{"Inspect files", Inspect},
       {"Compare files", Compare},
       {"Split full image", Split},
       {"Join raw parts", Join},
       {"Assemble 0B packs", Assemble},
       {"Check backup", Audit},
       {"Offline chip...", ChipList}},
      {{"Quick start          F1", Help}, {"About...", About}}};
  if (i < 0 || i >= int(std::size(menus))) return;
  popup(Menu, menus[i], 0, 205);
  pop.x = 6 + i * 61;
}
void Desktop::popup(Control id, std::vector<Item> options, int selected, int width) {
  modal = Modal::Popup;
  owner = id;
  items = std::move(options);
  auto it =
      std::find_if(controls.begin(), controls.end(), [&](const Hit& c) { return c.id == id; });
  auto box = it != controls.end() ? it->box : Rect{80, 24, 80, 0};
  if (id == PortList) box.x -= 165;
  if (id == ChipList) box = {192, 25, 0, 0};
  visibleRows = std::min(16, int(items.size()));
  int height = visibleRows * 22 + 6;
  pop = {std::clamp(box.x, 0, w - width), std::min(box.y + box.h, h - height - 4), width, height};
  highlight = std::clamp(selected, 0, int(items.size() - 1));
  top = std::clamp(highlight - visibleRows / 2, 0, int(items.size()) - visibleRows);
  setFocus(Nil);
}
void Desktop::dismiss() {
  if (modal == Modal::Question) {
    progress = checksumQuestion ? "Checksum review cancelled" : "Write cancelled";
    lastResult = "Idle";
    approved = Options{};
  }
  checksumQuestion = false;
  if (modal == Modal::Browser &&
      (owner == ProvBaseBrowse || owner == ProvMcuBrowse || owner == ProvPpmBrowse ||
       owner == ProvEepromBrowse)) {
    modal = Modal::Provision;
    owner = Nil;
    error.clear();
    setFocus(Nil);
    dirty = true;
    return;
  }
  if (modal == Modal::Browser && owner == EepInputBrowse) {
    modal = Modal::EepromProvision;
    owner = Nil;
    error.clear();
    setFocus(Nil);
    dirty = true;
    return;
  }
  modal = Modal::Closed;
  owner = Nil;
  error.clear();
  setFocus(Nil);
  dirty = true;
}
void Desktop::alert(const std::string& caption, const std::string& message) {
  modal = Modal::Info;
  title = caption;
  body = message;
  setFocus(Nil);
}
void Desktop::selectItem(int i) {
  if (i < 0 || i >= int(items.size())) return;
  auto item = items[i];
  auto from = owner;
  dismiss();
  if (from == Menu || from == SerialMemoryMenu) {
    perform(item.id, item.v);
    return;
  }
  if (from == Mode) options.target.scope = Scope(item.v);
  if (from == Package) {
    const auto& p = packages.at(size_t(item.v));
    options.choose(p);
    options.target = Target{};
    marker = p.ppm;
    say("Selected  " + p.summary());
    advise();
    start(Inspect);
  }
  if (from == Phone) changePhone(models[item.v]);
  if (from == PortList) port = item.title;
  if (from == ChipList) {
    options.geometry = item.v < 0 ? nullptr : &chips[item.v];
    say("Offline geometry  " + item.title);
  }
}
void Desktop::browse(Control id) {
  owner = id;
  error.clear();
  title = (eepromInput(id) || id == EepInputBrowse)
              ? "Select an EEPROM backup folder, pair.txt or binary image"
          : id == Open         ? "Open flash image"
          : id == Package    ? "Select a FIASCO file or release folder"
          : id == Add        ? "Add another image or part"
          : id == PickSource ? "Select a backup folder, pair.txt or full dump"
          : id == PickOutput ? "Choose an output folder or new name"
          : id == ProvMcuBrowse    ? "Select MCU image"
          : id == ProvPpmBrowse    ? "Select PPM image"
          : id == ProvEepromBrowse ? "Select virgin EEPROM image"
          : id == ProvBaseBrowse   ? "Select existing image or backup"
                             : "Save log";
  fs::path path;
  if (id == PickSource) path = fromText(source);
  if (id == PickOutput) path = fromText(output);
  if (id == ProvMcuBrowse && !provisionForm.mcu.empty()) path = fromText(provisionForm.mcu);
  if (id == ProvPpmBrowse && !provisionForm.ppm.empty()) path = fromText(provisionForm.ppm);
  if (id == ProvEepromBrowse && !provisionForm.eeprom.empty())
    path = fromText(provisionForm.eeprom);
  if (id == ProvBaseBrowse && !provisionForm.base.empty()) path = fromText(provisionForm.base);
  if (id == EepInputBrowse && !eepromForm.input.empty()) path = fromText(eepromForm.input);
  if ((id == Open || id == Add || id == Package) && !options.files.empty())
    path = options.files[0].parent_path();
  if (path.empty()) path = folder.empty() ? fs::current_path() : folder;
  path = fs::absolute(path);
  auto dir = fs::is_directory(path) ? path : path.parent_path();
  readFolder(dir);
  if (id == SaveLog)
    browserText = "dct3-" + now() + ".log";
  else if (!fs::is_directory(path))
    browserText = pathText(path.filename());
  modal = Modal::Browser;
  setFocus(PathInput);
}
void Desktop::readFolder(const fs::path& dir) {
  auto root = fs::canonical(dir);
  std::vector<Entry> result;
  for (auto& item : fs::directory_iterator(root)) {
    auto name = pathText(item.path().filename());
    std::error_code ec;
    bool folder = item.is_directory(ec);
    if (ec || (!folder && !item.is_regular_file(ec))) continue;
    result.push_back({name, folder});
  }
  std::sort(result.begin(), result.end(), [](const Entry& a, const Entry& b) {
    if (a.dir != b.dir) return a.dir;
    return lower(a.name) < lower(b.name);
  });
  entries = std::move(result);
  folder = root;
  top = 0;
  highlight = -1;
  browserText.clear();
  error.clear();
  setFocus(PathInput);
}
void Desktop::chooseFile(bool useFolder) {
  auto path = browserText.empty() ? folder : folder / fromText(browserText);
  if (useFolder) {
    if (!fs::is_directory(path)) path = folder;
  } else {
    require(!browserText.empty(), "Choose a file or enter a name");
    if (fs::is_directory(path)) {
      readFolder(path);
      return;
    }
  }
  auto name = pathText(path.lexically_normal());
  bool formField = owner == ProvMcuBrowse || owner == ProvPpmBrowse ||
                   owner == ProvEepromBrowse || owner == ProvBaseBrowse;
  if (owner == EepInputBrowse) {
    require(fs::is_directory(path) || fs::is_regular_file(path),
            "Choose a complete EEPROM image or backup directory");
    eepromForm.input = name;
    modal = Modal::EepromProvision;
    owner = Nil;
    error.clear();
    setFocus(Nil);
    dirty = true;
    return;
  }
  if (eepromInput(owner)) {
    const auto action = owner;
    require(fs::is_directory(path) || fs::is_regular_file(path),
            "Choose a complete EEPROM image or backup directory");
    dismiss();
    startEeprom(action, path);
    return;
  }
  switch (owner) {
    case SaveLog: {
      std::string lines;
      for (auto& r : log) lines += r.line + "\n";
      saveText(path, lines);
      say("Log saved  " + name);
      break;
    }
    case PickSource:
      require(fs::is_directory(path) || fs::is_regular_file(path),
              "Choose an existing dump or backup");
      source = name;
      if (fs::is_directory(path) || path.filename() == "pair.txt") options.geometry = nullptr;
      break;
    case PickOutput:
      require(!fs::exists(path) || fs::is_directory(path), "Choose a new file or an output folder");
      output = name;
      break;
    case ProvMcuBrowse:
      require(fs::is_regular_file(path), "File not found");
      provisionForm.mcu = name;
      break;
    case ProvPpmBrowse:
      require(fs::is_regular_file(path), "File not found");
      provisionForm.ppm = name;
      break;
    case ProvEepromBrowse:
      require(fs::is_regular_file(path), "File not found");
      provisionForm.eeprom = name;
      break;
    case ProvBaseBrowse:
      require(fs::is_directory(path) || fs::is_regular_file(path),
              "Choose an existing image or backup folder");
      provisionForm.base = name;
      break;
    case Package:
      require(fs::is_directory(path) || fs::is_regular_file(path),
              "Choose a release file or folder");
      dismiss();
      scanRelease(path);
      return;
    case Open:
    case Add:
      require(fs::is_regular_file(path), "File not found");
      require(owner != Add || options.packageCode.empty(),
              "Open a new image to replace the chosen language pack");
      options.packageCode.clear();
      if (owner == Open) options.files.clear();
      options.files.push_back(path);
      advise();
      dismiss();
      start(Inspect);
      return;
    default:
      break;
  }
  if (formField) {
    modal = Modal::Provision;
    owner = Nil;
    error.clear();
    setFocus(Nil);
    dirty = true;
    return;
  }
  dismiss();
}
std::string* Desktop::editing(Control id) {
  switch (id) {
    case Port:
      return &port;
    case Source:
      return &source;
    case Output:
      return &output;
    case First:
      return &first;
    case Last:
      return &last;
    case PathInput:
      return &browserText;
    case ProvBase:
      return &provisionForm.base;
    case ProvMcu:
      return &provisionForm.mcu;
    case ProvPpm:
      return &provisionForm.ppm;
    case ProvEeprom:
      return &provisionForm.eeprom;
    case ProvImei:
      return &provisionForm.imei;
    case ProvCobba:
      return &provisionForm.cobba;
    case ProvSeccode:
      return &provisionForm.seccode;
    case ProvSerial:
      return &provisionForm.serial;
    case ProvOutput:
      return &provisionForm.output;
    case SvcImei:
      return &serviceForm.imei;
    case SvcCobba:
      return &serviceForm.cobba;
    case SvcMsid:
      return &serviceForm.msid;
    case SvcFlashCrc:
      return &serviceForm.flashCrc;
    case EepInput:
      return &eepromForm.input;
    case EepImei:
      return &eepromForm.imei;
    case EepCobba:
      return &eepromForm.cobba;
    case EepSeccode:
      return &eepromForm.seccode;
    case EepFlashCrc:
      return &eepromForm.flashCrc;
    case EepOutput:
      return &eepromForm.output;
    default:
      return nullptr;
  }
}
void Desktop::setFocus(Control id, bool all) {
  focus = id;
  anchor = extent = {};
  statusSnapshot.clear();
  auto s = editing(id);
  selectedAll = all && s && !s->empty();
  caret = s ? int(s->size()) : 0;
  dirty = true;
}
void Desktop::changeCaret(int direction) {
  if (auto s = editing(focus)) {
    if (selectedAll)
      caret = direction < 0 ? 0 : int(s->size());
    else
      caret = int(direction < 0 ? previous(*s, caret) : following(*s, caret));
    selectedAll = false;
    dirty = true;
  }
}
void Desktop::editKey(Key key) {
  auto s = editing(focus);
  if (!s) return;
  if (key == Key::Home || key == Key::End) {
    caret = key == Key::Home ? 0 : int(s->size());
    selectedAll = false;
    return;
  }
  if (key == Key::Left || key == Key::Right) {
    changeCaret(key == Key::Left ? -1 : 1);
    return;
  }
  if (key == Key::DeleteKey || key == Key::Back) {
    if (selectedAll) {
      s->clear();
      selectedAll = false;
      caret = 0;
      return;
    }
    size_t a = key == Key::Back ? previous(*s, caret) : size_t(caret);
    size_t b = key == Key::Back ? size_t(caret) : following(*s, caret);
    s->erase(a, b - a);
    caret = int(a);
  }
}
void Desktop::paste(std::string s) {
  if (busy) return;
  auto field = editing(focus);
  if (!field) return;
  s.erase(std::remove_if(s.begin(), s.end(), [](unsigned char c) { return c < 32 || c == 127; }),
          s.end());
  if (s.empty()) return;
  bool cpu = focus == First || focus == Last;
  if (cpu) {
    if (s.starts_with("0x") || s.starts_with("0X")) s.erase(0, 2);
    for (auto& c : s) {
      if (!std::isxdigit((unsigned char)c)) return;
      c = char(std::toupper((unsigned char)c));
    }
  }
  size_t limit = cpu ? 6 : focus == Port ? 256 : 4096;
  if ((selectedAll ? 0 : field->size()) + s.size() > limit) return;
  if (selectedAll) {
    field->clear();
    caret = 0;
    selectedAll = false;
  }
  field->insert(size_t(caret), s);
  caret += int(s.size());
  dirty = true;
}
std::string Desktop::statusText(int part) const {
  if (!part) return progress;
  if (part == 1) return port.empty() ? "No port selected" : port;
  return lastResult;
}
void Desktop::extendText(Canvas& canvas, int x, int y) {
  const bool messages = focus == LogArea;
  int row = 0;
  if (messages) {
    const int shown = std::min(logRows, int(log.size()));
    if (!shown) return;
    const int limit = int(log.size()) - shown;
    if (y < textBox.y) ++logFromEnd;
    if (y >= textBox.y + textBox.h) --logFromEnd;
    logFromEnd = std::clamp(logFromEnd, 0, limit);
    row = limit - logFromEnd + std::clamp((y - textBox.y) / LogHeight, 0, shown - 1);
  }
  const auto& line = messages ? log[row].line : statusSnapshot;
  const auto face = messages ? Face::Fixed : Face::Normal;
  // Measure the displayed font. Keep both endpoints on UTF-8 boundaries.
  size_t lo = 0, hi = line.size();
  if (x >= textBox.x + textBox.w) lo = hi;
  while (lo < hi) {
    auto left = previous(line, lo + (hi - lo) / 2 + 1);
    auto right = following(line, left);
    int edge = canvas.measure(line.substr(0, left), face) +
               canvas.measure(line.substr(0, right), face);
    if (2 * (x - textBox.x) < edge)
      hi = left;
    else
      lo = right;
  }
  extent = {row, lo};
  dirty = true;
}
std::string Desktop::copyText() {
  if (auto s = editing(focus)) return *s;
  if (modal == Modal::Question) return approved.approval;
  std::string text;
  auto [a, b] = std::minmax(anchor, extent);
  if (focus == StatusArea) return statusSnapshot.substr(a.byte, b.byte - a.byte);
  if (focus == LogArea && a != b && b.row < int(log.size())) {
    for (int i = a.row; i <= b.row; ++i) {
      if (i != a.row) text += '\n';
      const auto& line = log[i].line;
      auto first = i == a.row ? a.byte : 0;
      text += line.substr(first, (i == b.row ? b.byte : line.size()) - first);
    }
    return text;
  }
  for (auto& row : log) text += row.line + "\n";
  return text;
}
void Desktop::selectScroll(int v) {
  if (modal == Modal::Popup || modal == Modal::Browser) {
    int n = modal == Modal::Popup ? int(items.size()) : int(entries.size());
    top = std::clamp(top + v, 0, std::max(0, n - visibleRows));
  } else
    logFromEnd = std::max(0, logFromEnd - v);
  dirty = true;
}
void Desktop::wheel(int direction) { selectScroll(direction * 3); }
Hit Desktop::hit(int x, int y) const {
  for (auto it = controls.rbegin(); it != controls.rend(); ++it)
    if (it->box.has(x, y)) return *it;
  return {{0, 0, 0, 0}, Nil};
}
void Desktop::mouse(Canvas& canvas, int x, int y) {
  if (mouseX == x && mouseY == y) return;
  mouseX = x;
  mouseY = y;
  if (down == LogArea || down == StatusArea) extendText(canvas, x, y);
  auto what = hit(x, y);
  if (modal == Modal::Popup && what.id == Choice && highlight != what.v) {
    highlight = what.v;
    dirty = true;
  }
  if (down != Nil) dirty = true;
}
void Desktop::press(Canvas& canvas, int x, int y, bool twice) {
  mouse(canvas, x, y);
  Hit c = hit(x, y);
  if (c.id == Nil && modal == Modal::Popup) {
    dismiss();
    return;
  }
  if (c.id == LogArea || c.id == StatusArea) {
    setFocus(c.id);
    textBox = c.box;
    if (focus == StatusArea) {
      statusPart = c.v;
      statusSnapshot = statusText(c.v);
    }
    extendText(canvas, x, y);
    anchor = extent;
    if (twice) {
      anchor.byte = 0;
      extent.byte = focus == StatusArea ? statusSnapshot.size()
                    : log.empty()      ? 0
                                       : log[extent.row].line.size();
    } else
      down = c.id;
    return;
  }
  if (busy && c.id != Stop && c.id != PageUp && c.id != PageDown && c.id != ScrollTrack)
    return;
  if (twice && c.id == FileItem) {
    perform(FileItem, c.v);
    perform(SelectPath);
    return;
  }
  if (editing(c.id)) {
    setFocus(c.id);
    return;
  }
  if (modal == Modal::Closed) setFocus(Nil);
  down = c.id;
  downValue = c.v;
  dirty = true;
}
void Desktop::release(Canvas& canvas, int x, int y) {
  if (down == LogArea || down == StatusArea) {
    if (x != mouseX || y != mouseY) extendText(canvas, x, y);
    if (down == StatusArea && anchor == extent) {
      anchor.byte = 0;
      extent.byte = statusSnapshot.size();
    }
    down = Nil;
    dirty = true;
    return;
  }
  auto what = hit(x, y);
  bool action = down != Nil && down == what.id && what.v == downValue;
  down = Nil;
  dirty = true;
  if (action) perform(what.id, what.v);
}
void Desktop::key(Key k, const std::string& s, bool ctrl, bool shift, bool alt) {
  dirty = true;
  if (k == Key::Escape) {
    if (modal != Modal::Closed)
      dismiss();
    else if (busy)
      perform(Stop);
    else
      setFocus(Nil);
    return;
  }
  if (focus == LogArea && modal == Modal::Closed && (k == Key::Home || k == Key::End)) {
    setFocus(LogArea);
    logFromEnd = k == Key::Home ? std::max(0, int(log.size()) - logRows) : 0;
    return;
  }
  if (ctrl && lower(s) == "a" && modal == Modal::Closed) {
    if (focus == StatusArea) {
      anchor.byte = 0;
      extent.byte = statusSnapshot.size();
      return;
    }
    if ((focus == LogArea || focus == Nil) && !log.empty()) {
      setFocus(LogArea);
      extent = {int(log.size()) - 1, log.back().line.size()};
      return;
    }
  }
  if (busy) {
    if (k == Key::PgUp || k == Key::PgDn) selectScroll(k == Key::PgUp ? -logRows : logRows);
    return;
  }
  if (modal == Modal::Question || modal == Modal::Info) {
    if (k == Key::Enter) perform(Cancel);
    return;
  }
  if (modal == Modal::Provision || modal == Modal::Service ||
      modal == Modal::EepromProvision) {
    if (k == Key::Tab) {
      const Control ptab[] = {ProvBase,    ProvMcu,     ProvPpm,      ProvEeprom,
                              ProvImei,    ProvCobba,   ProvSeccode,  ProvSerial,
                              ProvOutput,  ProvReadCobba, ProvReadIdentity, ProvFbus,
                              ProvBuild};
      const Control stab[] = {SvcImei,  SvcCobba,    SvcMsid, SvcFlashCrc, SvcSimlock,
                              SvcVerifyOnly, SvcFbus, SvcReset, SvcReadCobba, SvcRead, SvcWrite};
      const Control etab[] = {EepInput, EepInputBrowse, EepImei, EepCobba, EepReadCobba,
                              EepSeccode, EepFlashCrc, EepOutput, EepReadIdentity, EepFbus,
                              EepBuild};
      const Control* tab = modal == Modal::Provision ? ptab
                            : modal == Modal::EepromProvision ? etab
                                                               : stab;
      const int n = modal == Modal::Provision
                        ? int(sizeof(ptab) / sizeof(ptab[0]))
                        : modal == Modal::EepromProvision
                              ? int(sizeof(etab) / sizeof(etab[0]))
                              : int(sizeof(stab) / sizeof(stab[0]));
      int pos = int(std::find(tab, tab + n, focus) - tab);
      if (pos == n) pos = shift ? 0 : -1;
      setFocus(tab[(pos + (shift ? -1 : 1) + n) % n]);
      return;
    }
    if (k == Key::Enter) {
      if (editing(focus) || focus == Nil)
        perform(modal == Modal::Provision ? ProvBuild
                : modal == Modal::EepromProvision ? EepBuild
                                                   : SvcWrite);
      else
        perform(focus);
      return;
    }
    if (k == Key::Space && !editing(focus)) {
      perform(focus);
      return;
    }
    if (ctrl && lower(s) == "a") {
      setFocus(focus);
      return;
    }
    if (!s.empty())
      paste(s);
    else
      editKey(k);
    return;
  }
  if (modal == Modal::Browser || modal == Modal::Popup) {
    bool menu = modal == Modal::Popup;
    if (k == Key::Enter) {
      if (menu)
        perform(Choice, highlight);
      else
        perform(SelectPath);
      return;
    }
    if (k == Key::Up || k == Key::Down || k == Key::PgUp || k == Key::PgDn ||
        (menu && (k == Key::Home || k == Key::End))) {
      int n = menu ? int(items.size()) : int(entries.size());
      if (!n) return;
      int delta = k == Key::Up     ? -1
                  : k == Key::Down ? 1
                  : k == Key::PgUp ? -visibleRows
                  : k == Key::PgDn ? visibleRows
                  : k == Key::Home ? -n
                                   : n;
      highlight = std::clamp(highlight + delta, 0, n - 1);
      top = std::clamp(top, std::max(0, highlight - visibleRows + 1), highlight);
      if (!menu) {
        perform(FileItem, highlight);
        setFocus(PathInput);
      }
      return;
    }
    if (menu) {
      if (!s.empty()) {
        for (size_t i = 1; i <= items.size(); ++i) {
          int ix = (highlight + int(i)) % int(items.size());
          if (lower(items[ix].title).starts_with(lower(s))) {
            highlight = ix;
            top = std::max(0, highlight - visibleRows + 1);
            break;
          }
        }
      }
      return;
    }
    if (alt && k == Key::Left) {
      perform(UpOne);
      return;
    }
  }
  if (ctrl && lower(s) == "a") {
    setFocus(focus);
    return;
  }
  if (ctrl && lower(s) == "o" && modal == Modal::Closed) {
    perform(Open);
    return;
  }
  if (ctrl && lower(s) == "s" && modal == Modal::Closed) {
    perform(SaveLog);
    return;
  }
  if (ctrl || alt) return;
  if (k == Key::Tab && modal == Modal::Closed) {
    constexpr Control tab[] = {Phone, Port,   Relay,  Button, Emulator, Lcd,  State,  Resume,
                               Open,  Source, Output, Mode,   First,    Last, Custom, Simulate};
    int pos = int(std::find(std::begin(tab), std::end(tab), focus) - std::begin(tab));
    int n = int(std::size(tab));
    if (pos == n) pos = shift ? 0 : -1;
    setFocus(tab[(pos + (shift ? -1 : 1) + n) % n]);
    return;
  }
  if (k == Key::Enter || (k == Key::Space && !editing(focus))) {
    if (!editing(focus))
      perform(focus);
    else
      setFocus(Nil);
    return;
  }
  if (modal == Modal::Closed && k >= Key::F1 && k <= Key::F7) {
    constexpr Control cmds[] = {Help, Identify, Read, Backup, PlanIt, Simulate, Verify};
    perform(cmds[int(k) - int(Key::F1)]);
    return;
  }
  if (k == Key::PgUp || k == Key::PgDn) {
    selectScroll(k == Key::PgUp ? -logRows : logRows);
    return;
  }
  if (!s.empty())
    paste(s);
  else
    editKey(k);
}
}  // namespace dct3::ui
