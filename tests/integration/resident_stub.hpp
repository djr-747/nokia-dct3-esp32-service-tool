// Only stub the PUP pins behind the actual ESP32 v3 protocol. The simulated
// ARM consumes the wire bytes, so the ESP and host cannot share a single
// invented reply. Linked ARM machine code is tested separately in Unicorn.
#pragma once
#include "../../firmware/handset/xfer_codec.h"
#include "../../firmware/handset/serial_eeprom.h"
#include "../../firmware/handset/board_option.h"
uint32_t firstWire = 0, firstWanted = 0;
uint32_t errors = 0, firstError = 0, firstLow = 0, bitsSent = 0, wireSequence = 0;
uint8_t info[46]{}, page[PAGE];
uint8_t pupPaySetup = 13, pupPayLow = 6, pupPayHigh = 3;
uint8_t pupReadLow = 16, pupReadHigh = 16, pupReadGap = 30;
constexpr unsigned count = sizeof info;
Bytes commandBytes, returned;
int failAtBatch = -1;
enum class PinFault { LateRise, DelayedReport, Clock };
PinFault pinFault = PinFault::LateRise;
unsigned pinFailures = 0;
std::vector<std::array<unsigned, 3>> retryTimings;
size_t retryFromBatch = 0;
struct InjectedFailure {
  Bytes batch, sectorFirst;
};
std::vector<InjectedFailure> injectedFailures;
bool injectFailure(const Batch& batch, Bytes& sectorFirst) {
  const Bytes encoded = batch.encode();
  for (size_t i = 0; i < injectedFailures.size(); ++i) {
    if (injectedFailures[i].batch == encoded) {
      sectorFirst = injectedFailures[i].sectorFirst;
      injectedFailures.erase(injectedFailures.begin() + ptrdiff_t(i));
      return true;
    }
  }
  return false;
}
void rewindExpected(const Bytes& sectorFirst) {
  size_t rewind = retryFromBatch;
  if (!sectorFirst.empty()) {
    rewind = 0;
    while (rewind < expected.size() && expected[rewind].encode() != sectorFirst) ++rewind;
    require(rewind < expected.size(), "Injected failure sector start missing");
  }
  expected.erase(expected.begin(), expected.begin() + ptrdiff_t(rewind));
  sent = 0;
  failAtBatch = -1;
}
size_t cursor = 0;
unsigned setupCalls = 0, readzCalls = 0, jobzCalls = 0, setupAfterSent = 0, powerdowns = 0;
bool delayNextReadx = false;
unsigned badReadAt = ~0u;
bool xferSetupDone = false;
uint32_t xferSetupBusc = 0;
void gpio_pullup_en(int pin) { require(pin == WHITE && timer, "Unsafe pull-up"); }
void dat(bool value) { require(!value, "Unexpected pin drive"); }
void delayMicroseconds(unsigned) {}
uint32_t age() { return micros() - t0 + 500000; }
bool esp_timer_is_active(int) { return timer; }
int esp_timer_restart(int, uint32_t n) {
  require(timer && n == 26000000, "Unexpected timer renewal");
  return ESP_OK;
}
uint32_t crc32(const uint8_t* p, size_t size) { return crc(View(p, size)); }
const uint8_t* activeBt2 = secondary;
void useDefaultBt2() { activeBt2 = secondary; }
bool apiBoot = false, apiRefreshing = false;
void bootReport() {
  apiBoot = activeBt2 == apiBt2For((eeBoard ? eeBoard : norBoard)->config);
  readPages(0, 0, 0, 0, 0, nullptr, 0, 0);
  info[1] = (eeBoard ? eeBoard : norBoard)->board.earlyHpi ? 0x23 : 0xa1;
  if (eeBoard) {
    info[38] = 0x1f;
    info[39] = 0;
    info[40] = 0xa0;
    return;
  }
  for (unsigned i = 0; i < 4; ++i) info[37 + i] = uint8_t(norChip->id >> (24 - 8 * i));
}
bool validFrame() { return !rejectedStart; }
bool validInfo(uint32_t chip, bool requireA1) {
  return chip == norChip->id && (!requireA1 || info[1] == 0xa1);
}
bool loadAlgorithm(const uint8_t* p, size_t n, unsigned a, unsigned b, const uint8_t* payload,
                   size_t extra, uint32_t lcd, uint32_t busc) {
  apiRefreshing = apiBoot && eeBoard && p == apiRefresh;
  if (apiBoot) {
    const auto& board = eeBoard ? *eeBoard : *norBoard;
    const auto& cfg = board.board.i2c;
    const RamImage reader = apiRefreshing ? RamImage{apiRefresh, sizeof apiRefresh}
                            : eeBoard ? RamImage{apiEe, sizeof apiEe}
                            : board.mib == 1 ? RamImage{api1, sizeof api1} : RamImage{api2, sizeof api2};
    require(activeBt2 == secondary && p == reader.data && n == reader.size && busc == board.busc &&
                !b && !payload && !extra && !lcd && (!eeBoard || a == EE_OPTION(cfg.kib, cfg.scl, cfg.writeControl)),
            "Wrong internal RAM loader or identification stage left selected");
  } else if (eeBoard) {
    const auto& cfg = eeBoard->board.i2c;
    auto read = eeReadFor(*eeBoard), write = eeWriteFor(*eeBoard);
    require(((p == read.data && n == read.size) || (p == write.data && n == write.size)) &&
                a == EE_OPTION(cfg.kib, cfg.scl, cfg.writeControl) && !b && !payload && !extra && !lcd &&
                busc == eeBoard->busc, "Bad EEPROM code or configuration");
  } else {
    const auto& m = *norBoard;
    auto r = residentReaderFor(m);
    uint8_t rebuilt[PackedWriter::Limit];
    auto w = residentWriterFor(m, norChip->id).unpack(writerDictionary, rebuilt);
    const auto rampFlag =
        (m.board.supply == Supply::Ramp54) ? RS_RAMP54 :
        (m.board.supply == Supply::Ramp56C3 && norChip->family == Family::C3 && !norChip->bottom)
            ? RS_RAMP56 : 0;
    const auto flags = (m.invertedA21() ? RS_INVERT_A21 : 0) |
        (m.board.genOut1Vpp ? RS_GENOUT1_VPP : 0) | rampFlag;
    require(((p == r.data && n == r.size) || (w.data && n == w.size && !memcmp(p, w.data, n))) && a == flags &&
                !b && !payload && !extra && !lcd && busc == m.busc, "Wrong resident code");
  }
  commandBytes.clear();
  returned.clear();
  cursor = wireSequence = 0;
  xferSetupDone = false;
  add32(returned, 0x52533031);
  if (apiBoot) {
    add32(returned, apiRefreshing ? 0x41505246 : 0x41504931);
    return true;
  }
  if (!eeBoard && (a & RS_RAMP_MASK)) add32(returned, 0x4303000e);
  add32(returned, 0x434f4242);
  add32(returned, 0x0012);
  add32(returned, staleCobba && !offsToContinue ? 0x3457 : 0x3456);
  return true;
}
bool waitTxLow(unsigned budget) { return budget == 1800000 || budget == 350000; }
void writeByte(uint8_t b, unsigned setup, unsigned low, unsigned high) {
  require(timer && setup && low && high && cursor == returned.size(), "Misordered PUP transfer");
  if (!eeBoard && norBoard->board.link == LinkPreset::Slow)
    require(setup == 32 && low == 12 && high == 14, "Slow command timing lost");
  commandBytes.push_back(b);
}
void writePayloadByte(uint8_t b, unsigned setup, unsigned low, unsigned high) {
  require(timer && setup && low && high && cursor == returned.size(), "Misordered PUP payload");
  if (!eeBoard && norBoard->board.link == LinkPreset::Slow)
    require(setup == 16 && low == 8 && high == 6, "Slow payload timing lost");
  // Emulate a released RX pin still low at the station's sample. Leave
  // the command incomplete so the real station code must abort this job.
  if (pinFailures && sent + 1 == expected.size() && commandBytes.size() >= 24 + 5895 && (b & 4)) {
    retryTimings.push_back({setup, low, high});
    bitsSent = firstError = unsigned(commandBytes.size()) * 8 + 2;
    // Older stations finished the current 2 KiB payload chunk before
    // reporting the bad sample, even when the first bad bit came earlier.
    if (pinFault == PinFault::DelayedReport)
      bitsSent = 8 * (24 + ((unsigned(commandBytes.size()) - 24) / 2048 + 1) * 2048);
    firstWire = pinFault == PinFault::Clock ? 2 : 0;
    firstWanted = 1;
    ++errors;
    --pinFailures;
    rewindExpected({});
    retryFromBatch = 0;
    return;
  }
  commandBytes.push_back(b);
}
void executeWire() {
  require(commandBytes.size() >= 24 && be(commandBytes) == 0x52533031 &&
              be(commandBytes, 4) == ++wireSequence &&
              be(commandBytes, 20) == crc(View(commandBytes).first(20)),
          "Bad RS01 header, sequence or CRC");
  const uint32_t cmd = be(commandBytes, 8), arg = be(commandBytes, 12), lcd = be(commandBytes, 16);
  cursor = 0;
  returned.clear();
  add32(returned, be(commandBytes, 20));
  if (cmd == EE_READ || cmd == EE_WRITE || cmd == EE_REFRESH) {
    require(eeBoard && arg % EE_CHUNK == 0 && arg + EE_CHUNK <= serialImage.size(),
            "Out-of-range EEPROM request");
    if (apiBoot)
      require(cmd == EE_READ || (cmd == EE_REFRESH && apiRefreshing), "Unsafe internal RAM command");
    if (cmd == EE_WRITE) {
      auto data = View(commandBytes).subspan(24);
      require(data.size() == EE_CHUNK && crc(data) == lcd, "Damaged EEPROM write");
      std::copy(data.begin(), data.end(), serialImage.begin() + arg);
      ++eeWrites;
    }
    auto block = View(serialImage).subspan(arg, EE_CHUNK);
    add32(returned, arg);
    const bool transient = transientEeErrors && arg == 0x0200 && cmd == EE_READ;
    if (transient) --transientEeErrors;
    if (transient || badEeRead) ++failedEeReads;
    add32(returned, crc(block) ^ unsigned(transient || badEeRead));
    if (cmd == EE_READ) append(returned, block);
    if (cmd == EE_REFRESH) {
      require(commandBytes.size() == 24 && crc(block) == lcd, "Bad EEPROM refresh request");
      add32(returned, EE_CHUNK / EE_PAGE);
      ++eeWrites;
    }
  } else if (cmd == 0x53555450u) {
    require(commandBytes.size() == 24 && arg && ((lcd & 255u) == 0x61u || (lcd & 255u) == 0x65u) &&
                (lcd >> 8) >= 128u,
            "Bad resident setup");
    xferSetupDone = true;
    xferSetupBusc = arg;
    ++setupCalls;
    setupAfterSent = sent;
    add32(returned, cmd);
    add32(returned, 0u);
  } else if (cmd == 0x52454144) {
    require((expectDark ? !lcd : (lcd & 255) == 1) && arg >= Base && arg % Page == 0 &&
                arg - Base + Page <= image.size() && commandBytes.size() == 24,
            "Bad resident read");
    auto data = View(image).subspan(arg - Base, Page);
    add32(returned, arg);
    append(returned, data);
    add32(returned, crc(data) ^ unsigned(corrupt || reads == badReadAt));
    ++reads;
  } else if (cmd == 0x52445831u) {
    require(xferSetupDone && arg >= Base && arg % Page == 0 && arg - Base + Page <= image.size() &&
                commandBytes.size() == 24,
            "Bad compressed resident read");
    auto data = View(image).subspan(arg - Base, Page);
    Bytes frame(DCT3_XFER_HEADER + Page + 128);
    uint16_t hash[DCT3_XFER_HASH];
    auto len = dct3_xfer_build(data.data(), Page, frame.data(), frame.size(), hash);
    require(len >= DCT3_XFER_HEADER, "Could not frame stub read");
    frame.resize(len);
    add32(returned, arg);
    append(returned, frame);
    if (delayNextReadx) {
      delayNextReadx = false;
      // Simulate a valid ARM reply later than the ordinary USB deadline.
      usleep(4250000);
    }
    ++readzCalls;
  } else if (cmd == 0x43334231) {
    require(sent < expected.size() && commandBytes.size() == arg + 24,
            "Unplanned writer packet");
    auto& batch = expected.at(sent++);
    identical(batch.encode(), View(commandBytes).subspan(24));
    if (!injectedStatus) executeOffline(image, *norChip, batch, norBoard->flashMap());
    Bytes result;
    for (uint32_t n : {0x43335231u, be(commandBytes, 36), batch.jobs.back().address, injectedStatus,
                       injectedStatus ? 0x2103deu : batch.jobs.back().after})
      add32(result, n);
    add32(result, crc(result));
    bool fail = failAtBatch >= 0 && int(sent - 1) == failAtBatch;
    if (loseReply && sent >= 3 &&
        (batch.jobs.front().op == Op::Erase || batch.jobs.front().op == Op::EraseBlind)) {
      result[0] = 0;
    }
    Bytes sectorFirst;
    if (!fail) fail = injectFailure(batch, sectorFirst);
    if (fail) {
      result[0] = 0;
      rewindExpected(sectorFirst);
    }
    append(returned, result);
  } else if (cmd == 0x43334258u) {
    require(xferSetupDone && sent < expected.size() && commandBytes.size() == 24 + arg,
            "Unplanned compressed writer packet");
    Bytes raw(DCT3_XFER_MAX_RAW);
    size_t rawLen = 0;
    uint32_t codec = 0, wire = 0;
    require(dct3_xfer_parse(commandBytes.data() + 24, arg, raw.data(), raw.size(), &rawLen,
                            &codec, &wire),
            "Bad compressed writer frame");
    raw.resize(rawLen);
    auto& batch = expected.at(sent++);
    identical(batch.encode(), View(raw));
    if (!injectedStatus) executeOffline(image, *norChip, batch, norBoard->flashMap());
    Bytes result;
    for (uint32_t n : {0x43335231u, be(raw, 12), batch.jobs.back().address, injectedStatus,
                       injectedStatus ? 0x2103deu : batch.jobs.back().after})
      add32(result, n);
    add32(result, crc(result));
    bool fail = failAtBatch >= 0 && int(sent - 1) == failAtBatch;
    Bytes sectorFirst;
    if (!fail) fail = injectFailure(batch, sectorFirst);
    if (fail) {
      result[0] = 0;
      rewindExpected(sectorFirst);
    }
    append(returned, result);
    ++jobzCalls;
  } else {
    const bool stopOk = cmd == 0x53544f50 && arg == unsigned(manualStart);
    const bool powerOk = cmd == 0x504f5745 && arg == 0;
    require((stopOk || powerOk) && !lcd && commandBytes.size() == 24,
            "Unexpected stop or powerdown");
    if (powerOk) ++powerdowns;
    add32(returned, cmd);
  }
  commandBytes.clear();
}
uint8_t receive(unsigned half, unsigned) {
  if (!commandBytes.empty()) executeWire();
  require(cursor < returned.size() && timer && half >= 4, "PUP read overflow");
  return returned[cursor++];
}
uint8_t receiveLoaded(unsigned low, unsigned high, unsigned gap) {
  require(low >= 1 && high >= 1 && gap <= 40, "Bad resident read timing");
  if (!eeBoard && norBoard->board.link == LinkPreset::Slow)
    require(low == 16 && high == 16 && gap == 30, "Slow reply timing lost");
  if (!commandBytes.empty()) executeWire();
  require(cursor < returned.size() && timer, "PUP read overflow");
  return returned[cursor++];
}
uint32_t receive32(unsigned half, unsigned gap) {
  uint32_t n = 0;
  for (int i = 0; i < 4; ++i) n = (n << 8) | receive(half, gap);
  return n;
}
