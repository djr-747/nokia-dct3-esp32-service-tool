#include "eeprom.hpp"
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
      record(0, 0x3e);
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
  const bool local = action == "check" || action == "repair";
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
