#pragma once
// Private to pup.cpp. Every v2 operation names its power source explicitly.
// No selected model or power choice leaks into a later legacy command.
namespace {
using dct3::Chip;
using dct3::Model;
struct FamilyRequest {
  const Model* model = nullptr;
  const Chip* chip = nullptr;
  bool button = false;
  uint32_t start = 0, count = 0, half = 10, gap = 20;
};

bool parseNum(const char* s, uint32_t* dest, bool hex = false) {
  if (!s || !*s || strlen(s) > (hex ? 8u : 6u) ||
      strspn(s, hex ? "0123456789abcdefABCDEF" : "0123456789") != strlen(s))
    return false;
  *dest = strtoul(s, nullptr, hex ? 16 : 10);
  return true;
}

bool parseProfile(const char* name, const char* mode, FamilyRequest& f) {
  if (!strcmp(mode, "button"))
    f.button = true;
  else if (strcmp(mode, "charger"))
    return false;
  for (const auto& m : dct3::models)
    if (m.config && !strcmp(name, m.name)) f.model = &m;
  return f.model != nullptr;
}
bool parseChip(const char* id, FamilyRequest& f) {
  uint32_t value;
  if (!parseNum(id, &value, true)) return false;
  f.chip = dct3::findChip(value);
  return f.chip && f.chip->size() == f.model->size();
}
// Tag = stage, percentage at start, percentage at end, page/job count.
// It cannot supply a port address, any executable bytes or a target address.
bool parseLcd(const char* input, const FamilyRequest& f, unsigned units, bool writer,
              uint32_t& tag) {
  if (!f.model || !f.chip || !lcdReaderFor(*f.model).data || strlen(input) != 8 ||
      !parseNum(input, &tag, true))
    return false;
  unsigned stage = tag >> 24, start = (tag >> 16) & 255, end = (tag >> 8) & 255;
  return (tag & 255) == units && start <= end && end <= 100 &&
         (writer ? (stage == 4 || stage == 5 || stage == 6)
                 : ((stage >= 1 && stage <= 4) || stage == 7));
}
bool waitRest() {
  if (!pins()) return true;
  Serial.println("WAIT off");
  uint32_t start = millis();
  while (millis() - start < 90000) {
    if (Serial.available()) return false;
    if (!pins()) {
      delay(100);
      if (!pins()) return true;
    }
    delay(5);
  }
  return false;
}
bool beginFamily(const FamilyRequest& f, esp_timer_handle_t cutoff) {
  if (gpio_get_level(CHARGER) || (f.button ? !waitRest() : pins() != 0)) {
    Serial.println("ERR not_rest");
    return false;
  }
  clearTrace();
  clk(false);
  delay(2);
  if (f.button) {
    // No charger pulse. The receiver is armed before the host is told
    // to press power. The 26 s transaction budget starts at TX activity.
    Serial.println("ARMED button");
    const uint32_t since = millis();
    while (!tx()) {
      if (millis() - since >= 60000 || Serial.available()) {
        releaseBus();
        Serial.println("ERR button_timeout_or_cancelled");
        return false;
      }
      delay(1);
    }
  }
  if (esp_timer_start_once(cutoff, 26000000) != ESP_OK) {
    releaseBus();
    Serial.println("ERR timer");
    return false;
  }
  manualStart = f.button;
  bootConfig = f.model->config;
  t0 = micros();
  if (!f.button) gpio_set_level(CHARGER, 1);
  return true;
}
bool endFamily(esp_timer_handle_t cutoff) {
  gpio_pullup_dis(WHITE);
  gpio_set_level(CHARGER, 0);
  esp_timer_stop(cutoff);
  releaseBus();
  delay(75);
  const bool idle = !manualStart || waitRest();
  manualStart = false;
  bootConfig = 0x65;
  const uint32_t p = pins();
  const int v = gpio_get_level(CHARGER);
  Serial.printf("DONE gpio21=%d rest=%lu\n", v, p);
  return idle && !v && !p;
}

#ifdef DCT3_STATION
struct Approval {
  FamilyRequest f;
  uint8_t next[32] = {};
  uint32_t count = 0, index = 0, limit = 0, updated = 0;
} bound;

bool bindPacket(char** args, const FamilyRequest* live = nullptr) {
  // bind model mode chip program|eeprom count root
  FamilyRequest& f = bound.f;
  if (!parseProfile(args[1], args[2], f) || !parseChip(args[3], f) || f.model->vpp() ||
      f.model->dualBankRisk ||
      (!live && f.model->invertedA21()) ||
      !(live ? residentWriterFor(*f.model, f.chip->id).index : writerFor(f.chip->id)) ||
      (live ? (live->model != f.model || live->chip != f.chip || live->button != f.button)
            : gpio_get_level(CHARGER)))
    return false;
  if (!strcmp(args[4], "program"))
    bound.limit = f.model->preserve();
  else if (!strcmp(args[4], "eeprom") && f.model->settings)
    bound.limit = f.chip->end();
  else
    return false;
  if (!parseNum(args[5], &bound.count) || !bound.count || bound.count > 512 ||
      strlen(args[6]) != 64 || strspn(args[6], "0123456789abcdefABCDEF") != 64)
    return false;
  for (int i = 0; i < 32; ++i) {
    char byte[3] = {args[6][i * 2], args[6][i * 2 + 1], 0};
    bound.next[i] = strtoul(byte, nullptr, 16);
  }
  bound.updated = millis();
  return true;
}
bool packetAllowed(uint32_t size) {
  const Chip& chip = *bound.f.chip;
  const auto map = bound.f.model->flashMap();
  uint8_t hash[32];
  if (mbedtls_sha256(request, size + 32, hash, 0) != 0 || memcmp(hash, bound.next, 32) ||
      memcmp(request, "C3B1", 4) || bigEndian(request + 8) != size - 16 ||
      bigEndian(request + 4) != (size - 16) / JOB_BYTES)
    return false;
  if (bound.index + 1 == bound.count) {
    for (int i = 0; i < 32; i++)
      if (request[size + i]) return false;
  }
  for (uint32_t i = 16; i < size; i += JOB_BYTES) {
    auto j = request + i;
    const uint32_t op = bigEndian(j + 4), a = bigEndian(j + 8), n = bigEndian(j + 12);
    if (memcmp(j, "C3J1", 4) || op < 1 || op > 4 || a < dct3::Base || a >= chip.end() ||
        n > chip.end() - a)
      return false;
    if (op != 3 && (a >= bound.limit || n > bound.limit - a)) return false;
    if ((op == 1 || op == 4) ? (a != chip.sectorStart(a, map) || n != chip.sectorSize(a, map))
                             : (a % dct3::Page || n != dct3::Page))
      return false;
  }
  return true;
}
bool receiveJob(char** args, bool display, bool live, uint32_t& n, uint32_t& lcd) {
  uint32_t i;
  if (!bound.count || millis() - bound.updated > 240000 || !parseNum(args[1], &i) ||
      !parseNum(args[2], &n) || i != bound.index || i >= bound.count || n < 16 + JOB_BYTES ||
      n > sizeof(request) - 32 || (n - 16) % JOB_BYTES || (!live && gpio_get_level(CHARGER)) ||
      (display && !parseLcd(args[3], bound.f, (n - 16) / JOB_BYTES, true, lcd))) {
    Serial.println("ERR approval");
    return false;
  }
  Serial.printf("SEND %lu %lu\n", i, n + 32);
  const uint32_t start = millis();
  uint32_t pos = 0;
  while (pos < n + 32 && millis() - start < 7000) {
    int avail = Serial.available();
    if (avail > 0) {
      size_t left = n + 32 - pos;
      pos += Serial.read(request + pos, left < unsigned(avail) ? left : unsigned(avail));
    } else
      delay(1);
  }
  if (pos != n + 32 || !packetAllowed(n)) {
    Serial.println("ERR packet");
    return false;
  }
  return true;
}
bool advanceJob(uint32_t n) {
  memcpy(bound.next, request + n, 32);
  ++bound.index;
  bound.updated = millis();
  return bound.index < bound.count;
}
bool stationJob(char** args, esp_timer_handle_t cutoff, bool display) {
  uint32_t n, lcd = 0;
  if (!receiveJob(args, display, false, n, lcd)) return false;
  const auto* writer =
      lcd ? lcdWriterFor(*bound.f.model, bound.f.chip->id) : writerFor(bound.f.chip->id);
  if (!writer) {
    Serial.println("ERR algorithm");
    return false;
  }
  if (!beginFamily(bound.f, cutoff)) return false;
  handleBatch(n, writer, bound.f.chip->id, lcd);
  if (!endFamily(cutoff) || !batchSucceeded) return false;
  return advanceJob(n);
}
#endif
}  // namespace

