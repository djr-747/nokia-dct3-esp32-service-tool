#include <Arduino.h>
#include <esp_attr.h>
#include <esp_cpu.h>
#include <soc/gpio_struct.h>
#include "pup.h"
#include "legacy.h"
#ifdef DCT3_FAMILY
#include "catalogue.h"
#include <family_images.h>
#ifdef DCT3_STATION
#include <mbedtls/sha256.h>
#include <station_images.h>
#endif
#else
#include "images.h"
#endif
#ifdef DCT3_RESTORE
#include <mbedtls/sha256.h>
#include <c3_approved.h>
#endif

// These are the measured wire roles for this harness. See PINS.md.
static_assert(sizeof(secondary) == 956, "Unexpected BT2 size");
static_assert(sizeof(reader) == 1536 && sizeof(mapImage) == 1536, "Unexpected SRAM image size");

// Only low and high impedance, including before the handset has power.
static constexpr uint32_t CLK = 1u << FCLK, DAT = 1u << WHITE;
static inline void clk(bool hi) {
  if (hi)
    GPIO.out_w1ts = CLK;
  else
    GPIO.out_w1tc = CLK;
}
static inline void dat(bool hi) {
  if (hi)
    GPIO.out_w1ts = DAT;
  else
    GPIO.out_w1tc = DAT;
}
static inline void releaseBus() { GPIO.out_w1ts = CLK | DAT; }
static inline uint32_t pins() {
  uint32_t p = GPIO.in;
  return (((p >> RED) & 1) << 2) | ((p >> WHITE) & 3);  // FCLK, phone TX, phone RX
}
static inline bool tx() { return GPIO.in & (1u << BLUE); }
void initBus() {
  pinMode(BLUE, INPUT);
  pinMode(RED, INPUT);
  releaseBus();
  gpio_config_t c = {};
  c.pin_bit_mask = CLK | DAT;
  c.mode = GPIO_MODE_INPUT_OUTPUT_OD;
  ESP_ERROR_CHECK(gpio_config(&c));
  releaseBus();
}

uint8_t pupPaySetup = 13, pupPayLow = 6, pupPayHigh = 3;
uint8_t pupReadLow = 16, pupReadHigh = 16, pupReadGap = 30;

