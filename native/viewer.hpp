#pragma once
#include "app.hpp"
#include "eeprom.hpp"
#include "json.hpp"

namespace dct3 {
struct ViewField {
  std::string name, value, origin, checksum, note;
  uint32_t start = 0, length = 0;
  bool editable = false;
};
struct ViewSection {
  std::string name;
  std::vector<ViewField> fields;
};
struct MemoryView {
  std::string kind, model, summary;
  uint32_t size = 0;
  std::vector<ViewSection> sections;
  std::vector<std::string> warnings;
};
struct DiffRange {
  uint32_t start = 0, length = 0;
  std::string label;
};
struct MemoryDiff {
  bool firmwareChanged = false, settingsChanged = false, identityChanged = false;
  bool calibrationChanged = false, checksumOnly = false, nokiXChanged = false;
  bool identical() const {
    return !firmwareChanged && !settingsChanged && !identityChanged &&
           !calibrationChanged && !checksumOnly && !nokiXChanged;
  }
  std::vector<DiffRange> ranges;
  std::vector<std::string> identityDelta;
  std::vector<std::string> recipeNotes;
  std::string summary, storedSettings;
};
struct MemoryContext {
  std::string origin;  // image-read, hardware-read, service-read, user-asserted, derived
  std::string cobba;   // optional COBBA hint for decoding FLID/FAID-derived fields
  std::string msid;    // optional MSID hint
};
struct MemoryEditOptions {
  std::string imei, originalImei, seccode, serial, cobba, msid, flashCrc;
  std::string simlockSlot;  // INDEX:48-hex-chars (24-byte pair slot, 1-based)
  bool clearCounter = false, fixSimlock = false;
};
struct MemoryEditResult {
  Bytes data;
  MemoryView before, after;
  MemoryDiff diff;
  std::vector<std::string> warnings, changes;
};

MemoryView inspectMemory(const Model& model, View data, bool eeprom,
                         const MemoryContext& context = {});
MemoryDiff diffMemory(const Model& model, View before, View after, bool eeprom,
                      const Json* recipe = nullptr, const MemoryContext& context = {});
MemoryEditResult editMemory(const Model& model, View source, bool eeprom,
                            const MemoryEditOptions& options);
std::vector<std::string> hexDumpLines(View data, uint32_t start, uint32_t length,
                                      unsigned width = 16);
Bytes loadEepromForViewer(const Model& model, const fs::path& path);
void viewerCommand(const Options& options, const Observer& obs, bool eeprom);
}  // namespace dct3
