#include "service.hpp"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

namespace dct3 {
namespace {
using Clock = std::chrono::steady_clock;

class FrameReader {
 public:
  void feed(View data) {
    if (data.empty()) return;
    buf_.insert(buf_.end(), data.begin(), data.end());
  }
  // A shutdown can truncate a frame in its length bytes. A subsequent D0
  // burst must not be consumed as the tail of that reply. At 9600 8O1, 48 ms
  // of idle spans over 40 character times. Keep ordinary USB fragments.
  void poll(View data) {
    if (data.empty()) {
      if (++idleReads_ >= 4) clear();
    } else {
      idleReads_ = 0;
      feed(data);
    }
  }
  void clear() { buf_.clear(); idleReads_ = 0; }
  std::optional<MbusParsed> next() {
    for (;;) {
      auto it = std::find(buf_.begin(), buf_.end(), uint8_t(0x1F));
      if (it == buf_.end()) {
        buf_.clear();
        return std::nullopt;
      }
      if (it != buf_.begin()) buf_.erase(buf_.begin(), it);
      if (buf_.size() < 6) return std::nullopt;
      size_t total = 0;
      if (buf_[3] == 0x7F) {
        total = 6;
      } else {
        const size_t len = (size_t(buf_[4]) << 8) | buf_[5];
        total = 6 + len + 2;
      }
      if (total > 4096) {
        buf_.erase(buf_.begin());
        continue;
      }
      if (buf_.size() < total) return std::nullopt;
      View candidate(buf_.data(), total);
      auto parsed = parseMbusFrame(candidate);
      if (!parsed) {
        buf_.erase(buf_.begin());
        continue;
      }
      buf_.erase(buf_.begin(), buf_.begin() + ptrdiff_t(total));
      return parsed;
    }
  }

 private:
  unsigned idleReads_ = 0;
  Bytes buf_;
};

struct MbusRestart : ServiceUnavailable {
  MbusRestart() : ServiceUnavailable("The phone restarted during MBUS service.") {}
};
struct ReplyTimeout : ServiceUnavailable { using ServiceUnavailable::ServiceUnavailable; };
struct WriteRejected : Error { using Error::Error; };

bool startupFrame(const MbusParsed& frame) {
  return frame.src == 0 && frame.dst == 0xff && frame.type == 0xd0;
}

// The handset sends several D0 frames together. Leave the wire quiet before
// starting a request. Never run this drain for a passthrough client.
void finishStartupBurst(ServiceLink& link) {
  for (unsigned i = 0; i < 5 && !link.read(16).empty(); ++i) {}
}

struct ServiceSession {
  ServiceLink& link;
  FrameReader reader;
  uint8_t seq = 0;
  unsigned timeoutMs;
  const std::function<void(const std::string&)>& log;
  uint8_t selector = 0x4F;
  uint8_t advertisedSelector = 0;
  bool answered = false;

  void say(const std::string& text) const {
    if (log) log(text);
  }

  void wake() {
    link.wake();
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
  }

  MbusParsed waitReply(uint8_t expectedType, uint8_t expectedCmd, unsigned overrideMs = 0) {
    const auto deadline = Clock::now() + std::chrono::milliseconds(overrideMs ? overrideMs : timeoutMs);
    for (;;) {
      reader.poll(link.read(12));
      while (auto frame = reader.next()) {
        if (answered && startupFrame(*frame)) throw MbusRestart();
        if (frame->src != 0 || frame->dst != 0x10) continue;  // startup / echo
        if (frame->type == 0x7F) {
          if (frame->seq == seq) answered = true;
          continue;
        }
        if (frame->type != expectedType) continue;
        if (expectedType == 0x40 &&
            (frame->payload.size() < 3 || frame->payload[2] != expectedCmd))
          continue;
        const auto ack = mbusAck(0x00, 0x10, frame->seq);
        link.write(View(ack));
        answered = true;
        seq = frame->seq;
        reader.clear();  // Drop any retransmissions of this reply already buffered.
        return *frame;
      }
      if (Clock::now() >= deadline)
        throw ReplyTimeout(link.relayPowered()
            ? "No MBUS reply. Check the cable and charger relay."
            : "No MBUS reply. Switch the phone on normally and wait for startup before retrying.");
    }
  }

  MbusParsed command(uint8_t cmd, uint8_t sub, bool includeSub, View arg, uint8_t expectCmd,
                     unsigned overrideMs = 0) {
    const auto frame = mbusCommand(cmd, sub, includeSub, arg, seq);
    link.write(View(frame));
    return waitReply(0x40, expectCmd, overrideMs);
  }