namespace {
constexpr size_t Bt2Bytes = 956;
uint8_t suppliedBt2[Bt2Bytes];
const uint8_t* activeBt2 = secondary;

// PUP bit-banging is calibrated against the CPU cycle counter. Arduino's
// delayMicroseconds() reads the system timer and has several microseconds of
// call/loop overhead at the short delays used here, which made the actual
// wire rate depend on startup code rather than the requested rate. These
// inline cycle waits keep the requested setup/low/high phases accurate once
// the handset resident loader is entered.
constexpr uint32_t CyclesPerUs = (F_CPU + 500000u) / 1000000u;
static inline uint32_t cycles() { return uint32_t(esp_cpu_get_cycle_count()); }
static inline void waitCycles(uint32_t start, uint32_t elapsed) {
  while (uint32_t(cycles() - start) < elapsed) {
  }
}
static inline void waitUs(uint32_t us) {
  if (!us) return;
  waitCycles(cycles(), us * CyclesPerUs);
}
uint8_t bootConfig = 0x65;
bool manualStart = false;
uint32_t t0, last, ack, syncAt, lengthAt, lengthAck;
inline bool sessionAlive() {
  return manualStart ? (micros() - t0 < 26000000) : gpio_get_level(CHARGER);
}
struct Edge {
  uint32_t us, bits;
};
Edge trace[1024];
unsigned used;
bool overflow;
inline uint32_t age() { return micros() - t0; }
inline void sample() {
  uint32_t p = pins();
  if (p == last) return;
  last = p;
  if (used < sizeof(trace) / sizeof(trace[0]))
    trace[used++] = {age(), p};
  else
    overflow = true;
}
void watch(unsigned us) {
  const uint32_t t = micros();
  do {
    sample();
  } while (micros() - t < us);
}
unsigned errors, firstError, firstLow, bitsSent, remaining;
// Clock sense and handset RX captured at the failing sample, before the
// following edges or the cleanup code change the GPIO state.
unsigned firstWire, firstWanted;
uint8_t info[155], dummy[3];
unsigned count;
uint32_t dropUs, upUs, downUs, readyUs;
uint32_t responseWaitUs = 5000;
unsigned legacyReadHalfUs = 30;
bool waitLine(bool level, uint32_t limit) {
  uint32_t t = micros();
  do {
    sample();
    if (tx() == level) return true;
  } while (micros() - t < limit);
  return false;
}
IRAM_ATTR void writeByte(uint8_t b, unsigned setup, unsigned low, unsigned high) {
  const uint32_t setupCycles = setup * CyclesPerUs;
  const uint32_t lowCycles = low * CyclesPerUs;
  const uint32_t highCycles = high * CyclesPerUs;
  unsigned errs = errors, firstErr = firstError, first = firstLow, sent = bitsSent;
  for (int j = 0; j < 8; j++) {
    const bool v = (b >> j) & 1;
    const uint32_t start = cycles();
    if (v)
      GPIO.out_w1ts = DAT;
    else
      GPIO.out_w1tc = DAT;
    waitCycles(start, setupCycles);
    const uint32_t p = GPIO.in;
    if (((p >> RED) & 1u) != 1u || ((p >> WHITE) & 1u) != unsigned(v)) {
      if (!errs) {
        firstErr = sent;
        firstWire = (((p >> RED) & 1u) << 1) | ((p >> WHITE) & 1u);
        firstWanted = 2u | unsigned(v);
      }
      errs++;
    }
    GPIO.out_w1tc = CLK;
    waitCycles(cycles(), lowCycles);
    GPIO.out_w1ts = CLK;
    waitCycles(cycles(), highCycles);
    sent++;
    if (!(GPIO.in & (1u << BLUE)) && !first) first = sent;
  }
  errors = errs;
  firstError = firstErr;
  firstLow = first;
  bitsSent = sent;
}
#ifdef DCT3_FAMILY
// Resident-loader payload timing uses the synchronous PUP phase correctly:
// data changes while the clock is low, is held for the requested setup before
// the rising latch edge, and stays stable through the clock-high phase. The
// low phase is max(low, setup) so either value can be the limiting hold.
IRAM_ATTR void writePayloadByte(uint8_t b, unsigned setup, unsigned low, unsigned high) {
  const uint32_t lowCycles = (setup > low ? setup : low) * CyclesPerUs;
  const uint32_t highCycles = high * CyclesPerUs;
  unsigned errs = errors, firstErr = firstError, first = firstLow, sent = bitsSent;
  for (int j = 0; j < 8; j++) {
    const bool v = (b >> j) & 1;
    GPIO.out_w1tc = CLK;
    const uint32_t start = cycles();
    if (v)
      GPIO.out_w1ts = DAT;
    else
      GPIO.out_w1tc = DAT;
    waitCycles(start, lowCycles);
    const uint32_t p = GPIO.in;
    if (((p >> RED) & 1u) != 0u || ((p >> WHITE) & 1u) != unsigned(v)) {
      if (!errs) {
        firstErr = sent;
        firstWire = (((p >> RED) & 1u) << 1) | ((p >> WHITE) & 1u);
        firstWanted = unsigned(v);
      }
      errs++;
    }
    GPIO.out_w1ts = CLK;
    waitCycles(cycles(), highCycles);
    sent++;
    if (!(GPIO.in & (1u << BLUE)) && !first) first = sent;
  }
  errors = errs;
  firstError = firstErr;
  firstLow = first;
  bitsSent = sent;
}
#endif
IRAM_ATTR uint8_t readByte(unsigned half) {
  const uint32_t halfCycles = half * CyclesPerUs;
  uint8_t b = 0;
  for (int j = 0; j < 8; j++) {
    GPIO.out_w1tc = CLK;
    waitCycles(cycles(), halfCycles);
    if (GPIO.in & (1u << BLUE)) b |= 1u << j;
    GPIO.out_w1ts = CLK;
    waitCycles(cycles(), halfCycles);
  }
  return b;
}
IRAM_ATTR uint8_t readLegacyByteAt(unsigned half, unsigned sampleUs) {
  const uint32_t halfCycles = half * CyclesPerUs;
  const uint32_t requestedSampleCycles = sampleUs * CyclesPerUs;
  const uint32_t sampleCycles = (requestedSampleCycles < halfCycles) ? requestedSampleCycles : halfCycles;
  uint8_t b = 0;
  for (int j = 0; j < 8; j++) {
    GPIO.out_w1ts = CLK;
    const uint32_t start = cycles();
    waitCycles(start, sampleCycles);
    if (GPIO.in & (1u << BLUE)) b |= 1u << j;
    waitCycles(start, halfCycles);
    GPIO.out_w1tc = CLK;
    waitCycles(cycles(), halfCycles);
  }
  return b;
}
IRAM_ATTR uint8_t readLegacyByte(unsigned half) { return readLegacyByteAt(half, half); }
#ifdef DCT3_FAMILY
IRAM_ATTR uint8_t readResidentByte(unsigned low, unsigned high) {
  const uint32_t lowCycles = low * CyclesPerUs;
  const uint32_t highCycles = high * CyclesPerUs;
  uint8_t b = 0;
  for (int j = 0; j < 8; j++) {
    GPIO.out_w1tc = CLK;
    waitCycles(cycles(), lowCycles);
    if (GPIO.in & (1u << BLUE)) b |= 1u << j;
    GPIO.out_w1ts = CLK;
    waitCycles(cycles(), highCycles);
  }
  return b;
}
uint8_t receiveLoaded(unsigned low, unsigned high, unsigned gap) {
  waitUs(gap);
  return readResidentByte(low, high);
}
#endif
void uploadSecondary(unsigned setup, unsigned low, unsigned high, int mode) {
  const uint8_t* image = activeBt2;
#ifdef DCT3_FAMILY
  // A supplied loader is transferred verbatim. The built-in images have
  // their own ROM checksums and are selected before any handset flash read.
  if (image == secondary) image = secondaryFor(bootConfig);
#endif
  for (unsigned i = 0; i < Bt2Bytes; i++) {
    writeByte(image[i], setup, low, high);
    if (firstLow && i + 1 != Bt2Bytes) {
      remaining = Bt2Bytes - i - 1;
      break;
    }
  }
  dat(false);
  if (mode == 12) {
    // kNok sends three zero command bytes before it reads
    // the legacy identity stream. The low-clock waits expose the preloader's
    // alternating ready/ACK levels; only the data bytes are clock-high reads.
    clk(false);
    bool level = false;
    if (!waitLine(level, responseWaitUs)) return;
    for (unsigned i = 0; i < 3; i++) {
      writeByte(0, setup, low, high);
      clk(false);
      level = !level;
      if (!waitLine(level, responseWaitUs)) return;
    }
    dropUs = age();
    readyUs = dropUs;
    info[count++] = readLegacyByte(legacyReadHalfUs);  // 0x90 response marker
    for (unsigned i = 0; i < 35; i++) info[count++] = readLegacyByte(legacyReadHalfUs);
    for (unsigned i = 0; i < 101; i++) {
      const uint8_t b = readLegacyByte(legacyReadHalfUs);
      info[count++] = b;
      if (!b) break;
    }
    for (unsigned i = 0; i < 8; i++) info[count++] = readLegacyByte(legacyReadHalfUs);
    info[count++] = readLegacyByteAt(legacyReadHalfUs, 2);  // checksum is the last tail byte
    return;
  }
  if (mode == 13) {
    // Diagnostic counterpart to mode 12: allow the BT2 to settle, send the
    // three known zero startup bytes without status waits, and capture TX.
    watch(2900);
    for (unsigned i = 0; i < 3; i++) writeByte(0, setup, low, high);
    clk(false);
    dropUs = age();
    readyUs = dropUs;
    for (unsigned i = 0; i < sizeof(info); i++) info[count++] = readLegacyByte(30);
    return;
  }
  if (mode == 11) {
    // kNok's legacy path polls the ready level with FCLK low, then reads the
    // reply immediately with data sampled while FCLK is high. Do not consume
    // the source-built loader's 00/FF/00 dummy sequence here.
    clk(false);
    if (!waitLine(true, responseWaitUs)) return;
    dropUs = age();
    readyUs = dropUs;
    for (unsigned i = 0; i < sizeof(info); i++) info[count++] = readLegacyByte(30);
    return;
  }
  if (!waitLine(false, mode == 9 ? responseWaitUs : 2000)) return;
  dropUs = age();
  if (remaining || mode == 5) return;
  if (mode == 10) {
    watch(2900);
    dummy[0] = readByte(15);
    if (!waitLine(true, responseWaitUs)) return;
    upUs = age();
    watch(500);
    dummy[1] = readByte(15);
    watch(100);
    for (unsigned i = 0; i < sizeof(info); i++) {
      uint8_t b = readLegacyByte(30);
      info[count++] = b;
      if (i >= 36 && b == 0 && i < 137) {
        for (int k = 0; k < 9; k++) info[count++] = readLegacyByte(30);
        break;
      }
    }
    return;
  }
  if (mode == 9) {
    // The legacy probe uses the post-upload TX-low transition as ready and
    // reads the reply directly. kNok uses a slower half-period for this data.
    clk(false);
    readyUs = dropUs;
    watch(100);
    for (unsigned i = 0; i < sizeof(info); i++) {
      uint8_t b = readLegacyByte(30);
      info[count++] = b;
      if (i >= 36 && b == 0 && i < 137) {
        for (int k = 0; k < 9; k++) info[count++] = readByte(15);
        break;
      }
    }
    return;
  }
  watch(2900);
  dummy[0] = readByte(15);
  if (!waitLine(true, responseWaitUs)) return;
  upUs = age();
  watch(mode == 8 ? 4000 : 500);
  dummy[1] = readByte(15);
  if (!waitLine(false, responseWaitUs)) return;
  downUs = age();
  watch(100);
  dummy[2] = readByte(15);
  if (!waitLine(true, responseWaitUs)) return;
  readyUs = age();
  watch(100);
  for (unsigned i = 0; i < sizeof(info); i++) {
    uint8_t b = readByte(15);
    info[count++] = b;
    if (i >= 36 && b == 0 && i < 137) {
      for (int k = 0; k < 9; k++) info[count++] = readByte(15);
      break;
    }
  }
}

void scope(int mode, unsigned len, unsigned setup, unsigned low, unsigned high) {
  // Observe the blue falling edge with both FBUS lines released.
  // Only modes 4+ enable the white pull-up, after the phone acknowledges.
  bool seenHigh = false;
  uint32_t rising = 0;
  while (age() < 205000) {
    sample();
    const uint32_t now = age();
    if (last & 2) {
      if (!seenHigh) rising = now;
      seenHigh = true;
    } else if (seenHigh && !ack && (manualStart || now > 25000) && now - rising > 1000) {
      ack = now;
      if (mode >= 2) {
        if (mode >= 4) {
          dat(false);
          gpio_pullup_en(WHITE);
        }
        watch(25);
        syncAt = age();
        clk(true);
        watch(32);
        clk(false);
        watch(32);
        clk(true);
        watch(65);
        if (mode == 2) {
          watch(24000);
          return;
        }
        lengthAt = age();
        for (int i = 0; i < 16; ++i) {
          uint8_t b = i < 8 ? len >> 8 : len;
          if (mode >= 4) dat((b >> (i % 8)) & 1);
          watch(setup);
          clk(false);
          watch(low);
          clk(true);
          watch(high);
          if (tx() && !lengthAck) lengthAck = age();
        }
        if (mode >= 4) dat(false);
        if (!lengthAck && waitLine(true, 100)) lengthAck = age();
        if (mode >= 5 && lengthAck) {
          watch(100);
          uploadSecondary(setup, low, high, mode);
        } else
          watch(22000);
        return;
      }
    } else if (!(last & 2))
      seenHigh = false;
  }
}
}  // namespace
namespace {
constexpr uint32_t FLASH_BEGIN = 0x200000, FLASH_LIMIT = 0x400000, PAGE = 4096;
uint8_t page[PAGE];

bool validFrame() {
  if (bitsSent != 8 * sizeof(secondary) || dummy[0] || dummy[1] != 0xff || dummy[2] || count < 46 ||
      count > 146 || info[0] != 0x90 || info[1] == 0 || info[1] == 0xff ||
#ifndef DCT3_FAMILY
      info[2] != 0x20 || info[3] != bootConfig ||
#endif
      info[count - 10] != 0 || !readyUs || !lengthAck || !dropUs || !upUs || !downUs || errors ||
      remaining)
    return false;
  uint8_t sum = 0;
  for (unsigned i = 1; i < count; i++) sum += info[i];
  return sum == 0xff;
}
uint32_t bigEndian(const uint8_t* p) {
  return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
}
bool validInfo(uint32_t id = DCT3_LEGACY_JEDEC, bool requireA1 = true) {
  return validFrame() && (!requireA1 || info[1] == 0xa1) && bigEndian(info + count - 9) == id &&
         bigEndian(info + count - 5) == 0;
}
void send16(uint16_t h) {
  writeByte(h >> 8, 13, 6, 3);
  writeByte(h, 13, 6, 3);
}
bool loadAlgorithm(const uint8_t* image, size_t size, uint32_t first, uint32_t end,
                   const uint8_t* payload = nullptr, size_t extra = 0, uint32_t lcd = 0,
                   uint32_t busc = 0) {
  delayMicroseconds(150);
  uint16_t sum = 0;
  if (busc) {
    send16(busc >> 16);
    send16(busc);
  }
  send16(size + extra + 4);
  for (unsigned i = 0; i < size + extra; i += 2) {
    const uint8_t* p = i < size ? image + i : payload + (i - size);
    uint16_t v = uint16_t(p[0]) << 8 | p[1];
    if (lcd && i == 16) v = lcd >> 16;
    if (lcd && i == 18) v = lcd;
    if (image != mapImage && !payload) {
      if (i == 4) v = first >> 16;
      if (i == 6) v = first;
      if (i == 8) v = end >> 16;
      if (i == 10) v = end;
    }
    send16(v);
    sum += v;
    if (payload && (i % 512) == 510) {
      if (errors || !sessionAlive()) return false;
      delay(1);
    }
  }
  if (errors) return false;
  send16(-sum);
  delayMicroseconds(200);
  send16(0);  // BT2 consumes one more word after the checksum
  dat(false);
  gpio_pullup_dis(WHITE);
  delay(2);
  return true;
}
bool waitTxLow(unsigned budget) {
  // Hold FCLK high while the ARM is busy. The caller must still validate
  // the signature or CRC once the line drops.
  unsigned since = micros();
  while (tx() && micros() - since < budget && sessionAlive()) delay(1);
  return !tx() && sessionAlive();
}
bool displayReady() {
  // NSM-3 A1 measured 88 ms on first draw and 191 ms on a clock
  // timeout. Let the ARM's own display timeout fall back to a dark read.
  if (waitTxLow(350000)) return true;
  Serial.println("FAIL lcd_ready");
  return false;
}
uint8_t receive(unsigned half, unsigned gap) {
  waitUs(gap);
  return readByte(half);
}
uint32_t receive32(unsigned half, unsigned gap) {
  uint32_t v = 0;
  for (int i = 0; i < 4; i++) v = (v << 8) | receive(half, gap);
  return v;
}
uint32_t crc32(const uint8_t* buf, size_t n) {
  uint32_t c = ~0u;
  while (n--) {
    c ^= *buf++;
    for (int j = 0; j < 8; j++) c = (c >> 1) ^ ((c & 1) ? 0xedb88320u : 0u);
  }
  return ~c;
}
void bootReport() {
  scope(7, Bt2Bytes, 13, 6, 3);
  Serial.printf("BOOT ack=%lu length=%lu received=%lu ready=%lu errors=%u id=", ack, lengthAck,
                dropUs, readyUs, errors);
  for (unsigned i = 0; i < count; i++) Serial.printf("%02x", info[i]);
  Serial.println();
}
void readPages(uint32_t first, unsigned blocks, unsigned half, unsigned gap,
               uint32_t id = DCT3_LEGACY_JEDEC, const uint8_t* code = reader,
               size_t codeSize = sizeof(reader), uint32_t lcd = 0) {
  bootReport();
  if (!id) {
    if (!validFrame()) Serial.println("FAIL id");
    return;
  }
  if (!validInfo(id, code == reader)) {
    Serial.println("FAIL id");
    return;
  }
  if (!blocks) {
    if (!loadAlgorithm(mapImage, sizeof(mapImage), 0, 0)) {
      Serial.println("FAIL send");
      return;
    }
    if (receive32(half, gap) != 0x4d415031 || errors) {
      Serial.println("FAIL map");
      return;
    }
    constexpr unsigned n = 6 * 32 + 40;
    for (unsigned i = 0; i < n; i++) page[i] = receive(half, gap);
    uint32_t check = receive32(half, gap);
    if (crc32(page, n) != check) {
      Serial.println("FAIL map_crc");
      return;
    }
    Serial.printf("MAP %08lx ", check);
    for (unsigned i = 0; i < n; i++) Serial.printf("%02x", page[i]);
    Serial.println();
    return;
  }
  if (!loadAlgorithm(code, codeSize, first, first + blocks * PAGE, nullptr, 0, lcd)) {
    Serial.println("FAIL send");
    return;
  }
  if (lcd && !displayReady()) return;
  uint32_t magic = receive32(half, gap);
  Serial.printf("ALGO magic=%08lx errors=%u time=%lu\n", magic, errors, age());
  if (magic != bigEndian(code + 12) || errors) {
    Serial.println("FAIL algorithm");
    return;
  }
  for (unsigned i = 0; i < blocks; i++) {
    if (age() > 23000000 || !sessionAlive()) {
      Serial.println("FAIL cutoff");
      return;
    }
    const uint32_t addr = receive32(half, gap);
    if (addr != first + i * PAGE) {
      Serial.printf("FAIL address=%08lx\n", addr);
      return;
    }
    for (unsigned j = 0; j < PAGE; j++) {
      page[j] = receive(half, gap);
      if ((j % 512) == 511) delay(1);
    }
    if (lcd && !displayReady()) return;
    uint32_t expected = receive32(half, gap);
    uint32_t actual = crc32(page, PAGE);
    if (actual != expected) {
      Serial.printf("FAIL crc addr=%06lx got=%08lx expect=%08lx time=%lu\n", addr, actual, expected,
                    age());
      return;
    }
    Serial.printf("PAGE %06lx %08lx %lu\n", addr, expected, age());
    Serial.write(page, PAGE);
  }
}

void clearTrace() {
  errors = firstError = firstLow = bitsSent = remaining = count = 0;
  dropUs = upUs = downUs = readyUs = 0;
  memset(dummy, 0, sizeof(dummy));
  used = 0;
  last = 8;
  overflow = false;
  ack = syncAt = lengthAt = lengthAck = 0;
}

// Bound token widths before sscanf. Reject junk after a valid prefix so
// malformed input cannot quietly select a default and energise the relay.
bool validTokens(const char* args, unsigned minFields, unsigned maxFields, bool hexFirst = false) {
  unsigned n = 0;
  while (*args) {
    if (*args == ' ') {
      ++args;
      continue;
    }
    const bool hex = hexFirst && !n;
    const size_t length = strspn(args, hex ? "0123456789abcdefABCDEF" : "0123456789");
    if (!length || length > (hex ? 6u : 5u) || ++n > maxFields) return false;
    args += length;
    if (*args && *args != ' ') return false;
  }
  return n >= minFields;
}
}  // namespace

