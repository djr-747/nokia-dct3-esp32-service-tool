// Build the tree from metadata. Older releases without a component index are
// handled separately, only when selected. Painting never reads files.
#include "library.hpp"
#include <algorithm>
#include <cctype>
#include <map>
#include <set>

namespace dct3::ui {
using std::string;
using Kind = LibraryKind;
using Style = FieldStyle;

string ProfileNode::key() const {
  return std::to_string(int(kind)) + "/" + owner + "/" + id;
}
string ProfileNode::text() const {
  string out = title;
  if (!subtitle.empty()) out += "\n" + subtitle;
  for (const auto& f : fields) {
    out += "\n";
    if (!f.label.empty()) out += f.label + "\t";
    out += f.value;
  }
  return out;
}

bool canUseRecipe(const Json& recipe, bool forWrite, bool fromSnapshot) {
  const auto type = recipe["type"].stringOr();
  const auto format = recipe["format"].stringOr();
  if (type == "eeprom" && !fromSnapshot)
    return format == (forWrite ? "in-flash-nvram" : "external-eeprom");
  if (type != "firmware") return false;
  if (format == "flat" || format == "flat-nor") return true;
  return !fromSnapshot && (format == "knk" || format == "fiasco" || format == "fiasco-folder");
}

string timestamp(const string& id) {
  auto i = id.find_first_of("0123456789");
  if (i == string::npos || id.size() - i < 16 || id[i + 8] != '-' || id[i + 15] != 'Z')
    return id;
  return id.substr(i, 4) + "-" + id.substr(i + 4, 2) + "-" + id.substr(i + 6, 2) +
         "  " + id.substr(i + 9, 2) + ":" + id.substr(i + 11, 2) + ":" + id.substr(i + 13, 2);
}
string formatLabel(const string& format) {
  if (format == "fiasco" || format == "fiasco-folder") return "FIASCO";
  if (format == "flat-nor" || format == "flat") return "NOR";
  if (format == "external-eeprom") return "External EEPROM";
  if (format == "in-flash-nvram") return "In-flash EEPROM";
  if (format == "knk") return "KNK";
  return format;
}

namespace {
string textOf(const Json& v) {
  if (v.isString()) return v.asString();
  if (v.isBool()) return v.asBool() ? "Yes" : "No";
  if (v.isArray()) {
    string out;
    for (const auto& part : v.array()) {
      if (!out.empty()) out += ", ";
      out += textOf(part);
    }
    return out;
  }
  return v.isNumber() || v.isObject() ? v.dump(0) : "";
}
string get(const Json& obj, const string& name) {
  return obj.contains(name) ? textOf(obj[name]) : "";
}
string displayName(string key) {
  static const std::map<string, string> names = {
      {"imei", "IMEI"}, {"original_imei", "Original IMEI"}, {"cobba", "COBBA"},
      {"msid", "MSID"}, {"flash_crc", "Flash CRC"}, {"asic", "ASIC"}, {"simlock", "SIMlock"},
      {"seccode", "Security code"}, {"sha256", "SHA-256"}, {"donor_imei", "Donor IMEI"},
      {"nor-pair", "NOR backup"}, {"nor-read", "NOR image"}, {"eeprom-pair", "EEPROM backup"},
      {"eeprom-read", "EEPROM image"}, {"verified-pair", "Matching pair"},
      {"verified-readback", "Verified readback"}, {"write-readback", "Write readback"},
      {"awaiting-cobba", "Awaiting COBBA"}, {"service-read", "Service read"},
      {"mbus-service", "MBUS read"}, {"fbus-service", "FBUS read"},
      {"nor-image", "NOR image"}, {"eeprom-image", "EEPROM image"},
      {"user-asserted", "Manual entry"}, {"composed-target", "Composed image"}};
  if (auto it = names.find(key); it != names.end()) return it->second;
  for (auto& c : key)
    if (c == '-' || c == '_') c = ' ';
  if (!key.empty()) key.front() = char(std::toupper(static_cast<unsigned char>(key.front())));
  return key;
}
string fileSize(uint64_t bytes) {
  if (bytes && bytes % 1048576 == 0) return std::to_string(bytes / 1048576) + " MiB";
  if (bytes && bytes % 1024 == 0) return std::to_string(bytes / 1024) + " KiB";
  return std::to_string(bytes) + " bytes";
}
string counted(const string& label, size_t n) {
  return label + " (" + std::to_string(n) + ")";
}

std::vector<ProfileField> componentRows(const Json& parts) {
  std::vector<ProfileField> rows;
  if (!parts.isArray()) return rows;
  rows.push_back({"", "FIASCO components", Style::Section});
  for (const auto& part : parts.array()) {
    const auto role = get(part, "role");
    auto label = role;
    if (auto version = get(part, "version"); !version.empty()) label += "  v" + version;
    rows.push_back({label, get(part, "source"), role == "Unknown" ? Style::Caution : Style::Property});
    if (auto warning = get(part, "warning"); !warning.empty())
      rows.push_back({"", warning, Style::Caution});
  }
  return rows;
}

struct Library {
  std::vector<ProfileNode> nodes;
  // Older desktops also wrote a recipe containing the same source bytes.
  std::set<std::pair<string, string>> savedImages;
  int add(int parent, Kind kind, const string& label, const string& owner,
          const string& id = {}) {
    int index = int(nodes.size());
    ProfileNode n;
    n.kind = kind;
    n.title = n.label = label;
    n.owner = owner;
    n.id = id;
    n.parent = parent;
    if (parent < 0)
      n.expanded = true;
    else {
      auto& group = nodes[parent];
      n.depth = group.depth + 1;
      n.bound = group.bound;
      n.recovery = group.recovery;
      n.canBind = group.canBind;
      n.importModel = group.importModel;
      group.children.push_back(index);
    }
    nodes.push_back(std::move(n));
    return index;
  }
  void field(int node, string label, string value, Style style = Style::Property) {
    if (!value.empty()) nodes[node].fields.push_back({std::move(label), std::move(value), style});
  }
  void link(int node, const string& label, int target, const string& value) {
    nodes[node].fields.push_back({label, value, Style::Link, target});
  }
  void section(int n, const string& name) { field(n, "", name, Style::Section); }
  void note(int n, const string& text) { field(n, "", text, Style::Note); }

