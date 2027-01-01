/* One BT2 upload per operation. All words on the cable are big endian.
 * 0000..1fff code, 2000..80cf maximum batch, e000..efff stack.
 * The reader has no path to a NOR write command or a downloadable program.
 * The optional writer only calls the same checked C3B1 executor as C3OP.
 */
#include <stdint.h>
#if defined(DCT3_API) && (!defined(DCT3_HPI_EARLY) || defined(DCT3_DEVICE))
#error Internal RAM service requires early HPI and cannot control NOR programming
#endif
#if defined(DCT3_API) && defined(ENABLE_EEPROM_WRITE) && !defined(DCT3_EEPROM)
#error The only internal RAM write operation is a same-page EEPROM refresh
#endif
#include "progress.h"
#include "board_option.h"
#include "xfer_codec.h"
#include "xfer_ram.h"
#ifdef DCT3_EEPROM
#include "serial_eeprom.h"
#ifdef DCT3_DEVICE
#error A serial EEPROM service cannot link a NOR writer
#endif
#endif

#define IO(a) (*(volatile uint8_t*)(0x20000u + (a)))
#define BASE 0x200000u
#define END (BASE + (RESIDENT_MIB << 20))
#define BANK_MASK (RESIDENT_MIB == 1 ? 0 : RESIDENT_MIB == 2 ? 4 : 12)
#define XFER_STATE (*(volatile uint32_t*)0x80d0u)
#define XFER_OUT 0x110000u
#define XFER_IN 0x116800u
#define XFER_HASH 0x11d000u
#define XFER_SAVED_BUSC (*(volatile uint32_t*)0x80d4u)
#define XFER_SAVED_CFG (*(volatile uint32_t*)0x80d8u)
#define XFER_OUT_CAP (XFER_IN - XFER_OUT)
#define XFER_IN_CAP (XFER_HASH - XFER_IN)
_Static_assert(DCT3_XFER_MAX_RAW <= XFER_OUT_CAP, "Batch overlaps compressed input");
_Static_assert(DCT3_XFER_MAX_RAW + DCT3_XFER_HEADER <= XFER_IN_CAP,
               "Compressed input overlaps hash table");
#define XFER_READY 0x58503131u
#if defined(PANEL_Legacy) || defined(PANEL_None)
enum { CFG = 0x28, STATUS = 0x29, CCONT = 0x2a };
#else
enum { CFG = 0x2d, STATUS = 0x6d, CCONT = 0x2c };
#endif

enum {
  HELLO = 0x52533031,
  READ = 0x52454144,
  BATCH = 0x43334231,
  COBBA = 0x434f4242,
  SETUP = 0x53555450,
  READX = 0x52445831,
  BATCHX = 0x43334258,
  STOP = 0x53544f50,
  POWER = 0x504f5745
};
struct Command {
  uint32_t magic, sequence, op, value, lcd, check;
};
_Static_assert(sizeof(struct Command) == 24, "RS01 header");
extern void receive_buffer(void*, unsigned);
extern void send_buffer(const void*, unsigned);
#ifdef DCT3_LCD
extern volatile uint32_t lcd_info;
extern void lcd_finish(void);
#else
static inline void lcd_finish(void) {}
#endif
#ifdef DCT3_DEVICE
// Shared writer also owns the CRC table in this build.
extern uint32_t service_crc(const void*, unsigned);
extern void execute_job(const void*, void*);
#elif defined(DCT3_API)
// Internal API RAM has no room for the 1 KiB table. Compute the CRC
// before signalling ready to the station.
static uint32_t service_crc(const void* data, unsigned length) {
  const uint8_t* p = data;
  uint32_t crc = ~0u;
  while (length--) {
    crc ^= *p++;
    for (unsigned bit = 0; bit < 8; ++bit)
      crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0);
  }
  return ~crc;
}
#else
static uint32_t service_crc(const void* data, unsigned length) {
  static const uint32_t table[256] = {
#include "crc_table.inc"
  };
  const uint8_t* p = data;
  uint32_t crc = ~0u;
  while (length--) crc = table[(crc ^ *p++) & 255] ^ (crc >> 8);
  return ~crc;
}
#endif