void useDefaultBt2() { activeBt2 = secondary; }
bool selectBt2(const uint8_t* image, size_t size, uint32_t expectedCrc) {
  if (!image || size != Bt2Bytes || crc32(image, size) != expectedCrc) return false;
  memcpy(suppliedBt2, image, Bt2Bytes);
  activeBt2 = suppliedBt2;
  return true;
}

void runRead(const char* args, esp_timer_handle_t cutoff) {
  unsigned long addr = 0;
  unsigned blocks = 0, half = 16, gap = 30;
  if (args && !validTokens(args, 2, 4, true)) {
    Serial.println("ERR range");
    return;
  }
  int n = args ? sscanf(args, "%lx %u %u %u", &addr, &blocks, &half, &gap) : 0;
  if (args && (n < 2 || addr < FLASH_BEGIN || addr >= FLASH_LIMIT || (addr % PAGE) || !blocks ||
               blocks > (FLASH_LIMIT - addr) / PAGE || half < 2 || half > 24 || gap > 100 ||
               uint64_t(blocks) * 4104 * (16 * (half + 1) + gap) > 21500000)) {
    Serial.println("ERR range");
    return;
  }
  if (gpio_get_level(CHARGER) || pins()) {
    Serial.printf("ERR not_rest bits=%lu\n", pins());
    return;
  }
  clearTrace();
  clk(false);
  delay(2);
  if (esp_timer_start_once(cutoff, 26000000) != ESP_OK) {
    releaseBus();
    Serial.println("ERR timer");
    return;
  }
  t0 = micros();
  gpio_set_level(CHARGER, 1);
  readPages(addr, blocks, half, gap);
  gpio_pullup_dis(WHITE);
  gpio_set_level(CHARGER, 0);
  esp_timer_stop(cutoff);
  releaseBus();
  delay(75);
  Serial.printf("DONE gpio21=%d rest=%lu\n", gpio_get_level(CHARGER), pins());
}

