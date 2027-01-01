/* x16 NOR operations for an SRAM-resident, big-endian ARM7.
 * Intel 290645-011 sections 3.2, 3.3 and 290580-020 sections 11-12.
 * Each request affects at most one block. No chip erase, lock-down,
 * protection register writes or guesses about other device types.
 */
#include <stdint.h>
#include <stddef.h>
#include "progress.h"
#include "board_option.h"
#include "nor_status.h"

#define ARRAY_BASE 0x200000u
// The build selects these constants from flash_chips.inc. The original DR32
// test harness uses a single, bounded 2 MiB geometry.
#ifdef DCT3_DEVICE
#if defined(DCT3_D3FP) && defined(DCT3_RESIDENT)
#error The virtual flash bus cannot be linked into an RS01 service
#endif
#if defined(NEEDS_RESIDENT) && !defined(DCT3_RESIDENT) && !defined(DCT3_D3FP)
#error This driver needs the resident supply switch
#endif
_Static_assert(ARRAY_SIZE == 0x20000u || ARRAY_SIZE == 0x40000u || ARRAY_SIZE == 0x80000u ||
               ARRAY_SIZE == 0x100000u || ARRAY_SIZE == 0x200000u || ARRAY_SIZE == 0x400000u,
               "Unsupported flash window");
_Static_assert(BOOT_BOTTOM == 0 || BOOT_BOTTOM == 1, "Missing parameter-block map");
#define EXPECTED_MAKER (DCT3_DEVICE >> 16)
#define EXPECTED_ID (DCT3_DEVICE & 0xffffu)
#else
#include "../dct3_service/legacy.h"
#define ARRAY_SIZE 0x200000u
#define BOOT_BOTTOM 0
#define EXPECTED_MAKER (DCT3_LEGACY_JEDEC >> 16)
#define EXPECTED_ID (DCT3_LEGACY_JEDEC & 0xffffu)
#endif
#ifndef SECTOR_MAP
#define SECTOR_MAP 0
#endif
#define ARRAY_END (ARRAY_BASE + ARRAY_SIZE)
#define MUX_MASK (ARRAY_SIZE <= 0x100000u ? 0u : ARRAY_SIZE == 0x200000u ? 4u : 12u)
#define TOP_START (ARRAY_END - 0x10000u)
#define PAGE 4096u
#define IO73 (*(volatile uint8_t*)0x20073u)
#if defined(DCT3_RESIDENT)
extern int resident_vpp_settle(void);
#endif
#ifdef DCT3_RESIDENT
static uint32_t genout1_vpp(unsigned enabled) {
  // UP8R/UP8S, UG3/UG3MA and GM8B. MAD2 pin 7 is output 1.
  // Preserve the other outputs, including CHAPS and audio.
  volatile uint8_t* genout = (volatile uint8_t*)0x20022u;
  const uint8_t old = *genout;
  *genout = enabled ? (uint8_t)(old | 2u) : (uint8_t)(old & ~2u);
  return (uint32_t)*genout << 16;
}
#endif
#if defined(DCT3_LCD)
extern uint32_t panel_flash_vpp(unsigned enabled);
static uint32_t flash_vpp(unsigned enabled) {
#ifdef DCT3_RESIDENT
  if (board_option & RS_GENOUT1_VPP) return genout1_vpp(enabled);
#endif
  return panel_flash_vpp(enabled);
}
#elif defined(DCT3_RESIDENT)
static uint32_t flash_vpp(unsigned enabled) { return genout1_vpp(enabled); }
#else
// The LCD-free legacy image is only selected for CTRL3-wired boards.
static uint32_t flash_vpp(unsigned enabled) {
  volatile uint8_t* ctrl3 = (volatile uint8_t*)0x20033u;
  uint8_t value = *ctrl3;
  *ctrl3 = enabled ? (uint8_t)(value | 0x01u) : (uint8_t)(value & (uint8_t)~0x01u);
  return ((uint32_t)*ctrl3 << 16) | ((uint32_t)*(volatile uint8_t*)0x200f3u << 8) |
         *(volatile uint8_t*)0x200b3u;
}
#endif

