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

  MbusParsed waitReply(uint8_t expectedType, uint8_t expectedCmd) {
    const auto deadline = Clock::now() + std::chrono::milliseconds(timeoutMs);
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

  MbusParsed command(uint8_t cmd, uint8_t sub, bool includeSub, View arg, uint8_t expectCmd) {
    const auto frame = mbusCommand(cmd, sub, includeSub, arg, seq);
    link.write(View(frame));
    return waitReply(0x40, expectCmd);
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

void runPrologue(ServiceSession& s, ServiceResult& result,
                 const std::function<void(const std::string&)>& say) {
  say("Service prologue");
  // DCT3 firmware enables its MBUS receiver after a low/break-like wake
  // sequence. Sending a few zero bytes at 9600-8O1 produces that pattern
  // without leaving the line stuck low; the phone ignores them until 0x1F.
  s.link.wake();
  std::this_thread::sleep_for(std::chrono::milliseconds(30));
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
  // The 64/02 reply advertises the security-record selector in byte 5:
  // 0x4F on older DCT3 firmware (NokTool/Rolis 3310/3350 frames), 0x57
  // on the 8210 v5.31 security path used by EepromTools and 0x7E on the
  // 5210 v5.40 path. B4/B6/B8/BA must carry that same selector or the
  // firmware rejects the operation.
  if (hello.payload.size() >= 6 && hello.payload[5] != 0x00)
    s.selector = hello.payload[5];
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
  if (!options.verifyOnly) {
    require(id != nullptr, "Internal provisioning identity missing");
    auto settle = [&] {
      if (options.settleMs) std::this_thread::sleep_for(std::chrono::milliseconds(options.settleMs));
    };
    auto writeSimlock = [&] {
      say("Write SIMlock (BA)");
      std::array<uint8_t, 24> data{};
      std::copy(id->lock1.begin(), id->lock1.end(), data.begin());
      if (s.selector == 0x57 || s.selector == 0x7E) {
        // The 8210's 0x57 EepromTools path and the 5210's 0x7E path write
        // the 10 DCT3 SIMlock/pair slots as
        // <24-byte pair> <checksum> ff <slot 1..10>. The 5210 physically
        // rejects the generic single BA frame with status 0.
        // Store the canonical ROM6 Lock2 form (the form the firmware keeps
        // in the identity block and offline provisioner) rather than the
        // generic Lock2 service form, which firmware leaves untouched.
        const auto rom6Lock2 =
            encodeRom6Lock2(id->algo, View(id->cobba.data(), id->cobba.size()));
        std::copy(rom6Lock2.begin(), rom6Lock2.end(), data.begin() + 12);
        for (uint8_t slot = 1; slot <= 10; ++slot) {
          const std::array<uint8_t, 2> suffix = {0xFF, slot};
          const auto reply = s.security(0xBA, View(data), View(suffix));
          requireSecurityAck(reply, 0xBB, s.selector, "SIMlock write");
        }
      } else if (s.selector == 0x75) {
        // The 8250 v6.04 service exchange uses the trailing 0xFF after the
        // checksum; a second plain frame is rejected as a duplicate.
        std::copy(id->lock2.begin(), id->lock2.end(), data.begin() + 12);
        const std::array<uint8_t, 1> suffix = {0xFF};
        const auto reply = s.security(0xBA, View(data), View(suffix));
        requireSecurityAck(reply, 0xBB, s.selector, "SIMlock write");
      } else {
        std::copy(id->lock2.begin(), id->lock2.end(), data.begin() + 12);
        const auto reply = s.security(0xBA, View(data));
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
    // The 8250 service prologue precedes 64/02 with 64/01 ("enable extended commands") on this
    // generation before issuing test/service requests.
    s.link.wake();
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    const auto enableFrame = mbusCommand(0x64, 0x01, true, {}, s.seq);
    s.link.write(View(enableFrame));
    (void)s.waitReply(0x40, 0x64);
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