  void includeProfile(int index, const string& name) {
    const Model* model = nullptr;
    try {
      model = &modelOf(name);
    } catch (const Error&) {
      note(index, "No model profile is available for this entry.");
      return;
    }
    auto profile = modelProfile(*model);
    auto& fields = nodes[index].fields;
    fields.insert(fields.end(), profile.fields.begin(), profile.fields.end());
  }
  void identity(int n, const IdentityRecord& r) {
    if ((!r.imei.empty() && !validIdentityImei(r.imei)) ||
        (!r.originalImei.empty() && !validIdentityImei(r.originalImei)))
      field(n, "Check identity", "Invalid IMEI. Check the original handset label.", Style::Caution);
    field(n, "IMEI", r.imei, Style::Code);
    field(n, "Original IMEI", r.originalImei, Style::Code);
    field(n, "COBBA", r.cobba, Style::Code);
    field(n, "Security code", r.seccode, Style::Code);
    field(n, "Serial", r.serial, Style::Code);
    field(n, "MSID", r.msid, Style::Code);
    field(n, "Flash CRC", r.flashCrc, Style::Code);
    field(n, "SIMlock", r.simlock);
    field(n, "FAID", r.faid, Style::Code);
    field(n, "Source", displayName(r.source));
    field(n, "Status", displayName(r.status));
  }
  void identities(int board, const string& owner, const std::vector<IdentityRecord>& ids) {
    auto group = add(board, Kind::Identities, counted("Identity", ids.size()), owner);
    nodes[group].subtitle = owner;
    link(board, "Identity", group, counted("Revisions", ids.size()));
    if (ids.empty()) {
      note(group, "No identity recorded. Add a revision or read the phone.");
      return;
    }
    section(group, "Latest revision");
    identity(group, ids.back());
    section(group, "Revisions");
    for (auto it = ids.rbegin(); it != ids.rend(); ++it) {
      const auto& r = *it;
      const string label = r.label.empty() ? displayName(r.source) : r.label;
      const int n = add(group, Kind::Revision, timestamp(r.id) + "  " + label, owner, r.id);
      nodes[n].title = label;
      nodes[n].subtitle = owner + "    " + timestamp(r.id) + " UTC";
      identity(n, r);
      section(n, "Record");
      field(n, "Revision", r.id, Style::Code);
      field(n, "Label", r.label);
      if (!r.provenance.empty()) section(n, "Field sources");
      for (const auto& [key, v] : r.provenance) field(n, displayName(key), textOf(v));
      link(group, label, n, timestamp(r.id) + "   " + r.imei);
    }
  }
  void snapshots(int board, const string& owner, const std::vector<SnapshotRecord>& snaps) {
    const int group = add(board, Kind::Snapshots, counted("Backups and snapshots", snaps.size()), owner);
    nodes[group].subtitle = owner;
    link(board, "Backups and snapshots", group, std::to_string(snaps.size()) + " stored");
    if (snaps.empty()) note(group, "No snapshots yet. Use Backup to save two matching reads.");
    bool foundBase = false;
    for (auto it = snaps.rbegin(); it != snaps.rend(); ++it) {
      const auto& s = *it;
      const auto* image = s.image();
      if (image) savedImages.emplace(s.model, image->sha256);
      const bool base = snapshotUsableAsBase(s);
      const auto title = displayName(s.kind);
      const int n = add(group, Kind::Snapshot, title + "   " + timestamp(s.id), owner, s.id);
      auto& node = nodes[n];
      node.title = title;
      node.subtitle = owner + "    " + timestamp(s.id) + " UTC";
      node.verifiedBase = base;
      if (image && node.bound) {
        try {
          const auto& m = s.profile();
          node.canCompose = image->size == m.size();
          node.canWrite = node.canCompose || (m.board.i2c.kib && image->size == m.board.i2c.bytes());
        } catch (const Error&) {
          note(n, "This model is unavailable. Export the bundle to access the file.");
        }
      }
      if (s.settings == SettingsReadback::Incomplete) {
        field(n, "Verification", "Two reads match. Check settings before use.", Style::Caution);
        field(n, "Settings", "Store A or field 0701 is incomplete. Take another backup.",
              Style::Caution);
      } else {
        field(n, "Verification", base ? "Verified for use as Base" : displayName(s.trust),
              base ? Style::Verified : Style::Property);
        if (s.settings == SettingsReadback::Matched)
          field(n, "Settings", "Live Store A and field 0701 match across both reads.");
      }
      field(n, "Model", s.model);
      if (!s.flashKey.empty()) {
        const auto& fitted = s.profile();
        field(n, "Fitted NOR", std::to_string(fitted.mib) + " MiB" +
              (fitted.mib != 4 ? "" : fitted.invertedA21() ? "  A21 inverted" : "  A21 direct"));
      }
      if (image) field(n, "Image size", fileSize(image->size));
      field(n, "Write scope", displayName(s.writeScope));
      field(n, "Audit", displayName(s.audit));
      field(n, "Flash chip", s.chip, Style::Code);
      field(n, "ASIC", s.asic, Style::Code);
      if (s.emulated) field(n, "Device", "Emulator");
      field(n, "Notes", s.notes);
      section(n, "Stored files");
      for (const auto& file : s.files) {
        field(n, file.role, file.name);
        field(n, "SHA-256", file.sha256, Style::Code);
      }
      section(n, "Origin");
      field(n, "Snapshot", s.id, Style::Code);
      field(n, "Source", s.source);
      link(group, title, n, timestamp(s.id) + "   " + displayName(s.trust));
      if (base && !foundBase) {
        link(board, "Verified Base", n, timestamp(s.id) + " UTC");
        foundBase = true;
      }
    }
    if (nodes[board].bound && !foundBase)
      field(board, "Verified Base", "No verified backup", Style::Caution);
  }
  void history(int board, const string& owner, const std::vector<Json>& events) {
    const int group = add(board, Kind::History, counted("History", events.size()), owner);
    nodes[group].subtitle = owner;
    link(board, "History", group, counted("Events", events.size()));
    if (events.empty()) note(group, "No service activity recorded.");
    for (auto it = events.rbegin(); it != events.rend(); ++it) {
      const auto& event = *it;
      const auto title = displayName(get(event, "type"));
      const auto time = timestamp(get(event, "created"));
      const int n = add(group, Kind::Event, title + "   " + time, owner, get(event, "id"));
      nodes[n].title = title;
      nodes[n].subtitle = owner + "    " + time + " UTC";
      link(group, title, n, time + "   " + get(event, "status"));
      for (const auto& [key, value] : event.object()) {
        if (key == "schema" || key == "created" || key == "type" || key == "id") continue;
        const string text = textOf(value);
        if (text.empty()) continue;
        if (text.starts_with("snap-") || text.starts_with("rev-")) {
          auto found = std::find_if(nodes.begin() + board, nodes.end(),
                                    [&](const auto& row) { return row.id == text; });
          if (found != nodes.end()) {
            link(n, displayName(key), int(found - nodes.begin()), text);
            continue;
          }
        }
        field(n, displayName(key), text, key.find("sha") != string::npos ? Style::Code : Style::Property);
      }
      field(n, "Event", get(event, "id"), Style::Code);
    }
  }
  void handset(const Store& store, int root, const string& owner, const Json& profile, bool recovery) {
    const auto& hw = profile["hardware"];
    auto model = get(hw, "model");
    const auto labels = get(profile, "labels");
    const string label = model + "  " + (recovery ? timestamp(owner) : owner) +
                         (labels.empty() ? "" : "  " + labels);
    const int n = add(root, recovery ? Kind::Recovery : Kind::Board, label, owner);
    nodes[n].bound = !recovery;
    nodes[n].recovery = recovery;
    nodes[n].canBind = recovery && get(profile, "bound_to").empty();
    nodes[n].title = "Nokia " + model + "    " + get(hw, "product");
    nodes[n].subtitle = recovery ? "Recovery record" : "COBBA  " + owner;
    link(root, model, n, (recovery ? timestamp(owner) : owner) + (labels.empty() ? "" : "    " + labels));
    field(n, "Status", displayName(get(profile, "status")));
    field(n, "Label", labels);
    field(n, "Bound to", get(profile, "bound_to"), Style::Code);
    if (recovery) field(n, "Record", owner, Style::Code);
    int hardware = add(n, Kind::Hardware, "Hardware", owner);
    nodes[hardware].subtitle = owner;
    section(hardware, "Saved handset information");
    for (const auto& [k, v] : hw.object()) field(hardware, displayName(k), textOf(v));
    includeProfile(hardware, model);
    link(n, "Hardware", hardware, model + "    " + get(hw, "product"));
    section(n, "Service records");
    identities(n, owner, store.identities(owner));
    snapshots(n, owner, store.snapshots(owner));
    history(n, owner, store.history(owner));
    auto notes = get(profile, "notes");
    if (!notes.empty()) {
      section(n, "Notes");
      note(n, notes);
    }
  }

