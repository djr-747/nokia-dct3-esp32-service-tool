// Show the same catalogue, record maps and bench observations used by the host.
// A model profile describes defaults. It never identifies a connected device.
#include "library.hpp"
#include "bench.hpp"
#include "eeprom.hpp"
#include "provision.hpp"

namespace dct3::ui {
namespace {
using std::string;
using Style = FieldStyle;
string layoutName(Layout layout) {
  switch (layout) {
    case Layout::Standard: return "Standard";
    case Layout::Journal: return "Journal";
    case Layout::ReservedTail: return "Reserved tail";
    case Layout::FlashRom4: return "In-flash ROM4";
  }
  return "Unknown";
}

void recordMap(ProfileNode& node, const Model& m) {
  const bool external = m.board.i2c.kib != 0;
  if (!external && (!m.settings || m.board.layout == Layout::FlashRom4)) return;
  auto& fields = node.fields;
  fields.push_back({"", "EEPROM records", Style::Section});
  fields.push_back({"", external ? "Byte offsets from the start of the external EEPROM."
                                : "Logical offsets in Store A. The active copy can move in flash.",
                    Style::Note});
  fields.push_back({"Field", external ? "Record ID    Offset    Length"
                                      : "Offset and length, with record ID where known", Style::Property});
  auto record = [&](string label, unsigned off, unsigned length, string id = {}) {
    if (!id.empty()) id += "    ";
    fields.push_back({std::move(label), id + "0x" + hex(off, 4) + "    " +
                                      quantity(length, "byte"), Style::Code});
  };
  if (external) {
    const auto map = eepromLayout(m);
    record("IMEI", 0, 12, "0x0001");
    record("IMEI BCD", 0x0C, 7, "0x0001");
    record("FLID / FAID", map.flidOff, 12, "0x0001");
    record("SIMlock pairs", map.simlockOff, 24 * map.simlockPairs, "0x0001");
    record("Original IMEI", map.originalImeiOff, 8, "0x0001");
    record("Security state", map.secStateOff, 8, "0x0701");
    record("Security level", map.secLevelOff, 1, "0x0702");
    if (map.faid704) record("FAID data", map.faid704, 8, "0x0704");
    if (map.faid705) record("FAID marker", map.faid705, 1, "0x0705");
    if (map.faid706) record("FAID data", map.faid706, 8, "0x0706");
    if (map.faid707) record("FAID marker", map.faid707, 1, "0x0707");
    record("State checksum", map.secStateOff + 6, 2, "0x070A");
  } else {
    record("IMEI", 0, 12);
    record("IMEI BCD", 0x0C, 7);
    record("FLID / FAID", 0x14, 12);
    record("SIMlock pair", 0x20, 24);
    record("Security code", Rom6IdentitySecCodeOff, 3);
    record("Identity checks", Rom6IdentitySecCsumOff, 4);
    record("Device serial", 0x128, 9);
    if (auto off = rom6OriginalImeiOffset(m)) record("Original IMEI", off, 8);
    if (auto off = rom6SecurityCodeOffset(m)) record("Security state", off, 8, "0x0701");
    fields.push_back({"PMM records", "0x48  Counter     0x4A  Security code", Style::Property});
  }
}
}  // namespace

ProfileNode modelProfile(const Model& m) {
  ProfileNode node;
  node.kind = LibraryKind::Model;
  node.title = std::string("Nokia ") + m.name + "    " + m.product;
  node.subtitle = "Model profile";
  auto add = [&](string label, string value, Style style = Style::Property) {
    node.fields.push_back({std::move(label), std::move(value), style});
  };
  add("", "Model profile", Style::Section);
  add("Flash", std::to_string(m.mib) + " MiB    " + range(Base, m.end()));
  if (m.board.i2c.kib)
    add("EEPROM", "External I2C    " + std::to_string(m.board.i2c.kib) + " KiB");
  else if (m.settings)
    add("EEPROM", "Internal, in flash    " + std::to_string((m.end() - m.settings) / 1024) + " KiB");
  else
    add("EEPROM", "Unknown");
  if (m.settings || m.board.i2c.kib)
    add("Identity format", algoForModel(m) == AlgoRom4 ? "ROM4" : "ROM6");
  add("Layout", layoutName(m.board.layout));
  if (m.settings) add("Settings", range(m.settings, m.end()), Style::Code);
  if (m.ramKib) add("SRAM", std::to_string(m.ramKib) + " KiB");
  add("NOR transfer", m.compressed() ? "LZ4 after SRAM check, raw fallback" :
                      m.ramKib && m.ramKib < 128 ? "Raw (LZ4 needs 128 KiB SRAM)" : "Raw");
  add("Read / write", profileStatus(m));
  if (*m.note) add("", m.note, Style::Note);
  if (m.ppm[0]) {
    add("", "Firmware layout examples", Style::Section);
    for (auto split : m.ppm) {
      if (split <= Base || split >= m.preserve()) continue;
      add("MCU / PPM", range(Base, split) + "  /  " + range(split, m.preserve()), Style::Code);
    }
    add("", "Check the actual PPM start against the selected release.", Style::Note);
  }
  recordMap(node, m);
  add("", "Flash chips", Style::Section);
  bool observed = false;
  for (const auto& result : bench) {
    if (std::string_view(result.model) != m.name) continue;
    observed = true;
    const auto* chip = findChip(result.id);
    add(result.norWritten ? "Bench write" : "Bench read",
        hex(result.id, 8) + (chip ? "    " + string(chip->name) : ""), Style::Verified);
  }
  if (!observed) add("", "No bench observations for this model.", Style::Note);
  add("", "Other catalogue chips of the same size. Use the detected ID for this handset.", Style::Note);
  for (const auto& chip : chips) {
    if (chip.size() != m.size() || chip.family == Family::Array) continue;
    bool listed = false;
    for (const auto& result : bench)
      if (result.id == chip.id && std::string_view(result.model) == m.name) listed = true;
    if (!listed) add(hex(chip.id, 8), chip.name);
  }
  add("", "Board and loader", Style::Section);
  if (m.panel != Panel::None) add("LCD wiring", panelName(m.panel));
  if (m.mib == 4) add("Flash wiring", m.invertedA21() ? "Inverted A21" : "Direct A21");
  if (m.config) add("BT2", hex(0x2000 | m.config, 4), Style::Code);
  if (m.busc) add("BusC", hex(m.busc, 8), Style::Code);
  if (m.calibCksum) add("Calibration", "Known stock checksum at 0x" + hex(m.calibCksum));
  return node;
}
}  // namespace dct3::ui
