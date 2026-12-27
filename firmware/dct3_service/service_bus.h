#pragma once
// The USB command parser owns these UARTs until close or off. In particular,
// the 5510 music board reverses the FBUS pin directions, not the logic levels.
static HardwareSerial fbus(2);
static HardwareSerial mbus(1);
static bool busOpen = false, busCharger = false, busIsFbus = false;

static bool musicDsp = false;
static uint32_t lastBusPoll;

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
  musicDsp = false;
  busCharger = false;
  busIsFbus = false;
  initBus();
  if (announce) Serial.println(wasFbus ? "FBUS CLOSED gpio21=0" : "MBUS CLOSED gpio21=0");
}

// A passthrough client polls continuously, even with no data. Release the
// normally input-only BLUE line if the host disappears without sending close.
static void serviceBusIdle() {
  // A host that lost the reset reply can leave power to the existing cutoff.
  // Once it fires, release the UART too so a fresh session can open safely.
  if (busCharger && !esp_timer_is_active(cutoff)) busClose(false);
  if (musicDsp && millis() - lastBusPoll >= 5000) busClose(false);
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
    const bool swap = isFbus && n == 2 && !strcmp(args[1], "5510-dsp");
    if (n >= 2 && !swap) {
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
      const auto rx = swap ? WHITE : BLUE;
      const auto tx = swap ? BLUE : WHITE;
      // Release the PUP open-drain driver before assigning WHITE as RX.
      if (swap) pinMode(WHITE, INPUT);
      fbus.setRxBufferSize(2048);
      // retrohack.eu traced 5510 reads of 0x90 as 0x10 to UART timing.
      // Override Arduino-ESP32 3.3.8's 1 MHz REF_TICK before opening FBUS.
      fbus.setClockSource(UART_CLK_SRC_APB);
      fbus.begin(115200, SERIAL_8N1, rx, tx, inv);
      GPIO.pin[tx].pad_driver = 0;
    } else {
      // MBUS is single-wire, 9600 8O1, open-drain TX with the phone's pull-up.
      // Match the proven dct3dspbridge setup: RX on GPIO27, TX on GPIO25, the
      // UART TX pad open-drain, and a 2 KiB RX buffer for echo + reply bursts.
      mbus.setRxBufferSize(2048);
      mbus.begin(9600, SERIAL_8O1, RED, FCLK);
      GPIO.pin[FCLK].pad_driver = 1;
    }
    if (!(isFbus ? fbus : mbus)) {
      initBus();
      Serial.println(err);
      return;
    }
    musicDsp = swap;
    lastBusPoll = millis();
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
    Serial.printf("%s OPEN gpio21=%d%s\n", prefix, gpio_get_level(CHARGER),
                  swap ? " 5510-dsp" : "");
    return;
  }
  if (!busOpen || busIsFbus != isFbus) {
    Serial.println(err);
    return;
  }
  if (!strcmp(args[0], "close")) {
    if (n != 1) {
      Serial.println(err);
      return;
    }
    busClose(true);
    return;
  }
  if (strcmp(args[0], "xact") && strcmp(args[0], "read")) {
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
    if (n != 2) {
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
  lastBusPoll = millis();
  printBus(prefix, rx, rxLen);
}
