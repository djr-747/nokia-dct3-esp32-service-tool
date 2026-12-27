#pragma once
#include "service.hpp"
#include "fbus_frame.hpp"
#include <thread>
#include <utility>

namespace reset_test {
using namespace dct3;
enum class Scenario {
  Delayed, Rejected, AckOnly, LostTx, Disconnect, Restart, WrongAck,
  LostReplyAck, LostDisable, LostHold, BareAck, InvalidTrailer
};

inline Bytes settingsImage(const Model& model, uint16_t field) {
  const auto base = model.settings - Base;
  Bytes data(model.size(), 0xff);
  const auto header = decode("f0f0fff80001454550524f4d00000005");
  std::copy(header.begin(), header.end(), data.begin() + base);
  data[base + 0x22] = 7;
  data[base + 0x23] = 0;
  const auto entry = base + 0x26 + 0x700;
  data[entry] = 8 << 2;
  data[entry + 2] = uint8_t(field >> 8);
  data[entry + 3] = uint8_t(field);
  unsigned sum = data[entry + 2] + data[entry + 3];
  for (unsigned i = 0; i < 8; ++i) {
    data[entry + 4 + i] = uint8_t(1 + i);
    sum += i + 1;
  }
  data[entry + 1] = uint8_t(sum);
  data[0] = 0x20;
  data[1] = model.config;
  return data;
}

// Exercise both service sessions with the same phone data and save timeline.
// USB tests feed these bytes through a station PTY, without a physical device.
class Phone final : public ServiceLink {
 public:
  Phone(bool fbus, Scenario scenario)
      : fb(fbus), scenario(scenario),
        identity(buildIdentity(modelOf("8210"), "490154208210015", decode("00821042"))) {}

