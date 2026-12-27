// Compare the final EEPROM bytes with the active handset and this firmware.
// A service read of an older release is not evidence of the new release's FAID.
#include "app.hpp"
#include "imagecheck.hpp"
#include "provision.hpp"
#include "store.hpp"
#include <algorithm>

namespace dct3 {
namespace {
using Seed = std::array<uint8_t, 4>;

IdentityRecord expectedIdentity(const Options& opt) {
  if (opt.cobba.empty() || opt.storeRoot.empty()) return {};
  Store store(opt.storeRoot);
  require(store.initialized(), "No store at " + pathText(store.root));
  auto owner = normalizeCobba(opt.cobba);
  if (!store.boardExists(owner)) return {};
  return store.boardIdentity(owner);
}

std::optional<Seed> targetSeed(const Options& opt, const IdentityRecord& saved,
                               std::optional<Seed> seed) {
  // An EEPROM-only fast write can be reviewed without a program image.
  if (!seed && opt.target.scope == Scope::Eeprom && opt.source.empty() &&
      saved.flashCrc.size() == 8) {
    auto bytes = decode(saved.flashCrc);
    Seed fromPhone{};
    std::copy(bytes.begin(), bytes.end(), fromPhone.begin());
    return fromPhone;
  }
  return seed;
}

// A factory package can contain only PMM or erased settings. Offer the
// handset's complete EEPROM only for its own verified library Base. Never
// manufacture a settings frame or take calibration from a different owner.
void offerSavedEeprom(const Options& opt, const IdentityRecord& saved, View target,
                      IdentityReview& review) {
  const auto& model = *opt.request.model;
  const auto prefix = boardSnapshotReference(saved.cobba, "");
  const auto ref = pathText(opt.source);
  if (!ref.starts_with(prefix)) return;
  Store store(opt.storeRoot);
  const auto snapshot = store.snapshot(saved.cobba, ref.substr(prefix.size()));
  if (snapshot.settings == SettingsReadback::Incomplete ||
      !snapshotUsableAsBase(snapshot) || &snapshot.profile() != &model ||
      snapshot.emulated != emulatorPort(opt.request.port))
    return;
  const auto data = store.readSnapshot(snapshot);
  const auto id = inspectRom6Identity(model, data);
  if (id.imei != saved.imei ||
      (!saved.originalImei.empty() && id.originalOffset &&
       id.originalImei != saved.originalImei) ||
      (!saved.serial.empty() && id.serial != saved.serial))
    return;
  review.savedSettings.assign(data.begin() + (model.settings - Base), data.end());
  review.repair = IdentityRepair::SavedEeprom;
  if (auto warning = settingsLayoutWarning(model, data, target); !warning.empty())
    review.detail += "\n" + warning;
}

std::string decisionKey(const Options& opt, const IdentityRecord& saved, View image) {
  return profileKey(*opt.request.model) + "/" + ScopeNames[int(opt.target.scope)] + "/" +
         saved.cobba + "/" + saved.id + "/" + saved.imei + "/" + saved.originalImei + "/" +
         saved.serial + "/" + saved.flashCrc + "/" + opt.imei + "/" + hash(image);
}
}  // namespace

void checkTargetIdentity(const Options& opt, View target, std::optional<Seed> seed,
                         const Observer& obs, bool enforce) {
  const auto& model = *opt.request.model;
  if (!model.settings) return;
  const auto saved = expectedIdentity(opt);
  if (saved.imei.empty() && opt.imei.empty() && saved.originalImei.empty()) return;
  const auto image = inspectRom6Identity(model, target);
  IdentityReview review;
  auto compare = [&](const std::string& field, const std::string& value,
                     const std::string& expected) {
    if (expected.empty() || value == expected) return;
    review.issue(obs, field + (value.empty() ? " is missing or invalid" : " " + value) +
          ". Expected " + expected + ".");
  };
  compare("IMEI", image.imei, opt.imei.empty() ? saved.imei : opt.imei);
  if (image.originalOffset)
    compare("Original IMEI", image.originalImei, saved.originalImei);
  compare("Device serial", image.serial, saved.serial);
  const bool identifiersMatch = review.detail.empty();

  const auto settings = target.subspan(model.settings - Base);
  uint32_t payload = 0;
  const bool frame = locateRom6Identity(settings, payload);
  seed = targetSeed(opt, saved, seed);
  if (!saved.cobba.empty()) {
    std::array<uint8_t, 12> faid{};
    if (!frame || !resolveRom6Field(settings, payload, 0x14, faid.data(), faid.size())) {
      review.issue(obs, "The EEPROM has no readable FAID.");
    } else {
      try {
        auto actual = decodeFaidFlashCrc(model, faid, decode(saved.cobba));
        if (seed && actual != *seed) review.issue(obs, "FAID does not match the selected firmware.");
        if (!seed) obs.say("No PPM-end flash seed available to check the firmware against FAID.");
      } catch (const Error&) {
        review.issue(obs, "FAID is invalid for this handset.");
      }
    }
  }
  if (review.detail.empty() || !enforce) return;
  review.decision = decisionKey(opt, saved, target);
  if (opt.allowIdentityChange &&
      (opt.identityDecision.empty() || opt.identityDecision == review.decision)) {
    obs.say("WARNING: Keeping the image identity (--allow-identity-change)");
    return;
  }
  if (seed && !saved.imei.empty() && (opt.imei.empty() || opt.imei == saved.imei) &&
      (opt.target.scope == Scope::Full || opt.target.scope == Scope::Eeprom)) {
    if (frame)
      review.repair = identifiersMatch ? IdentityRepair::FaidOnly : IdentityRepair::FromStore;
    else
      offerSavedEeprom(opt, saved, target, review);
    if (review.canProvision()) review.target.assign(target.begin(), target.end());
  }
  throw IdentityMismatch(std::move(review));
}

Bytes provisionReviewedImage(const Options& opt, const IdentityReview& review) {
  const auto& model = *opt.request.model;
  const auto saved = expectedIdentity(opt);
  require(review.canProvision() && model.settings && !saved.imei.empty() &&
              review.decision == decisionKey(opt, saved, review.target),
          "The handset record or target changed. Review the image again.");
  Bytes image = review.target;
  checkSize(model, image);
  if (review.repair == IdentityRepair::SavedEeprom) {
    require(review.savedSettings.size() == model.end() - model.settings,
            "The saved EEPROM does not fit this target.");
    std::copy(review.savedSettings.begin(), review.savedSettings.end(),
              image.begin() + (model.settings - Base));
  }
  ImageReport before;
  try {
    before = analyzeImage(model, image);
  } catch (const Error&) {
    // A custom image can still have an intact EEPROM and a known program boundary.
  }
  const auto seed = targetSeed(opt, saved, imageFlashSeed(model, image, before, opt.target.bounds.end));
  require(seed.has_value(), "Cannot determine the flash seed for this firmware.");
  const auto id = buildIdentity(model, saved.imei, decode(saved.cobba), View(*seed));
  if (review.repair == IdentityRepair::FromStore) {
    // Use the same profile-specific preparation as board compose, including
    // the known stale calibration checksum on a stock settings image.
    provisionRom6Image(image, model, id, saved.seccode, saved.serial, saved.originalImei);
  } else {
    Bytes settings(image.begin() + (model.settings - Base), image.end());
    updateRom6Faid(settings, id);
    std::copy(settings.begin(), settings.end(), image.begin() + (model.settings - Base));
  }
  refreshEepromChecksums(image, before, model.settings);
  Options check = opt;
  check.allowIdentityChange = false;
  checkTargetIdentity(check, image, seed, {});
  return image;
}
}  // namespace dct3