void runProbe(const char* args, esp_timer_handle_t cutoff) {
  int mode = 0;
  unsigned len = 956, setup = 12, low = 5, high = 3;
  unsigned responseMs = 5;
  unsigned legacyHalf = 30;
  if (!validTokens(args, 1, 7)) {
    Serial.println("ERR probe");
    return;
  }
  const int n = sscanf(args, "%d %u %u %u %u %u %u", &mode, &len, &setup, &low, &high,
                       &responseMs, &legacyHalf);
  if (n < 1 || mode < 0 || mode > 13 || (len != 0 && len != 956) || (mode >= 5 && len != 956) ||
      !setup || !low || !high || setup > 40 || low > 40 || high > 40 || responseMs < 1 ||
      responseMs > (mode >= 9 ? 2000u : 100u) ||
      (mode == 12 && (legacyHalf < 2 || legacyHalf > 100)) || (mode != 12 && n >= 7)) {
    Serial.println("ERR probe");
    return;
  }
  if (gpio_get_level(CHARGER) || pins()) {
    Serial.printf("ERR not_rest bits=%lu\n", (unsigned long)pins());
    return;
  }
  clearTrace();
  if (mode >= 9 && n < 6) responseMs = 1500;
  responseWaitUs = responseMs * 1000;
  legacyReadHalfUs = legacyHalf;
  if (mode >= 1) clk(false);

  delay(2);
  if (esp_timer_start_once(cutoff, mode >= 9 ? 5000000 : 1000000) != ESP_OK) {
    responseWaitUs = 5000;
    releaseBus();
    Serial.println("ERR timer");
    return;
  }
  t0 = micros();
  gpio_set_level(CHARGER, 1);
  scope(mode, len, setup, low, high);
  responseWaitUs = 5000;
  legacyReadHalfUs = 30;
  const uint32_t endAt = age();
  gpio_pullup_dis(WHITE);
  gpio_set_level(CHARGER, 0);
  esp_timer_stop(cutoff);
  releaseBus();
  delay(75);
  Serial.printf(
      "RESULT mode=%d ack=%lu sync=%lu length=%lu accept=%lu end=%lu edges=%u overflow=%d wait=%u legacy_half=%u\n",
      mode, ack, syncAt, lengthAt, lengthAck, endAt, used, overflow, responseMs, legacyHalf);
  if (mode >= 5) {
    Serial.printf(
        "BODY sent=%u errors=%u firstErr=%u firstLow=%u left=%u drop=%lu up=%lu down=%lu ready=%lu "
        "dummy=%02x%02x%02x\n",
        bitsSent, errors, firstError, firstLow, remaining, dropUs, upUs, downUs, readyUs, dummy[0],
        dummy[1], dummy[2]);
    Serial.printf("INFO n=%u hex=", count);
    for (unsigned i = 0; i < count; i++) Serial.printf("%02x", info[i]);
    Serial.println();
  }
  for (unsigned i = 0; i < used; ++i) Serial.printf("T %lu %lu\n", trace[i].us, trace[i].bits);
  Serial.printf("DONE gpio21=%d rest=%lu\n", gpio_get_level(CHARGER), pins());
}

