// Identity revision selection, comparison and library lookup.
#include "store.hpp"
#include "provision.hpp"
#include <algorithm>
#include <set>

namespace dct3 {
bool IdentityDiff::identical() const {
  return std::none_of(fields.begin(), fields.end(),
                      [](const IdentityFieldDiff& f) { return f.changed; }) &&
         std::none_of(provenance.begin(), provenance.end(),
                      [](const IdentityFieldDiff& f) { return f.changed; });
}

IdentityDiff diffIdentities(const IdentityRecord& before, const IdentityRecord& after) {
  IdentityDiff diff;
  diff.beforeId = before.id;
  diff.afterId = after.id;
  auto field = [&](std::string name, const std::string& a, const std::string& b) {
    diff.fields.push_back({std::move(name), a, b, a != b});
  };
  field("IMEI", before.imei, after.imei);
  field("Original IMEI", before.originalImei, after.originalImei);
  field("COBBA", before.cobba, after.cobba);
  field("MSID", before.msid, after.msid);
  field("Flash CRC", before.flashCrc, after.flashCrc);
  field("Security code", before.seccode, after.seccode);
  field("SIMlock", before.simlock, after.simlock);
  field("Device serial", before.serial, after.serial);
  field("FAID", before.faid, after.faid);
  auto provenanceField = [&](const std::string& name, const std::string& a,
                             const std::string& b) {
    diff.provenance.push_back({name, a, b, a != b});
  };
  provenanceField("source", before.source, after.source);
  std::set<std::string> keys;
  for (const auto& [k, v] : before.provenance) keys.insert(k);
  for (const auto& [k, v] : after.provenance) keys.insert(k);
  auto value = [](const Json::Object& obj, const std::string& key) {
    auto it = obj.find(key);
    if (it == obj.end()) return std::string();
    return it->second.isString() ? it->second.asString() : it->second.dump(0);
  };
  for (const auto& key : keys)
    provenanceField(key, value(before.provenance, key), value(after.provenance, key));
  unsigned changes = 0;
  std::string labels;
  for (const auto& f : diff.fields)
    if (f.changed) {
      ++changes;
      if (!labels.empty()) labels += ", ";
      labels += f.name;
    }
  unsigned provChanges = 0;
  for (const auto& f : diff.provenance)
    if (f.changed) ++provChanges;
  if (!changes && !provChanges)
    diff.summary = "Identity revisions are field-identical";
  else {
    diff.summary = std::to_string(changes) + " field" + (changes == 1 ? "" : "s") +
                   (labels.empty() ? "" : " (" + labels + ")") +
                   (provChanges ? " and " + std::to_string(provChanges) + " provenance change" +
                                      (provChanges == 1 ? "" : "s")
                                : "");
  }
  return diff;
}

bool validIdentityImei(std::string_view value) {
  std::string imei14, imei15;
  return value.size() == 15 && value != "000000000000000" && !value.starts_with("65656565656565") &&
         parseImei(value, imei14, imei15);
}
namespace {
bool validHex(std::string_view value, size_t size) {
  return value.size() == size && value.find_first_not_of("0123456789abcdefABCDEF") ==
                                     std::string_view::npos;
}
}  // namespace
bool validIdentitySeccode(std::string_view value) {
  if (value.size() != 5 || value == "00000") return false;
  for (char c : value)
    if (c < '0' || c > '9') return false;
  return true;
}
bool validIdentitySerial(std::string_view value) {
  if (value.size() != 9) return false;
  for (char c : value)
    if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))) return false;
  return true;
}
namespace {
std::string detectedText(const Json& detected, std::initializer_list<const char*> keys) {
  for (auto* key : keys)
    if (detected.contains(key) && detected[key].isString() && !detected[key].asString().empty())
      return detected[key].asString();
  return {};
}
}  // namespace

// Resolve one owner in isolation. An empty or partial record must never fall
// through to a different board or a library donor. The IMEI revision anchors
// the history link, with the most recent valid evidence used for each field.
IdentityRecord Store::boardIdentity(std::string_view cobba) const {
  IdentityRecord result;
  result.cobba = normalizeCobba(cobba);
  const auto revisions = identities(result.cobba);
  for (auto it = revisions.rbegin(); it != revisions.rend(); ++it) {
    // The flash seed is board evidence independent of an IMEI. Other fields
    // must not leak across an invalid or superseded identity.
    if (result.flashCrc.empty() && validHex(it->flashCrc, 8)) result.flashCrc = it->flashCrc;
    if (!it->imei.empty() && (!validIdentityImei(it->imei) ||
        (!result.imei.empty() && it->imei != result.imei))) continue;
    if (result.imei.empty() && !it->imei.empty()) {
      result.id = it->id;
      result.source = it->source;
      result.imei = it->imei;
    }
    if (result.originalImei.empty() && validIdentityImei(it->originalImei))
      result.originalImei = it->originalImei;
    if (result.seccode.empty() && validIdentitySeccode(it->seccode)) result.seccode = it->seccode;
    if (result.serial.empty() && validIdentitySerial(it->serial)) result.serial = it->serial;
    if (result.msid.empty() && validHex(it->msid, 26) && !it->imei.empty() &&
        (result.flashCrc.empty() || lower(it->flashCrc) == lower(result.flashCrc)))
      result.msid = it->msid;
  }
  return result;
}

