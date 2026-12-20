#pragma once
#include <stdint.h>

namespace dct3 {
// Physical evidence only. These records never grant or restrict access to a writer.
// Keep identifiers that belong to a particular handset out of this table.
struct BenchRecord {
  const char* model;
  uint32_t id;
  const char* unit;
  const char* result;
  const char* limit;
  bool display;
  bool norWritten = true;
};
inline constexpr BenchRecord bench[] = {
    {"3310", 0x00200090, "NHM-5",
     "BT2, HPI, two matching reads and 88 write batches. Compressed 2 MiB readback matched.",
     "LCD and LEDs observed. No post-write boot check.", true},
    {"5110", 0x00898892, "NSE-1",
     "BT2 and HPI on ASIC 23, v5.04. Restored all 23 sectors in 52 batches without retries. "
     "The 1 MiB readback matched both backups. All 128 I²C pages went busy on rewrite. "
     "All 2 KiB matched after a power cycle. Both record checks passed.",
     "LCD and LEDs observed. I²C rewrite used the original bytes.", true},
    {"5210", 0x008988c4, "NSM-5",
     "BT2, HPI and 169 batches of a provisioned v5.40 image. Booted. Program area matched.",
     "Read after boot. First difference at 0x599BC1 in settings.", false},
    {"6110", 0x00898892, "NSE-3",
     "BT2 and HPI on ASIC 23, v5.48. Restored all 23 sectors in 52 batches without write retries. "
     "The 1 MiB readback matched both backups. Repaired one checksum byte in the 8 KiB I²C EEPROM. "
     "All bytes matched the repaired file after a power cycle. Both record checks passed.",
     "LEDs observed. Cracked LCD prevented a visual check. No post-write boot check.", false},
    {"6150", 0x00b00048, "NSM-1",
     "ASIC 24, P5.23. Two matching 2 MiB NOR reads in internal RAM mode. "
     "All 1,024 I²C pages went busy on rewrite. The 16 KiB readback matched after a power cycle. "
     "Both record checks passed.",
     "External SRAM failed readback. No COBBA ID, NOR write or display test. "
     "I²C rewrite used the original bytes.", false, false},
    {"6210", 0x00898896, "NPE-3",
     "BT2 and HPI. All 71 sectors restored in 188 batches without retries. 4 MiB matched both backups.",
     "LCD and LEDs observed. Cold ID returned v5.56.", true},
    {"8210", 0x00b00048, "#1, NSM-3",
     "BT2 and HPI with erased vectors. Restored 94 batches. All 2 MiB matched both backups.",
     "Cold ID recovered v5.21. Booted.", false},
    {"8210", 0x008988c2, "#2, NSM-3",
     "Full restore and matching 2 MiB readback.",
     "LCD and LEDs observed. Booted.", true},
};
}  // namespace dct3