// Match MADos ccont_reset_wdt and the stock NHM-5 0x31 writes. The ready
// bits gate the two-byte register transfer. No charger-control writes.
static int gensio_idle(void) {
  unsigned timeout = 0x8000;
  while (!(IO(STATUS) & 2))
    if (!--timeout) return 0;
  return 1;
}
static int gensio_ready(void) {
  unsigned timeout = 0x8000;
  while ((IO(STATUS) & 3) != 3)
    if (!--timeout) return 0;
  return 1;
}
static int ccont_write(uint8_t reg, uint8_t value) {
  IO(0x0d) |= 0x0c;
  if (!gensio_idle()) return 0;
  IO(CFG) = 0x25;
  if (!gensio_ready()) return 0;
  // A non-zero value mirrors the watchdog feed to the CTSI/ASIC timer.
  // Writing 0 there only resets the MAD (it does not cut power), so leave
  // the ASIC watchdog intact for a CCONT-only power-off.
  if (reg == 5 && value) IO(0x03) = value;
  IO(CCONT) = reg << 3;
  // The stock driver waits for the GENSIO command phase to finish before
  // writing the data phase. Under stock BusC wait states the second write is
  // lost if issued immediately, leaving CCONT register updates (including
  // watchdog kicks) ineffective.
  if (!gensio_ready()) return 0;
  IO(CCONT) = value;
  return gensio_idle();
}
static int watchdog(uint8_t value) { return ccont_write(5, value); }

#ifndef DCT3_API
// C54x program for reading the COBBA identity registers over the DSP's
// serial link (ports 0x2C/0x2D). Source: firmware/handset/cobba_identity.asm.
// The reset vector lands at 0xF00, where a two-word branch reaches the body
// at 0xC00. The program initializes COBBA, preserves reg0 while setting its
// bit2 identity bank, reads regs 5/6, restores reg0, and publishes results
// at DSP 0xFE0..0xFED. Bounded polls keep a missing COBBA from wedging it.
#ifdef DCT3_HPI_EARLY
#define COBBA_MULTI 0u
#define COBBA_RELEASE 0xe820u
#else
#define COBBA_MULTI 1u
#define COBBA_RELEASE 0xe810u
#endif
static const uint16_t cobbaCode[] = {
    0x7718, 0x1f00, 0x771d, 0xffa8, 0xf7bb, 0x76f8, 0x0ff1, COBBA_MULTI,
    0x74f8, 0x0008, 0x0000, 0xf040, 0x000d, 0xf030, 0xfe1f, 0xf495,
    0x75f8, 0x0008, 0x0000, 0x80f8, 0x0fe6, 0xec16, 0xf495, COBBA_RELEASE,
    0x80f8, 0x0008, 0xf495, 0x75f8, 0x0008, 0x000c, 0xe90f, 0xf074,
    0x0ce6, 0x80f8, 0x0fea, 0xf020, 0x02a8, 0xe90b, 0xf074, 0x0cc2,
    0xe800, 0xe90d, 0xf074, 0x0cc2, 0xe800, 0xe90e, 0xf074, 0x0cc2,
    0xf020, 0x0200, 0xe903, 0xf074, 0x0cc2, 0xe800, 0xe900, 0xf074,
    0x0cc2, 0xe903, 0xf074, 0x0ce6, 0x80f8, 0x0fec, 0xe900, 0xf074,
    0x0ce6, 0x80f8, 0x0fed, 0xf040, 0x0004, 0xe900, 0xf074, 0x0cc2,
    0xe900, 0xf074, 0x0ce6, 0x80f8, 0x0feb, 0xe905, 0xf074, 0x0ce6,
    0x80f8, 0x0fe2, 0xe906, 0xf074, 0x0ce6, 0x80f8, 0x0fe3, 0x10f8,
    0x0fed, 0xf030, 0xfffb, 0xe900, 0xf074, 0x0cc2, 0x10f8, 0x0ff0,
    0x80f8, 0x0fe7, 0x10f8, 0x0ff1, 0x80f8, 0x0fe9, 0x76f8, 0x0fe0,
    0xc0bb, 0x76f8, 0x0fe1, 0xa55a, 0x76f8, 0x0fe4, 0x0001, 0xf073,
    0x0c6f, 0x7710, 0x1000, 0x74f8, 0x0009, 0x002d, 0xf063, 0x1000,
    0xf845, 0x0c7e, 0x6c88, 0x0c73, 0xe800, 0xfc00, 0xe801, 0xfc00,
    0xf074, 0x0c71, 0xf845, 0x0c94, 0xf340, 0x0010, 0xf495, 0x75f8,
    0x000b, 0x002c, 0xec0e, 0xf495, 0xf074, 0x0c71, 0xf845, 0x0c94,
    0x74f8, 0x0008, 0x002d, 0xfc00, 0x69f8, 0x0ff0, 0x0004, 0xf020,
    0xffff, 0xfc00, 0x81f8, 0x0ff2, 0xe90d, 0xf074, 0x0c80, 0x11f8,
    0x0ff2, 0xf030, 0x0fff, 0xfc00, 0x7711, 0x1000, 0xf074, 0x0c9a,
    0xf030, 0x0003, 0xf845, 0x0cb0, 0x6c89, 0x0ca6, 0xe800, 0xfc00,
    0xe801, 0xfc00, 0x7711, 0x1000, 0xf074, 0x0c9a, 0xf030, 0x000c,
    0xf010, 0x000c, 0xf845, 0x0cc0, 0x6c89, 0x0cb4, 0xe800, 0xfc00,
    0xe801, 0xfc00, 0x80f8, 0x0ff3, 0x81f8, 0x0ff2, 0x10f8, 0x0ff1,
    0xf845, 0x0cce, 0xf074, 0x0ca4, 0xf845, 0x0ce1, 0xf074, 0x0c71,
    0xf845, 0x0ce1, 0x10f8, 0x0ff3, 0x11f8, 0x0ff2, 0x75f8, 0x0008,
    0x002d, 0xf330, 0xffef, 0xf495, 0x75f8, 0x000b, 0x002c, 0xe801,
    0xfc00, 0x69f8, 0x0ff0, 0x0008, 0xe800, 0xfc00, 0x81f8, 0x0ff2,
    0x10f8, 0x0ff1, 0xf845, 0x0cff, 0xf074, 0x0ca4, 0xf845, 0x0d06,
    0x11f8, 0x0ff2, 0xf074, 0x0c80, 0xf074, 0x0cb2, 0xf845, 0x0d06,
    0x11f8, 0x0ff2, 0xf074, 0x0c80, 0xf030, 0x0fff, 0xfc00, 0x11f8,
    0x0ff2, 0xf074, 0x0c80, 0xf030, 0x0fff, 0xfc00, 0x69f8, 0x0ff0,
    0x0010, 0xf020, 0xffff, 0xfc00,
};

