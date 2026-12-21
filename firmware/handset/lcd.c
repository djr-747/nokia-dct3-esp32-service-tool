/* DCT3 MAD2 GENSIO. No OS, flash font, timers or interrupts.
 * Each RAM algorithm has one fixed model of glass and one wiring scheme.
 * The panel is an output, never a prerequisite for completing a NOR job.
 * Port references: Nok-MADos hw/{genio,lcd,led}.c, include/hw/ioports.h
 * and apps/main.c. NSM-3 RM7L sheets A-4/A-8 show one KBLIGHTS net.
 */
#include <stdint.h>
#include "progress.h"

#define PORT(x) (*(volatile uint8_t*)(0x20000u + (x)))
enum {
  CLOCK = 0x0d,
#if defined(PANEL_Legacy)
  CFG = 0x28,
  DATA = 0x2b,
  READY = 0x29,
  COMMAND = 0x2c,
  ENABLE = 0x24,
  GENSIO = 0x25,
#else
  CFG = 0x2d,
  DATA = 0x2e,
  READY = 0x6d,
  COMMAND = 0x6e,
  ENABLE = 0x20,
#if defined(PANEL_Split) || defined(PANEL_Wide) || defined(PANEL_Mirror96) || \
    defined(PANEL_Navi)
  // Stock 3310/3330/5510/3350/3410/2100/3610/7110 boot writes 0x25 to the
  // GENSIO config port for display traffic. 0x21 stalls the 3310 panel.
  GENSIO = 0x25,
#else
  GENSIO = 0x21,
#endif
#endif
  GENIO = 0x20,
  GENIO_DIR = 0x24,
  LIGHTS_DIR_B = 0xb3,
  DISPLAY_CLOCKS = 0x0c,
#if defined(PANEL_Legacy)
  RESET = GENIO,
  RESET_DIR = GENIO_DIR,
  RESET_BIT = 0x20,
  LIGHTS = GENIO,
  LED_BIT = 0x40,
#elif defined(PANEL_Rom4) || defined(PANEL_Navi)
  // NSE-8 pin MCUGenIO2 and NSE-5 pin MCUGenIO3. These two boards
  // use COBBA PData, not a CTRL3 output, for illumination.
  RESET = GENIO,
  RESET_DIR = GENIO_DIR,
#if defined(PANEL_Rom4)
  RESET_BIT = 0x04,
#else
  RESET_BIT = 0x08,
#endif
#else
#if defined(PANEL_Business) || defined(PANEL_Gen84)
  RESET = GENIO,
  RESET_DIR = GENIO_DIR,
  RESET_BIT = 0x08,
#else
  RESET = 0x32,
  RESET_DIR = 0x72,
  RESET_BIT = 0x20,
#endif
#if defined(PANEL_Business)
  LIGHTS = 0x33,
  LED_BIT = 0x20,
#else
  LIGHTS = 0x33,
  LED_BIT = 0x02,
#endif
#endif
#if defined(PANEL_Wide) || defined(PANEL_Mirror96) || defined(PANEL_Navi)
  WIDTH = 96,
  BANKS = 9,
#elif defined(PANEL_Business)
  WIDTH = 96,
  BANKS = 8,
#else
  WIDTH = 84,
  BANKS = 6,
#endif
  LEFT = (WIDTH - 84) / 2,
  TOP = (BANKS - 6) / 2
};

// Switch only the UIF pins wired to FLASHVPP on this board. Preserve
// other outputs, including the keypad lights. The two direction latches
// select the output path independently of the value in the data latch.
uint32_t panel_flash_vpp(unsigned enabled) {
  // D3FP models a single CTRL3 bit 0 programming gate on all its panels.
#if defined(PANEL_Business) && !defined(DCT3_D3FP)
  const uint8_t port = 0x32;
  const uint8_t mask = 0x21;
  // NPE-3 v5.56 configures CTRL2 A before the first NOR access. BT2
  // bypasses that setup. Changing just CTRL2 B left F2 bit 5 low.
  PORT(0x72) |= mask;
  PORT(0xb2) &= (uint8_t)~mask;
#else
  const uint8_t port = 0x33;
  const uint8_t mask = 0x01;
  PORT(0xb3) &= (uint8_t)~mask;
#endif
  uint8_t value = PORT(port);
  PORT(port) = enabled ? (uint8_t)(value | mask) : (uint8_t)(value & (uint8_t)~mask);
  return ((uint32_t)PORT(port) << 16) | ((uint32_t)PORT(port | 0xc0) << 8) |
         PORT(port | 0x80);
}

