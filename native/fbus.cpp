#include "service.hpp"
#include <chrono>
#include <thread>

namespace dct3 {
namespace {
using Clock = std::chrono::steady_clock;
constexpr uint8_t Phone = 0x00, Pc = 0x0C, Ack = 0x7F;

struct FbusFrame {
  uint8_t dst = 0, src = 0, type = 0;
  Bytes body;
};

Bytes fbusPacket(uint8_t dst, uint8_t src, uint8_t type, View body) {
  Bytes raw = {0x1E, dst, src, type, uint8_t(body.size() >> 8), uint8_t(body.size())};
  append(raw, body);
  if (body.size() & 1u) raw.push_back(0);
  uint8_t c0 = 0, c1 = 0;
  for (size_t i = 0; i < raw.size(); ++i) (i & 1u ? c1 : c0) ^= raw[i];
  raw.push_back(c0);
  raw.push_back(c1);
  return raw;
}

class FbusReader {
 public:
  void feed(View data) { buf_.insert(buf_.end(), data.begin(), data.end()); }
  std::optional<FbusFrame> next() {
    for (;;) {
      auto it = std::find(buf_.begin(), buf_.end(), uint8_t(0x1E));
      if (it == buf_.end()) {
        buf_.clear();
        return std::nullopt;
      }
      if (it != buf_.begin()) buf_.erase(buf_.begin(), it);
      if (buf_.size() < 6) return std::nullopt;
      const size_t n = (size_t(buf_[4]) << 8) | buf_[5];
      if (!n || n >= 492) {
        buf_.erase(buf_.begin());
        continue;
      }
      const size_t total = 8 + n + (n & 1u);
      if (buf_.size() < total) return std::nullopt;
      uint8_t c0 = 0, c1 = 0;
      for (size_t i = 0; i < total; ++i) (i & 1u ? c1 : c0) ^= buf_[i];
      if (c0 || c1 || ((n & 1u) && buf_[6 + n] != 0)) {
        buf_.erase(buf_.begin());
        continue;
      }
      FbusFrame f{buf_[1], buf_[2], buf_[3], Bytes(buf_.begin() + 6, buf_.begin() + 6 + n)};
      buf_.erase(buf_.begin(), buf_.begin() + ptrdiff_t(total));
      return f;
    }
  }

 private:
  Bytes buf_;
};

struct FbusTimeout : ServiceUnavailable { using ServiceUnavailable::ServiceUnavailable; };

struct FbusSession {
  ServiceLink& link;
  FbusReader reader;
  uint8_t number = 0;
  unsigned timeoutMs;
  bool synced = false;
  uint8_t selector = 0x4F;

  void sendAck(uint8_t kind, uint8_t seq) {
    const std::array<uint8_t, 2> body = {kind, uint8_t(seq & 7)};
    const auto frame = fbusPacket(Phone, Pc, Ack, View(body));
    link.write(View(frame));
  }