static volatile uint16_t* hpiWord(uint16_t dspAddress) {
  // Both maps expose the same DSP words. Early MAD2 starts its HPI window
  // one 4 KiB page lower. The 3210 uses the later map despite its ROM4 DSP.
#ifdef DCT3_HPI_EARLY
  const uintptr_t window = 0x10000u;
#else
  const uintptr_t window = 0x11000u;
#endif
  return (volatile uint16_t*)(window + 2u * (dspAddress - 0x0800u));
}

static uint16_t hpiRead(uint16_t dspAddress) {
  volatile uint16_t* p = hpiWord(dspAddress);
  (void)*p;
  for (volatile unsigned i = 0; i < 200; ++i) {
  }
  const uint16_t value = *p;
  for (volatile unsigned i = 0; i < 200; ++i) {
  }
  __asm__ __volatile__("" ::: "memory");
  return value;
}

static void hpiWrite(uint16_t dspAddress, uint16_t value) {
  *hpiWord(dspAddress) = value;
  __asm__ __volatile__("" ::: "memory");
}

// Return 1 with the two packed COBBA identity words on success. The DSP is
// held in reset while its reset entry is replaced, then released so the ROM
// vector reaches our branch at 0xF00 and the body at 0xC00. On failure,
// diag0 carries flags/status/reg15/reg0-after and diag1 carries reg3/reg0-before.
static int readCobba(uint32_t* w0, uint32_t* w1, uint32_t* diag0, uint32_t* diag1) {
  const uint8_t saved = IO(0x02);
  IO(0x02) = (uint8_t)(saved & ~1u);
  hpiWrite(0x0f00u, 0xf073u);  // B 0x0C00
  hpiWrite(0x0f01u, 0x0c00u);
  for (unsigned i = 0; i < sizeof(cobbaCode) / sizeof(cobbaCode[0]); ++i)
    hpiWrite((uint16_t)(0x0c00u + i), cobbaCode[i]);
  for (uint16_t a = 0x0fe0u; a <= 0x0fffu; ++a) hpiWrite(a, 0);
  IO(0x02) = (uint8_t)(saved | 1u);
  for (volatile unsigned i = 0; i < 50000u; ++i) {
  }
  IO(0x02) = (uint8_t)(saved & ~1u);
  const uint16_t magic0 = hpiRead(0x0fe0u);
  const uint16_t magic1 = hpiRead(0x0fe1u);
  const uint16_t r5 = hpiRead(0x0fe2u) & 0x0fffu;
  const uint16_t r6 = hpiRead(0x0fe3u) & 0x0fffu;
  const uint16_t done = hpiRead(0x0fe4u);
  const uint16_t status = hpiRead(0x0fe7u);
  const uint16_t multi = hpiRead(0x0fe9u) & 1u;
  const uint16_t reg15 = hpiRead(0x0feau);
  const uint16_t reg0_after = hpiRead(0x0febu) & 0x0fffu;
  const uint16_t reg3 = hpiRead(0x0fecu);
  const uint16_t reg0_before = hpiRead(0x0fedu) & 0x0fffu;
  const int magic_ok = magic0 == 0xc0bbu && magic1 == 0xa55au;
  int ok = magic_ok && done == 1u && status == 0u && (r5 != 0u || r6 != 0u);
  if (diag0)
    *diag0 = ((uint32_t)magic_ok << 31) | ((uint32_t)(done != 0u) << 30) |
             ((uint32_t)multi << 29) | ((uint32_t)(status & 0x1fu) << 24) |
             ((uint32_t)(reg15 & 0x0fffu) << 12) | reg0_after;
  if (diag1)
    *diag1 = ((uint32_t)(reg3 & 0xffffu) << 16) | reg0_before;
  IO(0x02) = saved;
  if (!ok) return 0;
  *w0 = (r5 >> 4) & 0x0fffu;
  *w1 = ((r5 & 0x0fu) << 12) | r6;
  return 1;
}
#endif

