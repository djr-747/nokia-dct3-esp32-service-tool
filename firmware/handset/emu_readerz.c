/* Emulator-only compressed reader. It runs under the real guest ARM core
 * with 16 MiB of flat emulator RAM, applies the stock BusC word and probes
 * the high buffers, then compresses each page with the shared LZ4 codec.
 * The emulator cable's fixed row envelope is kept by splitting the framed
 * page across two 4096-byte slots; the host reassembles and verifies them. */
#include <stdint.h>
#include <stddef.h>
#include "xfer_codec.h"
#include "xfer_ram.h"

#define IO(a) (*(volatile uint8_t*)(0x20000u + (a)))
#define FRAME_BUF 0x111000u
#define HASH_BUF 0x11d000u
#define SLOT_BYTES 4096u
#define FRAME_SPACE 8192u

extern const volatile uint32_t first, limit, xfer_busc, xfer_cfg;

static void send_byte(uint8_t b) {
  volatile uint8_t* p = (volatile uint8_t*)0x20019u;
  for (unsigned i = 0; i < 8; ++i) {
    while (*p & 0x40u) {
    }
    *p = (uint8_t)(b << 7);
    b >>= 1;
    while (!(*p & 0x40u)) {
    }
  }
  (void)p[1];
}

static void send32(uint32_t v) {
  send_byte((uint8_t)(v >> 24));
  send_byte((uint8_t)(v >> 16));
  send_byte((uint8_t)(v >> 8));
  send_byte((uint8_t)v);
}

static void send_bytes(const uint8_t* p, uint32_t n) {
  while (n--) send_byte(*p++);
}

void readerz_main(void) {
  const uint32_t lo = first, hi = limit;
  const uint8_t saved = IO(0x73);
  IO(0x73) = (uint8_t)(saved & ~MUX_MASK);
  if (IO(0x73) & MUX_MASK) return;
  if (xfer_probe_ram(xfer_busc, xfer_cfg)) {
    IO(0x73) = saved;
    return;
  }
  uint8_t* frame = (uint8_t*)FRAME_BUF;
  uint16_t* hash = (uint16_t*)HASH_BUF;
  send32(0x44525a31u); /* "DRZ1" */
  for (uint32_t a = lo; a < hi; a += SLOT_BYTES) {
    const uint8_t* src = (const uint8_t*)a;
    const size_t len = dct3_xfer_build(src, SLOT_BYTES, frame, FRAME_SPACE, hash);
    if (!len || len > FRAME_SPACE) break;
    for (size_t i = len; i < FRAME_SPACE; ++i) frame[i] = 0;
    send32(a);
    send_bytes(frame, SLOT_BYTES);
    send32(dct3_xfer_crc32(frame, SLOT_BYTES));
    send32(a + SLOT_BYTES);
    send_bytes(frame + SLOT_BYTES, SLOT_BYTES);
    send32(dct3_xfer_crc32(frame + SLOT_BYTES, SLOT_BYTES));
  }
  IO(0x73) = saved;
}
