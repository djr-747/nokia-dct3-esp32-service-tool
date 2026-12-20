/* MAD2 GENIO serial EEPROM driver. Word addresses and data go MSB first.
 * SDA is bit 0. Preserve all other outputs, including the LCD backlight.
 * A high SDA latch releases the open-drain output. Switch to input before
 * the slave ACK and data clocks. SCL is the selected board's clock bit.
 */
#include "serial_eeprom.h"
#define PORT (*(volatile uint8_t*)0x20020u)
#define DIR (*(volatile uint8_t*)0x20024u)
enum { SDA = 1, ADDRESS = 0xa0 };

struct Bus {
#ifdef DCT3_API
  unsigned base, drive, clock;
#else
  uint8_t base, drive, clock;
#endif
};

static void settle(void) {
  for (volatile unsigned n = 0; n < 16; ++n) {}
}
static void lines(const struct Bus* b, unsigned clock, unsigned data) {
  PORT = (uint8_t)(b->base | (clock ? b->clock : 0) | (data ? SDA : 0));
  settle();
}
static int start(const struct Bus* b) {
  lines(b, 0, 1);
  DIR = b->drive;
  lines(b, 1, 1);
  const uint8_t mask = b->clock | SDA;
  if ((PORT & mask) != mask) return 0;
  lines(b, 1, 0);
  lines(b, 0, 0);
  return 1;
}
static void stop(const struct Bus* b) {
  lines(b, 0, 0);
  DIR = b->drive;
  lines(b, 1, 0);
  lines(b, 1, 1);
}
static int send_byte(const struct Bus* b, unsigned v) {
  for (unsigned bit = 0x80; bit; bit >>= 1) {
    lines(b, 0, v & bit);
    lines(b, 1, v & bit);
    lines(b, 0, v & bit);
  }
  DIR = (uint8_t)(b->drive & ~SDA);
  lines(b, 0, 1);
  lines(b, 1, 1);
  const int ack = !(PORT & SDA);
  lines(b, 0, 1);
  DIR = b->drive;
  return ack;
}
static uint8_t read_byte(const struct Bus* b, unsigned last) {
  uint8_t v = 0;
  DIR = (uint8_t)(b->drive & ~SDA);
  for (unsigned n = 0; n < 8; ++n) {
    lines(b, 1, 1);
    v = (uint8_t)((v << 1) | (PORT & SDA));
    lines(b, 0, 1);
  }
  lines(b, 0, last);
  DIR = b->drive;
  lines(b, 1, last);
  lines(b, 0, last);
  return v;
}
static unsigned control(unsigned banked, unsigned offset) {
  return ADDRESS | (banked ? ((offset >> 7) & 14u) : 0u);
}
static int point(const struct Bus* b, unsigned banked, unsigned offset) {
  return start(b) && send_byte(b, control(banked, offset)) &&
         (banked || send_byte(b, offset >> 8)) && send_byte(b, offset);
}
static unsigned read_bytes(const struct Bus* b, unsigned banked, unsigned offset, uint8_t* p,
                           unsigned n) {
  if (!point(b, banked, offset) || !start(b) || !send_byte(b, control(banked, offset) | 1u)) {
    stop(b);
    return EE_NACK;
  }
#ifdef DCT3_API
  // API RAM duplicates byte stores across a halfword. Both the chunk
  // buffer and page scratch are halfword-aligned, including on readback.
  typedef uint16_t Halfword __attribute__((may_alias));
  for (unsigned i = 0; i < n; i += 2) {
    const unsigned high = read_byte(b, 0);
    const unsigned low = read_byte(b, i + 2 == n);
    *(Halfword*)(p + i) = (uint16_t)(high << 8 | low);
  }
#else
  for (unsigned i = 0; i < n; ++i) p[i] = read_byte(b, i + 1 == n);
#endif
  stop(b);
  return EE_OK;
}

