#pragma once
// RS01 header word at +4. The station derives it from a board profile.
// EEPROM services use a separate encoding and never link the NOR driver.
// CCONT ramp selects the same NSM-3/NSM-5 sequence; Ramp54 and Ramp56
// differ only in CCONT register 6 bit 1.
#define RS_RAMP54 0x20000000u
#define RS_RAMP56 0x40000000u
#define RS_RAMP_MASK (RS_RAMP54 | RS_RAMP56)
#define RS_GENOUT1_VPP 0x10000000u
#define RS_INVERT_A21 0x80000000u
#ifdef DCT3_RESIDENT
#include <stdint.h>
extern const volatile uint32_t board_option;
#endif