#if defined(DCT3_RESTORE) || defined(DCT3_STATION)
namespace {
// Generated header pins one writer binary and the SHA-256 of each request.
// The default sketch has no restore command and no writer image.
constexpr size_t JOB_BYTES = 4128;
#ifdef DCT3_RESTORE
static_assert(sizeof(writerImage) == 4096 && sizeof(allowedDigests) % 32 == 0,
              "Invalid restore header");
#endif
#ifdef DCT3_STATION
uint8_t request[16 + 6 * JOB_BYTES + 32];  // extra bytes bind the following packet
#else
uint8_t request[16 + 6 * JOB_BYTES];
#endif
bool batchSucceeded = false;

void handleBatch(size_t size, const uint8_t* code, uint32_t id, uint32_t lcd = 0) {
  batchSucceeded = false;
  scope(7, Bt2Bytes, 13, 6, 3);
  if (!validInfo(id)) {
    Serial.printf("FAIL boot ack=%lu count=%u errors=%u\n", ack, count, errors);
    return;
  }
  Serial.printf("ACCEPTED ack=%lu ready=%lu\n", ack, readyUs);
  if (!loadAlgorithm(code, 4096, 0, 0, request, size, lcd)) {
    Serial.printf("FAIL send errors=%u\n", errors);
    return;
  }
  // The RAM job runs locally with FCLK released. It pulls TX low once
  // the job has completed and the result is ready to shift out.
  const uint32_t sent = age();
  while (tx() && age() < 24600000 && sessionAlive()) delay(1);
  if (tx() || age() >= 24600000 || !sessionAlive()) {
    Serial.printf("FAIL ready sent=%lu t=%lu\n", sent, age());
    return;
  }
  const uint32_t finished = age();
  uint8_t reply[24];
  for (uint8_t& b : reply) b = receive(16, 30);
  const uint32_t crc = (uint32_t(reply[20]) << 24) | (uint32_t(reply[21]) << 16) |
                       (uint32_t(reply[22]) << 8) | reply[23];
  if (memcmp(reply, "C3R1", 4) || memcmp(reply + 4, request + 12, 4) || crc32(reply, 20) != crc) {
    Serial.printf("FAIL reply sent=%lu finished=%lu\n", sent, finished);
    return;
  }
  Serial.printf("C3 sent=%lu finished=%lu result=", sent, finished);
  for (uint8_t b : reply) Serial.printf("%02x", b);
  Serial.println();
  batchSucceeded = bigEndian(reply + 12) == 0;
}
}  // namespace
#endif