typedef volatile uint16_t* Flash;
/* ERASE_BLIND skips the live before_crc check for an unconditional sector
 * erase (fast write without a pre-read); the erased result is still checked. */
enum Operation { ERASE = 1, PROGRAM = 2, VERIFY = 3, ERASE_BLIND = 4 };

struct Request {
  uint32_t magic, op, address, length, before_crc, after_crc, data_length, check;
  uint16_t words[PAGE / 2];
};

struct Reply {
  uint32_t magic, check, address, status, observed, crc;
};
struct Batch {
  uint32_t magic, count, length, check;
  struct Request jobs[];
};
_Static_assert(offsetof(struct Request, words) == 32, "Job layout");
_Static_assert(sizeof(struct Request) == 4128, "Job stride");
_Static_assert(sizeof(struct Reply) == 24, "Reply layout");

static uint32_t update(uint32_t c, uint8_t b) {
  static const uint32_t table[256] = {
#include "crc_table.inc"
  };
  return (c >> 8) ^ table[(c ^ b) & 0xff];
}

static uint32_t stream(uint32_t c, const void* src, uint32_t n) {
  const uint8_t* p = src;
  while (n--) c = update(c, *p++);
  return c;
}
#ifdef DCT3_RESIDENT
uint32_t service_crc(const void* data, unsigned n) { return ~stream(~0u, data, n); }
#endif

static uint32_t array_crc(Flash p, uint32_t size) {
  uint32_t c = ~0u;
  for (unsigned i = 0; i < size / 2; ++i) {
    uint16_t w = p[i];
    c = update(update(c, w >> 8), (uint8_t)w);
  }
  return ~c;
}