  Bytes exchange(uint8_t kind, View data, uint8_t expectedKind, unsigned overrideMs = 0) {
    const uint8_t seq = uint8_t(0x40 | (number & 7) | (number == 0 ? 0x20 : 0));
    ++number;
    Bytes body(data.begin(), data.end());
    body.push_back(1);
    body.push_back(seq);
    const auto frame = fbusPacket(Phone, Pc, kind, View(body));
    Bytes wire;
    if (!synced) {
      wire.assign(32, 0x55);
      synced = true;
    }
    append(wire, frame);
    link.write(View(wire));
    const auto deadline =
        Clock::now() + std::chrono::milliseconds(overrideMs ? overrideMs : timeoutMs);
    bool acked = false, sawStartup = false;
    for (;;) {
      auto chunk = link.read(25);
      if (!chunk.empty()) reader.feed(View(chunk));
      while (auto reply = reader.next()) {
        if (reply->src != Phone) continue;
        if (reply->dst == 0xff && reply->type == 0xd0) {
          if (sawStartup || acked || number > 1)
            throw ServiceUnavailable(link.relayPowered()
                ? "The phone restarted before replying on FBUS. MBUS may work on the relay."
                : "The phone restarted during FBUS service. Wait for startup before retrying.");
          sawStartup = true;
          continue;
        }
        if (reply->dst == 0x28) continue;  // MU4 board traffic
        if (reply->dst != Pc) continue;
        if (reply->type == 0xD0 || reply->type == 0xF4) continue;
        if (reply->type == Ack) {
          if (reply->body.size() == 2 && reply->body[0] == kind &&
              (reply->body[1] & 0x7F) == (seq & 7))
            acked = true;
          continue;
        }
        if (!acked || reply->type != expectedKind) continue;
        if (reply->body.size() < 2 || reply->body[reply->body.size() - 2] != 1) continue;
        const uint8_t replySeq = reply->body.back();
        sendAck(reply->type, replySeq);
        return Bytes(reply->body.begin(), reply->body.end() - 2);
      }
      if (Clock::now() >= deadline)
        throw FbusTimeout(link.relayPowered()
            ? "No FBUS reply. Check the cable and try Read identity over MBUS."
            : "No FBUS reply. Switch on normally, wait for startup and check the cable.");
    }
  }
};

Bytes fbusCommand(FbusSession& s, uint8_t cmd, uint8_t sub, bool includeSub,
                  unsigned overrideMs = 0) {
  Bytes payload = {0x00, 0x01, cmd};
  if (includeSub) payload.push_back(sub);
  return s.exchange(0x40, View(payload), 0x40, overrideMs);
}

void fbusPrologue(FbusSession& s, ServiceResult& result,
                  const std::function<void(const std::string&)>& say) {
  say("FBUS version");
  const std::array<uint8_t, 5> version = {0x00, 0x01, 0x00, 0x03, 0x00};
  auto v = s.exchange(0xD1, View(version), 0xD2);
  for (size_t i = 5; i < v.size() && v[i] && result.romver.size() < 15; ++i)
    result.romver.push_back(char(v[i]));
  say("FBUS enable extended commands");
  const std::array<uint8_t, 4> enable = {0x00, 0x01, 0x64, 0x01};
  const auto enableReply = s.exchange(0x40, View(enable), 0x40);
  if (enableReply.size() >= 6 && enableReply[5] != 0x00)
    s.selector = enableReply[5];
  result.selector = s.selector;
  say("FBUS record selector 0x" + hex(s.selector, 2));
}

void fbusDisable(FbusSession& s) {
  const std::array<uint8_t, 4> disable = {0x00, 0x01, 0x64, 0x00};
  try {
    (void)s.exchange(0x40, View(disable), 0x40);
  } catch (...) {
  }
}

void fbusReadMsid(FbusSession& s, ServiceResult& result, const ProvisionIdentity* expected,
                  const std::function<void(const std::string&)>& say) {
  say("FBUS read MSID (B4)");
  const auto frame = mbusSecurity(0xB4, {}, 0, s.selector);
  auto parsed = parseMbusFrame(View(frame));
  require(parsed.has_value(), "Internal MBUS B4 build failed");
  auto reply = s.exchange(0x40, View(parsed->payload), 0x40);
  if (reply.size() >= 5 + 13 && reply.size() >= 4 && reply[3] == 0x01 &&
      reply[4] == s.selector) {
    std::copy(reply.begin() + 5, reply.begin() + 18, result.msid.begin());
    decodeMsid(View(result.msid), result.flashCrc, result.cobba, result.hash);
    result.haveMsid = true;
    if (expected) {
      std::array<uint8_t, 4> wantCrc{}, wantCobba{}, wantHash{};
      decodeMsid(View(expected->msid), wantCrc, wantCobba, wantHash);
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
    say("WARNING: phone returned a short B5 reply; MSID not available");
  }
}

void fbusReadImei(FbusSession& s, ServiceResult& result) {
  const std::array<uint8_t, 3> cmd = {0x00, 0x01, 0x66};
  auto reply = s.exchange(0x40, View(cmd), 0x40);
  if (reply.size() >= 4 + 15)
    result.imei15.assign(reinterpret_cast<const char*>(reply.data() + 4), 15);
}

void fbusReadOriginalImei(FbusSession& s, ServiceResult& result) {
  const std::array<uint8_t, 4> cmd = {0x00, 0x01, 0xCC, 0x01};
  auto reply = s.exchange(0x40, View(cmd), 0x40);
  if (reply.size() >= 5 + 15)
    result.originalImei.assign(reinterpret_cast<const char*>(reply.data() + 5), 15);
}

bool fbusReadOptionalText(FbusSession& s, const std::function<void(const std::string&)>& say,
                          uint8_t cmd, uint8_t sub, bool includeSub, uint8_t expectCmd,
                          size_t offset, const char* label, std::string& field) {
  try {
    const auto reply = fbusCommand(s, cmd, sub, includeSub, std::min(s.timeoutMs, 800u));
    if (reply.size() >= 3 && reply[2] != expectCmd) return false;
    auto text = serviceReplyText(View(reply), offset);
    if (text.empty()) return false;
    field = std::move(text);
    say(std::string("FBUS ") + label + " " + field);
    return true;
  } catch (const FbusTimeout&) {
    return false;
  }
}

void fbusReadExtendedInfo(FbusSession& s, ServiceResult& result,
                          const std::function<void(const std::string&)>& say) {
  if (!result.romver.empty())
    say("FBUS DSP internal " + result.romver);
  fbusReadOptionalText(s, say, 0xC8, 0x10, true, 0xC8, 5, "Software version",
                       result.softwareVersion);
  fbusReadOptionalText(s, say, 0xCA, 0x01, true, 0xCA, 5, "Product code",
                       result.productCode);
  fbusReadOptionalText(s, say, 0xC8, 0x12, true, 0xC8, 5, "Language pack",
                       result.languagePack);
  fbusReadOptionalText(s, say, 0xC8, 0x02, true, 0xC8, 5, "MCU checksum",
                       result.mcuChecksum);
  fbusReadOptionalText(s, say, 0xC8, 0x0C, true, 0xC8, 5, "ASIC", result.asicVersion);
  fbusReadOptionalText(s, say, 0xC8, 0x0D, true, 0xC8, 5, "COBBA", result.cobbaVersion);
  fbusReadOptionalText(s, say, 0xC8, 0x03, true, 0xC8, 5, "DSP external",
                       result.dspExternal);
  fbusReadOptionalText(s, say, 0x6E, 0x01, true, 0x6E, 5, "Security code",
                       result.securityCode);
  fbusReadOptionalText(s, say, 0xCA, 0x02, true, 0xCA, 5, "Order number",
                       result.orderNumber);
  fbusReadOptionalText(s, say, 0xCA, 0x03, true, 0xCA, 5, "Product serial",
                       result.productSerial);
  fbusReadOptionalText(s, say, 0xCA, 0x04, true, 0xCA, 5, "Basic product code",
                       result.basicProductCode);
  fbusReadOptionalText(s, say, 0xCC, 0x02, true, 0xCC, 5, "Manufacture month",
                       result.manufactureMonth);
  fbusReadOptionalText(s, say, 0xCC, 0x04, true, 0xCC, 5, "Purchase date",
                       result.purchaseDate);
  try {
    const auto reply = fbusCommand(s, 0x8A, 0x00, true, std::min(s.timeoutMs, 800u));
    if (reply.size() >= 5 + 16 &&
        serviceParseSimlock(View(reply.data() + 5, 16), result.simlock)) {
      result.haveSimlock = true;
      for (size_t i = 0; i < result.simlock.size(); ++i)
        say("FBUS SIMlock " + std::to_string(i + 1) + " " + result.simlock[i]);
    }
  } catch (const FbusTimeout&) {
  }
}

void fbusWriteOriginalImei(FbusSession& s, std::string_view imei15,
                           const std::function<void(const std::string&)>& say) {
  require(imei15.size() == 15, "Original IMEI must have 15 digits");
  Bytes payload = {0x00, 0x01, 0xCD, 0x01};
  for (char c : imei15) {
    require(c >= '0' && c <= '9', "Original IMEI must have 15 digits");
    payload.push_back(uint8_t(c - '0'));
  }
  say("FBUS write original IMEI (CD/01)");
  const auto reply = s.exchange(0x40, View(payload), 0x40);
  require(reply.size() >= 3 && reply[2] == 0xCD, "Malformed original IMEI write reply");
}

struct FbusWriteRejected : Error { using Error::Error; };

void fbusWriteSecurity(FbusSession& s, uint8_t cmd, View data, View after = {}) {
  const auto frame = mbusSecurity(cmd, data, 0, s.selector, after);
  auto parsed = parseMbusFrame(View(frame));
  require(parsed.has_value(), "Internal MBUS security build failed");
  const auto reply = s.exchange(0x40, View(parsed->payload), 0x40);
  require(reply.size() >= 4 && reply[2] == cmd + 1, "Malformed FBUS security write reply");
  if (reply[3] != 0x01) throw FbusWriteRejected("Phone rejected FBUS security write");
  require(reply.size() >= 6 && reply[4] == s.selector,
          "Phone rejected FBUS security write (wrong selector)");
}

void fbusWriteAndVerify(FbusSession& s, const ProvisionIdentity* id,
                        std::string_view expectedImei, const ServiceOptions& options,
                        ServiceResult& result,
                        const std::function<void(const std::string&)>& say) {
  bool legacyImeiTried = false;
  auto writeLegacyImei = [&] {
    if (legacyImeiTried || s.selector != 0x4F) return;
    legacyImeiTried = true;
    say("FBUS write legacy IMEI (67)");
    Bytes payload = {0x00, 0x01, 0x67};
    for (char c : expectedImei) payload.push_back(uint8_t(c - '0'));
    const auto reply = s.exchange(0x40, View(payload), 0x40);
    require(reply.size() >= 3 && reply[2] == 0x67, "Malformed FBUS legacy IMEI reply");
  };
  if (!options.verifyOnly) {
    require(id != nullptr, "Internal provisioning identity missing");
    auto settle = [&] {
      if (options.settleMs) std::this_thread::sleep_for(std::chrono::milliseconds(options.settleMs));
    };
    if (options.writeImei) {
      say("FBUS write IMEI (B6)");
      std::array<uint8_t, 20> data{};
      std::copy(id->imei.begin(), id->imei.end(), data.begin());
      std::copy(id->imeiBcd.begin(), id->imeiBcd.end(), data.begin() + 12);
      data[19] = s.selector == 0x57 ? 0x73 : 0xFF;
      try {
        if (s.selector == 0x75) {
          const std::array<uint8_t, 1> suffix = {0xFF};
          fbusWriteSecurity(s, 0xB6, View(data), View(suffix));
        } else {
          fbusWriteSecurity(s, 0xB6, View(data));
        }
      } catch (const FbusWriteRejected&) {
        if (s.selector != 0x4F) throw;
        say("FBUS B6 rejected; trying legacy IMEI write (67)");
        writeLegacyImei();
      }
      settle();
    }
    if (options.writeFaid) {
      say("FBUS write FAID (B8)");
      fbusWriteSecurity(s, 0xB8, View(id->faid));
      settle();
    }
    if (options.writeSimlock) {
      say("FBUS write SIMlock (BA)");
      std::array<uint8_t, 24> data{};
      std::copy(id->lock1.begin(), id->lock1.end(), data.begin());
      if (s.selector == 0x57 || s.selector == 0x7E || s.selector == 0x4F) {
        if (s.selector == 0x57 || s.selector == 0x7E) {
          const auto rom6Lock2 =
              encodeRom6Lock2(id->algo, View(id->cobba.data(), id->cobba.size()));
          std::copy(rom6Lock2.begin(), rom6Lock2.end(), data.begin() + 12);
        } else {
          std::copy(id->lock2.begin(), id->lock2.end(), data.begin() + 12);
        }
        for (uint8_t slot = 1; slot <= 10; ++slot) {
          const std::array<uint8_t, 2> suffix = {0xFF, slot};
          fbusWriteSecurity(s, 0xBA, View(data), View(suffix));
        }
      } else if (s.selector == 0x75) {
        std::copy(id->lock2.begin(), id->lock2.end(), data.begin() + 12);
        const std::array<uint8_t, 1> suffix = {0xFF};
        fbusWriteSecurity(s, 0xBA, View(data), View(suffix));
      } else {
        std::copy(id->lock2.begin(), id->lock2.end(), data.begin() + 12);
        fbusWriteSecurity(s, 0xBA, View(data));
      }
      settle();
    }
  }
  say("FBUS verify IMEI (66)");
  fbusReadImei(s, result);
  if (!options.verifyOnly && options.writeImei && result.imei15 != expectedImei &&
      s.selector == 0x4F && !legacyImeiTried) {
    say("FBUS IMEI did not commit via B6; trying legacy IMEI write (67)");
    writeLegacyImei();
    fbusReadImei(s, result);
  }
  result.verified = result.imei15 == expectedImei;
  require(result.verified, "Phone did not report the requested IMEI " + std::string(expectedImei) +
                               " (got " + (result.imei15.empty() ? "(none)" : result.imei15) + ")");
  if (!options.verifyOnly && options.writeImei) {
    fbusWriteOriginalImei(s, expectedImei, say);
    say("FBUS verify original IMEI (CC/01)");
    fbusReadOriginalImei(s, result);
    result.originalVerified = result.originalImei == expectedImei;
    require(result.originalVerified,
            "Phone did not report the requested original IMEI " + std::string(expectedImei) +
                " (got " + (result.originalImei.empty() ? "(none)" : result.originalImei) + ")");
  }
  fbusDisable(s);
  if (!options.verifyOnly && options.resetSettings) {
    say("FBUS reset UI settings (65/08)");
    const std::array<uint8_t, 5> reset = {0x00, 0x01, 0x65, 0x08, 0x00};
    const auto frame = fbusPacket(Phone, Pc, 0x40, View(reset));
    s.link.write(View(frame));
    result.resetSent = true;
  }
}
}  // namespace

ServiceResult runFbusServiceProvision(ServiceLink& link, const ProvisionIdentity& id,
                                      const ServiceOptions& options,
                                      const std::function<void(const std::string&)>& log) {
  FbusSession s{link, {}, 0, options.timeoutMs};
  auto say = [&](const std::string& text) {
    if (log) log(text);
  };
  ServiceResult result;
  fbusPrologue(s, result, say);
  fbusReadMsid(s, result, &id, say);
  fbusWriteAndVerify(s, &id, id.imei15, options, result, say);
  return result;
}

ServiceResult runFbusServiceProvision(ServiceLink& link, const Model& model,
                                      std::string_view imei, std::optional<View> cobbaOverride,
                                      std::optional<View> flashCrcOverride,
                                      std::optional<View> hashOverride,
                                      const ServiceOptions& options,
                                      const std::function<void(const std::string&)>& log) {
  std::string imei14, imei15;
  require(parseImei(imei, imei14, imei15), "IMEI must be 14 or 15 digits with valid Luhn");
  FbusSession s{link, {}, 0, options.timeoutMs};
  auto say = [&](const std::string& text) {
    if (log) log(text);
  };
  ServiceResult result;
  fbusPrologue(s, result, say);
  fbusReadMsid(s, result, nullptr, say);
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
    fbusWriteAndVerify(s, &id, imei15, options, result, say);
  } else {
    fbusWriteAndVerify(s, nullptr, imei15, options, result, say);
  }
  return result;
}

ServiceResult readFbusServiceIdentity(ServiceLink& link, const ServiceOptions& options,
                                      const std::function<void(const std::string&)>& log) {
  FbusSession s{link, {}, 0, options.timeoutMs};
  auto say = [&](const std::string& text) {
    if (log) log(text);
  };
  ServiceResult result;
  fbusPrologue(s, result, say);
  fbusReadMsid(s, result, nullptr, say);
  say("FBUS read IMEI (66)");
  fbusReadImei(s, result);
  say("FBUS read original IMEI (CC/01)");
  fbusReadOriginalImei(s, result);
  fbusReadExtendedInfo(s, result, say);
  result.verified = !result.imei15.empty();
  fbusDisable(s);
  return result;
}
}  // namespace dct3
