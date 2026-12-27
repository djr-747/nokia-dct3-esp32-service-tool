// Run the sketch's UART state machine against fake pins and a manual clock.
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <iostream>
#include <string>
#include <vector>

namespace {
constexpr int BLUE = 19, WHITE = 18, CHARGER = 21, FCLK = 25, RED = 27;
constexpr int INPUT = 1, SERIAL_8N1 = 2, SERIAL_8O1 = 3, ESP_OK = 0, cutoff = 0;
enum SerialClkSrc { UART_CLK_SRC_DEFAULT, UART_CLK_SRC_APB };
bool pulsing = false, resident = false;
bool residentActive() { return resident; }
int charger = 0, restored = 0;
uint32_t tick = 0;
uint32_t millis() { return tick; }
void delay(uint32_t ms) { tick += ms; }
bool timerActive = false;
bool esp_timer_is_active(int) { return timerActive; }
int esp_timer_start_once(int, int) { timerActive = true; return ESP_OK; }
int esp_timer_restart(int, int) { timerActive = true; return ESP_OK; }
void esp_timer_stop(int) { timerActive = false; }
void gpio_set_level(int pin, int value) { assert(pin == CHARGER); charger = value; }
int gpio_get_level(int pin) { assert(pin == CHARGER); return charger; }
struct {
  struct { int pad_driver = 0; } pin[32];
} GPIO;
bool whiteInput = false;
void pinMode(int pin, int mode) {
  assert(pin == WHITE && mode == INPUT);
  whiteInput = true;
}
void initBus() {
  ++restored;
  whiteInput = false;
  GPIO.pin[WHITE].pad_driver = 1;
}
struct HardwareSerial {
  explicit HardwareSerial(int) {}
  int baud = 0, format = 0, rx = 0, tx = 0;
  SerialClkSrc clockSource = UART_CLK_SRC_DEFAULT;
  bool inverted = false;
  std::vector<uint8_t> output;
  std::deque<uint8_t> input;
  void setRxBufferSize(unsigned n) { assert(n >= 512); }
  bool setClockSource(SerialClkSrc source) {
    assert(!baud);  // Arduino requires clock selection before begin().
    clockSource = source;
    return true;
  }
  void begin(int rate, int cfg, int r, int t, bool inv = false) {
    assert(!baud);
    baud = rate;
    format = cfg;
    rx = r;
    tx = t;
    inverted = inv;
  }
  explicit operator bool() const { return baud != 0; }
  void end() {
    baud = 0;
    clockSource = UART_CLK_SRC_DEFAULT;  // Test each open independently.
  }
  void write(const uint8_t* buf, size_t n) { output.assign(buf, buf + n); }
  void flush() {}
  bool available() const { return !input.empty(); }
  uint8_t read() {
    auto byte = input.front();
    input.pop_front();
    return byte;
  }
};
struct {
  std::string line;
  void print(const char* s) { line += s; }
  void println(const char* s = "") { line += s; line += '\n'; }
  template <class... Args> void printf(const char* format, Args... args) {
    char buf[100];
    std::snprintf(buf, sizeof buf, format, args...);
    line += buf;
  }
} Serial;

#define DCT3_FAMILY
#include "service_bus.h"

void check(const char* command, const char* reply, bool fb = true) {
  Serial.line.clear();
  busCommand(command, fb);
  assert(Serial.line == std::string(reply) + "\n");
}
}  // namespace

int main() {
  check("open 5510-dsp", "ERR mbus", false);
  check("open 5510-dsp inv", "ERR fbus");
  check("open charger 5510-dsp", "ERR fbus");
  resident = true;
  check("open 5510-dsp", "ERR busy");
  resident = false;
  assert(!busOpen && !charger);

  check("open 5510-dsp", "FBUS OPEN gpio21=0 5510-dsp");
  assert(fbus.clockSource == UART_CLK_SRC_APB);
  assert(fbus.rx == WHITE && fbus.tx == BLUE && whiteInput && !GPIO.pin[BLUE].pad_driver);
  assert(fbus.baud == 115200 && fbus.format == SERIAL_8N1 && !fbus.inverted && !charger);
  check("open", "ERR fbus");
  check("close", "ERR mbus", false);
  fbus.input = {0, 255, 10};
  check("xact 0013ff 4", "FBUS 00 ff 0a");
  assert(fbus.output == std::vector<uint8_t>({0, 19, 255}));
  const auto count = restored;
  check("close", "FBUS CLOSED gpio21=0");
  assert(!busOpen && !fbus && !whiteInput && restored == count + 1);

  check("open", "FBUS OPEN gpio21=0");
  assert(fbus.clockSource == UART_CLK_SRC_APB);
  assert(fbus.rx == BLUE && fbus.tx == WHITE && !fbus.inverted);
  delay(6000);
  serviceBusIdle();
  assert(busOpen);
  check("close", "FBUS CLOSED gpio21=0");
  check("open charger inv", "FBUS OPEN gpio21=1");
  assert(fbus.clockSource == UART_CLK_SRC_APB && fbus.inverted && charger);
  check("close", "FBUS CLOSED gpio21=0");
  check("open", "MBUS OPEN gpio21=0", false);
  assert(mbus.clockSource == UART_CLK_SRC_DEFAULT);
  assert(mbus.rx == RED && mbus.tx == FCLK && GPIO.pin[FCLK].pad_driver);
  assert(mbus.baud == 9600 && mbus.format == SERIAL_8O1);
  check("close", "MBUS CLOSED gpio21=0", false);

  for (bool fb : {true, false}) {
    check("open charger", fb ? "FBUS OPEN gpio21=1" : "MBUS OPEN gpio21=1", fb);
    serviceBusIdle();
    assert(busOpen && charger && timerActive);
    check("read 50", fb ? "FBUS" : "MBUS", fb);
    assert(charger && timerActive);
    timerActive = false;  // same as the hardware cutoff after host disconnect
    charger = 0;
    serviceBusIdle();
    assert(!busOpen && !fbus && !mbus && !charger && !timerActive);
  }

  tick = UINT32_MAX - 1000;
  check("open 5510-dsp", "FBUS OPEN gpio21=0 5510-dsp");
  delay(4900);
  check("read 4", "FBUS");
  delay(4999);
  serviceBusIdle();
  assert(busOpen);
  delay(1);
  serviceBusIdle();
  assert(!busOpen && !fbus && !charger && !whiteInput);
  std::cout << "PASS station FBUS / MBUS / 5510 DSP clocks, pins, close and idle release\n";
}
