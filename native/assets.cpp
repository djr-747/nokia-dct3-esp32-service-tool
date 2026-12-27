// Classify and import handset backups and library components.
#include "store.hpp"
#include "store_io.hpp"
#include "eeprom.hpp"
#include "imagecheck.hpp"
#include "knk.hpp"
#include "provision.hpp"
#include <algorithm>
#include <fstream>
#include <set>
#include <sstream>

namespace dct3 {
using store_io::writeJsonReplace;
namespace {
std::string modelName(const Model* m) { return m ? std::string(m->name) : std::string(); }
std::string modelProduct(const Model* m) { return m ? std::string(m->product) : std::string(); }

struct EepromPair {
  const Model* model = nullptr;
  std::string handset;
  Bytes data;
};
EepromPair readEepromPair(const Model* hint, const fs::path& dir) {
  auto manifest = readFile(dir / "pair.txt");
  std::istringstream in(std::string(manifest.begin(), manifest.end()));
  std::string version, modelNameText, digest, handset, extra;
  uint32_t count = 0;
  require(bool(in >> version >> modelNameText >> count >> digest >> handset) && !(in >> extra) &&
              version == "DCT3-I2C/1" && (handset == "unbound" ||
                                           (handset.size() == 64 && decode(handset).size() == 32)),
          "Invalid or mismatched EEPROM backup manifest");
  const auto& m = modelOf(modelNameText);
  require(m.board.i2c.kib, "EEPROM manifest names a board without external EEPROM");
  require(!hint || hint == &m, "EEPROM manifest model differs from --model");
  require(count == m.board.i2c.bytes(), "EEPROM manifest size differs from board profile");
  auto a = readFile(dir / "A.bin", count), b = readFile(dir / "B.bin", count);
  require(!fs::equivalent(dir / "A.bin", dir / "B.bin") && a == b && hash(a) == digest,
          "EEPROM backup has changed or lacks two independent reads");
  return {&m, handset, std::move(a)};
}
bool isPairDir(const fs::path& p) {
  return fs::is_directory(p) && fs::is_regular_file(p / "pair.txt");
}
bool containsStoreAMagic(View data) {
  static constexpr std::array<uint8_t, 6> prefix = {0xF0, 0xF0, 0xFF, 0xF8, 0x00, 0x01};
  static constexpr std::array<uint8_t, 6> magic = {'E', 'E', 'P', 'R', 'O', 'M'};
  if (data.size() < 0x26 + 0x120) return false;
  for (size_t i = 0; i + 0x26 + 0x120 <= data.size(); ++i)
    if (std::equal(prefix.begin(), prefix.end(), data.begin() + ptrdiff_t(i)) &&
        std::equal(magic.begin(), magic.end(), data.begin() + ptrdiff_t(i + 6)))
      return true;
  return false;
}
bool modelPathToken(std::string_view text, std::string_view token) {
  if (token.empty()) return false;
  for (size_t pos = 0; (pos = text.find(token, pos)) != std::string_view::npos; pos += token.size()) {
    bool left = pos == 0 || !std::isalnum(static_cast<unsigned char>(text[pos - 1]));
    bool right = pos + token.size() == text.size() ||
                 !std::isalnum(static_cast<unsigned char>(text[pos + token.size()]));
    if (left && right) return true;
  }
  return false;
}
const Model* inferModelFromFirmware(View data, const fs::path& path) {
  std::set<std::string> products;
  try {
    auto info = inspect(data);
    for (const auto& tag : info.tags)
      if (!tag.product.empty()) products.insert(lower(tag.product));
    for (const auto* m : info.matches)
      if (m && m->product) products.insert(lower(m->product));
  } catch (const Error&) {
  }
  if (products.empty()) {
    try {
      for (const auto& tag : markers(data))
        if (!tag.product.empty()) products.insert(lower(tag.product));
    } catch (const Error&) {
    }
  }
  if (products.empty()) return nullptr;
  const auto pathLower = lower(pathText(path));
  std::vector<const Model*> candidates;
  for (const auto& m : models) {
    if (!m.product || !products.contains(lower(m.product))) continue;
    candidates.push_back(&m);
  }
  if (candidates.empty()) return nullptr;
  for (const auto* m : candidates)
    if (modelPathToken(pathLower, lower(m->name))) return m;
  return candidates.front();
}
fs::path pairOwner(const fs::path& p) {
  if (p.filename() == "pair.txt" && fs::is_regular_file(p)) return p.parent_path();
  return p;
}
std::vector<SnapshotInput> readInputs(const fs::path& dir,
                                      const std::vector<std::pair<std::string, std::string>>& files) {
  std::vector<SnapshotInput> out;
  for (const auto& [role, name] : files) {
    auto p = dir / name;
    if (!fs::is_regular_file(p)) continue;
    out.push_back({role, name, readFile(p)});
  }
  return out;
}


void addIdentityIfPresent(Store& store, bool bound, const std::string& owner,
                          const BoardImportOptions& opt, const std::string& cobba,
                          BoardImportResult& result, const Observer* obs,
                          const std::set<std::string>& imageFields = {},
                          const std::string& imageSource = {}) {
  bool anyUser = !opt.imei.empty() || !opt.originalImei.empty() || !opt.msid.empty() ||
                 !opt.flashCrc.empty() || !opt.seccode.empty() || !opt.serial.empty() ||
                 !opt.simlock.empty();
  bool any = anyUser || !imageFields.empty();
  if (!any) {
    if (!bound || store.identities(cobba).empty() == false) return;
    if (cobba.empty()) return;
  }
  IdentityRecord r;
  r.cobba = cobba;
  r.imei = opt.imei;
  r.originalImei = opt.originalImei;
  r.msid = opt.msid;
  r.flashCrc = opt.flashCrc;
  r.seccode = opt.seccode;
  r.serial = opt.serial;
  r.simlock = opt.simlock;
  auto userSource = opt.source.empty() ? "user-asserted" : opt.source;
  r.source = userSource;
  r.status = (r.imei.empty() && r.originalImei.empty() && r.msid.empty() && r.flashCrc.empty() &&
              r.seccode.empty() && r.serial.empty() && r.simlock.empty()) ? "hardware-only" : "partial";
  auto& prov = r.provenance;
  for (const auto& [name, value] : std::vector<std::pair<const char*, std::string>>{
           {"imei", r.imei}, {"original_imei", r.originalImei}, {"cobba", r.cobba},
           {"msid", r.msid}, {"flash_crc", r.flashCrc}, {"seccode", r.seccode},
           {"serial", r.serial}, {"simlock", r.simlock}})
    if (!value.empty()) {
      if (imageFields.contains(name)) prov[name] = imageSource;
      else prov[name] = userSource;
    }
  result.identity = bound ? store.addIdentity(cobba, r) : store.addRecoveryIdentity(owner, r);
  if (obs && !result.identity.empty()) obs->say("Identity revision " + result.identity);
}
}  // namespace

BoardImportResult importBoardAsset(Store& store, const fs::path& input,
                                   const BoardImportOptions& options) {
  require(store.initialized(), "Initialize or select a store first with 'dct3 store init'");
  BoardImportResult result;
  const auto path = pairOwner(input);
  SnapshotRecord snap;
  std::vector<SnapshotInput> inputs;
  std::string cobba = options.cobba.empty() ? std::string() : normalizeCobba(options.cobba);
  const std::string source = pathText(fs::absolute(input));
  snap.source = source;
  std::string modelNameText, productText, chipText, asicText;
  Json detected = Json::makeObject();
  EepromIdentity decodedEeprom;
  Rom6IdentityView decodedNor;
  if (fs::is_directory(path) && isPairDir(path)) {
    auto manifest = readFile(path / "pair.txt");
    std::string text(manifest.begin(), manifest.end());
    if (text.starts_with("DCT3-I2C/1")) {
      auto pair = readEepromPair(options.model, path);
      require(!options.eeprom || options.model == nullptr || options.model == pair.model,
              "EEPROM manifest model differs from --model");
      if (pair.handset != "unbound" && !cobba.empty()) {
        auto serial = decode(cobba);
        require(hash(View(serial.data(), serial.size())) == pair.handset,
                "EEPROM backup belongs to a different COBBA");
      }
      if (pair.handset == "unbound") {
        require(cobba.empty(), "An unbound internal-RAM EEPROM backup cannot bind to a COBBA");
      }
      modelNameText = pair.model->name;
      productText = pair.model->product;
      snap.kind = "eeprom-pair";
      snap.trust = "verified-pair";
      snap.handset = pair.handset;
      snap.model = modelNameText;
      snap.audit = "verified";
      auto checked = checkEeprom(*pair.model, pair.data);
      decodedEeprom = decodeEepromIdentity(*pair.model, pair.data);
      detected["size"] = int64_t(pair.data.size());
      detected["eeprom_records"] = int64_t(checked.records.size());
      detected["eeprom_changes"] = int64_t(checked.changes);
      detected["eeprom_checksums_ok"] = checked.changes == 0;
      inputs = readInputs(path, {{"A", "A.bin"}, {"B", "B.bin"}, {"manifest", "pair.txt"}});
    } else {
      auto pair = readPair(path);
      if (options.model)
        require(options.model == pair.model, "Backup pair model differs from --model");
      modelNameText = pair.model->name;
      productText = pair.model->product;
      chipText = hex(pair.chip->id, 8);
      asicText = hex(pair.asic, 2);
      snap.kind = pair.emulated ? "nor-pair-emulator" : "nor-pair";
      snap.trust = "verified-pair";
      snap.setProfile(*pair.model);
      snap.chip = chipText;
      snap.asic = asicText;
      snap.emulated = pair.emulated;
      snap.audit = "verified";
      snap.settings = pair.settings;
      // A pair can faithfully capture an interrupted Store A rotation.
      // Preserve it for recovery without learning an identity from it.
      if (snap.settings == SettingsReadback::Incomplete)
        detected["settings_incomplete"] = true;
      else
        decodedNor = inspectRom6Identity(*pair.model, pair.data);
      detected["size"] = int64_t(pair.data.size());
      detected["emulated"] = pair.emulated;
      if (decodedNor.valid()) {
        detected["donor_imei"] = decodedNor.imei;
        detected["donor_original_imei"] = decodedNor.originalImei;
        detected["donor_security_code"] = decodedNor.seccode;
      }
      inputs = readInputs(path, {{"A", "A.fls"}, {"B", "B.fls"}, {"manifest", "pair.txt"},
                                 {"auditA", "A.audit"}, {"auditB", "B.audit"}});
    }
  } else if (fs::is_directory(path)) {
    throw Error("Directory is not a recognised backup pair (missing pair.txt)");
  } else {
    require(fs::is_regular_file(path), "Input is not a file or backup directory");
    auto data = readFile(path);
    const Model* m = options.model;
    if (options.eeprom) {
      require(m && m->board.i2c.kib, "Select --model with external EEPROM for an EEPROM image");
      require(data.size() == m->board.i2c.bytes(),
              "EEPROM image size does not match the selected board");
      auto checked = checkEeprom(*m, data);
      decodedEeprom = decodeEepromIdentity(*m, data);
      modelNameText = m->name;
      productText = m->product;
      snap.kind = "eeprom-read";
      snap.trust = "single-read";
      snap.model = modelNameText;
      snap.audit = checked.changes == 0 ? "checksums-ok" : "checksum-mismatch";
      detected["size"] = int64_t(data.size());
      detected["eeprom_records"] = int64_t(checked.records.size());
      detected["eeprom_changes"] = int64_t(checked.changes);
      inputs.push_back({"source", path.filename().string(), std::move(data)});
    } else {
      require(m, "Select --model for a single NOR image");
      require(data.size() == m->size(), "NOR image size does not match the selected board");
      modelNameText = m->name;
      productText = m->product;
      snap.kind = "nor-read";
      snap.trust = "single-read";
      snap.setProfile(*m);
      snap.audit = "not-run";
      try {
        auto report = analyzeImage(*m, data);
        auto issues = imageChecksumMismatches(report);
        detected["size"] = int64_t(data.size());
        detected["checksums_ok"] = issues.empty();
        detected["faid_check_killed"] = report.faidCheckKilled;
        detected["mcu_checksum_killed"] = report.mcuChecksumKilled;
        snap.audit = issues.empty() ? "checksums-ok" : "checksum-mismatch";
        if (!report.eepromBlocks.empty()) {
          const auto& block = report.eepromBlocks.front();
          detected["security_code"] = block.securityCodeText;
        }
      } catch (const Error&) {
        detected["size"] = int64_t(data.size());
        detected["checksums_ok"] = false;
        detected["note"] = "image is not recognised as a stock in-flash layout";
      }
      decodedNor = inspectRom6Identity(*m, data);
      if (decodedNor.valid()) {
        detected["donor_imei"] = decodedNor.imei;
        detected["donor_original_imei"] = decodedNor.originalImei;
        detected["donor_security_code"] = decodedNor.seccode;
      }
      inputs.push_back({"source", path.filename().string(), std::move(data)});
    }
  }
  require(!inputs.empty(), "Input contains no readable assets");
  auto effective = options;
  std::set<std::string> imageFields;
  std::string imageSource;
  const bool userIdentity = !options.imei.empty() || !options.originalImei.empty() ||
                            !options.seccode.empty() || !options.serial.empty() ||
                            !options.msid.empty() || !options.flashCrc.empty() || !options.simlock.empty();
  const auto known = !cobba.empty() && store.boardExists(cobba)
                         ? store.boardIdentity(cobba) : IdentityRecord{};
  const auto applyImageIdentity = [&](const std::string& imei, const std::string& original,
                                      const std::string& seccode, const char* source) {
    // A backup is evidence of what is on the phone. Automatically adding
    // a conflicting donor revision would authorize its later restoration.
    if (!validIdentityImei(imei)) return;
    if ((!known.imei.empty() && known.imei != imei) ||
        (!options.imei.empty() && options.imei != imei) ||
        (!known.originalImei.empty() && validIdentityImei(original) &&
         known.originalImei != original)) {
      detected["identity_conflict"] = true;
      return;
    }
    if (!known.imei.empty() && !userIdentity) return;
    if (effective.imei.empty()) {
      effective.imei = imei;
      imageFields.insert("imei");
      imageSource = source;
    }
    if (validIdentityImei(original) && effective.originalImei.empty()) {
      effective.originalImei = original;
      imageFields.insert("original_imei");
      imageSource = source;
    }
    if (validIdentitySeccode(seccode) && effective.seccode.empty()) {
      effective.seccode = seccode;
      imageFields.insert("seccode");
      imageSource = source;
    }
  };
  if (decodedEeprom.valid()) {
    applyImageIdentity(decodedEeprom.imei, decodedEeprom.originalImei, decodedEeprom.seccode,
                       "eeprom-image");
    detected["image_imei"] = decodedEeprom.imei;
    detected["image_original_imei"] = decodedEeprom.originalImei;
    detected["image_security_code"] = decodedEeprom.seccode;
  }
  if (decodedNor.valid()) {
    applyImageIdentity(decodedNor.imei, decodedNor.originalImei, decodedNor.seccode,
                       "nor-image");
    detected["image_imei"] = decodedNor.imei;
    detected["image_original_imei"] = decodedNor.originalImei;
    detected["image_security_code"] = decodedNor.seccode;
  }
  if (!userIdentity && !imageFields.empty()) effective.source = imageSource;
  if (cobba.empty() && snap.trust == "single-read") {
    snap.notes = "untrusted-before recovery evidence; original kind " + snap.kind;
    snap.kind = "untrusted-before";
  }
  snap.model = modelNameText.empty() ? modelName(options.model) : modelNameText;
  if (productText.empty()) productText = modelProduct(options.model);
  if (chipText.empty() && options.model) chipText = "";
  snap.chip = chipText;
  snap.asic = asicText;

  if (!cobba.empty()) {
    result.bound = true;
    result.board = cobba;
    result.owner = cobba;
    auto profile = store.ensureBoard(cobba, modelNameText, productText,
                                     options.source.empty() ? "user-asserted" : options.source);
    if (!options.label.empty()) {
      if (!profile.contains("labels") || !profile["labels"].isArray())
        profile["labels"] = Json::makeArray();
      auto& labels = profile["labels"];
      bool present = false;
      for (const auto& l : labels.array())
        if (l.isString() && l.asString() == options.label) present = true;
      if (!present) labels.push(options.label);
      store.saveBoard(cobba, profile);
    }
    result.snapshot = store.addBoardSnapshot(cobba, snap, inputs);
    addIdentityIfPresent(store, true, cobba, effective, cobba, result, nullptr, imageFields,
                         imageSource);
    Json event = Json::makeObject();
    event["type"] = "import";
    event["snapshot"] = result.snapshot;
    if (detected.contains("identity_conflict")) event["identity_conflict"] = true;
    event["kind"] = snap.kind;
    event["trust"] = snap.trust;
    event["source"] = source;
    store.addBoardEvent(cobba, std::move(event));
  } else {
    result.bound = false;
    std::string notes = options.notes;
    if (options.sramFailed)
      notes += (notes.empty() ? "" : "; ") + std::string("SRAM/HPI failed: COBBA unavailable");
    result.recovery = store.createRecovery(snap.model, productText, snap.chip, snap.asic, notes);
    if (options.sramFailed) {
      auto r = store.recovery(result.recovery);
      if (!r.contains("hardware") || !r["hardware"].isObject()) r["hardware"] = Json::makeObject();
      r["hardware"]["sram_hpi_status"] = "failed";
      r["updated"] = now();
      writeJsonReplace(store.root / "recovery" / result.recovery / "recovery.json", r);
    }
    result.owner = result.recovery;
    result.snapshot = store.addRecoverySnapshot(result.recovery, snap, inputs);
    addIdentityIfPresent(store, false, result.recovery, effective, "", result, nullptr,
                         imageFields, imageSource);
  }
  result.kind = snap.kind;
  result.trust = snap.trust;
  result.detected = std::move(detected);
  return result;
}

HandsetProfileResult ensureHandsetProfile(Store& store, const BoardImportOptions& options) {
  require(store.initialized(), "Initialize or select a store first with 'dct3 store init'");
  require(options.model, "Select the handset model for this profile");
  require(!options.cobba.empty(), "COBBA is required to create a board profile without a backup");
  auto cobba = normalizeCobba(options.cobba);
  auto source = options.source.empty() ? std::string("user-asserted") : options.source;
  HandsetProfileResult result;
  result.created = !store.boardExists(cobba);
  auto profile = store.ensureBoard(cobba, options.model->name, options.model->product, source);
  if (!options.label.empty()) {
    if (!profile.contains("labels") || !profile["labels"].isArray())
      profile["labels"] = Json::makeArray();
    bool present = false;
    for (const auto& l : profile["labels"].array())
      if (l.isString() && l.asString() == options.label) present = true;
    if (!present) profile["labels"].push(options.label);
    store.saveBoard(cobba, profile);
  }
  IdentityRecord rec;
  rec.cobba = cobba;
  rec.label = options.label;
  rec.imei = options.imei;
  rec.originalImei = options.originalImei;
  rec.msid = options.msid;
  rec.flashCrc = options.flashCrc;
  rec.seccode = options.seccode;
  rec.serial = options.serial;
  rec.simlock = options.simlock;
  rec.source = source;
  bool hasIdentity = !rec.imei.empty() || !rec.originalImei.empty() || !rec.msid.empty() ||
                     !rec.flashCrc.empty() || !rec.seccode.empty() || !rec.serial.empty() ||
                     !rec.simlock.empty();
  rec.status = hasIdentity ? "partial" : "hardware-only";
  for (const auto& [name, value] : std::vector<std::pair<const char*, std::string>>{
           {"imei", rec.imei}, {"original_imei", rec.originalImei}, {"cobba", rec.cobba},
           {"msid", rec.msid}, {"flash_crc", rec.flashCrc}, {"seccode", rec.seccode},
           {"serial", rec.serial}, {"simlock", rec.simlock}})
    if (!value.empty()) rec.provenance[name] = source;
  if (hasIdentity || store.identities(cobba).empty())
    result.identity = store.addIdentity(cobba, rec);
  else if (!rec.label.empty() || !source.empty()) {
    // Preserve a workspace identity revision even when only COBBA/label changed.
    rec.status = "hardware-only";
    if (rec.provenance.find("cobba") == rec.provenance.end())
      rec.provenance["cobba"] = source;
    result.identity = store.addIdentity(cobba, rec);
  }
  Json event = Json::makeObject();
  event["type"] = result.created ? "profile-create" : "profile-update";
  event["cobba"] = cobba;
  event["model"] = std::string(options.model->name);
  event["product"] = std::string(options.model->product);
  event["source"] = source;
  if (!result.identity.empty()) event["identity_revision"] = result.identity;
  if (!options.label.empty()) event["label"] = options.label;
  store.addBoardEvent(cobba, event);
  result.owner = cobba;
  return result;
}

// Cache a small, display-only index. Programming always rechecks the actual
// 0B records, even for imported profile bundles that contain an index.
void appendFiascoMetadata(Json& parts, const Model* model, const std::string& name, View data) {
  try {
    for (const auto& c : inspectFiascoFile(model, name, data)) {
      Json part = Json::makeObject();
      part["source"] = c.source;
      part["role"] = c.role();
      part["product"] = c.product;
      part["version"] = c.version;
      part["address"] = hex(c.address);
      parts.push(std::move(part));
    }
  } catch (const Error& e) {
    Json unknown = Json::makeObject();
    unknown["source"] = name;
    unknown["role"] = "Unknown";
    unknown["warning"] = e.what();
    parts.push(std::move(unknown));
  }
}

LibraryImportResult importLibraryAsset(Store& store, const fs::path& path,
                                       const LibraryImportOptions& options) {
  require(store.initialized(), "Initialize or select a store first with 'dct3 store init'");
  require(options.kind == "auto" || options.kind == "firmware" || options.kind == "eeprom" ||
              options.kind == "backup",
          "Library kind must be auto, firmware, eeprom or backup");
  LibraryImportResult result;
  Json recipe = Json::makeObject();
  std::vector<SnapshotInput> inputs;
  std::string format, summary;
  Json detected = Json::makeObject();
  std::string type = options.kind == "auto" ? "firmware" : options.kind;
  const Model* effectiveModel = options.model;

  if (fs::is_directory(path)) {
    if (fs::is_regular_file(path / "pair.txt")) {
      auto manifest = readFile(path / "pair.txt");
      std::string manifestText(manifest.begin(), manifest.end());
      if (manifestText.starts_with("DCT3-I2C/1")) {
        auto pair = readEepromPair(options.model, path);
        effectiveModel = pair.model;
        type = "eeprom";
        format = "external-eeprom-pair";
        recipe["name"] = options.name.empty() ? path.filename().string() : options.name;
        recipe["model"] = modelName(pair.model);
        auto checked = checkEeprom(*pair.model, pair.data);
        detected["size"] = int64_t(pair.data.size());
        detected["eeprom_records"] = int64_t(checked.records.size());
        detected["eeprom_changes"] = int64_t(checked.changes);
        detected["checksums_ok"] = checked.changes == 0;
        detected["handset_digest"] = pair.handset;
        auto view = decodeEepromIdentity(*pair.model, pair.data);
        if (view.valid()) {
          detected["donor_imei"] = view.imei;
          detected["donor_original_imei"] = view.originalImei;
          detected["donor_security_code"] = view.seccode;
        }
        summary = "External EEPROM pair  " + std::string(pair.model->name) + "  " +
                  std::to_string(pair.data.size()) + " bytes  " +
                  (checked.changes == 0 ? "checksums OK" : "checksum mismatch");
        inputs.push_back({"source", "A.bin", pair.data});
        inputs.push_back({"manifest", "pair.txt", manifest});
      } else {
        auto pair = readPair(path);
        effectiveModel = pair.model;
        format = "nor-pair";
        type = options.kind == "auto" ? "firmware" : type;
        recipe["name"] = options.name.empty() ? path.filename().string() : options.name;
        recipe["model"] = modelName(pair.model);
        detected["size"] = int64_t(pair.data.size());
        detected["emulated"] = pair.emulated;
        try {
          auto report = analyzeImage(*pair.model, pair.data);
          auto issues = imageChecksumMismatches(report);
          detected["checksums_ok"] = issues.empty();
          detected["faid_check_killed"] = report.faidCheckKilled;
          detected["mcu_checksum_killed"] = report.mcuChecksumKilled;
          auto view = inspectRom6Identity(*pair.model, pair.data);
          if (view.valid()) {
            detected["donor_imei"] = view.imei;
            detected["donor_original_imei"] = view.originalImei;
            detected["donor_security_code"] = view.seccode;
          }
          summary = "NOR backup pair  " + std::string(pair.model->name) + "  " +
                    std::to_string(pair.data.size()) + " bytes  " +
                    (issues.empty() ? "checksums OK" : "checksum mismatch");
        } catch (const Error& e) {
          detected["checksums_ok"] = false;
          detected["note"] = e.what();
          summary = "NOR backup pair  " + std::string(pair.model->name) + "  " +
                    std::to_string(pair.data.size()) + " bytes";
        }
        inputs.push_back({"source", "A.fls", pair.data});
        inputs.push_back({"manifest", "pair.txt", manifest});
      }
    } else {
      fs::path pkg = path;
      FiascoFolder found;
      try {
        found = readFiascoFolder(pkg, options.model);
      } catch (const Error&) {
        found = {};
      }
      std::vector<fs::path> selected;
      if (!options.files.empty()) {
        for (const auto& file : options.files) {
          require(fs::is_regular_file(file), "Selected component is not a file: " +
                                                  pathText(file));
          selected.push_back(file);
        }
      } else {
        for (const auto& e : fs::directory_iterator(pkg))
          if (e.is_regular_file()) selected.push_back(e.path());
      }
      std::sort(selected.begin(), selected.end());
      unsigned files = 0;
      for (const auto& file : selected) {
        auto data = readFile(file);
        inputs.push_back({"source", file.filename().string(), std::move(data)});
        ++files;
      }
      require(files > 0, "Library directory has no files");
      format = found.packages.empty() ? "files" : "fiasco-folder";
      if (!found.packages.empty()) {
        Json packs = Json::makeArray();
        for (const auto& p : found.packages) packs.push(p.summary());
        detected["packages"] = std::move(packs);
        if (!effectiveModel) {
          const auto product = lower(found.packages.front().product);
          const auto pathLower = lower(pathText(pkg));
          for (const auto& m : models)
            if (m.product && lower(m.product) == product) {
              effectiveModel = &m;
              if (modelPathToken(pathLower, lower(m.name))) break;
            }
        }
        summary = quantity(found.packages.size(), "FIASCO package") + "  " +
                  quantity(found.components, "component");
      } else {
        summary = quantity(files, "source file");
      }
      recipe["name"] = options.name.empty() ? path.filename().string() : options.name;
    }
  } else {
    auto data = readFile(path);
    std::string name = options.name.empty() ? path.filename().string() : options.name;
    std::string payload = path.filename().string();
    const std::string pathLower = lower(pathText(path));
    if (hasKnkHeader(data)) {
      auto knk = parseKnk(data);
      format = "knk";
      type = options.kind == "auto" ? "firmware" : type;
      detected["knk_start"] = hex(knk.start);
      detected["knk_kind"] = knkKindName(knk.kind);
      detected["payload_size"] = int64_t(knk.data.size());
      detected["payload_sha256"] = hash(knk.data);
      summary = "KNK " + knkKindName(knk.kind) + " at " + hex(knk.start) + "  " +
                std::to_string(knk.data.size()) + " payload bytes";
      inputs.push_back({"source", path.filename().string(), std::move(data)});
    } else if (options.kind != "eeprom" && !data.empty() && data[0] == 0x0B) {
      try {
        auto packs = embeddedPacks(data, path);
        format = "fiasco";
        Json list = Json::makeArray();
        for (const auto& p : packs) list.push(p.summary());
        detected["packages"] = std::move(list);
        if (!effectiveModel && !packs.empty()) {
          const auto product = lower(packs.front().product);
          for (const auto& m : models)
            if (m.product && lower(m.product) == product) {
              effectiveModel = &m;
              break;
            }
        }
        summary = quantity(packs.size(), "FIASCO language pack");
        inputs.push_back({"source", path.filename().string(), std::move(data)});
      } catch (const Error&) {
        format = "flat";
        summary = "Flat image  " + std::to_string(data.size()) + " bytes";
        auto info = inspect(data, true);
        detected["inspect"] = info.summary();
        inputs.push_back({"source", path.filename().string(), std::move(data)});
      }
    } else if (options.model && options.model->settings &&
               data.size() != options.model->size() &&
               data.size() <= size_t(options.model->end() - options.model->settings) &&
               (containsStoreAMagic(data) ||
                pathLower.find("nvram") != std::string::npos ||
                pathLower.find("eeprom") != std::string::npos ||
                pathLower.find("settings") != std::string::npos || data.size() == 0x10000)) {
      format = "in-flash-nvram";
      type = "eeprom";
      detected["size"] = int64_t(data.size());
      detected["store_a_frame"] = containsStoreAMagic(data);
      detected["settings_partition_size"] =
          int64_t(options.model->end() - options.model->settings);
      detected["nokia_model"] = std::string(options.model->name);
      summary = "In-flash NVRAM/EEPROM  " + std::string(options.model->name) + "  " +
                std::to_string(data.size()) + " bytes" +
                (containsStoreAMagic(data) ? "  Store-A frame" : "");
      inputs.push_back({"source", path.filename().string(), std::move(data)});
    } else if ((options.model && options.model->board.i2c.kib &&
                data.size() == options.model->board.i2c.bytes()) ||
               (options.kind == "eeprom" && !options.model)) {
      require(options.model && options.model->board.i2c.kib,
              "Select --model with external EEPROM for an EEPROM image");
      require(data.size() == options.model->board.i2c.bytes(),
              "EEPROM image size differs from the selected model");
      format = "external-eeprom";
      type = "eeprom";
      auto checked = checkEeprom(*options.model, data);
      detected["size"] = int64_t(data.size());
      detected["eeprom_records"] = int64_t(checked.records.size());
      detected["eeprom_changes"] = int64_t(checked.changes);
      detected["checksums_ok"] = checked.changes == 0;
      auto view = decodeEepromIdentity(*options.model, data);
      if (view.valid()) {
        detected["donor_imei"] = view.imei;
        detected["donor_original_imei"] = view.originalImei;
        detected["donor_security_code"] = view.seccode;
      }
      summary = "External EEPROM  " + std::to_string(data.size()) + " bytes  " +
                (checked.changes == 0 ? "checksums OK" : "checksum mismatch");
      inputs.push_back({"source", path.filename().string(), std::move(data)});
    } else if (options.kind == "eeprom") {
      require(options.model && options.model->board.i2c.kib,
              "Select --model with external EEPROM for an EEPROM image");
      throw Error("EEPROM image size differs from the selected model");
    } else if (options.model && data.size() == options.model->size()) {
      format = "flat-nor";
      effectiveModel = options.model;
      type = options.kind == "auto" ? "firmware" : type;
      try {
        auto report = analyzeImage(*options.model, data);
        auto issues = imageChecksumMismatches(report);
        detected["size"] = int64_t(data.size());
        detected["checksums_ok"] = issues.empty();
        detected["faid_check_killed"] = report.faidCheckKilled;
        detected["mcu_checksum_killed"] = report.mcuChecksumKilled;
        std::vector<std::string> texts;
        for (const auto& issue : issues) texts.push_back(issue);
        if (!texts.empty()) {
          Json arr = Json::makeArray();
          for (const auto& x : texts) arr.push(x);
          detected["checksum_issues"] = std::move(arr);
        }
        if (!report.eepromBlocks.empty())
          detected["security_code"] = report.eepromBlocks.front().securityCodeText;
        auto view = inspectRom6Identity(*options.model, data);
        if (view.valid()) {
          detected["donor_imei"] = view.imei;
          detected["donor_original_imei"] = view.originalImei;
          detected["donor_security_code"] = view.seccode;
        }
        summary = "Flat NOR " + std::string(options.model->name) + "  " +
                  std::to_string(data.size()) + " bytes  " +
                  (issues.empty() ? "checksums OK" : "checksum mismatch");
      } catch (const Error& e) {
        detected["size"] = int64_t(data.size());
        detected["checksums_ok"] = false;
        detected["note"] = e.what();
        summary = "Flat image  " + std::to_string(data.size()) + " bytes  (unrecognised layout)";
      }
      inputs.push_back({"source", path.filename().string(), std::move(data)});
    } else {
      format = "flat";
      auto info = inspect(data, true);
      summary = info.summary();
      detected["size"] = int64_t(data.size());
      if (!info.tags.empty()) {
        Json tags = Json::makeArray();
        for (const auto& t : info.tags)
          tags.push(t.product + " " + t.version + (t.pack.empty() ? "" : " " + t.pack));
        detected["tags"] = std::move(tags);
      }
      inputs.push_back({"source", path.filename().string(), std::move(data)});
    }
    recipe["name"] = name;
  }

  // Deduplicate an identical imported source under the same type and name.
  std::string primary;
  for (const auto& in : inputs) {
    if (primary.empty()) primary = hash(in.data);
  }
  for (const auto& existing : store.recipes()) {
    if (existing["type"].stringOr() != type) continue;
    if (existing["name"].stringOr() != recipe["name"].stringOr()) continue;
    if (!existing.contains("files") || !existing["files"].isArray()) continue;
    auto ef = existing["files"].array();
    if (ef.size() != inputs.size()) continue;
    bool same = true;
    for (size_t i = 0; i < inputs.size(); ++i)
      if (ef[i]["sha256"].stringOr() != hash(inputs[i].data)) same = false;
    if (same) {
      result.id = existing["id"].asString();
      result.type = existing["type"].asString();
      result.format = existing["format"].stringOr();
      result.summary = existing["summary"].stringOr();
      result.model = existing["model"].stringOr();
      result.existing = true;
      result.detected = existing.contains("detected") ? existing["detected"] : Json::makeObject();
      return result;
    }
  }
  if (format == "fiasco" || format == "fiasco-folder" || format == "files") {
    auto parts = Json::makeArray();
    for (const auto& in : inputs) appendFiascoMetadata(parts, effectiveModel, in.name, in.data);
    const auto known = std::count_if(parts.array().begin(), parts.array().end(), [](const Json& part) {
      return part["role"].stringOr() != "Unknown";
    });
    if (known && format == "files") format = "fiasco-folder";
    if (format == "fiasco" || format == "fiasco-folder") {
      summary = quantity(known, "FIASCO component") + " in " + quantity(inputs.size(), "source file");
      detected["components"] = std::move(parts);
    }
  }
  recipe["name"] = recipe["name"].stringOr();
  recipe["model"] = modelName(effectiveModel);
  recipe["format"] = format;
  recipe["summary"] = summary;
  recipe["sha256"] = primary;
  recipe["tags"] = Json::makeArray();
  if (!options.tag.empty()) recipe["tags"].push(options.tag);
  recipe["notes"] = options.notes;
  recipe["detected"] = detected;
  result.id = store.addRecipe(type, recipe, inputs);
  result.type = type;
  result.format = format;
  result.model = recipe["model"].stringOr();
  result.summary = summary;
  result.detected = std::move(detected);
  return result;
}

namespace {
bool pathToken(std::string_view text, std::string_view token) {
  if (token.empty()) return false;
  for (size_t pos = 0; (pos = text.find(token, pos)) != std::string_view::npos; pos += token.size()) {
    bool left = pos == 0 || !std::isalnum(static_cast<unsigned char>(text[pos - 1]));
    bool right = pos + token.size() == text.size() ||
                 !std::isalnum(static_cast<unsigned char>(text[pos + token.size()]));
    if (left && right) return true;
  }
  return false;
}
std::string relativeBundlePath(const fs::path& root, const fs::path& p) {
  if (p == root) return pathText(root.filename().empty() ? root : root.filename());
  auto rel = fs::relative(p, root);
  auto text = pathText(rel);
  std::replace(text.begin(), text.end(), '\\', '/');
  return text.empty() || text == "." ? pathText(p.filename()) : text;
}
bool pathUnder(const fs::path& p, const std::vector<fs::path>& dirs) {
  for (const auto& d : dirs) {
    auto rel = p.lexically_relative(d);
    if (!rel.empty() && *rel.begin() != "..") return true;
  }
  return false;
}
bool looksFiascoComponent(const fs::path& path) {
  const auto ext = lower(pathText(path.extension()));
  if (ext == ".fiasco" || ext == ".pkg") return true;
  std::ifstream in(path, std::ios::binary);
  return in.good() && in.peek() == 0x0B;
}
bool looksWintesla(const fs::path& path) {
  const auto text = lower(pathText(path));
  return text.find("wintesla") != std::string::npos ||
         lower(pathText(path.extension())) == ".tia" ||
         lower(pathText(path.extension())) == ".wsl";
}
bool importableExtension(const fs::path& path) {
  const auto ext = lower(pathText(path.extension()));
  return ext == ".fls" || ext == ".bin" || ext == ".knk" || ext == ".fiasco" ||
         ext == ".pkg" || ext == ".fps" || ext == ".out" || ext == ".nhm" ||
         ext == ".wsl" || ext == ".tia";
}
std::vector<const Model*> inferTextModels(const std::string& rel) {
  auto collect = [&](const std::string& text) {
    std::vector<const Model*> byName, byProduct;
    for (const auto& m : models) {
      if (pathToken(text, lower(m.name))) byName.push_back(&m);
      else if (pathToken(text, lower(m.product ? m.product : ""))) byProduct.push_back(&m);
    }
    return byName.empty() ? byProduct : byName;
  };
  auto dir = rel;
  auto slash = dir.rfind('/');
  if (slash != std::string::npos) {
    dir = lower(dir.substr(0, slash));
    auto byDir = collect(dir);
    if (!byDir.empty()) return byDir;
  }
  return collect(lower(rel));
}
std::vector<const Model*> inferPathModels(const fs::path& root, const fs::path& p) {
  return inferTextModels(relativeBundlePath(root, p));
}
const Model* selectBundleModel(const fs::path& root, const fs::path& p, View data,
                               bool eeprom, bool nvram, const Model* hint) {
  auto all = std::vector<const Model*>{};
  if (eeprom) {
    for (const auto& m : models)
      if (m.board.i2c.kib && data.size() == m.board.i2c.bytes()) all.push_back(&m);
  } else if (nvram) {
    for (const auto& m : models)
      if (m.settings && data.size() < m.size() &&
          data.size() <= size_t(m.end() - m.settings) &&
          (containsStoreAMagic(data) || data.size() == 0x10000))
        all.push_back(&m);
  } else {
    for (const auto& m : models)
      if (data.size() == m.size()) all.push_back(&m);
  }
  auto hints = inferPathModels(root, p);
  auto prefer = [&](const std::vector<const Model*>& candidates,
                    const std::vector<const Model*>& prefs) {
    std::vector<const Model*> filtered;
    for (const auto* m : candidates)
      if (std::find(prefs.begin(), prefs.end(), m) != prefs.end()) filtered.push_back(m);
    return filtered;
  };
  if (!hints.empty()) {
    auto filtered = prefer(all, hints);
    if (filtered.size() == 1) return filtered.front();
    if (!filtered.empty()) all = filtered;
  }
  if (all.size() <= 1) return all.empty() ? nullptr : all.front();
  // Prefer the firmware's own product tags over a stale UI-selected profile.
  if (!eeprom && !nvram) {
    if (auto* inferred = inferModelFromFirmware(data, p))
      if (std::find(all.begin(), all.end(), inferred) != all.end()) return inferred;
  }
  if (hint && std::find(all.begin(), all.end(), hint) != all.end()) return hint;
  // Disambiguate by checksums / recognized image structure.
  std::vector<const Model*> good;
  for (const auto* m : all) {
    try {
      if (eeprom) {
        auto checked = checkEeprom(*m, data);
        if (checked.changes == 0) good.push_back(m);
      } else if (nvram) {
        if (containsStoreAMagic(data)) good.push_back(m);
      } else {
        auto report = analyzeImage(*m, data);
        if (imageChecksumMismatches(report).empty()) good.push_back(m);
      }
    } catch (const Error&) {
    }
  }
  if (good.size() == 1) return good.front();
  return nullptr;
}
}  // namespace

int repairLibraryModels(Store& store) {
  require(store.initialized(), "No store at " + pathText(store.root));
  int changed = 0;
  for (const auto& recipe : store.recipes()) {
    auto type = recipe["type"].stringOr();
    auto id = recipe["id"].stringOr();
    if ((type != "firmware" && type != "eeprom" && type != "backup") || id.empty()) continue;
    std::string name = recipe["name"].stringOr();
    const Model* proposed = nullptr;
    auto hints = inferTextModels(name);
    if (hints.size() == 1) proposed = hints.front();
    if (!proposed && recipe.contains("files") && recipe["files"].isArray() &&
        !recipe["files"].array().empty()) {
      auto sha = recipe["files"].array().front()["sha256"].stringOr();
      if (!sha.empty() && store.hasBlob(sha)) {
        auto data = store.readBlob(sha);
        if (data.size() <= 16 * MiB)
          proposed = inferModelFromFirmware(View(data), fromText(name));
      }
    }
    auto current = recipe["model"].stringOr();
    if (!proposed) {
      const auto summary = recipe["summary"].stringOr();
      if (!current.empty() && inferTextModels(name).empty() &&
          (summary.find("model unresolved") != std::string::npos ||
           summary.find("unrecognised layout") != std::string::npos)) {
        Json updated = recipe;
        updated["model"] = "";
        writeJsonReplace(store.root / "library" / type / id / "recipe.json", updated);
        ++changed;
      }
      continue;
    }
    if (current == proposed->name) continue;
    Json updated = recipe;
    updated["model"] = std::string(proposed->name);
    writeJsonReplace(store.root / "library" / type / id / "recipe.json", updated);
    ++changed;
  }
  return changed;
}

BundleTreeResult importBundleTree(Store& store, const fs::path& input, const Model* modelHint,
                                  const std::function<void(std::string_view, uint32_t,
                                                           uint32_t)>& progress) {
  require(store.initialized(), "No store at " + pathText(store.root));
  require(fs::is_regular_file(input) || fs::is_directory(input),
          "Supply a bundle file or component folder");
  repairLibraryModels(store);
  BundleTreeResult result;
  auto reportProgress = [&](std::string_view message, size_t done, size_t total) {
    if (progress && total)
      progress(message, uint32_t(std::min(done, total)), uint32_t(total));
  };
  auto addProfile = [&](const fs::path& path, const std::string& rel) {
    BundleTreeComponent comp;
    comp.path = rel;
    comp.classification = "profile-bundle";
    comp.type = "profile";
    comp.format = "dct3profile";
    try {
      auto imported = importProfileBundle(store, path);
      comp.id = imported.owner;
      comp.status = imported.merged ? "merged" : "imported";
      comp.summary = std::string(imported.recovery ? "recovery " : "board ") + imported.owner +
                     "  snapshots " + std::to_string(imported.snapshots) + "  identities " +
                     std::to_string(imported.identities) + "  recipes " +
                     std::to_string(imported.recipes);
      if (imported.merged) ++result.existing;
      else ++result.imported;
      ++result.profiles;
    } catch (const Error& e) {
      comp.status = "skipped";
      comp.summary = "profile bundle rejected";
      comp.warnings.push_back(e.what());
      ++result.skipped;
    }
    result.components.push_back(std::move(comp));
  };
  auto addLibrary = [&](const fs::path& path, const std::string& rel, const std::string& cls,
                        const Model* model, const std::vector<fs::path>& selected = {}) {
    BundleTreeComponent comp;
    comp.path = rel;
    comp.classification = cls;
    try {
      LibraryImportOptions opt;
      opt.model = model;
      opt.name = rel;
      opt.kind = "auto";
      opt.tag = "bundle-tree";
      if (cls == "eeprom" || cls == "nvram") opt.kind = "eeprom";
      opt.files = selected;
      auto imported = importLibraryAsset(store, path, opt);
      comp.id = imported.id;
      comp.type = imported.type;
      comp.format = imported.format;
      comp.model = imported.model;
      comp.summary = imported.summary;
      comp.status = imported.existing ? "existing" : "imported";
      if (imported.existing) ++result.existing;
      else ++result.imported;
    } catch (const Error& e) {
      comp.status = "skipped";
      comp.summary = "not imported";
      comp.warnings.push_back(e.what());
      ++result.skipped;
    }
    result.components.push_back(std::move(comp));
  };
  auto classifyFile = [&](const fs::path& path, const std::string& rel) {
    if (isProfileBundlePath(path)) {
      addProfile(path, rel);
      return;
    }
    Bytes data;
    try {
      data = readFile(path);
    } catch (const Error& e) {
      BundleTreeComponent comp;
      comp.path = rel;
      comp.classification = "unreadable";
      comp.status = "skipped";
      comp.summary = "cannot read file";
      comp.warnings.push_back(e.what());
      ++result.skipped;
      result.components.push_back(std::move(comp));
      return;
    }
    if (data.empty()) {
      BundleTreeComponent comp;
      comp.path = rel;
      comp.classification = "empty";
      comp.status = "skipped";
      comp.summary = "empty file";
      ++result.skipped;
      result.components.push_back(std::move(comp));
      return;
    }
    if (hasKnkHeader(View(data))) {
      addLibrary(path, rel, "knk", modelHint);
      return;
    }
    if (data[0] == 0x0B || looksFiascoComponent(path)) {
      const Model* fiascoModel = nullptr;
      auto hints = inferPathModels(input, path);
      if (hints.size() == 1) fiascoModel = hints.front();
      addLibrary(path, rel, "fiasco", fiascoModel);
      return;
    }
    const auto pathTextLower = lower(rel);
    const bool eepromHint =
        pathTextLower.find("eeprom") != std::string::npos ||
        pathTextLower.find("nvram") != std::string::npos ||
        pathTextLower.find("factory-default") != std::string::npos ||
        pathTextLower.find("virgin") != std::string::npos ||
        pathTextLower.find("dct3eeprom") != std::string::npos ||
        pathTextLower.find("24c") != std::string::npos;
    if (auto ext = selectBundleModel(input, path, View(data), true, false, modelHint)) {
      bool plausible = eepromHint;
      if (!plausible) {
        try {
          auto checked = checkEeprom(*ext, View(data));
          auto decoded = decodeEepromIdentity(*ext, View(data));
          plausible = checked.changes == 0 || decoded.valid();
        } catch (const Error&) {
        }
      }
      if (plausible) {
        addLibrary(path, rel, "eeprom", ext);
        return;
      }
    }
    if (auto flat = selectBundleModel(input, path, View(data), false, false, modelHint)) {
      addLibrary(path, rel, "firmware", flat);
      return;
    }
    const bool nvramHint =
        pathTextLower.find("nvram") != std::string::npos ||
        pathTextLower.find("eeprom") != std::string::npos ||
        pathTextLower.find("settings") != std::string::npos;
    if (containsStoreAMagic(View(data)) || nvramHint) {
      if (auto nv = selectBundleModel(input, path, View(data), false, true, modelHint)) {
        addLibrary(path, rel, "nvram", nv);
        return;
      }
    }
    if (importableExtension(path) || looksWintesla(path)) {
      const Model* genericModel = inferModelFromFirmware(View(data), path);
      if (!genericModel) {
        auto hints = inferPathModels(input, path);
        if (hints.size() == 1) genericModel = hints.front();
      }
      addLibrary(path, rel, looksWintesla(path) ? "wintesla" : "firmware", genericModel);
      return;
    }
    BundleTreeComponent comp;
    comp.path = rel;
    comp.classification = "ignored";
    comp.status = "skipped";
    comp.summary = "not a firmware, FIASCO, EEPROM/NVRAM or profile bundle component";
    comp.warnings.push_back(comp.summary);
    ++result.skipped;
    result.components.push_back(std::move(comp));
  };

  if (fs::is_regular_file(input)) {
    auto name = pathText(input.filename());
    reportProgress("Reading " + name, 0, 1);
    if (isProfileBundlePath(input)) addProfile(input, name);
    else classifyFile(input, name);
    reportProgress("Classified " + name, 1, 1);
  } else {
    reportProgress("Scanning folder tree", 0, 1);
    std::vector<fs::path> dirs{input}, files;
    for (const auto& e : fs::recursive_directory_iterator(input)) {
      if (e.is_symlink()) continue;
      if (e.is_directory()) dirs.push_back(e.path());
      else if (e.is_regular_file()) files.push_back(e.path());
    }
    std::sort(files.begin(), files.end());
    std::sort(dirs.begin(), dirs.end());
    const size_t totalWork = std::max<size_t>(1, files.size());
    size_t doneWork = 0;
    reportProgress("Walking " + pathText(input.filename()), 0, totalWork);

    std::vector<fs::path> pairDirs, consumedFiles;
    for (const auto& dir : dirs) {
      if (!isPairDir(dir) || pathUnder(dir, pairDirs)) continue;
      pairDirs.push_back(dir);
      auto rel = relativeBundlePath(input, dir);
      reportProgress("Importing " + rel, doneWork, totalWork);
      BundleTreeComponent comp;
      comp.path = rel;
      try {
        LibraryImportOptions opt;
        opt.model = modelHint;
        opt.name = rel;
        opt.kind = "auto";
        opt.tag = "bundle-tree";
        auto imported = importLibraryAsset(store, dir, opt);
        comp.id = imported.id;
        comp.type = imported.type;
        comp.format = imported.format;
        comp.model = imported.model;
        comp.summary = imported.summary;
        comp.classification = imported.type == "eeprom" ? "eeprom-pair" : "firmware-pair";
        comp.status = imported.existing ? "existing" : "imported";
        if (imported.existing) ++result.existing;
        else ++result.imported;
      } catch (const Error& e) {
        comp.classification = "pair";
        comp.status = "skipped";
        comp.summary = "invalid backup pair";
        comp.warnings.push_back(e.what());
        ++result.skipped;
      }
      result.components.push_back(std::move(comp));
      for (const auto& file : files)
        if (pathUnder(file, {dir})) {
          consumedFiles.push_back(file);
          ++doneWork;
        }
      reportProgress("Imported " + rel, doneWork, totalWork);
    }

    // Group FIASCO components by their containing release directory so split
    // MCU/PPM sets import as one usable library recipe.
    for (const auto& dir : dirs) {
      if (isPairDir(dir) || pathUnder(dir, pairDirs)) continue;
      std::vector<fs::path> fiascoFiles;
      for (const auto& entry : fs::directory_iterator(dir)) {
        if (entry.is_symlink() || !entry.is_regular_file()) continue;
        auto path = entry.path();
        if (std::find(consumedFiles.begin(), consumedFiles.end(), path) != consumedFiles.end())
          continue;
        if (looksFiascoComponent(path)) fiascoFiles.push_back(path);
      }
      if (fiascoFiles.empty()) continue;
      std::sort(fiascoFiles.begin(), fiascoFiles.end());
      auto relDir = relativeBundlePath(input, dir);
      bool combinedSingle = false;
      if (fiascoFiles.size() == 1) {
        try {
          auto data = readFile(fiascoFiles.front());
          combinedSingle = data.front() == 0x0B && !embeddedPacks(data, fiascoFiles.front()).empty();
        } catch (const Error&) {
        }
      }
      reportProgress("Importing FIASCO " + relDir, doneWork, totalWork);
      const Model* fiascoModel = nullptr;
      auto hints = inferPathModels(input, dir);
      if (hints.size() == 1) fiascoModel = hints.front();
      if (combinedSingle) {
        addLibrary(fiascoFiles.front(), relativeBundlePath(input, fiascoFiles.front()), "fiasco",
                   fiascoModel);
      } else {
        addLibrary(dir, relDir, "fiasco-folder", fiascoModel, fiascoFiles);
      }
      for (const auto& file : fiascoFiles) {
        consumedFiles.push_back(file);
        ++doneWork;
      }
      reportProgress("Imported FIASCO " + relDir, doneWork, totalWork);
    }

    for (const auto& file : files) {
      if (std::find(consumedFiles.begin(), consumedFiles.end(), file) != consumedFiles.end())
        continue;
      if (pathUnder(file, pairDirs)) continue;
      auto rel = relativeBundlePath(input, file);
      reportProgress("Importing " + rel, doneWork, totalWork);
      classifyFile(file, rel);
      ++doneWork;
      reportProgress("Classified " + rel, doneWork, totalWork);
    }
  }
  result.summary = std::to_string(result.components.size()) + " component" +
                   (result.components.size() == 1 ? "" : "s") + " classified  " +
                   std::to_string(result.imported) + " imported  " +
                   std::to_string(result.existing) + " existing  " +
                   std::to_string(result.profiles) + " profile" +
                   (result.profiles == 1 ? "" : "s") + "  " +
                   std::to_string(result.skipped) + " skipped";
  return result;
}
}  // namespace dct3