  void recipe(int p, const Json& r, const string& model, const string& code, bool backup = false) {
    const auto id = get(r, "id");
    auto title = get(r, "name");
    auto prefix = model + "/" + code + "/";
    if (title.starts_with(prefix)) title.erase(0, prefix.size());
    if (title.empty()) title = id;
    const auto format = get(r, "format");
    const auto label = format.empty() ? title : "[" + formatLabel(format) + "] " + title;
    const int n = add(p, Kind::Recipe, backup ? model + "  " + title : label, id);
    nodes[n].title = title;
    nodes[n].canWrite = canUseRecipe(r, true);
    nodes[n].canOpenImage = get(r, "type") == "firmware" &&
                            (format == "flat" || format == "flat-nor" || format == "knk");
    nodes[n].canCompose = canUseRecipe(r, false);
    nodes[n].subtitle = model + "    " + code + "    " + formatLabel(format);
    link(p, backup ? model : formatLabel(format), n, title);
    if (backup) note(n, "This older backup has no matching handset snapshot. Import its original file with Add handset.");
    field(n, "Name", get(r, "name"));
    field(n, "Summary", get(r, "summary"));
    field(n, "Tags", get(r, "tags"));
    field(n, "Notes", get(r, "notes"));
    const bool fiasco = format == "fiasco" || format == "fiasco-folder";
    if (fiasco) {
      auto rows = r.contains("detected") && r["detected"].contains("components")
                    ? componentRows(r["detected"]["components"]) : std::vector<ProfileField>{};
      auto& fields = nodes[n].fields;
      if (rows.empty()) nodes[n].missingComponentsAt = int(fields.size());
      else fields.insert(fields.end(), rows.begin(), rows.end());
    }
    if (r.contains("detected") && r["detected"].isObject()) {
      bool first = true;
      for (const auto& [k, v] : r["detected"].object()) {
        if (fiasco && (k == "components" || k == "packages")) continue;
        if (first) section(n, "Detected information");
        first = false;
        field(n, displayName(k), textOf(v));
      }
    }
    section(n, "Stored files");
    field(n, "Recipe", id, Style::Code);
    if (r.contains("files") && r["files"].isArray())
      for (const auto& file : r["files"].array()) {
        field(n, "File", get(file, "name"));
        field(n, "SHA-256", get(file, "sha256"), Style::Code);
      }
  }
  void unassignedBackups(int records, const std::vector<Json>& recipes) {
    for (const auto& r : recipes) {
      if (get(r, "type") != "backup") continue;
      const auto model = get(r, "model");
      // Never infer ownership from a filename, a model or a donor IMEI.
      if (savedImages.contains({model, get(r, "sha256")})) continue;
      recipe(records, r, model, "", true);
    }
  }
  void recipes(const std::vector<Json>& recipes, const string& name, const string& type) {
    const int root = add(-1, Kind::Root, name, type);
    std::map<string, std::vector<const Json*>> groups;
    for (const auto& recipe : recipes) {
      if (get(recipe, "type") != type) continue;
      auto model = get(recipe, "model");
      groups[model.empty() ? "Unclassified" : model].push_back(&recipe);
    }
    if (groups.empty()) note(root, "No recipes in this library. Choose Add recipe to import a file.");
    for (const auto& [model, list] : groups) {
      string code = "Unknown";
      const Model* hint = nullptr;
      try {
        const auto& m = modelOf(model);
        if (*m.product) code = m.product;
        hint = &m;
      } catch (const Error&) {
        // Imported assets may be unclassified.
      }
      const int m = add(root, Kind::Model, model, type, model);
      nodes[m].subtitle = name;
      nodes[m].importModel = hint;
      link(root, model, m, counted(code, list.size()));
      const int p = add(m, Kind::Product, code, type, model + "/" + code);
      nodes[p].subtitle = name + "    " + model;
      link(m, "Product", p, counted(code, list.size()));
      includeProfile(m, model);
      for (const auto* item : list) recipe(p, *item, model, code);
      includeProfile(p, model);
    }
  }
};
}  // namespace

void loadLibraryComponents(const Store& store, ProfileNode& node) {
  if (node.missingComponentsAt < 0) return;
  auto pos = node.fields.begin() + node.missingComponentsAt;
  node.missingComponentsAt = -1;
  try {
    const auto recipe = store.recipe(node.owner);
    const Model* m = nullptr;
    if (!get(recipe, "model").empty()) m = &modelOf(get(recipe, "model"));
    auto parts = Json::makeArray();
    for (const auto& file : recipe["files"].array()) {
      const auto name = get(file, "name");
      try {
        appendFiascoMetadata(parts, m, name, store.readBlob(get(file, "sha256")));
      } catch (const Error& e) {
        Json missing = Json::makeObject();
        missing["source"] = name;
        missing["role"] = "Unavailable";
        missing["warning"] = e.what();
        parts.push(std::move(missing));
      }
    }
    auto rows = componentRows(parts);
    node.fields.insert(pos, rows.begin(), rows.end());
  } catch (const std::exception& e) {
    node.fields.insert(pos, ProfileField{"Components", e.what(), Style::Caution});
  }
}

std::vector<ProfileNode> buildLibrary(const Store& store) {
  Library library;
  const auto boards = store.boards();
  const auto recovery = store.recoveries();
  const auto recipes = store.recipes();
  const int phones = library.add(-1, Kind::Root, "Handsets", "handsets");
  library.nodes[phones].subtitle = counted("Board profiles", boards.size());
  if (boards.empty())
    library.note(phones, "Choose Add handset to identify a phone or import a backup.");
  for (const auto& owner : boards) library.handset(store, phones, owner, store.board(owner), false);
  const int records = library.add(-1, Kind::Root, "Recovery records", "recovery");
  library.note(records, "Backups without a known handset appear here until assigned.");
  for (const auto& profile : recovery) {
    const auto bound = get(profile, "bound_to");
    if (!bound.empty() && std::find(boards.begin(), boards.end(), bound) != boards.end()) continue;
    library.handset(store, records, get(profile, "id"), profile, true);
  }
  library.unassignedBackups(records, recipes);
  library.recipes(recipes, "Firmware library", "firmware");
  library.recipes(recipes, "EEPROM library", "eeprom");
  return std::move(library.nodes);
}
}  // namespace dct3::ui
