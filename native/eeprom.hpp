#pragma once
#include "app.hpp"

namespace dct3 {
struct RecordCheck {
  uint32_t offset, width, stored, expected;
};
struct EepromCheck {
  Bytes corrected;
  std::vector<RecordCheck> records;
  unsigned changes = 0;
};

// A checksum repair changes checksum fields only. Record contents, including
// handset-specific calibration, stay as supplied by the operator.
EepromCheck checkEeprom(const Model& model, View data);
struct EepromReview {
  std::string digest;
  bool handsetBound;
};
EepromReview reviewEeprom(const Model& model, const fs::path& path);
void eepromCommand(const Options& options, const Observer& obs);
}  // namespace dct3
