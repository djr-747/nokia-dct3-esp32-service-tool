// Record service observations, write results and post-boot checks.
#include "store.hpp"
#include "store_io.hpp"
#include "service.hpp"
#include "imagecheck.hpp"
#include <algorithm>

namespace dct3 {
using store_io::writeJsonReplace;
std::string recordServiceIdentity(Store& store, const ServiceResult& result, const Model& model,
                                  std::string_view bus, std::string_view label) {
  require(store.initialized(), "No store at " + pathText(store.root));
  const std::string source = std::string(bus == "fbus" ? "fbus" : "mbus") + "-service";
  // Cross-flashed firmware can return plausible-looking placeholders or
  // digits with a bad check digit. Keep the read visible, never make it the
  // next identity for a handset or create a spurious recovery profile.
  if (!validIdentityImei(result.imei15)) return {};
  const bool haveCobba = result.hasCobba();
  IdentityRecord rec;
  rec.label = std::string(label);
  rec.source = source;
  rec.status = "partial";
  rec.imei = result.imei15;
  if (validIdentityImei(result.originalImei)) rec.originalImei = result.originalImei;
  if (haveCobba) rec.cobba = normalizeCobba(encode(result.cobba));
  if (haveCobba && result.haveMsid) {
    rec.msid = encode(result.msid);
    rec.flashCrc = encode(result.flashCrc);
  }
  if (validIdentitySeccode(result.securityCode)) rec.seccode = result.securityCode;
  auto serial = result.productSerial;
  while (!serial.empty() && (serial.back() == ' ' || serial.back() == '\t')) serial.pop_back();
  if (validIdentitySerial(serial)) rec.serial = serial;
  if (result.haveSimlock) {
    for (size_t i = 0; i < result.simlock.size(); ++i) {
      if (i) rec.simlock += " | ";
      rec.simlock += result.simlock[i];
    }
  }
  for (const auto& [name, value] : std::vector<std::pair<const char*, std::string>>{
           {"imei", rec.imei}, {"original_imei", rec.originalImei}, {"cobba", rec.cobba},
           {"msid", rec.msid}, {"flash_crc", rec.flashCrc}, {"seccode", rec.seccode},
           {"serial", rec.serial}, {"simlock", rec.simlock}})
    if (!value.empty()) rec.provenance[name] = source;

  Json event = Json::makeObject();
  event["type"] = "service-read";
  event["bus"] = std::string(bus == "fbus" ? "fbus" : "mbus");
  event["selector"] = hex(result.selector, 2);
  event["imei"] = rec.imei;
  event["original_imei"] = rec.originalImei;
  event["cobba"] = rec.cobba;
  event["msid"] = rec.msid;
  event["flash_crc"] = rec.flashCrc;
  event["have_msid"] = !rec.msid.empty();
  event["software_version"] = result.softwareVersion;
  event["product_code"] = result.productCode;
  event["asic"] = result.asicVersion;
  event["cobba_version"] = result.cobbaVersion;
  event["security_code"] = rec.seccode;
  event["product_serial"] = rec.serial;
  event["language_pack"] = result.languagePack;
  if (!label.empty()) event["label"] = std::string(label);

  auto recordHardware = [&](auto&& profile) {
    if (!profile.contains("hardware") || !profile["hardware"].isObject())
      profile["hardware"] = Json::makeObject();
    auto& hw = profile["hardware"];
    auto fill = [&](const char* key, const std::string& value) {
      if (!value.empty()) hw[key] = value;
    };
    fill("software_version", result.softwareVersion);
    fill("product_code", result.productCode);
    fill("asic_version", result.asicVersion);
    fill("cobba_version", result.cobbaVersion);
    fill("dsp_external", result.dspExternal);
    fill("language_pack", result.languagePack);
    if (rec.cobba.size() == 8) fill("cobba", rec.cobba);
  };

  if (!haveCobba) {
    auto id = store.createRecovery(model.name, model.product, "", result.asicVersion,
                                   "service read without COBBA/MSID");
    auto r = store.recovery(id);
    recordHardware(r);
    r["updated"] = now();
    writeJsonReplace(store.root / "recovery" / id / "recovery.json", r);
    auto rid = store.addRecoveryIdentity(id, rec);
    (void)rid;
    store.addRecoveryEvent(id, event);
    return id;
  }
  auto cobba = normalizeCobba(rec.cobba);
  auto profile = store.ensureBoard(cobba, model.name, model.product, source);
  if (!label.empty()) {
    if (!profile.contains("labels") || !profile["labels"].isArray())
      profile["labels"] = Json::makeArray();
    bool present = false;
    for (const auto& l : profile["labels"].array())
      if (l.isString() && l.asString() == label) present = true;
    if (!present) profile["labels"].push(std::string(label));
  }
  recordHardware(profile);
  store.saveBoard(cobba, profile);
  store.addIdentity(cobba, rec);
  event["cobba"] = cobba;
  store.addBoardEvent(cobba, event);
  return cobba;
}

std::string recordPrewriteSnapshot(Store& store, std::string_view ownerText, const Model& model,
                                   View data, std::string_view trust,
                                   const std::string& source, std::string_view notes) {
  require(store.initialized(), "No store at " + pathText(store.root));
  auto owner = normalizeCobba(ownerText);
  require(store.boardExists(owner), "Unknown board profile " + owner);
  SnapshotRecord snap;
  snap.kind = "pre-write";
  snap.trust = std::string(trust.empty() ? "single-read" : trust);
  snap.setProfile(model);
  snap.digest = hash(data);
  snap.source = source;
  snap.audit = snap.trust == "verified-pair" ? "verified" : "not-run";
  snap.notes = notes.empty() ? "pre-write rollback baseline" : std::string(notes);
  std::vector<SnapshotInput> inputs{{"source", "pre-write.fls",
                                     Bytes(data.begin(), data.end())}};
  return store.addBoardSnapshot(owner, snap, inputs);
}

std::string recordWriteResult(Store& store, std::string_view ownerText, const Model& model,
                              const WriteRecord& write) {
  require(store.initialized(), "No store at " + pathText(store.root));
  auto owner = normalizeCobba(ownerText);
  require(store.boardExists(owner), "Unknown board profile " + owner);
  const bool verifyFull = write.verification == WriteVerification::Full;
  const bool scoped = write.verification == WriteVerification::WrittenSectors;
  const auto verification = verifyFull ? "full" : scoped ? "written-sectors" :
                            write.verification == WriteVerification::LoaderCrc ? "loader-crc" :
                                                                                "none";
  std::string readbackSha, snapshotId;
  if (verifyFull || scoped) {
    require(!write.readback.empty(), "A verified write needs its readback file");
    auto data = readFile(write.readback);
    readbackSha = hash(data);
    require(!verifyFull || readbackSha == write.targetSha,
            "Write readback changed before it could be saved in the Library");
    SnapshotRecord snap;
    snap.kind = "write-readback";
    snap.trust = verifyFull ? "verified-readback" : "single-read";
    snap.setProfile(model);
    if (write.chip) snap.chip = hex(write.chip->id, 8);
    if (write.asic) snap.asic = hex(write.asic, 2);
    snap.emulated = write.emulated;
    snap.digest = readbackSha;
    snap.source = write.targetPath;
    snap.audit = verifyFull ? "verified" : "written-sectors";
    snap.notes = write.mode + " write" +
                 (write.recipe.empty() ? "" : " recipe " + write.recipe) +
                 (write.identityRevision.empty() ? "" : " identity " + write.identityRevision);
    std::vector<SnapshotInput> inputs{{"readback", pathText(write.readback.filename()), std::move(data)}};
    snapshotId = store.addBoardSnapshot(owner, snap, inputs);
  }
  Json event = Json::makeObject();
  event["type"] = "write";
  if (write.programEnd) event["program_end_exclusive"] = int64_t(write.programEnd);
  event["mode"] = write.mode;
  event["target"] = write.targetPath;
  event["target_sha256"] = write.targetSha;
  event["readback"] = pathText(write.readback);
  event["readback_sha256"] = readbackSha;
  event["readback_snapshot"] = snapshotId;
  event["prewrite_snapshot"] = write.prewriteSnapshot;
  event["backup_path"] = write.backupPath;
  event["backup_sha256"] = write.backupDigest;
  event["journal"] = pathText(write.journal);
  event["verify_full"] = verifyFull;
  event["verification"] = verification;
  event["recipe"] = write.recipe;
  event["identity_revision"] = write.identityRevision;
  event["allow_identity_change"] = write.allowIdentityChange;
  Json w = Json::makeArray();
  for (const auto& warning : write.warnings) w.push(warning);
  event["warnings"] = std::move(w);
  store.addBoardEvent(owner, event);
  auto profile = store.board(owner);
  if (!profile.contains("last_write") || !profile["last_write"].isObject())
    profile["last_write"] = Json::makeObject();
  auto& lw = profile["last_write"];
  lw["time"] = now();
  lw["mode"] = write.mode;
  lw["program_end_exclusive"] = int64_t(write.programEnd);
  lw["target_sha256"] = write.targetSha;
  lw["readback_sha256"] = readbackSha;
  lw["readback_snapshot"] = snapshotId;
  lw["prewrite_snapshot"] = write.prewriteSnapshot;
  lw["backup_path"] = write.backupPath;
  lw["backup_sha256"] = write.backupDigest;
  lw["journal"] = pathText(write.journal);
  lw["verify_full"] = verifyFull;
  lw["verification"] = verification;
  lw["recipe"] = write.recipe;
  lw["identity_revision"] = write.identityRevision;
  lw["allow_identity_change"] = write.allowIdentityChange;
  store.saveBoard(owner, profile);
  return snapshotId;
}

// A release change normally changes the flash CRC. Prefer the last write's
// exact physical readback over the service reading taken before the write.
std::string verifiedWriteFlashCrc(const Store& store, std::string_view owner) {
  const auto profile = store.board(owner);
  if (!profile.contains("last_write")) return {};
  const auto& write = profile["last_write"];
  if (!write.isObject() || !write.contains("readback_snapshot") ||
      write["readback_snapshot"].stringOr().empty() ||
      !write.contains("verification") || write["verification"].stringOr() != "full")
    return {};
  const auto snap = store.snapshot(owner, write["readback_snapshot"].asString());
  if (snap.emulated || snap.trust != "verified-readback" || !snapshotUsableAsBase(snap) ||
      snap.digest != write["target_sha256"].stringOr())
    return {};
  const auto& model = snap.profile();
  const auto bytes = store.readSnapshot(snap);
  const auto end = write.contains("program_end_exclusive")
                       ? write["program_end_exclusive"].asInt() : 0;
  if (end && (end < Base + 4 || end > model.end())) return {};
  const auto seed = readImageFlashSeed(model, bytes, uint32_t(end));
  return seed ? encode(*seed) : "";
}

PostCheckResult postBootCheck(Store& store, std::string_view ownerText, const Model& model,
                              const std::string& port, Power power, std::string_view bus,
                              const Observer& obs) {
  require(store.initialized(), "No store at " + pathText(store.root));
  auto owner = normalizeCobba(ownerText);
  require(store.boardExists(owner), "Unknown board profile " + owner);
  require(!port.empty() && !emulatorPort(port), "Post-boot check needs a physical ESP32 port");
  const bool fbus = bus == "fbus";
  const auto result = readConnectedIdentity(port, fbus ? ServiceBus::Fbus : ServiceBus::Mbus,
                                            power, obs);
  // Never attach another phone's observation to the selected handset.
  result.requireHandset(owner);
  const auto expected = store.boardIdentity(owner);
  PostCheckResult check;
  if (!validIdentityImei(result.imei15))
    check.issues.push_back("handset did not report a valid IMEI. Check the EEPROM layout "
                           "against the installed firmware");
  else if (expected.imei.empty())
    check.issues.push_back("board profile has no valid IMEI to compare");
  else if (expected.imei != result.imei15)
    check.issues.push_back("reported IMEI differs from the current handset identity");
  if (!expected.originalImei.empty() && expected.originalImei != result.originalImei)
    check.issues.push_back(result.originalImei.empty() ? "original IMEI unavailable"
                                                      : "original IMEI differs from the handset record");
  // The free MSID hash can change on every start. Compare the decoded seed
  // and COBBA instead of warning about an expected change in the hash.
  if (result.haveMsid) {
    const auto readFlash = encode(result.flashCrc);
    std::string verified;
    try {
      verified = verifiedWriteFlashCrc(store, owner);
    } catch (const Error& e) {
      obs.say("Could not check firmware against the last readback. " + std::string(e.what()));
    }
    if (!verified.empty()) {
      if (lower(verified) == lower(readFlash))
        obs.say("Flash CRC matches the verified write readback.");
      else
        check.warnings.push_back("Flash CRC " + readFlash +
                                 " differs from the last verified write (" + verified + ").");
    } else if (!expected.flashCrc.empty() && lower(expected.flashCrc) != lower(readFlash))
      check.warnings.push_back("Flash CRC " + readFlash +
                               " differs from the current record (possible firmware change)");
  } else {
    check.warnings.push_back("MSID unavailable in the service reply");
  }
  check.matched = check.issues.empty();
  check.status = check.matched ? "verified" : "bound";
  if (check.matched)
    for (const auto& event : store.history(owner))
      if (event["type"].stringOr() == "write") {
        check.status = "restored";
        break;
      }
  std::string summary = check.matched
                            ? "Post-boot check matched board " + owner + "  IMEI " +
                                  result.imei15
                            : "Post-boot check mismatch: " +
                                  (check.issues.empty() ? "unknown" : check.issues.front());
  check.summary = summary;
  auto profile = store.board(owner);
  profile["status"] = check.status;
  Json last = Json::makeObject();
  last["time"] = now();
  last["matched"] = check.matched;
  last["bus"] = fbus ? "fbus" : "mbus";
  last["selector"] = hex(result.selector, 2);
  last["imei"] = result.imei15;
  last["original_imei"] = result.originalImei;
  last["cobba"] = owner;
  last["msid"] = result.haveMsid ? encode(View(result.msid.data(), result.msid.size()))
                                  : std::string();
  last["flash_crc"] = result.haveMsid ? encode(View(result.flashCrc.data(), result.flashCrc.size()))
                                      : std::string();
  last["model"] = model.name;
  last["summary"] = summary;
  Json issues = Json::makeArray();
  for (const auto& issue : check.issues) issues.push(issue);
  last["issues"] = issues;
  Json warnings = Json::makeArray();
  for (const auto& warning : check.warnings) warnings.push(warning);
  last["warnings"] = warnings;
  profile["last_check"] = last;
  store.saveBoard(owner, profile);
  Json event = last;
  event["type"] = "post-boot-check";
  store.addBoardEvent(owner, event);
  obs.say(summary);
  for (const auto& warning : check.warnings) obs.say("WARNING: " + warning);
  if (!check.matched)
    throw Error(summary + ". Board status remains bound. Inspect the history and identity revisions.");
  return check;
}
}  // namespace dct3