  MbusParsed security(uint8_t cmd, View data, View after = {}) {
    const auto frame = mbusSecurity(cmd, data, seq, selector, after);
    link.write(View(frame));
    return waitReply(0x40, uint8_t(cmd + 1));
  }
};

void captureDspVersion(const MbusParsed& reply, ServiceResult& result) {
  if (reply.payload.size() < 5) return;
  if (reply.payload[4] == 0x00) {
    for (size_t i = 5; i < reply.payload.size() && reply.payload[i] && result.romver.size() < 15;
         ++i)
      result.romver.push_back(char(reply.payload[i]));
  } else {
    result.romver = "(unavailable)";
  }
}
}  // namespace

std::string serviceReplyText(View payload, size_t offset) {
  if (payload.size() <= offset) return {};
  std::string text;
  for (size_t i = offset; i < payload.size(); ++i) {
    const uint8_t c = payload[i];
    if (!c) break;
    if (c < 0x20 || c > 0x7e) break;
    text.push_back(char(c));
  }
  while (!text.empty() && text.back() == ' ') text.pop_back();
  return text;
}

bool serviceParseSimlock(View data, std::array<std::string, 4>& locks) {
  if (data.size() < 16) return false;
  const uint8_t types = data[0];
  const uint8_t closed = data[1];
  const View info = data.subspan(4, 12);
  static constexpr std::array<uint8_t, 4> lengths = {5, 10, 4, 4};
  static constexpr std::array<uint8_t, 4> positions = {0, 5, 16, 20};
  static constexpr std::array<uint8_t, 4> indices = {0, 3, 1, 2};
  std::array<std::string, 4> values{};
  for (size_t i = 0; i < lengths.size(); ++i) {
    auto& dst = values[indices[i]];
    for (uint8_t j = 0; j < lengths[i]; ++j) {
      const uint8_t bit = uint8_t(positions[i] + j);
      const uint8_t b = info[bit >> 1];
      const uint8_t nibble = (bit & 1u) ? uint8_t(b & 0x0fu) : uint8_t(b >> 4);
      dst.push_back("0123456789ABCDEF"[nibble]);
    }
  }
  for (size_t i = 0; i < 4; ++i) {
    const bool open = !(closed & (1u << i));
    const bool user = types & (1u << i);
    locks[i] = std::string(user ? "user" : "factory") + " " +
               (open ? "open" : "closed") + " " + values[i];
  }
  return true;
}

namespace {
uint8_t selectorOf(const MbusParsed& reply) {
  return reply.payload.size() >= 6 ? reply.payload[5] : 0;
}

void runPrologue(ServiceSession& s, ServiceResult& result,
                 const std::function<void(const std::string&)>& say) {
  say("Service prologue");
  // DCT3 firmware enables its MBUS receiver after a low/break-like wake
  // sequence. Sending a few zero bytes at 9600-8O1 produces that pattern
  // without leaving the line stuck low; the phone ignores them until 0x1F.
  s.wake();
  try {
    const auto enable = s.command(0x64, 0x01, true, {}, 0x64, std::min(s.timeoutMs, 1500u));
    s.advertisedSelector = selectorOf(enable);
  } catch (const ReplyTimeout&) {
    say("No reply to enable extended commands. Continuing with service mode.");
  }
  const auto helloFrame = mbusCommand(0x64, 0x02, true, {}, s.seq);
  MbusParsed hello;
  for (unsigned attempt = 0;; ++attempt) {
    s.link.write(View(helloFrame));
    try {
      hello = s.waitReply(0x40, 0x64);
      break;
    } catch (const ReplyTimeout&) {
      if (attempt + 1 >= 3) throw;
      say("No reply to service wake-up, retrying");
      std::this_thread::sleep_for(std::chrono::milliseconds(150));
    }
  }
  // The 64/01 and 64/02 replies advertise the security-record selector in
  // byte 5: 0x4F on older DCT3 firmware, 0x57 on the 8210 v5.31 security
  // path, 0x7E on the 5210 v5.40 path and 0x75 on the 8250 v6.04 path.
  // Prefer the 64/02 value when present and fall back to 64/01.
  const uint8_t helloSelector = selectorOf(hello);
  if (helloSelector) s.advertisedSelector = helloSelector;
  if (s.advertisedSelector) s.selector = s.advertisedSelector;
  result.selector = s.selector;
  say("Service record selector 0x" + hex(s.selector, 2));
  if (s.selector == 0x57) {
    // Matches the physical EepromTools run on 8210 v5.31.
    const std::array<uint8_t, 6> cmds = {0xC8, 0xC8, 0x66, 0xCC, 0xCA, 0xC8};
    const std::array<uint8_t, 6> subs = {0x10, 0x12, 0x00, 0x01, 0x01, 0x09};
    const std::array<bool, 6> withSub = {true, true, false, true, true, true};
    for (size_t i = 0; i < cmds.size(); ++i) {
      const auto reply = s.command(cmds[i], subs[i], withSub[i], {}, cmds[i]);
      if (cmds[i] == 0xC8 && subs[i] == 0x09) captureDspVersion(reply, result);
    }
  } else {
    // NokTool/Rolis handshake used by the older 0x4F security-record path.
    const auto d1 = mbusPrologue(1, s.seq);
    s.link.write(View(d1));
    (void)s.waitReply(0xD2, 0x00);
    const std::array<uint8_t, 4> cmds = {0xC8, 0x66, 0xCC, 0x6E};
    const std::array<uint8_t, 4> subs = {0x09, 0x00, 0x01, 0x01};
    const std::array<bool, 4> withSub = {true, false, true, true};
    for (size_t i = 0; i < cmds.size(); ++i) {
      const auto reply = s.command(cmds[i], subs[i], withSub[i], {}, cmds[i]);
      if (cmds[i] == 0xC8 && subs[i] == 0x09) captureDspVersion(reply, result);
    }
  }
}

void readMsid(ServiceSession& s, ServiceResult& result, const ProvisionIdentity* expected,
              const std::function<void(const std::string&)>& say) {
  say("Read MSID (B4)");
  auto msidReply = s.security(0xB4, {});
  if (msidReply.payload.size() >= 5 + 13 && msidReply.payload[3] == 1 &&
      msidReply.payload[4] == s.selector) {
    std::copy(msidReply.payload.begin() + 5, msidReply.payload.begin() + 18,
              result.msid.begin());
    decodeMsid(View(result.msid), result.flashCrc, result.cobba, result.hash);
    result.haveMsid = true;
    if (expected) {
      std::array<uint8_t, 4> wantCrc{}, wantCobba{}, wantHash{};
      decodeMsid(View(expected->msid), wantCrc, wantCobba, wantHash);
      // The hash field is free data zeroed out of the FLASH-ID record;
      // the COBBA serial and flash seed are what bind the identity.
      result.msidMatched = result.flashCrc == wantCrc && result.cobba == wantCobba;
      if (!result.msidMatched) {
        say("WARNING: Phone reports MSID " + encode(View(result.msid)) +
            " but records are bound to COBBA " + encode(View(wantCobba.data(), 4)) +
            " / flash seed " + encode(View(wantCrc.data(), 4)));
      } else if (result.hash != wantHash) {
        say("MSID hash byte differs (free field; COBBA and flash seed match)");
      }
    }
  } else {
    say("WARNING: phone returned an invalid B5 reply (" +
        std::to_string(msidReply.payload.size()) + " bytes); MSID not available");
  }
}

void readImei(ServiceSession& s, ServiceResult& result) {
  auto verify = s.command(0x66, 0x00, false, {}, 0x66);
  if (verify.payload.size() >= 4 + 15)
    result.imei15.assign(reinterpret_cast<const char*>(verify.payload.data() + 4), 15);
}

void readOriginalImei(ServiceSession& s, ServiceResult& result) {
  const auto reply = s.command(0xCC, 0x01, true, {}, 0xCC);
  if (reply.payload.size() >= 5 + 15) {
    result.originalImei.assign(reinterpret_cast<const char*>(reply.payload.data() + 5), 15);
  }
}

// Only the identity reader can resume on a new boot. A provision, reset or
// power-down must never replay its last request after a lost reply.
class IdentityReader {
 public:
  IdentityReader(ServiceSession& session, ServiceResult& result, const ServiceOptions& options)
      : s(session), out(result), options(options) {}

