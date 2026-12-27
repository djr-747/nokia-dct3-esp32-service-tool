// Profile, history, snapshot and blob persistence.
#include "store.hpp"
#include "store_io.hpp"
#include <algorithm>
#include <cstdlib>
#include <set>

namespace dct3 {
namespace store_io {
bool validSha(std::string_view sha) {
  if (sha.size() != 64) return false;
  for (char c : sha)
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
  return true;
}
bool validId(std::string_view id) {
  constexpr std::string_view valid =
      "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_";
  return !id.empty() && id.find_first_not_of(valid) == std::string_view::npos;
}
std::string readText(const fs::path& path) {
  auto b = readFile(path);
  return std::string(b.begin(), b.end());
}
void writeReplace(const fs::path& path, View data) {
  if (path.has_parent_path()) fs::create_directories(path.parent_path());
  fs::path temp = path;
  temp += ".tmp";
  std::error_code ec;
  fs::remove(temp, ec);
  saveNew(temp, data);
  fs::rename(temp, path);
}
void writeJsonReplace(const fs::path& path, const Json& value) {
  auto text = value.dump(2);
  writeReplace(path, View(reinterpret_cast<const uint8_t*>(text.data()), text.size()));
}
Json readJsonFile(const fs::path& path) { return parseJson(readText(path)); }
}  // namespace store_io
using namespace store_io;

namespace {
Json fileJson(const SnapshotFile& f) {
  Json o = Json::makeObject();
  o["role"] = f.role;
  o["name"] = f.name;
  o["sha256"] = f.sha256;
  o["size"] = int64_t(f.size);
  return o;
}
Json snapshotJson(const SnapshotRecord& r) {
  Json o = Json::makeObject();
  o["schema"] = StoreSchemaVersion;
  o["id"] = r.id;
  o["kind"] = r.kind;
  o["trust"] = r.trust;
  o["model"] = r.model;
  if (!r.flashKey.empty()) o["flash_profile"] = r.flashKey;
  o["chip"] = r.chip;
  o["asic"] = r.asic;
  o["digest"] = r.digest;
  o["source"] = r.source;
  o["audit"] = r.audit;
  o["handset"] = r.handset;
  o["emulated"] = r.emulated;
  o["notes"] = r.notes;
  if (r.settings == SettingsReadback::Matched) o["settings_readback"] = "matched";
  if (r.settings == SettingsReadback::Incomplete) o["settings_readback"] = "incomplete";
  if (!r.writeScope.empty()) o["write_scope"] = r.writeScope;
  Json files = Json::makeArray();
  for (const auto& f : r.files) files.push(fileJson(f));
  o["files"] = std::move(files);
  return o;
}
SnapshotRecord snapshotFromJson(const Json& o) {
  SnapshotRecord r;
  r.id = o["id"].stringOr();
  r.kind = o["kind"].stringOr();
  r.trust = o["trust"].stringOr();
  r.model = o["model"].stringOr();
  if (o.contains("flash_profile")) r.flashKey = o["flash_profile"].stringOr();
  r.chip = o["chip"].stringOr();
  r.asic = o["asic"].stringOr();
  r.digest = o["digest"].stringOr();
  r.source = o["source"].stringOr();
  r.audit = o["audit"].stringOr();
  r.handset = o["handset"].stringOr();
  r.notes = o["notes"].stringOr();
  if (o.contains("settings_readback")) {
    const auto check = o["settings_readback"].stringOr();
    if (check == "matched") r.settings = SettingsReadback::Matched;
    if (check == "incomplete") r.settings = SettingsReadback::Incomplete;
  }
  r.writeScope = o.contains("write_scope") ? o["write_scope"].stringOr() : "";
  r.emulated = o.contains("emulated") && o["emulated"].asBool();
  if (o.contains("files") && o["files"].isArray())
    for (const auto& f : o["files"].array()) {
      SnapshotFile x;
      x.role = f["role"].stringOr();
      x.name = f["name"].stringOr();
      x.sha256 = f["sha256"].stringOr();
      x.size = f.contains("size") ? uint64_t(std::max<int64_t>(0, f["size"].asInt())) : 0;
      r.files.push_back(std::move(x));
    }
  return r;
}
Json identityJson(const IdentityRecord& r, const std::string& id, const std::string& created) {
  Json o = Json::makeObject();
  o["schema"] = StoreSchemaVersion;
  o["id"] = id;
  o["created"] = created;
  o["label"] = r.label;
  o["status"] = r.status;
  o["source"] = r.source;
  o["imei"] = r.imei;
  o["original_imei"] = r.originalImei;
  o["cobba"] = r.cobba;
  o["msid"] = r.msid;
  o["flash_crc"] = r.flashCrc;
  o["seccode"] = r.seccode;
  o["serial"] = r.serial;
  o["simlock"] = r.simlock;
  o["faid"] = r.faid;
  Json prov = Json::makeObject();
  for (const auto& [k, v] : r.provenance) prov[k] = v;
  o["provenance"] = std::move(prov);
  return o;
}
IdentityRecord identityFromJson(const Json& o) {
  IdentityRecord r;
  r.id = o["id"].stringOr();
  r.label = o["label"].stringOr();
  r.status = o["status"].stringOr("partial");
  r.source = o["source"].stringOr("user-asserted");
  r.imei = o["imei"].stringOr();
  r.originalImei = o["original_imei"].stringOr();
  r.cobba = o["cobba"].stringOr();
  r.msid = o["msid"].stringOr();
  r.flashCrc = o["flash_crc"].stringOr();
  r.seccode = o["seccode"].stringOr();
  r.serial = o["serial"].stringOr();
  r.simlock = o["simlock"].stringOr();
  r.faid = o["faid"].stringOr();
  if (o.contains("provenance") && o["provenance"].isObject())
    for (const auto& [k, v] : o["provenance"].object())
      if (v.isString()) r.provenance[k] = v.asString();
  return r;
}
std::vector<SnapshotRecord> scanSnapshots(const fs::path& ownerDir) {
  std::vector<SnapshotRecord> out;
  auto dir = ownerDir / "snapshots";
  if (!fs::is_directory(dir)) return out;
  std::vector<fs::path> files;
  for (const auto& e : fs::directory_iterator(dir))
    if (e.is_regular_file() && e.path().extension() == ".json") files.push_back(e.path());
  std::sort(files.begin(), files.end());
  for (const auto& p : files) out.push_back(snapshotFromJson(readJsonFile(p)));
  return out;
}
}  // namespace

const SnapshotFile* SnapshotRecord::image() const {
  for (const auto& file : files)
    if (file.role == "A" || file.role == "source" || file.role == "readback") return &file;
  return nullptr;
}

void SnapshotRecord::setProfile(const Model& profile) {
  model = profile.name;
  flashKey = profileKey(profile);
  if (flashKey == model) flashKey.clear();
}
const Model& SnapshotRecord::profile() const {
  if (flashKey.empty()) return modelOf(model);
  const auto& m = flashProfile(flashKey);
  require(m.name == model, "Snapshot board and NOR profile disagree");
  return m;
}

const Model& Store::boardModel(std::string_view owner, const Model* fitted) const {
  const auto name = board(owner)["hardware"]["model"].stringOr();
  require(!name.empty(), "Board profile has no model");
  if (fitted) {
    require(name == fitted->name, "The flash profile belongs to another handset model");
    return *fitted;
  }
  const auto records = snapshots(owner);
  for (auto it = records.rbegin(); it != records.rend(); ++it)
    if (it->model == name && !it->emulated && snapshotUsableAsBase(*it)) return it->profile();
  return modelOf(name);
}

bool snapshotUsableAsBase(const SnapshotRecord& snapshot) {
  // A pre-write copy, an external I2C backup or a partial read is never a NOR Base.
  const auto* image = snapshot.image();
  if (!image || snapshot.chip.empty() || snapshot.digest != image->sha256) return false;
  try {
    const auto& model = snapshot.profile();
    if (image->size != model.size() || chipOf(snapshot.chip).size() != model.size()) return false;
  } catch (const Error&) {
    return false;
  }
  if (snapshot.trust == "verified-readback") return image->role == "readback";
  if (snapshot.trust != "verified-pair" || image->role != "A") return false;
  return std::any_of(snapshot.files.begin(), snapshot.files.end(), [&](const SnapshotFile& f) {
    return f.role == "B" && f.size == image->size && f.sha256 == image->sha256;
  });
}

fs::path defaultStoreRoot() {
  const char* env = std::getenv("DCT3_STORE");
  if (env && *env) return fromText(env);
  return fs::current_path() / "dct3-store";
}
std::string normalizeCobba(std::string_view text) {
  std::string s(text);
  if (s.starts_with("0x") || s.starts_with("0X")) s.erase(0, 2);
  for (char& c : s)
    if (c >= 'a' && c <= 'f') c = char(c - 'a' + 'A');
  require(s.size() == 8 && s.find_first_not_of("0123456789ABCDEF") == std::string::npos,
          "COBBA ID must be eight hexadecimal digits");
  return s;
}
Store::Store(fs::path path) : root(std::move(path)) {}
fs::path Store::blobPath(std::string_view sha) const {
  require(validSha(sha), "Invalid SHA-256 digest");
  std::string s(sha);
  return root / "blobs" / "sha256" / s.substr(0, 2) / s;
}
bool Store::initialized() const { return fs::is_regular_file(root / "store.json"); }
void Store::init() {
  if (initialized()) {
    auto meta = metadata();
    require(meta.contains("kind") && meta["kind"].asString() == "dct3-store",
            "Directory holds a different store type");
    require(meta.contains("schema") && meta["schema"].asInt() <= StoreSchemaVersion,
            "Store schema is newer than this build");
    for (const auto& d : {"boards", "recovery", "library/firmware", "library/eeprom", "library/backup",
                          "inbox", "blobs/sha256", "exports"})
      fs::create_directories(root / d);
    return;
  }
  if (fs::exists(root) && !fs::is_directory(root))
    throw Error("Store path is not a directory: " + pathText(root));
  fs::create_directories(root);
  for (const auto& d : {"boards", "recovery", "library/firmware", "library/eeprom", "library/backup",
                        "inbox", "blobs/sha256", "exports"})
    fs::create_directories(root / d);
  Json meta = Json::makeObject();
  meta["schema"] = StoreSchemaVersion;
  meta["kind"] = "dct3-store";
  meta["created"] = now();
  meta["updated"] = now();
  writeJson(root / "store.json", meta);
}
Json Store::metadata() const { return readJsonFile(root / "store.json"); }
void Store::writeJson(const fs::path& path, const Json& value) const {
  writeJsonReplace(path, value);
}
std::string Store::putBlob(View data) {
  require(initialized(), "Initialize or select a store first with 'dct3 store init'");
  const auto digest = hash(data);
  auto path = blobPath(digest);
  if (!fs::exists(path)) {
    if (path.has_parent_path()) fs::create_directories(path.parent_path());
    saveNew(path, data);
  } else {
    auto existing = readFile(path);
    require(existing.size() == data.size() &&
                std::equal(existing.begin(), existing.end(), data.begin(), data.end()),
            "Store blob digest collision: " + digest);
  }
  return digest;
}
bool Store::hasBlob(std::string_view sha) const {
  return validSha(sha) && fs::is_regular_file(blobPath(sha));
}
Bytes Store::readBlob(std::string_view sha) const {
  auto data = readFile(blobPath(sha));
  require(hash(data) == sha, "Store blob is damaged: " + std::string(sha));
  return data;
}
fs::path Store::boardDir(std::string_view cobba) const {
  return root / "boards" / normalizeCobba(cobba);
}
fs::path Store::recoveryDir(std::string_view id) const {
  std::string s(id);
  require(validId(s),
          "Invalid recovery ID");
  return root / "recovery" / s;
}
bool Store::boardExists(std::string_view cobba) const {
  std::string s(cobba);
  if (s.starts_with("0x") || s.starts_with("0X")) s.erase(0, 2);
  if (s.size() != 8 || s.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos)
    return false;
  return fs::is_regular_file(root / "boards" / normalizeCobba(s) / "profile.json");
}
Json Store::board(std::string_view cobba) const {
  return readJsonFile(boardDir(cobba) / "profile.json");
}
std::vector<std::string> Store::boards() const {
  std::vector<std::string> out;
  auto dir = root / "boards";
  if (!fs::is_directory(dir)) return out;
  for (const auto& e : fs::directory_iterator(dir))
    if (e.is_directory() && fs::is_regular_file(e.path() / "profile.json"))
      out.push_back(e.path().filename().string());
  std::sort(out.begin(), out.end());
  return out;
}
Json Store::ensureBoard(std::string_view cobbaText, std::string_view model,
                        std::string_view product, std::string_view source) {
  auto cobba = normalizeCobba(cobbaText);
  auto dir = boardDir(cobba);
  for (const auto& sub : {"identity", "snapshots", "history"}) fs::create_directories(dir / sub);
  if (!fs::is_regular_file(dir / "profile.json")) {
    Json p = Json::makeObject();
    p["schema"] = StoreSchemaVersion;
    p["cobba"] = cobba;
    p["status"] = "bound";
    p["created"] = now();
    p["updated"] = now();
    Json hw = Json::makeObject();
    hw["model"] = std::string(model);
    hw["product"] = std::string(product);
    hw["source"] = std::string(source);
    p["hardware"] = std::move(hw);
    p["labels"] = Json::makeArray();
    p["notes"] = "";
    writeJson(dir / "profile.json", p);
  } else if (!model.empty() || !product.empty()) {
    auto p = board(cobba);
    if (!p.contains("hardware") || !p["hardware"].isObject()) p["hardware"] = Json::makeObject();
    auto& hw = p["hardware"];
    if (!model.empty() && hw["model"].stringOr().empty()) hw["model"] = std::string(model);
    if (!product.empty() && hw["product"].stringOr().empty()) hw["product"] = std::string(product);
    if (!source.empty() && hw["source"].stringOr().empty()) hw["source"] = std::string(source);
    p["updated"] = now();
    writeJson(dir / "profile.json", p);
  }
  return board(cobba);
}
void Store::saveBoard(std::string_view cobba, const Json& profile) {
  auto p = profile;
  p["updated"] = now();
  auto dir = boardDir(cobba);
  for (const auto& sub : {"identity", "snapshots", "history"}) fs::create_directories(dir / sub);
  writeJson(dir / "profile.json", p);
}
fs::path Store::ownerDir(std::string_view owner) const {
  return owner.starts_with("unbound-") ? recoveryDir(owner) : boardDir(owner);
}
std::vector<IdentityRecord> Store::identities(std::string_view owner) const {
  std::vector<IdentityRecord> out;
  auto path = ownerDir(owner) / "identity" / "revisions.json";
  if (!fs::is_regular_file(path)) return out;
  auto j = readJsonFile(path);
  if (j.contains("revisions") && j["revisions"].isArray())
    for (const auto& x : j["revisions"].array()) out.push_back(identityFromJson(x));
  return out;
}
void Store::deleteIdentity(std::string_view owner, const IdentityRecord& expected) {
  require(validId(expected.id), "Select a single identity revision");
  auto dir = ownerDir(owner);
  const auto path = dir / "identity" / "revisions.json";
  auto doc = readJsonFile(path);
  require(doc["revisions"].isArray(), "Invalid identity revision list");
  auto& records = doc["revisions"].array();
  auto match = [&](const Json& r) { return r["id"].stringOr() == expected.id; };
  require(std::count_if(records.begin(), records.end(), match) == 1,
          "The identity revision is missing or ambiguous. Refresh the library.");
  auto it = std::find_if(records.begin(), records.end(), match);
  auto actual = identityFromJson(*it);
  require(actual.label == expected.label && actual.status == expected.status &&
              diffIdentities(expected, actual).identical(),
          "The identity changed. Refresh the library and check the revision again.");
  records.erase(it);
  // Keep only the ID reserved. Older bundles must not resurrect a bad read or
  // make an existing history link refer to a different revision.
  if (!doc.contains("deleted")) doc["deleted"] = Json::makeArray();
  require(doc["deleted"].isArray(), "Invalid deleted revision list");
  doc["deleted"].push(expected.id);
  writeJson(path, doc);
}
std::string Store::uniqueId(const fs::path& dir, std::string_view prefix) const {
  fs::create_directories(dir);
  auto base = std::string(prefix) + "-" + now();
  for (unsigned n = 0; n < 10000; ++n) {
    auto id = base + "-" + hex(n, 4);
    if (!fs::exists(dir / (id + ".json"))) return id;
  }
  throw Error("Cannot allocate a unique store ID");
}
std::string Store::addIdentityIn(const fs::path& ownerDir, IdentityRecord record) {
  fs::create_directories(ownerDir / "identity");
  auto path = ownerDir / "identity" / "revisions.json";
  Json j = Json::makeObject();
  if (fs::is_regular_file(path)) j = readJsonFile(path);
  if (!j.contains("schema")) j["schema"] = StoreSchemaVersion;
  if (!j.contains("revisions") || !j["revisions"].isArray()) j["revisions"] = Json::makeArray();
  auto existingIds = [&] {
    std::set<std::string> ids;
    for (const auto& x : j["revisions"].array())
      if (x.contains("id") && x["id"].isString()) ids.insert(x["id"].asString());
    if (j.contains("deleted"))
      for (const auto& id : j["deleted"].array()) ids.insert(id.asString());
    return ids;
  }();
  std::string id = record.id;
  if (id.empty() || existingIds.contains(id)) {
    auto base = "rev-" + now();
    for (unsigned n = 0; n < 10000; ++n) {
      id = base + "-" + hex(n, 4);
      if (!existingIds.contains(id)) break;
    }
  }
  require(!existingIds.contains(id), "Cannot allocate a unique revision ID");
  record.id = id;
  j["revisions"].push(identityJson(record, id, now()));
  writeJson(path, j);
  if (auto profilePath = ownerDir / "profile.json"; fs::is_regular_file(profilePath)) {
    auto p = readJsonFile(profilePath);
    p["updated"] = now();
    writeJson(profilePath, p);
  }
  return id;
}
std::string Store::addIdentity(std::string_view cobba, IdentityRecord record) {
  auto id = normalizeCobba(cobba);
  require(boardExists(id), "Unknown board profile " + id);
  return addIdentityIn(boardDir(id), std::move(record));
}
std::string Store::addRecoveryIdentity(std::string_view id, IdentityRecord record) {
  require(fs::is_regular_file(recoveryDir(id) / "recovery.json"), "Unknown recovery record");
  return addIdentityIn(recoveryDir(id), std::move(record));
}
std::string Store::addSnapshotIn(const fs::path& ownerDir, SnapshotRecord record,
                                 const std::vector<SnapshotInput>& inputs) {
  fs::create_directories(ownerDir / "snapshots");
  auto snapDir = ownerDir / "snapshots";
  if (record.id.empty()) record.id = uniqueId(snapDir, "snap");
  require(validId(record.id),
          "Invalid snapshot ID");
  require(!fs::exists(snapDir / (record.id + ".json")), "Snapshot already exists: " + record.id);
  for (const auto& in : inputs) {
    auto digest = putBlob(in.data);
    SnapshotFile f;
    f.role = in.role;
    f.name = in.name;
    f.sha256 = digest;
    f.size = in.data.size();
    record.files.push_back(std::move(f));
  }
  if (record.digest.empty()) {
    for (const auto& f : record.files) {
      if (f.role == "A" || f.role == "source" || record.files.size() == 1) {
        record.digest = f.sha256;
        break;
      }
    }
  }
  writeJson(snapDir / (record.id + ".json"), snapshotJson(record));
  if (auto profilePath = ownerDir / "profile.json"; fs::is_regular_file(profilePath)) {
    auto p = readJsonFile(profilePath);
    p["updated"] = now();
    writeJson(profilePath, p);
  }
  return record.id;
}
std::string Store::addBoardSnapshot(std::string_view cobba, SnapshotRecord record,
                                    const std::vector<SnapshotInput>& inputs) {
  auto id = normalizeCobba(cobba);
  require(boardExists(id), "Unknown board profile " + id);
  return addSnapshotIn(boardDir(id), std::move(record), inputs);
}
std::string Store::addRecoverySnapshot(std::string_view id, SnapshotRecord record,
                                       const std::vector<SnapshotInput>& inputs) {
  require(fs::is_regular_file(recoveryDir(id) / "recovery.json"), "Unknown recovery record");
  return addSnapshotIn(recoveryDir(id), std::move(record), inputs);
}
std::vector<SnapshotRecord> Store::snapshots(std::string_view owner) const {
  return scanSnapshots(ownerDir(owner));
}
SnapshotRecord Store::snapshot(std::string_view owner, std::string_view id) const {
  require(validId(id), "Invalid snapshot ID");
  auto file = ownerDir(owner) / "snapshots" / (std::string(id) + ".json");
  require(fs::is_regular_file(file), "Unknown snapshot " + std::string(id));
  auto record = snapshotFromJson(readJsonFile(file));
  require(record.id == id, "Snapshot metadata does not match its filename");
  return record;
}
Bytes Store::readSnapshot(const SnapshotRecord& snapshot) const {
  const auto* image = snapshot.image();
  require(image, "Snapshot " + snapshot.id + " has no readable image");
  require(snapshot.digest.empty() || snapshot.digest == image->sha256,
          "Snapshot digest mismatch for " + snapshot.id);
  return readBlob(image->sha256);
}
std::vector<Json> Store::history(std::string_view owner) const {
  std::vector<Json> events;
  auto dir = ownerDir(owner) / "history";
  if (!fs::is_directory(dir)) return events;
  std::vector<fs::path> files;
  for (const auto& entry : fs::directory_iterator(dir))
    if (entry.is_regular_file() && entry.path().extension() == ".json")
      files.push_back(entry.path());
  std::sort(files.begin(), files.end());
  for (const auto& file : files) events.push_back(readJsonFile(file));
  return events;
}
void Store::addHistory(const fs::path& ownerDir, Json event) const {
  auto dir = ownerDir / "history";
  fs::create_directories(dir);
  auto id = std::string("ev-") + now();
  for (unsigned n = 0; n < 10000; ++n) {
    auto name = id + "-" + hex(n, 4) + ".json";
    if (!fs::exists(dir / name)) {
      event["schema"] = StoreSchemaVersion;
      event["id"] = id + "-" + hex(n, 4);
      event["created"] = now();
      writeJson(dir / name, event);
      return;
    }
  }
}
std::string Store::createRecovery(std::string_view model, std::string_view product,
                                  std::string_view chip, std::string_view asic,
                                  std::string_view notes) {
  auto dirRoot = root / "recovery";
  fs::create_directories(dirRoot);
  auto base = std::string("unbound-") + now();
  std::string id;
  for (unsigned n = 0; n < 10000; ++n) {
    id = base + "-" + hex(n, 4);
    if (!fs::exists(dirRoot / id)) break;
  }
  auto dir = recoveryDir(id);
  for (const auto& sub : {"identity", "snapshots", "history"}) fs::create_directories(dir / sub);
  Json r = Json::makeObject();
  r["schema"] = StoreSchemaVersion;
  r["id"] = id;
  r["status"] = "awaiting-cobba";
  r["created"] = now();
  r["updated"] = now();
  Json hw = Json::makeObject();
  hw["model"] = std::string(model);
  hw["product"] = std::string(product);
  hw["chip"] = std::string(chip);
  hw["asic"] = std::string(asic);
  hw["source"] = "asset-derived";
  r["hardware"] = std::move(hw);
  r["labels"] = Json::makeArray();
  r["notes"] = std::string(notes);
  writeJson(dir / "recovery.json", r);
  return id;
}
Json Store::recovery(std::string_view id) const {
  return readJsonFile(recoveryDir(id) / "recovery.json");
}
std::vector<Json> Store::recoveries() const {
  std::vector<Json> out;
  auto dir = root / "recovery";
  if (!fs::is_directory(dir)) return out;
  std::vector<fs::path> dirs;
  for (const auto& e : fs::directory_iterator(dir))
    if (e.is_directory() && fs::is_regular_file(e.path() / "recovery.json"))
      dirs.push_back(e.path());
  std::sort(dirs.begin(), dirs.end());
  for (const auto& p : dirs) out.push_back(readJsonFile(p / "recovery.json"));
  return out;
}
void Store::bindRecovery(std::string_view id, std::string_view cobbaText) {
  auto cobba = normalizeCobba(cobbaText);
  auto r = recovery(id);
  require(r["status"].stringOr() == "awaiting-cobba",
          "Recovery record is not awaiting COBBA binding");
  auto& hw = r["hardware"];
  ensureBoard(cobba, hw["model"].stringOr(), hw["product"].stringOr(), "recovery-bind");
  // Snapshot IDs are unique within a board; copy sidecars, renaming on collision.
  for (auto& snap : scanSnapshots(recoveryDir(id))) {
    require(validId(snap.id), "Invalid recovery snapshot ID");
    if (fs::exists(boardDir(cobba) / "snapshots" / (snap.id + ".json")))
      snap.id = uniqueId(boardDir(cobba) / "snapshots", "snap");
    writeJson(boardDir(cobba) / "snapshots" / (snap.id + ".json"), snapshotJson(snap));
  }
  for (auto rec : identities(id)) {
    rec.id.clear();
    if (rec.cobba.empty()) rec.cobba = cobba;
    addIdentity(cobba, std::move(rec));
  }
  addHistory(boardDir(cobba), [&] {
    Json e = Json::makeObject();
    e["type"] = "bind-recovery";
    e["recovery"] = std::string(id);
    e["cobba"] = cobba;
    return e;
  }());
  addHistory(recoveryDir(id), [&] {
    Json e = Json::makeObject();
    e["type"] = "bound";
    e["cobba"] = cobba;
    return e;
  }());
  r["status"] = "bound";
  r["bound_to"] = cobba;
  r["bound_at"] = now();
  r["updated"] = now();
  writeJson(recoveryDir(id) / "recovery.json", r);
}
std::string Store::addRecipe(std::string_view type, const Json& recipe,
                             const std::vector<SnapshotInput>& inputs) {
  require(type == "firmware" || type == "eeprom" || type == "backup",
          "Recipe type must be firmware, eeprom or backup");
  auto dirRoot = root / "library" / std::string(type);
  fs::create_directories(dirRoot);
  auto id = recipe.contains("id") ? recipe["id"].stringOr() : std::string();
  if (id.empty()) {
    auto base = std::string("recipe-") + now();
    for (unsigned n = 0; n < 10000; ++n) {
      id = base + "-" + hex(n, 4);
      if (!fs::exists(root / "library" / "firmware" / id) &&
          !fs::exists(root / "library" / "eeprom" / id) &&
          !fs::exists(root / "library" / "backup" / id))
        break;
    }
  }
  require(validId(id),
          "Invalid recipe ID");
  auto dir = dirRoot / id;
  require(!fs::exists(dir), "Recipe already exists: " + id);
  fs::create_directories(dir);
  auto out = recipe;
  out["schema"] = StoreSchemaVersion;
  out["id"] = id;
  out["type"] = std::string(type);
  out["created"] = now();
  Json files = Json::makeArray();
  for (const auto& in : inputs) {
    auto digest = putBlob(in.data);
    SnapshotFile f{in.role, in.name, digest, in.data.size()};
    files.push(fileJson(f));
  }
  out["files"] = std::move(files);
  writeJson(dir / "recipe.json", out);
  return id;
}
std::vector<Json> Store::recipes() const {
  std::vector<Json> out;
  for (const auto& type : {"firmware", "eeprom", "backup"}) {
    auto dir = root / "library" / type;
    if (!fs::is_directory(dir)) continue;
    std::vector<fs::path> dirs;
    for (const auto& e : fs::directory_iterator(dir))
      if (e.is_directory() && fs::is_regular_file(e.path() / "recipe.json"))
        dirs.push_back(e.path());
    std::sort(dirs.begin(), dirs.end());
    for (const auto& p : dirs) out.push_back(readJsonFile(p / "recipe.json"));
  }
  return out;
}
Json Store::recipe(std::string_view id) const {
  require(validId(id), "Invalid recipe ID");
  for (const auto& type : {"firmware", "eeprom", "backup"}) {
    auto p = root / "library" / type / std::string(id) / "recipe.json";
    if (fs::is_regular_file(p)) return readJsonFile(p);
  }
  throw Error("Unknown recipe " + std::string(id));
}
void Store::addBoardEvent(std::string_view cobba, Json event) const {
  auto id = normalizeCobba(cobba);
  require(boardExists(id), "Unknown board profile " + id);
  addHistory(boardDir(id), std::move(event));
}
void Store::addRecoveryEvent(std::string_view id, Json event) const {
  require(fs::is_regular_file(recoveryDir(id) / "recovery.json"), "Unknown recovery record");
  addHistory(recoveryDir(id), std::move(event));
}
Json Store::storeSummary() const {
  Json s = Json::makeObject();
  s["root"] = pathText(root);
  auto meta = metadata();
  s["schema"] = meta["schema"].asInt();
  s["boards"] = int64_t(boards().size());
  auto rec = recoveries();
  int64_t activeRecovery = 0, boundRecovery = 0;
  for (const auto& r : rec)
    if (r["status"].stringOr() == "awaiting-cobba") ++activeRecovery;
    else ++boundRecovery;
  s["recoveries"] = activeRecovery;
  s["bound_recoveries"] = boundRecovery;
  s["recipes"] = int64_t(recipes().size());
  uint64_t blobs = 0;
  auto rootBlobs = root / "blobs" / "sha256";
  if (fs::is_directory(rootBlobs))
    for (const auto& d : fs::recursive_directory_iterator(rootBlobs))
      if (d.is_regular_file() && validSha(d.path().filename().string())) ++blobs;
  s["blobs"] = int64_t(blobs);
  return s;
}

Json Store::preferences() const {
  auto p = root / "preferences.json";
  if (!fs::is_regular_file(p)) return Json::makeObject();
  try {
    auto v = readJsonFile(p);
    if (v.isObject()) return v;
  } catch (const Error&) {
  }
  return Json::makeObject();
}
void Store::savePreferences(const Json& value) const {
  require(value.isObject(), "Preferences must be a JSON object");
  writeJsonReplace(root / "preferences.json", value);
}
Json annotateRecipe(Store& store, std::string_view id, const Json& updates) {
  require(updates.isObject(), "Recipe annotation must be an object");
  auto recipe = store.recipe(id);
  auto type = recipe["type"].stringOr("");
  require(type == "firmware" || type == "eeprom" || type == "backup", "Invalid recipe type");
  for (const auto& [key, value] : updates.object()) {
    if ((key == "layout" || key == "patch" || key == "validation") && value.isObject()) {
      if (!recipe.contains(key) || !recipe[key].isObject())
        recipe[key] = Json::makeObject();
      for (const auto& [k, v] : value.object()) recipe[key][k] = v;
    } else {
      recipe[key] = value;
    }
  }
  recipe["revision"] = recipe.contains("revision") ? recipe["revision"].asInt(1) + 1 : 1;
  recipe["updated"] = now();
  writeJsonReplace(store.root / "library" / type / std::string(id) / "recipe.json", recipe);
  return recipe;
}

std::string linkRecipeToFlash(Store& store, std::string_view eepromRecipe,
                              std::string_view flashRecipe) {
  auto er = store.recipe(eepromRecipe);
  auto fr = store.recipe(flashRecipe);
  require(er["type"].stringOr() == "eeprom", "Select an EEPROM recipe to link");
  require(fr["type"].stringOr() == "firmware", "Select a firmware recipe as the flash seed source");
  er["paired_flash_recipe"] = std::string(flashRecipe);
  er["revision"] = er.contains("revision") ? er["revision"].asInt(1) + 1 : 1;
  er["updated"] = now();
  writeJsonReplace(store.root / "library" / "eeprom" / std::string(eepromRecipe) / "recipe.json",
                   er);
  return std::string(eepromRecipe);
}
}  // namespace dct3
