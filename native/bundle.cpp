// Portable profile bundles and metadata merging.
#include "store.hpp"
#include "store_io.hpp"
#include "zip.hpp"
#include <algorithm>
#include <set>

namespace dct3 {
using namespace store_io;
namespace {
std::string slashPath(const fs::path& p) {
  auto s = pathText(p);
  std::replace(s.begin(), s.end(), '\\', '/');
  return s;
}
bool sameJson(const Json& a, const Json& b) { return a.dump(-1) == b.dump(-1); }
void mergeLabels(Json& target, const Json& incoming) {
  if (!incoming.contains("labels") || !incoming["labels"].isArray()) return;
  if (!target.contains("labels") || !target["labels"].isArray())
    target["labels"] = Json::makeArray();
  for (const auto& label : incoming["labels"].array()) {
    if (!label.isString()) continue;
    bool present = false;
    for (const auto& existing : target["labels"].array())
      if (existing.isString() && existing.asString() == label.asString()) present = true;
    if (!present) target["labels"].push(label.asString());
  }
}
Json mergeObjectMissing(Json kept, const Json& incoming) {
  if (!kept.isObject()) kept = Json::makeObject();
  if (!incoming.isObject()) return kept;
  for (const auto& [key, value] : incoming.object()) {
    if (!kept.contains(key) || kept[key].isNull() ||
        (kept[key].isString() && kept[key].asString().empty()))
      kept[key] = value;
  }
  return kept;
}
bool mergeProfileJson(Json& kept, const Json& incoming) {
  const auto before = kept.dump(-1);
  if (incoming.contains("hardware"))
    kept["hardware"] = mergeObjectMissing(
        kept.contains("hardware") ? kept["hardware"] : Json::makeObject(), incoming["hardware"]);
  mergeLabels(kept, incoming);
  if ((!kept.contains("notes") || kept["notes"].stringOr().empty()) && incoming.contains("notes"))
    kept["notes"] = incoming["notes"].stringOr();
  if (kept.dump(-1) == before) return false;
  kept["updated"] = now();
  return true;
}
}  // namespace

namespace {
bool sensitiveIdentityKey(std::string_view key) {
  return key == "imei" || key == "original_imei" || key == "cobba" || key == "msid" ||
         key == "flash_crc" || key == "seccode" || key == "security_code" ||
         key == "serial" || key == "simlock" || key == "handset" || key == "donor_imei" ||
         key == "donor_original_imei" || key == "donor_security_code";
}
Json redactJson(Json value, const std::string& key = {}) {
  if (value.isString()) {
    if (sensitiveIdentityKey(key) && !value.asString().empty()) return Json("REDACTED");
    return value;
  }
  if (value.isArray()) {
    Json::Array arr;
    for (auto& v : value.array()) arr.push_back(redactJson(std::move(v), key));
    return Json(std::move(arr));
  }
  if (value.isObject()) {
    Json::Object obj;
    for (const auto& [k, v] : value.object()) obj[k] = redactJson(v, k);
    return Json(std::move(obj));
  }
  return value;
}
std::set<std::string> recipeIdsFromProfile(const Json& j) {
  std::set<std::string> out;
  if (j.contains("recipes") && j["recipes"].isArray())
    for (const auto& r : j["recipes"].array())
      if (r.isString() && !r.asString().empty()) out.insert(r.asString());
  return out;
}
}  // namespace

bool isProfileBundlePath(const fs::path& path) {
  if (lower(pathText(path.extension())) == ".dct3profile") return true;
  try {
    auto entries = readZip(readFile(path));
    for (const auto& e : entries)
      if (e.name == "manifest.json") {
        auto j = parseJson(std::string(e.data.begin(), e.data.end()));
        if (j["kind"].stringOr() == "dct3profile") return true;
      }
  } catch (const Error&) {
  }
  return false;
}

void exportProfileBundle(const Store& store, std::string_view ownerText, const fs::path& output,
                         bool redacted) {
  require(store.initialized(), "No store at " + pathText(store.root));
  require(!output.empty() && !fs::exists(output), "Choose a new output bundle path");
  const bool bound = store.boardExists(ownerText);
  const std::string owner = bound ? normalizeCobba(ownerText) : std::string(ownerText);
  fs::path ownerDir = bound ? store.root / "boards" / owner : store.root / "recovery" / owner;
  const auto manifestFile = bound ? ownerDir / "profile.json" : ownerDir / "recovery.json";
  require(fs::is_regular_file(manifestFile), "Unknown board or recovery record " + owner);
  std::vector<ZipEntry> entries;
  std::set<std::string> blobs;
  std::vector<fs::path> files;
  for (const auto& e : fs::recursive_directory_iterator(ownerDir))
    if (e.is_regular_file()) files.push_back(e.path());
  std::sort(files.begin(), files.end());
  const std::string prefix = (bound ? "boards/" : "recovery/") + owner;
  std::set<std::string> referencedRecipes;
  for (const auto& file : files) {
    const auto rel = slashPath(fs::relative(file, ownerDir));
    auto data = readFile(file);
    if (rel.starts_with("snapshots/") && file.extension() == ".json") {
      auto snap = parseJson(std::string(data.begin(), data.end()));
      if (snap.contains("files") && snap["files"].isArray())
        for (const auto& f : snap["files"].array())
          if (f.contains("sha256") && f["sha256"].isString())
            blobs.insert(f["sha256"].asString());
    }
    if (file.extension() == ".json" && (rel == "profile.json" || rel == "recovery.json")) {
      auto j = parseJson(std::string(data.begin(), data.end()));
      for (const auto& id : recipeIdsFromProfile(j)) referencedRecipes.insert(id);
      if (redacted) {
        auto clean = redactJson(j).dump(2);
        data.assign(clean.begin(), clean.end());
      }
    } else if (redacted && file.extension() == ".json") {
      auto clean = redactJson(parseJson(std::string(data.begin(), data.end()))).dump(2);
      data.assign(clean.begin(), clean.end());
    }
    entries.push_back({prefix + "/" + rel, std::move(data)});
  }
  // Include referenced recipe metadata and their source blobs so a board
  // bundle can be composed after moving to another store.
  std::set<std::string> seenRecipes;
  std::vector<std::string> todoRecipes(referencedRecipes.begin(), referencedRecipes.end());
  while (!todoRecipes.empty()) {
    auto id = todoRecipes.back();
    todoRecipes.pop_back();
    if (!seenRecipes.insert(id).second) continue;
    Json recipe;
    try {
      recipe = store.recipe(id);
    } catch (const Error&) {
      continue;
    }
    auto type = recipe["type"].stringOr("firmware");
    if (type != "firmware" && type != "eeprom" && type != "backup") continue;
    if (recipe.contains("files") && recipe["files"].isArray())
      for (const auto& f : recipe["files"].array())
        if (f.contains("sha256") && f["sha256"].isString())
          blobs.insert(f["sha256"].asString());
    if (recipe.contains("paired_flash_recipe") &&
        !recipe["paired_flash_recipe"].stringOr().empty())
      todoRecipes.push_back(recipe["paired_flash_recipe"].asString());
    if (redacted) recipe = redactJson(recipe);
    auto text = recipe.dump(2);
    entries.push_back({"library/" + type + "/" + id + "/recipe.json",
                       Bytes(text.begin(), text.end())});
  }
  if (!redacted)
    for (const auto& sha : blobs) {
      require(store.hasBlob(sha), "Missing store blob " + sha + " for " + owner);
      entries.push_back({"blobs/sha256/" + sha.substr(0, 2) + "/" + sha, store.readBlob(sha)});
    }
  Json manifest = Json::makeObject();
  manifest["schema"] = StoreSchemaVersion;
  manifest["kind"] = "dct3profile";
  manifest["owner"] = owner;
  manifest["owner_type"] = bound ? "board" : "recovery";
  manifest["redacted"] = redacted;
  manifest["created"] = now();
  Json blobList = Json::makeArray();
  if (!redacted)
    for (const auto& sha : blobs) blobList.push(sha);
  manifest["blobs"] = std::move(blobList);
  auto manifestText = manifest.dump(2);
  entries.push_back({"manifest.json", Bytes(manifestText.begin(), manifestText.end())});
  auto archive = makeZip(entries);
  saveNew(output, archive);
}

BundleImportResult importProfileBundle(Store& store, const fs::path& input) {
  require(store.initialized(), "No store at " + pathText(store.root));
  auto archive = readFile(input);
  auto entries = readZip(archive);
  std::map<std::string, Bytes> map;
  for (auto& e : entries) {
    require(map.emplace(e.name, std::move(e.data)).second, "Duplicate bundle entry " + e.name);
  }
  require(map.contains("manifest.json"), "Profile bundle has no manifest.json");
  auto& manifestBytes = map["manifest.json"];
  auto manifest = parseJson(std::string(manifestBytes.begin(), manifestBytes.end()));
  require(manifest.contains("kind") && manifest["kind"].stringOr() == "dct3profile" &&
              manifest.contains("schema") && manifest["schema"].asInt() == StoreSchemaVersion,
          "Unsupported profile bundle manifest");
  if (manifest.contains("redacted") && manifest["redacted"].asBool())
    throw Error("Redacted diagnostic bundle cannot be imported as a profile");
  const auto type = manifest["owner_type"].stringOr();
  require(type == "board" || type == "recovery", "Invalid profile bundle owner type");
  BundleImportResult result;
  result.recovery = type == "recovery";
  result.owner = result.recovery ? manifest["owner"].stringOr() : normalizeCobba(manifest["owner"].asString());
  require(!result.owner.empty(), "Profile bundle has no owner");
  const std::string prefix = (result.recovery ? "recovery/" : "boards/") + result.owner;
  const fs::path ownerDir = result.recovery ? store.root / "recovery" / result.owner
                                            : store.root / "boards" / result.owner;
  const bool existed = result.recovery
                           ? fs::is_regular_file(ownerDir / "recovery.json")
                           : store.boardExists(result.owner);
  result.merged = existed;
  std::set<std::string> listedBlobs;
  if (manifest.contains("blobs") && manifest["blobs"].isArray()) {
    for (const auto& v : manifest["blobs"].array()) {
      require(v.isString(), "Invalid bundle blob list");
      auto sha = v.asString();
      require(validSha(sha) && listedBlobs.insert(sha).second, "Invalid or duplicate bundle blob");
      auto blobName = std::string("blobs/sha256/") + sha.substr(0, 2) + "/" + sha;
      require(map.contains(blobName), "Bundle is missing blob " + sha);
      const auto& data = map[blobName];
      require(hash(data) == sha, "Bundle blob digest mismatch: " + sha);
      bool had = store.hasBlob(sha);
      store.putBlob(data);
      if (!had) ++result.blobs;
    }
  }
  for (const auto& [name, _] : map) {
    if (name == "manifest.json") continue;
    if (name.starts_with("blobs/sha256/")) {
      auto sha = name.substr(name.rfind('/') + 1);
      require(listedBlobs.contains(sha), "Bundle contains an unlisted blob " + sha);
      continue;
    }
    require(name.starts_with(prefix + "/") || name.starts_with("library/firmware/") ||
                name.starts_with("library/eeprom/") || name.starts_with("library/backup/"),
            "Unexpected bundle entry " + name);
  }
  const auto profileName = prefix + (result.recovery ? "/recovery.json" : "/profile.json");
  require(map.contains(profileName), "Profile bundle is missing its profile metadata");
  for (const auto& [name, _] : map)
    if (name.starts_with("library/firmware/") || name.starts_with("library/eeprom/") ||
        name.starts_with("library/backup/")) {
      auto parts = name.substr(std::string("library/").size());
      auto p1 = parts.find('/');
      auto p2 = p1 == std::string::npos ? std::string::npos : parts.find('/', p1 + 1);
      require(p1 != std::string::npos && p2 != std::string::npos &&
                  parts.substr(p2 + 1) == "recipe.json",
              "Unsupported library entry in profile bundle: " + name);
      auto rtype = parts.substr(0, p1);
      auto rid = parts.substr(p1 + 1, p2 - p1 - 1);
      require((rtype == "firmware" || rtype == "eeprom" || rtype == "backup") && !rid.empty() &&
                  rid.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_") ==
                      std::string::npos,
              "Invalid recipe entry in profile bundle: " + name);
      auto incoming = parseJson(std::string(map[name].begin(), map[name].end()));
      require(incoming["id"].stringOr() == rid && incoming["type"].stringOr() == rtype,
              "Recipe metadata does not match bundle path: " + name);
      auto target = store.root / "library" / rtype / rid / "recipe.json";
      if (fs::is_regular_file(target)) {
        auto kept = readJsonFile(target);
        require(sameJson(kept, incoming), "Recipe conflict in profile bundle: " + rid);
      } else {
        if (target.has_parent_path()) fs::create_directories(target.parent_path());
        writeReplace(target, map[name]);
        ++result.recipes;
      }
    }
  for (const auto& [name, data] : map) {
    if (name == "manifest.json" || name.starts_with("blobs/sha256/")) continue;
    if (name.starts_with("library/firmware/") || name.starts_with("library/eeprom/")) continue;
    require(name.starts_with(prefix + "/"), "Unexpected bundle entry " + name);
    const auto rel = name.substr(prefix.size() + 1);
    const bool isProfile = rel == "profile.json" || rel == "recovery.json";
    const bool isIdentity = rel == "identity/revisions.json";
    const bool isSnapshot = rel.starts_with("snapshots/") && rel.ends_with(".json");
    const bool isHistory = rel.starts_with("history/") && rel.ends_with(".json");
    require(isProfile || isIdentity || isSnapshot || isHistory,
            "Unsupported profile bundle metadata entry " + rel);
    const auto target = ownerDir / fromText(rel);
    if (isProfile) {
      require(rel == (result.recovery ? "recovery.json" : "profile.json"),
              "Bundle profile file does not match owner type");
      Json incoming = parseJson(std::string(data.begin(), data.end()));
      if (result.recovery)
        require(incoming["id"].stringOr() == result.owner,
                "Bundle recovery ID does not match its manifest");
      else
        require(normalizeCobba(incoming["cobba"].asString()) == result.owner,
                "Bundle board COBBA does not match its manifest");
      if (!fs::is_regular_file(target)) {
        if (target.has_parent_path()) fs::create_directories(target.parent_path());
        writeReplace(target, data);
      } else {
        auto kept = readJsonFile(target);
        if (!sameJson(kept, incoming) && mergeProfileJson(kept, incoming)) {
          auto text = kept.dump(2);
          writeReplace(target, View(reinterpret_cast<const uint8_t*>(text.data()), text.size()));
        }
      }
    } else if (isIdentity) {
      Json incoming = parseJson(std::string(data.begin(), data.end()));
      Json kept = Json::makeObject();
      if (fs::is_regular_file(target)) kept = readJsonFile(target);
      if (!kept.contains("schema")) kept["schema"] = StoreSchemaVersion;
      if (!kept.contains("revisions") || !kept["revisions"].isArray())
        kept["revisions"] = Json::makeArray();
      std::map<std::string, std::string> existing;
      for (const auto& rev : kept["revisions"].array())
        if (rev.contains("id") && rev["id"].isString())
          existing[rev["id"].asString()] = rev.dump(-1);
      // Deletion is local to this store. Merging an older export should not
      // restore a discarded revision or remove anything in another store.
      std::set<std::string> deleted;
      if (kept.contains("deleted"))
        for (const auto& id : kept["deleted"].array()) deleted.insert(id.asString());
      if (incoming.contains("revisions") && incoming["revisions"].isArray()) {
        for (const auto& rev : incoming["revisions"].array()) {
          require(rev.contains("id") && rev["id"].isString(), "Bundle identity revision has no id");
          auto id = rev["id"].asString();
          if (deleted.contains(id)) continue;
          auto text = rev.dump(-1);
          auto it = existing.find(id);
          if (it != existing.end()) {
            require(it->second == text, "Identity revision conflict for " + id);
            continue;
          }
          existing[id] = text;
          kept["revisions"].push(rev);
          ++result.identities;
        }
      }
      if (target.has_parent_path()) fs::create_directories(target.parent_path());
      auto text = kept.dump(2);
      writeReplace(target, View(reinterpret_cast<const uint8_t*>(text.data()), text.size()));
    } else if (isSnapshot || isHistory) {
      if (fs::is_regular_file(target)) {
        auto kept = readFile(target);
        require(kept.size() == data.size() &&
                    std::equal(kept.begin(), kept.end(), data.begin(), data.end()),
                "Conflicting existing bundle entry " + rel);
      } else {
        if (target.has_parent_path()) fs::create_directories(target.parent_path());
        writeReplace(target, data);
        if (isSnapshot) ++result.snapshots;
        else ++result.history;
      }
    }
  }
  if (fs::is_directory(ownerDir / "snapshots"))
    for (const auto& file : fs::directory_iterator(ownerDir / "snapshots")) {
      if (!file.is_regular_file() || file.path().extension() != ".json") continue;
      auto snap = readJsonFile(file.path());
      if (snap.contains("files") && snap["files"].isArray())
        for (const auto& f : snap["files"].array())
          if (f.contains("sha256") && f["sha256"].isString())
            require(store.hasBlob(f["sha256"].asString()),
                    "Imported snapshot references a missing blob");
    }
  return result;
}
}  // namespace dct3