#ifdef CCONT_RAMP
// NSM-3 and NSM-5 share one CCONT setup. The staged reg-3 ramp and
// regs 4/5/7 are identical; Ramp54 and Ramp56 differ only in reg6 bit 1
// (0x54 vs 0x56). Keep the clock-dependent 0x0A path and watchdog-fed
// settling delay. No MBUS or DSP configuration is needed here.
static void settle_delay(unsigned ticks) {
  __asm__ volatile(".syntax unified\n1: subs %0, %0, #1\n bne 1b\n"
                   : "+l"(ticks)
                   :
                   : "cc");
}
static int settle_supply(void) {
  unsigned blocks = 64;
  do {
    if (!watchdog(0x31)) return 0;
    settle_delay(0x400);
  } while (--blocks);
  return 1;
}
static uint32_t nsm_supply(void) {
  const uint8_t reg6 = (board_option & RS_RAMP56) ? 0x56 : 0x54;
  const unsigned clock = IO(0) & 15;
  const uint8_t mode = (clock == 1 || clock == 3) ? 0x0a : 0x0e;
  if (mode == 0x0a) {
    if (!ccont_write(3, 0x0a)) return 0;
  } else {
    for (unsigned i = 0; i < 3; ++i) {
      if (!ccont_write(3, (uint8_t)(0x0c + i))) return 0;
      if (i < 2 && !settle_supply()) return 0;
    }
  }
  if (!ccont_write(4, 0x20) || !ccont_write(5, 0x20) || !ccont_write(6, reg6) ||
      !ccont_write(7, 0x00))
    return 0;
  return 0x43030000u | (clock << 8) | mode;
}
#endif

int resident_vpp_settle(void) {
#if defined(DCT3_HPI_EARLY) && !defined(DCT3_EEPROM)
  if (board_option & RS_GENOUT1_VPP) {
    // Let the discrete regulator rise before issuing any NOR command.
    for (volatile unsigned i = 0; i < 0x1000; ++i) {}
    return watchdog(0x31);
  }
#endif
#ifdef CCONT_RAMP
  return settle_supply();
#else
  return 1;
#endif
}

static void reply(uint32_t word) { send_buffer(&word, 4); }

// A high TX line on its own cannot distinguish a dead handset from a
// rejected command. Send one diagnostic word in place of the echo, then
// park. Never execute or retry a rejected job.
static void reject(unsigned reason) {
  IO(0x19) = 0;
  reply(0x45520000u | reason);
}