#ifdef DCT3_RESTORE
void runBatch(const char* args, esp_timer_handle_t cutoff) {
  unsigned idx = 0, n = 0;
  char extra;
  if (!validTokens(args, 2, 2) || sscanf(args, "%u %u %c", &idx, &n, &extra) != 2 ||
      idx >= sizeof(allowedDigests) / 32 || n < 16 + JOB_BYTES || n > sizeof(request) ||
      (n - 16) % JOB_BYTES) {
    Serial.println("ERR range");
    return;
  }
  if (gpio_get_level(CHARGER) || pins()) {
    Serial.println("ERR not_rest");
    return;
  }
  Serial.printf("SEND %u %u\n", idx, n);
  uint32_t t = millis();
  unsigned received = 0;
  while (received < n && millis() - t < 6500) {
    int waiting = Serial.available();
    if (waiting > 0) {
      unsigned left = n - received;
      received +=
          Serial.read(request + received, left < unsigned(waiting) ? left : unsigned(waiting));
    } else
      delay(1);
  }
  uint8_t digest[32];
  bool accept = received == n && !memcmp(request, "C3B1", 4) &&
                mbedtls_sha256(request, n, digest, 0) == 0 &&
                memcmp(digest, allowedDigests + idx * 32, 32) == 0;
  if (!accept || gpio_get_level(CHARGER) || pins()) {
    Serial.printf("ERR request received=%u\n", received);
    return;
  }
  clearTrace();
  clk(false);
  delay(2);
  if (esp_timer_start_once(cutoff, 26000000) != ESP_OK) {
    releaseBus();
    Serial.println("ERR timer");
    return;
  }
  t0 = micros();
  gpio_set_level(CHARGER, 1);
  handleBatch(n, writerImage, DCT3_LEGACY_JEDEC);
  gpio_pullup_dis(WHITE);
  gpio_set_level(CHARGER, 0);
  esp_timer_stop(cutoff);
  releaseBus();
  delay(75);
  Serial.printf("DONE gpio21=%d rest=%lu\n", gpio_get_level(CHARGER), pins());
}
#endif
#ifdef DCT3_FAMILY
#include "family_protocol.h"
#include "resident_protocol.h"
#endif
