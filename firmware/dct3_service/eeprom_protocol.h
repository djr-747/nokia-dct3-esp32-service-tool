// Private to the RS01 dispatcher. Only an external-EEPROM session can enter
// this handler. The bridge and the handset both check every block CRC.
#pragma once
bool readEepromBlock(uint32_t offset, esp_timer_handle_t timer) {
  if (offset != live.eeNext) return false;
  uint8_t block[EE_CHUNK];
  uint32_t check = 0;
  // A complete read reply with a bad CRC leaves the resident ready for
  // a new command. Never replay a write, a partial reply or a chip error.
  for (unsigned retry = 0;; ++retry) {
    if (!renew(timer) || !issue(timer, EE_READ, offset, 0, nullptr, 2000)) return false;
    if (receiveLoaded32() != offset) return false;
    check = receiveLoaded32();
    delayMicroseconds(100);
    for (auto& byte : block) byte = receiveLoaded(16, 16, 30);
    if (!renew(timer)) return false;
    if (crc32(block, sizeof block) == check) break;
    if (retry == EE_READ_RETRIES) {
      Serial.printf("FAIL eeprom_read offset=%04lx crc retries=%u\n", offset, retry);
      return false;
    }
    Serial.printf("EERETRY %04lx\n", offset);
  }
#ifdef DCT3_STATION
  if (live.writing) {
    if (!live.eePass)
      memcpy(serviceBuffer.serial + offset, block, EE_CHUNK);
    else if (memcmp(serviceBuffer.serial + offset, block, EE_CHUNK)) {
      Serial.printf("FAIL eeprom_mismatch offset=%04lx\n", offset);
      return false;
    }
  }
#endif
  Serial.printf("EEPAGE %04lx %08lx\n", offset, check);
  Serial.write(block, sizeof block);
  live.eeNext += EE_CHUNK;
  if (live.eeNext == live.f.model->board.i2c.bytes()) {
    live.eeNext = 0;
    ++live.eePass;
  }
  return true;
}

#ifdef DCT3_STATION
bool restoreEeprom(const char* digest, uint32_t length, esp_timer_handle_t timer, bool refresh) {
  // A restore requires two complete, matching live passes. Buffer and hash
  // the entire replacement before clocking any write command to the phone.
  if (!live.writing || (live.api && !refresh) || live.eePass != 2 || live.eeNext || !length ||
      length != live.f.model->board.i2c.bytes() || length > sizeof serviceBuffer.serial ||
      strlen(digest) != 64 || strspn(digest, "0123456789abcdefABCDEF") != 64 || !renew(timer))
    return false;
  uint8_t expected[32], actual[32];
  for (unsigned i = 0; i < 32; ++i) {
    const char byte[] = {digest[i * 2], digest[i * 2 + 1], 0};
    expected[i] = uint8_t(strtoul(byte, nullptr, 16));
  }
  if (refresh) {
    // serviceBuffer holds the first live pass, already compared with the second.
    // No replacement bytes cross USB or PUP for a same-data refresh.
    if (mbedtls_sha256(serviceBuffer.serial, length, actual, 0) || memcmp(expected, actual, 32)) {
      Serial.println("FAIL eeprom_changed");
      return false;
    }
    Serial.printf("EEREFRESH %lu\n", length);
  } else {
    Serial.printf("EESEND %lu\n", length);
    const auto start = millis();
    uint32_t received = 0;
    while (received < length && millis() - start < 7000 && running(timer)) {
      int avail = Serial.available();
      if (avail > 0) {
        const uint32_t left = length - received;
        received += Serial.read(serviceBuffer.serial + received, left < unsigned(avail) ? left : unsigned(avail));
      } else
        delay(1);
    }
    if (received != length || mbedtls_sha256(serviceBuffer.serial, length, actual, 0) ||
        memcmp(expected, actual, 32)) {
      Serial.println("FAIL eeprom_image");
      return false;
    }
  }
  for (uint32_t at = 0; at < length; at += EE_CHUNK) {
    auto data = serviceBuffer.serial + at;
    const uint32_t check = crc32(data, EE_CHUNK);
    if (!renew(timer) ||
        !issue(timer, refresh ? EE_REFRESH : EE_WRITE, at, check, refresh ? nullptr : data, 4000) ||
        receiveLoaded32() != at || receiveLoaded32() != check) {
      Serial.printf("FAIL eeprom_write offset=%04lx\n", at);
      return false;
    }
    if (refresh) {
      const auto busy = receiveLoaded32();
      if (busy > EE_CHUNK / EE_PAGE) return false;
      Serial.printf("EEOK %04lx %08lx %lu\n", at, check, busy);
    } else {
      Serial.printf("EEOK %04lx %08lx\n", at, check);
    }
  }
  ++live.eePass;  // Any further reads must match the replacement.
  return renew(timer);
}
#endif

bool eepromCommand(char** args, unsigned n, esp_timer_handle_t timer) {
  uint32_t value;
  if (n == 2 && !strcmp(args[0], "eeget") && parseNum(args[1], &value, true) &&
      value < live.f.model->board.i2c.bytes())
    return readEepromBlock(value, timer);
#ifdef DCT3_STATION
  const bool refresh = n == 3 && !strcmp(args[0], "eerefresh");
  if (n == 3 && (refresh || !strcmp(args[0], "eestore")) && parseNum(args[1], &value))
    return restoreEeprom(args[2], value, timer, refresh);
#endif
  return false;
}
