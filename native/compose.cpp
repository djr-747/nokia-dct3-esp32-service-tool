// Build a new target from a stored recipe and a board identity.
#include "store.hpp"
#include "eeprom.hpp"
#include "imagecheck.hpp"
#include "knk.hpp"
#include "provision.hpp"
#include <algorithm>
#include <set>
#include <sstream>

namespace dct3 {
ComposeResult composeBoardRecipe(Store& store, std::string_view ownerText,
                                 std::string_view recipeId, const fs::path& output,
                                 const ComposeOptions& opt) {
  require(store.initialized(), "No store at " + pathText(store.root));
  require(!output.empty() && !fs::exists(output), "Choose a new output image path");
  const auto owner = normalizeCobba(ownerText);
  require(store.boardExists(owner), "Unknown board profile " + owner);
  const Model& m = store.boardModel(owner, opt.fitted);
  opt.bounds.validate(m);
  const auto identity = store.boardIdentity(owner);
  auto recipe = store.recipe(recipeId);
  require(recipe.contains("files") && recipe["files"].isArray() && !recipe["files"].array().empty(),
          "Recipe has no source file");
  Bytes source;
  if (!opt.sourceSnapshot.empty()) {
    const auto snapshot = store.snapshot(owner, opt.sourceSnapshot);
    require(snapshot.model.empty() || &snapshot.profile() == &m,
            "Source snapshot belongs to a different board or flash window");
    source = store.readSnapshot(snapshot);
    require(source.size() == m.size(),
            "Source snapshot size does not match the selected board model");
  } else {
    const auto& file = recipe["files"].array().front();
    source = store.readBlob(file["sha256"].asString());
  }
  ComposeResult result;
  result.owner = owner;
  result.recipe = std::string(recipeId);
  result.identityRevision = identity.id;
  result.sourceSnapshot = std::string(opt.sourceSnapshot);
  if (!opt.sourceSnapshot.empty())
    result.warnings.push_back("Composed from board snapshot " + std::string(opt.sourceSnapshot));
  if (recipe.contains("detected") && recipe["detected"].isObject()) {
    auto& det = recipe["detected"];
    if (det.contains("donor_imei")) result.donorImei = det["donor_imei"].stringOr();
  }
  if (!opt.stageForReview && !result.donorImei.empty() && result.donorImei != identity.imei) {
    result.donorReplaced = true;
    result.warnings.push_back("Recipe donor IMEI " + result.donorImei +
                              " replaced with board identity IMEI " + identity.imei);
  }
  const std::string recipeModel = recipe["model"].stringOr();
  if (!recipeModel.empty() && lower(recipeModel) != lower(m.name))
    result.warnings.push_back("Recipe model " + recipeModel + " differs from board model " +
                              std::string(m.name) + ". Check the EEPROM layout before writing.");
  std::string format = recipe["format"].stringOr();
  std::array<uint8_t, 4> flashCrc{};
  bool haveSeed = false;
  if (!opt.flashCrcOverride.empty()) {
    auto v = decode(opt.flashCrcOverride);
    require(v.size() == 4, "Flash CRC/seed must be four bytes");
    std::copy(v.begin(), v.end(), flashCrc.begin());
    haveSeed = true;
  }
  std::string seccode = identity.seccode.empty() ? "12345" : identity.seccode;
  auto seedFromFlashRecipe = [&](std::string_view rid) {
    require(!rid.empty(), "Flash recipe ID is empty");
    auto fr = store.recipe(rid);
    require(fr["type"].stringOr() == "firmware", "Paired flash recipe is not firmware");
    if (fr.contains("patch") && fr["patch"].isObject() &&
        fr["patch"].contains("kill_faid_check") && fr["patch"]["kill_faid_check"].asBool()) {
      std::copy(KilledFaidFlashSeed.begin(), KilledFaidFlashSeed.end(), flashCrc.begin());
      haveSeed = true;
      result.warnings.push_back("Paired flash recipe " + std::string(rid) +
                                " has NokiX kill_faid_check: seed DEADFA1D");
      return;
    }
    if (fr.contains("flash_seed") && fr["flash_seed"].isString()) {
      auto v = decode(fr["flash_seed"].asString());
      if (v.size() == 4) {
        std::copy(v.begin(), v.end(), flashCrc.begin());
        haveSeed = true;
        result.warnings.push_back("Paired flash recipe " + std::string(rid) +
                                  " supplies flash seed " + fr["flash_seed"].asString());
        return;
      }
    }
    if (fr.contains("files") && fr["files"].isArray() && !fr["files"].array().empty()) {
      auto bytes = store.readBlob(fr["files"].array().front()["sha256"].asString());
      if (fr["format"].stringOr() == "knk" && hasKnkHeader(bytes)) bytes = parseKnk(bytes).data;
      if (bytes.size() == m.size()) {
        if (auto seed = readImageFlashSeed(m, bytes, opt.bounds.end)) {
          flashCrc = *seed;
          haveSeed = true;
          result.warnings.push_back("Paired flash recipe " + std::string(rid) +
                                    " supplies PPM-end flash seed " + encode(flashCrc));
          return;
        }
      }
    }
    result.warnings.push_back("Paired flash recipe " + std::string(rid) +
                              " has no usable flash seed");
  };
  if (recipe["type"].stringOr() == "eeprom" || format == "external-eeprom") {
    require(m.board.i2c.kib, "Board has no external EEPROM profile");
    require(source.size() == m.board.i2c.bytes(), "Recipe EEPROM image size differs from board");
    if (!haveSeed) {
      std::string paired = opt.flashRecipeId.empty()
                               ? (recipe.contains("paired_flash_recipe")
                                      ? recipe["paired_flash_recipe"].stringOr()
                                      : std::string())
                               : std::string(opt.flashRecipeId);
      if (!paired.empty()) seedFromFlashRecipe(paired);
    }
    if (!haveSeed && recipe.contains("detected") && recipe["detected"].isObject() &&
        recipe["detected"].contains("flash_seed")) {
      auto v = decode(recipe["detected"]["flash_seed"].stringOr());
      if (v.size() == 4) {
        std::copy(v.begin(), v.end(), flashCrc.begin());
        haveSeed = true;
      }
    }
    if (!haveSeed && recipe.contains("flash_seed")) {
      auto v = decode(recipe["flash_seed"].stringOr());
      require(v.size() == 4, "Recipe flash_seed must be four bytes");
      std::copy(v.begin(), v.end(), flashCrc.begin());
      haveSeed = true;
    }
    if (!haveSeed) {
      result.warnings.push_back("No flash seed supplied; using the model default for external EEPROM");
    }
    require(!identity.imei.empty(), "Add an identity revision with a valid IMEI before composing");
    auto id = buildIdentity(m, identity.imei, decode(owner),
                            haveSeed ? std::optional<View>(View(flashCrc.data(), flashCrc.size()))
                                     : std::nullopt,
                            std::nullopt, false);
    provisionEeprom(source, m, id, seccode);
    auto checked = checkEeprom(m, source);
    require(checked.changes == 0, "Composed EEPROM failed its checksum validation");
    saveNew(output, source);
  } else {
    bool fiascoProgramOnly = false;
    if (format == "fiasco" || format == "fiasco-folder") {
      std::vector<std::pair<std::string, Bytes>> blobs;
      for (const auto& f : recipe["files"].array())
        blobs.push_back({f["name"].stringOr(), store.readBlob(f["sha256"].asString())});
      auto inventory = scanFiascoComponents(&m, blobs);
      for (const auto& warning : inventory.warnings) result.warnings.push_back(warning);
      std::vector<const FiascoComponent*> mcus, ppms, eeproms;
      for (const auto& c : inventory.components) {
        if (c.kind == "mcu") mcus.push_back(&c);
        else if (c.kind == "ppm") ppms.push_back(&c);
        else if (c.kind == "eeprom") eeproms.push_back(&c);
      }
      std::string scope = lower(std::string(opt.fiascoScope.empty() ? "program" : opt.fiascoScope));
      if (scope == "mcu+ppm") scope = "program";
      require(scope == "program" || scope == "mcu" || scope == "ppm",
              "FIASCO scope must be mcu, ppm or program (MCU + PPM)");
      auto normVer = [](std::string v) {
        v = lower(std::move(v));
        if (v.starts_with("v")) v.erase(0, 1);
        if (v.size() > 4 && v[0] == '0') v.erase(0, 1);
        return v;
      };
      const FiascoComponent* mcu = nullptr;
      const FiascoComponent* ppm = nullptr;
      if (scope == "program" || scope == "ppm") {
        require(!ppms.empty(), "FIASCO recipe has no PPM package");
        std::vector<const FiascoComponent*> candidates;
        for (const auto* p : ppms) {
          if (!opt.fiascoPack.empty() && lower(p->pack) != lower(std::string(opt.fiascoPack))) continue;
          if (!opt.fiascoVersion.empty() && normVer(p->version) != normVer(std::string(opt.fiascoVersion)))
            continue;
          candidates.push_back(p);
        }
        if (opt.fiascoPack.empty() && candidates.size() > 1) {
          std::set<std::string> packs;
          for (const auto* p : candidates)
            packs.insert(p->pack.empty() ? "(unnamed)" : p->pack);
          if (packs.size() > 1) {
            std::string list;
            for (const auto& p : packs) list += (list.empty() ? "" : ", ") + p;
            throw Error("Choose a FIASCO PPM pack with --fiasco-pack: " + list);
          }
        }
        require(!candidates.empty(), "FIASCO PPM package " +
                                         (opt.fiascoPack.empty() ? std::string("(requested)")
                                                             : std::string(opt.fiascoPack)) +
                                         " was not found in this recipe");
        std::set<std::string> versions;
        for (const auto* p : candidates) versions.insert(p->version);
        if (candidates.size() > 1 && versions.size() > 1)
          require(!opt.fiascoVersion.empty(),
                  "Multiple FIASCO PPM versions; choose --fiasco-version and --fiasco-pack");
        require(candidates.size() == 1, "Ambiguous FIASCO PPM selection");
        ppm = candidates.front();
      }
      if (scope == "program" || scope == "mcu") {
        require(!mcus.empty(), "FIASCO recipe has no MCU component");
        std::vector<const FiascoComponent*> candidates;
        for (const auto* c : mcus) {
          if (ppm && (c->product != ppm->product || c->version != ppm->version)) continue;
          if (!opt.fiascoVersion.empty() && normVer(c->version) != normVer(std::string(opt.fiascoVersion)))
            continue;
          candidates.push_back(c);
        }
        require(!candidates.empty(),
                "FIASCO recipe has no MCU matching the selected PPM version");
        if (candidates.size() > 1) {
          std::set<std::string> versions;
          for (const auto* c : candidates) versions.insert(c->version);
          if (versions.size() > 1 && opt.fiascoVersion.empty())
            throw Error("Multiple FIASCO MCU versions; choose --fiasco-version");
        }
        mcu = candidates.front();
      }
      source.assign(m.size(), 0xFF);
      std::vector<std::pair<uint32_t, uint32_t>> placed;
      auto overlayRecords = [&](const FiascoComponent& comp, bool settingsAllowed) {
        for (const auto& span : unpack(View(comp.data))) {
          require(span.start >= Base && span.end() <= m.end(),
                  "FIASCO component lies outside flash capacity");
          if (!settingsAllowed)
            require(span.start >= opt.bounds.first() && span.end() <= opt.bounds.limit(m),
                    "FIASCO component exceeds the selected program area. Check Flash layout.");
          for (const auto& [lo, hi] : placed)
            require(span.end() <= lo || span.start >= hi, "Overlapping FIASCO components");
          placed.push_back({span.start, span.end()});
          std::copy(span.data.begin(), span.data.end(), source.begin() + (span.start - Base));
        }
      };
      auto componentText = [](const FiascoComponent& c) {
        std::string out = "v" + c.version;
        if (!c.pack.empty()) out += "  pack " + c.pack;
        if (!c.product.empty()) out += "  " + c.product;
        if (c.address) out += "  " + hex(c.address);
        if (!c.source.empty()) out += "  [" + c.source + "]";
        return out;
      };
      if (mcu) {
        overlayRecords(*mcu, false);
        result.warnings.push_back("FIASCO MCU " + componentText(*mcu));
      }
      if (ppm) {
        overlayRecords(*ppm, false);
        result.warnings.push_back("FIASCO PPM " + componentText(*ppm));
      }
      std::string choice = opt.eepromChoice.empty() ? std::string("none") : std::string(opt.eepromChoice);
      bool includeEeprom = lower(choice) != "none";
      if (includeEeprom) {
        require(scope == "program", "EEPROM can only be combined with MCU + PPM");
        if (lower(choice).starts_with("fiasco")) {
          require(!eeproms.empty(), "FIASCO recipe has no EEPROM component");
          size_t index = 0;
          auto colon = choice.find(':');
          if (colon != std::string::npos) {
            require(choice.find_first_not_of("0123456789", colon + 1) == std::string::npos &&
                        colon + 1 < choice.size(),
                    "Invalid FIASCO EEPROM selection");
            index = size_t(number(choice.substr(colon + 1)));
          }
          require(index < eeproms.size(), "FIASCO EEPROM selection is out of range");
          overlayRecords(*eeproms[index], true);
          result.warnings.push_back("FIASCO EEPROM " + componentText(*eeproms[index]));
        } else {
          auto er = store.recipe(choice);
          require(er["type"].stringOr() == "eeprom",
                  "Selected EEPROM recipe is not in the EEPROM library");
          require(er["format"].stringOr() == "in-flash-nvram",
                  "Select an in-flash NVRAM/EEPROM recipe for FIASCO composition");
          require(er.contains("files") && er["files"].isArray() &&
                      !er["files"].array().empty(),
                  "EEPROM recipe has no source file");
          auto ee = store.readBlob(er["files"].array().front()["sha256"].asString());
          require(m.settings, "Board has no in-flash EEPROM partition");
          overlaySettings(m, source, ee.size() == m.size() ? View(ee).subspan(m.settings - Base)
                                                            : View(ee));
          result.warnings.push_back("Library EEPROM " + choice + "  " + er["name"].stringOr());
        }
        result.writeScope = "full";
        format = "flat-nor";
      } else {
        fiascoProgramOnly = true;
        result.writeScope = scope == "mcu" ? "mcu" : scope == "ppm" ? "ppm" : "program";
        result.warnings.push_back(
            "No EEPROM selected; write scope " + result.writeScope +
            " preserves the handset settings partition");
      }
    }
    if (!fiascoProgramOnly) {
      require(m.settings, "This handset has external EEPROM. Open the original program image.");
      require(format == "flat-nor" || format == "flat" || format == "knk",
              "Recipe composition supports flat NOR, KNK, FIASCO and external EEPROM images");
      if (format == "knk") {
        require(hasKnkHeader(source), "KNK recipe lost its header");
        source = parseKnk(source).data;
      }
      require(source.size() == m.size(), "Recipe image size differs from the selected board");
      const auto& fields = settingsProfile(m, source);
      if (&fields != &m)
        result.warnings.push_back(std::string("EEPROM record layout  ") + fields.product);
      // Staging a full library image must not silently substitute an identity
      // or record a provisioned snapshot before the operator has reviewed it.
      if (opt.stageForReview) {
        result.writeScope = "full";
        result.identityRevision.clear();
        saveNew(output, source);
        return result;
      }
      ImageReport report;
      try {
        report = analyzeImage(m, source);
      } catch (const Error& e) {
        throw Error(std::string("Recipe image is not recognised for ") + m.name + ": " + e.what());
      }
      auto issues = imageChecksumMismatches(report);
      if (!issues.empty() && opt.fixChecksums) {
        ImageRepairOptions repair;
        repair.checksums = true;
        auto fixed = repairImage(m, source, repair);
        source = std::move(fixed.data);
        report = std::move(fixed.after);
        issues = imageChecksumMismatches(report);
      }
      if (!issues.empty() && !opt.allowChecksumMismatch)
        throw Error("Recipe image has a checksum mismatch: " + issues.front() +
                    ". Use --fix-checksums or --allow-checksum-mismatch.");
      const bool patchKillFaid =
          recipe.contains("patch") && recipe["patch"].isObject() &&
          recipe["patch"].contains("kill_faid_check") && recipe["patch"]["kill_faid_check"].asBool();
      if (!haveSeed && (report.faidCheckKilled || patchKillFaid)) {
        flashCrc = KilledFaidFlashSeed;
        haveSeed = true;
        result.warnings.push_back(std::string("NokiX kill_faid_check ") +
                                  (report.faidCheckKilled ? "detected" : "patch metadata") +
                                  ": flash seed DEADFA1D");
      }
      if (!haveSeed) {
        if (auto seed = imageFlashSeed(m, source, report, opt.bounds.end)) {
          flashCrc = *seed;
          haveSeed = true;
        }
      }
      if (!haveSeed) {
        result.warnings.push_back("No PPM-end flash seed found; using the model default");
      }
      require(!identity.imei.empty(), "Add an identity revision with a valid IMEI before composing");
      auto id = buildIdentity(m, identity.imei, decode(owner),
                              haveSeed ? std::optional<View>(View(flashCrc.data(), flashCrc.size()))
                                       : std::nullopt,
                              std::nullopt, true);
      provisionRom6Image(source, m, id, seccode, identity.serial, identity.originalImei);
      auto after = analyzeImage(m, source);
      auto afterIssues = imageChecksumMismatches(after);
      if (!afterIssues.empty() || !after.ok()) {
        ImageRepairOptions repair;
        repair.checksums = true;
        repair.imeiMirror = true;
        repair.securityCode = true;
        auto fixed = repairImage(m, source, repair);
        source = std::move(fixed.data);
        after = std::move(fixed.after);
        afterIssues = imageChecksumMismatches(after);
      }
      if (!afterIssues.empty())
        throw Error("Composed image failed validation: " + afterIssues.front());
      result.writeScope = "full";
    }
    saveNew(output, source);
  }
  SnapshotRecord snap;
  snap.kind = "composed-target";
  snap.trust = "generated";
  snap.setProfile(m);
  snap.audit = result.writeScope.empty() || result.writeScope == "full"
                   ? "checksums-ok"
                   : "not-run";
  snap.source = result.recipe;
  snap.writeScope = result.writeScope;
  snap.notes = "identity revision " + result.identityRevision;
  snap.digest = hash(source);
  std::vector<SnapshotInput> inputs{{"source", pathText(output.filename()), source}};
  result.snapshot = store.addBoardSnapshot(owner, snap, inputs);
  Json event = Json::makeObject();
  event["type"] = "compose";
  event["recipe"] = result.recipe;
  event["identity_revision"] = result.identityRevision;
  event["snapshot"] = result.snapshot;
  event["output"] = pathText(output);
  if (!result.writeScope.empty()) event["write_scope"] = result.writeScope;
  event["sha256"] = hash(source);
  event["donor_imei"] = result.donorImei;
  event["donor_replaced"] = result.donorReplaced;
  if (!result.sourceSnapshot.empty()) event["source_snapshot"] = result.sourceSnapshot;
  store.addBoardEvent(owner, event);
  auto updated = store.board(owner);
  if (!updated.contains("recipes") || !updated["recipes"].isArray())
    updated["recipes"] = Json::makeArray();
  bool presentRecipe = false;
  for (const auto& r : updated["recipes"].array())
    if (r.isString() && r.asString() == result.recipe) presentRecipe = true;
  if (!presentRecipe) updated["recipes"].push(result.recipe);
  store.saveBoard(owner, updated);
  return result;
}
}  // namespace dct3