#if !defined(PANEL_Classic) && !defined(PANEL_Legacy) && !defined(PANEL_Split) &&    \
    !defined(PANEL_Gen84) && !defined(PANEL_Mirror84) && !defined(PANEL_Mirror96) && \
    !defined(PANEL_Wide) && !defined(PANEL_Business) && !defined(PANEL_Rom4) &&      \
    !defined(PANEL_Navi)
#error Select a known panel
#endif
// The header lives in private SRAM. Clearing its stage on a timeout
// disables all further panel access for this upload, even if the bus
// later shows a spurious ready bit. The next upload starts afresh.
extern volatile uint8_t lcd_info[4];
#ifdef DCT3_RESIDENT
// 0 = cold, 1 = live, 2 = panel timeout, 3 = startup lights on.
// Keep the glass running after the initial page, with both lamps off.
extern volatile uint32_t lcd_state;
static void release_lights(void) {
#if !defined(PANEL_Rom4) && !defined(PANEL_Navi)
  PORT(LIGHTS) &= ~LED_BIT;
#if defined(PANEL_Wide) || defined(PANEL_Split)
  PORT(GENIO) &= ~8;
#endif
#endif
}
void lcd_finish(void) {
  if (lcd_state == 3) {
    release_lights();
    lcd_state = 1;
  }
}
#endif

/* Four columns, least significant pixel first. Digits, capitals, %, blank. */
static const uint8_t glyph[][4] = {
    {62, 65, 65, 62}, {0, 66, 127, 64},  {98, 81, 73, 70},   {34, 65, 73, 54},  {24, 20, 18, 127},
    {39, 69, 69, 57}, {62, 73, 73, 50},  {1, 113, 13, 3},    {54, 73, 73, 54},  {38, 73, 73, 62},
    {126, 9, 9, 126}, {127, 73, 73, 54}, {62, 65, 65, 34},   {127, 65, 65, 62}, {127, 73, 73, 65},
    {127, 9, 9, 1},   {62, 65, 73, 58},  {127, 8, 8, 127},   {0, 65, 127, 65},  {32, 64, 64, 63},
    {127, 8, 20, 99}, {127, 64, 64, 64}, {127, 6, 6, 127},   {127, 6, 24, 127}, {62, 65, 65, 62},
    {127, 9, 9, 6},   {62, 65, 33, 94},  {127, 9, 25, 102},  {38, 73, 73, 50},  {1, 127, 1, 1},
    {63, 64, 64, 63}, {31, 96, 96, 31},  {127, 48, 48, 127}, {99, 28, 28, 99},  {7, 120, 8, 7},
    {97, 81, 73, 67}, {99, 24, 6, 99},   {0, 0, 0, 0}};

static void label(uint8_t* p, const char* text) {
  while (*text) {
    unsigned c = *text++;
    unsigned ix = c >= 'A' ? c - 'A' + 10 : c >= '0' ? c - '0' : c == '%' ? 36 : 37;
    for (unsigned i = 0; i < 4; ++i) p[i] = glyph[ix][i];
    p += 6;
  }
}

/* No unbounded waits on a disconnected panel. Use one timeout budget
 * for the whole frame so an intermittent failure also has a bound. */
static int lcd_timeout(void) {
  lcd_info[0] = LCD_NONE;
#ifdef DCT3_RESIDENT
  release_lights();
  lcd_state = 2;
#endif
  return 0;
}
static int send_bytes(unsigned port, const uint8_t* p, unsigned n, int start) {
  unsigned budget = 0x8000;
  // Wait for the previous GENSIO transaction to finish before changing the
  // clock/select field. The stock driver waits for TR-ready (status bit 1)
  // before setting CFG; changing it while a transfer is still in progress
  // corrupts the following CCONT/LCD transaction on faster BusC setups.
#if !defined(PANEL_Split)
  (void)start;
  while (!(PORT(READY) & 2))
    if (!--budget) return lcd_timeout();
  PORT(CFG) = GENSIO;
#else
  // The NHM-5/NHM-6/NPM-5 display path starts one GENSIO write transaction
  // and sends its command and pixel bytes without restarting CFG.
  if (start) PORT(CFG) = GENSIO;
#endif
  do {
    while (!(PORT(READY) & 1))
      if (!--budget) return lcd_timeout();
    PORT(port) = *p++;
  } while (--n);
  return 1;
}

