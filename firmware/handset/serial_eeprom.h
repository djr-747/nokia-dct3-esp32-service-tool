/* RS01 transport for external 24-series EEPROMs.
 * All register choices and chip sizes come from the board catalogue. The
 * host supplies an aligned offset only. Transfers never cross a 256-byte bank.
 */
#pragma once
#include <stdint.h>

#define EE_READ 0x45455244u   /* EERD */
#define EE_WRITE 0x45455752u  /* EEWR */
#define EE_REFRESH 0x45455246u  /* EERF: rewrite matching bytes only */
#define EE_CHUNK 128u
#define EE_READ_RETRIES 2u
#define EE_PAGE 16u
#define EE_CONFIG 0x45450000u
#define EE_OPTION(kib, scl, wc) \
  (EE_CONFIG | ((uint32_t)(wc) << 12) | ((uint32_t)(scl) << 8) | (uint32_t)(kib))
enum EepromResult {
  EE_OK = 0,
  EE_RANGE = 13,
  EE_BUS,
  EE_NACK,
  EE_TIMEOUT,
  EE_VERIFY,
  EE_GEOMETRY,
  EE_CRC,
  EE_CONTROL
};
#ifdef DCT3_EEPROM
unsigned eeprom_transfer(uint32_t config, unsigned offset, uint8_t* bytes, unsigned writing,
                         unsigned* refreshBusy);
#endif
