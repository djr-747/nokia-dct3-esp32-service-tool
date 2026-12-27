#include "reset_phone.hpp"
#include "image_fixture.hpp"
#include "settings_reset.hpp"
#include "viewer.hpp"
#include <iostream>

namespace {
using namespace reset_test;

// Independent wire fixtures for the 3410, including the trailing zero before
// FBUS count/sequence and the separate handset sequence used for our ACK.
void recordedExchange(bool fb) {
  struct Link final : ServiceLink {
    std::vector<std::string> host;
    Bytes reply;
    void write(View frame) override { host.push_back(encode(frame)); }
    Bytes read(unsigned) override {
      require(!reply.empty(), "Missed the captured reset report");
      return std::exchange(reply, {});
    }
  } link;
  link.reply = decode(fb ? "1e0c007f000240025e731e0c004000060101650001437b08"
                         : "1f10007f04741f100040000401016500052b");
  const std::string request = fb ? "1e000c4000070001650800014200354f" : "1f001040000500016508000422";
  const std::string ack = fb ? "1e000c7f00024003527e" : "1f00107f0575";
  ServiceResult result;
  resetUiSettings(link, fb ? ServiceBus::Fbus : ServiceBus::Mbus, fb ? 0x42 : 4, {}, result, {});
  require(result.resetReported && result.resetIssue.empty() && link.host.size() == 2 &&
              lower(link.host[0]) == request && lower(link.host[1]) == ack,
          "Wire exchange differs from the captured request and report");
}

void storage(const Model& model, uint16_t field) {
  // A full journal entry overlays an erased flat field. Its eight synthetic
  // bytes are opaque. Neither the offset nor a responsive service proves a save.
  const auto base = model.settings - Base;
  auto data = settingsImage(model, field);
  // Supply the viewer's normal synthetic MCU/PPM before the test journal.
  const auto program = image_fixture::make();
  std::copy_n(program.begin() + 2, MiB - 2, data.begin() + 2);
  const auto entry = base + 0x26 + 0x700;
  const auto header = decode("f0f0fff80001454550524f4d00000005");
  Bytes backup = data;
  require(checkStoredSettings(model, data, backup) == SettingsReadback::Matched,
          "Complete journal record was missed");
  // The same value in a relocated generation should compare equal. A
  // well-formed older value can also be readable and still be different.
  std::copy_n(data.begin() + base, 0x800, backup.begin() + base + 0x2000);
  backup[base + 3] = 0xd0;
  require(checkStoredSettings(model, data, backup) == SettingsReadback::Matched &&
              diffMemory(model, data, backup, false).storedSettings.find("0701 matches") !=
                  std::string::npos,
          "Journal rotation was mistaken for a new field value");
  ++backup[entry + 0x2000 + 4];
  ++backup[entry + 0x2000 + 1];
  require(checkStoredSettings(model, data, backup) == SettingsReadback::Different &&
              diffMemory(model, data, backup, false).storedSettings.find("0701 differs") !=
                  std::string::npos,
          "A different valid value matched the reference");
  backup = data;
  require(checkStoredSettings(model, data, View(backup).first(backup.size() - 1)) ==
              SettingsReadback::Incomplete,
          "Truncated second read was not flagged");
  backup[entry + 12 + 4] = 0;
  require(checkStoredSettings(model, backup, backup) == SettingsReadback::Incomplete,
          "An unfinished append with an erased header was overlooked");
  backup = data;
  backup[entry + 11] ^= 1;
  require(checkStoredSettings(model, data, backup) == SettingsReadback::Incomplete,
          "Different readbacks verified");
  require(checkStoredSettings(model, backup, backup) == SettingsReadback::Incomplete,
          "Damaged journal verified");
  // A new valid entry replaces the damaged field. A stale check byte for
  // another logical record must not invalidate this readback either.
  std::copy_n(data.begin() + entry, 12, backup.begin() + entry + 12);
  require(checkStoredSettings(model, backup, backup) == SettingsReadback::Matched,
          "Superseded data disqualified a complete replacement");
  backup[entry + 2] = 0;
  require(checkStoredSettings(model, backup, backup) == SettingsReadback::Matched,
          "An unrelated record disqualified the field readback");
  backup[entry + 2] = data[entry + 2];
  backup[entry + 12] = 4 << 2;
  std::fill_n(backup.begin() + entry + 20, 4, 0xff);
  unsigned sum = backup[entry + 14] + backup[entry + 15];
  for (size_t i = 0; i < 4; ++i) sum += backup[entry + 16 + i];
  backup[entry + 13] = uint8_t(sum);
  require(checkStoredSettings(model, backup, backup) == SettingsReadback::Incomplete,
          "A partial replacement hid damage in the other half of the field");
  backup = data;
  backup[entry] |= 1;
  require(checkStoredSettings(model, backup, backup) == SettingsReadback::Incomplete,
          "Unfinished journal verified");
  std::copy(header.begin(), header.end(), data.begin() + base + 0x2000);
  require(checkStoredSettings(model, data, data) == SettingsReadback::Incomplete,
          "Ambiguous generations verified");
  data[base + 3] = 0xd0;
  data[base + 0x2003] = 0xf0;
  require(checkStoredSettings(model, data, data) == SettingsReadback::Incomplete &&
              diffMemory(model, data, data, false).storedSettings.find("Cannot compare") !=
                  std::string::npos,
          "Interrupted Store A rotation verified");
}

void service(bool fb, Scenario scenario, bool verifyOnly = false, bool noReset = false) {
  Phone phone(fb, scenario);
  ServiceOptions options;
  options.verifyOnly = verifyOnly;
  options.resetSettings = !noReset;
  options.resetTimeoutMs = 40;
  options.timeoutMs = 80;
  options.settleMs = 0;
  unsigned started = 0;
  options.beforeReset = [&] { ++started; };
  auto result = fb ? runFbusServiceProvision(phone, phone.identity, options)
                   : runServiceProvision(phone, phone.identity, options);
  require(result.verified && result.originalVerified == !verifyOnly, "Lost identity readback");
  require(phone.writes == (verifyOnly ? 0u : 3u), "An identity write was skipped or replayed");
  if (verifyOnly || noReset) {
    require(!result.resetSent && !result.resetReported && result.resetSummary().empty() &&
                !phone.resets && !started && !phone.polls && (!fb || !phone.extended),
            "A verify-only or no-reset session waited for settings");
    return;
  }
  require(started == 1 && phone.resets == 1, "Reset skipped or replayed");
  require(result.resetSent == (scenario != Scenario::LostTx), "Lost packet marked sent");
  const bool report = scenario == Scenario::Delayed || scenario == Scenario::LostReplyAck ||
                      scenario == Scenario::LostDisable;
  require(result.resetReported == report, "Lost or false reset report");
  const auto message = result.resetSummary();
  if (scenario == Scenario::Delayed) {
    require(result.resetIssue.empty() && phone.ackedReport && phone.polls == 5 &&
                (!fb || !phone.extended), "Did not wait for and ACK the delayed reply");
    require(message.find("not been verified") != std::string::npos,
            "Handset report mistaken for storage verification");
    return;
  }
  require(!result.resetIssue.empty() && message.find("unconfirmed") != std::string::npos,
          "Lost reset result reported success");
  if (scenario == Scenario::Rejected)
    require(result.resetRejected && phone.ackedReport && (!fb || !phone.extended) &&
                message.find("FF/65") != std::string::npos, "Missed rejection");
  if (scenario == Scenario::AckOnly || scenario == Scenario::WrongAck ||
      scenario == Scenario::BareAck || scenario == Scenario::InvalidTrailer)
    require(message.find("Timed out") != std::string::npos && !phone.ackedReport,
            "Wrong ACK, echo or damaged frame accepted");
  if (scenario == Scenario::Restart)
    require(message.find("restarted") != std::string::npos && !phone.ackedReport,
            "Startup beacon treated as a successful save");
  if (scenario == Scenario::Disconnect)
    require(message.find("disconnected") != std::string::npos, "Disconnect not surfaced");
  if (report)
    require(message.find("65/00") != std::string::npos &&
                message.find("disconnected") != std::string::npos,
            "Disconnect obscured the application reply");
}
}  // namespace
int main() {
  try {
    storage(modelOf("3410"), 0x644);
    storage(modelOf("3395"), 0x60c);
    storage(modelOf("8210"), 0x568);
    storage(modelOf("5210"), 0x680);
    const auto& external = modelOf("6150");
    const Bytes program(external.size(), 0xff);
    require(checkStoredSettings(external, program, program) == SettingsReadback::Unmapped,
            "A NOR pair was presented as a serial EEPROM check");
    for (bool fb : {false, true}) {
      recordedExchange(fb);
      for (auto scenario : {Scenario::Delayed, Scenario::AckOnly, Scenario::WrongAck,
                            Scenario::Disconnect, Scenario::LostTx, Scenario::Restart,
                            Scenario::Rejected, Scenario::LostReplyAck})
        service(fb, scenario);
      if (fb) {
        service(fb, Scenario::LostDisable);
        service(fb, Scenario::BareAck);
        service(fb, Scenario::InvalidTrailer);
      }
      service(fb, Scenario::Delayed, true);
      service(fb, Scenario::Delayed, false, true);
    }
    std::cout << "PASS MBUS/FBUS reset reports, rejection, timeout, disconnect and opt-outs\n";
  } catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