static void settle(void) {
  /* ARM7TDMI running from SRAM. No PUP clocks while resetting the glass. */
  unsigned ticks = 33000;
  __asm__ volatile("1: sub %0, #1\n bne 1b" : "+l"(ticks) : : "cc");
}

#if defined(PANEL_Split)
static void split_preinit(void) {
  // Stock NHM-5/NHM-6/NPM-5 boot writes this CTRL I/O + GENSIO state before
  // using CCONT/LCD. BT2/PUP skips the flash header and power init, so put
  // those static directions and GENSIO configuration latches in place first.
  PORT(0x70) = 0x00;
  PORT(0x71) = 0x02;
  PORT(0x72) = 0xa0;
  // The caller owns the NOR address mux. Setting bit 3 here mirrors the
  // lower 2 MiB into the upper bank while the LCD is active.
  PORT(0x73) = 0x63 | (PORT(0x73) & 0x0c);
  PORT(0xb0) = 0xff;
  PORT(0xb1) = 0xfd;
  PORT(0xb2) = 0x5f;
  PORT(0xb3) = 0x00;
  PORT(0xaf) = 0x60;
  PORT(0x6f) = 0x04;
  PORT(0xef) = 0x00;
  PORT(0xad) = 0xcf;
  PORT(0xed) = 0x20;
  PORT(0xae) = 0x20;
  PORT(0xee) = 0x80;
}
#endif

