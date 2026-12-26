#pragma once
#include "app.hpp"

namespace dct3 {
struct ProvisionIdentity;
struct RecordCheck {
  uint32_t offset, width, stored, expected;
};
struct EepromCheck {
  Bytes corrected;
  std::vector<RecordCheck> records;
  unsigned changes = 0;
};
struct EepromIdentity {
  std::string imei, originalImei, seccode;
  bool valid() const { return !imei.empty() || !originalImei.empty() || !seccode.empty(); }
};
struct EepromLayoutInfo {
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

EepromLayoutInfo eepromLayout(const Model& model);

// A checksum repair changes checksum fields only. Record contents, including
// handset-specific calibration, stay as supplied by the operator.
EepromCheck checkEeprom(const Model& model, View data);
// Decode identity fields from an external EEPROM image using the model's
// record map. Fields that are absent or malformed are left empty; checksum
// validation remains a separate EepromCheck operation.
EepromIdentity decodeEepromIdentity(const Model& model, View data);
struct EepromReview {
  std::string digest;
  bool handsetBound;
};
EepromReview reviewEeprom(const Model& model, const fs::path& path);
void provisionEeprom(Bytes& data, const Model& model, const ProvisionIdentity& identity,
                     std::string_view seccode = "12345",
                     std::string_view originalImei = {});
CommandResult eepromCommand(const Options& options, const Observer& obs);
}  // namespace dct3