  void write(View wire) override {
    uint8_t type, seq;
    Bytes payload;
    if (fb) {
      fbus::Reader reader;
      reader.feed(wire);
      auto frame = reader.next();
      require(frame && frame->src == fbus::Pc && frame->dst == fbus::Phone,
              "Bad host FBUS frame");
      type = frame->type;
      payload = std::move(frame->body);
      if (type == fbus::Ack) {
        require(payload == Bytes{lastType, uint8_t(lastSeq & 7)}, "Wrong FBUS reply ACK");
        acknowledgeReport();
        return;
      }
      require(payload.size() >= 5 && payload[payload.size() - 2] == 1,
              "Missing FBUS request sequence");
      seq = payload.back();
      require(seq == uint8_t(0x40 | (nextSeq & 7) | (!nextSeq ? 0x20 : 0)),
              "Wrong FBUS request sequence");
      ++nextSeq;
      payload.resize(payload.size() - 2);
    } else {
      if (wire.size() == 8 && wire[0] == 0) return;
      auto frame = parseMbusFrame(wire);
      require(frame && frame->dst == 0 && frame->src == 0x10, "Bad host MBUS frame");
      if (frame->type == 0x7f) {
        require(frame->seq == lastSeq, "Wrong MBUS reply ACK");
        acknowledgeReport();
        return;
      }
      type = frame->type;
      seq = frame->seq;
      payload = std::move(frame->payload);
      append(pending, wire);  // single-wire echo
    }
    require(payload.size() >= 3 && payload[0] == 0 && payload[1] == 1,
            "Unexpected service payload");
    const auto op = payload[2];
    const bool reset = type == 0x40 && op == 0x65;
    const uint8_t ack = uint8_t(seq + (reset && scenario == Scenario::WrongAck ? 1 : 0));
    const uint8_t fbAck = reset && scenario == Scenario::BareAck ? 0x80 : uint8_t(ack & 7);
    append(pending, fb ? fbus::packet(12, 0, 0x7f, Bytes{type, fbAck}) : mbusAck(0x10, 0, ack));
    lastType = type == 0xd1 ? 0xd2 : 0x40;
    lastSeq = fb ? uint8_t(0x40 | (nextSeq & 7)) : uint8_t(seq + 1);
    Bytes body;
    body.reserve(32);
    body = {1, 1, op, 1};
    if (reset) {
      ++resets;
      require(extended && payload == Bytes{0, 1, 0x65, 8, 0}, "Bad reset or already disabled");
      if (scenario == Scenario::LostTx) throw Error("Lost station reply");
      auto stale = reply({1, 1, 0x66, 1});
      append(pending, stale);
      auto corrupt = reply({1, 1, 0x65, 0});
      corrupt.back() ^= 1;
      append(pending, corrupt);
      append(pending, reply({1, 1, 0x65, 8, 0}));
      if (scenario == Scenario::Restart)
        append(pending, fb ? fbus::packet(0xff, 0, 0xd0, Bytes{1, 1, 0xe0})
                           : mbusFrame(0xff, 0, 0xd0, Bytes{1}, 1));
      report = scenario == Scenario::Rejected ? reply({1, 1, 0xff, 0x65})
                                               : reply({1, 1, 0x65, 0});
      if (scenario == Scenario::InvalidTrailer)
        report = fbus::packet(12, 0, 0x40, Bytes{1, 1, 0x65, 0, 1, 0});
      return;
    }
    if (type == 0xd1) body = {1, 0, 0, 3, 0, '6', 0};
    else if (op == 0x64) {
      if (payload.at(3) == 0 && scenario == Scenario::LostDisable)
        throw Error("USB disconnected during FBUS cleanup");
      extended = payload.at(3) != 0;
      body = {1, 1, 0x64, payload[3], 1, 0x4f};
    } else if (op == 0xb4) {
      body = {1, 1, 0xb5, 1, 0x4f};
      append(body, identity.msid);
    } else if (op == 0xb6 || op == 0xb8) {
      ++writes;
      body = {1, 1, uint8_t(op + 1), 1, 0x4f, 0};
    } else if (op == 0x66 || op == 0xcc) {
      if (op == 0xcc) body.push_back(0);
      body.insert(body.end(), identity.imei15.begin(), identity.imei15.end());
      body.push_back(0);
    } else if (op == 0xcd) {
      ++writes;
      body.push_back(0);
    } else if (op != 0x6e && op != 0xc8) throw Error("Unexpected phone service command");
    append(pending, reply(body));
  }

  Bytes read(unsigned ms) override {
    if (!pending.empty()) return std::exchange(pending, {});
    if (!resets) throw Error(std::string(fb ? "FBUS" : "MBUS") +
        " read without a command after reply " + hex(lastType, 2) + " sequence " + hex(lastSeq, 2));
    ++polls;
    if (scenario == Scenario::Disconnect) throw Error("USB disconnected");
    if (scenario == Scenario::AckOnly || report.empty()) {
      std::this_thread::sleep_for(std::chrono::milliseconds(ms));
      return {};
    }
    if (polls < 4) return {};
    if (polls == 4) {
      Bytes start(report.begin(), report.begin() + 5);
      report.erase(report.begin(), report.begin() + 5);
      return start;
    }
    sentReport = true;
    return std::exchange(report, {});
  }

  const bool fb;
  const Scenario scenario;
  ProvisionIdentity identity;
  unsigned polls = 0, writes = 0, resets = 0;
  bool sentReport = false, ackedReport = false, extended = false;
  Bytes pending;

 private:
  void acknowledgeReport() {
    if (!sentReport) return;
    if (scenario == Scenario::LostReplyAck) throw Error("USB disconnected acknowledging report");
    ackedReport = true;
  }

  Bytes reply(Bytes body) const {
    if (!fb) return mbusFrame(0x10, 0, lastType, body, lastSeq);
    body.push_back(1);
    body.push_back(lastSeq);
    return fbus::packet(12, 0, lastType, body);
  }
  uint8_t lastType = 0, lastSeq = 0, nextSeq = 0;
  Bytes report;
};
}  // namespace reset_test
