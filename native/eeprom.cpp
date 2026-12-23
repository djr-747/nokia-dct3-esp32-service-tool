#include "eeprom.hpp"
#include "provision.hpp"
#include "../firmware/handset/serial_eeprom.h"
#include <algorithm>
#include <sstream>

namespace dct3 {
namespace {
void sizeCheck(const Model& m, View image) {
  require(m.board.i2c.kib && image.size() == m.board.i2c.bytes(),
          std::string(m.name) + " requires a complete " + std::to_string(m.board.i2c.bytes()) +
              "-byte external EEPROM image");
}

struct Image {
  Bytes data;
  std::string handset;
  void requireRestorable() const {
    require(handset != "unbound",
            "An internal RAM backup has no COBBA binding and cannot be restored");
  }
};
Image load(const Model& m, const fs::path& path) {
  const auto size = m.board.i2c.bytes();
  if (!fs::is_directory(path)) return {readFile(path, size), {}};
  const auto info = readFile(path / "pair.txt");
  std::istringstream in(std::string(info.begin(), info.end()));
  std::string version, model, digest, handset, extra;
  uint32_t count;
  require(bool(in >> version >> model >> count >> digest >> handset) && !(in >> extra) &&
              version == "DCT3-I2C/1" && model == m.name && size == count &&
              (handset == "unbound" || (handset.size() == 64 && decode(handset).size() == 32)),
          "Invalid or mismatched EEPROM backup manifest");
  const auto a = path / "A.bin", b = path / "B.bin";
  auto data = readFile(a, size);
  require(!fs::equivalent(a, b) && data == readFile(b, size) && hash(data) == digest,
          "EEPROM backup has changed or lacks two independent reads");
  return {std::move(data), handset};
}

void saveImage(const fs::path& path, View data, const Observer& obs) {
  saveNew(path, data);
  identical(data, readFile(path), 0);
  obs.say("Saved " + pathText(path) + "  SHA-256 " + hash(data));
}

void compareEeprom(View expected, View actual) {
  require(expected.size() == actual.size(), "EEPROM readback size mismatch");
  for (size_t i = 0; i < expected.size(); ++i)
    if (expected[i] != actual[i]) throw Error("EEPROM differs at byte 0x" + hex(i, 4));
}

struct EepromProvisionMap {
  // Record 0x0001 is the low identity/security block. Its internal layout is
  // fixed per model; the record IDs below are from the firmware's static
  // external-EEPROM record directory.
  uint8_t flidOff = 0x14;       // record 0x0001 FAID/FLASH-ID record
  uint8_t simlockOff = 0x20;    // record 0x0001 SIMlock pair area
  uint8_t simlockPairs = 1;     // 24-byte pair slots present in this layout
  bool verbatimSimlock = false; // no IMEI-derived transit pad in the EEPROM
  bool recordAreaCksum = true;  // legacy 0x3E sum over 0x00..0x3D
  uint16_t originalImeiOff = 0x5C; // encoded original IMEI inside record 0x0001
  uint16_t secStateOff = 0;     // record 0x0701 (8 bytes; bytes 6-7 checksum)
  uint16_t secLevelOff = 0;     // record 0x0702 security-level setting
  bool secCodeNewKey = false;   // cipher uses E2 16 3B BC instead of 00 FF FF FF
  uint16_t faid704 = 0;         // 5110/5110i record 0x0704 identity-derived record
  uint16_t faid706 = 0;         // 5110/5110i record 0x0706 identity-derived record
  uint16_t faid705 = 0;         // record 0x0705 presence marker
  uint16_t faid707 = 0;         // record 0x0707 presence marker
};

EepromProvisionMap provisionMap(const Model& m) {
  const std::string_view name = m.name;
  EepromProvisionMap map;
  if (name == "3210") {
    map = {.flidOff = 0x14, .simlockOff = 0x20, .simlockPairs = 10,
           .verbatimSimlock = true, .recordAreaCksum = false,
           .originalImeiOff = 0x13C, .secStateOff = 0x6C8, .secLevelOff = 0x6EE,
           .secCodeNewKey = false};
  } else if (name == "5110") {
    map = {.flidOff = 0x14, .simlockOff = 0x20, .simlockPairs = 1,
           .verbatimSimlock = false, .recordAreaCksum = true,
           .originalImeiOff = 0x5C, .secStateOff = 0x2A0, .secLevelOff = 0x2C7,
           .secCodeNewKey = true, .faid704 = 0x304, .faid706 = 0x32C,
           .faid705 = 0x334, .faid707 = 0x335};
  } else if (name == "5110i") {
    // NSE-2 shifts FLID to 0x18 and the 20 SIMlock pairs to 0x44; the
    // 0x14/0x24 pair stores still guard the identity and FLID records.
    map = {.flidOff = 0x18, .simlockOff = 0x44, .simlockPairs = 20,
           .verbatimSimlock = true, .recordAreaCksum = true,
           .originalImeiOff = 0x25C, .secStateOff = 0x4A0, .secLevelOff = 0x4C7,
           .secCodeNewKey = false, .faid704 = 0x500, .faid706 = 0x528,
           .faid705 = 0x530, .faid707 = 0x531};
  } else if (name == "5130") {
    map = {.flidOff = 0x14, .simlockOff = 0x20, .simlockPairs = 1,
           .verbatimSimlock = true, .recordAreaCksum = true,
           .originalImeiOff = 0x5C, .secStateOff = 0x2A0, .secLevelOff = 0x2C7,
           .secCodeNewKey = true};
  } else if (name == "5190") {
    // NSB-1 uses ten verbatim pair slots; record 0x11C/0x11E checksum owns
    // the whole low area instead of the legacy one-pair 0x3E sum.
    map = {.flidOff = 0x14, .simlockOff = 0x20, .simlockPairs = 10,
           .verbatimSimlock = true, .recordAreaCksum = false,
           .originalImeiOff = 0x13C, .secStateOff = 0x4A8, .secLevelOff = 0x4CF,
           .secCodeNewKey = false};
  } else if (name == "6110") {
    map = {.flidOff = 0x14, .simlockOff = 0x20, .simlockPairs = 1,
           .verbatimSimlock = false, .recordAreaCksum = true,
           .originalImeiOff = 0x5C, .secStateOff = 0x380, .secLevelOff = 0x3A7,
           .secCodeNewKey = true};
  } else if (name == "6130") {
    map = {.flidOff = 0x14, .simlockOff = 0x20, .simlockPairs = 1,
           .verbatimSimlock = false, .recordAreaCksum = true,
           .originalImeiOff = 0x5C, .secStateOff = 0x3B0, .secLevelOff = 0x3D7,
           .secCodeNewKey = true};
  } else if (name == "6150") {
    map = {.flidOff = 0x14, .simlockOff = 0x20, .simlockPairs = 1,
           .verbatimSimlock = false, .recordAreaCksum = true,
           .originalImeiOff = 0x5C, .secStateOff = 0x3CC, .secLevelOff = 0x3F3,
           .secCodeNewKey = false};
  } else if (name == "6190") {
    map = {.flidOff = 0x14, .simlockOff = 0x20, .simlockPairs = 10,
           .verbatimSimlock = true, .recordAreaCksum = false,
           .originalImeiOff = 0x13C, .secStateOff = 0x4A8, .secLevelOff = 0x4CF,
           .secCodeNewKey = false};
  } else if (name == "8810") {
    map = {.flidOff = 0x14, .simlockOff = 0x20, .simlockPairs = 1,
           .verbatimSimlock = true, .recordAreaCksum = true,
           .originalImeiOff = 0x5C, .secStateOff = 0x17F4, .secLevelOff = 0x181B,
           .secCodeNewKey = true};
  } else {
    throw Error(std::string(name) + " has no external EEPROM provisioning map");
  }
  return map;
}

std::array<uint8_t, 12> simlockPad(View imeiRecord) {
  std::array<uint8_t, 24> x{};
  for (size_t i = 0; i < 12; ++i) x[i] = x[12 + i] = imeiRecord[i];
  for (size_t i = 0; i < 12; ++i) {
    const unsigned p = unsigned(x[2 * i]) * unsigned(x[2 * i + 1]);
    x[2 * i] = uint8_t(p);
    x[2 * i + 1] = uint8_t(p >> 8);
  }
  std::array<uint8_t, 12> pad{};
  for (size_t j = 0; j < 12; ++j) {
    uint8_t s = uint8_t(~x[23 - j]), r = 0;
    for (int b = 0; b < 8; ++b)
      if (s & (1u << b)) r |= uint8_t(1u << (7 - b));
    pad[j] = r;
  }
  return pad;
}

void provisionOffline(const Options& o, const Model& m, View data, const Observer& obs) {
  require(!o.imei.empty(), "Supply --imei with the handset IMEI");
  std::array<uint8_t, 4> cobba{}, flashCrc{}, hash{};
  bool haveCobba = false, haveFlashCrc = false, haveHash = false;
  if (!o.msid.empty()) {
    auto msid = decode(o.msid);
    require(msid.size() == 13, "MSID must be 13 bytes");
    decodeMsid(View(msid), flashCrc, cobba, hash);
    haveCobba = haveFlashCrc = haveHash = true;
    if (!o.cobba.empty()) {
      auto c = decode(o.cobba);
      require(c.size() == 4 && std::equal(c.begin(), c.end(), cobba.begin()),
              "COBBA conflicts with --msid");
    }
  }
  if (!o.cobba.empty()) {
    auto c = decode(o.cobba);
    require(c.size() == 4, "COBBA serial must be four bytes");
    std::copy(c.begin(), c.end(), cobba.begin());
    haveCobba = true;
  }
  require(haveCobba, "Supply --cobba or --msid for the external EEPROM identity");
  if (!o.flashCrc.empty()) {
    auto f = decode(o.flashCrc);
    require(f.size() == 4, "Flash CRC field must be four bytes");
    if (haveFlashCrc)
      require(std::equal(f.begin(), f.end(), flashCrc.begin()), "Flash CRC conflicts with --msid");
    std::copy(f.begin(), f.end(), flashCrc.begin());
    haveFlashCrc = true;
  }
  std::optional<View> crcView, hashView;
  if (haveFlashCrc) crcView = View(flashCrc.data(), flashCrc.size());
  if (haveHash) hashView = View(hash.data(), hash.size());
  auto id = buildIdentity(m, o.imei, View(cobba.data(), cobba.size()), crcView, hashView, false);
  if (!o.msid.empty()) {
    auto msid = decode(o.msid);
    require(std::equal(msid.begin(), msid.end(), id.msid.begin()),
            "Minted MSID does not match --msid");
  }
  Bytes out(data.begin(), data.end());
  provisionEeprom(out, m, id, o.seccode.empty() ? "12345" : o.seccode);
  saveImage(o.output, out, obs);
  auto shown = id;
  shown.lock2 = encodeRom6Lock2(id.algo, View(cobba.data(), cobba.size()));
  obs.say(identitySummary(shown));
}

void offline(const Options& o, const Model& m, View data, const Observer& obs) {
  auto checked = checkEeprom(m, data);
  for (const auto& r : checked.records) {
    obs.say("EEPROM 0x" + hex(r.offset, 4) + "  stored " + hex(r.stored, 2 * r.width) +
            "  expected " + hex(r.expected, 2 * r.width) +
            (r.stored == r.expected ? "  OK" : "  mismatch"));
  }
  obs.say(std::to_string(checked.changes) +
          (checked.changes == 1 ? " checksum mismatch" : " checksum mismatches"));
  if (o.eepromAction == "check") {
    require(!checked.changes, "EEPROM checks did not all pass");
    return;
  }
  const auto again = checkEeprom(m, checked.corrected);
  require(!again.changes, "Repaired image failed validation");
  saveImage(o.output, checked.corrected, obs);
}
}  // namespace

EepromReview reviewEeprom(const Model& m, const fs::path& path) {
  require(m.board.i2c.kib, "No external EEPROM profile");
  const auto source = load(m, path);
  source.requireRestorable();
  return {hash(source.data), !source.handset.empty()};
}

EepromCheck checkEeprom(const Model& m, View data) {
  sizeCheck(m, data);
  require(!std::all_of(data.begin(), data.end(), [&](uint8_t b) { return b == data.front(); }),
          "Uniform EEPROM image. Restore a known backup before checking records.");
  EepromCheck report;
  report.corrected.assign(data.begin(), data.end());
  // Rules run in dependency order. Some checksums cover other checksum fields.
  auto record = [&](unsigned first, unsigned store, unsigned width = 2, unsigned omit = 0,
                    bool inverse = false) {
    require(first < store && store + width <= data.size() &&
                (!omit || (first <= omit && omit + 2 <= store)), "Bad EEPROM checksum layout");
    uint32_t sum = 0;
    for (unsigned i = first; i < store; ++i)
      if (!omit || (i != omit && i != omit + 1)) sum += report.corrected[i];
    const auto target = inverse ? ~sum : sum & 0xffffu;
    const auto stored = be(data, store, width);
    report.records.push_back({store, width, stored, target});
    if (stored != target) {
      ++report.changes;
      for (unsigned i = 0; i < width; ++i)
        report.corrected[store + i] = uint8_t(target >> (8 * (width - i - 1)));
    }
  };
  const auto map = m.board.i2c.records;
  switch (map) {
    case RecordMap::Nse1:
    case RecordMap::Nse3:
      record(0, 0x3e);
      record(0x40, 0x11e, 2, 0x74);
      break;
    case RecordMap::Nse2:
      record(0, 0x14, 4, 0, true);
      record(0x18, 0x24, 4, 0, true);
      record(0, 0x3e);
      record(0x28, 0x40, 4, 0, true);
      record(0x44, 0x224, 4, 0, true);
      record(0x228, 0x23c, 4, 0, true);
      record(0x240, 0x31e, 2, 0x274);
      break;
    case RecordMap::Nsm1:
      record(0, 0x3e);
      record(0x40, 0x164, 2, 0x74);
      break;
    case RecordMap::Nsb:
      // Ten verbatim SIMlock pairs occupy 0x20..0x10F, so the legacy 0x3E
      // area sum is not a field on NSB. The 0x11C/0x11E checksum covers the
      // complete low area instead.
      record(0, 0x11c, 4);
      record(0x120, 0x1fe, 2, 0x154);
      break;
    case RecordMap::Nse8:
      record(0, 0x11c, 4);
      record(0x120, 0x244, 2, 0x154);
      break;
    default: throw Error("No EEPROM checksum map for this board");
  }
  return report;
}

void provisionEeprom(Bytes& data, const Model& m, const ProvisionIdentity& id,
                     std::string_view seccode) {
  sizeCheck(m, data);
  require(!std::all_of(data.begin(), data.end(), [&](uint8_t b) { return b == data.front(); }),
          "Uniform EEPROM image. Restore a known backup before provisioning records.");
  const auto map = provisionMap(m);
  require(id.imei15.size() == 15, "Invalid IMEI for external EEPROM provisioning");
  require(seccode.size() == 5, "Security code must be five digits");
  std::array<uint8_t, 3> code{};
  for (size_t i = 0; i < 5; ++i) {
    require(seccode[i] >= '0' && seccode[i] <= '9', "Security code must be digits");
    if (i < 4) code[i / 2] |= uint8_t((seccode[i] - '0') << (i % 2 ? 0 : 4));
    else code[2] |= uint8_t((seccode[i] - '0') << 4);
  }
  const size_t pairEnd = size_t(map.simlockOff) + size_t(map.simlockPairs) * 24u;
  require(pairEnd <= data.size() && size_t(map.originalImeiOff) + 8 <= data.size() &&
              size_t(map.secStateOff) + 8 <= data.size() && map.secLevelOff < data.size(),
          "External EEPROM provisioning map lies outside the image");
  if (map.faid704 || map.faid706)
    require(size_t(map.faid704) + 8 <= data.size() && size_t(map.faid706) + 8 <= data.size() &&
                map.faid705 < data.size() && map.faid707 < data.size(),
            "External EEPROM FAID record lies outside the image");
  std::copy(id.imei.begin(), id.imei.end(), data.begin());
  std::copy(id.imeiBcd.begin(), id.imeiBcd.end(), data.begin() + 0x0C);
  std::copy(id.faid.begin(), id.faid.end(), data.begin() + map.flidOff);
  const auto lock2 = encodeRom6Lock2(id.algo, View(id.cobba.data(), id.cobba.size()));
  const auto pad = map.verbatimSimlock ? std::array<uint8_t, 12>{}
                                       : simlockPad(View(id.imei.data(), id.imei.size()));
  for (unsigned pair = 0; pair < map.simlockPairs; ++pair) {
    const uint32_t off = map.simlockOff + pair * 24u;
    for (size_t i = 0; i < 12; ++i) {
      data[off + i] = uint8_t(id.lock1[i] ^ pad[i]);
      data[off + 12 + i] = uint8_t(lock2[i] ^ pad[i]);
    }
  }
  {
    const int check = luhnDigit(id.imei14);
    require(check >= 0, "IMEI must be 14 digits");
    std::array<uint8_t, 8> encoded{};
    for (size_t i = 0; i < 7; ++i) encoded[i] = uint8_t(id.imeiBcd[i] ^ 0x65u);
    encoded[7] = uint8_t(uint8_t(check << 4) ^ 0x65u);
    std::copy(encoded.begin(), encoded.end(), data.begin() + map.originalImeiOff);
  }
  {
    static constexpr std::array<uint8_t, 4> oldKey = {0x00, 0xFF, 0xFF, 0xFF};
    static constexpr std::array<uint8_t, 4> newKey = {0xE2, 0x16, 0x3B, 0xBC};
    const auto& key = map.secCodeNewKey ? newKey : oldKey;
    const std::array<uint8_t, 4> packed{5, code[0], code[1], code[2]};
    std::array<uint8_t, 8> state{};
    for (size_t i = 0; i < 4; ++i)
      state[i] = uint8_t(packed[i] ^ uint8_t(id.imei15[11 + i]) ^ key[i]);
    uint32_t sum = 0x11;
    for (char c : id.imei15) sum += uint8_t(c);
    state[6] = uint8_t((sum >> 8) & 0xFF);
    state[7] = uint8_t(sum & 0xFF);
    std::copy(state.begin(), state.end(), data.begin() + map.secStateOff);
  }
  if (map.faid704 || map.faid706) {
    static constexpr std::array<uint8_t, 8> serial = {'9', '0', '1', '9', '8', '7', '1', 0};
    static constexpr std::array<uint8_t, 8> key = {0x5D, 0x09, 0x16, 0x58,
                                                   0x05, 0x0C, 0x1D, 0x18};
    std::array<uint8_t, 8> derived{};
    for (size_t i = 0; i < 8; ++i) derived[i] = uint8_t(data[0x0C + i] ^ serial[i] ^ key[i]);
    std::copy(derived.begin(), derived.end(), data.begin() + map.faid704);
    std::copy(derived.begin(), derived.end(), data.begin() + map.faid706);
    data[map.faid705] = 1;
    data[map.faid707] = 1;
  }
  auto checked = checkEeprom(m, data);
  data = std::move(checked.corrected);
}

std::string Session::openEeprom(bool restore, bool refresh) {
  require(!resident && supportsResident && !link.emulated() && request.model &&
              request.model->board.i2c.kib, "Select an external EEPROM board and an RS01 bridge");
  beginResident(restore, true, refresh);
  if (request.internalRam) {
    require(id.product == request.model->product, "Internal RAM recovery requires a matching product");
    return "unbound";
  }
  require(haveCobba, "Missing COBBA ID in EEPROM bootstrap");
  require(id.product.empty() || id.product == request.model->product,
          "Installed product code differs from the EEPROM profile");
  return hash(cobbaIdentity);
}

Bytes Session::readEeprom(const std::string& label) {
  require(resident && eepromMode, "Open the EEPROM reader first");
  const auto size = request.model->board.i2c.bytes();
  Bytes data;
  data.reserve(size);
  obs.update(label, 0, size);
  for (uint32_t at = 0; at < size; at += EE_CHUNK) {
    obs.checkpoint();
    link.command("v3 eeget " + hex(at, 4));
    auto page = message(6000);
    unsigned retries = 0;
    while (page.starts_with("EERETRY ")) {
      require(retries < EE_READ_RETRIES && page.size() == 12 && number(page.substr(8), 16) == at,
              "Invalid EEPROM read retry");
      ++retries;
      obs.say("EEPROM transfer CRC failed at 0x" + hex(at, 4) + ". Repeating read " +
              std::to_string(retries) + "/" + std::to_string(EE_READ_RETRIES));
      page = message(6000);
    }
    std::istringstream line(page);
    std::string reply, address, checksum, extra;
    require(bool(line >> reply >> address >> checksum) && !(line >> extra) && reply == "EEPAGE" &&
                number(address, 16) == at && checksum.size() == 8, "Unexpected EEPROM read header");
    auto bytes = link.read(EE_CHUNK, 4000);
    require(bytes.size() == EE_CHUNK && crc(bytes) == number(checksum, 16),
            "EEPROM transfer CRC failed at 0x" + hex(at, 4));
    kept(1 + retries);
    append(data, bytes);
    obs.update(label, at + EE_CHUNK, size);
  }
  return data;
}

void Session::writeEeprom(View image, const std::string& approval, bool refresh) {
  require(!request.internalRam || refresh, "Internal RAM cannot accept replacement data");
  require(resident && station && eepromMode && request.overwrite && approval == hash(image),
          "An EEPROM restore requires an approved full image");
  sizeCheck(*request.model, image);
  obs.checkpoint();
  const auto size = request.model->board.i2c.bytes();
  link.command((refresh ? "v3 eerefresh " : "v3 eestore ") + std::to_string(size) + " " + approval);
  require(message() == (refresh ? "EEREFRESH " : "EESEND ") + std::to_string(size),
          "Station refused the EEPROM image");
  if (!refresh) link.write(image);
  unsigned busy = 0;
  // The station finishes the complete image after accepting it. Drain all
  // acknowledgements before closing the session or honouring a stop.
  for (uint32_t at = 0; at < size; at += EE_CHUNK) {
    std::istringstream line(message(11000));
    std::string reply, address, checksum, extra;
    unsigned count = 0;
    require(bool(line >> reply >> address >> checksum) &&
                (!refresh || (bool(line >> count) && count <= EE_CHUNK / EE_PAGE)) &&
                !(line >> extra) && reply == "EEOK" &&
                number(address, 16) == at && number(checksum, 16) == crc(image.subspan(at, EE_CHUNK)),
            "Invalid EEPROM write reply at 0x" + hex(at, 4));
    busy += count;
    obs.update(refresh ? "EEPROM refresh" : "EEPROM restore", at + EE_CHUNK, size);
  }
  kept(size / EE_CHUNK);
  if (refresh) {
    obs.say("EEPROM refresh  " + std::to_string(size / EE_PAGE) +
            " page writes acknowledged. Observed a busy cycle on " + std::to_string(busy) + ".");
    if (busy != size / EE_PAGE)
      obs.say("Warning. Readback can match on a write-protected chip. "
              "Programming was not confirmed on every page.");
  }
}

void eepromCommand(const Options& o, const Observer& obs) {
  require(o.request.model && o.request.model->board.i2c.kib, "No external EEPROM profile");
  const auto& m = *o.request.model;
  const auto& action = o.eepromAction;
  const bool refresh = action == "refresh";
  const bool restore = action == "restore" || refresh, backup = action == "backup";
  const bool read = action == "read", verify = action == "verify";
  const bool local = action == "check" || action == "repair" || action == "provision";
  require(read || backup || verify || restore || local, "Unknown EEPROM action");
  require(o.files.size() == unsigned(!(backup || read)), "Incorrect EEPROM input count");
  if (!verify && action != "check")
    require(!o.output.empty() && !fs::exists(o.output), "Choose a new EEPROM output path");
  obs.say(std::string(m.name) + "  " + m.product + "  I2C " +
          std::to_string(m.board.i2c.kib) + " KiB  " +
          (m.board.i2c.banked() ? "banked address" : "two-byte address"));
  Image target;
  if (!o.files.empty()) {
    target = load(m, o.files.front());
    obs.say("Input SHA-256 " + hash(target.data));
  }
  if (action == "provision") return provisionOffline(o, m, target.data, obs);
  if (local) return offline(o, m, target.data, obs);
  // A repaired binary has no handset metadata. The original pair can
  // constrain its use to the same phone and the same starting contents.
  std::optional<Image> original;
  if (!o.source.empty()) {
    require(action == "restore" && fs::is_directory(o.source),
            "EEPROM --base requires a paired backup directory for restore");
    original = load(m, o.source);
    original->requireRestorable();
    obs.say("Required original EEPROM SHA-256 " + hash(original->data));
  }
  if (restore && o.request.internalRam)
    require(refresh && target.handset == "unbound",
            "Internal RAM refresh requires a matching pair from an internal RAM backup");
  else if (restore)
    target.requireRestorable();
  require(!refresh || !target.handset.empty(), "Refresh requires a paired EEPROM backup");
  if (restore)
    require(o.request.overwrite && o.approval == hash(target.data),
            "Use --overwrite-eeprom and --confirm with the input SHA-256");
  require(!o.request.port.empty() && !emulatorPort(o.request.port), "Choose an ESP32 --port");
  auto port = openPort(o.request.port);
  Session session(*port, o.request, obs);
  const auto handset = session.openEeprom(restore, refresh);
  if (original)
    require(handset == original->handset, "The original EEPROM backup belongs to another handset");
  if (restore && !target.handset.empty())
    require(handset == target.handset, "This EEPROM backup belongs to another handset");
  if (read || verify) {
    auto data = session.readEeprom("EEPROM read");
    session.finish();
    if (read) return saveImage(o.output, data, obs);
    compareEeprom(target.data, data);
    obs.say("Verified the entire EEPROM  SHA-256 " + hash(data));
    return;
  }
  require(fs::create_directories(o.output), "Cannot create a new EEPROM backup directory");
  auto first = session.readEeprom("EEPROM backup A");
  saveImage(o.output / "A.bin", first, obs);
  auto second = session.readEeprom("EEPROM backup B");
  saveImage(o.output / "B.bin", second, obs);
  compareEeprom(first, second);
  saveText(o.output / "pair.txt", std::string("DCT3-I2C/1 ") + m.name + " " +
           std::to_string(first.size()) + " " + hash(first) + " " + handset + "\n");
  const auto saved = load(m, o.output);
  require(saved.data == first && saved.handset == handset, "EEPROM backup validation failed");
  obs.say("Verified two complete EEPROM reads in " + pathText(o.output));
  if (!restore) return session.finish();
  require(!original || first == original->data,
          "Live EEPROM differs from --base. No pages programmed.");
  require(!refresh || target.data == first, "Live EEPROM differs from the approved refresh image");
  if (refresh || target.data != first)
    session.writeEeprom(target.data, o.approval, refresh);
  else
    obs.say("EEPROM already matches. No pages programmed.");
  auto final = session.readEeprom("EEPROM readback");
  session.finish();
  saveImage(o.output / "readback.bin", final, obs);
  compareEeprom(target.data, final);
  obs.say("Verified every EEPROM byte against the requested image.");
}
}  // namespace dct3