  void run() {
    const auto say = [&](const std::string& text) { s.say(text); };
    try {
      runPrologue(s, out, say);
    } catch (const MbusRestart&) {
      restarted();
    }
    read("MSID", [&] { readMsid(s, out, nullptr, say); });
    s.say("Read IMEI (66)");
    read("IMEI", [&] { readImei(s, out); });
    s.say("Read original IMEI (CC/01)");
    read("original IMEI", [&] { readOriginalImei(s, out); });
    if (out.romver.empty()) {
      read("internal DSP", [&] { captureDspVersion(query(0xc8, 0x09), out); }, true);
    } else {
      ++step;
    }
    if (!out.romver.empty()) s.say("DSP internal " + out.romver);
    for (const auto& field : fields) {
      read(field.name, [&] {
        const auto reply = query(field.cmd, field.sub);
        auto value = serviceReplyText(reply.payload, 5);
        if (value.empty()) return;
        out.*field.member = value;
        s.say(std::string(field.name) + " " + value);
      }, true);
    }
    read("SIMlock", [&] {
      const auto reply = query(0x8a, 0);
      if (reply.payload.size() < 21 ||
          !serviceParseSimlock(View(reply.payload).subspan(5, 16), out.simlock)) return;
      out.haveSimlock = true;
      for (size_t i = 0; i < out.simlock.size(); ++i)
        s.say("SIMlock " + std::to_string(i + 1) + " " + out.simlock[i]);
    }, true);
    if (out.restarts) {
      // Do not persist a record assembled from different handsets or firmware.
      ServiceResult check;
      read("confirm handset", [&] { readMsid(s, check, nullptr, say); });
      // As in readMsid, the free hash in the raw reply can vary across boots.
      if (!out.haveMsid || !check.haveMsid)
        throw ServiceUnavailable("The phone restarted before confirming its identity.");
      require(out.cobba == check.cobba && out.hasCobba() &&
                  out.flashCrc == check.flashCrc,
              "COBBA or flash seed missing or changed across restarts. Read again on battery power.");
      s.say("Confirmed the same COBBA and flash seed across " +
            quantity(out.restarts, "phone restart") + ".");
      if (out.hash != check.hash) s.say("The free MSID hash changed during startup.");
    }
    out.verified = !out.imei15.empty();
    if (options.progress) options.progress("Read identity", total, total);
  }