static uint32_t chip_offset(uint32_t a) {
#ifdef DCT3_D3FP
  return a - ARRAY_BASE;
#else
  // Some boards put an inverter between CPU A21 and flash word A20.
  // It swaps the two 2 MiB halves of a directly wired 4 MiB array.
  uint32_t offset = a & (ARRAY_SIZE - 1u);
#if defined(DCT3_RESIDENT) && ARRAY_SIZE == 0x400000u
  if (board_option & RS_INVERT_A21) offset ^= 0x200000u;
#endif
  return offset;
#endif
}
static uint32_t block_size(uint32_t a) {
  const uint32_t offset = chip_offset(a);
  const uint32_t total = ARRAY_SIZE;
#if SECTOR_MAP == 1  // Am29LV boot-sector map: 16K + 2x8K + 32K + 64K main.
  if (BOOT_BOTTOM) {
    if (offset < 0x4000u) return 0x4000u;
    if (offset < 0x6000u) return 0x2000u;
    if (offset < 0x8000u) return 0x2000u;
    if (offset < 0x10000u) return 0x8000u;
    return 0x10000u;
  }
  if (offset < total - 0x10000u) return 0x10000u;
  {
    const uint32_t tail = offset - (total - 0x10000u);
    if (tail < 0x8000u) return 0x8000u;
    if (tail < 0xA000u) return 0x2000u;
    if (tail < 0xC000u) return 0x2000u;
    return 0x4000u;
  }
#elif SECTOR_MAP == 2  // Intel boot-block map: 16K + 2x8K + 96K + 128K main.
  if (BOOT_BOTTOM) {
    if (offset < 0x4000u) return 0x4000u;
    if (offset < 0x6000u) return 0x2000u;
    if (offset < 0x8000u) return 0x2000u;
    if (offset < 0x20000u) return 0x18000u;
    return 0x20000u;
  }
  if (offset >= total - 0x4000u) return 0x4000u;
  if (offset >= total - 0x6000u) return 0x2000u;
  if (offset >= total - 0x8000u) return 0x2000u;
  if (offset >= total - 0x20000u) return 0x18000u;
  return 0x20000u;
#elif SECTOR_MAP == 3  // Intel 28F001: 8K boot + 2x4K + 112K main.
  if (BOOT_BOTTOM) {
    if (offset < 0x2000u) return 0x2000u;
    if (offset < 0x3000u) return 0x1000u;
    if (offset < 0x4000u) return 0x1000u;
    return 0x1C000u;
  }
  if (offset >= total - 0x2000u) return 0x2000u;
  if (offset >= total - 0x3000u) return 0x1000u;
  if (offset >= total - 0x4000u) return 0x1000u;
  return 0x1C000u;
#elif SECTOR_MAP == 4  // Intel 28F008SA/SC uniform 64K blocks.
  (void)offset;
  (void)total;
  return 0x10000u;
#elif SECTOR_MAP == 5  // Atmel 49BV8192: 16K boot + 2x16K parameter + 976K main.
  if (BOOT_BOTTOM) {
    if (offset < 0x4000u) return 0x4000u;
    if (offset < 0x8000u) return 0x4000u;
    if (offset < 0xC000u) return 0x4000u;
    return total - 0xC000u;
  }
  if (offset >= total - 0x4000u) return 0x4000u;
  if (offset >= total - 0x8000u) return 0x4000u;
  if (offset >= total - 0xC000u) return 0x4000u;
  return total - 0xC000u;
#else
  return (BOOT_BOTTOM ? offset < 0x10000u : offset >= total - 0x10000u)
             ? 0x2000u
             : 0x10000u;
#endif
}
static uint32_t block_start(uint32_t a) {
#if SECTOR_MAP == 0 || SECTOR_MAP == 4
  return a & ~(block_size(a) - 1u);
#else
  for (uint32_t cur = ARRAY_BASE; cur < ARRAY_END;) {
    const uint32_t n = block_size(cur);
    if (!n) return cur;
    if (a < cur + n) return cur;
    cur += n;
  }
  return ARRAY_END;
#endif
}
#if defined(CMD_AMD) || defined(CMD_ATMEL)
#if SECTOR_MAP == 5
#define UNLOCK1 0x5555u
#define UNLOCK2 0x2AAAu
#else
#define UNLOCK1 0x555u
#define UNLOCK2 0x2AAu
#endif
static void jedec_unlock(Flash base) {
  base[UNLOCK1] = 0xAA;
  base[UNLOCK2] = 0x55;
}
static unsigned jedec_poll(Flash p, uint16_t expected, unsigned budget) {
  while (budget--) {
    const uint16_t v = *p;
    if ((v & 0x80u) == (expected & 0x80u)) return NOR_OK;
    if (v & 0x20u) return NOR_SR_ERROR | (v & 0xffu);
  }
  return NOR_TIMEOUT;
}
static void jedec_read_id(Flash base, uint16_t* maker, uint16_t* device) {
  jedec_unlock(base);
  base[UNLOCK1] = 0x90;
  *maker = base[0];
  *device = base[1];
  base[0] = 0xF0;
}
#endif

#if defined(DCT3_DEVICE) && !defined(NO_CFI)
// Intel C3 CFI bytes, read on the low byte of each x16 word. Require the
// exact command set, size, interface and both ordered regions before erase.
static int cfi_matches(Flash f) {
  f[0x55] = 0x98;
  const unsigned main = BOOT_BOTTOM ? 0x31 : 0x2d;
  const unsigned param = BOOT_BOTTOM ? 0x2d : 0x31;
#define CFI(i) (f[(i)] & 0xff)
  const unsigned size_code = ARRAY_SIZE == 0x100000u ? 20u : ARRAY_SIZE == 0x200000u ? 21u : 22u;
  int ok = CFI(0x10) == 'Q' && CFI(0x11) == 'R' && CFI(0x12) == 'Y' && CFI(0x13) == 3 &&
           CFI(0x14) == 0 && CFI(0x27) == size_code && CFI(0x28) == 1 &&
           CFI(0x29) == 0 && CFI(0x2c) == 2 && CFI(main) == ARRAY_SIZE / 0x10000u - 2 &&
           !CFI(main + 1) && !CFI(main + 2) && CFI(main + 3) == 1 && CFI(param) == 7 &&
           !CFI(param + 1) && CFI(param + 2) == 32 && !CFI(param + 3);
#undef CFI
  f[0] = 0xff;
  return ok;
}
#endif

