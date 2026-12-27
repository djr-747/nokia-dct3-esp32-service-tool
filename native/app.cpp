#include "app.hpp"
#include "eeprom.hpp"
#include "imagecheck.hpp"
#include "knk.hpp"
#include "provision.hpp"
#include "service.hpp"
#include "store.hpp"
#include "viewer.hpp"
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
bool isBoardSnapshotReference(const fs::path& source) {
  return pathText(source).starts_with("board://");
}
bool isRecipeReference(const fs::path& source) {
  return pathText(source).starts_with("recipe://");
}
Bytes readRecipeReference(const Options& o, const fs::path& source) {
  auto id = pathText(source).substr(9);
  require(!id.empty(), "Empty library recipe reference");
  Store store(o.storeRoot.empty() ? defaultStoreRoot() : o.storeRoot);
  require(store.initialized(), "No store at " + pathText(store.root));
  auto recipe = store.recipe(id);
  require(recipe["type"].stringOr() == "firmware",
          "Provision Base recipe must be a firmware library recipe");
  require(recipe.contains("files") && recipe["files"].isArray() &&
              !recipe["files"].array().empty(),
          "Recipe has no source image");
  return store.readBlob(recipe["files"].array().front()["sha256"].asString());
}
void parseBoardSnapshotReference(std::string_view text, std::string& owner, std::string& snapshot) {
  require(text.starts_with("board://"), "Bad board backup reference");
  auto rest = text.substr(8);
  auto slash = rest.find('/');
  require(slash != std::string_view::npos && slash > 0 && slash + 1 < rest.size(),
          "Bad board backup reference " + std::string(text));
  owner = normalizeCobba(rest.substr(0, slash));
  snapshot = std::string(rest.substr(slash + 1));
}
Pair resolveBoardSnapshotPair(const Options& o, const fs::path& source, bool requireVerified,
                              bool& verified) {
  std::string owner, snapshotId;
  parseBoardSnapshotReference(pathText(source), owner, snapshotId);
  Store store(o.storeRoot.empty() ? defaultStoreRoot() : o.storeRoot);
  require(store.initialized(), "No store at " + pathText(store.root));
  require(store.boardExists(owner), "Unknown board profile " + owner);
  if (!o.cobba.empty())
    require(normalizeCobba(o.cobba) == owner, "Base belongs to board " + owner +
                ". Choose a backup for the selected handset.");
  const auto snap = store.snapshot(owner, snapshotId);
  verified = snapshotUsableAsBase(snap);
  if (requireVerified)
    require(verified, "Snapshot " + snapshotId + " on board " + owner +
                      " is not a verified two-read backup or verified readback. Run Backup first.");
  auto data = store.readSnapshot(snap);
  require(!snap.model.empty(), "Backup snapshot " + snapshotId + " has no model");
  const auto& m = snap.profile();
  require(data.size() == m.size(), "Backup snapshot size differs from model " + std::string(m.name));
  const Chip* chip = snap.chip.empty() ? (o.geometry ? o.geometry : &exampleChip(m))
                                       : &chipOf(snap.chip);
  require(chip->size() == m.size(), "Backup snapshot chip capacity differs from model");
  uint8_t asic = 0;
  if (!snap.asic.empty()) {
    auto n = number(snap.asic, 16);
    require(n > 0 && n < 255, "Backup snapshot has invalid ASIC id");
    asic = uint8_t(n);
  }
  return {&m, chip, std::move(data), snap.emulated, asic};
}
fs::path pairDir(const fs::path& source) {
  if (isBoardSnapshotReference(source)) return source;
  if (source.filename() == "pair.txt" && fs::is_regular_file(source))
    return fs::absolute(source).parent_path();
  return source;
}
Pair base(const Options& o, bool& verified, bool needPair) {
  auto& m = selected(o);
  require(!o.source.empty(), "Select a full backup with --base");
  if (isRecipeReference(o.source)) {
    require(!needPair, "A library recipe cannot be used as a verified backup. Run Backup first.");
    auto data = readRecipeReference(o, o.source);
    require(data.size() == m.size(), "Recipe image size differs from the selected board");
    verified = false;
    return {&m, o.geometry ? o.geometry : &exampleChip(m), std::move(data)};
  }
  if (isBoardSnapshotReference(o.source)) {
    bool isVerified = false;
    auto pair = resolveBoardSnapshotPair(o, o.source, needPair, isVerified);
    require(pair.model == &m, "This backup belongs to a different model or flash window");
    require(!o.geometry || o.geometry->id == pair.chip->id, "A backup has its own geometry");
    verified = isVerified;
    return pair;
  }
  auto path = pairDir(o.source);
  verified = fs::is_directory(path);
  if (verified) {
    require(fs::is_regular_file(path / "pair.txt"),
            "Folder is not a verified backup pair (missing pair.txt): " + pathText(path) +
                ". Select a board backup in the Handset selector or run Backup.");
    auto pair = readPair(path);
    require(pair.model == &m, "This backup belongs to a different model or flash window");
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
  if (isBoardSnapshotReference(o.source)) {
    bool verified = false;
    auto pair = resolveBoardSnapshotPair(o, o.source, false, verified);
    require(pair.model == &m, "This backup belongs to a different model or flash window");
    bool emu = emulatorPort(o.request.port);
    require(pair.emulated == emu,
            emu ? "Choose an emulator backup for an emulated target"
                : "Emulated and physical backups cannot be interchanged");
    out.chip = pair.chip;
    out.digest = sha(pair.data);
    out.data = std::move(pair.data);
    out.have = true;
    return out;
  }
  auto path = pairDir(o.source);
  if (fs::is_directory(path)) {
    auto pair = readPair(path);
    require(pair.model == &m, "This backup belongs to a different model or flash window");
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
    if (isBoardSnapshotReference(o.source)) {
      bool verified = false;
      source = resolveBoardSnapshotPair(o, o.source, false, verified);
    } else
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
  std::optional<std::array<uint8_t, 4>> seed;
  bool checked = false, killed = false;
  std::vector<std::string> issues;
};
ChecksumState prepareImageChecksums(const Model& m, Bytes& image, const Options& o,
                                    const Observer& obs,
                                    std::optional<ProgramRange> selected = {}) {
  ChecksumState state;
  ImageReport report;
  try {
    report = analyzeImage(m, image);
  } catch (const Error&) {
    state.seed = imageFlashSeed(m, image, report, o.target.bounds.end);
    return state;  // A custom image can retain a valid flash seed.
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
    if (selected || (programScope(o.target.scope) && o.target.bounds.specified())) {
      const auto area = selected ? *selected : programRange(m, o.target, image);
      require(std::equal(image.begin(), image.begin() + (area.start - Base), fixed.data.begin()) &&
                  std::equal(image.begin() + (area.end - Base), image.end(),
                             fixed.data.begin() + (area.end - Base)),
              "Checksum repair would change data outside the selected program bounds");
    }
    for (const auto& change : fixed.changes) obs.say("Fixed image checksum: " + change);
    image = std::move(fixed.data);
    report = std::move(fixed.after);
    issues = imageChecksumMismatches(report);
    if (issues.empty()) obs.say("Image checksums repaired");
  }
  state.seed = imageFlashSeed(m, image, report, o.target.bounds.end);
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
    eepromStart = overlaySettings(m, image, eeprom);
  }
  const auto& fields = settingsProfile(m, image);
  if (&fields != &m) obs.say(std::string("EEPROM record layout  ") + fields.product);
  if (repairCalibration(image, fields))
    obs.say("Calibration checksum " + hex(fields.calibCksum) + " " + hex(fields.calibStale, 4) +
            " -> " + hex(fields.calibValue, 4));
  eeprom.assign(image.begin() + (eepromStart - Base), image.end());

  ImageReport before;
  try {
    before = analyzeImage(m, image);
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
  const bool faidKilled = before.faidCheckKilled;
  if (!haveFlashCrc) {
    if (auto seed = imageFlashSeed(m, image, before, o.target.bounds.end)) {
      flashCrc = *seed;
      haveFlashCrc = true;
      if (faidKilled) obs.say("NokiX kill_faid_check detected: flash seed DEADFA1D");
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
  bakeRom6Identity(eeprom, fields, id, code, o.serial, o.originalImei);
  std::copy(eeprom.begin(), eeprom.end(), image.begin() + (eepromStart - Base));
  refreshEepromChecksums(image, before, eepromStart);
  const auto warning = firmwareWarning(m, image);
  if (!warning.empty()) obs.say(warning);
  saveNew(o.output, image);
  obs.say(identitySummary(id));
  if (!o.serial.empty()) obs.say("Device serial " + o.serial);
  obs.say("Provisioned image  " + pathText(o.output) + "\nSHA-256 " + hash(image));
}
std::string targetNotes(const Model& m, const Target& target, View previous, View desired,
                        const Observer& obs,
                        std::optional<ProgramRange> selected = {}) {
  auto text = firmwareWarning(m, desired);
  auto line = [&](const std::string& value) {
    if (!text.empty()) text += '\n';
    text += value;
  };
  if (auto warning = settingsLayoutWarning(m, previous, desired); !warning.empty())
    line(warning);
  const auto& fields = settingsProfile(m, desired);
  if (&fields != &m) line(std::string("EEPROM record layout  ") + fields.product);
  if (&m != &modelOf(m.name))
    line("WARNING   Fitted NOR " + std::to_string(m.mib) + " MiB  " + range(Base, m.end()) +
         (m.mib != 4 ? "" : m.invertedA21() ? "  A21 inverted" : "  A21 direct"));
  if (programScope(target.scope) && (selected || target.bounds.specified())) {
    const auto area = selected ? *selected : programRange(m, target, desired);
    line("Selected program range  " + range(area.start, area.end) +
         (target.bounds.ppm ? "    PPM " + hex(target.bounds.ppm) : ""));
    if (area.end > m.preserve())
      line("WARNING   This range extends into the board profile's settings area.");
  }
  if (!text.empty()) obs.say(text);
  return text;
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
  auto warning = targetNotes(m, target, source.data, desired, obs);
  if (changesSettings(m, source.data, desired)) {
    checkTargetIdentity(o, desired, checksums.seed, obs);
    obs.say("WARNING: Replacing EEPROM can destroy the existing handset identity.");
    require(o.request.overwrite, "Use --overwrite-eeprom to approve this change");
  } else if (m.settings)
    obs.say("EEPROM preserved  " + range(m.settings, m.end()));
  auto digest = hash(desired);
  require(o.approval.empty() || o.approval == digest, "Emulator target changed since review");
  require(o.reviewedSource.empty() || o.reviewedSource == hash(source.data),
          "Emulator flash changed since review");
  auto changes = plan(*c, source.data, desired, m.settings, 0, m.flashMap(true),
                      WriteOrder::Ascending);
  obs.say(changes.summary());
  obs.say("Target SHA-256 " + digest);
  return {std::move(source), false, std::move(desired), std::move(changes), std::move(digest),
          std::move(warning), std::move(checksums.issues), checksums.killed};
}
}  // namespace

Bytes readBaseImage(const Options& opt) {
  bool verified = false;
  return base(opt, verified, false).data;
}

void reviewSelection(const Options& opt) {
  const auto& model = selected(opt);
  if (!model.settings || opt.files.empty() || opt.cobba.empty() || opt.storeRoot.empty()) return;
  const bool extended = programScope(opt.target.scope) &&
                        opt.target.bounds.limit(model) > model.settings;
  if (!extended && opt.target.scope != Scope::Full && opt.target.scope != Scope::Eeprom)
    return;
  if (extended && opt.fast) {
    // A short flat patch can end well before a custom program limit.
    // Reuse the exact write span, including any sector reconstruction.
    fastReview(opt, {});
    return;
  }
  // Inspect a newly selected candidate offline. A safe write will check the
  // exact assembled target again against its verified base before confirmation.
  auto source = opt.source.empty() ? Bytes(model.size(), 0xff) : readBaseImage(opt);
  auto target = compose(model, source, files(opt), opt.target);
  const auto checksums = prepareImageChecksums(model, target, opt, {});
  if (opt.fast || (!extended && opt.source.empty()) || changesSettings(model, source, target))
    checkTargetIdentity(opt, target, checksums.seed, {});
}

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
  if (changesSettings(m, source.data, target))
    checkTargetIdentity(o, target, checksums.seed, obs, o.command != "verify");
  auto warning = targetNotes(m, o.target, source.data, target, obs);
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
  auto changes = plan(chip, source.data, target, m.settings, 0, m.flashMap(source.emulated),
                      writeOrder(source.emulated));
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
    require(target.start >= Base && target.start < m.end() &&
                inputs[0].size() <= m.end() - target.start,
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
  std::optional<ProgramRange> selected;
  if (programScope(target.scope) && (target.bounds.specified() || target.custom)) {
    auto area = programRange(m, target, src.have ? src.data : desired);
    target.start = area.start;
    end = area.end;
    if (target.custom && inputs.size() == 1 && inputs[0].size() < area.size())
      end = area.start + uint32_t(inputs[0].size());
    if (target.custom && inputs.size() == 2 && !src.have)
      require(inputs[0].size() == target.bounds.ppm - area.start &&
                  inputs[1].size() == area.end - target.bounds.ppm,
              "Fast write needs a Base to preserve gaps between flat MCU and PPM files");
    selected = ProgramRange{area.start, end};
  }
  const bool touchesSettings = scopeTouchesSettings(m, target.scope, target.start, end);
  if (o.recovery)
    obs.say("Recovery write: no verified baseline; full readback verification required");
  auto checksums = prepareImageChecksums(m, desired, o, obs, selected);
  if (touchesSettings) checkTargetIdentity(o, desired, checksums.seed, obs);
  auto warning = targetNotes(m, target, src.have ? View(src.data) : View{}, desired, obs, selected);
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
  const bool partial = !src.have && !changes.coversFlash(m);
  obs.say(std::string("Verify  ") +
          (!o.verify ? "loader block CRCs only (no wire readback)"
           : partial ? "full readback, compare written sectors only"
                     : "full readback after loader block CRCs"));
  obs.say(changes.summary());
  obs.say((partial ? "Plan SHA-256 " : "Target SHA-256 ") + digest);
  FastReview r;
  r.model = &m;
  r.chip = chip;
  r.desired = std::move(desired);
  r.changes = std::move(changes);
  r.digest = digest;
  r.warning = std::move(warning);
  r.backupPath = src.path;
  r.backupDigest = src.digest;
  r.start = target.start;
  r.end = end;
  r.touchesSettings = touchesSettings;
  r.emulated = emulatorPort(o.request.port);
  r.checksumIssues = std::move(checksums.issues);
  r.checksumKilled = checksums.killed;
  return r;
}
std::string storePrewriteData(const Options& o, const Model& m, View data,
                              std::string_view trust, const std::string& source,
                              const Observer& obs) {
  if (o.storeRoot.empty() || o.cobba.empty() || data.size() != m.size()) return {};
  try {
    Store store(o.storeRoot);
    if (!store.initialized()) return {};
    auto owner = normalizeCobba(o.cobba);
    if (!store.boardExists(owner)) return {};
    auto id = recordPrewriteSnapshot(store, owner, m, data, trust, source,
                                     std::string("pre-write baseline before ") +
                                         (o.recovery ? "recovery" : "flash") + " write");
    obs.say("Recorded pre-write snapshot " + id + " under board " + owner);
    return id;
  } catch (const Error& e) {
    obs.say(std::string("WARNING: Could not record pre-write snapshot: ") + e.what());
    return {};
  }
}
std::string storePrewriteBackup(const Options& o, const Model& m, const fs::path& backupPath,
                                const std::optional<Digest>& backupDigest,
                                const Observer& obs) {
  if (o.storeRoot.empty() || o.cobba.empty() || backupPath.empty()) return {};
  std::error_code ec;
  if (fs::is_directory(backupPath) && fs::is_regular_file(backupPath / "pair.txt")) {
    try {
      auto pair = readPair(backupPath);
      if (pair.model == &m)
        return storePrewriteData(o, m, pair.data, "verified-pair", pathText(backupPath), obs);
    } catch (const Error&) {
    }
  }
  if (fs::is_regular_file(backupPath) && fs::file_size(backupPath, ec) == m.size()) {
    try {
      auto data = readFile(backupPath, m.size());
      if (!backupDigest || sha(data) == *backupDigest)
        return storePrewriteData(o, m, data, "single-read", pathText(backupPath), obs);
    } catch (const Error&) {
    }
  }
  return {};
}
CommandResult finishFlash(const Options& o, const Observer& obs, Session& session,
                          WriteRecord& write, const std::string& warning) {
  CommandResult result{write.verification};
  if (o.storeRoot.empty() || o.cobba.empty()) return result;
  try {
    Store store(o.storeRoot);
    if (!store.initialized()) return result;
    const auto owner = normalizeCobba(o.cobba);
    if (!store.boardExists(owner)) return result;
    if (!o.files.empty()) write.targetPath = pathText(o.files.front());
    if (o.verify) write.readback = session.request.result;
    write.journal = session.request.result;
    write.journal += ".write.log";
    write.recipe = o.recipe;
    write.programEnd = o.target.bounds.end;
    write.allowIdentityChange = o.allowIdentityChange;
    if (!warning.empty()) write.warnings.push_back(warning);
    write.chip = findChip(session.id.chip);
    write.asic = session.id.asic;
    write.emulated = session.link.emulated();
    const auto snapshot = recordWriteResult(store, owner, *session.request.model, write);
    result.stored = true;
    // Promote only this operation's fully checked readback. Looking up the
    // latest snapshot can pick up an unrelated import or a previous write.
    if (write.verification == WriteVerification::Full && !snapshot.empty())
      result.capturedBase = boardSnapshotReference(owner, snapshot);
    obs.say("Recorded write event under board " + owner);
  } catch (const Error& e) {
    obs.say(std::string("WARNING: Could not record write in store: ") + e.what());
  }
  return result;
}

CommandResult writeFast(const Options& o, const Observer& obs, Session& session,
                        const FastReview& review) {
  WriteRecord write;
  write.mode = o.recovery ? "recovery" : "fast";
  write.targetSha = review.digest;
  write.backupPath = pathText(review.backupPath);
  if (review.backupDigest) write.backupDigest = encode(*review.backupDigest);
  write.prewriteSnapshot = storePrewriteBackup(o, *review.model, review.backupPath,
                                               review.backupDigest, obs);
  write.verification = session.fastWrite(review.desired, o.target.scope, review.start, review.end,
                                          review.digest, review.backupPath, review.backupDigest);
  return finishFlash(o, obs, session, write, review.warning);
}

CommandResult run(Options o, const Observer& obs) {
  const auto& cmd = o.command;
  obs.checkpoint();
  if (cmd == "bridge") {
    passthrough(o, obs);
    return {};
  }
  if (!o.cobba.empty() && (cmd == "backup" || cmd == "read" || cmd == "verify" ||
                           cmd == "write" || cmd == "preflight" || cmd == "eeprom"))
    o.request.expectedCobba = lower(normalizeCobba(o.cobba));
  if (cmd == "eeprom") {
    if (o.eepromAction == "view" || o.eepromAction == "diff" || o.eepromAction == "edit") {
      viewerCommand(o, obs, true);
      return {};
    }
    return eepromCommand(o, obs);
  }
  if (cmd == "image") {
    if (o.imageAction == "view" || o.imageAction == "diff" || o.imageAction == "edit") {
      viewerCommand(o, obs, false);
      return {};
    }
    imageCommand(o, obs);
    return {};
  }
  if (cmd == "knk") {
    knkCommand(o, obs);
    return {};
  }
  if (cmd == "provision") {
    provisionCommand(o, obs);
    return {};
  }
  if (cmd == "service") {
    const auto result = serviceCommand(o, obs);
    require(result.resetIssue.empty(), result.resetSummary());
    return {};
  }
  if (cmd == "store" || cmd == "board" || cmd == "library") {
    storeCommand(o, obs);
    return {};
  }
  if (cmd == "cobba") {
    cobbaCommand(o, obs);
    return {};
  }
  if (cmd == "help") {
    obs.say(help());
    return {};
  }
  if (cmd == "version") {
    obs.say(Version);
    return {};
  }
  if (cmd == "models") {
    for (const auto& m : models) obs.say(describe(m, o.detailed));
    return {};
  }
  if (cmd == "layout") {
    showLayout(o, obs);
    return {};
  }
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
    return {};
  }
  if (cmd == "ports") {
    auto v = ports();
    for (auto& name : v) obs.say(name);
    if (v.empty()) obs.say("No USB serial ports found");
    return {};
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
    return {};
  }
  if (cmd == "fiasco") {
    require(o.files.size() == 1, "Supply a FIASCO release file or folder");
    auto found = readFiascoFolder(o.files.front(), o.request.model, [&] { obs.checkpoint(); });
    for (auto& warning : found.warnings) obs.say("Skipped  " + warning);
    obs.say(quantity(found.components, "FIASCO component") + "  " +
            quantity(found.packages.size(), "compatible package"));
    require(!found.packages.empty(), "No compatible FIASCO packages in this folder");
    for (const auto& pkg : found.packages) obs.say(pkg.summary());
    return {};
  }
  if (cmd == "compare") {
    require(o.files.size() == 2, "Select exactly two files to compare");
    auto data = files(o);
    obs.say("A  " + hash(data[0]) + "\nB  " + hash(data[1]));
    identical(data[0], data[1]);
    obs.say("Byte-identical");
    return {};
  }
  if (cmd == "audit") {
    require(!o.source.empty(), "Select the verified backup directory");
    const bool boardRef = isBoardSnapshotReference(o.source);
    const auto folder = pairDir(o.source);
    Pair pair;
    if (boardRef) {
      bool verified = false;
      pair = resolveBoardSnapshotPair(o, o.source, true, verified);
    } else {
      require(fs::is_regular_file(folder / "pair.txt"),
              "Folder is not a verified backup pair (missing pair.txt): " + pathText(folder));
      pair = readPair(folder);
    }
    if (!o.files.empty()) {
      const auto& file = o.files.front();
      if (!boardRef)
        require(!fs::equivalent(file, folder / "A.fls") && !fs::equivalent(file, folder / "B.fls"),
                "Use a separate readback file");
      auditReadback(file, pair);
    }
    obs.say(std::string(pair.model->name) + "  " + pair.chip->name +
            (o.files.empty() ? "  A and B" : "  A, B and readback") +
            " match all page records\nSHA-256 " + hash(pair.data));
    return {};
  }
  if (cmd == "split") {
    fresh(o.output);
    require(o.files.size() == 1, "Select one full image");
    auto& m = selected(o);
    auto data = readFile(o.files[0], m.size());
    uint32_t boundary = o.target.start ? o.target.start : o.target.bounds.ppm;
    if (!boundary) boundary = ppmStart(m, data);
    split(m, data, o.output, boundary, o.target.bounds);
    obs.say("PPM " + hex(boundary) + "  Split into " + pathText(o.output));
    return {};
  }
  if (cmd == "assemble" || cmd == "join") {
    fresh(o.output);
    const auto& m = selected(o);
    auto parts = files(o);
    Bytes output;
    if (cmd == "assemble")
      output = assemble(m, parts);
    else {
      const auto& bounds = o.target.bounds;
      bounds.validate(m);
      const size_t first = bounds.first() != Base;
      const size_t tail = bounds.limit(m) != m.end();
      require(parts.size() == first + 2 + tail,
              "Select the split files in order (optional prefix, MCU, PPM, optional settings)");
      require(!first || parts.front().size() == bounds.first() - Base,
              "Prefix length differs from the selected MCU start");
      require(!bounds.ppm || parts[first].size() == bounds.ppm - bounds.first(),
              "MCU length differs from the selected PPM start");
      require(parts[first].size() + parts[first + 1].size() == bounds.limit(m) - bounds.first(),
              "MCU + PPM length differs from the selected program area");
      for (const auto& part : parts) append(output, part);
      checkSize(m, output);
    }
    saved(o.output, output, obs);
    return {};
  }
  if (cmd == "plan" && o.fast) {
    auto r = fastReview(o, obs);
    acknowledgeChecksums(r.checksumIssues, o, "plan");
    return {};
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
    return {};
  }
  auto& req = o.request;
  req.verifyFull = o.verify;
  req.recovery = o.recovery;
  req.arbitrary =
      o.target.custom || o.target.scope == Scope::Range || o.target.scope == Scope::Erase;
  if (cmd == "emu-flash" || cmd == "emu-run") {
    require(emulatorPort(req.port), "Select the emulator with --port emu:8210");
    auto link = connectEmulator(req.port);
    Session s(*link, req, obs);
    if (cmd == "emu-run") {
      s.resume();
      return {};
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
      auto result = writeFast(o, obs, s, r);
      if (o.verify) obs.say("Readback  " + pathText(file));
      if (!o.stay) s.resume();
      return result;
    }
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
    WriteRecord write;
    write.mode = "safe";
    write.prewriteSnapshot = storePrewriteData(o, m, r.source.data,
                                               r.verified ? "verified-pair" : "single-read",
                                               "emulator-before-write", obs);
    write.targetSha = s.restore(r.source, r.desired, o.target.scope, r.digest, false, 0, {},
                                o.target.bounds);
    write.verification = o.verify ? WriteVerification::Full : WriteVerification::LoaderCrc;
    auto result = finishFlash(o, obs, s, write, r.warning);
    if (o.verify) obs.say("Readback  " + pathText(file));
    if (!o.stay) s.resume();
    return result;
  }
  req.port = resolvePort(req.port);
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
    require(!emulatorPort(req.port) && usesRelay(req.power) && o.pulseMs >= 100 &&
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
  if (cmd == "status") return {};
  if (cmd == "pulse") {
    s.pulse(o.pulseMs);
    return {};
  }
  if (cmd == "id") {
    s.identify();
    s.finish();
    return {};
  }
  if (cmd == "backup") {
    auto settings = s.backup();
    auto capture = recordCapture(o, s.connectedCobba(), obs);
    capture.settings = settings;
    if (settings == SettingsReadback::Incomplete) capture.capturedBase.clear();
    return capture;
  }
  if (preflight) {
    s.restore(*preflight, preflight->data, Scope::Program, "", true);
    return {};
  }
  if (fastWriting) return writeFast(o, obs, s, *fastWriting);
  if (writing) {
    WriteRecord write;
    write.mode = "safe";
    auto recordLive = [&](View before, View applied) {
      const auto& model = *writing->source.model;
      // EEPROM-only writes retain the live program. A newer firmware or
      // settings revision may have changed which bytes will be overwritten.
      if (changesSettings(model, before, applied) && (!o.cobba.empty() || !o.imei.empty())) {
        const auto seed = readImageFlashSeed(model, applied, o.target.bounds.end);
        try {
          checkTargetIdentity(o, applied, seed, obs);
        } catch (const IdentityMismatch& e) {
          if (o.target.scope != Scope::Eeprom) throw;
          throw Error("The live firmware and selected EEPROM no longer match. No sectors "
                      "written. Make a new backup and review the EEPROM against that Base. " +
                      e.review.detail);
        }
      }
      const bool matches = std::equal(before.begin(), before.end(), writing->source.data.begin());
      write.prewriteSnapshot = storePrewriteData(
          o, *writing->source.model, before,
          matches && writing->verified ? "verified-pair" : "single-read",
          matches ? pathText(o.source) : "live-before-write", obs);
    };
    write.targetSha = s.restore(writing->source, writing->desired, o.target.scope, o.approval,
                                false, 0, recordLive, o.target.bounds);
    write.verification = o.verify ? WriteVerification::Full : WriteVerification::LoaderCrc;
    return finishFlash(o, obs, s, write, writing->warning);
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
    return {};
  }
  auto data = s.capture(req.start, req.end, false, cmd == "read" ? "Reading" : "Verifying",
                        cmd == "read" ? LCD_READ : LCD_VERIFY);
  s.finish();
  if (cmd == "read") {
    saved(o.output, data, obs);
    return recordCapture(o, s.connectedCobba(), obs);
  } else {
    identical(data, verify, req.start);
    obs.say("Phone matches " + range(req.start, req.end) + "  SHA-256 " + hash(data));
  }
  return {};
}
}  // namespace dct3
