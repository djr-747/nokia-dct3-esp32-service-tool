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
  void feed(View data) { buf_.insert(buf_.end(), data.begin(), data.end()); }
  void clear() { buf_.clear(); }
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
  Bytes buf_;
};

struct ServiceSession {
  ServiceLink& link;
  FrameReader reader;
  uint8_t seq = 0;
  unsigned timeoutMs;
  std::function<void(const std::string&)> log;
  uint8_t selector = 0x4F;

  MbusParsed waitReply(uint8_t expectedType, uint8_t expectedCmd, unsigned overrideMs = 0) {
    const auto deadline = Clock::now() + std::chrono::milliseconds(overrideMs ? overrideMs : timeoutMs);
    for (;;) {
      auto chunk = link.read(200);
      if (!chunk.empty()) reader.feed(View(chunk));
      while (auto frame = reader.next()) {
        if (frame->dst == 0xFF || frame->dst == 0x00) continue;  // hello / echo
        if (frame->dst != 0x10) continue;
        if (frame->type == 0x7F) continue;  // command ACK
        if (frame->type != expectedType) continue;
        if (expectedType == 0x40 &&
            (frame->payload.size() < 3 || frame->payload[2] != expectedCmd))
          continue;
        const auto ack = mbusAck(0x00, 0x10, frame->seq);
        link.write(View(ack));
        seq = frame->seq;
        reader.clear();  // Drop any retransmissions of this reply already buffered.
        return *frame;
      }
      require(Clock::now() < deadline, "Service reply timeout");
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
bool readOptionalText(ServiceSession& s, const std::function<void(const std::string&)>& say,
                      uint8_t cmd, uint8_t sub, bool includeSub, uint8_t expectCmd,
                      size_t offset, const char* label, std::string& field) {
  try {
    const auto reply = s.command(cmd, sub, includeSub, {}, expectCmd,
                                 std::min(s.timeoutMs, 800u));
    auto text = serviceReplyText(reply.payload, offset);
    if (text.empty()) return false;
    field = std::move(text);
    say(std::string(label) + " " + field);
    return true;
  } catch (const Error&) {
    ++s.seq;
    return false;
  }
}

void readExtendedInfo(ServiceSession& s, ServiceResult& result,
                      const std::function<void(const std::string&)>& say) {
  if (!result.romver.empty())
    say("DSP internal " + result.romver);
  readOptionalText(s, say, 0xC8, 0x10, true, 0xC8, 5, "Software version",
                   result.softwareVersion);
  readOptionalText(s, say, 0xCA, 0x01, true, 0xCA, 5, "Product code", result.productCode);
  readOptionalText(s, say, 0xC8, 0x12, true, 0xC8, 5, "Language pack",
                   result.languagePack);
  readOptionalText(s, say, 0xC8, 0x02, true, 0xC8, 5, "MCU checksum", result.mcuChecksum);
  readOptionalText(s, say, 0xC8, 0x0C, true, 0xC8, 5, "ASIC", result.asicVersion);
  readOptionalText(s, say, 0xC8, 0x0D, true, 0xC8, 5, "COBBA", result.cobbaVersion);
  readOptionalText(s, say, 0xC8, 0x03, true, 0xC8, 5, "DSP external", result.dspExternal);
  readOptionalText(s, say, 0x6E, 0x01, true, 0x6E, 5, "Security code",
                   result.securityCode);
  readOptionalText(s, say, 0xCA, 0x02, true, 0xCA, 5, "Order number",
                   result.orderNumber);
  readOptionalText(s, say, 0xCA, 0x03, true, 0xCA, 5, "Product serial",
                   result.productSerial);
  readOptionalText(s, say, 0xCA, 0x04, true, 0xCA, 5, "Basic product code",
                   result.basicProductCode);
  readOptionalText(s, say, 0xCC, 0x02, true, 0xCC, 5, "Manufacture month",
                   result.manufactureMonth);
  readOptionalText(s, say, 0xCC, 0x04, true, 0xCC, 5, "Purchase date",
                   result.purchaseDate);
  try {
    const auto reply = s.command(0x8A, 0x00, true, {}, 0x8A, std::min(s.timeoutMs, 800u));
    if (reply.payload.size() >= 5 + 16 &&
        serviceParseSimlock(View(reply.payload.data() + 5, 16), result.simlock)) {
      result.haveSimlock = true;
      for (size_t i = 0; i < result.simlock.size(); ++i)
        say("SIMlock " + std::to_string(i + 1) + " " + result.simlock[i]);
    }
  } catch (const Error&) {
    ++s.seq;
  }
}

void runPrologue(ServiceSession& s, ServiceResult& result,
                 const std::function<void(const std::string&)>& say) {
  say("Service prologue");
  // DCT3 firmware enables its MBUS receiver after a low/break-like wake
  // sequence. Sending a few zero bytes at 9600-8O1 produces that pattern
  // without leaving the line stuck low; the phone ignores them until 0x1F.
  s.link.wake();
  std::this_thread::sleep_for(std::chrono::milliseconds(30));
  const auto selectorOf = [](const MbusParsed& reply) -> uint8_t {
    return reply.payload.size() >= 6 && reply.payload[5] != 0x00 ? reply.payload[5] : 0;
  };
  uint8_t enableSelector = 0;
  try {
    const auto enable = s.command(0x64, 0x01, true, {}, 0x64, std::min(s.timeoutMs, 1500u));
    enableSelector = selectorOf(enable);
  } catch (const Error&) {
    say("No reply to enable extended commands; continuing");
  }
  const auto helloFrame = mbusCommand(0x64, 0x02, true, {}, s.seq);
  MbusParsed hello;
  for (unsigned attempt = 0;; ++attempt) {
    s.link.write(View(helloFrame));
    try {
      hello = s.waitReply(0x40, 0x64);
      break;
    } catch (const Error&) {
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
  if (helloSelector) s.selector = helloSelector;
  else if (enableSelector) s.selector = enableSelector;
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
  if (msidReply.payload.size() >= 5 + 13) {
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
    say("WARNING: phone returned a short B5 reply (" +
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
  require(reply.payload[3] == 0x01,
          std::string("Phone rejected ") + what + " (status 0x" + hex(reply.payload[3], 2) + ")");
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
      } catch (const Error&) {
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
  auto say = [&](const std::string& text) {
    if (log) log(text);
  };
  ServiceResult result;
  runPrologue(s, result, say);
  readMsid(s, result, nullptr, say);
  say("Read IMEI (66)");
  readImei(s, result);
  say("Read original IMEI (CC/01)");
  readOriginalImei(s, result);
  readExtendedInfo(s, result, say);
  result.verified = !result.imei15.empty();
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
  } catch (const Error& e) {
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

BridgeServiceLink::BridgeServiceLink(Link& link, bool charger, unsigned bootWaitMs, ServiceBus bus)
    : link_(link), bus_(bus) {
  const char* prefix = bus_ == ServiceBus::Fbus ? "fbus" : "mbus";
  link_.command(std::string(prefix) + " open" + (charger ? " charger" : ""));
  const auto reply = link_.line(3000);
  require(reply.starts_with(bus_ == ServiceBus::Fbus ? "FBUS OPEN" : "MBUS OPEN"),
          "Bridge did not open service bus");
  if (bootWaitMs) std::this_thread::sleep_for(std::chrono::milliseconds(bootWaitMs));
}

BridgeServiceLink::~BridgeServiceLink() {
  try {
    link_.command(bus_ == ServiceBus::Fbus ? "fbus close" : "mbus close");
    (void)link_.line(2000);
  } catch (...) {
  }
}

Bytes BridgeServiceLink::transfer(View tx, unsigned waitMs) {
  require(tx.size() <= 256 && waitMs <= 2000, "Service transaction exceeds station limits");
  const bool fb = bus_ == ServiceBus::Fbus;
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
  const auto reply = transfer(data, ack ? 20 : 600);
  if (std::getenv("DCT3_SERVICE_TRACE")) fprintf(stderr, "RX %s\n", encode(reply).c_str());
  // An ACK has no command reply. Echoes and duplicate retransmissions
  // can arrive while the handset waits for the ACK.
  if (!ack) append(pending_, reply);
}

void BridgeServiceLink::wake() {
  if (bus_ == ServiceBus::Mbus) append(pending_, transfer(Bytes(8, 0), 100));
}

Bytes BridgeServiceLink::read(unsigned timeoutMs) {
  if (!pending_.empty()) {
    Bytes result;
    result.swap(pending_);
    return result;
  }
  const auto reply = transfer({}, timeoutMs);
  if (std::getenv("DCT3_SERVICE_TRACE")) fprintf(stderr, "RX %s\n", encode(reply).c_str());
  return reply;
}
}  // namespace dct3
