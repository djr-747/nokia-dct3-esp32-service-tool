/* Emulator-only framed compressed batch receiver. The code and payload are
 * loaded the normal C3OP way; this wrapper applies BusC, probes high RAM,
 * verifies/decompresses the C3Z1 frame from payload 0x1000 into 0x110000,
 * and calls the unmodified execute_job() with the normal result block. */
#include <stdint.h>
#include <stddef.h>
#include "xfer_codec.h"
#include "xfer_ram.h"

#define FRAME_BUF 0x1000u
#define OUT_BUF 0x110000u
#define OUT_CAP 0x7000u
#define RESULT_BUF 0xe000u

extern void execute_job(const void* input, void* reply);

void xfer_arm(uint32_t busc, uint32_t cfg) {
  volatile uint32_t* result = (volatile uint32_t*)RESULT_BUF;
  const uint8_t* frame = (const uint8_t*)FRAME_BUF;
  const uint32_t wire_len = dct3_xfer_get32(frame + 16);
  size_t raw_len = 0;
  if (xfer_probe_ram(busc, cfg) || wire_len > OUT_CAP ||
      wire_len > 8u * 1024u * 1024u ||
      !dct3_xfer_parse(frame, DCT3_XFER_HEADER + wire_len, (uint8_t*)OUT_BUF, OUT_CAP, &raw_len,
                       (uint32_t*)0, (uint32_t*)0) ||
      raw_len < 16) {
    result[0] = 0x43335231u; /* C3R1 */
    result[1] = 0;
    result[2] = 0;
    result[3] = 0x0bad0001u;
    result[4] = 0;
    result[5] = 0;
    return;
  }
  execute_job((const void*)OUT_BUF, (void*)RESULT_BUF);
}
