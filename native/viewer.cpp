#include "viewer.hpp"
#include "imagecheck.hpp"
#include "provision.hpp"
#include "store.hpp"
#include <algorithm>
#include <iomanip>
#include <sstream>

namespace dct3 {
namespace {
std::string hexWord(View data, uint32_t off, uint32_t len) {
  if (off >= data.size()) return {};
  len = std::min<uint32_t>(len, uint32_t(data.size() - off));
  return encode(data.subspan(off, len));
}
void addField(MemoryView&, ViewSection& sec, std::string name, std::string value,
              std::string origin, std::string checksum, uint32_t start, uint32_t length,
              std::string note = {}, bool editable = false) {
  sec.fields.push_back({std::move(name), std::move(value), std::move(origin),
                        std::move(checksum), std::move(note), start, length, editable});
}
ViewSection& section(MemoryView& view, std::string name) {
  for (auto& s : view.sections)
    if (s.name == name) return s;
  view.sections.push_back({std::move(name), {}});
  return view.sections.back();
}
std::string printable(View data, uint32_t off, uint32_t len) {
  if (off >= data.size()) return {};
  len = std::min<uint32_t>(len, uint32_t(data.size() - off));
  std::string out;
  for (uint32_t i = 0; i < len; ++i) {
    uint8_t c = data[off + i];
    out.push_back(c >= 32 && c < 127 ? char(c) : '.');
  }
  return out;
}
std::string asciiOrHex(View data, uint32_t off, uint32_t len) {
  auto text = printable(data, off, len);
  if (std::all_of(text.begin(), text.end(), [](char c) { return c == '.' || c == ' '; }))
    return hexWord(data, off, len);
  return text;
}
std::string checksumStatus(bool ok) { return ok ? "OK" : "stale"; }
std::string fieldValue(const MemoryView& v, const std::string& prefix) {
  for (const auto& sec : v.sections)
    for (const auto& f : sec.fields)
      if (f.name.starts_with(prefix)) return f.value;
  return {};
}
std::string fieldValueAny(const MemoryView& v, std::initializer_list<const char*> prefixes) {
  for (const auto* prefix : prefixes) {
    auto value = fieldValue(v, prefix);
    if (!value.empty()) return value;
  }
  return {};
}
std::string stripCodePrefix(std::string value) {
  if (value.starts_with("code ")) value.erase(0, 5);
  return value;
}
std::string simlockSummary(const MemoryView& v) {
  std::string out;
  for (const auto& sec : v.sections)
    for (const auto& f : sec.fields)
      if (f.name.find("SIMlock") != std::string::npos) {
        if (!out.empty()) out += "; ";
        out += f.name + "=" + f.value;
      }
  return out;
}
std::string originName(const MemoryContext& context) {
  return context.origin.empty() ? "image-read" : context.origin;
}
struct SimlockSlotEdit {
  unsigned index = 0;
  std::array<uint8_t, 24> bytes{};
};
SimlockSlotEdit parseSimlockSlotEdit(std::string_view text, unsigned maxSlots) {
  require(!text.empty(), "SIMlock slot must be INDEX:HEX (24 bytes)");
  const auto colon = text.find(':');
  require(colon != std::string_view::npos && colon > 0 && colon + 1 < text.size(),
          "SIMlock slot must be INDEX:HEX (24 bytes)");
  unsigned index = 0;
  for (char c : text.substr(0, colon)) {
    require(c >= '0' && c <= '9', "SIMlock slot index must be numeric");
    index = index * 10 + unsigned(c - '0');
  }
  require(index >= 1 && index <= maxSlots,
          "SIMlock slot index must be between 1 and " + std::to_string(maxSlots));
  auto bytes = decode(std::string(text.substr(colon + 1)));
  require(bytes.size() == 24, "SIMlock slot must be 24 bytes (48 hex characters)");
  SimlockSlotEdit out;
  out.index = index;
  std::copy(bytes.begin(), bytes.end(), out.bytes.begin());
  return out;
}
void addDerivedIdentityFields(MemoryView& view, ViewSection& sec, const Model& m,
                              View record, uint32_t recordStart, uint32_t recordLen,
                              const MemoryContext& context) {
  std::string cobbaHex;
  std::array<uint8_t, 4> cobba{};
  bool haveCobba = false;
  if (!context.cobba.empty()) {
    auto bytes = decode(context.cobba);
    if (bytes.size() == 4) {
      std::copy(bytes.begin(), bytes.end(), cobba.begin());
      cobbaHex = encode(View(cobba.data(), cobba.size()));
      haveCobba = true;
    }
  }
  bool haveCrc = false;
  std::array<uint8_t, 4> flashCrc{};
  if (record.size() >= 12 && haveCobba) {
    try {
      flashCrc = decodeFaidFlashCrc(m, record.subspan(0, 12),
                                    View(cobba.data(), cobba.size()));
      haveCrc = true;
      addField(view, sec, "COBBA", cobbaHex, "derived", "OK", recordStart, recordLen,
               "COBBA context used to decode FLID/FAID records");
      addField(view, sec, "Flash CRC", encode(View(flashCrc.data(), flashCrc.size())),
               "derived", "OK", recordStart, recordLen,
               "decoded from FLID/FAID with the board COBBA");
    } catch (const Error&) {
    }
  }
  if (!context.msid.empty()) {
    try {
      auto msid = decode(context.msid);
      if (msid.size() == 13)
        addField(view, sec, "MSID", encode(View(msid.data(), msid.size())), "service-read",
                 "OK", recordStart, recordLen, "MSID supplied by the board/identity context");
    } catch (const Error&) {
    }
  } else if (haveCrc && haveCobba) {
    auto hash = defaultHash4(m.name, algoForModel(m));
    auto msid = mintMsid(algoForModel(m), View(flashCrc.data(), flashCrc.size()),
                         View(cobba.data(), cobba.size()),
                         View(hash.data(), hash.size()));
    addField(view, sec, "MSID", encode(View(msid.data(), msid.size())), "derived", "OK",
             recordStart, recordLen, "derived from decoded Flash CRC, COBBA and hash");
  }
}
struct Interval {
  uint32_t start, end;
  bool identity = false, calibration = false, checksum = false, noki = false;
};
std::vector<Interval> categories(const MemoryView& view) {
  std::vector<Interval> out;
  auto add = [&](uint32_t start, uint32_t len, bool id, bool cal, bool cks, bool noki) {
    if (!len) return;
    out.push_back({start, start + len, id, cal, cks, noki});
  };
  auto identityName = [](const std::string& name) {
    return name.find("IMEI") != std::string::npos ||
           name.find("Original") != std::string::npos ||
           name.find("FLID") != std::string::npos ||
           name.find("FAID") != std::string::npos ||
           name.find("Security") != std::string::npos ||
           name.find("SIMlock") != std::string::npos ||
           name.find("Lock") != std::string::npos ||
           name.find("Serial") != std::string::npos ||
           name.find("MSID") != std::string::npos ||
           name.find("FLASH-ID") != std::string::npos;
  };
  for (const auto& sec : view.sections) {
    bool secCal = sec.name.find("Calibration") != std::string::npos;
    bool secNoki = sec.name.find("NokiX") != std::string::npos;
    for (const auto& f : sec.fields) {
      bool id = identityName(f.name) || sec.name.find("Identity") != std::string::npos ||
                sec.name.find("Security") != std::string::npos ||
                sec.name.find("SIMlock") != std::string::npos ||
                sec.name.find("FAID") != std::string::npos;
      bool cks = f.name.find("Checksum") != std::string::npos ||
                 f.name.find("checksum") != std::string::npos;
      bool cal = secCal || f.name.find("Calibration") != std::string::npos;
      bool noki = secNoki || f.name.find("NokiX") != std::string::npos ||
                  f.name.find("kill_") != std::string::npos;
      if (f.name.find("Checksum") != std::string::npos ||
          f.name.find("checksum") != std::string::npos)
        id = false;
      add(f.start, f.length, id, cal, cks, noki);
    }
  }
  return out;
}
std::string rangeLabel(const std::vector<Interval>& ints, uint32_t start, uint32_t len,
                       bool nokiFlag) {
  bool id = false, cal = false, cks = false, noki = nokiFlag, firmware = false, settings = false;
  (void)firmware;
  (void)settings;
  for (const auto& i : ints)
    if (start < i.end && start + len > i.start) {
      id |= i.identity;
      cal |= i.calibration;
      cks |= i.checksum;
      noki |= i.noki;
    }
  std::string label;
  auto add = [&](const char* x) {
    if (!label.empty()) label += "/";
    label += x;
  };
  if (noki) add("NokiX patch");
  if (id) add("identity");
  if (cal) add("calibration");
  if (cks) add("checksum");
  if (label.empty()) add("other");
  return label;
}
uint32_t findBytes(View data, View needle) {
  if (needle.empty() || data.size() < needle.size()) return UINT32_MAX;
  for (size_t i = 0; i + needle.size() <= data.size(); ++i)
    if (std::equal(needle.begin(), needle.end(), data.begin() + ptrdiff_t(i)))
      return uint32_t(i);
  return UINT32_MAX;
}
}  // namespace

std::vector<std::string> hexDumpLines(View data, uint32_t start, uint32_t length,
                                      unsigned width) {
  std::vector<std::string> out;
  if (data.empty() || width == 0) return out;
  start = std::min<uint32_t>(start, uint32_t(data.size()));
  uint32_t end = std::min<uint32_t>(uint32_t(data.size()), start + length);
  if (!length) end = std::min<uint32_t>(uint32_t(data.size()), start + width * 8);
  for (uint32_t off = start; off < end; off += width) {
    std::ostringstream s;
    s << std::uppercase << std::hex << std::setfill('0') << std::setw(8) << off << "  ";
    for (unsigned i = 0; i < width; ++i) {
      if (off + i < data.size()) s << std::setw(2) << unsigned(data[off + i]);
      else s << "  ";
      s << ((i == width / 2 - 1) ? "  " : " ");
    }
    s << " |";
    for (unsigned i = 0; i < width && off + i < data.size(); ++i) {
      uint8_t c = data[off + i];
      s << (c >= 32 && c < 127 ? char(c) : '.');
    }
    s << "|";
    out.push_back(s.str());
  }
  return out;
}

Bytes loadEepromForViewer(const Model& m, const fs::path& path) {
  require(m.board.i2c.kib, "No external EEPROM profile");
  const auto bytes = m.board.i2c.bytes();
  if (!fs::is_directory(path)) return readFile(path, bytes);
  auto manifest = readFile(path / "pair.txt");
  std::istringstream in(std::string(manifest.begin(), manifest.end()));
  std::string version, modelName, digest, handset, extra;
  uint32_t count = 0;
  require(bool(in >> version >> modelName >> count >> digest >> handset) && !(in >> extra) &&
              version == "DCT3-I2C/1" && modelName == m.name && count == bytes,
          "Invalid or mismatched EEPROM backup manifest");
  auto a = readFile(path / "A.bin", bytes);
  require(hash(a) == digest, "EEPROM backup manifest digest mismatch");
  return a;
}

MemoryView inspectMemory(const Model& m, View data, bool eeprom,
                         const MemoryContext& context) {
  MemoryView view;
  const std::string origin = originName(context);
  view.kind = eeprom ? "external-eeprom" : "in-flash";
  view.model = m.name;
  view.size = uint32_t(data.size());
  if (eeprom) {
    require(m.board.i2c.kib && data.size() == m.board.i2c.bytes(),
            "EEPROM image size differs from the selected model");
    auto check = checkEeprom(m, data);
    auto id = decodeEepromIdentity(m, data);
    auto layout = eepromLayout(m);
    auto& identity = section(view, "Identity (record 0x0001)");
    addField(view, identity, "IMEI record", id.imei.empty() ? hexWord(data, 0, 12) : id.imei,
             origin, id.imei.empty() ? "plausibility warning" : "OK", 0, 12,
             "encoded IMEI record");
    addField(view, identity, "IMEI BCD", id.imei.empty() ? hexWord(data, 0x0C, 7) : id.imei,
             origin, id.imei.empty() ? "plausibility warning" : "OK", 0x0C, 7,
             "7-byte BCD identity");
    addField(view, identity, "FLID/FAID", hexWord(data, layout.flidOff, 12), origin,
             "unknown", layout.flidOff, 12,
             "encoded FLID/FAID (flash seed, COBBA, hash)");
    if (size_t(layout.flidOff) + 12 <= data.size())
      addDerivedIdentityFields(view, identity, m,
                               View(data).subspan(layout.flidOff, 12), layout.flidOff, 12,
                               context);
    addField(view, identity, "Original IMEI mirror",
             id.originalImei.empty() ? hexWord(data, layout.originalImeiOff, 8)
                                     : id.originalImei,
             origin, id.originalImei.empty() ? "plausibility warning" : "OK",
             layout.originalImeiOff, 8, "encoded original-IMEI mirror");
    std::string secValue = id.seccode.empty() ? hexWord(data, layout.secStateOff, 8)
                                              : ("code " + id.seccode);
    std::string secCheck = "unknown";
    if (!id.imei.empty()) {
      uint32_t sum = 0x11;
      for (char c : id.imei) sum += uint8_t(c);
      auto stored = uint16_t(be(data, layout.secStateOff + 6, 2));
      secCheck = stored == (sum & 0xFFFFu) ? "OK" : "stale";
    }
    addField(view, identity, "Security state 0x0701", secValue, origin, secCheck,
             layout.secStateOff, 8, "cipher[4], reserved[2], identity checksum[2]");
    addField(view, identity, "Security level 0x0702",
             layout.secLevelOff < data.size() ? hexWord(data, layout.secLevelOff, 1) : "",
             origin, "OK", layout.secLevelOff, 1, "security-level byte");
    if (!id.originalImei.empty() && !id.imei.empty() && id.originalImei != id.imei)
      view.warnings.push_back("Original IMEI mirror differs from current IMEI: " + id.originalImei);
    if (id.imei.empty()) view.warnings.push_back("IMEI unavailable or malformed in EEPROM");
    auto& sim = section(view, "SIMlock");
    for (unsigned pair = 0; pair < layout.simlockPairs; ++pair) {
      uint32_t off = uint32_t(layout.simlockOff) + pair * 24u;
      addField(view, sim, "SIMlock pair " + std::to_string(pair + 1),
               hexWord(data, off, 24), origin, "unknown", off, 24,
               std::string(layout.verbatimSimlock ? "verbatim" : "masked") +
                   " 24-byte pair slot");
    }
    if (layout.faid704 || layout.faid706) {
      auto& faid = section(view, "FAID / derived records");
      if (layout.faid704)
        addField(view, faid, "FAID derived 0x0704", hexWord(data, layout.faid704, 8),
                 origin, "unknown", layout.faid704, 8, "5110/5110i identity-derived record");
      if (layout.faid706)
        addField(view, faid, "FAID derived 0x0706", hexWord(data, layout.faid706, 8),
                 origin, "unknown", layout.faid706, 8, "5110/5110i identity-derived mirror");
      if (layout.faid705)
        addField(view, faid, "FAID marker 0x0705", hexWord(data, layout.faid705, 1),
                 origin, "OK", layout.faid705, 1, "presence marker");
      if (layout.faid707)
        addField(view, faid, "FAID marker 0x0707", hexWord(data, layout.faid707, 1),
                 origin, "OK", layout.faid707, 1, "presence marker");
    }
    auto& cks = section(view, "Checksums");
    for (const auto& r : check.records) {
      std::string status = checksumStatus(r.stored == r.expected);
      addField(view, cks, "Checksum @ 0x" + hex(r.offset, 4), hex(r.stored, 2 * r.width),
               "derived", status, r.offset, r.width,
               "expected " + hex(r.expected, 2 * r.width));
    }
    auto& cal = section(view, "Calibration / unknown (read-only)");
    uint32_t calStart = 0x40, calLen = 0;
    switch (m.board.i2c.records) {
      case RecordMap::Nse2:
        calStart = 0x240;
        calLen = 0xDF;
        break;
      case RecordMap::Nsb:
        calStart = 0x120;
        calLen = 0xDE;
        break;
      case RecordMap::Nse8:
        calStart = 0x120;
        calLen = 0x124;
        break;
      case RecordMap::Nme3:
        calStart = 0x40;
        calLen = 0x14A - calStart;
        break;
      case RecordMap::Nsm1:
        calStart = 0x40;
        calLen = 0x124;
        break;
      default:
        calStart = 0x40;
        calLen = 0xDE;
        break;
    }
    addField(view, cal, "Calibration/tune region", "(non-identity data)", origin, "unknown",
             calStart, calLen, "calibration/tune/unknown bytes; not editable as identity");
    for (const auto& r : check.records)
      if (r.offset == 0x3E || r.offset == 0x164 || r.offset == 0x11C || r.offset == 0x14A)
        addField(view, cal, "Calibration/tune checksum @ 0x" + hex(r.offset, 4),
                 hex(r.stored, 2 * r.width), "derived",
                 checksumStatus(r.stored == r.expected), r.offset, r.width,
                 "expected " + hex(r.expected, 2 * r.width));
    if (check.changes) view.warnings.push_back(
        std::to_string(check.changes) + " EEPROM checksum mismatch" +
        (check.changes == 1 ? "" : "es"));
    view.summary = std::string(m.name) + " external EEPROM  " + std::to_string(data.size()) +
                   " bytes  IMEI " + (id.imei.empty() ? "(unavailable)" : id.imei) +
                   "  checksums " + (check.changes ? "stale" : "OK");
    return view;
  }

  require(data.size() == m.size(), "Flash image size differs from the selected model");
  auto report = analyzeImage(m, data);
  auto id = inspectRom6Identity(m, data);
  const auto& records = settingsProfile(m, data);
  if (&records != &m)
    view.warnings.push_back(std::string("Using the ") + records.product +
                            " EEPROM record layout on the " + m.name + " board.");
  View partition = m.settings ? View(data).subspan(m.settings - Base) : View(data);
  uint32_t payload = 0;
  bool haveIdentity = m.settings && locateRom6Identity(partition, payload);
  uint32_t identityBase = haveIdentity ? (m.settings - Base) + payload : 0;
  auto& mcu = section(view, "MCU");
  for (size_t i = 0; i < report.mcuBlocks.size(); ++i) {
    const auto& b = report.mcuBlocks[i];
    uint32_t off = b.start - Base;
    addField(view, mcu, "MCU block " + std::to_string(i + 1),
             range(b.start, b.end + 1), origin,
             report.mcuChecksumBypassed() ? "intentional bypass"
             : checksumStatus(report.mcuChecksumOk),
             off, b.end - b.start + 1, "CPU block table entry");
  }
  addField(view, mcu, "MCU header checksum", hexWord(data, 0x22, 2), "derived",
           report.mcuChecksumBypassed() ? "intentional bypass"
           : checksumStatus(report.mcuChecksumOk),
           0x22, 2, "stored " + hex(report.mcuChecksumStored, 4) + " expected " +
                        hex(report.mcuChecksumComputed, 4));
  if (report.footerFound && report.endOfPpm >= Base + 6) {
    uint32_t off = report.endOfPpm - 6 - Base;
    addField(view, mcu, "MCU footer checksum", hexWord(data, off, 2), "derived",
             report.mcuChecksumBypassed() ? "intentional bypass"
             : checksumStatus(report.mcuChecksumFooter == report.mcuChecksumStored),
             off, 2, "stored " + hex(report.mcuChecksumFooter, 4));
  }
  auto& noki = section(view, "NokiX patches");
  if (report.faidCheckKilled) {
    uint32_t off = findBytes(data, View(KilledFaidFlashSeed.data(), KilledFaidFlashSeed.size()));
    addField(view, noki, "NokiX kill_faid_check",
             off == UINT32_MAX ? "DEADFA1D sentinel" : "DEADFA1D sentinel", "derived",
             "intentional bypass", off == UINT32_MAX ? 0 : off, 4,
             "MCU FAID comparison bypass; PPM-end seed erased");
  }
  if (report.ppmEndChecksumKilled && report.endOfPpm >= Base + 6) {
    addField(view, noki, "PPM-end seed erased", hexWord(data, report.endOfPpm - 6 - Base, 4),
             "derived", "intentional bypass", report.endOfPpm - 6 - Base, 4,
             "four-byte seed erased by kill_faid_check");
  }
  if (report.mcuChecksumKilled)
    addField(view, noki, "NokiX kill_mcu_check", hexWord(data, 0x22, 2), "derived",
             "intentional bypass", 0x22, 2, "DEAD header bypass preserved");
  auto& ppm = section(view, "PPM");
  for (size_t i = 0; i < report.ppmBlocks.size(); ++i) {
    const auto& b = report.ppmBlocks[i];
    uint32_t off = b.range.start - Base;
    addField(view, ppm, "PPM block " + std::to_string(i + 1),
             range(b.range.start, b.range.end + 1), origin,
             checksumStatus(b.checksumOk), off, b.range.end - b.range.start + 1,
             "stored " + hex(b.storedChecksum, 8) + " expected " +
                 hex(b.computedChecksum, 8));
  }
  auto& pmm = section(view, "PMM");
  for (size_t i = 0; i < report.pmmBlocks.size(); ++i) {
    for (size_t j = 0; j < report.pmmBlocks[i].entries.size(); ++j) {
      const auto& e = report.pmmBlocks[i].entries[j];
      uint32_t off = e.start - Base + 12;
      uint32_t len = e.dataLength;
      addField(view, pmm, "PMM entry " + std::to_string(i + 1) + "." + std::to_string(j + 1),
               asciiOrHex(data, off, len), origin, checksumStatus(e.checksumOk),
               e.start - Base, std::max<uint32_t>(e.dataLength, 12),
               "type 0x" + hex(e.blockType, 2) + " index " + std::to_string(e.blockIndex) +
                   " data " + hexWord(data, off, len));
    }
  }
  auto& ee = section(view, "EEPROM/settings");
  for (const auto& b : report.eepromBlocks) {
    uint32_t off = b.range.start - Base;
    addField(view, ee, "EEPROM block", range(b.range.start, b.range.end + 1), origin,
             "unknown", off, b.range.end - b.range.start + 1,
             "settings/identity block");
    addField(view, ee, "EEPROM checksum 1", hexWord(data, off + b.checksum1Offset, 2),
             "derived", checksumStatus(b.checksum1Ok), off + b.checksum1Offset, 2,
             "stored " + hex(b.storedChecksum1, 4) + " expected " +
                 hex(b.expectedChecksum1, 4));
    addField(view, ee, "EEPROM checksum 2", hexWord(data, off + b.checksum2Offset, 2),
             "derived", checksumStatus(b.checksum2Ok), off + b.checksum2Offset, 2,
             "stored " + hex(b.storedChecksum2, 4) + " expected " +
                 hex(b.expectedChecksum2, 4));
    if (b.imeiMirrorOk)
      addField(view, ee, "IMEI security mirror status", "OK", "derived", "OK",
               off + 0x162, 6, "matches IMEI record");
    else
      addField(view, ee, "IMEI security mirror status", "MISMATCH", "derived",
               "plausibility warning", off + 0x162, 6, "security mirror differs from IMEI");
  }
  if (haveIdentity) {
    auto addIdentity = [&](std::string name, std::string value, std::string checksum,
                           uint16_t rel, uint32_t len, std::string note) {
      addField(view, ee, std::move(name), std::move(value), origin, std::move(checksum),
               identityBase + rel, len, std::move(note));
    };
    addIdentity("IMEI record", id.imei.empty() ? hexWord(data, identityBase, 12) : id.imei,
                id.imei.empty() ? "plausibility warning" : "OK", 0x00, 12,
                "encoded IMEI record");
    addIdentity("IMEI BCD", id.imei.empty() ? hexWord(data, identityBase + 0x0C, 7) : id.imei,
                id.imei.empty() ? "plausibility warning" : "OK", 0x0C, 7, "7-byte BCD identity");
    addIdentity("FLID/FAID", hexWord(data, identityBase + 0x14, 12), "unknown", 0x14, 12,
                "encoded FLID/FAID");
    addIdentity("SIMlock lock1", hexWord(data, identityBase + 0x20, 12), "unknown", 0x20, 12,
                "pair record 1");
    addIdentity("SIMlock lock2", hexWord(data, identityBase + 0x2C, 12), "unknown", 0x2C, 12,
                "pair record 2");
    addDerivedIdentityFields(view, ee, m, View(data).subspan(identityBase + 0x14, 12),
                             identityBase + 0x14, 12, context);
    addIdentity("Security code", id.seccode.empty() ? hexWord(data, identityBase + 0x110, 3)
                                                    : id.seccode,
                id.seccode.empty() ? "plausibility warning" : "OK", 0x110, 3,
                "3-byte BCD security code");
    addIdentity("Identity checksum", hexWord(data, identityBase + 0x11C, 4), "unknown", 0x11C,
                4, "identity-block checksum directory");
    if (!id.serial.empty())
      addIdentity("Device serial", id.serial, "OK", 0x128, 9, "9-character device serial");
    const auto origOff = id.originalOffset;
    if (origOff)
      addIdentity("Original IMEI mirror",
                  id.originalImei.empty() ? hexWord(data, identityBase + origOff, 8)
                                          : id.originalImei,
                  id.originalImei.empty() ? "plausibility warning" : "OK",
                  uint16_t(origOff), 8, "encoded original-IMEI mirror");
    const auto secOff = id.securityOffset;
    if (secOff)
      addIdentity("Security state 0x0701",
                  id.seccode.empty() ? hexWord(data, identityBase + secOff, 8)
                                     : ("code " + id.seccode),
                  id.seccode.empty() ? "unknown" : "OK", uint16_t(secOff), 8,
                  "cipher[4], reserved[2], identity checksum[2]");
    if (fieldValue(view, "Flash CRC").empty()) {
      if (report.faidCheckKilled) {
        uint32_t seedOff = report.endOfPpm >= Base + 6 ? report.endOfPpm - 6 - Base : 0x22;
        addField(view, ee, "Flash CRC", "deadfa1d", "derived", "intentional bypass",
                 seedOff, 4, "NokiX kill_faid_check flash seed sentinel");
      } else if (imageFlashSeed(m, data, report)) {
        const auto seedOff = (report.footerFound ? report.endOfPpm : m.settings) - Base - 4;
        addField(view, ee, "Flash CRC", hexWord(data, seedOff, 4), "derived", "OK",
                 seedOff, 4, "PPM-end flash seed");
      }
    }
    if (!id.originalImei.empty() && !id.imei.empty() && id.originalImei != id.imei)
      view.warnings.push_back("Original IMEI mirror differs from IMEI: " + id.originalImei);
    if (id.imei.empty()) view.warnings.push_back("IMEI unavailable or malformed in flash identity");
  } else if (m.settings) {
    view.warnings.push_back("No active ROM6 identity frame found in settings partition");
  }
  auto& cal = section(view, "Calibration / unknown (read-only)");
  if (records.calibCksum) {
    uint32_t off = records.calibCksum - Base;
    auto stored = uint16_t(be(data, off, 2));
    addField(view, cal, "Calibration checksum @ " + hex(records.calibCksum), hex(stored, 4),
             origin, stored == records.calibStale ? "stale" : (stored == records.calibValue ? "OK" : "unknown"),
             off, 2, "stale " + hex(records.calibStale, 4) + " expected " + hex(records.calibValue, 4));
  }
  if (m.settings) {
    uint32_t off = m.settings - Base;
    uint32_t len = std::min<uint32_t>(haveIdentity ? payload : 0x26,
                                      uint32_t(data.size() - off));
    addField(view, cal, "EEPROM frame header / calibration", hexWord(data, off, len),
             origin, "unknown", off, len,
             "non-identity settings/calibration bytes; not editable as identity");
  }
  if (!report.issues.empty())
    for (const auto& issue : report.issues) view.warnings.push_back(issue);
  view.summary = std::string(m.name) + " in-flash  " + std::to_string(data.size()) +
                 " bytes  IMEI " + (id.imei.empty() ? "(unavailable)" : id.imei) +
                 (report.faidBypassed() ? "  NokiX bypass" : "") +
                 "  " + (report.ok() ? "checksums OK" : "checksum mismatch");
  return view;
}

MemoryDiff diffMemory(const Model& m, View before, View after, bool eeprom,
                      const Json* recipe, const MemoryContext& context) {
  MemoryDiff diff;
  if (before.size() != after.size())
    throw Error("Cannot diff images with different sizes");
  auto va = inspectMemory(m, before, eeprom, context);
  auto vb = inspectMemory(m, after, eeprom, context);
  if (!eeprom) {
    switch (checkStoredSettings(m, before, after)) {
      case SettingsReadback::Matched:
        diff.storedSettings = "Store A field 0701 matches across both images.";
        break;
      case SettingsReadback::Different:
        diff.storedSettings = "Store A field 0701 differs between the images.";
        break;
      case SettingsReadback::Incomplete:
        diff.storedSettings = "Cannot compare field 0701. Check Store A in both images.";
        break;
      case SettingsReadback::Unmapped: break;
    }
  }
  auto ints = categories(vb);
  auto intsA = categories(va);
  ints.insert(ints.end(), intsA.begin(), intsA.end());
  uint32_t settingsStart = eeprom ? 0 : (m.settings ? m.settings - Base : uint32_t(before.size()));
  std::vector<uint8_t> changed(before.size(), 0);
  for (size_t i = 0; i < before.size(); ++i)
    if (before[i] != after[i]) changed[i] = 1;
  auto coveredChecksum = [&](uint32_t start, uint32_t len, bool& overlapId, bool& overlapCal,
                             bool& overlapNoki) {
    overlapId = overlapCal = overlapNoki = false;
    bool allCks = true;
    for (uint32_t i = start; i < start + len; ++i) {
      bool cks = false;
      for (const auto& in : ints)
        if (i >= in.start && i < in.end) {
          cks |= in.checksum;
          overlapId |= in.identity;
          overlapCal |= in.calibration;
          overlapNoki |= in.noki;
        }
      allCks &= cks;
    }
    return allCks;
  };
  bool allChangesChecksum = true;
  bool anyNoki = false;
  for (size_t i = 0; i < before.size();) {
    if (!changed[i]) {
      ++i;
      continue;
    }
    size_t start = i;
    while (i < before.size() && changed[i]) ++i;
    uint32_t s = uint32_t(start), len = uint32_t(i - start);
    bool overlapId = false, overlapCal = false, overlapNoki = false;
    bool onlyCks = coveredChecksum(s, len, overlapId, overlapCal, overlapNoki);
    if (!onlyCks) allChangesChecksum = false;
    if (s < settingsStart) diff.firmwareChanged = true;
    else diff.settingsChanged = true;
    if (eeprom) diff.settingsChanged = true;
    diff.identityChanged |= overlapId;
    diff.calibrationChanged |= overlapCal;
    anyNoki |= overlapNoki;
    std::string label = rangeLabel(ints, s, len, overlapNoki);
    if (s < settingsStart && !overlapId && !overlapCal && !overlapNoki && !onlyCks)
      label = "firmware";
    else if (!eeprom && s >= settingsStart && !overlapId && !overlapCal && !overlapNoki &&
             !onlyCks)
      label = "settings";
    diff.ranges.push_back({s, len, label});
  }
  if (!eeprom) {
    auto ra = analyzeImage(m, before), rb = analyzeImage(m, after);
    if (ra.faidCheckKilled != rb.faidCheckKilled ||
        ra.mcuChecksumKilled != rb.mcuChecksumKilled)
      diff.nokiXChanged = true;
  }
  diff.nokiXChanged |= anyNoki;
  diff.checksumOnly = !diff.ranges.empty() && allChangesChecksum && !diff.nokiXChanged &&
                      !diff.identityChanged && !diff.calibrationChanged;
  if (diff.checksumOnly) {
    diff.firmwareChanged = false;
    diff.settingsChanged = false;
  }
  auto addDelta = [&](const char* label, std::string a, std::string b,
                      bool includeUnavailable = false) {
    if (!a.empty() && a == b) return;
    if (!includeUnavailable && a.empty() && b.empty()) return;
    diff.identityDelta.push_back(std::string(label) + ": " + (a.empty() ? "(unavailable)" : a) +
                                 " -> " + (b.empty() ? "(unavailable)" : b));
  };
  auto deltaField = [&](const char* label, std::initializer_list<const char*> prefixes,
                        bool stripCode = false) {
    auto a = fieldValueAny(va, prefixes), b = fieldValueAny(vb, prefixes);
    if (stripCode) {
      a = stripCodePrefix(std::move(a));
      b = stripCodePrefix(std::move(b));
    }
    addDelta(label, std::move(a), std::move(b));
  };
  deltaField("IMEI", {"IMEI BCD"});
  deltaField("Original IMEI", {"Original IMEI mirror"});
  const auto flidA = fieldValue(va, "FLID/FAID"), flidB = fieldValue(vb, "FLID/FAID");
  const bool flidChanged = !flidA.empty() && flidA != flidB;
  auto deltaWithFallback = [&](const char* label, const char* prefix,
                               const std::string& fallbackA,
                               const std::string& fallbackB) {
    auto a = fieldValue(va, prefix), b = fieldValue(vb, prefix);
    if (a.empty() && b.empty() && flidChanged) {
      a = fallbackA;
      b = fallbackB;
    }
    addDelta(label, std::move(a), std::move(b));
  };
  deltaWithFallback("COBBA", "COBBA",
                    "encoded key unavailable (FLID/FAID " + flidA + ")",
                    "encoded key unavailable (FLID/FAID " + flidB + ")");
  deltaWithFallback("MSID", "MSID",
                    "derived identity changed (FLID/FAID " + flidA + ")",
                    "derived identity changed (FLID/FAID " + flidB + ")");
  deltaWithFallback("Flash CRC", "Flash CRC", "encoded in FLID/FAID " + flidA,
                    "encoded in FLID/FAID " + flidB);
  deltaField("Security code", {"Security code", "Security state 0x0701"}, true);
  if (!eeprom) deltaField("Device serial", {"Device serial"});
  deltaField("FLID/FAID", {"FLID/FAID"});
  addDelta("SIMlock", simlockSummary(va), simlockSummary(vb));
  if (diff.identityDelta.empty()) diff.identityDelta.push_back("No decoded identity field changes");
  if (recipe) {
    if (recipe->contains("name"))
      diff.recipeNotes.push_back("Recipe " + (*recipe)["name"].stringOr() +
                                 "  model " + (*recipe)["model"].stringOr());
    if (recipe->contains("detected") && (*recipe)["detected"].isObject() &&
        (*recipe)["detected"].contains("donor_imei"))
      diff.recipeNotes.push_back("Recipe donor IMEI " +
                                 (*recipe)["detected"]["donor_imei"].stringOr());
    if (diff.firmwareChanged && !diff.settingsChanged)
      diff.recipeNotes.push_back("Program/firmware change; settings and calibration preserved");
    if (diff.identityChanged)
      diff.recipeNotes.push_back("Identity fields changed; check identity revision and recipe donor policy");
    if (diff.calibrationChanged)
      diff.recipeNotes.push_back("Calibration changed; verify against the board profile before writing");
    if (diff.nokiXChanged)
      diff.recipeNotes.push_back("NokiX patch state changed; expected only when switching bypass recipes");
  }
  std::string summary = diff.identical() ? "Byte-identical" : "Changed ranges " +
                                                              std::to_string(diff.ranges.size());
  auto flag = [&](bool v, const char* name) {
    if (v) summary += std::string("  ") + name;
  };
  flag(diff.firmwareChanged, "firmware");
  flag(diff.settingsChanged, "settings");
  flag(diff.identityChanged, "identity");
  flag(diff.calibrationChanged, "calibration");
  flag(diff.checksumOnly, "checksum-only");
  flag(diff.nokiXChanged, "NokiX");
  diff.summary = summary;
  return diff;
}

MemoryEditResult editMemory(const Model& m, View source, bool eeprom,
                            const MemoryEditOptions& opt) {
  MemoryEditResult result;
  result.before = inspectMemory(m, source, eeprom);
  Bytes out(source.begin(), source.end());
  if (eeprom) {
    require(m.board.i2c.kib && source.size() == m.board.i2c.bytes(),
            "EEPROM image size differs from the selected model");
    auto cur = decodeEepromIdentity(m, source);
    auto layout = eepromLayout(m);
    auto sourceCheck = checkEeprom(m, source);
    for (const auto& r : sourceCheck.records)
      if (r.stored != r.expected)
        result.warnings.push_back(
            "Checksum repair would sign over source EEPROM data covered by stale checksum @ 0x" +
            hex(r.offset, 4) + " (stored " + hex(r.stored, 2 * r.width) + " expected " +
            hex(r.expected, 2 * r.width) + "); verify it is not corrupted");
    std::optional<SimlockSlotEdit> slotEdit;
    if (!opt.simlockSlot.empty()) {
      require(!opt.fixSimlock, "Choose either --fix-simlock or --simlock-slot");
      slotEdit = parseSimlockSlotEdit(opt.simlockSlot, layout.simlockPairs);
    }
    std::string imei = opt.imei.empty() ? cur.imei : opt.imei;
    std::string imei14, imei15;
    require(!imei.empty() && parseImei(imei, imei14, imei15),
            "Supply a valid --imei for EEPROM edit");
    std::string source14, source15;
    require(parseImei(imei, source14, source15), "Invalid IMEI");
    std::string seccode = opt.seccode.empty() ? (cur.seccode.empty() ? "12345" : cur.seccode)
                                               : opt.seccode;
    require(seccode.size() == 5 &&
                std::all_of(seccode.begin(), seccode.end(),
                            [](unsigned char c) { return c >= '0' && c <= '9'; }),
            "Security code must be five digits");
    std::string original = opt.originalImei;
    if (original.empty()) {
      if (!opt.imei.empty()) original = imei;
      else original = cur.originalImei.empty() ? imei : cur.originalImei;
    }
    std::string orig14, orig15;
    require(parseImei(original, orig14, orig15), "Invalid original IMEI");
    std::array<uint8_t, 4> cobba{}, flashCrc{}, hash{};
    bool haveCobba = false, haveFlash = false, haveHash = false;
    if (!opt.msid.empty()) {
      auto msid = decode(opt.msid);
      require(msid.size() == 13, "MSID must be 13 bytes");
      decodeMsid(View(msid), flashCrc, cobba, hash);
      haveCobba = haveFlash = haveHash = true;
      if (!opt.cobba.empty()) {
        auto c = decode(opt.cobba);
        require(c.size() == 4 && std::equal(c.begin(), c.end(), cobba.begin()),
                "COBBA conflicts with --msid");
      }
    }
    if (!opt.cobba.empty()) {
      auto c = decode(opt.cobba);
      require(c.size() == 4, "COBBA must be four bytes");
      if (haveCobba)
        require(std::equal(c.begin(), c.end(), cobba.begin()), "COBBA conflicts with --msid");
      std::copy(c.begin(), c.end(), cobba.begin());
      haveCobba = true;
    }
    require(haveCobba, "Supply --cobba or --msid for an EEPROM identity edit");
    if (!opt.flashCrc.empty()) {
      auto f = decode(opt.flashCrc);
      require(f.size() == 4, "Flash CRC/seed must be four bytes");
      if (haveFlash)
        require(std::equal(f.begin(), f.end(), flashCrc.begin()), "Flash CRC conflicts with --msid");
      std::copy(f.begin(), f.end(), flashCrc.begin());
      haveFlash = true;
    }
    if (!haveFlash) result.warnings.push_back("No flash seed supplied; using the model default for EEPROM");
    auto id = buildIdentity(m, imei, View(cobba), haveFlash ? std::optional<View>(View(flashCrc.data(), flashCrc.size())) : std::nullopt,
                            haveHash ? std::optional<View>(View(hash.data(), hash.size())) : std::nullopt, false);
    Bytes savedLocks;
    uint32_t simOff = layout.simlockOff, simLen = uint32_t(layout.simlockPairs) * 24u;
    if (!opt.fixSimlock && simOff + simLen <= out.size())
      savedLocks.assign(out.begin() + simOff, out.begin() + simOff + simLen);
    provisionEeprom(out, m, id, seccode, original);
    if (!opt.fixSimlock && !savedLocks.empty())
      std::copy(savedLocks.begin(), savedLocks.end(), out.begin() + simOff);
    if (slotEdit) {
      uint32_t off = simOff + (slotEdit->index - 1) * 24u;
      require(off + 24 <= out.size(), "SIMlock slot lies outside the EEPROM image");
      std::copy(slotEdit->bytes.begin(), slotEdit->bytes.end(), out.begin() + off);
    }
    auto checked = checkEeprom(m, out);
    out = checked.corrected;
    require(checkEeprom(m, out).changes == 0, "Edited EEPROM checksum validation failed");
    if (cur.imei != id.imei15) result.changes.push_back("IMEI " + cur.imei + " -> " + id.imei15);
    if (cur.originalImei != original) result.changes.push_back("Original IMEI " + cur.originalImei + " -> " + original);
    if (cur.seccode != seccode) result.changes.push_back("Security code updated");
    if (opt.fixSimlock) result.changes.push_back("SIMlock set to canonical open state");
    if (slotEdit)
      result.changes.push_back("SIMlock pair " + std::to_string(slotEdit->index) + " updated");
    if (opt.clearCounter) result.warnings.push_back("External EEPROM has no PMM security counter to clear");
    MemoryContext ctx;
    ctx.origin = "derived";
    ctx.cobba = encode(View(cobba.data(), cobba.size()));
    if (!opt.msid.empty()) {
      auto msid = decode(opt.msid);
      ctx.msid = encode(View(msid.data(), msid.size()));
    }
    result.data = std::move(out);
    result.after = inspectMemory(m, result.data, true, ctx);
    result.diff = diffMemory(m, source, result.data, true, nullptr, ctx);
    for (const auto& w : result.after.warnings) result.warnings.push_back(w);
    return result;
  }

  require(source.size() == m.size(), "Flash image size differs from the selected model");
  auto report = analyzeImage(m, source);
  for (const auto& issue : imageChecksumMismatches(report))
    result.warnings.push_back(
        "Checksum repair would sign over a source checksum mismatch (" + issue +
        "); verify the underlying data is not corrupted");
  const auto& records = settingsProfile(m, source);
  if (records.calibCksum) {
    uint32_t off = records.calibCksum - Base;
    if (off + 2 <= source.size() && uint16_t(be(source, off, 2)) == records.calibStale)
      result.warnings.push_back(
          "Checksum repair would replace the stale calibration checksum @ 0x" +
          hex(records.calibCksum, 6) + " and re-sign calibration data; verify it is not corrupted");
  }
  std::optional<SimlockSlotEdit> slotEdit;
  if (!opt.simlockSlot.empty()) {
    require(!opt.fixSimlock, "Choose either --fix-simlock or --simlock-slot");
    slotEdit = parseSimlockSlotEdit(opt.simlockSlot, 10);
  }
  auto cur = inspectRom6Identity(m, source);
  std::string imei = opt.imei.empty() ? cur.imei : opt.imei;
  std::string imei14, imei15;
  require(!imei.empty() && parseImei(imei, imei14, imei15),
          "Supply a valid --imei for in-flash edit");
  std::string seccode = opt.seccode.empty() ? (cur.seccode.empty() ? "12345" : cur.seccode)
                                             : opt.seccode;
  require(seccode.size() == 5 &&
              std::all_of(seccode.begin(), seccode.end(),
                          [](unsigned char c) { return c >= '0' && c <= '9'; }),
          "Security code must be five digits");
  std::string serial = opt.serial.empty() ? cur.serial : opt.serial;
  if (!serial.empty()) {
    require(serial.size() == 9 &&
                std::all_of(serial.begin(), serial.end(), [](unsigned char c) {
                  return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
                }),
            "Device serial must be 9 uppercase letters or digits");
  }
  std::string original = opt.originalImei;
  if (original.empty()) {
    if (!opt.imei.empty()) original = imei;
    else original = cur.originalImei.empty() ? imei : cur.originalImei;
  }
  std::string orig14, orig15;
  require(parseImei(original, orig14, orig15), "Invalid original IMEI");
  std::array<uint8_t, 4> cobba{}, flashCrc{}, hash{};
  bool haveCobba = false, haveFlash = false, haveHash = false;
  if (!opt.msid.empty()) {
    auto msid = decode(opt.msid);
    require(msid.size() == 13, "MSID must be 13 bytes");
    decodeMsid(View(msid), flashCrc, cobba, hash);
    haveCobba = haveFlash = haveHash = true;
    if (!opt.cobba.empty()) {
      auto c = decode(opt.cobba);
      require(c.size() == 4 && std::equal(c.begin(), c.end(), cobba.begin()),
              "COBBA conflicts with --msid");
    }
  }
  if (!opt.cobba.empty()) {
    auto c = decode(opt.cobba);
    require(c.size() == 4, "COBBA must be four bytes");
    if (haveCobba)
      require(std::equal(c.begin(), c.end(), cobba.begin()), "COBBA conflicts with --msid");
    std::copy(c.begin(), c.end(), cobba.begin());
    haveCobba = true;
  }
  require(haveCobba, "Supply --cobba or --msid for an in-flash identity edit");
  if (!opt.flashCrc.empty()) {
    auto f = decode(opt.flashCrc);
    require(f.size() == 4, "Flash CRC/seed must be four bytes");
    if (haveFlash)
      require(std::equal(f.begin(), f.end(), flashCrc.begin()), "Flash CRC conflicts with --msid");
    std::copy(f.begin(), f.end(), flashCrc.begin());
    haveFlash = true;
  }
  if (!haveFlash) {
    if (auto seed = imageFlashSeed(m, source, report)) {
      flashCrc = *seed;
      haveFlash = true;
      if (report.faidCheckKilled)
        result.warnings.push_back("NokiX kill_faid_check detected: using flash seed DEADFA1D");
    }
  }
  if (!haveFlash) result.warnings.push_back("No PPM-end flash seed found; using the model default");
  auto id = buildIdentity(m, imei, View(cobba),
                          haveFlash ? std::optional<View>(View(flashCrc.data(), flashCrc.size())) : std::nullopt,
                          haveHash ? std::optional<View>(View(hash.data(), hash.size())) : std::nullopt, true);
  if (slotEdit) {
    // Start from the canonical open pairs for all ten identity slots, then
    // replace the requested 24-byte pair slot with the operator-supplied raw
    // bytes. This keeps the identity record and Store-A mirror coherent.
    for (unsigned pair = 0; pair < 10; ++pair) {
      std::copy(id.lock1.begin(), id.lock1.end(), id.simlockPairs[pair].begin());
      std::copy(id.lock2.begin(), id.lock2.end(), id.simlockPairs[pair].begin() + 12);
    }
    id.simlockPairs[slotEdit->index - 1] = slotEdit->bytes;
    id.customSimlock = true;
  }
  provisionRom6Image(out, m, id, seccode, serial, original);
  ImageRepairOptions repair;
  repair.checksums = true;
  repair.imeiMirror = true;
  repair.securityCode = true;
  repair.clearCounter = opt.clearCounter;
  auto fixed = repairImage(m, out, repair);
  out = std::move(fixed.data);
  for (const auto& c : fixed.changes) result.changes.push_back(c);
  if (cur.imei != id.imei15) result.changes.push_back("IMEI " + cur.imei + " -> " + id.imei15);
  if (cur.originalImei != original) result.changes.push_back("Original IMEI " + cur.originalImei + " -> " + original);
  if (cur.seccode != seccode) result.changes.push_back("Security code updated");
  if (cur.serial != serial) result.changes.push_back("Device serial updated");
  if (opt.fixSimlock) result.changes.push_back("SIMlock set to canonical open state");
  if (slotEdit)
    result.changes.push_back("SIMlock pair " + std::to_string(slotEdit->index) + " updated");
  if (opt.clearCounter) result.changes.push_back("PMM security counter cleared");
  auto after = analyzeImage(m, out);
  require(imageChecksumMismatches(after).empty(), "Edited flash image failed checksum validation");
  MemoryContext ctx;
  ctx.origin = "derived";
  ctx.cobba = encode(View(cobba.data(), cobba.size()));
  if (!opt.msid.empty()) {
    auto msid = decode(opt.msid);
    ctx.msid = encode(View(msid.data(), msid.size()));
  }
  result.data = std::move(out);
  result.after = inspectMemory(m, result.data, false, ctx);
  result.diff = diffMemory(m, source, result.data, false, nullptr, ctx);
  for (const auto& w : result.after.warnings) result.warnings.push_back(w);
  return result;
}

void viewerCommand(const Options& o, const Observer& obs, bool eeprom) {
  require(o.request.model, "Select a phone with --model");
  const auto& m = *o.request.model;
  auto action = eeprom ? o.eepromAction : o.imageAction;
  if (action == "view") {
    require(o.files.size() == 1, "Supply one image or backup directory");
    Bytes data = eeprom ? loadEepromForViewer(m, o.files.front()) : readFile(o.files.front(), m.size());
    MemoryContext context;
    context.cobba = o.cobba;
    context.msid = o.msid;
    auto view = inspectMemory(m, data, eeprom, context);
    obs.say(view.summary);
    for (const auto& warning : view.warnings) obs.say("WARNING: " + warning);
    for (const auto& sec : view.sections) {
      obs.say("[" + sec.name + "]");
      for (const auto& f : sec.fields) {
        std::ostringstream s;
        s << "  0x" << std::uppercase << std::hex << std::setfill('0') << std::setw(6)
          << f.start << "  " << f.name << "  " << f.value;
        if (!f.checksum.empty()) s << "  [" << f.checksum << "]";
        if (!f.origin.empty()) s << "  origin=" << f.origin;
        if (!f.note.empty()) s << "  " << f.note;
        obs.say(s.str());
      }
    }
    return;
  }
  if (action == "diff") {
    require(o.files.size() == 2, "Supply two image files or backup directories for diff");
    Bytes a = eeprom ? loadEepromForViewer(m, o.files[0]) : readFile(o.files[0], m.size());
    Bytes b = eeprom ? loadEepromForViewer(m, o.files[1]) : readFile(o.files[1], m.size());
    const Json* recipe = nullptr;
    Json recipeJson;
    if (!o.recipe.empty()) {
      require(!o.storeRoot.empty(), "--recipe requires --store DIR");
      Store store(o.storeRoot);
      recipeJson = store.recipe(o.recipe);
      recipe = &recipeJson;
    }
    MemoryContext context;
    context.cobba = o.cobba;
    context.msid = o.msid;
    auto diff = diffMemory(m, a, b, eeprom, recipe, context);
    obs.say(diff.summary);
    if (!diff.storedSettings.empty()) obs.say(diff.storedSettings);
    for (const auto& r : diff.ranges)
      obs.say("  0x" + hex(r.start, 6) + "..0x" + hex(r.start + r.length - 1, 6) + "  " +
              std::to_string(r.length) + " bytes  " + r.label);
    for (const auto& d : diff.identityDelta) obs.say("  identity  " + d);
    for (const auto& n : diff.recipeNotes) obs.say("  recipe  " + n);
    return;
  }
  if (action == "edit") {
    require(o.files.size() == 1, "Supply one image or backup directory");
    require(!o.output.empty() && !fs::exists(o.output), "Choose a new edit output path");
    Bytes source = eeprom ? loadEepromForViewer(m, o.files.front()) : readFile(o.files.front(), m.size());
    MemoryEditOptions edit;
    edit.imei = o.imei;
    edit.originalImei = o.originalImei;
    edit.seccode = o.seccode;
    edit.serial = o.serial;
    edit.cobba = o.cobba;
    edit.msid = o.msid;
    edit.flashCrc = o.flashCrc;
    edit.clearCounter = o.imageClearCounter;
    edit.fixSimlock = o.fixSimlock;
    edit.simlockSlot = o.simlockSlot;
    auto res = editMemory(m, source, eeprom, edit);
    saveNew(o.output, res.data);
    obs.say("Edited output  " + pathText(o.output) + "  SHA-256 " + hash(res.data));
    obs.say(res.diff.summary);
    for (const auto& c : res.changes) obs.say("  change  " + c);
    for (const auto& r : res.diff.ranges)
      obs.say("  0x" + hex(r.start, 6) + "..0x" + hex(r.start + r.length - 1, 6) + "  " +
              r.label);
    for (const auto& w : res.warnings) obs.say("WARNING: " + w);
    return;
  }
  throw Error("Unknown viewer action " + action);
}
}  // namespace dct3
