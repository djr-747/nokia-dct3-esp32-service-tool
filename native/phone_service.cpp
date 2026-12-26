// Shared application operations. The GUI consumes results, the CLI renders the observer log.
#include "app.hpp"
#include "power.hpp"
#include "service.hpp"
#include "store.hpp"
#include <algorithm>

namespace dct3 {
void ServiceResult::requireHandset(std::string_view expected) const {
  if (expected.empty()) return;
  require(hasCobba(), "Cannot confirm the selected handset. The service read returned no COBBA.");
  const auto actual = normalizeCobba(encode(cobba));
  require(normalizeCobba(expected) == actual,
          "Connected COBBA " + actual + " differs from the selected handset " +
              std::string(expected) + ". Select the connected handset and read again.");
}

namespace {
void closeService(BridgeServiceLink& link, const Observer& obs) {
  link.close();
  obs.say(link.relayPowered()
              ? std::string("Service bus closed. ") + relayReleased(link.power())
              : "Service bus closed. Switch the phone off before using the flash loader.");
}
}  // namespace

ServiceResult powerDownPhone(Link& port, Power power, const Observer& obs) {
  obs.checkpoint();
  BridgeServiceLink link(port, ServiceBus::Mbus, power);
  link.waitForBoot(obs);
  ServiceOptions options;
  // 64/02 on a cold 8210 can take over a second even after 64/01 succeeded.
  options.timeoutMs = 2000;
  auto result = runServicePowerDown(link, options, [&](const std::string& line) { obs.say(line); });
  link.close();
  if (usesRelay(power)) obs.say(std::string("Service bus closed. ") + relayReleased(power));
  if (result.powerDownSent) obs.say("Phone power down sent (MBUS CE/1D)");
  // The phone can switch off without replying to CE/1D. Require the station
  // to report idle before opening the loader, never replay the shutdown.
  for (unsigned attempt = 0; attempt < 30; ++attempt) {
    obs.checkpoint();
    port.pause(100);
    if (!stationState(port).phoneActive) {
      obs.say("Handset lines idle.");
      return result;
    }
  }
  throw Error("Handset lines still active. Switch the phone off manually and retry.");
}

ServiceResult readConnectedIdentity(const std::string& portName, ServiceBus bus, Power power,
                                    const Observer& obs) {
  require(bus == ServiceBus::Fbus || bus == ServiceBus::Mbus, "Select MBUS or FBUS.");
  obs.say(serviceStartHint(power));
  obs.checkpoint();
  auto port = openPort(portName);
  BridgeServiceLink link(*port, bus, power);
  const bool fbus = bus == ServiceBus::Fbus;
  ServiceOptions options;
  options.progress = obs.progress;
  auto log = [&](const std::string& line) { obs.say(line); };
  ServiceResult result;
  try {
    link.waitForBoot(obs);
    result = fbus ? readFbusServiceIdentity(link, options, log)
                  : readServiceIdentity(link, options, log);
    if (!result.haveMsid && result.imei15.empty() && result.originalImei.empty())
      throw ServiceUnavailable("The phone returned no identity data.");
  } catch (const ServiceUnavailable& e) {
    // Never invite the operator to fit a battery if close failed, or
    // silently switch power sources on the next command.
    link.close();
    if (usesRelay(power) && !obs.stopping())
      throw BatteryRetry(fbus ? "FBUS" : "MBUS", e.what());
    throw;
  }
  closeService(link, obs);
  return result;
}

ServiceResult serviceCommand(const Options& o, const Observer& obs) {
  require(o.request.model, "Select a phone with --model");
  const auto& m = *o.request.model;
  require(o.bus == "mbus" || o.bus == "fbus", "Choose MBUS or FBUS for identity service.");
  require(!o.request.port.empty(), "Select a port with --port");
  require(!emulatorPort(o.request.port), "Service commands need a physical ESP32 bridge");
  const ServiceBus bus = o.bus == "fbus" ? ServiceBus::Fbus : ServiceBus::Mbus;
  require(!o.powerOffService || (!o.readService && bus == ServiceBus::Mbus),
          "Choose power down by itself over MBUS");
  if (o.readService) {
    auto result = readConnectedIdentity(o.request.port, bus, o.request.power, obs);
    result.requireHandset(o.cobba);
    obs.say("Phone IMEI " + result.imei15 +
            (result.originalImei.empty() ? "" : "  Original IMEI " + result.originalImei) +
            (result.hasCobba()
                 ? "  COBBA " + encode(View(result.cobba.data(), result.cobba.size())) +
                       "  MSID " + encode(View(result.msid.data(), result.msid.size())) +
                       "  Flash CRC " + encode(View(result.flashCrc.data(), result.flashCrc.size()))
                 : "  MSID unavailable"));
    if (!validIdentityImei(result.imei15)) {
      obs.say("WARNING: Invalid or missing IMEI. No identity saved. If the phone was "
              "cross-flashed, check the EEPROM layout against the installed firmware.");
    } else if (!o.storeRoot.empty()) {
      Store store(o.storeRoot);
      require(store.initialized(), "No store at " + pathText(store.root) +
                                       ". Run 'dct3 store init --store PATH'");
      auto owner = recordServiceIdentity(store, result, m, o.bus, o.label);
      obs.say("Recorded service identity  " + owner);
    }
    return result;
  }
  obs.checkpoint();
  auto port = openPort(o.request.port);
  if (o.powerOffService) {
    if (!stationState(*port).phoneActive) {
      obs.say("Handset lines already idle. The relay remains off.");
      return {};
    }
    return powerDownPhone(*port, o.request.power, obs);
  }
  obs.say(serviceStartHint(o.request.power));
  BridgeServiceLink link(*port, bus, o.request.power);
  link.waitForBoot(obs);
  std::array<uint8_t, 4> cobba{}, flashCrc{}, msidHash{};
  bool haveCobba = false, haveFlashCrc = false, haveHash = false;
  if (!o.msid.empty()) {
    auto msid = decode(o.msid);
    require(msid.size() == 13, "MSID must be 13 bytes");
    decodeMsid(View(msid), flashCrc, cobba, msidHash);
    haveCobba = haveFlashCrc = haveHash = true;
  }
  if (!o.cobba.empty()) {
    auto c = decode(o.cobba);
    require(c.size() == 4, "COBBA serial must be four bytes");
    require(!haveCobba || std::equal(c.begin(), c.end(), cobba.begin()),
            "COBBA conflicts with --msid");
    std::copy(c.begin(), c.end(), cobba.begin());
    haveCobba = true;
  }
  if (!o.flashCrc.empty()) {
    auto f = decode(o.flashCrc);
    require(f.size() == 4, "Flash CRC field must be four bytes");
    require(!haveFlashCrc || std::equal(f.begin(), f.end(), flashCrc.begin()),
            "Flash CRC conflicts with --msid");
    std::copy(f.begin(), f.end(), flashCrc.begin());
    haveFlashCrc = true;
  }
  std::optional<View> cobbaView, crcView, hashView;
  if (haveCobba) cobbaView = View(cobba.data(), cobba.size());
  if (haveFlashCrc) crcView = View(flashCrc.data(), flashCrc.size());
  if (haveHash) hashView = View(msidHash.data(), msidHash.size());
  ServiceOptions options;
  options.verifyOnly = o.verifyOnly;
  options.writeSimlock = o.simlock;
  options.resetSettings = o.resetSettings;
  auto log = [&](const std::string& line) { obs.say(line); };
  const auto result = bus == ServiceBus::Fbus
                          ? runFbusServiceProvision(link, m, o.imei, cobbaView, crcView,
                                                    hashView, options, log)
                          : runServiceProvision(link, m, o.imei, cobbaView, crcView, hashView,
                                                options, log);
  closeService(link, obs);
  obs.say("Service IMEI " + result.imei15 +
          (result.originalImei.empty() ? "" : "  Original IMEI " + result.originalImei) +
          (result.haveMsid
               ? "  MSID " + encode(View(result.msid.data(), result.msid.size())) +
                     "  Flash CRC " + encode(View(result.flashCrc.data(), result.flashCrc.size()))
               : "  MSID unavailable") +
          (result.resetSent ? "  settings reset sent" : ""));
  return result;
}

std::string cobbaCommand(const Options& o, const Observer& obs) {
  require(o.request.model, "Select a phone with --model");
  require(!o.request.port.empty(), "Select a port with --port");
  require(!emulatorPort(o.request.port), "HPI COBBA read needs a physical ESP32 bridge");
  auto port = openPort(o.request.port);
  Session session(*port, o.request, obs);
  auto serial = session.cobba();
  obs.say("COBBA " + encode(View(serial.data(), serial.size())));
  session.finish();
  return normalizeCobba(encode(serial));
}
}  // namespace dct3