std::vector<IdentityCandidate> collectIdentityCandidates(const Store& store,
                                                         std::string_view preferredOwner) {
  std::vector<IdentityCandidate> boards, backups, firmware, eeprom;
  std::map<std::string, IdentityCandidate> byImei;
  auto owners = store.boards();
  if (!preferredOwner.empty()) {
    std::string wanted;
    try {
      wanted = normalizeCobba(preferredOwner);
    } catch (const Error&) {
    }
    auto it = std::find(owners.begin(), owners.end(), wanted);
    if (it != owners.end()) {
      owners.erase(it);
      owners.insert(owners.begin(), wanted);
    }
  }
  for (const auto& owner : owners) {
    IdentityCandidate c;
    c.id = owner;
    c.source = "board";
    c.cobba = owner;
    const auto identity = store.boardIdentity(owner);
    c.imei = identity.imei;
    c.originalImei = identity.originalImei;
    c.seccode = identity.seccode;
    c.serial = identity.serial;
    c.flashCrc = identity.flashCrc;
    c.msid = identity.msid;
    if (c.imei.empty()) continue;
    if (c.originalImei.empty()) c.originalImei = c.imei;
    c.label = "Board " + owner + "   IMEI " + c.imei;
    if (!c.seccode.empty()) c.label += "   code " + c.seccode;
    if (!c.serial.empty()) c.label += "   serial " + c.serial;
    if (!c.flashCrc.empty()) c.label += "   flash " + c.flashCrc;
    boards.push_back(c);
    byImei.try_emplace(c.imei, c);
  }
  for (const auto& r : store.recipes()) {
    auto type = r["type"].stringOr();
    auto id = r["id"].stringOr();
    std::string imei, original, seccode, serial, cobba;
    if (r.contains("detected") && r["detected"].isObject()) {
      const auto& det = r["detected"];
      imei = detectedText(det, {"donor_imei", "image_imei", "imei"});
      original = detectedText(det, {"donor_original_imei", "image_original_imei", "original_imei"});
      seccode = detectedText(det, {"donor_security_code", "image_security_code", "security_code"});
      serial = detectedText(det, {"donor_serial", "serial"});
      cobba = detectedText(det, {"cobba"});
    }
    if (!validIdentityImei(imei)) continue;
    if (!validIdentityImei(original)) original.clear();
    if (!validIdentitySeccode(seccode)) seccode.clear();
    if (!validIdentitySerial(serial)) serial.clear();
    auto matched = byImei.find(imei);
    if (matched != byImei.end()) {
      if (original.empty()) original = matched->second.originalImei;
      if (seccode.empty()) seccode = matched->second.seccode;
      if (serial.empty()) serial = matched->second.serial;
      if (cobba.empty()) cobba = matched->second.cobba;
    }
    if (original.empty()) original = imei;
    if (cobba.empty() && !preferredOwner.empty()) {
      try {
        cobba = normalizeCobba(preferredOwner);
      } catch (const Error&) {
      }
    }
    IdentityCandidate c;
    c.id = id;
    c.source = type;
    c.imei = imei;
    c.originalImei = original;
    c.seccode = seccode;
    c.serial = serial;
    c.cobba = cobba;
    c.label = std::string(type == "backup" ? "Library backup" : "Library " + type) + "   " +
              r["name"].stringOr() + "   IMEI " + imei;
    if (!seccode.empty()) c.label += "   code " + seccode;
    if (!serial.empty()) c.label += "   serial " + serial;
    if (type == "backup")
      backups.push_back(std::move(c));
    else if (type == "eeprom")
      eeprom.push_back(std::move(c));
    else
      firmware.push_back(std::move(c));
  }
  std::vector<IdentityCandidate> out;
  out.insert(out.end(), boards.begin(), boards.end());
  out.insert(out.end(), backups.begin(), backups.end());
  out.insert(out.end(), firmware.begin(), firmware.end());
  out.insert(out.end(), eeprom.begin(), eeprom.end());
  return out;
}

std::string findBoardByHandsetDigest(const Store& store, std::string_view handsetDigest) {
  auto target = lower(std::string(handsetDigest));
  if (target.empty() || target == "unbound") return {};
  for (const auto& cobba : store.boards()) {
    auto bytes = decode(cobba);
    if (bytes.size() == 4 && hash(View(bytes.data(), bytes.size())) == target) return cobba;
  }
  return {};
}
}  // namespace dct3
