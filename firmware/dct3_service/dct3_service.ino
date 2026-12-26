// DCT3 ROM programmer and reader. Classic ESP32, active-high relay IN2.
// USB 921600 8N1. GPIO25 and GPIO18 are open-drain for flashing.
// FBUS drives GPIO18, or GPIO19 only in the explicit 5510 music DSP mode.
#include <Arduino.h>
#include <driver/gpio.h>
#include <esp_timer.h>
#include <soc/gpio_struct.h>
#include "pup.h"

constexpr uint32_t MAX_MS = 10000;

static esp_timer_handle_t cutoff;
static bool pulsing = false;
static uint32_t started, duration;
#include "service_bus.h"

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
  } else if (!strncmp(line, "fbus ", 5)) {
    busCommand(line + 5, true);
  } else if (!strncmp(line, "mbus ", 5)) {
    busCommand(line + 5, false);
  } else if (busOpen) {
    Serial.println("ERR busy");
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
  serviceBusIdle();
#ifdef DCT3_FAMILY
  if (residentActive() && !esp_timer_is_active(cutoff)) abortResident(cutoff);
#endif
  if (pulsing && (millis() - started >= duration || !esp_timer_is_active(cutoff))) {
    stopPulse("timeout");
  }
  readCommand();
  delay(1);
}