 private:
  struct Field {
    uint8_t cmd, sub;
    const char* name;
    std::string ServiceResult::*member;
  };
  static constexpr Field fields[] = {
      {0xc8, 0x10, "Software version", &ServiceResult::softwareVersion},
      {0xca, 0x01, "Product code", &ServiceResult::productCode},
      {0xc8, 0x12, "Language pack", &ServiceResult::languagePack},
      {0xc8, 0x02, "MCU checksum", &ServiceResult::mcuChecksum},
      {0xc8, 0x0c, "ASIC", &ServiceResult::asicVersion},
      {0xc8, 0x0d, "COBBA", &ServiceResult::cobbaVersion},
      {0xc8, 0x03, "DSP external", &ServiceResult::dspExternal},
      {0x6e, 0x01, "Security code", &ServiceResult::securityCode},
      {0xca, 0x02, "Order number", &ServiceResult::orderNumber},
      {0xca, 0x03, "Product serial", &ServiceResult::productSerial},
      {0xca, 0x04, "Basic product code", &ServiceResult::basicProductCode},
      {0xcc, 0x02, "Manufacture month", &ServiceResult::manufactureMonth},
      {0xcc, 0x04, "Purchase date", &ServiceResult::purchaseDate},
  };
  static constexpr uint32_t total = std::size(fields) + 6;
  ServiceSession& s;
  ServiceResult& out;
  const ServiceOptions& options;
  uint32_t step = 0;
  bool needEnable = false;

  MbusParsed query(uint8_t cmd, uint8_t sub) {
    return s.command(cmd, sub, true, {}, cmd, std::min(s.timeoutMs, 800u));
  }

  void restarted() {
    if (s.link.power() != Power::RelayOnly) throw MbusRestart();
    ++out.restarts;
    if (out.restarts == 1)
      s.say("Phone restarted. Continuing read-only queries after each MBUS startup.");
    needEnable = true;
  }

  void enable() {
    s.reader.clear();
    s.answered = false;
    s.seq = 0;
    finishStartupBurst(s.link);
    s.wake();
    // On short charger boots 64/02 can outlast the boot. 64/01 alone
    // enables the read commands and advertises the security record selector.
    const auto reply = s.command(0x64, 0x01, true, {}, 0x64, std::min(s.timeoutMs, 1500u));
    const auto selector = selectorOf(reply);
    require(selector && (!s.advertisedSelector || s.advertisedSelector == selector),
            "Service record selector changed or was missing after the phone restarted.");
    s.advertisedSelector = s.selector = out.selector = selector;
    needEnable = false;
  }

