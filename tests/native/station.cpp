// Compile the real ESP32 DCT3/2 parser and plan gate on the development
// host. Only the UART, timers and hardware-facing functions are stubbed.
// The guest ARM tests check the actual RAM code in a separate process.
#include "core.hpp"
#include <algorithm>
#include <cstring>
#include <iostream>
#include <sstream>
#include <family_images.h>
#include <station_images.h>

namespace bridge {
using dct3::Bytes;
using dct3::require;
using dct3::View;
using std::string;
using esp_timer_handle_t = int;
constexpr int ESP_OK = 0, CHARGER = 21, WHITE = 18;
constexpr size_t PAGE = 4096, JOB_BYTES = 4128;
uint8_t request[16 + 6 * JOB_BYTES + 32], bootConfig = 0x65;
uint32_t ticks = 0, t0 = 0, tag = 0, lines = 0, starts = 0, operations = 0;
bool button = true, charger = false, manualStart = false, batchSucceeded = false, timer = false,
     clockLow = false;
const uint8_t* algorithm = nullptr;
struct {
  Bytes input;
  size_t pos = 0;
  string output;
  void println(const string& s) { output += s + "\n"; }
  void printf(const char* fmt, uint32_t a, uint32_t b) {
    // The Arduino target's unsigned long is 32 bits.
    if (!strcmp(fmt, "SEND %lu %lu\n"))
      println("SEND " + std::to_string(a) + " " + std::to_string(b));
    else if (!strcmp(fmt, "DONE gpio21=%d rest=%lu\n"))
      println("DONE gpio21=" + std::to_string(a) + " rest=" + std::to_string(b));
    else
      throw dct3::Error("Unrecognised status line");
  }
  int available() { return int(std::min<size_t>(input.size() - pos, 113)); }
  size_t read(uint8_t* p, size_t n) {
    require(n <= input.size() - pos, "UART overread");
    std::copy_n(input.data() + pos, n, p);
    pos += n;
    return n;
  }
} Serial;
uint32_t pins() { return lines; }
uint32_t millis() { return ticks; }
uint32_t micros() { return 1000 * ticks; }
void delay(uint32_t n) { ticks += n; }
void clearTrace() {}
void clk(bool hi) { clockLow = !hi; }
void releaseBus() { clockLow = false; }
bool tx() { return button; }
bool gpio_get_level(int pin) {
  require(pin == CHARGER, "Relay pin");
  return charger;
}
void gpio_set_level(int pin, int level) {
  require(pin == CHARGER, "Relay pin");
  if (level) {
    require(timer && clockLow && !manualStart, "Relay before timer or in button mode");
    ++starts;
  }
  charger = level;
}
void gpio_pullup_dis(int pin) { require(pin == WHITE, "Unexpected RX pin"); }
int esp_timer_start_once(int, uint32_t us) {
  require(!timer && us == 26000000, "Wrong cutoff");
  timer = true;
  return ESP_OK;
}
void esp_timer_stop(int) { timer = false; }
uint32_t bigEndian(const uint8_t* p) { return dct3::be(View(p, 4)); }
int mbedtls_sha256(const uint8_t* p, size_t n, uint8_t* out, int mode) {
  const auto hash = dct3::sha(View(p, n));
  std::copy(hash.begin(), hash.end(), out);
  return mode;
}
void readPages(uint32_t, unsigned, unsigned, unsigned, uint32_t, const uint8_t* code, size_t size,
               uint32_t lcd) {
  require(timer && clockLow && charger != manualStart, "Invalid start");
  require(lcd ? (size > 1536 && size <= 4096 && code && !memcmp(code + 12, "DR34", 4))
              : size == sizeof reader1,
          "Reader size");
  ++operations;
  algorithm = code;
  tag = lcd;
}
void handleBatch(size_t n, const uint8_t* code, uint32_t id, uint32_t lcd) {
  require(timer && clockLow && charger != manualStart, "Writer start");
  require(
      n >= 16 + JOB_BYTES && code && (lcd ? !memcmp(code + 4, "C3OP", 4) : code == writerFor(id)),
      "Writer image");
  ++operations;
  algorithm = code;
  tag = lcd;
  batchSucceeded = true;
}
#define DCT3_STATION 1
#include "family_protocol.h"
#undef DCT3_STATION

// Compile the station's bit loop against clock and open-drain pin models.
// Stretch bit 2 of 0x05, the low-to-high transition that failed on the bench.
namespace payload {
constexpr unsigned RED = 27, BLUE = 19, CLK = 1u << 25, DAT = 1u << WHITE;
constexpr uint32_t CyclesPerUs = 240;
uint32_t firstLow, firstError, firstWire, firstWanted, errors, bitsSent;
struct Bus {
  uint32_t now = 0, lowAt = 0, riseUs = 0, fallUs = 0;
  unsigned edges = 0, latched = 0;
  bool high = true, released = false, badClock = false;
  bool data() const {
    if (edges != 2) return released;
    const auto elapsed = (now - lowAt) / CyclesPerUs;
    return released && elapsed >= riseUs && (!fallUs || elapsed < fallUs);
  }
} bus;
struct Output {
  bool set;
  void operator=(uint32_t mask) const {
    if (mask == DAT) {
      require(!bus.high, "Data changed with clock high");
      bus.released = set;
    } else {
      require(mask == CLK && bus.high != set, "Extra clock edge");
      bus.high = set;
      if (set) {
        bus.latched |= unsigned(bus.data()) << bus.edges;
        ++bus.edges;
      } else {
        bus.lowAt = bus.now;
      }
    }
  }
};
struct Input {
  operator uint32_t() const {
    return (unsigned(bus.high || (bus.badClock && bus.edges == 2)) << RED) |
           (bus.data() ? DAT : 0u) | (1u << BLUE);
  }
};
struct {
  Output out_w1tc{false}, out_w1ts{true};
  Input in;
} GPIO;
uint32_t cycles() { return bus.now; }
void waitCycles(uint32_t start, uint32_t elapsed) { bus.now = start + elapsed; }
#define IRAM_ATTR
#include "pup_payload.h"
#undef IRAM_ATTR
void test() {
  auto send = [](uint8_t b, unsigned rise = 0, unsigned fall = 0, bool badClock = false) {
    bus = {};
    bus.riseUs = rise;
    bus.fallUs = fall;
    bus.badClock = badClock;
    firstLow = firstError = firstWire = firstWanted = errors = 0;
    bitsSent = 47352;
    writePayloadByte(b, 8, 1, 2);
  };
  for (unsigned i = 0; i < 256; ++i) {
    send(uint8_t(i));
    require(!errors && bus.latched == i && bus.edges == 8 && bus.now == 80 * CyclesPerUs,
            "Healthy PUP payload changed");
  }
  send(5, 14);
  require(!errors && bus.latched == 5 && bus.edges == 8 && bitsSent == 47360 &&
              bus.now == 90 * CyclesPerUs, "Late RX did not settle on the same clock");
  for (unsigned fall : {0u, 17u}) {
    send(5, fall ? 14 : 30, fall);
    require(errors == 1 && firstError == 47354 && bitsSent == firstError && !firstWire &&
                firstWanted == 1 && bus.edges == 2 && !bus.high,
            "Stuck or unstable RX reached the latch");
  }
  send(5, 14, 0, true);
  require(errors == 1 && firstWire == 2 && bus.edges == 2 && bus.now == 28 * CyclesPerUs,
          "A clock fault received data-line recovery");
}
}  // namespace payload

string issue(const string& input, const Bytes& data = {}) {
  Serial = {data, 0, {}};
  algorithm = nullptr;
  tag = 0;
  runFamily(input.c_str(), 0);
  require(!charger && !timer && !manualStart && !clockLow, "Service outputs not released");
  return Serial.output;
}
void reject(const string& input, const Bytes& data = {}) {
  const auto count = operations, relays = starts;
  auto reply = issue(input, data);
  require(reply.find("ERR ") != string::npos && count == operations && relays == starts,
          "Expected rejection before power for " + input);
}
void reader() {
  require(issue("id 8210 charger") == "DONE gpio21=0 rest=0\n" && starts == 1, "Automatic start");
  require(issue("read 8210 button 008988C2 200000 24 10 20 01000418") ==
                  "ARMED button\nDONE gpio21=0 rest=0\n" &&
              algorithm == lcdClassic2 && tag == 0x01000418 && starts == 1,
          "Manual LCD read");
  issue("read 8210 charger 008988C2 200000 25 9 18 03596419");
  require(algorithm == lcdClassic2 && tag == 0x03596419, "Reverse read timing");
  issue("read 5110 charger 008988C0 200000 1 10 20");
  require(algorithm == reader1 && !tag, "1 MiB reader");
  issue("read 3330 charger 008988C4 5ff000 1 10 20");
  require(algorithm == reader4, "4 MiB reader");
  for (auto bad : {"01006402", "01006501", "05006401", "01FF0001", "01000X01", "1"})
    reject(string("read 8210 charger 008988C2 200000 1 10 20 ") + bad);
  issue("read 6090 charger 00B00068 3ff000 1 10 20");
  require(algorithm == reader2 && !tag, "6090 headless 2 MiB read");
  reject("read 6090 charger 008988C2 200000 1 10 20 01006401");
  reject("read 6090 charger 008988C4 200000 1 10 20");
  reject("read 6090@4D charger 008988C4 200000 1 10 20");
  reject("read 8210 charger 008988C4 200000 1 10 20");
  reject("read 8210 charger 008988C2 3ff000 2 10 20");
  reject("read 8210 charger 008988C2 200000 32 20 80");
  lines = 4;
  reject("id 8210 charger");
  lines = 0;
  button = false;
  reject("id 8210 button");
  button = true;
}
void familyDisplays() {
  using namespace dct3;
  Bytes page(Page, 0xa7);
  auto batch = probeBatch(page, Base, 1);
  auto data = batch.encode();
  append(data, Digest{});
  const auto root = encode(chain({batch})[0]);
  unsigned profiles = 0, reads = 0, writes = 0, sharpWrites = 0;
  for (const auto& m : models) {
    if (!m.config || m.panel == Panel::None) {
      require(!lcdReaderFor(m).data, "Display code for headless model");
      if (m.config) {
        require(residentReaderFor(m).data && residentWriterFor(m, 0x00b00068).index &&
                    !residentWriterFor(m, 0x00b00069).index &&
                    !residentWriterFor(m, 0x008988c4).index,
                "GM8B resident selection must check exact ID and capacity");
        reject("bind 6090 charger 00B00068 program 1 " + root);
      }
      continue;
    }
    ++profiles;
    for (const auto& c : chips) {
      if (c.size() != m.size()) continue;
      auto spec = string(m.name) + " charger " + hex(c.id, 8);
      require(issue("read " + spec + " " + hex(m.end() - Page) + " 1 10 20 07006401") ==
                      "DONE gpio21=0 rest=0\n" &&
                  algorithm == lcdReaderFor(m).data && tag == 0x07006401,
              "Family read " + spec);
      ++reads;
      if (!c.standaloneWritable() || m.vpp() || m.dualBankRisk || m.needsResidentWriter()) {
        reject("bind " + spec + " program 1 " + root);
        continue;
      }
      require(issue("bind " + spec + " program 1 " + root) == "BOUND\n", "Bind " + spec);
      require(issue("job 0 4144 04006401", data) == "SEND 0 4176\nDONE gpio21=0 rest=0\n" &&
                  algorithm == lcdWriterFor(m, c.id) && tag == 0x04006401,
              "Family check " + spec);
      ++writes;
      if (c.family == Family::Sharp) ++sharpWrites;
    }
  }
  std::cout << profiles << " profiles, " << reads << " LCD reads, " << writes
            << " station writer selections, including " << sharpWrites << " Sharp\n";
  unsigned expectedSharp = 0, expectedWriters = 0;
  for (const auto& m : models) {
    if (!m.config || m.vpp() || m.dualBankRisk || m.needsResidentWriter()) continue;
    for (const auto& c : chips) {
      if (!c.standaloneWritable() || c.size() != m.size()) continue;
      ++expectedWriters;
      if (c.family == Family::Sharp) ++expectedSharp;
    }
  }
  require(profiles == 30 && sharpWrites == expectedSharp && writes == expectedWriters,
          "Missing family profile or writer");
}
void writer() {
  using namespace dct3;
  Bytes blank(2 * MiB, 255);
  const auto small = probeBatch(blank, Base, 1), large = probeBatch(blank, Base, 6);
  auto makeBind = [](const string& area, const std::vector<Batch>& batches) {
    return "bind 8210 charger 008988C2 " + area + " " + std::to_string(batches.size()) + " " +
           encode(chain(batches)[0]);
  };
  auto payload = [](const Batch& job, const Digest& next) {
    auto bytes = job.encode();
    append(bytes, next);
    return bytes;
  };
  const string bind = makeBind("program", {small, large});
  const string first = "job 0 4144 04003201", last = "job 1 24784 04326406";
  const auto packet = payload(small, chain({small, large})[1]);
  const auto finalPacket = payload(large, Digest{});
  require(issue(bind) == "BOUND\n", "Bind");
  require(issue(first, packet) == "SEND 0 4176\nDONE gpio21=0 rest=0\n" &&
              algorithm == lcdWriterFor(modelOf("8210"), 0x008988c2) && tag == 0x04003201,
          "Small verify job");
  require(issue(last, finalPacket) == "SEND 1 24816\nDONE gpio21=0 rest=0\n" &&
              algorithm == lcdWriterFor(modelOf("8210"), 0x008988c2),
          "Full verify job");
  reject(last, finalPacket);
  issue(bind);
  reject("job 0 4144 07006401", packet);
  reject(first, packet);
  issue(bind);
  reject(last, finalPacket);
  auto corrupt = packet;
  corrupt.back() ^= 1;
  issue(bind);
  reject(first, corrupt);
  issue(bind);
  ticks += 240001;
  reject(first, packet);
  issue(bind);
  reject(first, Bytes(packet.begin(), packet.end() - 1));
  for (const auto& part :
       {"3210 charger 008988C2", "7110 charger 008988C4", "8210 charger 00898890"})
    reject("bind " + string(part) + " program 1 " + string(64, '0'));

  Bytes changed = blank;
  changed[0x1d0000] = 0x42;
  auto settings =
      plan(chipOf("008988C2"), blank, changed, 0x3d0000).sectors.front().batches.front();
  auto edit = payload(settings, Digest{});
  issue(makeBind("program", {settings}));
  reject("job 0 4144", edit);
  issue(makeBind("eeprom", {settings}));
  require(issue("job 0 4144", edit) == "SEND 0 4176\nDONE gpio21=0 rest=0\n" &&
              algorithm == writerFor(0x008988c2),
          "Deliberately approved settings update");
}
}  // namespace bridge
int main() {
  try {
    bridge::payload::test();
    bridge::reader();
    bridge::writer();
    bridge::familyDisplays();
    std::cout
        << "ESP32 payload timing, parser, display tags, power, packet chain and EEPROM limits passed\n";
  } catch (const std::exception& e) {
    std::cerr << e.what() << "\n";
    return 1;
  }
}
