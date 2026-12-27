// Protocol-level replay. Time is advanced explicitly, without waiting on a port.
#include "app.hpp"
#include "fbus_wake.hpp"
#include "service.hpp"
#include <iostream>

namespace {
using namespace dct3;
using namespace std::chrono_literals;
using Wake = fbus::ChargingWake;

// Captured host commands from the 8210 running 8290 v5.22. Use independent
// reply fixtures with nonzero phone sequences, including an odd-length body.
const Bytes boot = decode("1eff00d000030101e000ff2d");
const Bytes notice = decode("1e1400f4000103001de1");
const Bytes query = decode("1e000c0400060001000101601362");
const Bytes ack = decode("1e0c007f000204001a71");
const Bytes charging = decode("1e0c0004000b0108000204000001030145005d09");
const Bytes statusAck = decode("1e000c7f000204051678");
const Bytes press = decode("1e000c0c000900010042010d01014100534a");
const Bytes releaseKey = decode("1e000c0c000900010042020d01014200534a");
const Bytes pressed = decode("1e0c007f00020c0112701e0c000c00070108004301014600584d");
const Bytes released = decode("1e0c007f00020c0212731e0c000c000701080043020147005a4d");

Bytes both(Bytes first, View next) {
  append(first, next);
  return first;
}

template<typename F>
void rejects(F action, std::string_view reason) {
  try {
    action();
  } catch (const Error& e) {
    require(std::string_view(e.what()).find(reason) != std::string_view::npos, e.what());
    return;
  }
  throw Error("Expected wake rejection: " + std::string(reason));
}

struct Replay {
  Wake::Time start{};
  Wake wake{start};
  Bytes at(unsigned ms, View rx = {}) { return wake.step(start + std::chrono::milliseconds(ms), rx, {}); }

  void bootToQuery() {
    auto bad = boot;
    bad.back() ^= 1;
    require(at(0, both(bad, View(boot).first(5))).empty(), "Noise triggered a status query");
    require(at(10, both(Bytes(boot.begin() + 5, boot.end()), notice)).empty(), "Sent before D0");
    require(at(4009).empty() && wake.pollMs(start + 4009ms) == 1, "Short startup delay");
    require(at(4010) == query, "Incorrect 04/01 query or unwanted sync bytes");
  }