#ifdef DCT3_EEPROM
// An EEPROM transfer reuses the RS01 envelope. The tag carries the payload
// CRC, never an LCD request. Only the station build receives data.
static unsigned serial_request(const struct Command* q) {
#ifdef DCT3_API
  uint8_t* data = (uint8_t*)0x10000u;  // First 128 bytes of the retired BT2.
#else
  uint8_t* data = (uint8_t*)0x2000u;
#endif
  unsigned* refresh = 0;
#ifdef ENABLE_EEPROM_WRITE
  unsigned busy = 0;
#endif
  if (q->op == EE_READ) {
    if (q->lcd) return EE_RANGE;
  }
#ifdef ENABLE_EEPROM_WRITE
  else if (q->op == EE_REFRESH) {
    // Re-read the block from this chip. No payload follows this command.
    unsigned error = eeprom_transfer(board_option, q->value, data, 0, 0);
    if (error) return error;
    if (service_crc(data, EE_CHUNK) != q->lcd) return EE_CRC;
    refresh = &busy;
  }
#ifndef DCT3_API
  else if (q->op == EE_WRITE) {
    receive_buffer(data, EE_CHUNK);
    if (service_crc(data, EE_CHUNK) != q->lcd) return EE_CRC;
  }
#endif
#endif
  else
    return 7;
  if (!watchdog(0x31)) return 4;
  unsigned result = eeprom_transfer(board_option, q->value, data, q->op != EE_READ, refresh);
  if (result) return result;
  uint32_t check = service_crc(data, EE_CHUNK);
  IO(0x19) = 0;
  reply(q->check);
  reply(q->value);
  reply(check);
  if (refresh) reply(*refresh);
  if (q->op == EE_READ) send_buffer(data, EE_CHUNK);
  return 0;
}
#elif defined(DCT3_API)
// Keep the flash window selected until both passes over the page finish.
// CRC checks the first pass against the bytes independently clocked out.
static unsigned direct_read(const struct Command* q) {
  if (q->op != READ || q->lcd || (q->value & 4095u) || q->value < BASE || q->value >= END)
    return 7;
  if (!watchdog(0x31)) return 4;
  const uint8_t saved = IO(0x73);
  IO(0x73) = saved & ~BANK_MASK;
  if (IO(0x73) & BANK_MASK) {
    IO(0x73) = saved;
    return 5;
  }
  const uint8_t* p = (const uint8_t*)q->value;
  const uint32_t crc = service_crc(p, 4096);
  IO(0x19) = 0;
  reply(q->check);
  reply(q->value);
  send_buffer(p, 4096);
  reply(crc);
  IO(0x73) = saved;
  return 0;
}
#else
static uint32_t xfer_setup(uint32_t busc, uint32_t packed) {
  const uint32_t ram_kib = packed >> 8;
  const uint32_t config = packed & 0xffu;
  XFER_STATE = 0;
  if (ram_kib < 128u || ram_kib > 1024u) return 1;
  const uint32_t status = xfer_probe_ram(busc, config);
  if (status) return status;
  XFER_SAVED_BUSC = busc;
  XFER_SAVED_CFG = config;
  XFER_STATE = XFER_READY;
  return 0;
}

static int read_page(const struct Command* q, int compressed) {
  const uint8_t* data = (const uint8_t*)q->value;
  uint8_t saved = IO(0x73);
  IO(0x73) = saved & ~BANK_MASK;
  if (IO(0x73) & BANK_MASK) {
    IO(0x73) = saved;
    return 0;
  }
  // Stage the page in SRAM so inter-byte timing is independent of the
  // installed NOR part. This buffer aliases the batch only between jobs.
  uint32_t* stage = (uint32_t*)0x2000;
  for (unsigned i = 0; i < 1024; ++i) stage[i] = ((const uint32_t*)data)[i];
  IO(0x73) = saved;
  uint32_t check = service_crc(stage, 4096);
#ifdef DCT3_LCD
  if (q->lcd) lcd_show(1, 0);
#endif
  if (compressed) {
    if (XFER_STATE != XFER_READY) return 0;
    if (*(volatile uint32_t*)0x40000u != XFER_SAVED_BUSC ||
        *(volatile uint8_t*)0x40002u != (uint8_t)XFER_SAVED_CFG)
      return 2;
    uint8_t* frame = (uint8_t*)XFER_OUT;
    const size_t cap = XFER_OUT_CAP - DCT3_XFER_HEADER;
    size_t wire = dct3_lz4_compress((const uint8_t*)stage, 4096, frame + DCT3_XFER_HEADER, cap,
                                    (uint16_t*)XFER_HASH);
    uint32_t codec = DCT3_XFER_LZ4;
    if (!wire || wire >= 4096) {
      codec = DCT3_XFER_RAW;
      wire = 4096;
      const uint8_t* src = (const uint8_t*)stage;
      for (size_t i = 0; i < wire; ++i) frame[DCT3_XFER_HEADER + i] = src[i];
    }
    uint32_t wire_crc = service_crc(frame + DCT3_XFER_HEADER, wire);
    dct3_xfer_header(frame, codec, 4096, (uint32_t)wire, check, wire_crc);
    IO(0x19) = 0;
    reply(q->check);
    reply(q->value);
    send_buffer(frame, DCT3_XFER_HEADER + (unsigned)wire);
    lcd_finish();
    return 1;
  }
  IO(0x19) = 0;
  reply(q->check);
  reply(q->value);
  send_buffer(stage, 4096);
  reply(check);
  // The first transfer doubles as the startup light pulse. No timer,
  // charge mode change or recurring flash of the LEDs on each update.
  lcd_finish();
  return 1;
}

