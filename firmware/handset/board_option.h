#pragma once
// RS01 header word at +4. The station derives it from a board profile.
// EEPROM services use a separate encoding and never link the NOR driver.
#define RS_RAMP56 0x4e534d33u
#define RS_GENOUT1_VPP 0x10000000u
#define RS_INVERT_A21 0x80000000u
#ifdef DCT3_RESIDENT
#include <stdint.h>
extern const volatile uint32_t board_option;
#endif
