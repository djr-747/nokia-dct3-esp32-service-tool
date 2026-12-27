#pragma once
#include "fbus_frame.hpp"
#include "link.hpp"

namespace dct3::fbus {
// A single charging-screen wake. Feed every transaction's received bytes,
// including those that arrive while acknowledging a phone reply.
class ChargingWake {
 public:
  using Clock = std::chrono::steady_clock;
  using Time = Clock::time_point;
  explicit ChargingWake(Time start);
  Bytes step(Time now, View received, const Observer& obs);
  unsigned pollMs(Time now) const;
  bool finished() const { return phase_ == Phase::Done; }
  bool holdingKey() const { return phase_ == Phase::Holding; }
  Bytes release(Time now);

 private:
  enum class Phase { Beacon, Settle, Status, BeforePress, Holding, Released, Done };
  Reader reader_;
  Phase phase_ = Phase::Beacon;
  Time due_, beaconLimit_;
  bool statusAck_ = false, restarted_ = false, keyReply_ = false;
  uint8_t mode_ = 0;
};
}  // namespace dct3::fbus
