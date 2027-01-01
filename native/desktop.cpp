#include "desktop.hpp"
#include "eeprom.hpp"
#include "service.hpp"
#include "store.hpp"
#include <algorithm>
#include <chrono>
#include <cstring>
#include <sstream>
#include <iomanip>

namespace dct3::ui {
namespace {
std::string command(Control id) {
  switch (id) {
    case Inspect:
      return "inspect";
    case Identify:
      return "id";
    case State:
      return "status";
    case Resume:
      return "emu-run";
    case Read:
      return "read";
    case Backup:
      return "backup";
    case Write:
      return "write";
    case Verify:
      return "verify";
    case Audit:
      return "audit";
    case Compare:
      return "compare";
    case Split:
      return "split";
    case Join:
      return "join";
    case Assemble:
      return "assemble";
    case Preflight:
      return "preflight";
    case PlanIt:
      return "plan";
    case Simulate:
      return "simulate";
    default:
      throw Error("Unknown action");
  }
}
uint32_t address(const std::string& s, const Model& m) {
  auto a = number(s, 16);
  require(a >= Base && a < m.end(), "Enter a CPU address between " + range(Base, m.end()));
  return a;
}
}  // namespace
Desktop::Desktop(const Options& o) : options(o) {
  options.request.model = o.request.model ? o.request.model : &modelOf("8210");
  available = ports();
  port = o.request.port.empty() ? (available.size() == 1 ? available.front() : "") : o.request.port;
  source = pathText(o.source);
  output = pathText(o.output);
  loadActiveBoard(o.request.model);
  const auto& m = model();
  require(!options.geometry || options.geometry->size() == m.size(),
          "Choose an offline chip matching this profile");
  first = hex(o.request.start ? o.request.start : Base);
  last = hex(o.request.end ? o.request.end - 1 : model().end() - 1);
  try {
    auto store = profileStore();
    if (store.initialized()) {
      const auto prefs = store.preferences();
      if (!o.powerSpecified && prefs.contains("power")) {
        if (auto setup = parsePower(prefs["power"].stringOr())) options.request.power = *setup;
      }
      auto saved = [&](const char* key, bool& preference, bool specified) {
        if (!specified && prefs.contains(key) && prefs[key].isBool())
          preference = prefs[key].asBool();
      };
      saved("compress_read", options.request.compressRead, o.compressReadSpecified);
      saved("compress_write", options.request.compressWrite, o.compressWriteSpecified);
      if (!o.request.lcd.has_value() && m.panel != Panel::None &&
          prefs.contains("lcd") && prefs["lcd"].isBool())
        options.request.lcd = prefs["lcd"].asBool();
    }
  } catch (const Error& e) {
    say(std::string("Could not load preferences. ") + e.what(), Red);
  }
  // A saved charger relay preference belongs to the handsets. GM8B has
  // VCHAR tied low and uses the existing manual start protocol by default.
  if (!o.powerSpecified && !m.board.chargerStart) {
    handsetPower = options.request.power;
    options.request.power = Power::Button;
  }
  say(std::string(Version) +
          (offlineEeprom() ? "    Offline EEPROM files"
                           : emulated() ? "    Local emulator    D3FP/1"
                                        : "    ESP32 service cable    921600 8N1"),
      Blue);
  say(std::string("Nokia ") + m.name + "  /  " + m.product + "    " + std::to_string(m.mib) +
      " MiB    " + range(Base, m.end()));
  if (*m.note) say(m.note);
  if (!activeBoard.empty())
    say("Active handset " + activeBoard +
        (activeBoardBackup.empty() ? "   No verified backup" : "   Verified backup " + timestamp(activeBoardBackup) + " UTC"),
        Good);
  if (!options.files.empty()) {
    advise();
    perform(Inspect);
  } else if (offlineEeprom())
    say("Ready. Choose Check file to verify the EEPROM checksums.", Good);
  else
    say("Ready. Choose Identify to check the phone or Open to inspect an image.", Good);
}
Desktop::~Desktop() {
  stopping = true;
  if (task.valid()) task.wait();
}
void Desktop::resize(int width, int height) {
  textMenu.reset();
  w = width;
  h = height;
  dirty = true;
}
void Desktop::say(const std::string& message, Color color) {
  std::istringstream lines(message);
  std::string line;
  while (std::getline(lines, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    // Preserve the visible rows and the selected bytes while a job reports progress.
    if (logFromEnd || (focus == LogArea && (down == LogArea || anchor != extent))) ++logFromEnd;
    log.push_back({line, color});
    if (log.size() > 3000) {
      log.pop_front();
      if (focus == LogArea) {
        for (auto at : {&anchor, &extent})
          *at = at->row ? TextPoint{at->row - 1, at->byte} : TextPoint{};
      }
    }
  }
  dirty = true;
}
void Desktop::advise() {
  stagedIdentityDecision.clear();
  marker = 0;
  summary.clear();
  if (options.files.empty()) return;
  try {
    for (const auto& path : options.files) {
      auto bytes = readFile(path);
      if (!options.packageCode.empty()) bytes = selectEmbedded(bytes, options.packageCode);
      auto info = inspect(bytes, options.target.custom);
      for (const auto& t : info.tags) {
        if (t.ppm && t.address > Base && t.address < model().preserve()) {
          if (marker && marker != t.address) {
            summary = "Multiple PPM offsets";
            marker = 0;
            return;
          }
          marker = t.address;
        }
        if (summary.empty() || t.ppm)
          summary = (t.product == model().product ? "" : t.product + "   ") + "V " + t.version +
                    (t.pack.empty() ? "" : "   Pack " + t.pack);
      }
    }
  } catch (const std::exception&) {
    summary = "Inspect image";
  }
}
void Desktop::rangePreset(int value) {
  auto& m = model();
  const auto& bounds = options.target.bounds;
  auto ppm = displayedPpm();
  uint32_t a = Base, e = m.end();
  if (value == 1) {
    a = bounds.first();
    e = ppm ? ppm : bounds.limit(m);
  }
  if (value == 2) {
    require(ppm, "Set a PPM start in Flash layout.");
    a = ppm;
    e = bounds.limit(m);
  }
  if (value == 3) a = bounds.limit(m);
  if (value == 4) e = bounds.first();
  if ((value == 1 || value == 2) && ppm && !bounds.ppm && !marker)
    say("Range uses a release example. Check the boundary against your image.");
  first = hex(a);
  last = hex(e - 1);
}
void Desktop::start(Control op) {
  Options o = options;
  if (o.recovery) {
    o.fast = true;
    o.verify = true;
  }
  o.command = op == Write && emulated() ? "emu-flash" : command(op);
  o.request.verifyFull = o.verify;
  o.request.port = port;
  if (!source.empty()) source = normalizeBaseInput(source);
  if (op == Write && !o.fast && source.empty() && !activeBoard.empty()) {
    auto backup = latestVerifiedBackup(activeBoard, &model());
    if (!backup.empty()) source = boardSnapshotReference(activeBoard, backup);
  }
  if (op == Write && !o.fast && source.empty() && !activeBoard.empty()) {
    alert("Write review", "Board " + activeBoard +
                              " has no verified backup stored. Run Backup first, choose a base "
                              "file/folder, or enable Fast write.");
    return;
  }
  o.source = fromText(source);
  o.request.start = o.request.end = 0;
  o.target.start = o.target.end = 0;
  o.output.clear();
  o.approval.clear();
  if (op == Inspect || op == Write || op == PlanIt || op == Simulate) {
    o.identityDecision = stagedIdentityDecision;
    o.allowIdentityChange = !o.identityDecision.empty();
  }
  if (op == Write || op == Backup || op == Read || op == Split || op == Assemble || op == Join ||
      op == Simulate)
    o.output = destination(o, op);
  if (op == Split && !o.target.bounds.specified() && address(first, model()) != Base)
    o.target.start = address(first, model());
  if (op == Read || (op == Verify && o.source.empty())) o.request.start = address(first, model());
  if (op == Read) o.request.end = address(last, model()) + 1;
  if (op == Write || op == Simulate || op == PlanIt || (op == Verify && !o.source.empty())) {
    if (o.target.scope == Scope::Range || o.target.scope == Scope::Erase)
      o.target.start = address(first, model());
    if (o.target.scope == Scope::Erase) {
      o.target.end = address(last, model()) + 1;
      o.files.clear();
      o.packageCode.clear();
    }
  }
  if (op == Write) {
    require(!port.empty(), "Select a port");
    require(!fs::exists(o.output), "Choose a fresh readback path");
    stagedIdentityDecision.clear();
    approved = o;
    // Review is read-only. Approval to change settings only comes
    // from the separate button on the resulting warning dialog.
    o.request.overwrite = true;
  }
  if (op == Compare && o.files.size() == 1 && !o.source.empty()) {
    auto p = o.source;
    if (fs::is_directory(p))
      p /= "A.fls";
    else if (p.filename() == "pair.txt")
      p = p.parent_path() / "A.fls";
    require(o.packageCode.empty(),
            "Assemble the selected pack first to compare with a flat file");
    o.files.insert(o.files.begin(), p);
  }
  launch(std::move(o), op == Write);
}

void Desktop::quit() {
  if (busy) {
    exitPending = true;
    perform(Stop);
  } else
    close = true;
}
void Desktop::drop(std::vector<fs::path> paths) {
  if (paths.empty() || busy || modal != Modal::Closed) return;
  if (paths.size() == 1 && fs::is_directory(paths[0]) &&
      !fs::is_regular_file(paths[0] / "pair.txt")) {
    scanRelease(paths[0]);
    dirty = true;
    return;
  }
  if (paths.size() == 1 && (fs::is_directory(paths[0]) || paths[0].filename() == "pair.txt")) {
    selectBase(pathText(paths[0]));
    return;
  }
  forgetStagedInput();
  options.files = std::move(paths);
  options.packageCode.clear();
  advise();
  perform(Inspect);
}
void Desktop::perform(Control id, int value) {
  dirty = true;
  if (busy && id != Stop && id != ReleasePower && id != Exit && id != PageUp &&
      id != PageDown && id != ScrollTrack)
    return;
  try {
    doAction(id, value);
  } catch (const std::exception& e) {
    if (modal == Modal::Browser)
      error = e.what();
    else if (modal == Modal::Passthrough)
      bridge.error = e.what();
    else {
      if (modal != Modal::Closed) alert("Cannot continue", e.what());
      say(e.what(), Red);
      progress = e.what();
      lastResult = "Error";
    }
  }
}
// Apply the same profile restrictions to buttons, menus and keyboard shortcuts.
bool Desktop::supports(Control id) const {
  switch (id) {
    case EeRead:
    case EeBackup:
    case EeVerify:
    case EeRestore:
    case EepReadCobba:
    case EepReadIdentity:
    case EepFbus:
      return model().config != 0;
    case Identify:
    case Read:
    case Backup:
    case Write:
    case Verify:
    case Preflight:
    case State:
    case Refresh:
    case Passthrough:
    case Service:
    case WakePhone:
    case PowerOffPhone:
    case Emulator:
    case Resume:
      return !offlineEeprom();
    default:
      return true;
  }
}
void Desktop::doAction(Control id, int value) {
  if (!supports(id)) return;
  switch (id) {
    case RecoveryMode:
      options.recovery = !options.recovery;
      if (options.recovery) {
        previousFast = options.fast;
        previousVerify = options.verify;
        options.fast = options.verify = true;
      } else {
        options.fast = previousFast;
        options.verify = previousVerify;
      }
      say(options.recovery ? "Recovery write mode enabled (fast + full readback)"
                           : "Recovery write mode disabled",
          options.recovery ? 0xa00000 : 0x006026);
      if (options.recovery) reviewSelectedIdentity();
      dirty = true;
      return;
    case IdentityWrite:
    case IdentityReprovision:
      if (modal == Modal::Question && question == Question::Identity)
        resolveIdentity(id == IdentityReprovision);
      return;
    case Provision:
      if (!provisionForm.output.empty() && fs::exists(fromText(provisionForm.output)))
        provisionForm.output.clear();
      if (provisionForm.cobba.empty() && !serviceForm.cobba.empty())
        provisionForm.cobba = serviceForm.cobba;
      modal = Modal::Provision;
      owner = Nil;
      setFocus(ProvImei);
      dirty = true;
      return;
    case SerialMemoryMenu: {
      const auto& chip = model().board.i2c;
      if (!chip.kib) {
        alert("External EEPROM", std::string(model().name) +
              " has no separate EEPROM in this profile.\nUse Backup to save the NOR image.");
        return;
      }
      const auto size = std::to_string(chip.kib) + " KiB";
      if (!model().config) {
        popup(SerialMemoryMenu, {{"Check " + size + " file checksums...", EeCheck},
                                 {"Repair a copy...", EeRepair},
                                 {"Provision identity offline...", EeProvision}}, 0, 260);
        return;
      }
      popup(SerialMemoryMenu, {{"Back up " + size + " twice", EeBackup},
                               {"Read " + size + " once", EeRead},
                               {"Check file checksums...", EeCheck},
                               {"Repair a copy...", EeRepair},
                               {"Provision identity offline...", EeProvision},
                               {"Compare with phone...", EeVerify},
                               {"Restore entire EEPROM...", EeRestore}}, 0, 240);
      return;
    }
    case EeRead:
    case EeBackup:
      startEeprom(id);
      return;
    case EeCheck:
    case EeRepair:
    case EeVerify:
    case EeRestore:
      browse(id);
      return;
    case EeProvision: {
      if (!eepromForm.output.empty() && fs::exists(fromText(eepromForm.output)))
        eepromForm.output.clear();
      if (eepromForm.imei.empty())
        eepromForm.imei = !serviceForm.imei.empty() ? serviceForm.imei : provisionForm.imei;
      if (eepromForm.cobba.empty())
        eepromForm.cobba = !serviceForm.cobba.empty() ? serviceForm.cobba : provisionForm.cobba;
      if (eepromForm.flashCrc.empty() && !serviceForm.flashCrc.empty())
        eepromForm.flashCrc = serviceForm.flashCrc;
      modal = Modal::EepromProvision;
      owner = Nil;
      setFocus(EepImei);
      dirty = true;
      return;
    }
    case EepInputBrowse:
      browse(id);
      return;
    case EepReadCobba:
      readCobba();
      return;
    case EepReadIdentity:
      runService(ServiceAction::External);
      return;
    case EepFbus:
      eepromForm.fbus = !eepromForm.fbus;
      return;
    case EepBuild:
      buildEepromProvision();
      return;
    case Passthrough:
    case BridgeFbus:
    case BridgeMbus:
    case BridgeDsp:
    case BridgeEcho:
    case BridgePair:
    case BridgeStart:
      bridgeAction(id);
      return;
    case Service:
      if (serviceForm.imei.empty() && !provisionForm.imei.empty())
        serviceForm.imei = provisionForm.imei;
      if (serviceForm.cobba.empty() && !provisionForm.cobba.empty())
        serviceForm.cobba = provisionForm.cobba;
      modal = Modal::Service;
      owner = Nil;
      setFocus(SvcImei);
      dirty = true;
      return;
    case WakePhone:
    case PowerOffPhone: {
      require(!port.empty() && !emulated(), "Select the USB port connected to the ESP32.");
      const bool wake = id == WakePhone;
      if (wake) requireWakePower(options.request.power);
      Options o;
      o.command = "service";
      o.request.port = port;
      o.request.power = options.request.power;
      o.request.model = options.request.model;
      o.service = wake ? ServiceOperation::Wake : ServiceOperation::PowerOff;
      o.bus = wake ? "fbus" : "mbus";
      launch(std::move(o), false);
      return;
    }
    case ProvBaseBrowse:
      chooseProvisionBase();
      return;
    case ProvMcuBrowse:
    case ProvPpmBrowse:
    case ProvEepromBrowse:
      browse(id);
      return;
    case ProvReadCobba:
      readCobba();
      return;
    case ProvReadIdentity:
      runService(ServiceAction::Provision);
      return;
    case ProvLibraryIdentity:
      chooseLibraryIdentity();
      return;
    case InFlashLibraryIdentity:
      chooseLibraryIdentity();
      return;
    case InFlashBuild:
      buildInFlashEeprom();
      return;
    case SvcLibraryIdentity:
      chooseLibraryIdentity();
      return;
    case IdLibraryIdentity:
      chooseLibraryIdentity();
      return;
    case ProvFbus:
      provisionForm.fbus = !provisionForm.fbus;
      return;
    case ProvBuild:
      buildProvision();
      return;
    case SvcReadCobba:
      readCobba();
      return;
    case SvcRead:
      runService(ServiceAction::Read);
      return;
    case SvcWrite:
      runService(ServiceAction::Write);
      return;
    case SvcSimlock:
      serviceForm.simlock = !serviceForm.simlock;
      return;
    case SvcVerifyOnly:
      serviceForm.verifyOnly = !serviceForm.verifyOnly;
      return;
    case SvcFbus:
      serviceForm.fbus = !serviceForm.fbus;
      return;
    case SvcReset:
      serviceForm.resetSettings = !serviceForm.resetSettings;
      return;
    case FastWrite:
      if (options.recovery) return;
      options.fast = !options.fast;
      options.verify = !options.fast;
      say(options.fast ? "Fast write enabled: no pre-read or backup; loader CRC verifies blocks."
                       : "Safe write enabled: Base backup and full verification.",
          Blue);
      if (options.fast) reviewSelectedIdentity();
      return;
    case VerifyFull:
      if (options.recovery) return;
      options.verify = !options.verify;
      say(options.verify ? "Full readback verification enabled."
                         : "Full readback verification disabled; loader block CRCs remain.",
          Blue);
      return;
    case CompressRead:
      options.request.compressRead = !options.request.compressRead;
      saveUiPreference(id);
      say(options.request.compressRead
              ? "Compressed reads enabled: model BusC + SRAM probe, LZ4 with raw fallback."
              : "Compressed reads disabled: raw RS01 reads.",
          Blue);
      return;
    case CompressWrite:
      options.request.compressWrite = !options.request.compressWrite;
      saveUiPreference(id);
      say(options.request.compressWrite
              ? "Compressed writes enabled: model BusC + SRAM probe, LZ4 with raw fallback."
              : "Compressed writes disabled: raw RS01 writes.",
          Blue);
      return;
    case Menu:
      chooseMenu(value);
      return;
    case Phone:
    case ThModel: {
      const auto* selected = id == ThModel ? handsetForm.model : &model();
      std::vector<Item> list;
      int current = 0;
      for (auto& m : models) {
        if (selected && std::string_view(selected->name) == m.name) current = int(list.size());
        list.push_back(
            {std::string(m.name) + "    " + m.product + "    " + std::to_string(m.mib) + " MiB",
             id, int(list.size())});
      }
      popup(id, std::move(list), current, 215);
      return;
    }
    case PortList: {
      available = ports();
      std::vector<Item> list;
      if (modal != Modal::Passthrough) {
        available.push_back("emu:8210");
        if (emulated() && port != "emu:8210") available.push_back(port);
      }
      for (auto& s : available) list.push_back({s, PortList, int(list.size())});
      if (list.empty()) {
        if (modal == Modal::Passthrough)
          bridge.error = "No USB ports found. Type a device path or COM port.";
        else
          say("No USB ports found. Type a device path or COM port.");
        setFocus(Port);
        return;
      }
      int current = int(std::find(available.begin(), available.end(), port) - available.begin());
      popup(PortList, std::move(list), current, 216);
      return;
    }
    case Refresh:
      if (emulated()) {
        start(State);
        return;
      }
      available = ports();
      if (available.size() == 1) port = available[0];
      if (available.empty()) port.clear();
      say("USB serial ports found  " + std::to_string(available.size()));
      return;
    case Mode: {
      std::vector<Item> list;
      for (auto s : ScopeLabels) list.push_back({s, Mode, int(list.size())});
      popup(Mode, std::move(list), int(options.target.scope), 171);
      return;
    }
    case FlashLayout:
    case FlashCapacity:
    case FlashA21:
    case FlashDefaults:
    case FlashFlat:
    case FlashApply:
      return layoutAction(id);
    case ChipList: {
      std::vector<Item> list = {{"Automatic from backup", ChipList, -1}};
      int current = 0;
      for (size_t i = 0; i < std::size(chips); ++i) {
        auto& c = chips[i];
        if (c.size() != model().size() || !c.stationWritable()) continue;
        if (options.geometry && options.geometry->id == c.id) current = int(list.size());
        list.push_back({hex(c.id, 8) + "   " + c.name, ChipList, int(i)});
      }
      popup(ChipList, std::move(list), current, 356);
      return;
    }
    case PowerList: {
      std::vector<Item> rows;
      for (const auto& setup : powerSetups)
        rows.push_back({powerName(setup.mode, &model()), PowerList, int(setup.mode)});
      rows.push_back({"Emulator", Emulator});
      popup(PowerList, std::move(rows), emulated() ? int(std::size(powerSetups))
                                                  : int(options.request.power), 173);
      return;
    }
    case Emulator:
      if (!emulated()) port = "emu:8210";
      say("Local emulator selected. Detect reads its profile. Run returns control to the handset.",
          Blue);
      return;
    case Lcd:
      if (model().panel == Panel::None) throw Error("No display loader for this profile");
      options.request.lcd = !lcd();
      saveUiPreference(id);
      if (lcd() && !emulated() && !displayTested(model()))
        say("This display has no bench record. Test it with a short read.");
      return;
    case Stay:
      options.stay = !options.stay;
      return;
    case ImageFile:
      browse(Open);
      return;
    case Chips:
      perform(ChipList);
      return;
    case Custom:
      require(options.packageCode.empty(), "Open a flat image before selecting Custom");
      options.target.custom = !options.target.custom;
      advise();
      reviewSelectedIdentity();
      return;
    case Region:
      rangePreset(value);
      return;
    case ActiveBoard:
      chooseActiveBoard();
      return;
    case PickSource:
      chooseBase();
      return;
    case Open:
    case Package:
    case Add:
    case PickOutput:
    case SaveLog:
      browse(id);
      return;
    case ClearFiles:
      forgetStagedInput();
      options.files.clear();
      options.packageCode.clear();
      advise();
      return;
    case ClearBase:
      selectBase({});
      return;
    case ClearOutput:
      output.clear();
      options.output.clear();
      return;
    case ClearLog:
      if (focus == LogArea) setFocus(Nil);
      log.clear();
      logFromEnd = 0;
      return;
    case Help:
      if (offlineEeprom()) {
        alert("External EEPROM files",
              std::string("Nokia ") + model().name + "    " + model().product + "\n\n"
              "1   Keep the original " + std::to_string(model().board.i2c.kib) +
              " KiB EEPROM file as your backup.\n"
              "2   Choose Check file to check the stored checksums.\n"
              "3   Repair a copy writes a new file and keeps your original.\n"
              "4   Check the saved copy before using it.\n\n"
              "This profile works offline. No phone or ESP32 is needed.\n"
              "A checksum repair cannot recover missing or damaged data.");
        return;
      }
      alert("Quick start",
            "1   Select the physical phone model and ESP32 port. Check tests the cable.\n"
            "2   Match Power to your cable and battery. The ESP32 cannot detect a battery.\n"
            "     Battery + relay starts the phone and uses MBUS shutdown before flash.\n"
            "     Relay only runs the flash loader and external EEPROM without a battery.\n"
            "     Dual relay switches the battery and charger together on GPIO21.\n"
            "     Battery + button needs the charger unplugged. For flash or Read COBBA,\n"
            "     switch off and wait for ARMED. For MBUS or FBUS, switch on normally.\n"
            "3   Identify reads the hardware IDs. Backup compares two complete reads\n"
            "     and selects the verified NOR backup as Base. Find it under the handset\n"
            "     in Library. Back up a separate chip under Phone > External EEPROM.\n"
            "4   Open the firmware. For a changed chip or custom MCU and PPM addresses,\n"
            "     choose Flash > Flash layout. Plan and Simulate work offline.\n"
            "5   Review the changes and digest before Write. Fast skips the pre-read.\n"
            "     Verify checks the readback against the reviewed image or sectors.\n\n"
            "Phone > Serial passthrough connects MBUS, FBUS or the 5510 music DSP.\n"
            "Flash > Provision image prepares a copy with the handset identity.\n"
            "For the local emulator, choose Emulator and Detect.\n\n"
            "F2 Identify    F3 Read    F4 Backup    F5 Plan    F6 Simulate    F7 Verify\n"
            "F8 Serial passthrough    F10 Menus    Ctrl+L Library    Ctrl+O Open\n"
            "Drag to select messages. Ctrl+C copies. Ctrl+V pastes into editable fields.\n"
            "Ctrl+A selects all. Ctrl+S saves the log. Esc closes a menu or requests Stop.");
      return;
    case About:
      alert("About DCT3 Flasher",
            std::string(Version) +
                "\n\nNative C++ desktop and command line\nESP32 synchronous service "
                "interface\n\nSelect a board profile for wiring and memory layout.\n"
                "The station selects the NOR driver from the detected chip ID.\n"
                "See the README for hardware tests and docs/native.md for recovery.");
      return;
    case Profile: {
      auto profile = modelProfile(model());
      auto text = profile.text();
      if (marker) text += "\n\nSelected image PPM    " + hex(marker);
      if (options.geometry) text += "\nOffline chip    " + std::string(options.geometry->name);
      alert("Selected profile", text);
      return;
    }
    case ChecksumFix:
    case ChecksumContinue: {
      if (modal != Modal::Question || question != Question::Checksum) return;
      Options next = approved;
      if (id == ChecksumFix) {
        next.fixChecksums = true;
        next.allowChecksumMismatch = false;
      } else {
        next.fixChecksums = false;
        next.allowChecksumMismatch = true;
      }
      next.approval.clear();
      next.reviewedSource.clear();
      modal = Modal::Closed;
      question = Question::Write;
      approved = next;
      setFocus(Nil);
      launch(std::move(next), true);
      return;
    }
    case ReleasePower:
      if (busy && powerPrompt == PowerPrompt::ReleaseAfterReset && !stopping) {
        releasePower = true;
        progress = "Releasing power...";
      }
      return;
    case Stop:
      // Once 65/08 is on its way, Stop (including a window close) cannot
      // cancel the save. Keep polling until the bounded reply wait ends,
      // then honour a pending close after the operator releases the relay.
      if (powerPrompt == PowerPrompt::SavingSettings ||
          powerPrompt == PowerPrompt::ReleaseAfterReset) return;
      if (busy && !stopping.exchange(true)) {
        if (modal == Modal::Passthrough) {
          progress = "Closing serial passthrough...";
          return;
        }
        if (powerPrompt == PowerPrompt::HoldingPower) {
          progress = "Releasing power...";
          return;
        }
        say("Stopping at the next safe boundary. Keep power connected.", Red);
        progress = "Stop requested";
      }
      return;
    case Exit:
      quit();
      return;
    case Cancel:
      dismiss();
      return;
    case Confirm:
      if (modal == Modal::Question) confirmReview();
      else dismiss();
      return;
    case SelectChoice:
      selectItem(highlight);
      return;
    case Choice:
      selectItem(value);
      return;
    case UpOne:
      readFolder(folder.parent_path());
      return;
    case Folder:
      chooseFile(true);
      return;
    case NewFolder: {
      require(!browserText.empty(), "Enter a new folder name");
      fs::path target = folder / fromText(browserText);
      require(!fromText(browserText).is_absolute(), "Enter a folder name, not a full path");
      std::error_code ec;
      require(!fs::exists(target, ec), "Folder or file already exists");
      require(fs::create_directory(target, ec), "Cannot create folder");
      readFolder(target);
      return;
    }
    case FileItem:
      if (value >= 0 && value < int(entries.size())) {
        highlight = value;
        browserText = entries[value].name;
        setFocus(PathInput, false);
      }
      return;
    case SelectPath:
      chooseFile(false);
      return;
    case PageUp:
    case PageDown:
      selectScroll(id == PageUp ? -1 : 1);
      return;
    case ScrollTrack:
      selectScroll(value);
      return;
    case DetailPageUp:
    case DetailPageDown:
      scrollDetail(id == DetailPageUp ? -1 : 1);
      return;
    case DetailScrollTrack:
      scrollDetail(value);
      return;
    case Nil:
    case LogArea:
    case StatusArea:
    case Port:
    case First:
    case Last:
    case Source:
    case Output:
    case PathInput:
    case ProvBase:
    case ProvMcu:
    case ProvPpm:
    case ProvEeprom:
    case ProvImei:
    case ProvCobba:
    case ProvSeccode:
    case ProvSerial:
    case ProvOutput:
    case SvcImei:
    case SvcCobba:
    case SvcMsid:
    case SvcFlashCrc:
      return;
    default:
      if (!libraryAction(id, value)) start(id);
      return;
  }
}
}  // namespace dct3::ui
