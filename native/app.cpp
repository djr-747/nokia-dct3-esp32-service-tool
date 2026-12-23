#include "app.hpp"
#include "eeprom.hpp"
#include "imagecheck.hpp"
#include "knk.hpp"
#include "provision.hpp"
#include "service.hpp"
#include <algorithm>
#include <sstream>
#include <iomanip>
namespace dct3 {
namespace {
const Model& selected(const Options& o) {
  require(o.request.model, "Select a phone with --model");
  return *o.request.model;
}
void fresh(const fs::path& path) {
  require(!path.empty(), "Choose a new output path with --output");
  require(!fs::exists(path), "Output already exists at " + pathText(path));
  auto partial = path;
  partial += ".partial";
  require(!fs::exists(partial), "Unfinished output exists at " + pathText(partial));
}
std::vector<Bytes> files(const Options& o) {
  require(o.packageCode.empty() ||
              (o.files.size() == 1 && !o.target.custom && o.target.scope != Scope::Range),
          "A selected FIASCO pack uses its own addresses. Assemble a flat image for Raw.");
  std::vector<Bytes> result;
  size_t total = 0;
  for (const auto& path : o.files) {
    auto data = readFile(path);
    if (!o.packageCode.empty()) data = selectEmbedded(data, o.packageCode);
    total += data.size();
    require(total <= 16 * MiB && result.size() < 128, "Too many inputs");
    result.push_back(std::move(data));
  }
  return result;
}
fs::path pairDir(const fs::path& source) {
  if (source.filename() == "pair.txt" && fs::is_regular_file(source))
    return fs::absolute(source).parent_path();
  return source;
}
Pair base(const Options& o, bool& verified, bool needPair) {
  auto& m = selected(o);
  require(!o.source.empty(), "Select a full backup with --base");
  auto path = pairDir(o.source);
  verified = fs::is_directory(path);
  if (verified) {
    auto pair = readPair(path);
    require(std::string_view(pair.model->name) == m.name,
            "This backup belongs to a different model");
    require(!o.geometry || o.geometry->id == pair.chip->id, "A backup has its own geometry");
    return pair;
  }
  require(!needPair, "Select a verified two-read backup directory or its pair.txt");
  return {&m, o.geometry ? o.geometry : &exampleChip(m), readFile(path, m.size())};
}
struct FastSource {
  Bytes data;
  const Chip* chip = nullptr;
  std::optional<Digest> digest;
  fs::path path;
  bool have = false;
};
FastSource fastSource(const Options& o, const Model& m) {
  FastSource out;
  if (o.source.empty()) return out;
  out.path = o.source;
  auto path = pairDir(o.source);
  if (fs::is_directory(path)) {
    auto pair = readPair(path);
    require(std::string_view(pair.model->name) == m.name,
            "This backup belongs to a different model");
    require(!o.geometry || o.geometry->id == pair.chip->id, "A backup has its own geometry");
    bool emu = emulatorPort(o.request.port);
    require(pair.emulated == emu,
            emu ? "Choose an emulator backup for an emulated target"
                : "Emulated and physical backups cannot be interchanged");
    out.chip = pair.chip;
    out.digest = sha(pair.data);
    out.data = std::move(pair.data);
  } else {
    out.data = readFile(path, m.size());
    out.chip = o.geometry;
    out.digest = sha(out.data);
  }
  out.have = true;
  return out;
}
std::string describe(const Model& m, bool detail) {
  std::ostringstream s;
  s << std::left << std::setw(7) << m.name << std::setw(8) << m.product << int(m.mib) << " MiB  "
    << range(Base, m.end()) << "  " << profileStatus(m);
  if (detail) {
    s << "\n       BT2 " << (m.config ? hex(0x2000 | m.config, 4) : "unknown") << "  Settings "
      << (m.settings ? hex(m.settings) : m.board.i2c.kib ?
          "I2C " + std::to_string(m.board.i2c.kib) + " KiB" : "unknown") << "  PPM examples";
    for (auto p : m.ppm)
      if (p) s << " " << hex(p);
    if (m.mib == 4) s << "\n       A21 " << (m.invertedA21() ? "inverted" : "direct")
                       << "  Top blocks " << (m.invertedA21() ? "5F0000" : "3F0000")
                       << "  Bottom blocks " << (m.invertedA21() ? "200000" : "400000");
    if (*m.note) s << "\n       " << m.note;
  }
  return s.str();
}
void showLayout(const Options& o, const Observer& obs) {
  Pair source{o.request.model, o.geometry, {}};
  if (!o.source.empty()) {
    require(!source.model && !source.chip, "A backup supplies both the board and the chip");
    source = readPair(pairDir(o.source));
  }
  require(source.model && source.chip, "Select --model and --chip or use --base with a backup");
  const auto& m = *source.model;
  const auto& c = *source.chip;
  require(m.size() == c.size(), "Chip capacity differs from the board window");
  const auto map = m.flashMap(source.emulated);
  std::string label = std::string(m.name) + "  " + m.product + "  " + hex(c.id, 8) + "  " + c.name;
  if (source.emulated)
    label += "  D3FP linear";
  else if (m.mib == 4)
    label += m.invertedA21() ? "  A21 inverted" : "  A21 direct";
  obs.say(label);
  if (m.settings) obs.say("Settings  " + range(m.settings, m.end()));
  if (m.board.i2c.kib)
    obs.say("External EEPROM  " + std::to_string(m.board.i2c.kib) + " KiB");
  if (c.family == Family::Array) {
    obs.say("Array  " + range(Base, m.end()) + "  Erase geometry unconfirmed");
    return;
  }
  obs.say("CPU address    Dump offset    Chip offset    Erase units");
  unsigned sectors = 0;
  for (uint32_t start = Base, end; start < m.end(); start = end) {
    const auto size = c.sectorSize(start, map);
    const auto offset = c.chipOffset(start, map);
    end = start + size;
    while (!o.detailed && end < m.end() && c.sectorSize(end, map) == size &&
           c.chipOffset(end, map) == offset + (end - start))
      end += size;
    const auto count = (end - start) / size;
    obs.say(range(start, end) + "  " + range(start - Base, end - Base) + "  " +
            range(offset, offset + (end - start)) + "  " + std::to_string(count) + " x " +
            std::to_string(size / 1024) + " KiB");
    sectors += count;
  }
  obs.say(std::to_string(sectors) + " sectors  " + std::to_string(m.mib) + " MiB");
}
void saved(const fs::path& file, View data, const Observer& obs) {
  saveNew(file, data);
  identical(data, readFile(file));
  obs.say("Saved " + pathText(file) + "\nSHA-256 " + hash(data));
}
void liveAllowed(const Pair& pair) {
  const auto& m = *pair.model;
  if (pair.emulated) {
    require(m.config && !m.externalVpp && pair.chip->emulatorWritable(),
            "No emulator writer for this board");
    return;
  }
  require(m.config && !m.externalVpp && !m.dualBankRisk, "Programming unavailable on this profile");
  require(pair.chip->stationWritable(), "No writer for the detected flash");
}
struct ChecksumState {
  bool checked = false, killed = false;
  std::vector<std::string> issues;
};
ChecksumState prepareImageChecksums(const Model& m, Bytes& image, const Options& o,
                                    const Observer& obs) {
  ChecksumState state;
  ImageReport report;
  try {
    report = analyzeImage(m, image);
  } catch (const Error&) {
    return state;  // Unrecognised image: nothing to check.
  }
  state.checked = true;
  state.killed = report.faidBypassed();
  if (report.faidBypassed()) {
    obs.say(report.mcuChecksumKilled
                ? "NokiX kill_mcu_check detected: MCU checksum bypass preserved"
                : "NokiX kill_faid_check detected: FAID bypass preserved; MCU checksum still checked");
  }
  auto issues = imageChecksumMismatches(report);
  if (!issues.empty() && o.fixChecksums) {
    ImageRepairOptions repair;
    repair.checksums = true;
    auto fixed = repairImage(m, image, repair);
    for (const auto& change : fixed.changes) obs.say("Fixed image checksum: " + change);
    image = std::move(fixed.data);
    report = std::move(fixed.after);
    issues = imageChecksumMismatches(report);
    if (issues.empty()) obs.say("Image checksums repaired");
  }
  state.issues = std::move(issues);
  for (const auto& issue : state.issues) obs.say("WARNING: Image checksum mismatch: " + issue);
  if (!state.issues.empty() && o.allowChecksumMismatch)
    obs.say("Continuing despite image checksum mismatch (--allow-checksum-mismatch)");
  return state;
}
void acknowledgeChecksums(const std::vector<std::string>& issues, const Options& o,
                          const char* command) {
  if (issues.empty() || o.allowChecksumMismatch) return;
  std::string detail = issues.front();
  if (issues.size() > 1) detail += " (+" + std::to_string(issues.size() - 1) + " more)";
  throw Error("Image checksum mismatch: " + detail + ". Use " + command +
              " --fix-checksums to repair the image or --allow-checksum-mismatch to continue.");
}
void provisionCommand(const Options& o, const Observer& obs) {
  require(o.request.model, "Select a phone with --model");
  const auto& m = *o.request.model;
  require(o.request.bt2.empty() ||
              (!o.request.port.empty() && o.cobba.empty() && o.msid.empty()),
          "--bt2 in provision requires a live COBBA read; omit --cobba and --msid");
  require(!o.output.empty(), "Choose a new output file with --output");
  require(m.settings != 0 && m.end() > m.settings,
          "This model has no in-flash EEPROM partition");
  const uint32_t partitionBytes = m.end() - m.settings;
  Bytes image, eeprom;
  uint32_t eepromStart = m.settings;
  if (!o.source.empty()) {
    require(o.mcu.empty() && o.ppm.empty() && o.eeprom.empty(),
            "Use --base without --mcu/--ppm/--eeprom");
    bool verified = false;
    auto src = base(o, verified, false);
    image = std::move(src.data);
    checkSize(m, image);
    eeprom.assign(image.begin() + (m.settings - Base), image.end());
  } else {
    require(!o.mcu.empty() && !o.ppm.empty() && !o.eeprom.empty(),
            "Supply --mcu, --ppm and --eeprom images, or --base for an existing image");
    auto mcu = readFile(o.mcu);
    auto ppm = readFile(o.ppm);
    eeprom = readFile(o.eeprom);
    const uint32_t programBytes = m.preserve() - Base;
    require(mcu.size() + ppm.size() == programBytes,
            "MCU + PPM must fill the model program area up to the settings partition");
    require(!eeprom.empty() && eeprom.size() <= partitionBytes,
            "EEPROM image is larger than the model settings partition");
    image.assign(m.size(), 0xFF);
    std::copy(mcu.begin(), mcu.end(), image.begin());
    std::copy(ppm.begin(), ppm.end(), image.begin() + mcu.size());
    // Some models keep the active EEPROM block at the top of a larger settings
    // partition (3330/3350/5510/6210/6250/7110) or below a reserved FFS tail
    // (5210/8855). Accept either a full partition image or the compact NVRAM
    // block the emulator ships.
    if (eeprom.size() < partitionBytes) {
      if (m.board.layout == Layout::ReservedTail && eeprom.size() == 0x10000)
        eepromStart = m.end() - 0x20000;
      else
        eepromStart = m.end() - uint32_t(eeprom.size());
      require(eepromStart >= m.settings && eepromStart + eeprom.size() <= m.end(),
              "EEPROM image does not fit the model settings partition");
    }
    std::copy(eeprom.begin(), eeprom.end(), image.begin() + (eepromStart - Base));
  }
  if (repairCalibration(image, m))
    obs.say("Calibration checksum " + hex(m.calibCksum) + " " + hex(m.calibStale, 4) + " -> " +
            hex(m.calibValue, 4));
  eeprom.assign(image.begin() + (eepromStart - Base), image.end());

  bool faidKilled = false;
  try {
    faidKilled = analyzeImage(m, image).faidCheckKilled;
  } catch (const Error&) {
    // Unrecognised or partial images can still be provisioned with an explicit seed.
  }

  std::array<uint8_t, 4> cobba{}, flashCrc{}, msidHash{};
  bool haveCobba = false, haveFlashCrc = false, haveHash = false;
  if (!o.msid.empty()) {
    auto msid = decode(o.msid);
    require(msid.size() == 13, "MSID must be 13 bytes");
    decodeMsid(View(msid), flashCrc, cobba, msidHash);
    haveCobba = haveFlashCrc = haveHash = true;
  }
  if (!o.cobba.empty()) {
    auto c = decode(o.cobba);
    require(c.size() == 4, "COBBA serial must be four bytes");
    require(!haveCobba || std::equal(c.begin(), c.end(), cobba.begin()),
            "COBBA conflicts with --msid");
    std::copy(c.begin(), c.end(), cobba.begin());
    haveCobba = true;
  }
  if (!haveCobba && !o.request.port.empty()) {
    auto port = openPort(o.request.port);
    Session session(*port, o.request, obs);
    auto serial = session.cobba();
    std::copy(serial.begin(), serial.end(), cobba.begin());
    haveCobba = true;
    session.finish();
  }
  require(haveCobba, "Supply --cobba, --msid or --port for a live COBBA read");
  if (!o.flashCrc.empty()) {
    auto f = decode(o.flashCrc);
    require(f.size() == 4, "Flash CRC field must be four bytes");
    std::copy(f.begin(), f.end(), flashCrc.begin());
    haveFlashCrc = true;
  }
  if (!haveFlashCrc && faidKilled) {
    flashCrc = KilledFaidFlashSeed;
    haveFlashCrc = true;
    obs.say("NokiX kill_faid_check detected: flash seed DEADFA1D");
  } else if (!haveFlashCrc && m.settings - Base >= 4) {
    const auto* seed = image.data() + (m.settings - Base) - 4;
    bool nonzero = false, nonff = true;
    for (int i = 0; i < 4; ++i) {
      nonzero |= seed[i] != 0;
      nonff &= seed[i] != 0xFF;
    }
    if (nonzero && nonff) {
      std::copy(seed, seed + 4, flashCrc.begin());
      haveFlashCrc = true;
    }
  }
  if (faidKilled && haveFlashCrc &&
      !std::equal(flashCrc.begin(), flashCrc.end(), KilledFaidFlashSeed.begin()))
    obs.say("WARNING: NokiX kill_faid_check seeds the DSP with DEADFA1D; supplied flash CRC " +
            encode(View(flashCrc.data(), flashCrc.size())) + " differs");
  std::optional<View> crcView, hashView;
  if (haveFlashCrc) crcView = View(flashCrc.data(), flashCrc.size());
  if (haveHash) hashView = View(msidHash.data(), msidHash.size());
  // The ROM6 EEPROM identity block and its pair slots use Rom6Lock2Def.
  auto id = buildIdentity(m, o.imei, View(cobba.data(), cobba.size()), crcView, hashView, true);
  if (!o.msid.empty()) {
    auto msid = decode(o.msid);
    require(std::equal(msid.begin(), msid.end(), id.msid.begin()),
            "Minted MSID does not match --msid");
  }
  const std::string code = o.seccode.empty() ? "12345" : o.seccode;
  bakeRom6Identity(eeprom, m, id, code, o.serial);
  std::copy(eeprom.begin(), eeprom.end(), image.begin() + (eepromStart - Base));
  const auto warning = firmwareWarning(m, image);
  if (!warning.empty()) obs.say(warning);
  saveNew(o.output, image);
  obs.say(identitySummary(id));
  if (!o.serial.empty()) obs.say("Device serial " + o.serial);
  obs.say("Provisioned image  " + pathText(o.output) + "\nSHA-256 " + hash(image));
}
void serviceCommand(const Options& o, const Observer& obs) {
  const auto& m = selected(o);
  require(!o.request.port.empty(), "Select a port with --port");
  require(!emulatorPort(o.request.port), "Service commands need a physical ESP32 bridge");
  auto port = openPort(o.request.port);
  const bool charger = o.request.power == Power::Charger;
  const ServiceBus bus = o.bus == "fbus" ? ServiceBus::Fbus : ServiceBus::Mbus;
  if (o.powerOffService) {
    require(bus == ServiceBus::Mbus, "MBUS power down needs --bus mbus");
    // In charger mode boot the handset on the relay, then release the
    // charger before sending CE/1D so the power-down is not undone by VCHAR.
    if (charger) {
      { BridgeServiceLink boot(*port, true, 4000, ServiceBus::Mbus); }
      port->pause(1000);
    }
    BridgeServiceLink link(*port, false, 0, ServiceBus::Mbus);
    ServiceOptions options;
    options.timeoutMs = 1000;
    auto log = [&](const std::string& line) { obs.say(line); };
    auto result = runServicePowerDown(link, options, log);
    obs.say(result.powerDownSent ? "Phone power down sent (MBUS CE/1D)"
                                 : "No MBUS service reply; phone may already be off.");
    return;
  }
  BridgeServiceLink link(*port, charger, charger ? 4000 : 0, bus);
  if (o.readService) {
    ServiceOptions options;
    auto log = [&](const std::string& line) { obs.say(line); };
    auto result = bus == ServiceBus::Fbus ? readFbusServiceIdentity(link, options, log)
                                          : readServiceIdentity(link, options, log);
    obs.say("Phone IMEI " + result.imei15 +
            (result.originalImei.empty() ? "" : "  Original IMEI " + result.originalImei) +
            (result.cobba[0] || result.cobba[1] || result.cobba[2] || result.cobba[3]
                 ? "  COBBA " + encode(View(result.cobba.data(), result.cobba.size())) +
                       "  MSID " + encode(View(result.msid.data(), result.msid.size())) +
                       "  Flash CRC " + encode(View(result.flashCrc.data(), result.flashCrc.size()))
                 : "  MSID unavailable"));
    return;
  }
  std::array<uint8_t, 4> cobba{}, flashCrc{}, msidHash{};
  bool haveCobba = false, haveFlashCrc = false, haveHash = false;
  if (!o.msid.empty()) {
    auto msid = decode(o.msid);
    require(msid.size() == 13, "MSID must be 13 bytes");
    decodeMsid(View(msid), flashCrc, cobba, msidHash);
    haveCobba = haveFlashCrc = haveHash = true;
  }
  if (!o.cobba.empty()) {
    auto c = decode(o.cobba);
    require(c.size() == 4, "COBBA serial must be four bytes");
    require(!haveCobba || std::equal(c.begin(), c.end(), cobba.begin()),
            "COBBA conflicts with --msid");
    std::copy(c.begin(), c.end(), cobba.begin());
    haveCobba = true;
  }
  if (!o.flashCrc.empty()) {
    auto f = decode(o.flashCrc);
    require(f.size() == 4, "Flash CRC field must be four bytes");
    require(!haveFlashCrc || std::equal(f.begin(), f.end(), flashCrc.begin()),
            "Flash CRC conflicts with --msid");
    std::copy(f.begin(), f.end(), flashCrc.begin());
    haveFlashCrc = true;
  }
  std::optional<View> cobbaView, crcView, hashView;
  if (haveCobba) cobbaView = View(cobba.data(), cobba.size());
  if (haveFlashCrc) crcView = View(flashCrc.data(), flashCrc.size());
  if (haveHash) hashView = View(msidHash.data(), msidHash.size());
  ServiceOptions options;
  options.verifyOnly = o.verifyOnly;
  options.writeSimlock = o.simlock;
  options.resetSettings = o.resetSettings;
  auto log = [&](const std::string& line) { obs.say(line); };
  const auto result = bus == ServiceBus::Fbus
                          ? runFbusServiceProvision(link, m, o.imei, cobbaView, crcView,
                                                    hashView, options, log)
                          : runServiceProvision(link, m, o.imei, cobbaView, crcView, hashView,
                                                options, log);
  obs.say("Service IMEI " + result.imei15 +
          (result.originalImei.empty() ? "" : "  Original IMEI " + result.originalImei) +
          (result.haveMsid
               ? "  MSID " + encode(View(result.msid.data(), result.msid.size())) +
                     "  Flash CRC " + encode(View(result.flashCrc.data(), result.flashCrc.size()))
               : "  MSID unavailable") +
          (result.resetSent ? "  settings reset sent" : ""));
}
void cobbaCommand(const Options& o, const Observer& obs) {
  (void)selected(o);
  require(!o.request.port.empty(), "Select a port with --port");
  require(!emulatorPort(o.request.port), "HPI COBBA read needs a physical ESP32 bridge");
  auto port = openPort(o.request.port);
  Session session(*port, o.request, obs);
  auto serial = session.cobba();
  obs.say("COBBA " + encode(View(serial.data(), serial.size())));
  session.finish();
}
Review emulatorReview(const Options& o, Session& s, const Observer& obs) {
  auto& m = *s.request.model;
  auto inputs = files(o);
  require(!inputs.empty() || o.target.scope == Scope::Erase, "Select a flash file");
  auto id = s.identify();
  auto c = findChip(id.chip);
  require(c && !id.second && c->size() == m.size(), "Unknown virtual flash geometry");
  Pair source{&m, c, s.capture(Base, m.end(), false, "Read emulator"), true, id.asic};
  liveAllowed(source);
  auto target = o.target;
  // A development image can have no product markers. A supported
  // addressed pack still carries its own offsets and record checksums.
  if (inputs.size() == 1 && (target.scope == Scope::Full || target.scope == Scope::Program) &&
      ((inputs.front()[0] != 11 && markers(inputs.front()).empty()) ||
       (inputs.front().size() == m.size() && inputs.front()[0] == 11 && inputs.front()[1] == 0 &&
        lower(pathText(o.files.front().extension())) == ".fls")))
    target.custom = true;
  auto desired = compose(m, source.data, inputs, target);
  auto checksums = prepareImageChecksums(m, desired, o, obs);
  auto warning = firmwareWarning(m, desired);
  if (!warning.empty()) obs.say(warning);
  if (changesSettings(m, source.data, desired)) {
    obs.say("WARNING: Replacing EEPROM can destroy the existing handset identity.");
    require(o.request.overwrite, "Use --overwrite-eeprom to approve this change");
  } else if (m.settings)
    obs.say("EEPROM preserved  " + range(m.settings, m.end()));
  auto digest = hash(desired);
  require(o.approval.empty() || o.approval == digest, "Emulator target changed since review");
  require(o.reviewedSource.empty() || o.reviewedSource == hash(source.data),
          "Emulator flash changed since review");
  auto changes = plan(*c, source.data, desired, m.settings, 0, FlashMap::Linear);
  obs.say(changes.summary());
  obs.say("Target SHA-256 " + digest);
  return {std::move(source), false, std::move(desired), std::move(changes), std::move(digest),
          std::move(warning), std::move(checksums.issues), checksums.killed};
}
}  // namespace

Review review(const Options& o, const Observer& obs, bool physical) {
  if (o.command == "emu-flash") {
    require(emulatorPort(o.request.port), "Choose a local emulator");
    auto link = connectEmulator(o.request.port);
    Session session(*link, o.request, obs);
    return emulatorReview(o, session, obs);
  }
  auto& m = selected(o);
  bool verified = false;
  auto source = base(o, verified, physical);
  obs.checkpoint();
  auto target = compose(m, source.data, files(o), o.target);
  auto checksums = prepareImageChecksums(m, target, o, obs);
  auto warning = firmwareWarning(m, target);
  if (!warning.empty()) obs.say(warning);
  auto& chip = *source.chip;
  if (physical) {
    liveAllowed(source);
    require(emulatorPort(o.request.port) == source.emulated,
            "Use a backup from this type of target");
    if (changesSettings(m, source.data, target)) {
      obs.say(
          "WARNING: Overwriting EEPROM can destroy the handset identity, including the IMEI and "
          "calibration.");
      require(o.request.overwrite, "Pass --overwrite-eeprom to approve replacing EEPROM");
    }
  }
  auto changes = plan(chip, source.data, target, m.settings, 0, m.flashMap(source.emulated));
  auto digest = hash(target);
  obs.say(std::string(m.name) + " " + m.product + "  " + chip.name + "  " + hex(chip.id, 8) +
          (verified     ? "  Verified pair"
           : o.geometry ? "  Offline geometry"
                        : "  Assumed offline geometry"));
  obs.say(std::string("Scope  ") + ScopeLabels[int(o.target.scope)] + "  " + profileStatus(m));
  if (m.settings) {
    bool same = std::equal(source.data.begin() + (m.settings - Base), source.data.end(),
                           target.begin() + (m.settings - Base));
    obs.say("Settings " + range(m.settings, m.end()) + (same ? "  Unchanged" : "  DIFFERENT"));
  }
  if (!physical) {
    if (changesSettings(m, source.data, target))
      obs.say(
          "WARNING: EEPROM changes can destroy phone identity. Write requires --overwrite-eeprom.");
    try {
      liveAllowed(source);
    } catch (const Error& e) {
      obs.say("Offline only. " + std::string(e.what()));
    }
  }
  obs.say(changes.summary());
  obs.say("Target SHA-256 " + digest);
  return {std::move(source),  verified,          std::move(target),
          std::move(changes), std::move(digest), std::move(warning),
          std::move(checksums.issues), checksums.killed};
}
FastReview fastReview(const Options& o, const Observer& obs, const Chip* knownChip) {
  require(o.request.model, "Select a phone with --model");
  const auto& m = *o.request.model;
  require(o.fast, "Fast review requires --fast");
  auto src = fastSource(o, m);
  const Chip* chip =
      knownChip ? knownChip : src.chip ? src.chip : o.geometry ? o.geometry : &exampleChip(m);
  require(chip && chip->size() == m.size(), "Chip capacity does not match this model");
  auto inputs = files(o);
  auto target = o.target;
  if (emulatorPort(o.request.port) && inputs.size() == 1 &&
      (target.scope == Scope::Full || target.scope == Scope::Program) &&
      ((inputs.front()[0] != 11 && markers(inputs.front()).empty()) ||
       (inputs.front().size() == m.size() && inputs.front()[0] == 11 && inputs.front()[1] == 0 &&
        lower(pathText(o.files.front().extension())) == ".fls")))
    target.custom = true;
  uint32_t end = target.end;
  if (target.scope == Scope::Range) {
    require(inputs.size() == 1 && !inputs.empty(), "Select a raw image for this range");
    require(target.start >= Base && inputs[0].size() <= m.end() - target.start,
            "Raw range exceeds flash capacity");
    end = target.start + uint32_t(inputs[0].size());
  }
  Bytes desired;
  if (src.have) {
    desired = compose(m, src.data, inputs, target);
  } else {
    Bytes placeholder(m.size(), 0xff);
    if ((target.scope == Scope::Mcu || target.scope == Scope::Ppm) && inputs.size() == 1 &&
        inputs[0].size() == m.size())
      desired = compose(m, inputs[0], inputs, target);
    else
      desired = compose(m, placeholder, inputs, target);
  }
  auto checksums = prepareImageChecksums(m, desired, o, obs);
  auto warning = firmwareWarning(m, desired);
  if (!warning.empty()) obs.say(warning);
  const bool emulated = emulatorPort(o.request.port);
  auto changes =
      fastPlan(m, *chip, desired, target.scope, target.start, end, src.have, emulated);
  const std::string digest = hash(desired);
  obs.say(std::string(m.name) + "  " + m.product + "  " + chip->name + "  " + hex(chip->id, 8) +
          (knownChip            ? "  Detected"
           : src.chip           ? "  Base geometry"
           : o.geometry         ? "  Offline geometry"
                                : "  Assumed offline geometry"));
  obs.say("Fast write  no pre-read / no pre-flash backup");
  obs.say(src.path.empty() ? "Backup  none (failure keeps journal and recovery hint)"
                           : "Backup  " + pathText(src.path));
  obs.say(std::string("Verify  ") +
          (o.verify ? "full readback after loader block CRCs"
                    : "loader block CRCs only (no wire readback)"));
  obs.say(changes.summary());
  obs.say("Target SHA-256 " + digest);
  FastReview r;
  r.model = &m;
  r.chip = chip;
  r.desired = std::move(desired);
  r.changes = std::move(changes);
  r.digest = digest;
  r.warning = std::move(warning);
  r.backupPath = src.path;
  r.backupDigest = src.digest;
  r.end = end;
  r.haveBackup = src.have;
  r.touchesSettings = scopeTouchesSettings(m, target.scope, target.start, end);
  r.emulated = emulatorPort(o.request.port);
  r.checksumIssues = std::move(checksums.issues);
  r.checksumKilled = checksums.killed;
  return r;
}
void run(Options o, const Observer& obs) {
  const auto& cmd = o.command;
  obs.checkpoint();
#ifndef _WIN32
  if (cmd == "bridge") return passthrough(o, obs);
#endif
  if (cmd == "eeprom") return eepromCommand(o, obs);
  if (cmd == "image") return imageCommand(o, obs);
  if (cmd == "knk") return knkCommand(o, obs);
  if (cmd == "provision") {
    provisionCommand(o, obs);
    return;
  }
  if (cmd == "service") {
    serviceCommand(o, obs);
    return;
  }
  if (cmd == "cobba") {
    cobbaCommand(o, obs);
    return;
  }
  if (cmd == "help") {
    obs.say(help());
    return;
  }
  if (cmd == "version") {
    obs.say(Version);
    return;
  }
  if (cmd == "models") {
    for (const auto& m : models) obs.say(describe(m, o.detailed));
    return;
  }
  if (cmd == "layout") return showLayout(o, obs);
  if (cmd == "chips") {
    for (const auto& c : chips) {
      const std::string cap = c.kib ? std::to_string(c.kib) + " KiB"
                                   : std::to_string(c.mib) + " MiB";
      auto line = hex(c.id, 8) + "  " + cap + "  " + c.name;
      if (c.stationWritable()) {
        line += c.emulatorWritable() ? "  RS01 / emulator writer" : "  RS01 writer";
        auto tested = norBenchModels(c);
        line += tested.empty() ? "  No bench write" : "  Bench write on " + tested;
      } else {
        line += "  Array read only";
      }
      obs.say(line);
    }
    return;
  }
  if (cmd == "ports") {
    auto v = ports();
    for (auto& name : v) obs.say(name);
    if (v.empty()) obs.say("No USB serial ports found");
    return;
  }
  if (cmd == "inspect") {
    require(!o.files.empty(), "Select at least one image");
    for (auto& path : o.files) {
      obs.checkpoint();
      auto data = readFile(path);
      obs.say(pathText(path.filename()) + "  " + std::to_string(data.size()) + " bytes");
      if (!o.packageCode.empty()) {
        obs.say("Release SHA-256 " + hash(data));
        data = selectEmbedded(data, o.packageCode);
        obs.say("Selected MCU and PPM " + o.packageCode + "  " + std::to_string(data.size()) +
                " bytes");
      }
      auto embedded = (!o.target.custom && data[0] == 11) ? embeddedPacks(data, path)
                                                          : std::vector<FiascoPackage>{};
      if (embedded.empty())
        obs.say(inspect(data, o.target.custom).summary());
      else {
        obs.say("DCT3 FIASCO 0B   " + quantity(embedded.size(), "language pack") +
                "   choose one with --pack");
        for (const auto& p : embedded) obs.say(p.summary());
      }
      obs.say(std::string(o.packageCode.empty() ? "" : "Selected records ") + "SHA-256 " +
              hash(data));
    }
    return;
  }
  if (cmd == "fiasco") {
    require(o.files.size() == 1, "Supply a FIASCO release file or folder");
    auto found = readFiascoFolder(o.files.front(), o.request.model, [&] { obs.checkpoint(); });
    for (auto& warning : found.warnings) obs.say("Skipped  " + warning);
    obs.say(quantity(found.components, "FIASCO component") + "  " +
            quantity(found.packages.size(), "compatible package"));
    require(!found.packages.empty(), "No compatible FIASCO packages in this folder");
    for (const auto& pkg : found.packages) obs.say(pkg.summary());
    return;
  }
  if (cmd == "compare") {
    require(o.files.size() == 2, "Select exactly two files to compare");
    auto data = files(o);
    obs.say("A  " + hash(data[0]) + "\nB  " + hash(data[1]));
    identical(data[0], data[1]);
    obs.say("Byte-identical");
    return;
  }
  if (cmd == "audit") {
    require(!o.source.empty(), "Select the verified backup directory");
    const auto folder = pairDir(o.source);
    auto pair = readPair(folder);
    if (!o.files.empty()) {
      const auto& file = o.files.front();
      require(!fs::equivalent(file, folder / "A.fls") && !fs::equivalent(file, folder / "B.fls"),
              "Use a separate readback file");
      auditReadback(file, pair);
    }
    obs.say(std::string(pair.model->name) + "  " + pair.chip->name +
            (o.files.empty() ? "  A and B" : "  A, B and readback") +
            " match all page records\nSHA-256 " + hash(pair.data));
    return;
  }
  if (cmd == "split") {
    fresh(o.output);
    require(o.files.size() == 1, "Select one full image");
    auto& m = selected(o);
    auto data = readFile(o.files[0], m.size());
    uint32_t boundary = o.target.start ? o.target.start : ppmStart(m, data);
    split(m, data, o.output, boundary);
    obs.say("PPM " + hex(boundary) + "  Split into " + pathText(o.output));
    return;
  }
  if (cmd == "assemble" || cmd == "join") {
    fresh(o.output);
    const auto& m = selected(o);
    auto parts = files(o);
    Bytes output;
    if (cmd == "assemble")
      output = assemble(m, parts);
    else {
      require(parts.size() == (m.settings ? 3 : 2),
              "Supply MCU, PPM and any separate settings file, in that order");
      require(parts[0].size() + parts[1].size() == m.preserve() - Base,
              "MCU + PPM length does not match this model");
      for (const auto& part : parts) append(output, part);
      checkSize(m, output);
    }
    saved(o.output, output, obs);
    return;
  }
  if (cmd == "plan" || cmd == "simulate") {
    if (!o.output.empty()) fresh(o.output);
    auto r = review(o, obs, false);
    acknowledgeChecksums(r.checksumIssues, o, cmd.c_str());
    if (cmd == "simulate") {
      auto& image = r.source.data;
      unsigned n = 0;
      for (auto& s : r.changes.sectors) {
        obs.checkpoint();
        for (auto& b : s.batches)
          executeOffline(image, *r.source.chip, b, r.source.model->flashMap(r.source.emulated));
        obs.update("Simulating", ++n, uint32_t(r.changes.sectors.size()));
      }
      identical(image, r.desired);
      obs.say("Offline erase, program and byte comparison passed");
      if (!o.output.empty()) saved(o.output, image, obs);
    }
    return;
  }
  auto& req = o.request;
  req.verifyFull = o.verify;
  req.arbitrary =
      o.target.custom || o.target.scope == Scope::Range || o.target.scope == Scope::Erase;
  if (cmd == "emu-flash" || cmd == "emu-run") {
    require(emulatorPort(req.port), "Select the emulator with --port emu:8210");
    auto link = connectEmulator(req.port);
    Session s(*link, req, obs);
    if (cmd == "emu-run") {
      s.resume();
      return;
    }
    auto& m = *s.request.model;
    auto file = o.output.empty() ? fs::path("dct3-output") /
                                       (std::string(m.name) + "-emu-" + now()) / "readback.fls"
                                 : o.output;
    if (o.fast) {
      auto id = s.identify();
      auto c = findChip(id.chip);
      require(c && !id.second && c->size() == m.size(), "Unknown virtual flash geometry");
      fresh(file);
      auto log = file;
      log += ".write.log";
      fresh(log);
      if (o.verify) {
        auto audit = file;
        audit += ".audit";
        fresh(audit);
      }
      s.request.result = file;
      s.request.verifyFull = o.verify;
      auto r = fastReview(o, obs, c);
      acknowledgeChecksums(r.checksumIssues, o, "emu-flash");
      if (r.touchesSettings) {
        obs.say("WARNING: Fast write overwrites EEPROM. This can destroy phone identity.");
        require(req.overwrite, "Use --overwrite-eeprom to approve this change");
      }
      s.fastWrite(r.desired, o.target.scope, o.target.start, r.end, r.digest, r.backupPath,
                  r.backupDigest);
      if (o.verify) obs.say("Readback  " + pathText(file));
      if (!o.stay) s.resume();
      return;
    }
    fresh(file);
    auto original = file;
    original += ".before";
    fresh(original);
    for (auto ext : {".write.log", ".audit"}) {
      auto path = file;
      path += ext;
      fresh(path);
    }
    s.request.result = file;
    auto r = emulatorReview(o, s, obs);
    acknowledgeChecksums(r.checksumIssues, o, "emu-flash");
    saved(original, r.source.data, obs);
    s.restore(r.source, r.desired, o.target.scope, r.digest, false);
    obs.say("Readback  " + pathText(file));
    if (!o.stay) s.resume();
    return;
  }
  if (req.port == "auto") {
    auto p = ports();
    require(p.size() == 1, "Select one serial port explicitly");
    req.port = p[0];
  }
  require(!req.port.empty(), "Select a port with --port");
  // A local HELLO returns the board without starting the guest. Keep
  // the same connection through validation and execution. USB still
  // requires an explicit model and all checks before opening the port.
  std::unique_ptr<Link> port;
  std::optional<Session> session;
  auto connect = [&] {
    obs.checkpoint();
    obs.say("Opening " + req.port + (emulatorPort(req.port) ? "  local emulator" : "  921600 8N1"));
    port = openPort(req.port);
    session.emplace(*port, req, obs);
  };
  if (!req.model && emulatorPort(req.port) && cmd != "status" && cmd != "pulse") {
    connect();
    req.model = session->request.model;
  }
  std::optional<Review> writing;
  std::optional<FastReview> fastWriting;
  std::optional<Pair> preflight;
  Bytes verify;
  std::vector<Span> verifySpans;
  if (cmd == "pulse")
    require(!emulatorPort(req.port) && req.power == Power::Charger && o.pulseMs >= 100 &&
                o.pulseMs <= 10000,
            "Physical charger pulse needs --ms 100..10000");
  else if (cmd != "status") {
    const auto& m = selected(o);
    require(m.config, "No supported loader for this profile");
    if (cmd == "backup") {
      fresh(o.output);
      req.directory = o.output;
    } else if (cmd == "write") {
      fresh(o.output);
      req.result = o.output;
      for (auto ext : {".audit", ".write.log"}) {
        auto p = req.result;
        p += ext;
        fresh(p);
      }
      if (o.fast) {
        fastWriting = fastReview(o, obs);
        acknowledgeChecksums(fastWriting->checksumIssues, o, "write");
        if (fastWriting->touchesSettings) {
          obs.say("WARNING: Fast write overwrites EEPROM. This can destroy phone identity.");
          require(req.overwrite, "Pass --overwrite-eeprom to approve replacing EEPROM");
        }
        require(o.approval == fastWriting->digest,
                "Use --confirm with the exact SHA-256 from Plan");
      } else {
        writing = review(o, obs, true);
        acknowledgeChecksums(writing->checksumIssues, o, "write");
        require(o.approval == writing->digest, "Use --confirm with the exact SHA-256 from Plan");
      }
    } else if (cmd == "preflight") {
      bool pair = false;
      preflight = base(o, pair, true);
      liveAllowed(*preflight);
    } else if (cmd == "read" || cmd == "verify") {
      if (!req.start) req.start = Base;
      if (cmd == "read") {
        fresh(o.output);
        if (!req.end) req.end = m.end();
      } else if (!o.source.empty()) {
        bool pair = false;
        auto src = base(o, pair, false);
        verify = compose(m, src.data, files(o), o.target);
        auto checksums = prepareImageChecksums(m, verify, o, obs);
        acknowledgeChecksums(checksums.issues, o, "verify");
        req.start = Base;
        req.end = m.end();
      } else {
        auto inputs = files(o);
        require(!inputs.empty(), "Select an image to verify");
        if (!o.target.custom && inputs[0].front() == 11) {
          require(req.start == Base, "FIASCO records carry their own addresses. Clear Start.");
          verifySpans = addressed(m, inputs);
          req.end = verifySpans.back().end();
        } else {
          require(inputs.size() == 1, "Select one raw image to verify or use --base");
          verify = std::move(inputs[0]);
          req.end = req.start + uint32_t(verify.size());
        }
      }
      require(req.start >= Base && req.start < req.end && req.end <= m.end(),
              "Choose a valid flash range");
    } else
      require(cmd == "id", "Unknown operation");
    obs.say(describe(m, false));
  }
  obs.checkpoint();
  if (!session)
    connect();
  else
    session->request = req;
  auto& s = *session;
  if (cmd == "status") return;
  if (cmd == "pulse") {
    s.pulse(o.pulseMs);
    return;
  }
  if (cmd == "id") {
    s.identify();
    return;
  }
  if (cmd == "backup") {
    s.backup();
    return;
  }
  if (preflight) {
    s.restore(*preflight, preflight->data, Scope::Program, "", true);
    return;
  }
  if (fastWriting) {
    s.fastWrite(fastWriting->desired, o.target.scope, o.target.start, fastWriting->end,
                fastWriting->digest, fastWriting->backupPath, fastWriting->backupDigest);
    return;
  }
  if (writing) {
    s.restore(writing->source, writing->desired, o.target.scope, o.approval, false);
    return;
  }
  if (!verifySpans.empty()) {
    for (const auto& span : verifySpans) {
      auto actual =
          s.capture(span.start, span.end(), false, "Verifying addressed bytes", LCD_VERIFY);
      identical(span.data, actual, span.start);
      obs.say("Matched " + range(span.start, span.end()) + "  SHA-256 " + hash(actual));
    }
    s.finish();
    obs.say("Phone matches all addressed FIASCO data");
    return;
  }
  auto data = s.capture(req.start, req.end, false, cmd == "read" ? "Reading" : "Verifying",
                        cmd == "read" ? LCD_READ : LCD_VERIFY);
  s.finish();
  if (cmd == "read")
    saved(o.output, data, obs);
  else {
    identical(data, verify, req.start);
    obs.say("Phone matches " + range(req.start, req.end) + "  SHA-256 " + hash(data));
  }
}
}  // namespace dct3
