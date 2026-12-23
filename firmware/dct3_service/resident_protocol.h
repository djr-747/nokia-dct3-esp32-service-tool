// RS01 keeps the same handset and the same SRAM program throughout a
// complete host operation. A failed command tears down the session. Only a
// new, explicit open can energise the relay or wait for a power button.
#pragma once
#include "../handset/xfer_codec.h"
#include "../handset/serial_eeprom.h"
#include "../handset/board_option.h"
namespace {
constexpr uint32_t RS_MAGIC = 0x52533031, RS_READ = 0x52454144, RS_COBBA = 0x434f4242,
                   RS_STOP = 0x53544f50, RS_POWER = 0x504f5745, RS_SETUP = 0x53555450,
                   RS_READX = 0x52445831, RS_BATCHX = 0x43334258;
struct Resident {
  FamilyRequest f;
  uint32_t started = 0, sequence = 0;
  bool writing = false, eeprom = false, api = false;
  uint32_t eeNext = 0, eePass = 0;
} live;
bool powerDropping = false;
// Upload finishes before NOR compression or I²C service starts.
union ServiceBuffer {
  uint8_t frame[DCT3_XFER_HEADER + DCT3_XFER_MAX_RAW];
#ifdef DCT3_STATION
  uint8_t writer[dct3::PackedWriter::Limit];
  uint8_t serial[32768];
#endif
} serviceBuffer;
auto& xferFrame = serviceBuffer.frame;
uint8_t xferPage[DCT3_XFER_PAGE];
#ifdef DCT3_STATION
uint16_t xferHash[DCT3_XFER_HASH];
#endif
bool xferReady = false;

uint32_t receiveLoaded32(bool bootstrap = false) {
  // The 6210 needs time to leave send_buffer and enter it again between
  // reply words. Clocking early can shift the entire next word by one bit.
  // Leave the continuous page data stream at its negotiated byte rate.
  if (live.f.model->board.link == dct3::LinkPreset::Slow) delayMicroseconds(100);
  if (bootstrap) return receive32(16, 30);
  uint32_t v = 0;
  for (int i = 0; i < 4; ++i) v = (v << 8) | receiveLoaded(pupReadLow, pupReadHigh, pupReadGap);
  return v;
}

bool running(esp_timer_handle_t timer) {
  return live.f.model && millis() - live.started < 7200000 && esp_timer_is_active(timer) &&
         (gpio_get_level(CHARGER) == !live.f.button || powerDropping);
}

// Re-arm only while the previous independent timer is still running. The
// callback can drop VCHAR even if the USB host or the Arduino task stalls.
bool renew(esp_timer_handle_t timer) {
  if (!running(timer) || esp_timer_restart(timer, 26000000) != ESP_OK) return false;
  t0 = micros();
  return running(timer);
}

void putWord(uint8_t* p, uint32_t v) {
  for (int i = 3; i >= 0; --i) {
    p[i] = uint8_t(v);
    v >>= 8;
  }
}

// Exchange one checksummed command with the waiting ARM. A checked C3
// packet follows the header only if the station has accepted the hash
// chain. Unknown and damaged headers are never interpreted as NOR jobs.
bool issue(esp_timer_handle_t timer, uint32_t op, uint32_t value, uint32_t tag,
           const uint8_t* payload = nullptr, unsigned waitMs = 0) {
  if (!running(timer) || live.sequence >= 32768) return false;
  uint8_t header[24];
  putWord(header, RS_MAGIC);
  putWord(header + 4, ++live.sequence);
  putWord(header + 8, op);
  putWord(header + 12, value);
  putWord(header + 16, tag);
  uint32_t check = crc32(header, 20);
  putWord(header + 20, check);
  dat(false);
  gpio_pullup_en(WHITE);
  delayMicroseconds(60);
  errors = firstError = firstLow = bitsSent = 0;
  // Resident commands are short; use wider setup and hold phases than the
  // fixed-rate BT2 entry transfer so a single sampled wire glitch is less
  // likely to reject an entire read segment.
  const bool slow = live.f.model->board.link == dct3::LinkPreset::Slow;
  for (auto b : header) {
    if (slow)
      writeByte(b, 32, 12, 14);
    else
      writeByte(b, 16, 8, 6);
  }
  if (payload && !errors) {
    // Enter the byte receive loop before clocking the batch into SRAM.
    delay(2);
    const uint32_t bytes = (op == EE_WRITE) ? EE_CHUNK : value;
    for (uint32_t i = 0; i < bytes; ++i) {
      writePayloadByte(payload[i], pupPaySetup, pupPayLow, pupPayHigh);
      if (errors || ((i & 255u) == 255u && !running(timer))) break;
      if ((i & 2047u) == 2047u) delay(1);
    }
  }
  dat(false);
  gpio_pullup_dis(WHITE);
  if (errors || !running(timer)) {
    Serial.printf(
        "FAIL rs_send seq=%lu op=%08lx value=%08lx bits=%u first_bit=%u first_low=%u errors=%u "
        "pins=%lu active=%d clk=%u/%u rx=%u/%u\n",
        live.sequence, (unsigned long)op, (unsigned long)value, bitsSent, firstError, firstLow,
        errors, pins(), running(timer), firstWire >> 1, firstWanted >> 1, firstWire & 1u,
        firstWanted & 1u);
    return false;
  }
  // Stop clocking while the ARM checks the header, updates the display or
  // programs a batch. Require the command CRC back, even on a fast reply.
  delay(2);
  const auto since = millis();
  const bool readPage = op == RS_READ || op == RS_READX;
  const unsigned limit = waitMs ? waitMs
                         : payload ? 16500u
                         : readPage ? dct3::ResidentPageWaitMs
                                    : 700u;
  while (tx() && millis() - since < limit && running(timer)) delay(1);
  if (tx() || !running(timer)) {
    Serial.printf(
        "FAIL rs_wait seq=%lu age_ms=%lu op=%08lx value=%08lx tag=%08lx wait_ms=%lu tx=%d "
        "pins=%lu active=%d errors=%u\n",
        live.sequence, millis() - live.started, (unsigned long)op, (unsigned long)value,
        (unsigned long)tag, (unsigned long)limit, tx(), pins(), running(timer), errors);
    return false;
  }
  uint32_t echo = receiveLoaded32();
  if (echo != check) {
    if ((echo >> 16) == 0x4552 && (echo & 0xffffu) <= EE_CONTROL) {
      static const char* const reason[] = {
          "unknown", "magic", "sequence", "header_crc", "watchdog", "bank",
          "batch",   "opcode", "xfer",    "codec",      "crc",      "setup",
          "busc", "eeprom_range", "i2c_idle", "i2c_nack", "eeprom_busy",
          "eeprom_verify", "eeprom_addressing", "eeprom_payload_crc", "eeprom_write_control"};
      const unsigned code = echo & 0xffffu;
      Serial.printf("FAIL rs_reject seq=%lu ms=%lu reason=%s\n", live.sequence,
                    millis() - live.started, reason[code]);
      return false;
    }
    Serial.printf("FAIL rs_echo seq=%lu ms=%lu active=%d got=%08lx expected=%08lx\n",
                  live.sequence, millis() - live.started, running(timer), echo, check);
    return false;
  }
  return true;
}

bool startResident(char** args, esp_timer_handle_t timer) {
  FamilyRequest f;
  xferReady = false;
  const bool apiRefreshMode = !strcmp(args[3], "apieerefresh");
  const bool apiEeMode = apiRefreshMode || !strcmp(args[3], "apieeread");
  const bool api = apiEeMode || !strcmp(args[3], "apiread");
  const bool eeprom = apiEeMode || !strcmp(args[3], "eeread") || !strcmp(args[3], "eerestore");
  const bool writing = apiRefreshMode || !strcmp(args[3], "write") || !strcmp(args[3], "eerestore");
  if (!parseProfile(args[1], args[2], f) ||
      (eeprom ? !f.model->board.i2c.kib : (!writing && !api && strcmp(args[3], "read"))))
    return false;
  if (api && (activeBt2 != secondary || !f.model->apiRecovery())) return false;
#ifdef DCT3_STATION
  if (writing && !eeprom && (f.model->vpp() || f.model->dualBankRisk)) return false;
#else
  if (writing) return false;
#endif
  clearPlan();
  if (!beginFamily(f, timer)) return false;
  live.f = f;
  live.started = millis();
  live.writing = writing;
  live.eeprom = eeprom;
  live.api = api;
  if (api) activeBt2 = apiBt2For(f.model->config);
  bootReport();
  if (api) useDefaultBt2();
  if (!validFrame()) return false;
  f.chip = dct3::findChip(bigEndian(info + count - 9));
  if (!eeprom && (!f.chip || f.chip->size() != f.model->size() || !validInfo(f.chip->id, false)))
    return false;
  live.f.chip = f.chip;
  auto code = eeprom ? eeReadFor(*f.model) : residentReaderFor(*f.model);
  if (api) {
    if (eeprom) code = {apiEe, sizeof apiEe};
    else if (f.model->mib == 1) code = {api1, sizeof api1};
    else code = {api2, sizeof api2};
  }
#ifdef DCT3_STATION
  if (apiRefreshMode) code = {apiRefresh, sizeof apiRefresh};
  else if (writing && eeprom) code = eeWriteFor(*f.model);
  if (writing && !eeprom) {
    const auto packed = residentWriterFor(*f.model, f.chip->id);
    code = packed.unpack(writerDictionary, serviceBuffer.writer);
    if (!code.data || crc32(code.data, code.size) != packed.checksum) return false;
  }
#endif
  // This is board configuration, independent of the installed firmware.
  const bool ramp54 = !eeprom && f.model->board.supply == dct3::Supply::Ramp54;
  const bool ramp56 = !eeprom && f.model->board.supply == dct3::Supply::Ramp56C3 &&
                      info[1] == 0xa1 && f.chip->family == dct3::Family::C3 && !f.chip->bottom;
  const bool ramp = ramp54 || ramp56;
  const auto& mem = f.model->board.i2c;
  const uint32_t norOption = (ramp54 ? RS_RAMP54 : 0) | (ramp56 ? RS_RAMP56 : 0) |
                             (f.model->invertedA21() ? RS_INVERT_A21 : 0) |
                             (f.model->board.genOut1Vpp ? RS_GENOUT1_VPP : 0);
  const uint32_t option = eeprom ? EE_OPTION(mem.kib, mem.scl, mem.writeControl) : norOption;
  if (!code.data ||
      !loadAlgorithm(code.data, code.size, option, 0, nullptr, 0, 0, f.model->busc))
    return false;
  // The resident runs CCONT setup and the DSP identity program before
  // signalling ready. The 6210 exceeds the 350 ms display timeout here.
  const bool slowStart = eeprom || ramp || f.model->board.earlyHpi ||
                         f.model->board.link == dct3::LinkPreset::Slow;
  const unsigned budget = slowStart ? 1800000 : 350000;
  if (!waitTxLow(budget)) {
    Serial.printf("FAIL rs_ready budget_us=%u tx=%d errors=%u\n", budget, tx(), errors);
    return false;
  }
  auto magic = receiveLoaded32(true);
  if (magic == 0x52414d21u) {
    Serial.println("FAIL rs_ram_readback");
    return false;
  }
  auto supply = ramp && magic == RS_MAGIC ? receiveLoaded32(true) : 0;
  auto cobbaMagic = magic == RS_MAGIC ? receiveLoaded32(true) : 0;
  if (api) {
    const auto time = age();
    const auto expected = apiRefreshMode ? 0x41505246u : 0x41504931u;
    if (magic != RS_MAGIC || cobbaMagic != expected || !renew(timer)) {
      Serial.printf("FAIL rs_api_signature got=%08lx service=%08lx\n", magic, cobbaMagic);
      return false;
    }
    Serial.printf("RESIDENT magic=%08lx time=%lu gpio21=%d mode=%s api=1 eebytes=%lu xfer=0\n",
                  magic, time, gpio_get_level(CHARGER), args[3], mem.bytes());
    return true;
  }
  uint32_t cobba0 = 0, cobba1 = 0;
  if (cobbaMagic == RS_COBBA) {
    cobba0 = receiveLoaded32(true);
    cobba1 = receiveLoaded32(true);
  } else if (cobbaMagic == 0x45520002u) {
    const uint32_t diag0 = receiveLoaded32(true);
    const uint32_t diag1 = receiveLoaded32(true);
    Serial.printf("FAIL rs_cobba diag0=%08lx diag1=%08lx\n", diag0, diag1);
    return false;
  }
  unsigned clock = (supply >> 8) & 15, reg = supply & 255;
  if (ramp && magic == RS_MAGIC &&
      ((supply & 0xfffff000u) != 0x43030000u || reg != ((clock == 1 || clock == 3) ? 10u : 14u))) {
    Serial.printf("FAIL rs_supply got=%08lx\n", supply);
    return false;
  }
  auto elapsed = age();
  if (magic != RS_MAGIC || cobbaMagic != RS_COBBA || (cobba0 >> 16) || (cobba1 >> 16) ||
      !(cobba0 || cobba1) || !renew(timer)) {
    Serial.printf("FAIL rs_signature got=%08lx cobba=%08lx\n", magic, cobbaMagic);
    return false;
  }
  if (eeprom) {
    Serial.printf("RESIDENT magic=%08lx time=%lu gpio21=%d mode=%s cobba=%04lx%04lx eebytes=%lu\n",
                  magic, elapsed, gpio_get_level(CHARGER), args[3], cobba0, cobba1, mem.bytes());
    return true;
  }
  Serial.printf(
      "RESIDENT magic=%08lx time=%lu gpio21=%d mode=%s supply=%08lx cobba=%04lx%04lx xfer=1 a21inv=%u genout1=%u\n",
      magic, elapsed, gpio_get_level(CHARGER), args[3], supply, cobba0, cobba1,
      unsigned(f.model->invertedA21()), unsigned(f.model->board.genOut1Vpp));
  return true;
}

bool readResident(char** args, unsigned n, esp_timer_handle_t timer) {
  FamilyRequest f = live.f;
  uint32_t lcd = 0, low = 0, high = 0, gap = 0;
  const bool compressed = !strcmp(args[0], "readz");
  if (compressed && !xferReady) return false;
  if (!parseNum(args[1], &f.start, true) || !parseNum(args[2], &f.count) ||
      !parseNum(args[3], &low) || !parseNum(args[4], &high) || !parseNum(args[5], &gap) ||
      f.start < dct3::Base ||
      f.start >= f.model->end() || f.start % PAGE || !f.count || f.count > 32 ||
      f.count > (f.model->end() - f.start) / PAGE || low < 1 || low > 24 || high < 1 ||
      high > 24 || gap > 40 ||
      (n == 7 && !parseLcd(args[6], f, f.count, false, lcd)))
    return false;
  const auto began = micros();
  uint32_t start = (lcd >> 16) & 255, finish = (lcd >> 8) & 255;
  for (unsigned i = 0; i < f.count; ++i) {
    // The host sends no data during a read. A queued OFF after a bad
    // page must be serviced before clocking the rest of this segment.
    if (Serial.available()) return false;
    uint32_t a = f.start + i * PAGE;
    uint32_t pct = start + ((finish - start) * (i + 1)) / f.count;
    auto tag = lcd ? ((lcd & 0xff000000u) | (pct << 16) | (pct << 8) | 1u) : 0;
    if (compressed) {
      if (!issue(timer, RS_READX, a, tag)) return false;
      uint32_t addr = receiveLoaded32();
      if (addr != a) {
        Serial.printf("FAIL rs_address got=%08lx expected=%08lx\n", addr, a);
        return false;
      }
      for (unsigned w = 0; w < DCT3_XFER_HEADER / 4; ++w) {
        uint32_t word = receiveLoaded32();
        dct3_xfer_put32(xferFrame + 4 * w, word);
      }
      if (dct3_xfer_get32(xferFrame) != DCT3_XFER_PREFIX ||
          dct3_xfer_get32(xferFrame + 4) != DCT3_XFER_MAGIC) {
        Serial.printf("FAIL xfer_header addr=%06lx got=%08lx/%08lx\n", a,
                      dct3_xfer_get32(xferFrame), dct3_xfer_get32(xferFrame + 4));
        return false;
      }
      const uint32_t rawLen = dct3_xfer_get32(xferFrame + 12);
      const uint32_t wireLen = dct3_xfer_get32(xferFrame + 16);
      const uint32_t rawCrc = dct3_xfer_get32(xferFrame + 20);
      if (rawLen != PAGE || !wireLen || wireLen > PAGE) {
        Serial.printf("FAIL xfer_len addr=%06lx raw=%lu wire=%lu\n", a, rawLen, wireLen);
        return false;
      }
      delayMicroseconds(60);
      for (unsigned j = 0; j < wireLen; ++j) {
        xferFrame[DCT3_XFER_HEADER + j] = receiveLoaded(low, high, gap);
        if ((j & 2047u) == 2047u) delay(1);
      }
      size_t produced = 0;
      uint32_t codec = 0, wire = 0;
      if (!dct3_xfer_parse(xferFrame, DCT3_XFER_HEADER + wireLen, xferPage, sizeof xferPage,
                           &produced, &codec, &wire) ||
          produced != PAGE) {
        Serial.printf(
            "FAIL xfer_crc addr=%06lx codec=%lu raw=%lu wire=%lu rawcrc=%08lx wirecrc=%08lx "
            "wiregot=%08lx rawgot=%08lx\n",
            a, dct3_xfer_get32(xferFrame + 8), rawLen, wireLen, rawCrc,
            dct3_xfer_get32(xferFrame + 24), crc32(xferFrame + DCT3_XFER_HEADER, wireLen),
            crc32(xferPage, PAGE));
        return false;
      }
      if (!renew(timer)) return false;
      Serial.printf("PAGEZ %06lx %08lx %lu %lu\n", a, rawCrc, wireLen, micros() - began);
      Serial.write(xferPage, PAGE);
      continue;
    }
    if (!issue(timer, RS_READ, a, tag)) return false;
    uint32_t addr = receiveLoaded32();
    if (addr != a) {
      Serial.printf("FAIL rs_address got=%08lx expected=%08lx\n", addr, a);
      return false;
    }
    delayMicroseconds(60);
    for (unsigned j = 0; j < PAGE; ++j) {
      page[j] = receiveLoaded(low, high, gap);
      if ((j & 2047u) == 2047u) delay(1);
    }
    uint32_t expected = receiveLoaded32();
    uint32_t actual = crc32(page, PAGE);
    if (actual != expected || !renew(timer)) {
      Serial.printf("FAIL rs_crc addr=%06lx got=%08lx expected=%08lx\n", addr, actual, expected);
      return false;
    }
    Serial.printf("PAGE %06lx %08lx %lu\n", addr, expected, micros() - began);
    Serial.write(page, PAGE);
  }
  return true;
}

bool cobbaResident(esp_timer_handle_t timer) {
  if (!issue(timer, RS_COBBA, 0, 0, nullptr, 4000)) return false;
  const uint32_t status = receiveLoaded32();
  const uint32_t w0 = receiveLoaded32();
  const uint32_t w1 = receiveLoaded32();
  if (status != RS_COBBA) {
    Serial.printf("FAIL rs_cobba status=%08lx diag0=%08lx diag1=%08lx\n", status, w0, w1);
    return false;
  }
  if (!renew(timer)) return false;
  Serial.printf("COBBA %04lx%04lx\n", w0 & 0xffffu, w1 & 0xffffu);
  return true;
}

#ifdef DCT3_STATION
bool residentJob(char** args, unsigned n, esp_timer_handle_t timer) {
  uint32_t length = 0, tag = 0;
  uint32_t wireLen = 0;
  const bool compressed = !strcmp(args[0], "jobz");
  if (compressed && !xferReady) return false;
  if (!live.writing || !receiveJob(args, n == 4, true, length, tag)) return false;
  if (compressed) {
    size_t framed = dct3_xfer_build(request, length, xferFrame, sizeof xferFrame, xferHash);
    if (!framed || framed > 0xffffu) {
      Serial.println("FAIL xfer_compress");
      return false;
    }
    wireLen = (uint32_t)(framed - DCT3_XFER_HEADER);
    if (!renew(timer) || !issue(timer, RS_BATCHX, (uint32_t)framed, tag, xferFrame)) return false;
  } else if (!renew(timer) || !issue(timer, 0x43334231, length, tag, request)) return false;
  uint8_t result[24];
  // The batch result follows the CRC echo in a separate send_buffer call.
  if (live.f.model->board.link == dct3::LinkPreset::Slow) delayMicroseconds(100);
  for (auto& b : result) b = receiveLoaded(pupReadLow, pupReadHigh, pupReadGap);
  uint32_t elapsed = age();
  if (memcmp(result, "C3R1", 4) || memcmp(result + 4, request + 12, 4) ||
      crc32(result, 20) != bigEndian(result + 20) || !renew(timer))
    return false;
  Serial.printf("C3 elapsed=%lu result=", elapsed);
  for (auto b : result) Serial.printf("%02x", b);
  if (compressed) Serial.printf(" wire=%lu raw=%lu", wireLen, length);
  Serial.println();
  if (bigEndian(result + 12)) return false;
  if (!advanceJob(length)) clearPlan();
  return true;
}
#endif

bool setupResident(char** args, unsigned n, esp_timer_handle_t timer) {
  uint32_t busc = 0, ram = 0, config = 0;
  if (n != 4 || !parseNum(args[1], &busc, true) || !parseNum(args[2], &ram) ||
      !parseNum(args[3], &config, true) || !busc ||
      (config != 0x61u && config != 0x65u) || ram < 128 || ram > 1024) {
    Serial.println("ERR setup args");
    return true;
  }
  if (!issue(timer, RS_SETUP, busc, (ram << 8) | config, nullptr, 3000)) return false;
  uint32_t magic = receiveLoaded32();
  uint32_t status = receiveLoaded32();
  if (!renew(timer)) return false;
  if (magic != RS_SETUP || status != 0) {
    xferReady = false;
    Serial.printf("ERR setup magic=%08lx status=%lu\n", magic, status);
    return true;
  }
  xferReady = true;
  Serial.printf("SETUP ok busc=%08lx ram=%lu\n", busc, ram);
  return true;
}

#include "eeprom_protocol.h"

bool dispatchResident(char** args, unsigned n, esp_timer_handle_t timer) {
  if (!n) return false;
  if (!live.f.model) return n == 4 && !strcmp(args[0], "open") && startResident(args, timer);
  if (!running(timer)) return false;
  if (n >= 1 && !strcmp(args[0], "close")) {
    bool power = false;
    if (n == 2) {
      if (!strcmp(args[1], "powerdown") || !strcmp(args[1], "power")) power = true;
      else return false;
    } else if (n != 1)
      return false;
    const uint32_t op = power ? RS_POWER : RS_STOP;
    const uint32_t value = power ? 0u : (live.f.button ? 1u : 0u);
    if (power) {
      // Release the charger and let VCHAR decay before asking CCONT to power
      // off; a live charger input can wake or reboot the handset immediately.
      // Keep the station session valid across the command if a battery keeps
      // the handset alive.
      gpio_set_level(CHARGER, 0);
      powerDropping = true;
      delay(1000);
    }
    const bool sent = issue(timer, op, value, 0);
    const bool ok = sent && receiveLoaded32() == op;
    powerDropping = false;
    if (!ok && !power) return false;
    clearPlan();
    live = Resident{};
    if (power) {
      const uint32_t since = millis();
      while (pins() && millis() - since < 2000) delay(5);
    }
    return endFamily(timer);
  }
  if (live.api && !live.eeprom && (n != 6 || strcmp(args[0], "read"))) return false;
  if (live.eeprom) {
    if (!eepromCommand(args, n, timer)) return false;
  } else if (n == 4 && !strcmp(args[0], "setup")) {
    if (!setupResident(args, n, timer)) return false;
  } else if ((n == 6 || n == 7) && (!strcmp(args[0], "read") || !strcmp(args[0], "readz"))) {
    if (!readResident(args, n, timer)) return false;
  } else if (n == 1 && !strcmp(args[0], "cobba")) {
    if (!cobbaResident(timer)) return false;
#ifdef DCT3_STATION
  } else if (n == 7 && !strcmp(args[0], "bind")) {
    if (!live.writing || bound.count || !bindPacket(args, &live.f)) return false;
    Serial.println("BOUND");
    return true;
  } else if ((n == 3 || n == 4) && (!strcmp(args[0], "job") || !strcmp(args[0], "jobz"))) {
    if (!residentJob(args, n, timer)) return false;
#endif
  } else
    return false;
  if (!running(timer)) return false;
  Serial.printf("KEPT seq=%lu gpio21=%d\n", live.sequence, gpio_get_level(CHARGER));
  return true;
}
}  // namespace

bool residentActive() { return live.f.model != nullptr; }
void abortResident(esp_timer_handle_t timer) {
  if (!residentActive()) return;
  clearPlan();
  gpio_pullup_dis(WHITE);
  gpio_set_level(CHARGER, 0);
  esp_timer_stop(timer);
  releaseBus();
  manualStart = false;
  bootConfig = 0x65;
  live = Resident{};
}
void runResident(const char* input, esp_timer_handle_t timer) {
  char buf[144];
  char *args[8], *ctx = nullptr;
  unsigned n = 0;
  if (strlen(input) < sizeof buf) {
    strcpy(buf, input);
    for (char* t = strtok_r(buf, " ", &ctx); t; t = strtok_r(nullptr, " ", &ctx)) {
      if (n == 8) break;
      args[n++] = t;
    }
    if (dispatchResident(args, n, timer)) return;
  }
  if (residentActive())
    Serial.printf("FAIL rs_command seq=%lu time=%lu errors=%u\n", live.sequence, age(), errors);
  else if (n && strcmp(args[0], "open"))
    Serial.println("ERR rs_command");
  abortResident(timer);
}
