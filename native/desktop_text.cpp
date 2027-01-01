// Shared text editing, selection and clipboard actions for the Win32 and X11 hosts.
#include "skin.hpp"
#include <cctype>
#include <sstream>

namespace dct3::ui {
std::string* Desktop::editing(Control id) {
  switch (id) {
    case Port:
      return &port;
    case BridgePath:
      return bridge.pair ? &bridge.tty : &bridge.link;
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
    case FlashMcu:
      return &layoutForm.mcu;
    case FlashPpm:
      return &layoutForm.ppm;
    case FlashLast:
      return &layoutForm.last;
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
    case ProvOriginalImei:
      return &provisionForm.originalImei;
    case ProvCobba:
      return &provisionForm.cobba;
    case ProvSeccode:
      return &provisionForm.seccode;
    case ProvSerial:
      return &provisionForm.serial;
    case ProvOutput:
      return &provisionForm.output;
    case InFlashImei:
      return &inFlashForm.imei;
    case InFlashOriginalImei:
      return &inFlashForm.originalImei;
    case InFlashCobba:
      return &inFlashForm.cobba;
    case InFlashSeccode:
      return &inFlashForm.seccode;
    case InFlashSerial:
      return &inFlashForm.serial;
    case InFlashFlashCrc:
      return &inFlashForm.flashCrc;
    case InFlashOutput:
      return &inFlashForm.output;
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
    case ThPath:
      return &handsetForm.path;
    case ThCobba:
      return &handsetForm.cobba;
    case ThImei:
      return &handsetForm.imei;
    case ThOriginalImei:
      return &handsetForm.originalImei;
    case ThSeccode:
      return &handsetForm.seccode;
    case ThSerial:
      return &handsetForm.serial;
    case ThLabel:
      return &handsetForm.label;
    case IdImei:
      return &identityForm.imei;
    case IdOriginalImei:
      return &identityForm.originalImei;
    case IdSeccode:
      return &identityForm.seccode;
    case IdSerial:
      return &identityForm.serial;
    case IdLabel:
      return &identityForm.label;
    case IdSource:
      return &identityForm.source;
    case BindCobba:
      return &bindForm.cobba;
    case MemoryEditImei:
      return &memoryEditForm.imei;
    case MemoryEditOriginalImei:
      return &memoryEditForm.originalImei;
    case MemoryEditSeccode:
      return &memoryEditForm.seccode;
    case MemoryEditSerial:
      return &memoryEditForm.serial;
    case MemoryEditCobba:
      return &memoryEditForm.cobba;
    case MemoryEditMsid:
      return &memoryEditForm.msid;
    case MemoryEditFlashCrc:
      return &memoryEditForm.flashCrc;
    case MemoryEditSimlock:
      return &memoryEditForm.simlockSlot;
    default:
      return nullptr;
  }
}
void Desktop::setFocus(Control id, bool all) {
  textMenu.reset();
  selectedDocument = false;
  focus = id;
  anchor = extent = {};
  statusSnapshot.clear();
  selectedText.clear();
  selectedGroup = 0;
  inputStart = 0;
  if (auto s = editing(id)) {
    extent.byte = s->size();
    if (!all) anchor = extent;
  }
  dirty = true;
}
// Follow the enabled controls in their drawing order. The title-bar close
// button shares Cancel with the footer, so put it last in the tab order.
void Desktop::advanceFocus(bool reverse) {
  std::vector<Control> order;
  bool cancel = false;
  for (const auto& hit : controls) {
    const auto id = hit.id;
    if (id == Cancel) cancel = true;
    else if (id != PageUp && id != PageDown && id != ScrollTrack &&
             id != DetailPageUp && id != DetailPageDown && id != DetailScrollTrack &&
             id != Menu && id != TextValue && id != TreeLink && id != TreeToggle &&
             id != Choice && id != FileItem && id != StatusArea && id != Region &&
             std::find(order.begin(), order.end(), id) == order.end())
      order.push_back(id);
  }
  if (cancel) order.push_back(Cancel);
  if (order.empty()) return;
  auto it = std::find(order.begin(), order.end(), focus);
  if (it == order.end()) setFocus(reverse ? order.back() : order.front());
  else if (reverse) setFocus(it == order.begin() ? order.back() : *std::prev(it));
  else setFocus(std::next(it) == order.end() ? order.front() : *std::next(it));
}
namespace {
std::pair<size_t, size_t> selection(const std::string& text, TextPoint anchor, TextPoint caret) {
  return {std::min(text.size(), std::min(anchor.byte, caret.byte)),
          std::min(text.size(), std::max(anchor.byte, caret.byte))};
}
}  // namespace
void Desktop::fieldChanged() {
  if (modal == Modal::MemoryEdit) {
    memoryEditPreviewed = false;
    memoryEditError.clear();
  }
  if (modal == Modal::Passthrough) bridge.error.clear();
  if (modal == Modal::TreeHandset && focus != ThLabel && focus != ThPath)
    handsetForm.identified = false;
  dirty = true;
}
void Desktop::editKey(Key key, bool shift) {
  auto s = editing(focus);
  if (!s) return;
  auto [first, last] = selection(*s, anchor, extent);
  const auto caret = std::min(extent.byte, s->size());
  if (key == Key::DeleteKey || key == Key::Back) {
    if (first == last) {
      if (key == Key::Back) first = previous(*s, caret);
      else last = following(*s, caret);
    }
    if (first == last) return;
    s->erase(first, last - first);
    anchor.byte = extent.byte = first;
    fieldChanged();
    return;
  }
  if (key == Key::Home) extent.byte = 0;
  else if (key == Key::End) extent.byte = s->size();
  else if (key == Key::Left)
    extent.byte = !shift && first != last ? first : previous(*s, caret);
  else if (key == Key::Right)
    extent.byte = !shift && first != last ? last : following(*s, caret);
  else return;
  if (!shift) anchor = extent;
}
void Desktop::paste(std::string s) {
  if (busy) return;
  if (modal == Modal::Closed && focus == ImageFile) {
    // Support a path or a list from Windows Explorer's Copy as path.
    std::vector<fs::path> paths;
    std::istringstream input(s);
    std::string line;
    while (std::getline(input, line)) {
      if (line.ends_with('\r')) line.pop_back();
      if (line.size() > 1 && line.front() == '"' && line.back() == '"')
        line = line.substr(1, line.size() - 2);
      if (line.empty()) continue;
      auto path = fromText(line);
      std::error_code ec;
      if (!fs::is_regular_file(path, ec)) {
        alert("Open flash files", "File not found\n" + line);
        return;
      }
      if (paths.size() == 128) {
        alert("Open flash files", "Select at most 128 files at a time.");
        return;
      }
      paths.push_back(path);
    }
    drop(std::move(paths));
    return;
  }
  auto field = editing(focus);
  if (!field) return;
  s.erase(std::remove_if(s.begin(), s.end(), [](unsigned char c) { return c < 32 || c == 127; }),
          s.end());
  if (s.empty()) return;
  bool cpu = focus == First || focus == Last || focus == FlashMcu || focus == FlashPpm ||
             focus == FlashLast;
  if (cpu) {
    if (s.starts_with("0x") || s.starts_with("0X")) s.erase(0, 2);
    for (auto& c : s) {
      if (!std::isxdigit((unsigned char)c)) return;
      c = char(std::toupper((unsigned char)c));
    }
  }
  const size_t limit = cpu ? 6 : focus == Port ? 256 : 32768;
  auto [first, last] = selection(*field, anchor, extent);
  if (s.empty() || field->size() - (last - first) + s.size() > limit) return;
  field->replace(first, last - first, s);
  anchor.byte = extent.byte = first + s.size();
  if (first < inputStart) inputStart = first;
  fieldChanged();
}
std::string Desktop::statusText(int part) const {
  if (!part) return progress;
  if (part == 1 && offlineEeprom()) return "Offline EEPROM";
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
  extent = {row, x >= textBox.x + textBox.w ? line.size() :
                     textPosition(canvas, line, face, x - textBox.x)};
  dirty = true;
}
size_t textPosition(Canvas& canvas, const std::string& line, Face face, int x) {
  if (x <= 0) return 0;
  // Measure the displayed font. Keep both endpoints on UTF-8 boundaries.
  size_t lo = 0, hi = line.size();
  while (lo < hi) {
    auto left = previous(line, lo + (hi - lo) / 2 + 1);
    auto right = following(line, left);
    int edge = canvas.measure(line.substr(0, left), face) +
               canvas.measure(line.substr(0, right), face);
    if (2 * x < edge)
      hi = left;
    else
      lo = right;
  }
  return lo;
}
size_t Desktop::inputPosition(Canvas& canvas, int x) {
  const auto& line = *editing(focus);
  const auto first = std::min(inputStart, line.size());
  const int left = canvas.measure(line.substr(0, first), dragFont);
  return textPosition(canvas, line, dragFont, left + x - textBox.x - 5);
}
std::string Desktop::copyText() {
  if (focus == TextValue) return selectedText;
  if (focus == ImageFile) {
    std::string paths;
    for (const auto& path : options.files) {
      if (!paths.empty()) paths += '\n';
      paths += pathText(path);
    }
    return paths;
  }
  if (modal == Modal::Popup && highlight >= 0 && highlight < int(items.size()))
    return items[highlight].title;
  if (modal == Modal::Passthrough && !bridge.status.endpoint.empty()) return bridge.status.endpoint;
  if (auto s = editing(focus)) {
    const auto [a, b] = selection(*s, anchor, extent);
    return a == b ? *s : s->substr(a, b - a);
  }
  if (modal == Modal::Question || modal == Modal::Info) return body;
  if (showsText()) return documentText();
  if (modal == Modal::Profiles && treeSel >= 0 && treeSel < int(treeNodes.size()))
    return treeNodes[treeSel].text();
  if (modal == Modal::Passthrough) return bridge.error;
  if (modal == Modal::Browser) return error.empty() ? pathText(folder) : error;
  if (modal == Modal::MemoryView && memorySel >= 0 && memorySel < int(memoryFields.size())) {
    if (!selectedDocument) return memoryFields[memorySel].value;
    auto text = memoryView.summary;
    for (const auto& warning : memoryView.warnings) text += "\n" + warning;
    for (size_t i = 0; i < memoryFields.size(); ++i)
      text += "\n" + memoryFieldSections[i] + " / " + memoryFields[i].name + "\t" +
              memoryFields[i].value;
    for (const auto& line : memoryHexLines) text += "\n" + line;
    return text;
  }
  if (modal != Modal::Closed) {
    std::string all;
    for (const auto& value : textValues)
      if (!value.empty() && !all.ends_with(value)) {
        if (!all.empty()) all += '\n';
        all += value;
      }
    return all;
  }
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

bool TextMenu::enabled(int index) const {
  if (index == 0) return canCopy;
  if (index == 1) return canPaste;
  return index == 2;
}
int TextMenu::itemAt(int x, int y) const {
  if (!box.inset(3).has(x, y)) return -1;
  int row = (y - box.y - 3) / 22;
  return enabled(row) ? row : -1;
}

void Desktop::context(Canvas& c, int x, int y) {
  textMenu.reset();
  dirty = true;
  down = Nil;
  if (modal == Modal::Popup) return;
  auto h = hit(x, y);
  if (h.id == TextValue || h.id == ImageFile || h.id == StatusArea || h.id == LogArea ||
      editing(h.id)) {
    if (h.id == ImageFile) setFocus(h.id);
    else if (h.id == LogArea && (focus != LogArea || anchor == extent)) press(c, x, y, true);
    else if (h.id == StatusArea) press(c, x, y, true);
    else if (h.id == TextValue && !selectedDocument) press(c, x, y);
    else if (h.id != TextValue && h.id != LogArea && h.id != focus) press(c, x, y);
    down = Nil;
  } else if (!busy && (h.id == TreeRow || h.id == MemoryRow || h.id == FileItem)) {
    perform(h.id, h.v);
  } else {
    return;
  }
  const bool canCopy = !copyText().empty();
  const bool canPaste = !busy && (editing(focus) || focus == ImageFile);
  if (!canCopy && !canPaste) return;
  constexpr int width = 182, height = 72;
  Rect box{std::clamp(x, 3, w - width - 4), std::clamp(y, 3, this->h - height - 4), width, height};
  textMenu = TextMenu{box, canCopy, canPaste, canCopy ? 0 : 1};
}
void Desktop::clipboard(ClipboardAction action) {
  textMenu.reset();
  dirty = true;
  switch (action) {
    case ClipboardAction::Copy:
      if (copySelection) copySelection();
      return;
    case ClipboardAction::Paste:
      if (requestPaste && !busy && (editing(focus) || focus == ImageFile)) requestPaste();
      return;
    case ClipboardAction::SelectAll:
      key(Key::Other, "a", true);
      return;
  }
}
void Desktop::textMenuKey(Key k) {
  auto& menu = *textMenu;
  if (k == Key::Escape) textMenu.reset();
  else if (k == Key::Enter && menu.enabled(menu.selected)) clipboard(ClipboardAction(menu.selected));
  else if (k == Key::Down || k == Key::Up) {
    int delta = k == Key::Down ? 1 : 2;
    do {
      menu.selected = (menu.selected + 3 + delta) % 3;
    } while (!menu.enabled(menu.selected));
  }
}
void Desktop::paintTextMenu(Canvas& c) {
  const auto& menu = *textMenu;
  const auto r = menu.box;
  Skin p{c, *this};
  p.fill({r.x + 3, r.y + 3, r.w, r.h}, Deep);
  p.raised(r);
  constexpr const char* labels[] = {"Copy", "Paste", "Select All"};
  constexpr const char* keys[] = {"Ctrl+C", "Ctrl+V", "Ctrl+A"};
  for (int i = 0; i < 3; ++i) {
    const bool selected = menu.selected == i;
    const auto ink = !menu.enabled(i) ? Shadow : selected ? White : Black;
    Rect row{r.x + 3, r.y + 3 + 22 * i, r.w - 6, 22};
    if (selected) p.fill(row, Navy);
    p.word(row.x + 15, row.y + 11, labels[i], Normal, ink);
    p.word(row.x + row.w - 60, row.y + 11, keys[i], Normal, ink);
  }
}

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
}  // namespace dct3::ui
