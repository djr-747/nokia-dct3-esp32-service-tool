#include "desktop.hpp"
#include "service.hpp"
#include "power.hpp"
#include "provision.hpp"
#include <algorithm>

namespace dct3::ui {
void applyServiceResult(const ServiceResult& service, Completion& result, bool read) {
  result.invalidServiceImei = read && !validIdentityImei(service.imei15);
  result.imei = service.imei15;
  result.originalImei = service.originalImei;
  result.seccode = service.securityCode;
  result.serial = service.productSerial;
  while (!result.serial.empty() && (result.serial.back() == ' ' || result.serial.back() == '\t'))
    result.serial.pop_back();
  if (service.hasCobba())
    result.cobba = normalizeCobba(encode(service.cobba));
  if (service.haveMsid) {
    result.msid = encode(service.msid);
    result.flashCrc = encode(service.flashCrc);
  }
}
namespace {
bool wordHex(std::string_view text) {
  return text.size() == 8 && text.find_first_not_of("0123456789abcdefABCDEF") ==
                                 std::string_view::npos;
}
template <class Form>
void applyCommonIdentity(Form& form, const Completion& result) {
  if (validIdentityImei(result.imei)) form.imei = result.imei;
  if (wordHex(result.cobba)) form.cobba = result.cobba;
  if (validIdentitySeccode(result.seccode)) form.seccode = result.seccode;
}
}  // namespace
void applyEepromProvisionIdentity(EepromProvisionForm& form, const Completion& result) {
  applyCommonIdentity(form, result);
  if (wordHex(result.flashCrc)) form.flashCrc = result.flashCrc;
}
void applyProvisionIdentity(ProvisionForm& form, const Completion& result) {
  applyCommonIdentity(form, result);
  if (validIdentityImei(result.originalImei)) form.originalImei = result.originalImei;
  if (validIdentitySerial(result.serial)) form.serial = result.serial;
}

void Desktop::offerBatteryRead(const Completion& result) {
  batteryRead = {modal, focus, result.readAction, result.handsetIdentify,
                 result.postCheckOwner, result.readOwner};
  if (result.handsetIdentify && !result.handsetCobba.empty()) {
    // Identify already completed the cold start. Cancel keeps that evidence,
    // and Retry goes straight to service without starting the flash loader.
    handsetForm.cobba = result.handsetCobba;
    handsetForm.identified = true;
    handsetForm.sramFailed = false;
    handsetForm.imei.clear();
    handsetForm.originalImei.clear();
    handsetForm.seccode.clear();
    handsetForm.serial.clear();
    handsetForm.identifyNote = "COBBA " + result.handsetCobba + "   Service identity unavailable.";
  }
  say(result.error, Red);
  title = "Retry the " + result.retryBus + " read on battery power?";
  body = result.error + "\n\n" + batteryReadSteps(options.request.power) +
         "\n\nRetry selects Battery + button and repeats only the read.";
  question = Question::BatteryRead;
  modal = Modal::Question;
  progress = "Waiting for battery power";
  lastResult = "Paused";
  setFocus(Cancel);
  dirty = true;
}

void Desktop::finishBatteryPrompt(bool retry) {
  const auto read = std::move(batteryRead);
  batteryRead = {};
  question = Question::Write;
  modal = read.parent;
  setFocus(read.focus);
  progress = "Identity read cancelled";
  lastResult = "Idle";
  if (!retry) return;
  // This prompt is issued only by readConnectedIdentity. There is no
  // approval or write job to reuse.
  require(read.action != ServiceAction::Write, "A service write cannot be retried.");
  options.request.power = Power::Button;
  saveUiPreference(PowerList);
  say("Battery + button. Leave the phone on for the service read.", Blue);
  if (read.handset) return startHandsetIdentify(true);
  if (!read.postCheckOwner.empty()) return startPostCheck(read.postCheckOwner);
  if (read.action == ServiceAction::Library) treeOwner = read.readOwner;
  runService(read.action);
}

void Desktop::startPostCheck(std::string_view ownerOverride) {
  if (busy) return;
  std::string owner = ownerOverride.empty() ? std::string() : std::string(ownerOverride);
  if (owner.empty()) {
    if (treeSel < 0 || treeSel >= int(treeNodes.size()) || treeNodes[treeSel].owner.empty()) {
      alert("Post-boot check", "Select a board profile node first.");
      return;
    }
    owner = treeNodes[treeSel].owner;
  }
  fs::path root(options.storeRoot.empty() ? defaultStoreRoot() : options.storeRoot);
  {
    Store store(root);
    if (!store.initialized() || !store.boardExists(owner)) {
      alert("Post-boot check", "Select a bound board profile first.");
      return;
    }
  }
  if (port.empty() || emulated()) {
    alert("Post-boot check", "Select a physical ESP32 port for the post-boot service read.");
    return;
  }
  auto portNow = port;
  auto power = options.request.power;
  auto bus = serviceForm.fbus ? "fbus" : "mbus";
  say("> Post-boot check  " + owner, 0x0000a0);
  startTask("Post-boot identity check", [root, owner, portNow, power, bus]
            (Completion& result, const Observer& obs) {
    result.postCheckOwner = owner;
    Store store(root);
    const auto profile = store.board(owner);
    const auto& m = modelOf(profile["hardware"]["model"].stringOr());
    const auto check = postBootCheck(store, owner, m, portNow, power, bus, obs);
    result.postCheckSummary = check.summary;
    for (const auto& warning : check.warnings)
      result.postCheckSummary += "\nWARNING   " + warning;
  });
}

void Desktop::startHandsetIdentify(bool serviceOnly) {
  if (busy) return;
  try {
    require(!port.empty(), "Select a port");
    require(!emulated(), "Flash-path identify needs a physical ESP32 bridge");
    Options o;
    o.request.port = port;
    o.request.model = handsetForm.model;
    o.request.power = options.request.power;
    o.request.bt2 = options.request.bt2;
    o.service = ServiceOperation::Read;
    o.bus = handsetForm.fbus ? "fbus" : "mbus";
    handsetForm.identifyNote.clear();
    if (serviceOnly) o.cobba = handsetForm.cobba;
    say(serviceOnly ? "> Read identity" : "> Identify phone (flash path)", 0x0000a0);
    startTask("Identifying phone", [serviceOnly, o = std::move(o)]
              (Completion& result, const Observer& obs) mutable {
      result.handsetIdentify = true;
      if (serviceOnly) {
        applyServiceResult(serviceCommand(o, obs), result);
        result.handsetCobba = result.cobba.empty() ? o.cobba : result.cobba;
        return;
      }
      {
        auto connection = openPort(o.request.port);
        Session session(*connection, o.request, obs);
        session.identify();
        try {
          result.handsetCobba = normalizeCobba(encode(session.cobba()));
        } catch (const Error& e) {
          result.handsetSramFailed = true;
          result.handsetIdentifyText = std::string("COBBA unavailable. ") + e.what();
        }
        session.finish();
      }
      obs.checkpoint();
      if (o.request.power == Power::RelayOnly) {
        // A full hardware ID is useful even if normal firmware cannot boot.
        if (!result.handsetCobba.empty())
          result.handsetIdentifyText = "Hardware identified. Use a battery for service.";
        return;
      }
      if (o.request.power == Power::Button) {
        // RS01 just powered down. Wait for the operator to boot the phone
        // normally before opening a service session.
        if (!result.handsetCobba.empty())
          result.handsetIdentifyText = "Switch on normally, wait for startup, then choose Read identity.";
        return;
      }
      if (!result.handsetCobba.empty()) {
        o.cobba = result.handsetCobba;
        try {
          applyServiceResult(serviceCommand(o, obs), result);
        } catch (const BatteryRetry&) {
          throw;
        } catch (const Error& e) {
          result.handsetIdentifyText = std::string("Service identity unavailable. ") + e.what();
          obs.say(result.handsetIdentifyText);
        }
      }
    });
  } catch (const Error& e) {
    if (modal == Modal::TreeHandset) {
      handsetForm.identifyNote = e.what();
      say(e.what(), 0xa00000);
      progress = e.what();
      lastResult = "Error";
      dirty = true;
    } else {
      alert("Identify phone", e.what());
    }
  }
}

void Desktop::readCobba() {
  if (busy) return;
  require(!port.empty(), "Select a port");
  require(!emulated(), "Emulator has no HPI COBBA read; enter COBBA manually");
  say(cobbaStartHint(options.request.power), Blue);
  auto o = options;
  o.request.port = port;
  startTask("Reading COBBA", [o = std::move(o)](Completion& result, const Observer& obs) {
    result.cobba = cobbaCommand(o, obs);
    require(o.cobba.empty() || normalizeCobba(o.cobba) == result.cobba,
            "Connected COBBA " + result.cobba + " differs from the selected handset " + o.cobba);
  });
}

void Desktop::buildProvision() {
  if (busy) return;
  require(!provisionForm.imei.empty(), "Enter the IMEI");
  const bool hasBase = !provisionForm.base.empty();
  const bool hasParts = !provisionForm.mcu.empty() || !provisionForm.ppm.empty() ||
                        !provisionForm.eeprom.empty();
  if (hasBase)
    require(!hasParts, "Use either Base or MCU/PPM/EEPROM, not both");
  else
    require(!provisionForm.mcu.empty() && !provisionForm.ppm.empty() &&
                !provisionForm.eeprom.empty(),
            "Choose a Base image or MCU, PPM and virgin EEPROM");
  require(!provisionForm.cobba.empty() || !port.empty(),
          "Enter COBBA or select a port for a live read");
  if (provisionForm.cobba.empty() && emulated())
    throw Error("Emulator has no HPI COBBA read; enter COBBA manually");
  const auto outPath = provisionForm.output.empty()
                           ? workspace(model(), provisionForm.cobba).fresh("provisioned", ".fls")
                           : fromText(provisionForm.output);
  require(!fs::exists(outPath), "Choose a fresh provision output path");
  provisionForm.output = pathText(outPath);
  if (!provisionForm.base.empty()) provisionForm.base = normalizeBaseInput(provisionForm.base);
  Options o = options;
  o.command = "provision";
  o.request.port = provisionForm.cobba.empty() ? port : "";
  o.request.power = options.request.power;
  o.request.model = options.request.model;
  o.source = fromText(provisionForm.base);
  o.mcu = fromText(provisionForm.mcu);
  o.ppm = fromText(provisionForm.ppm);
  o.eeprom = fromText(provisionForm.eeprom);
  o.imei = provisionForm.imei;
  o.originalImei = provisionForm.originalImei;
  o.cobba = provisionForm.cobba;
  o.seccode = provisionForm.seccode.empty() ? "12345" : provisionForm.seccode;
  o.serial = provisionForm.serial;
  o.output = outPath;
  o.msid.clear();
  o.flashCrc.clear();
  o.files.clear();
  o.packageCode.clear();
  modal = Modal::Closed;
  owner = Nil;
  setFocus(Nil);
  dirty = true;
  startTask("Provisioning", [o = std::move(o)](Completion& result, const Observer& obs) {
    run(o, obs);
    result.provisioned = o.output;
  });
}

void Desktop::buildEepromProvision() {
  if (busy) return;
  require(!eepromForm.input.empty(), "Choose an EEPROM image or backup directory");
  require(!eepromForm.imei.empty(), "Enter the IMEI");
  require(!eepromForm.cobba.empty(), "Enter the COBBA serial");
  const auto outPath = eepromForm.output.empty()
                           ? workspace(model(), eepromForm.cobba).fresh("EEPROM-provisioned", ".bin")
                           : fromText(eepromForm.output);
  require(!fs::exists(outPath), "Choose a fresh provision output path");
  eepromForm.output = pathText(outPath);
  Options o;
  o.command = "eeprom";
  o.eepromAction = "provision";
  o.request.model = options.request.model;
  o.request.power = options.request.power;
  o.files = {fromText(eepromForm.input)};
  o.imei = eepromForm.imei;
  o.cobba = eepromForm.cobba;
  o.flashCrc = eepromForm.flashCrc;
  o.seccode = eepromForm.seccode.empty() ? "12345" : eepromForm.seccode;
  o.output = outPath;
  modal = Modal::Closed;
  owner = Nil;
  setFocus(Nil);
  dirty = true;
  startTask("Provisioning EEPROM", [o = std::move(o)](Completion& result, const Observer& obs) {
    run(o, obs);
    result.eepromImage = o.output;
  });
}

void Desktop::runService(ServiceAction action) {
  const bool write = action == ServiceAction::Write;
  const bool forProvision = action == ServiceAction::Provision;
  const bool forEepromProvision = action == ServiceAction::External;
  const bool forTree = action == ServiceAction::Library;
  if (busy) return;
  require(!port.empty(), "Select a port");
  require(!emulated(), "Phone service needs a physical ESP32 bridge");
  if (write) {
    std::string shortImei, fullImei;
    require(parseImei(serviceForm.imei, shortImei, fullImei), "Enter a valid 14 or 15 digit IMEI");
  }
  Options o;
  o.storeRoot = options.storeRoot;
  o.cobba = options.cobba;
  o.command = "service";
  o.request.port = port;
  o.request.power = options.request.power;
  o.request.model = options.request.model;
  o.bus = (forProvision        ? provisionForm.fbus
           : forEepromProvision ? eepromForm.fbus
                                : serviceForm.fbus)
              ? "fbus"
              : "mbus";
  o.service = write ? ServiceOperation::Provision : ServiceOperation::Read;
  if (forTree) {
    auto store = profileStore();
    o.storeRoot = store.root;
    o.cobba = treeOwner;
    o.request.model = &modelOf(store.board(treeOwner)["hardware"]["model"].stringOr());
  }
  if (write) {
    o.imei = serviceForm.imei;
    // Clearing an optional override must not detach the selected handset.
    o.cobba = serviceForm.cobba.empty() ? activeBoard : serviceForm.cobba;
    o.msid = serviceForm.msid;
    o.flashCrc = serviceForm.flashCrc;
    o.simlock = serviceForm.simlock;
    o.verifyOnly = serviceForm.verifyOnly;
    o.resetSettings = serviceForm.resetSettings;
  }
  if (write && !o.verifyOnly) {
    if (!activeBoard.empty())
      require(normalizeCobba(o.cobba) == activeBoard,
              "The entered COBBA differs from the active handset. Select the target handset first.");
    question = Question::Service;
    title = "Write identity to the connected phone?";
    body = std::string("Nokia ") + model().name + "    " + port + "    " +
           (serviceForm.fbus ? "FBUS" : "MBUS") + "\nIMEI    " + o.imei +
           "\nCOBBA    " + (o.cobba.empty() ? "From handset" : o.cobba) +
           "\n\nWARNING   This updates the handset identity." +
           (o.simlock ? "\nSIMlock data will also be written." : "");
    if (o.resetSettings)
      body += usesRelay(o.request.power)
                  ? "\nReset UI settings. Keep the relay on until the phone finishes saving."
                  : "\nReset UI settings. Keep the battery fitted until the phone finishes saving.";
    body += std::string("\n\n") + serviceStartHint(o.request.power);
    approved = std::move(o);
    modal = Modal::Question;
    progress = "Waiting for confirmation";
    lastResult = "Review";
    setFocus(Cancel);
    return;
  }
  dirty = true;
  startTask(write ? "Verifying identity" : "Service identity read",
            [o = std::move(o), action, write, forProvision, forEepromProvision, forTree]
            (Completion& result, const Observer& obs) {
    result.readAction = action;
    result.forProvision = forProvision;
    result.forEepromProvision = forEepromProvision;
    result.refreshTreeAfter = forTree;
    if (!write) result.readOwner = o.cobba;
    applyServiceResult(serviceCommand(o, obs), result, !write);
  });
}

std::string Desktop::latestBoardFlashCrc(std::string_view owner) const {
  return owner.empty() ? "" : profileStore().boardIdentity(owner).flashCrc;
}
void Desktop::chooseLibraryIdentity() {
  try {
    auto store = profileStore();
    require(store.initialized(), "No store at " + pathText(store.root));
    identityCandidates = collectIdentityCandidates(store, activeBoard);
    if (identityCandidates.empty()) {
      alert("Identity from library", "No usable identity records found in the store or library.");
      return;
    }
    std::vector<Item> rows;
    for (size_t i = 0; i < identityCandidates.size(); ++i)
      rows.push_back({identityCandidates[i].label, IdentityLibraryPick, int(i)});
    popup(IdentityLibraryPick, std::move(rows), 0, std::min(760, w - 60));
  } catch (const Error& e) {
    alert("Identity from library", e.what());
  }
}
void Desktop::applyIdentityCandidate(const IdentityCandidate& c) {
  if (modal == Modal::Provision) {
    provisionForm.imei = c.imei;
    provisionForm.originalImei = c.originalImei.empty() ? c.imei : c.originalImei;
    provisionForm.cobba = activeBoard.empty() ? c.cobba : activeBoard;
    provisionForm.seccode = c.seccode.empty() ? "12345" : c.seccode;
    provisionForm.serial = c.serial;
    modal = Modal::Provision;
    setFocus(Nil);
  } else if (modal == Modal::Service) {
    serviceForm.imei = c.imei;
    serviceForm.cobba = activeBoard.empty() ? c.cobba : activeBoard;
    serviceForm.msid.clear();
    serviceForm.flashCrc = latestBoardFlashCrc(activeBoard);
    if (activeBoard.empty()) serviceForm.flashCrc = c.flashCrc;
    modal = Modal::Service;
    setFocus(Nil);
  } else if (modal == Modal::InFlashEeprom) {
    inFlashForm.imei = c.imei;
    inFlashForm.originalImei = c.originalImei.empty() ? c.imei : c.originalImei;
    inFlashForm.cobba = activeBoard.empty() ? c.cobba : activeBoard;
    inFlashForm.seccode = c.seccode.empty() ? "12345" : c.seccode;
    inFlashForm.serial = c.serial;
    // The active Base (or an explicit edit) determines the retained firmware.
    if (inFlashForm.flashCrc.empty())
      inFlashForm.flashCrc = activeBoard.empty() ? c.flashCrc : latestBoardFlashCrc(activeBoard);
    modal = Modal::InFlashEeprom;
    setFocus(Nil);
  } else if (modal == Modal::IdentityEdit) {
    identityForm.imei = c.imei;
    identityForm.originalImei = c.originalImei.empty() ? c.imei : c.originalImei;
    identityForm.seccode = c.seccode;
    identityForm.serial = c.serial;
    if (identityForm.label.empty()) identityForm.label = "library identity";
    if (identityForm.source.empty() || identityForm.source == "user-asserted")
      identityForm.source = "library-identity";
    modal = Modal::IdentityEdit;
    setFocus(Nil);
  }
  say("Filled identity from " + c.label, 0x006026);
  owner = Nil;
  error.clear();
  dirty = true;
}
}  // namespace dct3::ui