  template <class Query>
  void read(const char* name, Query request, bool optional = false) {
    if (options.progress) options.progress(std::string("Reading ") + name, step, total);
    ++step;
    for (unsigned attempt = 0; ; ++attempt) {
      try {
        if (needEnable) enable();
        request();
        return;
      } catch (const MbusRestart&) {
        restarted();
        if (attempt < 2) continue;
        if (!optional || out.restarts > total * 2)
          throw ServiceUnavailable(std::string("Phone repeatedly restarted before reading ") +
                                   name + ".");
        return;
      } catch (const ReplyTimeout&) {
        if (!optional || needEnable) throw;
        ++s.seq;
        return;
      }
    }
  }
};

void writeOriginalImei(ServiceSession& s, std::string_view imei15,
                       const std::function<void(const std::string&)>& say) {
  require(imei15.size() == 15, "Original IMEI must have 15 digits");
  std::array<uint8_t, 15> data{};
  for (size_t i = 0; i < data.size(); ++i) {
    require(imei15[i] >= '0' && imei15[i] <= '9', "Original IMEI must have 15 digits");
    data[i] = uint8_t(imei15[i] - '0');
  }
  say("Write original IMEI (CD/01)");
  const auto reply = s.command(0xCD, 0x01, true, View(data), 0xCD);
  require(reply.payload.size() >= 3 && reply.payload[2] == 0xCD,
          "Malformed original IMEI write reply");
}

void requireSecurityAck(const MbusParsed& reply, uint8_t expectedCmd, uint8_t selector,
                        const char* what) {
  require(reply.payload.size() >= 4 && reply.payload[2] == expectedCmd,
          std::string("Malformed ") + what + " reply");
  if (reply.payload[3] != 0x01)
    throw WriteRejected(std::string("Phone rejected ") + what + " (status 0x" +
                        hex(reply.payload[3], 2) + ")");
  require(reply.payload.size() >= 6 && reply.payload[4] == selector,
          std::string("Phone rejected ") + what + " (selector 0x" +
              hex(reply.payload.size() >= 5 ? reply.payload[4] : 0, 2) + ", expected 0x" +
              hex(selector, 2) + ")");
}

Bytes parseBusLine(const std::string& line, const char* prefix) {
  require(line == prefix || line.starts_with(std::string(prefix) + " "),
          "Unexpected bridge reply");
  std::string hex;
  for (size_t i = strlen(prefix); i < line.size(); ++i) {
    if (line[i] == ' ') continue;
    require((line[i] >= '0' && line[i] <= '9') || (line[i] >= 'a' && line[i] <= 'f') ||
                (line[i] >= 'A' && line[i] <= 'F'),
            "Malformed service bus hex reply");
    hex.push_back(line[i]);
  }
  return decode(hex);
}
void serviceWriteAndVerify(ServiceSession& s, const ProvisionIdentity* id,
                           std::string_view expectedImei, const ServiceOptions& options,
                           ServiceResult& result,
                           const std::function<void(const std::string&)>& say) {
  bool legacyImeiTried = false;
  auto writeLegacyImei = [&] {
    if (legacyImeiTried || s.selector != 0x4F) return;
    legacyImeiTried = true;
    say("Write legacy IMEI (67)");
    std::array<uint8_t, 15> data{};
    for (size_t i = 0; i < data.size(); ++i)
      data[i] = uint8_t(expectedImei[i] - '0');
    const auto reply = s.command(0x67, 0x00, false, View(data), 0x67);
    require(reply.payload.size() >= 3 && reply.payload[2] == 0x67,
            "Malformed legacy IMEI write reply");
  };
  if (!options.verifyOnly) {
    require(id != nullptr, "Internal provisioning identity missing");
    auto settle = [&] {
      if (options.settleMs) std::this_thread::sleep_for(std::chrono::milliseconds(options.settleMs));
    };
    auto writeSimlock = [&] {
      say("Write SIMlock (BA)");
      std::array<uint8_t, 24> data{};
      std::copy(id->lock1.begin(), id->lock1.end(), data.begin());
      const auto lock2 = id->algo == AlgoRom6
                             ? encodeRom6Lock2(id->algo, View(id->cobba.data(), id->cobba.size()))
                             : id->lock2;
      if (s.selector != 0x75) {
        // The 0x4F/0x57/0x7E and other extended-command selectors write the
        // 10 DCT3 SIMlock/pair slots as <24-byte pair> <checksum> ff
        // <slot 1..10>. The shorter single BA frame is rejected by newer
        // builds with status 0. ROM6 firmware expects the canonical ROM6
        // Lock2 form (byte 8 set); the generic form is SIM-locked.
        std::copy(lock2.begin(), lock2.end(), data.begin() + 12);
        for (uint8_t slot = 1; slot <= 10; ++slot) {
          const std::array<uint8_t, 2> suffix = {0xFF, slot};
          const auto reply = s.security(0xBA, View(data), View(suffix));
          requireSecurityAck(reply, 0xBB, s.selector, "SIMlock write");
        }
      } else {
        // The 8250 v6.04 service exchange uses the trailing 0xFF after the
        // checksum; a second plain frame is rejected as a duplicate.
        std::copy(lock2.begin(), lock2.end(), data.begin() + 12);
        const std::array<uint8_t, 1> suffix = {0xFF};
        const auto reply = s.security(0xBA, View(data), View(suffix));
        requireSecurityAck(reply, 0xBB, s.selector, "SIMlock write");
      }
      settle();
    };
    auto writeImei = [&] {
      say("Write IMEI (B6)");
      std::array<uint8_t, 20> data{};
      std::copy(id->imei.begin(), id->imei.end(), data.begin());
      std::copy(id->imeiBcd.begin(), id->imeiBcd.end(), data.begin() + 12);
      // EepromTools' 0x57 B6 frame uses 0x73 in the trailing data byte;
      // the firmware keeps the BCD pad as 0xFF in the identity block.
      data[19] = s.selector == 0x57 ? 0x73 : 0xFF;
      auto sendB6 = [&] {
        if (s.selector == 0x75) {
          // The 8250 v6.04 (NSM-3D) service exchange appends 0xFF after the
          // security-record checksum on B6; the shorter frame does not commit.
          const std::array<uint8_t, 1> suffix = {0xFF};
          const auto reply = s.security(0xB6, View(data), View(suffix));
          requireSecurityAck(reply, 0xB7, s.selector, "IMEI write");
        } else {
          const auto reply = s.security(0xB6, View(data));
          requireSecurityAck(reply, 0xB7, s.selector, "IMEI write");
        }
      };
      try {
        sendB6();
      } catch (const WriteRejected&) {
        if (s.selector != 0x4F) throw;
        say("B6 rejected; trying legacy IMEI write (67)");
        writeLegacyImei();
      }
      settle();
    };
    auto writeFaid = [&] {
      say("Write FAID (B8)");
      const auto reply = s.security(0xB8, View(id->faid));
      requireSecurityAck(reply, 0xB9, s.selector, "FAID write");
      settle();
    };
    if (options.writeImei) writeImei();
    if (options.writeFaid) writeFaid();
    if (options.writeSimlock) writeSimlock();
  }

  say("Verify IMEI (66)");
  readImei(s, result);
  if (!options.verifyOnly && options.writeImei && result.imei15 != expectedImei &&
      s.selector == 0x4F && !legacyImeiTried) {
    say("IMEI did not commit via B6; trying legacy IMEI write (67)");
    writeLegacyImei();
    readImei(s, result);
  }
  result.verified = result.imei15 == expectedImei;
  require(result.verified, "Phone did not report the requested IMEI " + std::string(expectedImei) +
                               " (got " + (result.imei15.empty() ? "(none)" : result.imei15) + ")");

  if (!options.verifyOnly && options.writeImei) {
    writeOriginalImei(s, expectedImei, say);
    say("Verify original IMEI (CC/01)");
    readOriginalImei(s, result);
    result.originalVerified = result.originalImei == expectedImei;
    require(result.originalVerified,
            "Phone did not report the requested original IMEI " + std::string(expectedImei) +
                " (got " + (result.originalImei.empty() ? "(none)" : result.originalImei) + ")");
  }

  if (!options.verifyOnly && options.resetSettings) {
    say("Reset UI settings (65/08)");
    const std::array<uint8_t, 1> arg = {0x00};
    const auto frame = mbusCommand(0x65, 0x08, true, View(arg), s.seq);
    s.link.write(View(frame));
    result.resetSent = true;
  }
}
}  // namespace

ServiceResult runServiceProvision(ServiceLink& link, const ProvisionIdentity& id,
                                  const ServiceOptions& options,
                                  const std::function<void(const std::string&)>& log) {
  ServiceSession s{link, {}, 0, options.timeoutMs, log};
  auto say = [&](const std::string& text) {
    if (log) log(text);
  };
  ServiceResult result;
  runPrologue(s, result, say);
  readMsid(s, result, &id, say);
  serviceWriteAndVerify(s, &id, id.imei15, options, result, say);
  return result;
}

ServiceResult runServiceProvision(ServiceLink& link, const Model& model, std::string_view imei,
                                  std::optional<View> cobbaOverride,
                                  std::optional<View> flashCrcOverride,
                                  std::optional<View> hashOverride, const ServiceOptions& options,
                                  const std::function<void(const std::string&)>& log) {
  std::string imei14, imei15;
  require(parseImei(imei, imei14, imei15), "IMEI must be 14 or 15 digits with valid Luhn");
  ServiceSession s{link, {}, 0, options.timeoutMs, log};
  auto say = [&](const std::string& text) {
    if (log) log(text);
  };
  ServiceResult result;
  runPrologue(s, result, say);
  readMsid(s, result, nullptr, say);
  if (!options.verifyOnly) {
    require(result.haveMsid || (cobbaOverride && flashCrcOverride),
            "Handset did not report a full MSID; supply --cobba and --flash-crc");
    std::array<uint8_t, 4> cobba = result.cobba;
    std::array<uint8_t, 4> flashCrc = result.flashCrc;
    std::array<uint8_t, 4> hash = result.hash;
    bool haveCobba = result.haveMsid, haveCrc = result.haveMsid, haveHash = result.haveMsid;
    auto overrideField = [&](std::optional<View> value, std::array<uint8_t, 4>& dst, bool& have,
                             const char* name, bool allowFreeMismatch) {
      if (!value) return;
      require(value->size() == 4, std::string(name) + " must be four bytes");
      if (have && !allowFreeMismatch && !std::equal(value->begin(), value->end(), dst.begin())) {
        throw Error(std::string(name) + " " + encode(*value) +
                    " does not match the handset-reported " + name + " " +
                    encode(View(dst.data(), dst.size())));
      }
      if (!have || allowFreeMismatch) {
        std::copy(value->begin(), value->end(), dst.begin());
        have = true;
      }
    };
    overrideField(cobbaOverride, cobba, haveCobba, "COBBA", false);
    overrideField(flashCrcOverride, flashCrc, haveCrc, "flash CRC", false);
    overrideField(hashOverride, hash, haveHash, "MSID hash", true);
    require(haveCobba, "Handset did not report COBBA; supply --cobba");
    require(haveCrc, "Handset did not report a flash seed; supply --flash-crc");
    std::optional<View> hashView;
    if (haveHash) hashView = View(hash.data(), hash.size());
    auto id = buildIdentity(model, imei, View(cobba.data(), cobba.size()),
                            View(flashCrc.data(), flashCrc.size()), hashView, false);
    result.cobba = cobba;
    result.flashCrc = flashCrc;
    result.hash = hash;
    serviceWriteAndVerify(s, &id, imei15, options, result, say);
  } else {
    serviceWriteAndVerify(s, nullptr, imei15, options, result, say);
  }
  return result;
}

ServiceResult readServiceIdentity(ServiceLink& link, const ServiceOptions& options,
                                  const std::function<void(const std::string&)>& log) {
  ServiceSession s{link, {}, 0, options.timeoutMs, log};
  ServiceResult result;
  IdentityReader(s, result, options).run();
  return result;
}

ServiceResult runServicePowerDown(ServiceLink& link, const ServiceOptions& options,
                                  const std::function<void(const std::string&)>& log) {
  ServiceSession s{link, {}, 0, options.timeoutMs, log};
  auto say = [&](const std::string& text) {
    if (log) log(text);
  };
  ServiceResult result;
  try {
    runPrologue(s, result, say);
  } catch (const ServiceUnavailable& e) {
    say(std::string("No MBUS service reply before power down: ") + e.what());
    return result;
  }
  say("Power down (CE/1D 00 04 00 00)");
  const std::array<uint8_t, 4> arg = {0x00, 0x04, 0x00, 0x00};
  const auto frame = mbusCommand(0xCE, 0x1D, true, View(arg), s.seq);
  s.link.write(View(frame));
  // The handset may switch off before replying. Do not require a reply.
  (void)s.link.read(300);
  result.powerDownSent = true;
  return result;
}

BridgeServiceLink::BridgeServiceLink(Link& link, ServiceBus bus, Power power)
    : link_(link), bus_(bus), power_(power) {
  const bool mbus = bus_ == ServiceBus::Mbus;
  const bool dsp = bus_ == ServiceBus::Dsp5510;
  const bool charger = usesRelay(power);
  require(!dsp || !charger, "5510 music DSP requires charger off");
  std::string command = mbus ? "mbus open" : "fbus open";
  if (dsp) command += " 5510-dsp";
  if (charger) command += " charger";
  const std::string prefix = mbus ? "MBUS OPEN" : "FBUS OPEN";
  const auto expected = prefix + (charger ? " gpio21=1" : " gpio21=0") +
                        (dsp ? " 5510-dsp" : "");
  link_.command(command);
  std::string reply;
  try {
    reply = link_.line(3000);
  } catch (...) {
    // A lost acknowledgement may have left the relay on. A constructor
    // that throws never gets its destructor.
    try { link_.command("off"); } catch (...) {}
    throw;
  }
  open_ = reply.starts_with(prefix);
  if (reply != expected) {
    if (open_) close();
    if (dsp)
      throw Error("The station did not confirm swapped TX/RX. Update the ESP32 firmware "
                  "and check that the bus is free.");
    throw Error("Expected " + expected + ". Station replied " + reply +
                ". Check the relay and service cable.");
  }
}

void BridgeServiceLink::waitForBoot(const Observer& obs) {
  cancelled_ = obs.cancelled;
  obs.checkpoint();
  if (!usesRelay(power_)) return;
  obs.say(power_ == Power::DualRelay
              ? "Battery and charger connected. Waiting for the phone to start."
              : "Charger relay on. Waiting for the phone to start.");
  obs.powerPrompt(PowerPrompt::StartingService);
  // MBUS can idle high long before the firmware is listening. Use the
  // phone's checksummed startup broadcast, with a bounded fallback for
  // handsets that do not broadcast. Do not consume a passthrough client's data.
  if (bus_ == ServiceBus::Mbus) {
    FrameReader startup;
    bool ready = false;
    for (unsigned i = 0; i < 40 && !ready; ++i) {
      obs.checkpoint();
      startup.feed(transfer({}, 20));
      while (const auto frame = startup.next())
        if (startupFrame(*frame)) ready = true;
    }
    if (ready) {
      finishStartupBurst(*this);
      obs.say("MBUS startup broadcast received.");
    }
  } else {
    // On a battery-fitted 8210, FBUS broadcasts well before it answers
    // D1. Drain the boot traffic without mistaking it for a new restart.
    // Keep Stop responsive and never send an early version query.
    const unsigned settle = power_ == Power::RelayOnly ? 800 : 3000;
    for (unsigned elapsed = 0; elapsed < settle; elapsed += 100) {
      obs.checkpoint();
      (void)transfer({}, 100);
    }
  }
  obs.checkpoint();
  obs.powerPrompt(PowerPrompt::None);
}

BridgeServiceLink::~BridgeServiceLink() {
  try {
    close();
  } catch (...) {
  }
}

void BridgeServiceLink::close() {
  if (!open_) return;
  const bool mbus = bus_ == ServiceBus::Mbus;
  open_ = false;
  try {
    link_.command(mbus ? "mbus close" : "fbus close");
    const auto reply = link_.line(2000);
    require(reply == (mbus ? "MBUS CLOSED gpio21=0" : "FBUS CLOSED gpio21=0"),
            "The station did not confirm closing the bus and releasing the charger relay.");
  } catch (...) {
    try { link_.command("off"); } catch (...) {}
    throw;
  }
}

Bytes BridgeServiceLink::transfer(View tx, unsigned waitMs) {
  require(open_, "The service bus is closed");
  require(tx.size() <= 256 && waitMs <= 2000, "Service transaction exceeds station limits");
  const bool fb = bus_ != ServiceBus::Mbus;
  std::string command = fb ? "fbus " : "mbus ";
  command += tx.empty() ? "read " : "xact " + encode(tx) + " ";
  link_.command(command + std::to_string(waitMs));
  // The ESP32 prints up to 512 bytes as space-separated hex after MBUS or FBUS.
  const auto reply = link_.line(waitMs + 3000, 4 + 3 * 512 + 1);
  auto bytes = parseBusLine(reply, fb ? "FBUS" : "MBUS");
  require(bytes.size() <= 512, "Oversized service reply");
  return bytes;
}

void BridgeServiceLink::write(View data) {
  if (std::getenv("DCT3_SERVICE_TRACE")) fprintf(stderr, "TX %s\n", encode(data).c_str());
  const bool ack = data.size() >= 4 && data[3] == 0x7F;
  // Read the first bytes promptly. The frame readers reassemble the rest
  // across polls. Waiting for a long fixed receive window here delays the
  // ACK beyond the brief startup interval on a relay-powered handset.
  const auto reply = transfer(data, ack ? 4 : 12);
  if (std::getenv("DCT3_SERVICE_TRACE")) fprintf(stderr, "RX %s\n", encode(reply).c_str());
  // An ACK has no command reply. Echoes and duplicate retransmissions
  // can arrive while the handset waits for the ACK.
  if (!ack) append(pending_, reply);
}

void BridgeServiceLink::wake() {
  if (bus_ == ServiceBus::Mbus) append(pending_, transfer(Bytes(8, 0), 10));
}

Bytes BridgeServiceLink::read(unsigned timeoutMs) {
  if (!pending_.empty()) {
    Bytes result;
    result.swap(pending_);
    return result;
  }
  require(!cancelled_ || !cancelled_(), "Stopped at a transaction boundary");
  const auto reply = transfer({}, timeoutMs);
  if (std::getenv("DCT3_SERVICE_TRACE")) fprintf(stderr, "RX %s\n", encode(reply).c_str());
  return reply;
}
}  // namespace dct3