#endif

void service(void) {
  IO(0x19) = 0x80;
  if (!watchdog(0x31)) return;
#ifdef DCT3_API
  // The MCU is executing out of the DSP's own RAM. Hold the DSP in
  // reset and identify the selected service explicitly in place of COBBA.
  IO(0x19) = 0;
  reply(HELLO);
#ifdef ENABLE_EEPROM_WRITE
  reply(0x41505246u);  // APRF, read or refresh the current EEPROM contents
#else
  reply(0x41504931u);  // API1, read only
#endif
#else
  uint32_t supply = 0;
#if defined(PANEL_None) && !defined(DCT3_EEPROM)
  if (board_option != RS_GENOUT1_VPP) return reject(4);
#endif
#ifdef CCONT_RAMP
  const uint32_t ramp = board_option & RS_RAMP_MASK;
  if (ramp) {
    // The 5210/3610 (NSM-5-class) path reaches this loader before its
    // normal CCONT startup, so initialize the CCONT interface first. The
    // 8210/8250 path uses the same ramp with register 6 = 0x56.
    if (ramp == RS_RAMP54 && (!ccont_write(0, 0x00) || !ccont_write(1, 0x00)))
      return reject(4);
    supply = nsm_supply();
    if (!supply) return reject(4);
  }
#endif

  // Read the handset COBBA identity as part of the bootstrap. This uses the
  // project's HPI program before the host accepts the service as ready.
  uint32_t cobba0 = 0, cobba1 = 0, diag0 = 0, diag1 = 0;
  if (!readCobba(&cobba0, &cobba1, &diag0, &diag1)) {
    IO(0x19) = 0;
    reply(HELLO);
    if (supply) reply(supply);
    reply(0x45520002u);
    reply(diag0);
    reply(diag1);
    return;
  }

  IO(0x19) = 0;
  reply(HELLO);
  if (supply) reply(supply);
  reply(COBBA);
  reply(cobba0);
  reply(cobba1);
#endif
  for (unsigned i = 1; i <= 32768; ++i) {
    struct Command q;
    receive_buffer(&q, sizeof q);
    IO(0x19) = 0x80;
    if (q.magic != HELLO) return reject(1);
    if (q.sequence != i) return reject(2);
    if (q.check != service_crc(&q, 20)) return reject(3);
#if !defined(DCT3_EEPROM) && !defined(DCT3_API)
#ifdef DCT3_LCD
    lcd_info = q.lcd;
#else
    // SETUP uses this word for transfer parameters, never for progress.
    if (q.lcd && q.op != SETUP) return reject(7);
#endif
#endif
    if ((q.op == STOP && q.value <= 1 && !q.lcd) ||
        (q.op == POWER && q.value == 0 && !q.lcd)) {
#if !defined(DCT3_EEPROM) && !defined(DCT3_API)
      lcd_finish();
#endif
      IO(0x19) = 0;
      reply(q.check);
      reply(q.op);
      // STOP with value 1 and an explicit POWER command both request the
      // normal CCONT power-off after the reply. The station releases the
      // charger relay before sending POWER so VCHAR cannot wake it again.
      if (q.op == POWER || q.value) watchdog(0);
      return;
    }
#ifdef DCT3_EEPROM
    const unsigned result = serial_request(&q);
    if (result) return reject(result);
#elif defined(DCT3_API)
    const unsigned result = direct_read(&q);
    if (result) return reject(result);
#else
    if (q.op == READ && !(q.value & 4095) && q.value >= BASE && q.value < END) {
      if (!watchdog(0x31)) return reject(4);
      if (!read_page(&q, 0)) return reject(5);
      continue;
    }
    if (q.op == READX && !(q.value & 4095) && q.value >= BASE && q.value < END) {
      if (XFER_STATE != XFER_READY) return reject(8);
      if (!watchdog(0x31)) return reject(4);
      const int page = read_page(&q, 1);
      if (page == 2) return reject(12);
      if (!page) return reject(5);
      continue;
    }
    if (q.op == SETUP) {
      if (!watchdog(0x31)) return reject(4);
      uint32_t status = xfer_setup(q.value, q.lcd);
      IO(0x19) = 0;
      reply(q.check);
      reply(SETUP);
      reply(status);
      continue;
    }
    if (q.op == COBBA) {
      if (!watchdog(0x31)) return reject(4);
      uint32_t w0 = 0, w1 = 0;
      uint32_t diag0 = 0, diag1 = 0;
      if (!readCobba(&w0, &w1, &diag0, &diag1)) {
        IO(0x19) = 0;
        reply(q.check);
        reply(0x45520001u);
        reply(diag0);
        reply(diag1);
        return;
      }
      IO(0x19) = 0;
      reply(q.check);
      reply(COBBA);
      reply(w0);
      reply(w1);
      continue;
    }
#ifdef DCT3_DEVICE
    if (q.op == BATCH && q.value >= 16 + 4128 && q.value <= 16 + 6 * 4128) {
      uint32_t* packet = (uint32_t*)0x2000;
      uint32_t result[6];
      receive_buffer(packet, q.value);
      if (packet[0] != BATCH || packet[2] != q.value - 16) return reject(6);
      if (!watchdog(0x31)) return reject(4);
      execute_job(packet, result);
      IO(0x19) = 0;
      reply(q.check);
      send_buffer(result, sizeof result);
      lcd_finish();
      if (result[3]) return;
      continue;
    }
    if (q.op == BATCHX && q.value >= DCT3_XFER_HEADER + 1 && q.value <= XFER_IN_CAP) {
      if (XFER_STATE != XFER_READY) return reject(8);
      uint8_t* frame = (uint8_t*)XFER_IN;
      uint8_t* packet = (uint8_t*)XFER_OUT;
      uint32_t result[6];
      receive_buffer(frame, q.value);
      if (dct3_xfer_get32(frame) != DCT3_XFER_PREFIX ||
          dct3_xfer_get32(frame + 4) != DCT3_XFER_MAGIC)
        return reject(6);
      const uint32_t codec = dct3_xfer_get32(frame + 8);
      const uint32_t raw_len = dct3_xfer_get32(frame + 12);
      const uint32_t wire_len = dct3_xfer_get32(frame + 16);
      const uint32_t raw_crc = dct3_xfer_get32(frame + 20);
      const uint32_t wire_crc = dct3_xfer_get32(frame + 24);
      if (raw_len < 16u || raw_len > DCT3_XFER_MAX_RAW ||
          wire_len > XFER_IN_CAP - DCT3_XFER_HEADER ||
          q.value != DCT3_XFER_HEADER + wire_len)
        return reject(6);
      if (service_crc(frame + DCT3_XFER_HEADER, wire_len) != wire_crc) return reject(10);
      if (codec == DCT3_XFER_LZ4) {
        size_t produced = 0;
        if (!dct3_lz4_decompress(frame + DCT3_XFER_HEADER, wire_len, packet, XFER_OUT_CAP,
                                 &produced) ||
            produced != raw_len)
          return reject(9);
      } else if (codec == DCT3_XFER_RAW && wire_len == raw_len) {
        for (uint32_t i = 0; i < raw_len; ++i)
          packet[i] = frame[DCT3_XFER_HEADER + i];
      } else {
        return reject(9);
      }
      if (service_crc(packet, raw_len) != raw_crc) return reject(10);
      if (!watchdog(0x31)) return reject(4);
      execute_job(packet, result);
      IO(0x19) = 0;
      reply(q.check);
      send_buffer(result, sizeof result);
      lcd_finish();
      if (result[3]) return;
      continue;
    }
#endif
    return reject(7);
#endif
  }
}