static int valid(const struct Request* q) {
  if (q->magic != 0x43334a31 || q->address < ARRAY_BASE || q->address >= ARRAY_END) return 0;
  uint32_t target = ~0u;
  if (q->op == ERASE || q->op == ERASE_BLIND) {
    if (q->length != block_size(q->address) || block_start(q->address) != q->address ||
        q->data_length)
      return 0;
    for (unsigned i = 0; i < q->length; ++i) target = update(target, 0xff);
  } else if (q->op == PROGRAM || q->op == VERIFY) {
    if (q->length != PAGE || q->data_length != PAGE || (q->address & (PAGE - 1))) return 0;
    target = stream(target, q->words, PAGE);
  } else {
    return 0;
  }
  uint32_t c = stream(~0u, q, offsetof(struct Request, check));
  return ~target == q->after_crc && ~stream(c, q->words, q->data_length) == q->check;
}

#ifndef NO_LOCK_BITS
static unsigned lock_bits(Flash block) {
  *block = 0x90;
  unsigned bits = block[2] & 3;
  *block = 0xff;
  return bits;
}

static int set_lock(Flash block, unsigned locked) {
  *block = 0x60;
  *block = locked ? 0x01 : 0xd0;
  return lock_bits(block) == locked;
}
#endif

#if !defined(CMD_AMD) && !defined(CMD_ATMEL)
static unsigned wait_ready(Flash p, unsigned budget) {
  // Budget counts polls, not elapsed milliseconds. The bridge also has
  // a wall-clock cutoff. Never send commands to a busy or suspended chip.
  while (budget--) {
    unsigned sr = *p & 0xff;
    if (!(sr & 0x80)) continue;
    if (sr & 0x44) return NOR_SR_ERROR | sr;
    *p = 0x50;
    *p = 0xff;
    return sr & 0x7e ? NOR_SR_ERROR | sr : NOR_OK;
  }
  return NOR_TIMEOUT;
}
#endif

static unsigned mutate(const struct Request* q, Flash p, Flash block) {
  if (q->op == PROGRAM) {
    // Check every word before changing even one of them.
    for (unsigned i = 0; i < PAGE / 2; ++i)
      if ((p[i] & q->words[i]) != q->words[i]) return NOR_REQUIRES_ERASE;
  }
#if defined(CMD_AMD) || defined(CMD_ATMEL)
  Flash base = (Flash)ARRAY_BASE;
  unsigned status = NOR_OK;
  if (q->op == ERASE || q->op == ERASE_BLIND) {
    jedec_unlock(base);
    base[UNLOCK1] = 0x80;
    jedec_unlock(base);
    *block = 0x30;
    status = jedec_poll(block, 0xffffu, 32000000u);
  } else {
    for (unsigned i = 0; i < PAGE / 2; ++i) {
      if (p[i] == q->words[i]) continue;
      jedec_unlock(base);
      base[UNLOCK1] = 0xA0;
      p[i] = q->words[i];
      status = jedec_poll(p + i, q->words[i], 128000u);
      if (status != NOR_OK) break;
    }
  }
  return status;
#else
#ifndef NO_LOCK_BITS
  unsigned initial = lock_bits(block);
  if (initial & 2) return NOR_PROTECTED;
  if (initial && !set_lock(block, 0)) return NOR_PROTECTED;
#endif
  *block = 0x50;
  *block = 0xff;
  unsigned status = NOR_OK;
  if (q->op == ERASE || q->op == ERASE_BLIND) {
    *block = 0x20;
    *block = 0xd0;
    status = wait_ready(block, 16000000u);
  } else {
    for (unsigned i = 0; i < PAGE / 2; ++i) {
      if (p[i] == q->words[i]) continue;
      p[i] = 0x40;
      p[i] = q->words[i];
      status = wait_ready(p + i, 64000u);
      if (status != NOR_OK) break;
    }
  }
  if (status == NOR_TIMEOUT || (status & NOR_SR_ERROR && status & 0x44)) return status;
#ifndef NO_LOCK_BITS
  if (initial && !set_lock(block, 1)) return NOR_LOCK_FAILURE;
#endif
  return status;
#endif
}

