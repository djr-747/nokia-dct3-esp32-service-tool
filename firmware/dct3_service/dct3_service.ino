// DCT3 ROM programmer and reader. Classic ESP32, active-high relay IN2.
// USB 921600 8N1. GPIO25 and GPIO18 are open-drain for flashing.
// FBUS service drives GPIO18 push-pull. GPIO19 and GPIO27 observe.
#include <Arduino.h>
#include <driver/gpio.h>
#include <esp_timer.h>
#include <soc/gpio_struct.h>
#include "pup.h"

constexpr uint32_t MAX_MS = 10000;

static esp_timer_handle_t cutoff;
static bool pulsing = false;
static uint32_t started, duration;
static HardwareSerial fbus(2);
static HardwareSerial mbus(1);
static bool busOpen = false, busCharger = false, busIsFbus = false;

static int hexNibble(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

static bool decodeHex(const char* text, uint8_t* out, size_t& count) {
  const size_t n = strlen(text);
  if (n % 2 || n / 2 > 256) return false;
  count = n / 2;
  for (size_t i = 0; i < count; ++i) {
    const int hi = hexNibble(text[2 * i]), lo = hexNibble(text[2 * i + 1]);
    if (hi < 0 || lo < 0) return false;
    out[i] = uint8_t((hi << 4) | lo);
  }
  return true;
}

#ifdef DCT3_STATION
static bool parseBt2Crc(const char* text, uint32_t& value) {
  if (strlen(text) != 8) return false;
  value = 0;
  for (unsigned i = 0; i < 8; ++i) {
    const int digit = hexNibble(text[i]);
    if (digit < 0) return false;
    value = (value << 4) | uint32_t(digit);
  }
  return true;
}
#endif

static void printBus(const char* prefix, const uint8_t* data, size_t n) {
  Serial.print(prefix);
  for (size_t i = 0; i < n; ++i) Serial.printf(" %02x", data[i]);
  Serial.println();
}

static void busClose(bool announce) {
  if (!busOpen) return;
  if (busCharger) {
    gpio_set_level(CHARGER, 0);
    esp_timer_stop(cutoff);
  }
  if (busIsFbus)
    fbus.end();
  else
    mbus.end();
  const bool wasFbus = busIsFbus;
  busOpen = false;
  busCharger = false;
  busIsFbus = false;
  initBus();
  if (announce) Serial.println(wasFbus ? "FBUS CLOSED gpio21=0" : "MBUS CLOSED gpio21=0");
}

static void busCommand(const char* input, bool isFbus) {
  const char* prefix = isFbus ? "FBUS" : "MBUS";
  const char* err = isFbus ? "ERR fbus" : "ERR mbus";
  char buf[640];
  if (strlen(input) >= sizeof buf) {
    Serial.println(err);
    return;
  }
  strcpy(buf, input);
  char* ctx = nullptr;
  char* args[4] = {};
  unsigned n = 0;
  for (char* t = strtok_r(buf, " ", &ctx); t && n < 4; t = strtok_r(nullptr, " ", &ctx))
    args[n++] = t;
  if (!n) {
    Serial.println(err);
    return;
  }
#ifdef DCT3_FAMILY
  if (residentActive()) {
    Serial.println("ERR busy");
    return;
  }
#endif
  if (!strcmp(args[0], "open")) {
    bool chargerArg = false, inv = false;
    if (n >= 2) {
      if (!strcmp(args[1], "charger")) chargerArg = true;
      else if (isFbus && !strcmp(args[1], "inv")) inv = true;
      else {
        Serial.println(err);
        return;
      }
    }
    if (n == 3) {
      if (isFbus && chargerArg && !strcmp(args[2], "inv")) inv = true;
      else {
        Serial.println(err);
        return;
      }
    }
    if (busOpen || pulsing || n > 3) {
      Serial.println(err);
      return;
    }
    initBus();
    if (isFbus) {
      fbus.begin(115200, SERIAL_8N1, BLUE, WHITE, inv);
      // initBus() leaves WHITE in open-drain mode for PUP. FBUS TX must
      // idle high push-pull so the phone sees a valid UART idle level.
      GPIO.pin[WHITE].pad_driver = 0;
    } else {
      // MBUS is single-wire, 9600 8O1, open-drain TX with the phone's pull-up.
      // Match the proven dct3dspbridge setup: RX on GPIO27, TX on GPIO25, the
      // UART TX pad open-drain, and a 2 KiB RX buffer for echo + reply bursts.
      mbus.setRxBufferSize(2048);
      mbus.begin(9600, SERIAL_8O1, RED, FCLK);
      GPIO.pin[FCLK].pad_driver = 1;
    }
    busOpen = true;
    busCharger = chargerArg;
    busIsFbus = isFbus;
    if (busCharger) {
      if (esp_timer_start_once(cutoff, 26000000) != ESP_OK) {
        busClose(false);
        Serial.println("ERR timer");
        return;
      }
      gpio_set_level(CHARGER, 1);
    }
    Serial.printf("%s OPEN gpio21=%d\n", prefix, gpio_get_level(CHARGER));
    return;
  }
  if (!strcmp(args[0], "close")) {
    if (!busOpen || n != 1) {
      Serial.println(err);
      return;
    }
    busClose(true);
    return;
  }
  if (!busOpen || (strcmp(args[0], "xact") && strcmp(args[0], "read"))) {
    Serial.println(err);
    return;
  }
  if (n > 3) {
    Serial.println(err);
    return;
  }
  if (busCharger && esp_timer_restart(cutoff, 26000000) != ESP_OK) {
    busClose(false);
    Serial.println("ERR timer");
    return;
  }
  HardwareSerial* bus = isFbus ? &fbus : &mbus;
  uint8_t tx[256], rx[512];
  size_t txLen = 0;
  uint32_t waitMs = 500;
  if (!strcmp(args[0], "xact")) {
    if (n < 2 || !decodeHex(args[1], tx, txLen)) {
      Serial.println(err);
      return;
    }
    if (n == 3) waitMs = strtoul(args[2], nullptr, 10);
    if (waitMs > 2000) {
      Serial.println(err);
      return;
    }
    bus->write(tx, txLen);
    bus->flush();
  } else {
    if (n < 2 || n > 2) {
      Serial.println(err);
      return;
    }
    waitMs = strtoul(args[1], nullptr, 10);
    if (waitMs > 2000) {
      Serial.println(err);
      return;
    }
  }
  size_t rxLen = 0;
  const uint32_t start = millis();
  while (millis() - start < waitMs && rxLen < sizeof rx) {
    while (bus->available() && rxLen < sizeof rx) rx[rxLen++] = uint8_t(bus->read());
    if (millis() - start >= waitMs) break;
    delay(1);
  }
  printBus(prefix, rx, rxLen);
}

// Runs on the ESP timer task even if USB output blocks or the host disappears.
static void switchOff(void*) {
  gpio_pullup_dis(WHITE);
  gpio_set_level(CHARGER, 0);
}

static void report(const char* event) {
  const uint32_t now = millis();
  const int level = gpio_get_level(CHARGER);
  Serial.printf("STATE %s ms=%lu gpio21=%d mbus=%d white=%d blue=%d\n", event, (unsigned long)now,
                level, gpio_get_level(RED), gpio_get_level(WHITE), gpio_get_level(BLUE));
}

static void stopPulse(const char* event) {
  switchOff(nullptr);
  if (pulsing) esp_timer_stop(cutoff);
  pulsing = false;
  report(event);
}

static void command(const char* line) {
  if (!strcmp(line, "off")) {
#ifdef DCT3_STATION
    useDefaultBt2();
#endif
    busClose(false);
#ifdef DCT3_FAMILY
    abortResident(cutoff);
    clearPlan();
#endif
    stopPulse("off");
  } else if (!strcmp(line, "status")) {
    report("status");
#ifdef DCT3_STATION
  } else if (!strcmp(line, "bt2 default")) {
    if (pulsing || busOpen || residentActive()) {
      Serial.println("ERR busy");
      return;
    }
    useDefaultBt2();
    Serial.println("BT2 DEFAULT 956");
  } else if (!strncmp(line, "bt2 load ", 9)) {
    uint32_t expectedCrc = 0;
    if (!parseBt2Crc(line + 9, expectedCrc)) {
      Serial.println("ERR bt2 command");
      return;
    }
    if (pulsing || busOpen || residentActive()) {
      Serial.println("ERR busy");
      return;
    }
    Serial.println("BT2 READY 956");
    uint8_t image[956];
    const size_t received = Serial.readBytes(image, sizeof(image));
    if (received != sizeof(image) || !selectBt2(image, received, expectedCrc)) {
      useDefaultBt2();
      Serial.println("ERR bt2 transfer");
      return;
    }
    Serial.println("BT2 LOADED 956");
#endif
  } else if (!strncmp(line, "pup ", 4)) {
    unsigned setup = 0, low = 0, high = 0, gap = 0;
    char extra = 0;
    // Payload timing is selected after the resident loader is entered. It
    // never changes BT2/loader upload, which stays at 13/6/3.
    const bool idle = !busOpen && !pulsing;
    if (idle && sscanf(line + 4, "timing %u %u %u %c", &setup, &low, &high, &extra) == 3 &&
        setup >= 1 && setup <= 40 && low >= 1 && low <= 40 && high >= 1 && high <= 40) {
      pupPaySetup = uint8_t(setup);
      pupPayLow = uint8_t(low);
      pupPayHigh = uint8_t(high);
      Serial.printf("PUP timing %u %u %u\n", setup, low, high);
    } else if (idle && sscanf(line + 4, "read %u %u %u %c", &low, &high, &gap, &extra) == 3 &&
               low >= 1 && low <= 24 && high >= 1 && high <= 24 && gap <= 40) {
      pupReadLow = uint8_t(low);
      pupReadHigh = uint8_t(high);
      pupReadGap = uint8_t(gap);
      Serial.printf("PUP read %u %u %u\n", low, high, gap);
    } else {
      Serial.println("ERR pup");
    }
  } else if (!strncmp(line, "fbus ", 5)) {
    busCommand(line + 5, true);
  } else if (!strncmp(line, "mbus ", 5)) {
    busCommand(line + 5, false);
#ifdef DCT3_FAMILY
  } else if (!strcmp(line, "caps")) {
    // Keep the versioned USB protocol token for existing hosts.
#ifdef DCT3_STATION
    Serial.println("CAPS DCT3/2 DR33 charger button chain DR34F RS01");
#else
    Serial.println("CAPS DCT3/2 DR33 charger button reader DR34F RS01");
#endif
  } else if (!strncmp(line, "v3 ", 3) && !pulsing) {
    runResident(line + 3, cutoff);
  } else if (residentActive() || !strncmp(line, "v3 ", 3)) {
    Serial.println("ERR busy");
  } else if (!strncmp(line, "v2 ", 3)) {
    if (pulsing)
      Serial.println("ERR busy");
    else
      runFamily(line + 3, cutoff);
#endif
  } else if (!strncmp(line, "read ", 5)) {
    if (pulsing)
      Serial.println("ERR busy");
    else
      runRead(line + 5, cutoff);
  } else if (!strcmp(line, "map")) {
    if (pulsing)
      Serial.println("ERR busy");
    else
      runRead(nullptr, cutoff);
#ifdef DCT3_RESTORE
  } else if (!strncmp(line, "restore ", 8)) {
    if (pulsing)
      Serial.println("ERR busy");
    else
      runBatch(line + 8, cutoff);
#endif
  } else if (!strncmp(line, "probe ", 6)) {
    if (pulsing)
      Serial.println("ERR busy");
    else
      runProbe(line + 6, cutoff);
  } else if (!strncmp(line, "pulse ", 6)) {
    const char* digits = line + 6;
    const size_t n = strlen(digits);
    if (!n || n > 5 || strspn(digits, "0123456789") != n) {
      Serial.println("ERR duration");
      return;
    }
    const uint32_t ms = strtoul(digits, nullptr, 10);
    if (ms < 100 || ms > MAX_MS) {
      Serial.println("ERR duration");
      return;
    }
    if (pulsing) {
      Serial.println("ERR busy");
      return;
    }
    duration = ms;
    started = millis();
    if (esp_timer_start_once(cutoff, uint64_t(ms) * 1000) != ESP_OK) {
      switchOff(nullptr);
      Serial.println("ERR timer");
      return;
    }
    pulsing = true;
    gpio_set_level(CHARGER, 1);
    if (!gpio_get_level(CHARGER)) {
      stopPulse("fault");
      return;
    }
    report("on");
  } else {
    Serial.println("ERR use: status | pulse 100..10000 | off | probe | map | read");
  }
}

static void readCommand() {
  static char buf[640];
  static size_t used = 0;
  static bool invalid = false;
  // Discard an entire malformed line so its tail cannot trigger the relay.
  for (int i = 0; i < 64 && Serial.available(); ++i) {
    const int c = Serial.read();
    if (c == '\r' || c == '\n') {
      buf[used] = 0;
      if (invalid)
        Serial.println("ERR line");
      else if (used)
        command(buf);
      used = 0;
      invalid = false;
    } else if (c < 32 || c > 126 || used == sizeof(buf) - 1) {
      invalid = true;
    } else {
      buf[used++] = char(c);
    }
  }
}

void setup() {
  // Preload low before enabling the output. Enable the input path for pad readback.
  ESP_ERROR_CHECK(gpio_set_level(CHARGER, 0));
  ESP_ERROR_CHECK(gpio_set_direction(CHARGER, GPIO_MODE_INPUT_OUTPUT));
  pinMode(22, INPUT);  // reserved battery relay, unused
  initBus();
  Serial.setTxBufferSize(16384);
  Serial.setRxBufferSize(32768);
  Serial.begin(921600);
  Serial.setTimeout(3000);
  esp_timer_create_args_t timer = {};
  timer.callback = switchOff;
  timer.name = "vchar_off";
  ESP_ERROR_CHECK(esp_timer_create(&timer, &cutoff));

#ifdef DCT3_STATION
  Serial.println("DCT3 station");
#elif defined(DCT3_FAMILY)
  Serial.println("DCT3 reader (read only)");
#elif defined(DCT3_RESTORE)
  Serial.println("DCT3 PUP DR32 bounded restore");
#else
  Serial.println("DCT3 PUP DR32 read only");
#endif
  report("boot");
}

void loop() {
#ifdef DCT3_FAMILY
  if (residentActive() && !esp_timer_is_active(cutoff)) abortResident(cutoff);
#endif
  if (pulsing && (millis() - started >= duration || !esp_timer_is_active(cutoff))) {
    stopPulse("timeout");
  }
  readCommand();
  delay(1);
}
