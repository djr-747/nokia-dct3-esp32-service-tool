#pragma once
#include "json.hpp"
#include "link.hpp"

namespace dct3 {
inline constexpr int StoreSchemaVersion = 1;

struct SnapshotInput {
  std::string role, name;
  Bytes data;
};
struct SnapshotFile {
  std::string role, name, sha256;
  uint64_t size = 0;
};
struct SnapshotRecord {
  std::string id, kind, trust, model, chip, asic, digest, source, audit, handset;
  std::string notes, writeScope, flashKey;
  void setProfile(const Model& profile);
  const Model& profile() const;
  bool emulated = false;
  std::vector<SnapshotFile> files;
  SettingsReadback settings = SettingsReadback::Unmapped;
  const SnapshotFile* image() const;
};
bool snapshotUsableAsBase(const SnapshotRecord& snapshot);

struct Store;
struct IdentityCandidate {
  std::string id, source, label;
  std::string imei, originalImei, cobba, seccode, serial, msid, flashCrc;
};
std::vector<IdentityCandidate> collectIdentityCandidates(const Store& store,
                                                         std::string_view preferredOwner = {});

bool validIdentityImei(std::string_view value);
bool validIdentitySeccode(std::string_view value);
bool validIdentitySerial(std::string_view value);
struct IdentityRecord {
  std::string id, label, imei, originalImei, cobba, msid, flashCrc, seccode, serial;
  std::string simlock, faid, status = "partial", source = "user-asserted";
  Json::Object provenance;
};
struct IdentityFieldDiff {
  std::string name, before, after;
  bool changed = false;
};
struct IdentityDiff {
  std::string beforeId, afterId;
  std::vector<IdentityFieldDiff> fields;
  std::vector<IdentityFieldDiff> provenance;
  bool identical() const;
  std::string summary;
};
IdentityDiff diffIdentities(const IdentityRecord& before, const IdentityRecord& after);

struct BoardImportOptions {
  std::string cobba, label;
  std::string imei, originalImei, msid, flashCrc, seccode, serial, simlock;
  std::string source = "user-asserted", notes;
  const Model* model = nullptr;
  bool eeprom = false, sramFailed = false;
};
struct BoardImportResult {
  std::string owner;      // COBBA or recovery ID
  std::string board;      // canonical COBBA when bound
  std::string recovery;
  std::string snapshot, identity;
  std::string kind, trust;
  bool bound = false;
  Json detected;
};
struct HandsetProfileResult {
  std::string owner, identity;
  bool created = false;
};

struct LibraryImportOptions {
  const Model* model = nullptr;
  std::string kind = "auto", name, tag, notes;
  std::vector<fs::path> files;  // optional selected component files in a directory
};
struct LibraryImportResult {
  std::string id, type, format, summary, model;
  bool existing = false;
  Json detected;
};
struct BundleImportResult {
  std::string owner;
  bool recovery = false, merged = false;
  int snapshots = 0, identities = 0, history = 0, blobs = 0, recipes = 0;
};
struct BundleTreeComponent {
  std::string path, classification, type, format, model, id, summary, status;
  std::vector<std::string> warnings;
};
struct BundleTreeResult {
  std::vector<BundleTreeComponent> components;
  int imported = 0, existing = 0, profiles = 0, skipped = 0;
  std::string summary;
};
struct ComposeResult {
  std::string owner, snapshot, recipe, identityRevision, donorImei, sourceSnapshot;
  std::string writeScope;
  bool donorReplaced = false;
  std::vector<std::string> warnings;
};
struct PostCheckResult {
  bool matched = false;
  std::string status;
  std::string summary;
  std::vector<std::string> issues;
  std::vector<std::string> warnings;
};

struct Store {
  fs::path root;
  explicit Store(fs::path path);

  void init();
  bool initialized() const;
  Json metadata() const;
  std::string putBlob(View data);
  bool hasBlob(std::string_view sha) const;
  Bytes readBlob(std::string_view sha) const;
  fs::path blobPath(std::string_view sha) const;

  bool boardExists(std::string_view cobba) const;
  Json board(std::string_view cobba) const;
  const Model& boardModel(std::string_view owner, const Model* fitted = nullptr) const;
  std::vector<std::string> boards() const;
  Json ensureBoard(std::string_view cobba, std::string_view model,
                   std::string_view product, std::string_view source);
  void saveBoard(std::string_view cobba, const Json& profile);
  std::vector<IdentityRecord> identities(std::string_view owner) const;
  void deleteIdentity(std::string_view owner, const IdentityRecord& expected);
  IdentityRecord boardIdentity(std::string_view cobba) const;
  std::string addIdentity(std::string_view cobba, IdentityRecord record);
  std::vector<SnapshotRecord> snapshots(std::string_view owner) const;
  SnapshotRecord snapshot(std::string_view owner, std::string_view id) const;
  Bytes readSnapshot(const SnapshotRecord& snapshot) const;
  std::vector<Json> history(std::string_view owner) const;
  std::string addBoardSnapshot(std::string_view cobba, SnapshotRecord record,
                               const std::vector<SnapshotInput>& inputs);

