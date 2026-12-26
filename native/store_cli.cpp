// CLI presentation for the offline store and board service commands.
#include "store.hpp"
#include "app.hpp"
#include <algorithm>
#include <sstream>

namespace dct3 {
namespace {
std::string jsonValueTextForStore(const Json& v) {
  if (v.isString()) return v.asString();
  if (v.isBool()) return v.asBool() ? "true" : "false";
  if (v.isNumber()) return std::to_string(v.asInt());
  if (v.isArray()) {
    std::string out;
    for (const auto& x : v.array()) {
      if (!out.empty()) out += ", ";
      out += jsonValueTextForStore(x);
    }
    return out;
  }
  return {};
}
}  // namespace
void storeCommand(const Options& o, const Observer& obs) {
  Store store(o.storeRoot.empty() ? defaultStoreRoot() : o.storeRoot);
  if (o.command == "store") {
    if (o.storeAction == "init") {
      store.init();
      obs.say("Store ready  " + pathText(store.root));
      obs.say("Schema " + std::to_string(StoreSchemaVersion));
      return;
    }
    require(store.initialized(), "No store at " + pathText(store.root) +
                                     ". Run 'dct3 store init [--store PATH]'");
    if (o.storeAction == "info") {
      auto s = store.storeSummary();
      obs.say("Store  " + s["root"].asString());
      obs.say("Schema " + std::to_string(s["schema"].asInt()) + "  Boards " +
              std::to_string(s["boards"].asInt()) + "  Recoveries " +
              std::to_string(s["recoveries"].asInt()) + " awaiting COBBA  Recipes " +
              std::to_string(s["recipes"].asInt()) + "  Blobs " +
              std::to_string(s["blobs"].asInt()));
      return;
    }
    throw Error("Choose store init or store info");
  }
  require(store.initialized(), "No store at " + pathText(store.root) +
                                   ". Run 'dct3 store init [--store PATH]'");
  if (o.command == "board") {
    if (o.boardAction == "list") {
      require(o.files.empty(), "board list takes no positional arguments");
      for (const auto& cobba : store.boards()) {
        auto p = store.board(cobba);
        auto hw = p["hardware"];
        obs.say(cobba + "  " + hw["model"].stringOr() + "  " + hw["product"].stringOr() +
                "  snapshots " + std::to_string(store.snapshots(cobba).size()) + "  identities " +
                std::to_string(store.identities(cobba).size()));
      }
      for (const auto& r : store.recoveries()) {
        if (r["status"].stringOr() != "awaiting-cobba") continue;
        auto hw = r["hardware"];
        obs.say(r["id"].asString() + "  UNBOUND  " + hw["model"].stringOr() + "  " +
                hw["product"].stringOr());
      }
      return;
    }
    if (o.boardAction == "show") {
      require(o.files.size() == 1, "Use board show COBBA_OR_RECOVERY");
      std::string key = o.files.front().string();
      if (store.boardExists(key)) {
        auto p = store.board(key);
        auto hw = p["hardware"];
        obs.say("Board " + normalizeCobba(key) + "  " + hw["model"].stringOr() + "  " +
                hw["product"].stringOr() + "  status " + p["status"].stringOr());
        if (p.contains("labels") && p["labels"].isArray())
          for (const auto& l : p["labels"].array())
            obs.say("Label  " + l.stringOr());
        for (const auto& rec : store.identities(key)) {
          std::string line = "Identity " + rec.id + "  " + rec.source + "  status " + rec.status;
          if (!rec.imei.empty()) line += "  IMEI " + rec.imei;
          if (!rec.originalImei.empty()) line += "  original " + rec.originalImei;
          if (!rec.cobba.empty()) line += "  COBBA " + rec.cobba;
          if (!rec.msid.empty()) line += "  MSID " + rec.msid;
          if (!rec.flashCrc.empty()) line += "  flash " + rec.flashCrc;
          if (!rec.seccode.empty()) line += "  code " + rec.seccode;
          if (!rec.serial.empty()) line += "  serial " + rec.serial;
          obs.say(line);
        }
        for (const auto& s : store.snapshots(key))
          obs.say("Snapshot " + s.id + "  " + s.kind + "  " + s.trust + "  " + s.model + "  " +
                  s.digest);
      } else {
        auto r = store.recovery(key);
        auto hw = r["hardware"];
        obs.say("Recovery " + r["id"].asString() + "  status " + r["status"].stringOr() + "  " +
                hw["model"].stringOr() + "  " + hw["product"].stringOr());
        for (const auto& s : store.snapshots(key))
          obs.say("Snapshot " + s.id + "  " + s.kind + "  " + s.trust + "  " + s.model + "  " +
                  s.digest);
      }
      return;
    }
    if (o.boardAction == "identity-diff") {
      require(o.files.size() == 3,
              "Use board identity-diff COBBA BEFORE_REV AFTER_REV");
      auto owner = normalizeCobba(o.files[0].string());
      require(store.boardExists(owner), "Unknown board profile " + owner);
      auto findRev = [&](const fs::path& id) {
        auto wanted = pathText(id);
        for (const auto& r : store.identities(owner))
          if (r.id == wanted) return r;
        throw Error("Unknown identity revision " + wanted + " on board " + owner);
      };
      auto before = findRev(o.files[1]);
      auto after = findRev(o.files[2]);
      auto diff = diffIdentities(before, after);
      obs.say("Identity diff " + owner + "  " + before.id + " -> " + after.id);
      obs.say(diff.summary);
      auto show = [&](const char* kind, const std::vector<IdentityFieldDiff>& rows) {
        for (const auto& f : rows)
          obs.say("  " + std::string(kind) + " " + f.name + ": " +
                  (f.before.empty() ? "(unset)" : f.before) + " -> " +
                  (f.after.empty() ? "(unset)" : f.after) +
                  (f.changed ? "  changed" : "  unchanged"));
      };
      show("field", diff.fields);
      show("provenance", diff.provenance);
      return;
    }
    if (o.boardAction == "import") {
      BoardImportOptions opt;
      opt.cobba = o.cobba;
      opt.label = o.label;
      opt.imei = o.imei;
      opt.originalImei = o.originalImei;
      opt.msid = o.msid;
      opt.flashCrc = o.flashCrc;
      opt.seccode = o.seccode;
      opt.serial = o.serial;
      opt.simlock = o.simlockState;
      opt.source = o.sourceKind.empty() ? "user-asserted" : o.sourceKind;
      opt.model = o.request.model;
      fs::path path;
      if (!o.source.empty() && !o.eeprom.empty())
        throw Error("Use either --base or --eeprom for one board import");
      if (!o.source.empty())
        path = o.source;
      else if (!o.eeprom.empty()) {
        path = o.eeprom;
        opt.eeprom = true;
      } else if (o.files.size() == 1)
        path = o.files.front();
      else
        throw Error("Supply --base FILE|DIR, --eeprom FILE|DIR or one image");
      if (o.files.size() > 1) throw Error("Board import takes one input");
      if (o.request.model && o.eeprom.empty() && !o.source.empty())
        opt.model = o.request.model;
      auto result = importBoardAsset(store, path, opt);
      if (result.detected.contains("identity_conflict"))
        obs.say("WARNING   The image identity differs. Skipped automatic identity import.");
      if (result.bound) {
        obs.say("Imported snapshot " + result.snapshot + " into board " + result.board + " (" +
                result.kind + ", " + result.trust + ")");
      } else {
        obs.say("Imported unbound recovery " + result.recovery + " snapshot " + result.snapshot +
                " (" + result.kind + ", " + result.trust + ")");
      }
      if (!result.identity.empty()) obs.say("Identity revision " + result.identity);
      return;
    }
    if (o.boardAction == "identity") {
      require(o.files.size() == 1, "Use board identity COBBA_OR_RECOVERY --imei ...");
      auto key = o.files.front().string();
      bool bound = store.boardExists(key);
      if (!bound && !fs::is_regular_file(store.root / "recovery" / key / "recovery.json"))
        throw Error("Unknown board or recovery record " + key);
      IdentityRecord r;
      r.label = o.label;
      r.cobba = bound ? normalizeCobba(key) : o.cobba;
      if (!r.cobba.empty()) r.cobba = normalizeCobba(r.cobba);
      r.imei = o.imei;
      r.originalImei = o.originalImei;
      r.msid = o.msid;
      r.flashCrc = o.flashCrc;
      r.seccode = o.seccode;
      r.serial = o.serial;
      r.simlock = o.simlockState;
      r.source = o.sourceKind.empty() ? "user-asserted" : o.sourceKind;
      bool any = !r.imei.empty() || !r.originalImei.empty() || !r.cobba.empty() ||
                 !r.msid.empty() || !r.flashCrc.empty() || !r.seccode.empty() ||
                 !r.serial.empty() || !r.simlock.empty();
      require(any, "Supply identity fields such as --imei, --original-imei, --msid or --cobba");
      r.status = r.imei.empty() ? "partial" : "partial";
      for (const auto& [name, value] : std::vector<std::pair<const char*, std::string>>{
               {"imei", r.imei}, {"original_imei", r.originalImei}, {"cobba", r.cobba},
               {"msid", r.msid}, {"flash_crc", r.flashCrc}, {"seccode", r.seccode},
               {"serial", r.serial}, {"simlock", r.simlock}})
        if (!value.empty()) r.provenance[name] = r.source;
      auto id = bound ? store.addIdentity(key, r) : store.addRecoveryIdentity(key, r);
      obs.say("Identity revision " + id + " added to " + key + "  source " + r.source);
      return;
    }
    if (o.boardAction == "bind") {
      require(o.files.size() == 1 && !o.cobba.empty(),
              "Use board bind RECOVERY_ID --cobba HEX");
      auto id = o.files.front().string();
      auto cobba = normalizeCobba(o.cobba);
      store.bindRecovery(id, cobba);
      obs.say("Recovery " + id + " bound to board " + cobba);
      return;
    }
    if (o.boardAction == "export") {
      require(o.files.size() == 1 && !o.output.empty(), "Use board export OWNER -o FILE");
      auto owner = o.files.front().string();
      exportProfileBundle(store, owner, o.output, o.redacted);
      obs.say(std::string(o.redacted ? "Exported redacted diagnostic bundle " : "Exported profile ") +
              owner + " to " + pathText(o.output));
      return;
    }
    if (o.boardAction == "import-bundle") {
      require(o.files.size() == 1, "Use board import-bundle BUNDLE|FOLDER");
      auto input = o.files.front();
      if (fs::is_directory(input) || !isProfileBundlePath(input)) {
        auto tree = importBundleTree(store, input, o.request.model);
        for (const auto& c : tree.components) {
          std::string line = c.status + "  " + c.classification + "  " + c.path;
          if (!c.type.empty()) line += "  " + c.type + "/" + c.format;
          if (!c.model.empty()) line += "  model " + c.model;
          if (!c.id.empty()) line += "  " + c.id;
          if (!c.summary.empty()) line += "  " + c.summary;
          obs.say(line);
          for (const auto& warning : c.warnings) obs.say("  WARNING " + warning);
        }
        obs.say(tree.summary);
        return;
      }
      auto result = importProfileBundle(store, input);
      obs.say(std::string(result.merged ? "Merged " : "Imported ") +
              (result.recovery ? "recovery " : "board ") + result.owner + "  snapshots " +
              std::to_string(result.snapshots) + "  identities " +
              std::to_string(result.identities) + "  history " +
              std::to_string(result.history) + "  recipes " +
              std::to_string(result.recipes) + "  blobs " + std::to_string(result.blobs));
      return;
    }
    if (o.boardAction == "postcheck") {
      require(o.files.size() == 1 && !o.request.port.empty(),
              "Use board postcheck OWNER --port PORT --model M");
      auto owner = normalizeCobba(o.files.front().string());
      require(store.boardExists(owner), "Unknown board profile " + owner);
      auto profile = store.board(owner);
      auto modelName = profile["hardware"]["model"].stringOr();
      require(!modelName.empty(), "Board profile has no model");
      const Model& m = modelOf(modelName);
      if (o.request.model) require(o.request.model == &m, "Selected model differs from the board profile");
      auto result = postBootCheck(store, owner, m, o.request.port, o.request.power, o.bus, obs);
      obs.say("Board status " + result.status);
      return;
    }
    if (o.boardAction == "compose") {
      require(o.files.size() == 1 && !o.recipe.empty() && !o.output.empty(),
              "Use board compose COBBA --recipe ID -o FILE");
      auto result = composeBoardRecipe(store, o.files.front().string(), o.recipe, o.output,
          {.fitted = o.request.model, .fixChecksums = o.fixChecksums,
           .allowChecksumMismatch = o.allowChecksumMismatch, .flashCrcOverride = o.flashCrc,
           .flashRecipeId = o.flashRecipe, .sourceSnapshot = o.sourceSnapshot,
           .fiascoScope = o.fiascoScope, .fiascoPack = o.fiascoPack,
           .fiascoVersion = o.fiascoVersion, .eepromChoice = o.eepromRecipe});
      for (const auto& warning : result.warnings) obs.say("WARNING: " + warning);
      obs.say("Composed " + pathText(o.output) + "  from recipe " + result.recipe +
              "  for board " + result.owner + "  identity " + result.identityRevision);
      if (result.donorReplaced) obs.say("Replaced donor identity with board identity");
      obs.say("Snapshot " + result.snapshot);
      return;
    }
    throw Error("Choose board list, show, import, identity, bind, export, import-bundle, compose or postcheck");
  }
  if (o.command == "library") {
    if (o.libraryAction == "list") {
      require(o.files.empty(), "library list takes no positional arguments");
      for (const auto& r : store.recipes()) {
        if (o.request.model && r["model"].stringOr() != "" &&
            lower(r["model"].stringOr()) != lower(o.request.model->name))
          continue;
        if (o.kind != "auto" && r["type"].stringOr() != o.kind) continue;
        obs.say(r["id"].asString() + "  " + r["type"].asString() + "  " +
                r["format"].stringOr() + "  " + r["model"].stringOr() + "  " +
                r["summary"].stringOr() + "  " + r["name"].stringOr());
      }
      return;
    }
    if (o.libraryAction == "show") {
      require(o.files.size() == 1, "Use library show RECIPE_ID");
      auto r = store.recipe(o.files.front().string());
      obs.say("Recipe " + r["id"].asString() + "  " + r["type"].asString() + "  " +
              r["format"].stringOr() + "  " + r["name"].stringOr());
      obs.say(r["summary"].stringOr());
      if (r["model"].stringOr() != "") obs.say("Model  " + r["model"].asString());
      if (!r["notes"].stringOr().empty()) obs.say("Notes  " + r["notes"].asString());
      if (r.contains("tags") && r["tags"].isArray())
        for (const auto& t : r["tags"].array()) obs.say("Tag  " + t.stringOr());
      if (r.contains("files") && r["files"].isArray())
        for (const auto& f : r["files"].array())
          obs.say("File  " + f["name"].stringOr() + "  " + f["sha256"].stringOr());
      for (const auto* section : {"layout", "patch", "validation"}) {
        if (!r.contains(section) || !r[section].isObject()) continue;
        for (const auto& [k, v] : r[section].object()) {
          auto text = jsonValueTextForStore(v);
          if (!text.empty()) obs.say(std::string(section) + " " + k + "=" + text);
        }
      }
      if (r.contains("paired_flash_recipe") && !r["paired_flash_recipe"].stringOr().empty())
        obs.say("Paired flash recipe  " + r["paired_flash_recipe"].asString());
      if (r.contains("detected") && r["detected"].isObject()) {
        for (const auto& [k, v] : r["detected"].object()) {
          if (v.isString()) obs.say(k + "  " + v.asString());
          else if (v.isBool()) obs.say(k + "  " + std::string(v.asBool() ? "true" : "false"));
          else if (v.isNumber()) obs.say(k + "  " + std::to_string(v.asInt()));
          else if (v.isArray()) {
            for (const auto& x : v.array())
              if (x.isString()) obs.say(k + "  " + x.asString());
          }
        }
      }
      return;
    }
    if (o.libraryAction == "import") {
      require(!o.files.empty(), "Supply one or more firmware/EEPROM files or FIASCO folders");
      LibraryImportOptions opt;
      opt.model = o.request.model;
      opt.kind = o.kind.empty() ? "auto" : o.kind;
      opt.name = o.name;
      opt.tag = o.tag;
      opt.notes = o.notes;
      for (const auto& path : o.files) {
        auto r = importLibraryAsset(store, path, opt);
        obs.say((r.existing ? "Existing recipe " : "Imported recipe ") + r.id + "  " + r.type +
                "  " + r.format + "  " + r.summary);
      }
      return;
    }
    if (o.libraryAction == "annotate") {
      require(o.files.size() == 1, "Use library annotate RECIPE_ID ...");
      Json updates = Json::makeObject();
      auto parseKv = [](const std::string& text) {
        Json obj = Json::makeObject();
        std::istringstream in(text);
        std::string item;
        while (std::getline(in, item, ',')) {
          auto eq = item.find('=');
          require(eq != std::string::npos && eq > 0 && eq + 1 < item.size(),
                  "Expected key=value in " + item);
          auto key = item.substr(0, eq), value = item.substr(eq + 1);
          if (value == "true") obj[key] = true;
          else if (value == "false") obj[key] = false;
          else obj[key] = value;
        }
        return obj;
      };
      if (!o.annotationLayout.empty()) updates["layout"] = parseKv(o.annotationLayout);
      if (!o.annotationPatch.empty()) updates["patch"] = parseKv(o.annotationPatch);
      if (!o.annotationValidation.empty())
        updates["validation"] = parseKv(o.annotationValidation);
      if (o.annotationLayout.empty() && o.annotationPatch.empty() && o.annotationValidation.empty())
        throw Error("Supply --layout, --patch or --validation key=value");
      auto updated = annotateRecipe(store, o.files.front().string(), updates);
      obs.say("Updated recipe " + updated["id"].asString() + "  revision " +
              std::to_string(updated["revision"].asInt(1)));
      return;
    }
    if (o.libraryAction == "link") {
      require(o.files.size() == 1 && !o.flashRecipe.empty(),
              "Use library link EEPROM_RECIPE --flash-recipe FIRMWARE_RECIPE");
      auto id = linkRecipeToFlash(store, o.files.front().string(), o.flashRecipe);
      obs.say("Linked EEPROM recipe " + id + " to flash recipe " + o.flashRecipe);
      return;
    }
    if (o.libraryAction == "repair-models") {
      require(o.files.empty(), "library repair-models takes no positional arguments");
      int changed = repairLibraryModels(store);
      obs.say("Reclassified " + std::to_string(changed) + " library recipe" +
              (changed == 1 ? "" : "s") + " by model");
      return;
    }
    throw Error("Choose library import, list, show, annotate, link or repair-models");
  }
}
}  // namespace dct3