void lcd_show(unsigned completed, unsigned stage) {
  static const char titles[][9] = {"",      "READ",  "BACKUP A", "BACKUP B", "CHECK",
                                   "ERASE", "WRITE", "VERIFY",   "ERROR"};
  uint8_t frame[BANKS * WIDTH];
  uint8_t* screen = frame + TOP * WIDTH + LEFT;
  const unsigned start = lcd_info[1], finish = lcd_info[2], units = lcd_info[3];
  if (!stage) stage = lcd_info[0];
  if (!lcd_info[0] || stage > LCD_ERROR || !units || completed > units || start > finish ||
      finish > 100)
    return;
#ifdef DCT3_RESIDENT
  const int startup = !lcd_state;
  if (lcd_state == 2) return;
  if (!lcd_state && stage != LCD_ERROR) {
    lcd_state = 2;
#else
  if (!completed && stage != LCD_ERROR) {
#endif
#if defined(PANEL_Split)
    split_preinit();
#endif
    // Measured after BT2 on NSM-3 A1: CTSI 0xa1, direction 0x00.
    // The GENSIO ready flag alone does not mean its clock is running.
    PORT(CLOCK) |= DISPLAY_CLOCKS;
    PORT(RESET_DIR) |= RESET_BIT;
    // BT2 leaves CTRL3 direction A/B at 2B/7E. With B1 still set the
    // output latch changes but readback at F3 stays low. Select 2B/7C
    // for KBLIGHTS alone. Keep the address mux and VPP bits untouched.
#if defined(PANEL_Legacy)
    PORT(GENIO_DIR) |= LED_BIT;
#elif !defined(PANEL_Rom4) && !defined(PANEL_Navi)
    PORT(LIGHTS_DIR_B) &= ~LED_BIT;
#if defined(PANEL_Wide) || defined(PANEL_Split)
    PORT(GENIO_DIR) |= 8;
#endif
#endif
#if !defined(PANEL_Split)
    unsigned budget = 4096;
    while (!(PORT(READY) & 2))
      if (!--budget) {
        lcd_info[0] = LCD_NONE;
        return;
      }
#endif
    PORT(CFG) = ENABLE | 5;
    PORT(RESET) &= ~RESET_BIT;
    settle();
    PORT(RESET) |= RESET_BIT;
    settle();
    // Init sequences measured at GENSIO in unmodified stock firmware.
#if defined(PANEL_Navi)
    static const uint8_t init[] = {0xa6, 0xa4, 0xa3, 0xa1, 0xc0, 0x22, 0x81, 0x35,
                                   0x2f, 0xe3, 0x40, 0xb0, 0x10, 0x00, 0xaf};
#elif defined(PANEL_Wide) || defined(PANEL_Mirror96)
    static const uint8_t init[] = {0x21, 5, 0x15, 0x93, 0x0a, 0x20, 0x0c, 0x11, 0x13};
#elif defined(PANEL_Business)
  static const uint8_t init[] = {0x21, 7, 0x14, 0x8a, 0x0a, 0x20, 0x0c, 0x11};
#elif defined(PANEL_Mirror84)
  static const uint8_t init[] = {0x21, 5, 0x14, 0xaf, 0x20, 0x0c};
#elif defined(PANEL_Legacy)
  static const uint8_t init[] = {0x21, 5, 0x14, 0xc1, 0x20, 0x0c};
#elif defined(PANEL_Split) || defined(PANEL_Rom4)
  static const uint8_t init[] = {0x21, 5, 0x14, 0xbf, 0x20, 0x0c};
#else
  static const uint8_t init[] = {0x21, 0xc4, 0x05, 0x14, 0x20, 0x0c};
#endif
    if (!send_bytes(COMMAND, init, sizeof init, 1)) return;
#ifdef DCT3_RESIDENT
    lcd_state = 1;
#endif
  }
  unsigned pct = start;
  for (unsigned more = (finish - start) * completed; more >= units; more -= units) ++pct;
  for (unsigned i = 0; i < sizeof frame; ++i) frame[i] = 0;
  label(screen + 13, "DCT3 FLASH");
  for (unsigned i = 0; i < 84; ++i) screen[i] ^= 255;
  label(screen + 2 * WIDTH + 2, titles[stage]);
  unsigned tens = 0, ones = pct;
  while (ones >= 10) {
    ++tens;
    ones -= 10;
  }
  char percent[] = {pct == 100 ? '1' : ' ',
                    pct == 100 ? '0'
                    : tens     ? '0' + tens
                               : ' ',
                    '0' + ones, '%', 0};
  label(screen + 2 * WIDTH + 60, percent);
  uint8_t* bar = screen + 3 * WIDTH;
  bar[0] = bar[83] = 255;
  for (unsigned x = 0; x < 80; ++x) bar[x + 2] = x * 100 < pct * 80 ? 0xbd : 0x81;
  bar[1] = bar[82] = 0x81;
  label(screen + 5 * WIDTH + 4, "KEEP POWER ON");
#if defined(PANEL_Mirror84) || defined(PANEL_Mirror96)
  for (unsigned y = 0; y < BANKS; ++y) {
    uint8_t* p = frame + y * WIDTH;
    for (unsigned x = 0; x < WIDTH / 2; ++x) {
      uint8_t temp = p[x];
      p[x] = p[WIDTH - x - 1];
      p[WIDTH - x - 1] = temp;
    }
  }
#endif
#if defined(PANEL_Navi) || defined(PANEL_Wide) || defined(PANEL_Mirror96) || defined(PANEL_Business)
  // Explicit row addresses avoid depending on the hidden columns in
  // 102-column DDRAM. Navi's visible window starts at column 18.
  int shown = 1;
  for (unsigned y = 0; shown && y < BANKS; ++y) {
#if defined(PANEL_Navi)
    uint8_t row[] = {0xb0 | y, 0x11, 0x02};
#else
    uint8_t row[] = {0x40 | y, 0x80};
#endif
    shown = send_bytes(COMMAND, row, sizeof row, 1) &&
            send_bytes(DATA, frame + WIDTH * y, WIDTH, 0);
  }
#else
  static const uint8_t home[] = {0x40, 0x80};
  int shown =
      send_bytes(COMMAND, home, 2, 1) && send_bytes(DATA, frame, sizeof frame, 0);
#endif
#ifdef DCT3_RESIDENT
  if (!shown || stage == LCD_ERROR)
    lcd_finish();
  else if (startup) {
#if !defined(PANEL_Rom4) && !defined(PANEL_Navi)
    lcd_state = 3;
    PORT(LIGHTS) |= LED_BIT;
#if defined(PANEL_Wide) || defined(PANEL_Split)
    PORT(GENIO) |= 8;
#endif
#endif
  }
#elif defined(PANEL_Rom4) || defined(PANEL_Navi)
  (void)shown;
#else
// Preserve VPP and the serial EEPROM lines. A timeout after the first
// frame must release both lights, including separate GENIO illumination.
if (!shown || completed == units || stage == LCD_ERROR)
  PORT(LIGHTS) &= ~LED_BIT;
else if (!completed)
  PORT(LIGHTS) |= LED_BIT;
#if defined(PANEL_Wide) || defined(PANEL_Split)
if (!shown || completed == units || stage == LCD_ERROR)
  PORT(GENIO) &= ~8;
else if (!completed)
  PORT(GENIO) |= 8;
#endif
#endif
}