  std::vector<Json> recoveries() const;
  Json recovery(std::string_view id) const;
  std::string createRecovery(std::string_view model, std::string_view product,
                             std::string_view chip, std::string_view asic,
                             std::string_view notes);
  std::string addRecoveryIdentity(std::string_view id, IdentityRecord record);
  std::string addRecoverySnapshot(std::string_view id, SnapshotRecord record,
                                  const std::vector<SnapshotInput>& inputs);
  void bindRecovery(std::string_view id, std::string_view cobba);

  std::vector<Json> recipes() const;
  Json recipe(std::string_view id) const;
  std::string addRecipe(std::string_view type, const Json& recipe,
                        const std::vector<SnapshotInput>& inputs);
  Json storeSummary() const;
  Json preferences() const;
  void savePreferences(const Json& value) const;
  void addBoardEvent(std::string_view cobba, Json event) const;
  void addRecoveryEvent(std::string_view id, Json event) const;

 private:
  fs::path ownerDir(std::string_view owner) const;
  fs::path boardDir(std::string_view cobba) const;
  fs::path recoveryDir(std::string_view id) const;
  std::string uniqueId(const fs::path& dir, std::string_view prefix) const;
  void addHistory(const fs::path& ownerDir, Json event) const;
  std::string addIdentityIn(const fs::path& ownerDir, IdentityRecord record);
  std::string addSnapshotIn(const fs::path& ownerDir, SnapshotRecord record,
                            const std::vector<SnapshotInput>& inputs);
  void writeJson(const fs::path& path, const Json& value) const;
};

fs::path defaultStoreRoot();
std::string normalizeCobba(std::string_view text);
BoardImportResult importBoardAsset(Store& store, const fs::path& path,
                                   const BoardImportOptions& options);
// Create or update a COBBA-keyed board workspace without requiring a backup
// snapshot. Used after identify when only COBBA and optional identity fields
// are available; the operator can flash or back up next.
HandsetProfileResult ensureHandsetProfile(Store& store, const BoardImportOptions& options);
void appendFiascoMetadata(Json& parts, const Model* model, const std::string& name, View data);
LibraryImportResult importLibraryAsset(Store& store, const fs::path& path,
                                       const LibraryImportOptions& options);
int repairLibraryModels(Store& store);
struct ServiceResult;
// Record a live MBUS/FBUS service read under the board keyed by its COBBA ID,
// or as an unbound recovery record when the MSID/COBBA was unavailable.
// A missing or invalid primary IMEI returns an empty owner and saves nothing.
std::string recordServiceIdentity(Store& store, const ServiceResult& result, const Model& model,
                                  std::string_view bus, std::string_view label = {});
bool isProfileBundlePath(const fs::path& path);
void exportProfileBundle(const Store& store, std::string_view owner, const fs::path& output,
                         bool redacted = false);
BundleImportResult importProfileBundle(Store& store, const fs::path& input);
BundleTreeResult importBundleTree(Store& store, const fs::path& input,
                                  const Model* model = nullptr,
                                  const std::function<void(std::string_view, uint32_t,
                                                           uint32_t)>& progress = {});
struct ComposeOptions {
  const Model* fitted = nullptr;
  bool fixChecksums = false, allowChecksumMismatch = false;
  bool stageForReview = false;
  std::string_view flashCrcOverride{}, flashRecipeId{}, sourceSnapshot{};
  std::string_view fiascoScope = "program", fiascoPack{}, fiascoVersion{};
  std::string_view eepromChoice = "none";
  ProgramBounds bounds{};
};
ComposeResult composeBoardRecipe(Store& store, std::string_view owner,
                                 std::string_view recipeId, const fs::path& output,
                                 const ComposeOptions& options = {});
std::string findBoardByHandsetDigest(const Store& store, std::string_view handsetDigest);
std::string recordPrewriteSnapshot(Store& store, std::string_view owner, const Model& model,
                                   View data, std::string_view trust,
                                   const std::string& source, std::string_view notes = {});
struct WriteRecord {
  std::string mode, targetPath, targetSha;
  fs::path readback, journal;
  WriteVerification verification = WriteVerification::None;
  std::string recipe, identityRevision;
  bool allowIdentityChange = false;
  std::vector<std::string> warnings;
  std::string prewriteSnapshot, backupPath, backupDigest;
  uint32_t programEnd = 0;  // Exclusive CPU boundary for a custom program.
  const Chip* chip = nullptr;
  uint8_t asic = 0;
  bool emulated = false;
};
// Return the new readback snapshot ID, or empty for a loader-only check.
std::string recordWriteResult(Store& store, std::string_view owner, const Model& model,
                              const WriteRecord& write);
std::string verifiedWriteFlashCrc(const Store& store, std::string_view owner);
PostCheckResult postBootCheck(Store& store, std::string_view owner, const Model& model,
                              const std::string& port, Power power, std::string_view bus,
                              const Observer& obs);
Json annotateRecipe(Store& store, std::string_view id, const Json& updates);
std::string linkRecipeToFlash(Store& store, std::string_view eepromRecipe,
                              std::string_view flashRecipe);
}  // namespace dct3