static unsigned run(const struct Request* q, struct Reply* r) {
  if (IO73 & MUX_MASK) return NOR_BAD_MAP;
  Flash base = (Flash)ARRAY_BASE;
  Flash p = (Flash)q->address;
  Flash block = (Flash)block_start(q->address);
#if defined(CMD_AMD) || defined(CMD_ATMEL)
  uint16_t maker = 0, device = 0;
  jedec_read_id(base, &maker, &device);
#else
  *base = 0x90;
  uint16_t maker = base[0], device = base[1];
  *base = 0xff;
#endif
  if (maker != EXPECTED_MAKER || device != EXPECTED_ID) return NOR_WRONG_DEVICE;
#if defined(DCT3_DEVICE) && !defined(NO_CFI)
  if (!cfi_matches(base)) return NOR_WRONG_DEVICE;
#endif
  r->observed = array_crc(p, q->length);
  if (q->op != VERIFY) {
    if (q->op != ERASE_BLIND && r->observed != q->before_crc) return NOR_STALE;
    uint32_t vppState = flash_vpp(1);
#if defined(DCT3_RESIDENT)
    if (!resident_vpp_settle()) {
      flash_vpp(0);
      return NOR_TIMEOUT;
    }
#endif
    unsigned status = mutate(q, p, block);
    flash_vpp(0);
    if (status) {
      r->observed = vppState;
      return status;
    }
    r->observed = array_crc(p, q->length);
  }
  if (r->observed != q->after_crc) return NOR_VERIFY_ERROR;
  for (unsigned i = 0; i < q->length / 2; ++i) {
    uint16_t expected =
        (q->op == ERASE || q->op == ERASE_BLIND) ? 0xffff : q->words[i];
    if (p[i] != expected) return NOR_VERIFY_ERROR;
  }
  return NOR_OK;
}

static unsigned batch_run(const struct Batch* b, struct Reply* r) {
  if (b->count == 0 || b->count > 6 || b->length != b->count * sizeof(struct Request))
    return NOR_BAD_JOB;
  uint32_t c = stream(~0u, b, offsetof(struct Batch, check));
  if (~stream(c, b->jobs, b->length) != b->check) return NOR_BAD_JOB;
  uint32_t first = b->jobs[0].address;
  // One physical block per batch. The legacy bounded writer always
  // excludes the eight parameter blocks. The family bridge enforces the
  // chosen profile's settings range before sending a packet to SRAM.
  for (uint32_t i = 0; i < b->count; ++i) {
    const struct Request* q = &b->jobs[i];
    if (!valid(q) ||
#ifdef DCT3_DEVICE
        block_start(q->address) != block_start(first) ||
#else
        q->address >= TOP_START || (q->address >> 16) != (first >> 16) ||
#endif
        (i && (q->op == ERASE || q->op == ERASE_BLIND)) ||
        (i && q->address < b->jobs[i - 1].address))
      return NOR_BAD_JOB;
  }
  for (uint32_t i = 0; i < b->count; ++i) {
    r->address = b->jobs[i].address;
#ifdef DCT3_LCD
    lcd_show(i, b->jobs[i].op == ERASE || b->jobs[i].op == ERASE_BLIND ? LCD_ERASE : 0);
#endif
    unsigned status = run(&b->jobs[i], r);
#ifdef DCT3_LCD
    if (status || i + 1 == b->count) lcd_show(i + !status, status ? LCD_ERROR : 0);
#endif
    if (status != NOR_OK) return status;
  }
  return NOR_OK;
}

void execute_job(const void* input, struct Reply* r) {
  const struct Request* q = input;
  const struct Batch* b = input;
  uint8_t old = IO73;
  IO73 = old & ~MUX_MASK;
  r->magic = 0x43335231u;
  r->check = q->check;
  r->address = q->address;
  r->observed = 0;
  if (b->magic == 0x43334231u) {
    r->check = b->check;
    r->status = batch_run(b, r);
  } else {
#ifdef RESTORE_ONLY
    r->status = NOR_BAD_JOB;
#else
    r->status = valid(q) ? run(q, r) : NOR_BAD_JOB;
#endif
  }
  IO73 = old;
  r->crc = ~stream(~0u, r, offsetof(struct Reply, crc));
}
