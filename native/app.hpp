#pragma once
#include "link.hpp"

namespace dct3 {
inline constexpr char Version[] = "DCT3 Flasher 0.2.7";
inline constexpr const char* ScopeNames[] = {"program", "mcu", "ppm", "eeprom",
                                             "raw",     "full", "blank"};
inline constexpr const char* ScopeLabels[] = {"MCU + PPM",      "MCU only",     "PPM only",
                                              "EEPROM only",    "Raw at address", "Full flash",
                                              "Erase range"};
inline std::string boardSnapshotReference(std::string_view cobba, std::string_view snapshot) {
  return "board://" + std::string(cobba) + "/" + std::string(snapshot);
}
enum class IdentityRepair { None, FromStore, FaidOnly, SavedEeprom };
struct IdentityReview {
  std::string detail, decision;
  IdentityRepair repair = IdentityRepair::None;
  // Keep the exact assembled input and any replacement only for the current review.
  Bytes target, savedSettings;
  bool canProvision() const { return repair != IdentityRepair::None; }
  void issue(const Observer& obs, const std::string& text) {
    obs.say("WARNING: Identity mismatch: " + text);
    if (!detail.empty()) detail += '\n';
    detail += text;
  }
};
struct IdentityMismatch : Error {
  explicit IdentityMismatch(IdentityReview review)
      : Error("Identity mismatch. " + review.detail +
              " Provision a copy or pass --allow-identity-change to use the image as-is."),
        review(std::move(review)) {}
  IdentityReview review;
};
enum class ServiceOperation { Read, Provision, Wake, PowerOff };
struct Options {
  std::string command = "gui", eepromAction, imageAction, knkAction;
  std::string storeAction, boardAction, libraryAction;
  fs::path storeRoot;
  std::string label, name, kind = "auto", tag, notes, sourceKind = "user-asserted";
  std::string originalImei, simlockState, recipe, flashRecipe, simlockSlot, sourceSnapshot;
  std::string fiascoScope, fiascoPack, fiascoVersion, eepromRecipe;
  std::string annotationLayout, annotationPatch, annotationValidation;
  Request request;
  Target target;
  std::vector<fs::path> files;
  std::string packageCode;
  void choose(const FiascoPackage& p) {
    files = p.files;
    packageCode = p.embedded ? p.pack : "";
  }
  fs::path source, output, snapshot;
  fs::path mcu, ppm, eeprom;
  const Chip* geometry = nullptr;
  std::string approval;
  std::string reviewedSource, identityDecision;
  std::string imei, cobba, msid, flashCrc, seccode, serial;
  std::string bus = "mbus";
  std::string echo = "wire";
  fs::path tty, portLink;
  unsigned pulseMs = 0;
  ServiceOperation service = ServiceOperation::Provision;
  bool detailed = false, stay = false, simlock = false, verifyOnly = false;
  bool resetSettings = true, powerSpecified = false;
  bool compressReadSpecified = false, compressWriteSpecified = false;
  bool imageChecksums = false, imageImei = false, imageSeccode = false, imageClearCounter = false;
  bool fast = false, verify = true, verifySpecified = false;
  bool fixChecksums = false, allowChecksumMismatch = false, knkFull = false;
  bool allowIdentityChange = false, recovery = false, redacted = false, fixSimlock = false;
};
struct Review {
  Pair source;
  bool verified;
  Bytes desired;
  Plan changes;
  std::string digest;
  std::string warning;
  std::vector<std::string> checksumIssues;
  bool checksumKilled = false;
};
struct FastReview {
  const Model* model = nullptr;
  const Chip* chip = nullptr;
  Bytes desired;
  Plan changes;
  std::string digest, warning;
  fs::path backupPath;
  std::optional<Digest> backupDigest;
  uint32_t start = 0, end = 0;
  bool touchesSettings = false, emulated = false;
  bool partial() const { return !backupDigest && !changes.coversFlash(*model); }
  std::vector<std::string> checksumIssues;
  bool checksumKilled = false;
};
Options parse(const std::vector<std::string>& args);
std::string help();
Bytes readBaseImage(const Options& opt);
void reviewSelection(const Options& opt);
void checkTargetIdentity(const Options& opt, View target,
                         std::optional<std::array<uint8_t, 4>> seed, const Observer& obs,
                         bool enforce = true);
Bytes provisionReviewedImage(const Options& opt, const IdentityReview& review);
Review review(const Options& opt, const Observer& obs, bool physical);
FastReview fastReview(const Options& opt, const Observer& obs, const Chip* knownChip = nullptr);
struct CommandResult {
  WriteVerification write = WriteVerification::None;
  std::string capturedBase{}, captureOwner{};
  bool stored = false;
  SettingsReadback settings = SettingsReadback::Unmapped;
};
CommandResult recordCapture(const Options& job, std::string_view serial, const Observer& obs);
CommandResult run(Options opt, const Observer& obs);
void storeCommand(const Options& options, const Observer& obs);
struct ServiceResult;
ServiceResult serviceCommand(const Options& options, const Observer& obs);
std::string cobbaCommand(const Options& options, const Observer& obs);
struct BridgeStatus {
  std::string endpoint;
  uint64_t sent = 0, received = 0;
};
using BridgeUpdate = std::function<void(const BridgeStatus&)>;
void passthrough(const Options& opt, const Observer& obs, const BridgeUpdate& update = {});
int desktop(const Options& opt);
}  // namespace dct3