#ifdef ENABLE_EEPROM_WRITE
static int same_page(const uint8_t* a, const uint8_t* b) {
  for (unsigned i = 0; i < EE_PAGE; ++i)
    if (a[i] != b[i]) return 0;
  return 1;
}
static unsigned store_page(const struct Bus* b, unsigned banked, unsigned offset, const uint8_t* p,
                           unsigned* refreshBusy, unsigned wc) {
  _Alignas(2) uint8_t previous[EE_PAGE];
  unsigned result = read_bytes(b, banked, offset, previous, EE_PAGE);
  if (result) return result;
  const int same = same_page(previous, p);
  if (refreshBusy) {
    // A refresh can rewrite a page only while it still equals the approved bytes.
    if (!same) return EE_VERIFY;
  } else if (same) {
    return EE_OK;
  }
  // On a refresh the source is the page we just read over I2C.
  const uint8_t* source = refreshBusy ? previous : p;
  // Some boards keep the EEPROM write-control input high with a pull-up.
  // Change it only for the page transaction, after all comparisons and
  // through the STOP edge. Restore the entry state on every exit.
  const struct Bus tx = {b->base & ~wc, b->drive | wc, b->clock};
  if (wc) {
    lines(&tx, 1, 1);
    DIR = tx.drive;
    settle();
    if (PORT & wc) {
      DIR = b->drive;
      lines(b, 1, 1);
      return EE_CONTROL;
    }
  }
  int ok = point(&tx, banked, offset);
  for (unsigned i = 0; ok && i < EE_PAGE; ++i) ok = send_byte(&tx, source[i]);
  stop(&tx);
  if (wc) {
    DIR = b->drive;
    lines(b, 1, 1);
  }
  if (!ok) return EE_NACK;
  // A busy EEPROM NACKs its address until the internal write finishes.
  for (unsigned tries = 0; tries < 128; ++tries) {
    int ready = start(b) && send_byte(b, control(banked, offset));
    stop(b);
    if (!ready) continue;
    if (refreshBusy && tries) ++*refreshBusy;
    result = read_bytes(b, banked, offset, previous, EE_PAGE);
    if (result) return result;
    return same_page(previous, p) ? EE_OK : EE_VERIFY;
  }
  return EE_TIMEOUT;
}
#endif

unsigned eeprom_transfer(uint32_t config, unsigned offset, uint8_t* bytes, unsigned writing,
                         unsigned* refreshBusy) {
  const unsigned kib = config & 255u, scl = (config >> 8) & 15u, wc = (config >> 12) & 15u;
  if ((config & 0xffff0000u) != EE_CONFIG || (scl != 2 && scl != 3) ||
      (wc && (wc != 3 || wc == scl)) ||
      (kib != 2 && kib != 4 && kib != 8 && kib != 16 && kib != 32) ||
      offset % EE_CHUNK || offset >= kib * 1024u)
    return EE_RANGE;
#ifndef ENABLE_EEPROM_WRITE
  if (writing || refreshBusy) return EE_RANGE;
#elif defined(DCT3_API)
  if (writing && !refreshBusy) return EE_RANGE;
#endif
  const uint8_t old_port = PORT, old_dir = DIR, clock = (uint8_t)(1u << scl);
  const struct Bus b = {(uint8_t)(old_port & ~(clock | SDA)), (uint8_t)(old_dir | clock | SDA),
                        clock};
  const unsigned banked = kib == 2;
  unsigned result = EE_OK;
  lines(&b, 1, 1);
  DIR = b.drive;
  settle();
  if ((PORT & (clock | SDA)) != (clock | SDA)) {
    result = EE_BUS;
  } else {
    // Check the device-select bits before sending a word address. A 24C16
    // ACKs the next bank. A single two-byte-address device at 0x50 does not.
    // This avoids sending a second address byte as data to a smaller chip.
    int present = start(&b) && send_byte(&b, ADDRESS);
    stop(&b);
    int second = start(&b) && send_byte(&b, ADDRESS | 2u);
    stop(&b);
    if (!present)
      result = EE_NACK;
    else if ((unsigned)second != banked)
      result = EE_GEOMETRY;
#ifdef ENABLE_EEPROM_WRITE
    else if (writing) {
      for (unsigned i = 0; i < EE_CHUNK && !result; i += EE_PAGE)
        result = store_page(&b, banked, offset + i, bytes + i, refreshBusy, wc ? 1u << wc : 0);
    }
#endif
    else
      result = read_bytes(&b, banked, offset, bytes, EE_CHUNK);
  }
  // Return both lines and the output direction to their entry state.
  DIR = old_dir;
  PORT = old_port;
  return result;
}
