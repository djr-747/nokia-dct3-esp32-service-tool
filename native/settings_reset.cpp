#include "settings_reset.hpp"
#include "fbus_frame.hpp"
#include "mbus_frame.hpp"
#include <chrono>

namespace dct3 {
namespace {
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
constexpr uint8_t Service = 0x40;
constexpr std::array<uint8_t, 5> Reset = {0, 1, 0x65, 0x08, 0};

// Use a fresh reader. A late ACK or a buffered reply from identity verification
// cannot establish that this request was processed.
class ResetReply {
 public:
  ResetReply(ServiceBus bus, uint8_t seq) : fbus_(bus == ServiceBus::Fbus), seq_(seq) {
    require(bus == ServiceBus::Mbus || fbus_, "Settings reset requires MBUS or FBUS.");
  }

  Bytes request() const {
    return fbus_ ? fbus::request(Service, Reset, seq_) : mbusFrame(0, 0x10, Service, Reset, seq_);
  }

  // Return the ACK to send. Preserve the handset's report even if the
  // station disappears while acknowledging it.
  Bytes receive(View data) {
    if (fbus_) {
      fb_.feed(data);
      while (const auto frame = fb_.next()) {
        if (frame->src != fbus::Phone) continue;
        if (frame->dst == 0xff && frame->type == 0xd0) restarted_ = true;
        if (frame->dst != fbus::Pc || restarted_) continue;
        const auto& body = frame->body;
        if (frame->type == fbus::Ack && body.size() == 2 && body[0] == Service &&
            body[1] == (seq_ & 7)) acked_ = true;
        if (acked_ && frame->type == Service && body.size() == 6 &&
            fbus::singleFragment(body) && terminal(View(body).first(4)))
          return fbus::acknowledge(Service, body.back());
      }
    } else {
      mb_.poll(data);
      while (const auto frame = mb_.next()) {
        if (frame->src != 0) continue;
        if (frame->dst == 0xff && frame->type == 0xd0) restarted_ = true;
        if (frame->dst != 0x10 || restarted_) continue;
        if (frame->type == 0x7f && frame->seq == seq_) acked_ = true;
        if (acked_ && frame->type == Service && terminal(frame->payload))
          return mbusAck(0, 0x10, frame->seq);
      }
    }
    return {};
  }

  bool rejected() const { return rejected_; }

  std::string timeout() const {
    if (restarted_) return "The phone restarted before confirming the settings reset.";
    if (acked_) return "Timed out waiting for 65/00. Only the request was acknowledged.";
    return "Timed out waiting for the phone to acknowledge the settings reset.";
  }

 private:
  bool terminal(View data) {
    if (data.size() != 4 || data[0] != 1 || data[1] != 1) return false;
    rejected_ = data[2] == 0xff && data[3] == 0x65;
    return rejected_ || (data[2] == 0x65 && data[3] == 0);
  }
  bool fbus_, acked_ = false, restarted_ = false, rejected_ = false;
  uint8_t seq_;
  fbus::Reader fb_;
  mbus::Reader mb_;
};
}  // namespace

void resetUiSettings(ServiceLink& link, ServiceBus bus, uint8_t seq,
                     const ServiceOptions& options, ServiceResult& result,
                     const std::function<void(const std::string&)>& log) {
  ResetReply reply(bus, seq);
  const auto frame = reply.request();
  if (options.beforeReset) options.beforeReset();
  link.beginSettingsReset();
  const auto deadline = Clock::now() + std::chrono::milliseconds(options.resetTimeoutMs);
  try {
    link.write(frame);
    result.resetSent = true;
    if (log) log("UI settings reset sent (65/08). Waiting for the phone. Keep power connected.");
    for (;;) {
      auto left = std::chrono::ceil<std::chrono::milliseconds>(deadline - Clock::now());
      if (left <= 0ms) {
        result.resetIssue = reply.timeout();
        return;
      }
      const auto chunk = link.read(unsigned(std::min(left, 50ms).count()));
      if (const auto ack = reply.receive(chunk); !ack.empty()) {
        if (reply.rejected()) {
          result.resetRejected = true;
          result.resetIssue = "The phone rejected the settings reset (FF/65).";
        } else {
          result.resetReported = true;
        }
        link.write(ack);
        return;
      }
    }
  } catch (const std::exception& e) {
    // A lost USB transaction can still have delivered 65/08. The identity
    // reads have already succeeded and must not be retried as a new write.
    if (!result.resetIssue.empty()) result.resetIssue += " ";
    result.resetIssue += e.what();
  }
}

std::string ServiceResult::resetSummary() const {
  if (!resetSent && resetIssue.empty()) return {};
  std::string status = resetReported ? "Phone reported UI settings reset (65/00)."
                     : resetSent ? "UI settings reset sent." : "UI settings reset delivery uncertain.";
  if (resetReported && resetIssue.empty()) return status + " Persistence has not been verified.";
  status += " Persistence unconfirmed.";
  if (!resetIssue.empty()) status += " " + resetIssue;
  return status;
}
}  // namespace dct3
