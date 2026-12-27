#include "fbus_wake.hpp"
#include "service.hpp"

namespace dct3 {
namespace fbus {
using namespace std::chrono_literals;
namespace {
constexpr uint8_t Status = 0x04, Keypad = 0x0c, PowerKey = 0x0d;
constexpr auto KeyHold = 1350ms;

Bytes key(bool down) {
  const std::array<uint8_t, 7> command = {0, 1, 0, 0x42, uint8_t(down ? 1 : 2), PowerKey, 1};
  return request(Keypad, command, down ? 0x41 : 0x42);
}
}  // namespace

ChargingWake::ChargingWake(Time start) : due_(start + 6s), beaconLimit_(due_) {}

unsigned ChargingWake::pollMs(Time now) const {
  if (now >= due_) return 0;
  auto left = std::chrono::ceil<std::chrono::milliseconds>(due_ - now);
  return unsigned(std::min(left, 80ms).count());
}

Bytes ChargingWake::release(Time now) {
  require(holdingKey(), "No FBUS Power key to release.");
  phase_ = Phase::Released;
  // The phone may restart during the hold, losing the release reply.
  due_ = now + (restarted_ ? 120ms : 5000ms);
  return key(false);
}

Bytes ChargingWake::step(Time now, View received, const Observer& obs) {
  reader_.feed(received);
  // Incoming traffic must never extend a key hold.
  if (holdingKey() && now >= due_) return release(now);
  // A retransmitting phone must not keep us acknowledging an old status
  // indefinitely or turn it into a Power press much later.
  if (phase_ == Phase::BeforePress && now > due_ + 500ms)
    throw ServiceUnavailable("FBUS status is stale. No key sent.");
  if (phase_ == Phase::BeforePress && mode_ != 4)
    throw ServiceUnavailable("Phone reported mode " + std::to_string(mode_) +
                             ". Wake requires charging mode 4. No key sent.");
  while (auto frame = reader_.next()) {
    if (frame->src != Phone) continue;
    const auto& body = frame->body;
    if (frame->dst == 0xff && frame->type == 0xd0 && body.size() == 3 &&
        body[0] == 1 && body[1] == 1 && body[2] == 0xe0) {
      if (phase_ == Phase::Beacon || phase_ == Phase::Settle) {
        if (now > beaconLimit_)
          throw ServiceUnavailable("Repeated FBUS startup beacons. No key sent.");
        phase_ = Phase::Settle;
        due_ = now + 4s;
        obs.say("FBUS startup beacon received. Waiting four seconds for phone status.");
      } else if (holdingKey() || phase_ == Phase::Released) {
        if (!restarted_) {
          restarted_ = true;
          if (phase_ == Phase::Released) due_ = now + 120ms;
          obs.say("Second FBUS startup beacon received.");
        }
      } else {
        throw ServiceUnavailable("The phone restarted during the status check. No key sent.");
      }
      continue;
    }
    if (frame->dst != Pc) continue;
    if (phase_ == Phase::Status && frame->type == Ack && body.size() == 2 &&
        body[0] == Status && body[1] == 0) {
      statusAck_ = true;
      continue;
    }
    // An operation, one value byte and the single-frame sequence trailer.
    if (body.size() < 7 || !singleFragment(body) || body[2] != 0) continue;
    if ((phase_ == Phase::Status || phase_ == Phase::BeforePress) && statusAck_ &&
        frame->type == Status && body[3] == 0x02) {
      if (phase_ == Phase::Status) {
        due_ = now + 150ms;
        phase_ = Phase::BeforePress;
      }
      mode_ = body[4];
      return acknowledge(Status, body.back());
    }
    if ((holdingKey() || phase_ == Phase::Released) &&
        frame->type == Keypad && body[3] == 0x43) {
      if (!keyReply_ && holdingKey() && body[4] == 1) {
        keyReply_ = true;
        obs.say("FBUS keypad accepted Power.");
      }
      if (now < due_) return acknowledge(Keypad, body.back());
    }
  }
  if (now < due_) return {};
  switch (phase_) {
    case Phase::Beacon:
      throw ServiceUnavailable("No FBUS startup beacon. Check the battery, charger relay and "
                               "service cable. Start with the phone off. No key sent.");
    case Phase::Settle:
      phase_ = Phase::Status;
      due_ = now + 2s;
      obs.say("Checking charging mode over FBUS (04/01).");
      return request(Status, std::array<uint8_t, 4>{0, 1, 0, 1}, 0x60);
    case Phase::Status:
      throw ServiceUnavailable("No confirmed FBUS phone status (04/02). No key sent.");
    case Phase::BeforePress:
      obs.checkpoint();
      if (reader_.buffered())
        throw ServiceUnavailable("Incomplete FBUS frame after phone status. No key sent.");
      obs.say("Charging mode 4 confirmed. Holding the FBUS Power key for 1.35 seconds.");
      phase_ = Phase::Holding;
      due_ = now + KeyHold;
      return key(true);
    case Phase::Released:
      if (!restarted_)
        throw ServiceUnavailable("Power released. No second FBUS startup beacon. "
                                 "Check the phone display before retrying.");
      phase_ = Phase::Done;
      break;
    case Phase::Holding:
    case Phase::Done:
      break;
  }
  return {};
}
}  // namespace fbus

void wakeChargingPhone(Link& port, Power power, const Observer& obs) {
  requireWakePower(power);
  require(power != Power::DualRelay || obs.cancelled,
          "Dual relay wake requires a Stop control to release both supplies.");
  obs.checkpoint();
  obs.say(serviceStartHint(power));
  BridgeServiceLink phone(port, ServiceBus::Fbus, power);
  // The ordinary service startup delay drains D0. Wake needs that first
  // frame and every subsequent RX window, including the one on a PC ACK.
  using Clock = fbus::ChargingWake::Clock;
  fbus::ChargingWake wake(Clock::now());
  obs.say("FBUS 115200 8N1. Waiting for the phone startup beacon.");
  try {
    Bytes incoming;
    while (!wake.finished()) {
      obs.checkpoint();
      const auto tx = wake.step(Clock::now(), incoming, obs);
      if (wake.finished()) break;
      const auto wait = tx.empty() ? wake.pollMs(Clock::now()) : tx[3] == fbus::Ack ? 4u : 12u;
      incoming = phone.transfer(tx, wait);
    }
  } catch (...) {
    // Stop or a lost USB reply after key-down must still attempt key-up.
    // Never repeat either edge, even when the handset restarts mid-hold.
    if (wake.holdingKey()) {
      try {
        phone.transfer(wake.release(Clock::now()), 12);
      } catch (const Error& e) {
        obs.say(std::string("WARNING: Could not send Power release. ") + e.what());
      }
    }
    phone.close();
    throw;
  }
  obs.say("FBUS restart observed. Check the display for normal startup.");
  if (power == Power::DualRelay) {
    obs.say("The battery and charger remain connected.");
    obs.powerPrompt(PowerPrompt::HoldingPower);
    while (!obs.stopping()) (void)phone.transfer({}, 100);
    obs.powerPrompt(PowerPrompt::None);
  }
  phone.close();
  obs.say(relayReleased(power));
}
}  // namespace dct3
