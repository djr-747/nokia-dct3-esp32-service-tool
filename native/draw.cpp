// Shared classic desktop chrome. OS adapters supply the window, bitmap and
// text metrics. Control bounds are shared by the renderer and hit testing.
#include "skin.hpp"
#include "power.hpp"
#include <algorithm>
#include <sstream>

namespace dct3::ui {
using std::string;
void Canvas::capture(const fs::path& name, int width, int height) {
  const unsigned row = (width * 3 + 3) & ~3u;
  Bytes bmp(54 + height * row, 0);
  auto put = [&](int p, unsigned v) {
    for (int i = 0; i < 4; ++i) bmp[p + i] = v >> (i * 8);
  };
  bmp[0] = 'B';
  bmp[1] = 'M';
  put(2, unsigned(bmp.size()));
  put(10, 54);
  put(14, 40);
  put(18, width);
  put(22, height);
  bmp[26] = 1;
  bmp[28] = 24;
  put(34, height * row);
  for (int y = 0; y < height; ++y)
    for (int x = 0; x < width; ++x) {
      auto rgb = pixel(x, y);
      auto i = 54 + (height - 1 - y) * row + 3 * x;
      bmp[i] = rgb;
      bmp[i + 1] = rgb >> 8;
      bmp[i + 2] = rgb >> 16;
    }
  saveNew(name, bmp);
}
string clipped(const string& s, int width, Canvas& c, Face face, bool tail) {
  if (c.measure(s, face) <= width) return s;
  int room = width - c.measure("...", face);
  if (room <= 0) return "";
  size_t a = tail ? s.size() : 0;
  auto part = [&](size_t pos) { return tail ? s.substr(pos) : s.substr(0, pos); };
  while (tail ? a > 0 : a < s.size()) {
    auto b = tail ? previous(s, a) : following(s, a);
    if (c.measure(part(b), face) > room) break;
    a = b;
  }
  return tail ? "..." + part(a) : part(a) + "...";
}
namespace {
string baseDisplay(const string& text) {
  if (text.starts_with("board://")) {
    auto rest = text.substr(8);
    auto slash = rest.find('/');
    if (slash != string::npos)
      return "Handset " + rest.substr(0, slash) + "    " + timestamp(rest.substr(slash + 1)) + " UTC";
  }
  if (text.starts_with("recipe://")) return "Library recipe " + text.substr(9);
  return text;
}
}  // namespace

void Desktop::paint(Canvas& c) {
  controls.clear();
  textValues.clear();
  Skin p{c, *this, foreground(Modal::Closed)};
  p.fill({0, 0, w, h}, Silver);
  const auto& m = model();
  bool emu = emulated();
  const string menus[] = {"File", "Phone", "Flash", "Tools", "Help"};
  for (int i = 0; i < 5; ++i) {
    const auto box = menuBox(i, false);
    p.reg(box, Menu, i);
    bool open = modal == Modal::Popup && popupReturn == Modal::Closed && menuIndex == i;
    if (open) p.fill(box, Navy);
    p.centre(box, menus[i], Normal, open ? White : Black);
  }
  string heading = offlineEeprom() ? "Offline EEPROM" :
                   emu ? "D3FP/1     Emulator" : "ESP32     921600 8N1";
  p.word(w - c.measure(heading, Normal) - 12, 12, heading, Normal, Deep);
  p.frame({0, 23, w, 2}, Shadow, White);
  const Control tools[] = {StoreProfiles, Open, Add, Inspect, Identify, Read, Backup,
                           PlanIt, Write, Verify, Stop};
  const string captions[] = {"Library", "Open", "Add", "Inspect", "Identify", "Read",
                             "Backup", "Plan", "Write", "Verify", "Stop"};
  const int toolWidth = std::min(60, (w - 213) / 11 - 2);
  int x = 8;
  for (int i = 0; i < int(std::size(tools)); ++i) {
    if (i == 4 || i == 7 || i == 10) {
      p.frame({x + 3, 30, 2, 48}, Shadow, White);
      x += 10;
    }
    p.tool({x, 29, toolWidth, 51}, tools[i], captions[i]);
    x += toolWidth + 2;
  }
  p.panel({x + 3, 29, w - x - 12, 51});

  p.group({8, 93, w - 16, 77}, offlineEeprom() ? "External EEPROM" : "Connection");
  if (!offlineEeprom() && !emu) {
    const string tip = connectionHint(options.request.power, &m);
    const int width = std::min(w - 128, c.measure(tip, Face::Small) + 10);
    p.fill({108, 85, width, 16}, Silver);
    p.value({109, 85, width - 2, 16}, tip, tip, Face::Small, Deep);
  }
  p.word(20, 119, "Phone");
  p.combo({73, 106, 173, 25}, Phone, string(m.name) + "    " + m.product);
  if (offlineEeprom()) {
    const int step = (w - 263 - 20 + 8) / 4;
    p.push({263, 106, step - 8, 25}, EeCheck, "Check file...");
    p.push({263 + step, 106, step - 8, 25}, EeRepair, "Repair a copy...");
    p.push({263 + 2 * step, 106, step - 8, 25}, EeProvision, "Provision file...");
    p.push({263 + 3 * step, 106, step - 8, 25}, Profile, "Phone details");
    p.word(20, 149, "Use an " + std::to_string(m.board.i2c.kib) +
                    " KiB EEPROM file. No phone or ESP32 required. Repair saves a new copy.", Normal, Deep);
  } else {
    p.word(263, 119, "Port");
    p.input({299, 106, w - 626, 25}, Port, port, "COM or /dev/ttyUSB", false, false);
    p.push({w - 327, 106, 20, 25}, PortList, "");
    p.push({w - 298, 106, 75, 25}, Refresh, emu ? "Detect" : "Refresh");
    p.push({w - 216, 106, 73, 25}, emu ? Profile : State, emu ? "Details" : "Check");
    p.push({w - 136, 106, 116, 25}, emu ? Resume : Profile, emu ? "Run emulator" : "Phone details");
    p.word(20, 149, "Power");
    const auto& setup = setupOf(options.request.power);
    const int lcdX = w - 244 - c.measure("LCD + lights", Normal);
    p.combo({73, 136, 173, 25}, PowerList, emu ? "Emulator" : powerName(setup.mode, &m));
    const string outputHint = emu ? "Local connection" : setup.output;
    p.value({260, 137, lcdX - 271, 23}, outputHint, outputHint, Normal, Deep);
    if (m.panel != Panel::None)
      p.choice(lcdX, 149, Lcd, "LCD + lights", lcd());
    else if (m.board.i2c.kib)
      p.push({lcdX, 137, w - 224 - lcdX, 24}, SerialMemoryMenu, "EEPROM...");
    if (emu)
      p.choice(w - 210, 149, Stay, "Stay in flash mode", options.stay);
    else
      p.push({w - 216, 137, 196, 24}, Passthrough, "Serial passthrough...    F8");
  }

  p.group({8, 183, w - 16, 151}, "Flash files");
  const int left = 101;
  string names;
  for (auto& path : options.files) {
    if (!names.empty()) names += "  +  ";
    names += pathText(options.files.size() == 1 ? path : path.filename());
  }
  if (!options.packageCode.empty()) names += "   [PPM " + options.packageCode + "]";
  p.word(20, 209, "Flash file");
  p.input({left, 197, w - left - 174, 24}, ImageFile, names,
          "Open a full backup, MCU, PPM or custom .fls");
  p.push({w - 166, 197, 71, 24}, Open, "Open...");
  p.push({w - 89, 197, 69, 24}, Add, "Add...");
  p.word(20, 240, "Base");
  p.input({left, 228, w - left - 174, 24}, Source,
          focus == Source ? source : baseDisplay(source),
          emu ? "Board backup, write reads the emulator."
              : "Choose a verified backup, pair.txt or full dump");
  p.push({w - 166, 228, 71, 24}, PickSource, "Browse...");
  p.push({w - 89, 228, 69, 24}, ClearBase, "Clear");
  p.word(20, 271, "Output");
  p.input({left, 259, w - left - 174, 24}, Output, output,
          "Automatic     " + pathText(fs::path("dct3-output") / Workspace::folderName(m, activeBoard, emu)));
  p.push({w - 166, 259, 71, 24}, PickOutput, "Browse...");
  p.push({w - 89, 259, 69, 24}, ClearOutput, "Reset");
  p.word(20, 309, "Write mode");
  p.combo({left, 296, 142, 25}, Mode, ScopeLabels[int(options.target.scope)]);
  p.word(254, 309, "Start");
  p.input({294, 296, 74, 25}, First, first, "", true);
  p.word(379, 309, "End");
  p.input({412, 296, 74, 25}, Last, last, "", true);
  p.choice(498, 309, Custom, "Custom", options.target.custom);
  if (options.recovery)
    p.word(577, 309, "Recovery + verify", Bold, Red);
  else {
    p.choice(577, 309, FastWrite, "Fast", options.fast);
    p.choice(638, 309, VerifyFull, "Verify", options.verify);
  }
  p.push({w - 127, 296, 107, 25}, Simulate, "Simulate   F6");

  paintMap(c);

  int bottom = h - 63;
  p.group({8, 408, w - 16, bottom - 408}, "Messages");
  const string hint = "Drag to select    Ctrl+C to copy";
  p.fill({108, 400, c.measure(hint, Face::Small) + 8, 16}, Silver);
  p.word(112, 408, hint, Face::Small, Deep);
  p.push({w - 163, 397, 84, 22}, SaveLog, "Save log...");
  p.push({w - 74, 397, 56, 22}, ClearLog, "Clear");
  Rect area{17, 423, w - 34, bottom - 432};
  p.well(area);
  p.reg({area.x + 6, area.y + 4, area.w - 27, area.h - 8}, LogArea);
  logRows = std::max(1, (area.h - 7) / LogHeight);
  int shown = std::min(int(log.size()), logRows);
  logFromEnd = std::clamp(logFromEnd, 0, int(log.size()) - shown);
  int begin = int(log.size()) - logFromEnd - shown;
  c.clip({area.x + 3, area.y + 3, area.w - 24, area.h - 6});
  for (int i = 0; i < shown; ++i) {
    auto& row = log[begin + i];
    p.selectable(area.x + 6, area.y + 12 + i * LogHeight, row.line, Fixed, row.color,
                 begin + i, focus == LogArea);
  }
  c.unclip();
  p.scroll(area.x + area.w - 19, area.y + 2, area.h - 4, int(log.size()), logRows, begin);
  Rect bar{9, h - 55, w - 77, 21};
  p.well(bar, Silver);
  int bars = (bar.w - 6) / 11;
  for (int i = 0; i < int(percent) * bars / 100; ++i)
    p.fill({bar.x + 3 + i * 11, bar.y + 3, 9, bar.h - 6}, Navy);
  p.centre({w - 67, h - 55, 59, 21}, std::to_string(percent) + "%", Bold);
  auto status = [&](int x, int width, int part, Color col = Black) {
    p.frame({x, h - 26, width, 22}, Shadow, White);
    p.reg({x + 6, h - 25, width - 12, 20}, StatusArea, part);
    auto text = statusText(part);
    p.selectable(x + 6, h - 15, clipped(text, width - 12, c, Normal), Normal, col, 0,
                 focus == StatusArea && statusPart == part && statusSnapshot == text);
  };
  status(5, w - 332, 0, lastResult == "Error" ? Red : Black);
  status(w - 324, 208, 1);
  status(w - 113, 108, 2, lastResult == "Error" ? Red : Navy);

  // No click through to the programmer from a file picker or confirmation.
  const auto page = modal == Modal::Popup ? popupReturn : modal;
  if (page != Modal::Closed) {
    // Keep the originating form visible without making it interactive.
    if (page == Modal::Question && question == Question::BatteryRead &&
        batteryRead.parent != Modal::Closed)
      paintModal(c, batteryRead.parent);
    else if ((page == Modal::Question && question == Question::DeleteIdentity) ||
        (page == Modal::Info && infoReturn == Modal::Profiles))
      paintModal(c, Modal::Profiles);
    else if (page == Modal::Info && infoReturn != Modal::Closed && infoReturn != Modal::Popup)
      paintModal(c, infoReturn);
    controls.clear();
    textValues.clear();
    paintModal(c, page);
  }
  if (modal == Modal::Popup) {
    // Resolve the anchor against the freshly painted page, including the
    // main window. Only the popup's controls should receive input afterwards.
    positionPopup();
    controls.clear();
    textValues.clear();
    paintPopup(c);
  }
  if (busy && powerPrompt != PowerPrompt::None) {
    controls.clear();
    textValues.clear();
    const Rect prompt{(w - 490) / 2, (h - 146) / 2, 490, 146};
    p.foreground = true;
    string title, headline, tip, button = "Stop";
    Control action = Stop;
    switch (powerPrompt) {
      case PowerPrompt::PressPower:
        title = "Power button";
        headline = "ARMED    Press and release the power key now";
        tip = m.board.chargerStart ? "A brief press is enough. Leave the charger unplugged."
                                   : "Start the radio now. The charger relay stays off.";
        break;
      case PowerPrompt::SwitchOff:
        title = "Power button";
        headline = "WAIT    Switch the phone off";
        tip = m.board.chargerStart ? "Reseat the battery if needed. Wait for ARMED before pressing power."
                                   : "Switch off the radio and wait for ARMED.";
        break;
      case PowerPrompt::StartingService:
        title = powerName(options.request.power);
        headline = "Starting the phone";
        tip = options.request.power == Power::DualRelay
                  ? "Both relays stay on until the service session ends."
                  : "The charger relay stays on until the service session ends.";
        break;
      case PowerPrompt::HoldingPower:
        title = "Wake from charging (FBUS)";
        headline = "Phone restarted. Check the display.";
        tip = "Dual relay is on. Stop disconnects both supplies.";
        break;
      case PowerPrompt::SavingSettings:
        title = exitPending ? "Reset UI settings - close pending" : "Reset UI settings";
        headline = "Identity verified. Waiting for the reset reply.";
        tip = "Keep power on. Saving may continue after the reply.";
        action = Nil;
        break;
      case PowerPrompt::ReleaseAfterReset:
        title = exitPending ? "Reset UI settings - close pending" : "Reset UI settings";
        headline = "Reset reported. Persistence not verified.";
        tip = exitPending ? "Once saving finishes, release the relay to close the window."
                          : "Let the phone finish saving before releasing the relay.";
        button = cutsSupply(options.request.power) ? "Release power" : "Release charger";
        action = ReleasePower;
        break;
      case PowerPrompt::None:
        break;
    }
    p.window(prompt, title);
    p.word(prompt.x + 16, prompt.y + 49, headline, Bold, Navy);
    p.value({prompt.x + 13, prompt.y + 66, prompt.w - 26, 22}, tip, tip);
    const int buttonWidth = action == ReleasePower ? 146 : 126;
    p.push({prompt.x + prompt.w - 16 - buttonWidth, prompt.y + 105, buttonWidth, 26}, action, button);
  } else if (textMenu) paintTextMenu(c);
}

void Desktop::paintModal(Canvas& c, Modal page) {
  Skin p{c, *this, foreground(page)};
  auto note = [&](int x, int y, int right, const string& text) {
    p.value({x - 3, y - 9, right - x + 6, 18}, text, text, Normal, Deep);
  };
  if (page == Modal::FlashLayout) return paintLayout(c);
  if (page == Modal::Passthrough) return paintBridge(c);
  if (page == Modal::Browser) {
    int width = std::min(w - 48, 726), height = std::min(h - 46, 502);
    Rect dialog{(w - width) / 2, (h - height) / 2, width, height};
    int x = dialog.x + 13, y = dialog.y + 36, inner = width - 26;
    p.window(dialog, browserCaption);
    p.word(x, y + 12, "Folder");
    p.well({x + 58, y, inner - 131, 24});
    p.value({x + 61, y + 3, inner - 137, 18},
            clipped(pathText(folder), inner - 146, c, Normal, true), pathText(folder));
    p.push({x + inner - 65, y, 65, 24}, UpOne, "Up");
    Rect list{x, y + 33, inner, height - 181};
    p.well(list);
    visibleRows = (list.h - 6) / 20;
    int count = int(entries.size());
    top = std::clamp(top, 0, std::max(0, count - visibleRows));
    for (int j = 0; j < visibleRows && top + j < count; ++j) {
      int idx = top + j;
      auto& f = entries[idx];
      Rect r{list.x + 3, list.y + 3 + 20 * j, list.w - 23, 20};
      p.reg(r, FileItem, idx);
      bool picked = idx == highlight;
      if (picked) p.fill(r, Navy);
      int a = r.x + 6, b = r.y + 4;
      if (f.dir) {
        p.fill({a, b, 7, 3}, 0xb07700);
        p.fill({a, b + 2, 15, 10}, 0xffd669);
        p.frame({a, b + 2, 15, 10}, 0xb07700, Deep);
      } else {
        p.fill({a + 2, b - 1, 10, 14}, White);
        p.frame({a + 2, b - 1, 10, 14}, Shadow, Deep);
        p.fill({a + 4, b + 3, 5, 1}, Navy);
      }
      p.word(a + 23, r.y + 10, clipped(f.name, r.w - 35, c, Normal), Normal,
             picked ? White : Black);
    }
    p.scroll(list.x + list.w - 19, list.y + 2, list.h - 4, count, visibleRows, top);
    y = list.y + list.h + 10;
    p.word(x, y + 12, "Name");
    p.input({x + 58, y, inner - 58, 25}, PathInput, browserText, "File or full path");
    p.value({x - 3, y + 39, inner + 6, 20}, error, error, Normal, Red);
    p.push({x, y + 65, 132, 26}, NewFolder, "New folder");
    if (eepromInput(owner) || owner == EepInputBrowse || owner == PickOutput ||
        owner == PickSource || owner == Package || owner == ProvBaseBrowse ||
        owner == TreePathBrowse || owner == TreeRecipeBrowse || owner == TreeBundleBrowse)
      p.push({x + 140, y + 65, 132, 26}, Folder, "Use folder");
    p.push({x + inner - 195, y + 65, 92, 26}, SelectPath,
           owner == SaveLog      ? "Save"
           : owner == PickOutput ? "Choose"
                                 : "Open");
    p.push({x + inner - 94, y + 65, 94, 26}, Cancel, "Cancel");
    return;
  }
  if (page == Modal::Provision) {
    int width = std::min(w - 48, 720), height = std::min(h - 44, 540);
    Rect dialog{(w - width) / 2, (h - height) / 2, width, height};
    p.window(dialog, "Provision / identity image");
    int x = dialog.x + 18, right = dialog.x + width - 18;
    int inputX = x + 118, inputW = right - inputX;
    int y = dialog.y + 44;
    auto row = [&](const string& label, Control id, const string& value,
                   const string& hint, bool mono = false, Control browse = Nil) {
      p.word(x, y + 12, label);
      int w = inputW - (browse != Nil ? 80 : 0);
      string shown = value;
      if (id == ProvBase && focus != ProvBase) shown = baseDisplay(value);
      p.input({inputX, y, w, 24}, id, shown, hint, mono);
      if (browse != Nil)
        p.push({right - 72, y, 72, 24}, browse,
               browse == ProvBaseBrowse ? "Choose..." : "Browse...");
      y += 34;
    };
    row("Base image", ProvBase, provisionForm.base,
        "Existing image or backup; optional", false, ProvBaseBrowse);
    row("MCU", ProvMcu, provisionForm.mcu, "MCU binary", false, ProvMcuBrowse);
    row("PPM", ProvPpm, provisionForm.ppm, "PPM binary", false, ProvPpmBrowse);
    row("Virgin EEPROM", ProvEeprom, provisionForm.eeprom, "Virgin EEPROM", false,
        ProvEepromBrowse);
    row("IMEI", ProvImei, provisionForm.imei, "15 digits", true);
    row("Original IMEI", ProvOriginalImei, provisionForm.originalImei,
        "15 digits; blank copies IMEI", true);
    p.word(x, y + 12, "COBBA");
    p.input({inputX, y, inputW - 104, 24}, ProvCobba, provisionForm.cobba,
            "8 hex digits; blank reads live", true);
    p.push({right - 96, y, 96, 24}, ProvReadCobba, "Read COBBA");
    y += 34;
    p.word(x, y + 12, "Security code");
    p.input({inputX, y, 120, 24}, ProvSeccode, provisionForm.seccode, "12345", true);
    y += 34;
    row("Device serial", ProvSerial, provisionForm.serial, "9 chars A-Z/0-9; blank preserves", true);
    p.word(x, y + 12, "Output");
    p.input({inputX, y, inputW, 24}, ProvOutput, provisionForm.output,
            "Automatic dct3-output/");
    y += 34;
    p.push({x, y, 140, 24}, ProvReadIdentity, "Read identity");
    p.choice(x + 150, y + 12, ProvFbus, "Use FBUS", provisionForm.fbus);
    p.push({x + 300, y, 190, 24}, ProvLibraryIdentity, "Identity from library...");
    y += 34;
    note(x, y + 10, right, "Choose a Base image or supply all three parts (MCU, PPM and EEPROM).");
    note(x, y + 28, right, identityStartHint(options.request.power));
    int by = dialog.y + height - 38;
    p.push({x, by, 230, 27}, ProvBuild, "Build image & review write", 0, Red);
    p.push({right - 94, by, 94, 27}, Cancel, "Cancel");
    return;
  }
  if (page == Modal::InFlashEeprom) {
    int width = std::min(w - 48, 720), height = std::min(h - 44, 500);
    Rect dialog{(w - width) / 2, (h - height) / 2, width, height};
    p.window(dialog, "Provision in-flash EEPROM");
    int x = dialog.x + 18, right = dialog.x + width - 18;
    int inputX = x + 118, inputW = right - inputX;
    int y = dialog.y + 44;
    note(x, y + 8, right, "Recipe   " + inFlashForm.recipeName + "   " +
         inFlashForm.recipeModel + "   Target   " + activeBoard);
    note(x, y + 26, right, "Review the EEPROM settings before writing. The running program is preserved.");
    y += 48;
    auto row = [&](const string& label, Control id, const string& value,
                   const string& hint, bool mono = true) {
      p.word(x, y + 12, label);
      p.input({inputX, y, inputW, 24}, id, value, hint, mono);
      y += 34;
    };
    row("IMEI", InFlashImei, inFlashForm.imei, "15 digits");
    row("Original IMEI", InFlashOriginalImei, inFlashForm.originalImei,
        "15 digits; blank copies IMEI");
    row("COBBA", InFlashCobba, inFlashForm.cobba, "8 hex digits");
    row("Security code", InFlashSeccode, inFlashForm.seccode, "12345");
    row("Device serial", InFlashSerial, inFlashForm.serial, "9 chars A-Z/0-9; blank preserves");
    row("Flash CRC", InFlashFlashCrc, inFlashForm.flashCrc,
        "Optional 4-byte seed; blank uses model default");
    row("Output", InFlashOutput, inFlashForm.output, "Automatic dct3-output/", false);
    p.push({x, y + 2, 190, 24}, InFlashLibraryIdentity, "Identity from library...");
    int by = dialog.y + height - 38;
    p.push({x, by, 230, 27}, InFlashBuild, "Build EEPROM & review write", 0, Red);
    p.push({right - 94, by, 94, 27}, Cancel, "Cancel");
    return;
  }
  if (page == Modal::EepromProvision) {
    int width = std::min(w - 48, 620), height = std::min(h - 44, 450);
    Rect dialog{(w - width) / 2, (h - height) / 2, width, height};
    p.window(dialog, "Provision external EEPROM offline");
    int x = dialog.x + 18, right = dialog.x + width - 18;
    int inputX = x + 118, inputW = right - inputX;
    int y = dialog.y + 44;
    auto row = [&](const string& label, Control id, const string& value,
                   const string& hint, bool mono = true, Control browse = Nil) {
      p.word(x, y + 12, label);
      int w = inputW - (browse != Nil ? 80 : 0);
      p.input({inputX, y, w, 24}, id, value, hint, mono);
      if (browse != Nil) p.push({right - 72, y, 72, 24}, browse, "Browse...");
      y += 34;
    };
    row("EEPROM image", EepInput, eepromForm.input,
        "Binary image or paired backup folder", false, EepInputBrowse);
    row("IMEI", EepImei, eepromForm.imei, "15 digits");
    const bool canRead = model().config != 0;
    p.word(x, y + 12, "COBBA");
    p.input({inputX, y, inputW - (canRead ? 104 : 0), 24}, EepCobba, eepromForm.cobba,
            "8 hex digits", true);
    if (canRead) p.push({right - 96, y, 96, 24}, EepReadCobba, "Read COBBA");
    y += 34;
    row("Security code", EepSeccode, eepromForm.seccode, "12345");
    row("Flash CRC", EepFlashCrc, eepromForm.flashCrc, "Optional 8 hex digits");
    row("Output", EepOutput, eepromForm.output, "Automatic dct3-output/", false);
    if (canRead) {
      p.push({x, y, 150, 24}, EepReadIdentity, "Read identity");
      p.choice(x + 165, y + 12, EepFbus, "Use FBUS", eepromForm.fbus);
      y += 34;
      note(x, y + 10, right, identityStartHint(options.request.power));
    } else {
      note(x, y + 10, right, string("Nokia ") + model().name +
           " supports EEPROM files only. No phone connection is required.");
    }
    note(x, y + 28, right, "Build EEPROM file saves a new image and leaves the original untouched.");
    int by = dialog.y + height - 38;
    p.push({x, by, 210, 27}, EepBuild, "Build EEPROM file", 0, Red);
    p.push({right - 94, by, 94, 27}, Cancel, "Cancel");
    return;
  }
  if (page == Modal::Service) {
    constexpr int width = 636, height = 400;
    Rect dialog{(w - width) / 2, (h - height) / 2, width, height};
    p.window(dialog, "Phone identity");
    const int x = dialog.x + 18, right = dialog.x + width - 18;
    int y = dialog.y + 41;
    const string target = string("Nokia ") + model().name + "    " + (port.empty() ? "No port" : port) +
                          (activeBoard.empty() ? "" : "    Board " + activeBoard);
    p.value({x - 3, y - 2, 408, 23}, target, target, Bold, Navy);
    p.push({right - 179, y - 4, 179, 25}, SvcLibraryIdentity, "Identity from library...");
    y += 33;
    int field = x + 113, space = right - field;
    auto row = [&](const string& label, Control id, const string& value, const string& hint) {
      p.word(x, y + 12, label);
      p.input({field, y, space, 24}, id, value, hint, true);
      y += 32;
    };
    row("IMEI", SvcImei, serviceForm.imei, "15 digits");
    p.word(x, y + 12, "COBBA");
    p.input({field, y, space - 118, 24}, SvcCobba, serviceForm.cobba, "Automatic or 8 hex digits", true);
    p.push({right - 110, y, 110, 24}, SvcReadCobba, "Read COBBA");
    y += 32;
    row("MSID", SvcMsid, serviceForm.msid, "Automatic or 13 bytes in hex");
    row("Flash CRC", SvcFlashCrc, serviceForm.flashCrc, "Automatic or 4 bytes in hex");
    p.group({x, y + 11, right - x, 76}, "Service options");
    p.choice(x + 14, y + 34, SvcFbus, "Use FBUS instead of MBUS", serviceForm.fbus);
    p.choice(x + 14, y + 61, SvcVerifyOnly, "Verify only", serviceForm.verifyOnly);
    p.choice(x + 303, y + 34, serviceForm.verifyOnly ? Nil : SvcSimlock, "Include SIMlock",
             serviceForm.simlock);
    p.choice(x + 303, y + 61, serviceForm.verifyOnly ? Nil : SvcReset, "Reset settings after writing",
             !serviceForm.verifyOnly && serviceForm.resetSettings);
    y += 108;
    note(x, y, right, serviceStartHint(options.request.power));
    note(x, y + 20, right, cobbaStartHint(options.request.power));
    const int by = dialog.y + height - 40;
    p.push({x, by, 138, 27}, SvcRead, "Read identity");
    p.push({x + 146, by, 156, 27}, SvcWrite,
           serviceForm.verifyOnly ? "Verify identity" : "Write identity...", 0,
           serviceForm.verifyOnly ? Black : Red);
    p.push({right - 94, by, 94, 27}, Cancel, "Cancel");
    return;
  }
  if (page == Modal::Profiles) return paintLibrary(c);
  if (page == Modal::TreeHandset) {
    int width = std::min(w - 48, 680), height = std::min(h - 44, 452);
    Rect dialog{(w - width) / 2, (h - height) / 2, width, height};
    p.window(dialog, "Add handset");
    int x = dialog.x + 18, right = dialog.x + width - 18;
    int inputX = x + 118, inputW = right - inputX;
    int y = dialog.y + 44;
    auto row = [&](const string& label, Control id, const string& value,
                   const string& hint, Control browse = Nil) {
      p.word(x, y + 12, label);
      int w = inputW - (browse != Nil ? 80 : 0);
      p.input({inputX, y, w, 24}, id, value, hint, false, true);
      if (browse != Nil) p.push({right - 72, y, 72, 24}, browse, "Browse...");
      y += 34;
    };
    const auto& target = handsetForm.model ? *handsetForm.model : model();
    p.word(x, y + 12, "Phone model");
    p.combo({inputX, y, 215, 24}, ThModel, std::string(target.name) + "    " + target.product);
    y += 34;
    row("Backup/image", ThPath, handsetForm.path, "Optional with a COBBA number", ThBrowse);
    row("COBBA (optional)", ThCobba, handsetForm.cobba, "Blank = unbound recovery record");
    row("IMEI", ThImei, handsetForm.imei, "15 digits from the phone or label");
    row("Original IMEI", ThOriginalImei, handsetForm.originalImei, "Optional");
    row("Security code", ThSeccode, handsetForm.seccode, "Optional five digits");
    row("Serial", ThSerial, handsetForm.serial, "Optional 9 chars");
    row("Label", ThLabel, handsetForm.label, "Optional bench label");
    p.choice(x, y + 12, ThSramFailed, "SRAM/HPI failed - COBBA unavailable",
             handsetForm.sramFailed);
    p.choice(x + 300, y + 12, ThFbus, "Use FBUS for service identity", handsetForm.fbus);
    y += 28;
    if (!handsetForm.identifyNote.empty()) {
      p.value({x, y, right - x, 20}, handsetForm.identifyNote, handsetForm.identifyNote, Normal, Deep);
      y += 21;
    }
    const string help = options.request.power == Power::Button
             ? "Identify with the phone off. Switch on normally before Read identity."
             : options.request.power == Power::RelayOnly
                   ? "Identify reads hardware only. MBUS can try a short service read without a battery."
                   : "Identify reads hardware, then starts the phone again to read its service identity.";
    p.value({x, y, right - x, 20}, help, help, Normal, Deep);
    int by = dialog.y + height - 38;
    p.push({x, by, 164, 27}, ThIdentify, "Identify hardware", 0, 0x0000a0);
    p.push({x + 172, by, 149, 27}, ThReadIdentity, handsetForm.fbus ? "Read FBUS identity" : "Read MBUS identity");
    p.push({right - 242, by, 140, 27}, ThImport, "Add handset");
    p.push({right - 94, by, 94, 27}, Cancel, "Cancel");
    return;
  }
  if (page == Modal::IdentityEdit) {
    int width = std::min(w - 48, 640), height = std::min(h - 44, 390);
    Rect dialog{(w - width) / 2, (h - height) / 2, width, height};
    p.window(dialog, "Add identity revision");
    int x = dialog.x + 18, right = dialog.x + width - 18;
    int inputX = x + 118, inputW = right - inputX;
    int y = dialog.y + 44;
    auto row = [&](const string& label, Control id, const string& value,
                   const string& hint, bool mono = true) {
      p.word(x, y + 12, label);
      p.input({inputX, y, inputW, 24}, id, value, hint, mono);
      y += 34;
    };
    row("IMEI", IdImei, identityForm.imei, "15 digits");
    row("Original IMEI", IdOriginalImei, identityForm.originalImei, "Optional 15 digits");
    row("Security code", IdSeccode, identityForm.seccode, "Optional five digits");
    row("Serial", IdSerial, identityForm.serial, "Optional 9 chars");
    row("Label", IdLabel, identityForm.label, "Optional revision label", false);
    row("Source", IdSource, identityForm.source, "user-asserted / service-read / eeprom-image",
        false);
    note(x, y + 6, right, "Earlier revisions remain available in the handset history.");
    int by = dialog.y + height - 38;
    p.push({x, by, 160, 27}, IdSave, "Save revision", 0, Red);
    p.push({x + 170, by, 190, 27}, IdLibraryIdentity, "Identity from library...");
    p.push({right - 94, by, 94, 27}, Cancel, "Cancel");
    return;
  }
  if (page == Modal::BindRecovery) {
    int width = std::min(w - 48, 560), height = std::min(h - 44, 230);
    Rect dialog{(w - width) / 2, (h - height) / 2, width, height};
    p.window(dialog, "Bind recovery record to board");
    int x = dialog.x + 18, right = dialog.x + width - 18;
    int inputX = x + 90, inputW = right - inputX;
    int y = dialog.y + 48;
    p.word(x, y + 12, "COBBA");
    p.input({inputX, y, inputW, 24}, BindCobba, bindForm.cobba, "8 hex digits", true);
    y += 42;
    p.value({x - 3, y - 9, right - x + 6, 18}, "Recovery ID   " + treeOwner, treeOwner, Fixed, Deep);
    note(x, y + 22, right, "This adds the recovery snapshots and identities to the selected board.");
    int by = dialog.y + height - 38;
    p.push({x, by, 150, 27}, BindSave, "Bind to board", 0, Red);
    p.push({right - 94, by, 94, 27}, Cancel, "Cancel");
    return;
  }
  if (page == Modal::MemoryView || page == Modal::MemoryEdit || page == Modal::IdentityDiff ||
      page == Modal::MemoryDiff) return paintViewer(c, page);
  std::vector<Row> lines;
  std::istringstream stream(body);
  string line;
  const bool compact = page == Modal::Question &&
                       (question == Question::BatteryRead || question == Question::DeleteIdentity);
  const int width = std::min(compact ? 600 : 752, w - 48);
  int rows = 0;
  while (std::getline(stream, line)) {
    const bool warning = line.starts_with("WARNING") || line.starts_with("ERROR");
    const bool digest = line.size() == 64 &&
                        line.find_first_not_of("0123456789abcdefABCDEF") == string::npos;
    const auto face = warning ? Bold : digest ? Fixed : Normal;
    lines.push_back({line, warning ? Red : Black, face});
    rows += int(p.wrap(line, width - 70, face).size());
  }
  int height = std::clamp(98 + 18 * rows, 162, h - 38);
  Rect dialog{(w - width) / 2, (h - height) / 2, width, height};
  p.window(dialog, title);
  p.document({dialog.x + 13, dialog.y + 36, width - 26, height - 86}, lines);
  int y = dialog.y + height - 41;
  if (page == Modal::Question) {
    if (question == Question::BatteryRead) {
      p.push({dialog.x + 15, y, 160, 27}, Confirm, "Retry on battery", 0, Good);
    } else if (question == Question::DeleteIdentity) {
      p.push({dialog.x + 15, y, 160, 27}, Confirm, "Delete revision", 0, Red);
    } else if (question == Question::Identity) {
      int x = dialog.x + 15;
      if (identityReview.canProvision()) {
        p.push({x, y, 203, 27}, IdentityReprovision,
               identityReview.repair == IdentityRepair::SavedEeprom ? "Use saved EEPROM"
               : identityReview.repair == IdentityRepair::FaidOnly ? "Update FAID in a copy"
                                                                  : "Provision from library",
               0, Good);
        x += 211;
      }
      p.push({x, y, 151, 27}, IdentityWrite, "Use image as-is", 0, Red);
    } else if (question == Question::Checksum) {
      p.push({dialog.x + 15, y, 205, 27}, ChecksumFix, "Fix checksums & review", 0, Red);
      p.push({dialog.x + 228, y, 150, 27}, ChecksumContinue, "Review as-is...", 0, Red);
    } else if (question == Question::Service) {
      p.push({dialog.x + 15, y, 160, 27}, Confirm, "Write identity", 0, Red);
    } else if (question == Question::PostCheck) {
      p.push({dialog.x + 15, y, 190, 27}, Confirm,
             serviceForm.fbus ? "Run FBUS verify" : "Run MBUS verify", 0, 0x006026);
    } else
      p.push({dialog.x + 15, y, approved.request.overwrite ? 205 : 149, 27}, Confirm,
             approved.command == "eeprom" ? "Restore external EEPROM"
             : approved.request.overwrite ? "Overwrite EEPROM" : "Write flash", 0, Red);
  }
  p.push({dialog.x + width - 113, y, 97, 27}, Cancel,
         page == Modal::Question ? (question == Question::PostCheck ? "Skip" : "Cancel") : "OK");
}
}  // namespace dct3::ui