  void toPress() {
    bootToQuery();
    require(at(4020, both(ack, View(charging).first(7))).empty(), "Partial status accepted");
    require(at(4025, View(charging).subspan(7)) == statusAck, "Missed 04/02 reply ACK");
    require(at(4174).empty(), "Pressed before status settled");
    require(at(4175) == press && wake.holdingKey(), "Wrong 0C/42 Power down");
  }
};

void success() {
  Replay early;
  early.toPress();
  require(early.at(4185, pressed) == decode("1e000c7f00020c061e7b"), "Missing keypad ACK");
  require(early.at(4190, both(boot, notice)).empty(), "Restart during ACK replayed Power");
  require(early.at(5524).empty() && early.wake.holdingKey(), "Early restart shortened hold");
  require(early.at(5525, boot) == releaseKey && !early.wake.holdingKey(), "Missed Power release");
  require(early.at(5645).empty() && early.wake.finished(), "Required a lost release reply");

  Replay late;
  late.toPress();
  require(late.at(4180, pressed) == decode("1e000c7f00020c061e7b"), "Key reply ACK");
  require(late.at(5525) == releaseKey, "No release without an early D0");
  require(late.at(5530, released) == decode("1e000c7f00020c071e7a"), "Key release reply ACK");
  require(late.at(6000).empty() && !late.wake.finished(), "Key ACK alone counted as a restart");
  require(late.at(7000, boot).empty() && late.at(7120).empty() && late.wake.finished(),
          "Missed delayed restart");

  Replay together;
  together.toPress();
  require(together.at(4180, both(pressed, boot)) == decode("1e000c7f00020c061e7b"),
          "Coalesced D0 ate keypad result");
  require(together.at(4184).empty() && together.at(5525) == releaseKey &&
              together.at(5645).empty() && together.wake.finished(),
          "D0 following a reply in one transaction was lost");
}

void safeguards() {
  Replay none;
  auto corrupt = boot;
  corrupt.back() ^= 1;
  const auto nested = fbus::packet(0x28, 0, 0xd0, boot);
  require(none.at(0, both(corrupt, nested)).empty() &&
              none.at(1, fbus::packet(0xff, 0, 0xd0, Bytes{5, 1, 0x41})).empty() &&
              none.at(2, fbus::packet(0xff, 0x0c, 0xd0, Bytes{1, 1, 0xe0})).empty(),
          "Accepted a corrupt, embedded or misdirected beacon");
  rejects([&] { none.at(6000); }, "No FBUS startup beacon");

  auto bad = charging;
  bad.back() ^= 1;
  for (const auto& noise : {ack, charging, both(ack, bad),
           both(fbus::packet(12, 0, 127, Bytes{4, 1}), charging),
           both(fbus::packet(12, 0, 127, Bytes{4, 0x80}), charging),
           both(ack, fbus::packet(12, 0, 4, Bytes{1, 8, 0, 2, 1, 0x41})),
           both(ack, fbus::packet(12, 0, 4, Bytes{1, 8, 0, 2, 4, 1, 0})),
           both(ack, fbus::packet(12, 0, 4, Bytes{1, 8, 0, 2, 4, 2, 0x41})),
           both(ack, fbus::packet(12, 0, 4, Bytes{1, 8, 0, 4, 4, 1, 0x41})),
           both(ack, fbus::packet(0x28, 0, 4, Bytes{1, 8, 0, 2, 4, 1, 0x41}))}) {
    Replay noMode;
    noMode.bootToQuery();
    require(noMode.at(4020, noise).empty(), "Acknowledged an untrusted mode response");
    rejects([&] { noMode.at(6010); }, "No confirmed FBUS phone status");
  }
  for (uint8_t mode : {0, 1, 2, 3, 5, 255}) {
    Replay wrong;
    wrong.bootToQuery();
    const auto reply = fbus::packet(12, 0, 4, Bytes{1, 8, 0, 2, mode, 1, 0x45});
    require(wrong.at(4020, both(ack, reply)) == statusAck, "Missing status ACK");
    rejects([&] { wrong.at(4170); }, "No key sent");
    require(!wrong.wake.holdingKey(), "Power sent to a phone outside charging mode");
  }
  Replay reset;
  reset.bootToQuery();
  require(reset.at(4020, both(ack, charging)) == statusAck, "Missing status response");
  rejects([&] { reset.at(4169, boot); }, "restarted during the status check");

  Replay partial;
  partial.bootToQuery();
  partial.at(4020, both(ack, charging));
  rejects([&] { partial.at(4170, View(boot).first(5)); }, "Incomplete FBUS frame");
  Replay stale;
  stale.bootToQuery();
  stale.at(4020, both(ack, charging));
  rejects([&] { stale.at(4800, charging); }, "stale");

  Replay noRestart;
  noRestart.toPress();
  require(noRestart.at(4180, pressed) == decode("1e000c7f00020c061e7b"), "Missing key ACK");
  require(noRestart.at(5525) == releaseKey, "Failed to release on missing restart");
  rejects([&] { noRestart.at(10525, pressed); }, "No second FBUS startup beacon");

  Replay cancelled;
  cancelled.toPress();
  require(cancelled.wake.release(cancelled.start + 4200ms) == releaseKey,
          "Stop while holding lost the key-up edge");
  rejects([&] { cancelled.wake.release(cancelled.start + 4210ms); }, "No FBUS Power key");
}

void options() {
  const auto wake = parse({"service", "--port", "fixture", "--wake"});
  require(wake.bus == "fbus" && wake.service == ServiceOperation::Wake &&
              wake.request.power == Power::BatteryRelay && !wake.request.model,
          "Wake should use the mapped FBUS key without a model");
  const auto dual = parse({"service", "--power-on", "--bus", "fbus", "--power", "dual-relay",
                           "--model", "8210", "--port", "fixture"});
  require(dual.service == ServiceOperation::Wake && dual.request.power == Power::DualRelay,
          "Dual relay wake selection");
  for (auto option : {"--read", "--power-off"})
    rejects([&] { parse({"service", "--wake", option}); }, "Choose one service operation");
  rejects([] { parse({"service", "--wake", "--imei", "490154208210015"}); }, "Choose one");
  rejects([] { parse({"service", "--wake", "--power-on"}); }, "Repeated");
  rejects([] { parse({"service", "--wake", "--bus", "mbus"}); }, "uses FBUS");
  rejects([] { parse({"service", "--wake", "--cobba", "00123456"}); }, "identity");
  rejects([] { parse({"service", "--wake", "--store", "fixture"}); }, "requires --read");
  rejects([] { parse({"service", "--wake", "--no-reset"}); }, "requires --imei");
  for (auto mode : {"relay-only", "charger", "button"})
    rejects([&] { parse({"service", "--power", mode, "--wake"}); }, "battery and a charger");
  rejects([] { parse({"bridge", "--bus", "fbus", "--wake"}); }, "Unexpected");
}
}  // namespace

int main() {
  try {
    options();
    success();
    safeguards();
    std::cout << "PASS charging-screen FBUS Power timing, mode checks, restart and release\n";
  } catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
