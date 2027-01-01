#pragma once
#include "core.hpp"

namespace dct3 {
// The ESP32 reports the relay control level, not the battery contacts.
enum class Power { BatteryRelay, RelayOnly, DualRelay, Button };
struct PowerSetup {
  Power mode;
  const char* argument;
  const char* label;
  const char* output;
};
inline constexpr PowerSetup powerSetups[] = {
    {Power::BatteryRelay, "battery-relay", "Battery + relay", "GPIO21 switches the charger"},
    {Power::RelayOnly, "relay-only", "Relay only", "GPIO21 switches the charger"},
    {Power::DualRelay, "dual-relay", "Dual relay", "GPIO21 switches both"},
    {Power::Button, "button", "Battery + button", "Relay off"},
};
constexpr const PowerSetup& setupOf(Power p) { return powerSetups[static_cast<size_t>(p)]; }
constexpr bool usesRelay(Power p) { return p != Power::Button; }
inline void requireWakePower(Power p) {
  require(p == Power::BatteryRelay || p == Power::DualRelay,
          "Wake from charging needs a battery and a charger relay. "
          "Choose Battery + relay or Dual relay to match the wiring.");
}
constexpr bool cutsSupply(Power p) { return p == Power::RelayOnly || p == Power::DualRelay; }
constexpr const char* stationPower(Power p) { return usesRelay(p) ? "charger" : "button"; }
constexpr const char* powerName(Power p, const Model* m = nullptr) {
  return m && !m->board.chargerStart && p == Power::Button ? "Radio + button" : setupOf(p).label;
}
constexpr const char* powerArgument(Power p) { return setupOf(p).argument; }
inline std::optional<Power> parsePower(std::string_view value) {
  // Older scripts documented --power charger with the battery removed.
  if (value == "charger") return Power::RelayOnly;
  for (const auto& setup : powerSetups)
    if (setup.argument == value) return setup.mode;
  return std::nullopt;
}

// Only thrown by a read after the bridge has confirmed the relay is low.
struct BatteryRetry : Error {
  std::string bus;
  BatteryRetry(std::string bus, const std::string& reason) : Error(reason), bus(std::move(bus)) {}
};
inline std::string batteryReadSteps(Power power) {
  return std::string(power == Power::DualRelay
      ? "Both relays are off. Connect a charged battery directly to the phone.\n"
      : "The relay is off. Use a charged battery and leave the charger unplugged.\n") +
      "Switch the phone on normally and wait for it to finish starting.";
}

// Flash and COBBA start in the boot ROM. Service requests talk to running
// firmware. Keep the instructions shared by the desktop and CLI.
inline const char* relayReleased(Power p) {
  return p == Power::DualRelay ? "Battery and charger disconnected." : "Charger relay off.";
}
inline const char* connectionHint(Power p, const Model* m = nullptr) {
  if (m && !m->board.chargerStart && p == Power::Button)
    return "Use the radio supply. The charger relay stays off. Wait for ARMED before starting.";
  if (p == Power::DualRelay)
    return "The battery and charger switch together. Start connects both. Stop disconnects both.";
  if (p == Power::BatteryRelay)
    return "Leave the battery fitted. The relay starts the phone and stays on for MBUS and FBUS.";
  if (p == Power::RelayOnly)
    return "Battery removed. The relay powers the loader for flash and EEPROM. Service may need a battery.";
  return "Unplug the charger. For flash, switch off and wait for ARMED. For MBUS or FBUS, switch on.";
}
inline const char* flashStartHint(Power p, const Model* m = nullptr) {
  if (m && !m->board.chargerStart && p == Power::Button)
    return "Leave the radio off. Wait for ARMED before starting it. The charger relay stays off.";
  if (p == Power::DualRelay)
    return "Leave both relays connected. The loader releases both supplies when it finishes.";
  if (p == Power::BatteryRelay)
    return "Leave the battery fitted. The relay starts the loader with the phone off.";
  if (p == Power::RelayOnly)
    return "Remove the battery. The relay powers the loader for the entire operation.";
  return "Fit a charged battery, unplug the charger and switch off. Wait for ARMED.";
}
inline const char* serviceStartHint(Power p) {
  if (p == Power::DualRelay)
    return "The relay connects both the battery and charger for the whole service session.";
  if (p == Power::BatteryRelay)
    return "Fit a charged battery. The relay stays on during service.";
  if (p == Power::RelayOnly)
    return "No battery. Service may stop mid-session. Use Battery + relay for a steady connection.";
  return "Fit a charged battery. Unplug the charger and switch the phone on normally.";
}
inline const char* identityStartHint(Power p) {
  if (p == Power::DualRelay)
    return "Both relays stay on for each read and release between the loader and service.";
  if (p == Power::BatteryRelay)
    return "Leave the battery fitted. The relay starts the phone for identity and COBBA reads.";
  if (p == Power::RelayOnly)
    return "Battery removed. Read COBBA uses the loader. For service, use Battery + relay.";
  return "Read identity with the phone on. For COBBA, switch off and wait for ARMED.";
}
inline const char* cobbaStartHint(Power p) {
  if (p == Power::DualRelay)
    return "Read COBBA starts the loader with both relays on.";
  if (p == Power::BatteryRelay) return "Read COBBA starts the flash loader using the relay.";
  if (p == Power::RelayOnly) return "Read COBBA uses the loader with the battery removed.";
  return "Read COBBA needs the phone off. Press power briefly at ARMED.";
}
inline const char* bridgePowerHint(Power p) {
  if (p == Power::DualRelay)
    return "Both relays turn on at Start. Stop disconnects the battery and charger.";
  if (p == Power::BatteryRelay)
    return "Use a charged battery. Start turns the relay on. Stop turns the relay off.";
  if (p == Power::RelayOnly)
    return "No battery. The phone may restart during service. Stop releases the relay.";
  return "Unplug the charger and switch on normally. Stop leaves the phone on.";
}
}  // namespace dct3