void clearPlan() {
#ifdef DCT3_STATION
  bound = Approval{};
#endif
}
void runFamily(const char* input, esp_timer_handle_t cutoff) {
  char buf[144] = {};
  if (strlen(input) >= sizeof(buf)) {
    Serial.println("ERR line");
    return;
  }
  strcpy(buf, input);
  char* args[10];
  unsigned n = 0;
  char* ctx = nullptr;
  for (char* t = strtok_r(buf, " ", &ctx); t; t = strtok_r(nullptr, " ", &ctx)) {
    if (n == 10) {
      Serial.println("ERR fields");
      return;
    }
    args[n++] = t;
  }
#ifdef DCT3_STATION
  if (n && !strcmp(args[0], "bind")) {
    clearPlan();
    if (n == 7 && bindPacket(args))
      Serial.println("BOUND");
    else {
      clearPlan();
      Serial.println("ERR bind");
    }
    return;
  }
  if ((n == 3 || n == 4) && !strcmp(args[0], "job")) {
    if (!stationJob(args, cutoff, n == 4)) clearPlan();
    return;
  }
#endif
  FamilyRequest f;
  if (n < 3 || !parseProfile(args[1], args[2], f)) {
    Serial.println("ERR profile");
    return;
  }
  uint32_t lcd = 0;
  if ((n == 8 || n == 9) && !strcmp(args[0], "read")) {
    if (!parseChip(args[3], f) || !parseNum(args[4], &f.start, true) ||
        !parseNum(args[5], &f.count) || !parseNum(args[6], &f.half) || !parseNum(args[7], &f.gap) ||
        f.start < dct3::Base || f.start >= f.model->end() || f.start % PAGE || !f.count ||
        f.count > 32 || f.count > (f.model->end() - f.start) / PAGE || f.half < 8 || f.half > 20 ||
        f.gap > 80 || (n == 9 && !parseLcd(args[8], f, f.count, false, lcd)) ||
        uint64_t(f.count) * 4104 * (16 * (f.half + 1) + f.gap) +
                (lcd ? 100000 + 20000 * f.count : 0) >
            21500000) {
      Serial.println("ERR range");
      return;
    }
  } else if (n != 3 || strcmp(args[0], "id")) {
    Serial.println("ERR command");
    return;
  }
  auto readerCode = f.model->mib == 1 ? reader1 : f.model->mib == 2 ? reader2 : reader4;
  const auto image = lcd ? lcdReaderFor(*f.model) : dct3::RamImage{readerCode, sizeof(reader1)};
  if (!beginFamily(f, cutoff)) return;
  readPages(f.start, f.count, f.half, f.gap, f.chip ? f.chip->id : 0, image.data, image.size, lcd);
  if (!endFamily(cutoff)) clearPlan();
}
