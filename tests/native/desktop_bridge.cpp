// Drive the actual GUI task and cancellation loop with a simulated station.
#include "desktop.hpp"
#include "service.hpp"
#include "reset_phone.hpp"
#include <fcntl.h>
#include <iostream>
#include <poll.h>
#include <pty.h>
#include <sstream>
#include <thread>
#include <unistd.h>

namespace {
using namespace dct3;
using namespace dct3::ui;
using Clock = std::chrono::steady_clock;

struct PortPair {
  char path[128]{};
  int master, slave;
  PortPair() { require(openpty(&master, &slave, path, nullptr, nullptr) == 0, "openpty"); }
  ~PortPair() { ::close(slave); if (master >= 0) ::close(master); }
  std::string command() {
    std::string text;
    for (;;) {
      pollfd p{master, POLLIN, 0};
      require(poll(&p, 1, 3000) == 1, "Timed out waiting for station command");
      char ch;
      require(read(master, &ch, 1) == 1, "Read station command");
      if (ch == '\n') return text;
      text += ch;
    }
  }
  void reply(const std::string& line) {
    auto data = line + "\r\n";
    require(write(master, data.data(), data.size()) == ssize_t(data.size()), "Send station reply");
  }
};
void finish(Desktop& app) {
  require(app.task.wait_for(std::chrono::seconds(4)) == std::future_status::ready, "Stop timed out");
  app.tick();
  require(!app.busy && app.modal == Modal::Passthrough && app.bridge.status.endpoint.empty(),
          "Stop did not release the serial port");
}

Options stationOptions(const PortPair& station) {
  Options opt;
  opt.request.port = station.path;
  opt.storeRoot = "build/native/desktop-bridge-store";
  // Start in the same mode even after a previous run saved relay-only.
  opt.request.power = Power::BatteryRelay;
  opt.powerSpecified = true;
  return opt;
}
void testChargingWake() {
  PortPair station;
  auto opt = stationOptions(station);
  opt.request.power = Power::DualRelay;
  Desktop app(opt);
  app.perform(WakePhone);
  require(app.busy && station.command() == "fbus open charger", "Wake did not select charger FBUS");
  station.reply("FBUS OPEN gpio21=1");
  const std::string boot = "FBUS 1eff00d000030101e000ff2d";
  require(station.command().starts_with("fbus read "), "Expected a passive startup read");
  station.reply(boot);
  auto expect = [&](std::string_view command) {
    for (;;) {
      const auto request = station.command();
      if (request == command) return;
      require(request.starts_with("fbus read "), "Unexpected FBUS command during wake: " + request);
      auto ms = std::stoi(request.substr(10));
      require(ms >= 0 && ms <= 80, "Wake stopped polling for a restart");
      std::this_thread::sleep_for(std::chrono::milliseconds(ms));
      station.reply("FBUS");
    }
  };
  expect("fbus xact 1e000c0400060001000101601362 12");
  station.reply("FBUS 1e0c007f000204001a71 1e0c0004000b0108000204000001030145005d09");
  expect("fbus xact 1e000c7f000204051678 4");
  station.reply("FBUS");
  expect("fbus xact 1e000c0c000900010042010d01014100534a 12");
  station.reply("FBUS 1e0c007f00020c011270 1e0c000c00070108004301014600584d");
  expect("fbus xact 1e000c7f00020c061e7b 4");
  station.reply(boot);  // Restart in the receive window on our ACK.
  expect("fbus xact 1e000c0c000900010042020d01014200534a 12");
  station.reply("FBUS");
  expect("fbus read 100");
  app.tick();
  require(app.busy && app.powerPrompt == PowerPrompt::HoldingPower,
          "GUI did not hold both relays on after restart");
  app.perform(Stop);
  station.reply("FBUS");
  require(station.command() == "fbus close", "Wake stop did not release power");
  station.reply("FBUS CLOSED gpio21=0");
  require(app.task.wait_for(std::chrono::seconds(3)) == std::future_status::ready, "Wake stop");
  app.tick();
  require(!app.busy && app.powerPrompt == PowerPrompt::None && app.lastResult == "Stopped",
          "Wake left the service task active");
}

void testSettingsReset(bool fb, reset_test::Scenario scenario, Power power = Power::DualRelay,
                       bool requestExit = false) {
  using reset_test::Scenario;
  PortPair station;
  reset_test::Phone phone(fb, scenario);
  auto opt = stationOptions(station);
  opt.request.power = power;
  Desktop app(opt);
  app.perform(Service);
  app.serviceForm.imei = phone.identity.imei15;
  app.serviceForm.fbus = fb;
  app.perform(SvcWrite);
  require(app.modal == Modal::Question && app.question == Question::Service, "Write review");
  app.perform(Confirm);
  const std::string bus = fb ? "fbus " : "mbus ";
  const std::string tag = fb ? "FBUS" : "MBUS";
  require(station.command() == bus + "open charger", "Wrong service bus or power");
  station.reply(tag + " OPEN gpio21=1");
  bool released = false, waiting = false;
  unsigned held = 0;
  for (;;) {
    const auto line = station.command();
    require(line.starts_with(bus), "Unexpected station operation during reset: " + line);
    std::istringstream input(line.substr(bus.size()));
    std::string op, data;
    input >> op;
    Bytes rx;
    if (op == "xact") {
      input >> data;
      phone.write(decode(data));
      rx = std::exchange(phone.pending, {});
    } else if (op == "read") {
      unsigned ms;
      require(bool(input >> ms), "Missing service wait");
      if (!phone.resets) {
        if (!fb && ms == 20) rx = mbusFrame(0xff, 0, 0xd0, Bytes{1}, 1);
      } else if (!phone.sentReport) {
        app.tick();
        require(app.busy && app.powerPrompt == PowerPrompt::SavingSettings,
                "Missing save wait in GUI");
        if (!waiting && requestExit && !fb) app.quit();
        waiting = true;
        app.key(Key::Escape);
        app.perform(Backup);
        app.perform(ReleasePower);
        require(!app.releasePower && !app.stopping && !app.close && app.busy,
                "Premature power release or backup");
        if (scenario == Scenario::Disconnect) {
          station.reply("ERR disconnected");
          break;
        }
        rx = phone.read(ms);
      } else {
        app.tick();
        require(ms == 100 && phone.ackedReport && app.busy &&
                    app.powerPrompt == PowerPrompt::ReleaseAfterReset,
                "Phone report did not hold power");
        if (!held && requestExit && fb) app.quit();
        require(!app.stopping && !app.close && app.exitPending == requestExit,
                "Close interrupted the relay hold");
        if (scenario == Scenario::LostHold) {
          // Exercise an actual PTY hangup in addition to the station's
          // explicit error response while waiting for the report.
          ::close(station.master);
          station.master = -1;
          break;
        }
        if (++held == 1) {
          app.key(Key::Escape);
          app.key(Key::Enter);
          app.key(Key::Space);
          app.perform(Backup);
          require(!app.releasePower && !app.stopping, "Stray key or backup released power");
          try {
            (void)openPort(station.path);
            throw Error("Another client opened the port before power release");
          } catch (const Error& e) {
            require(std::string_view(e.what()) == "Port is in use", e.what());
          }
        } else {
          require(held == 2, "Release power ignored");
          if (fb) {
            app.key(Key::Tab);
            app.key(Key::Enter);
          } else app.perform(ReleasePower);
          released = true;
        }
      }
    } else if (op == "close") {
      require((released || scenario == Scenario::Rejected) && phone.ackedReport,
              "Cut power on a service reply");
      station.reply(tag + " CLOSED gpio21=0");
      break;
    } else throw Error("Unexpected station command: " + line);
    station.reply(tag + (rx.empty() ? "" : " " + encode(rx)));
  }
  require(app.task.wait_for(std::chrono::seconds(4)) == std::future_status::ready,
          "Settings reset left the GUI busy");
  app.tick();
  require(waiting && !app.busy && phone.resets == 1 && phone.writes == 3, "Lost save or replay");
  if (scenario == Scenario::Rejected) {
    require(app.lastResult == "Rejected" && app.modal == Modal::Info &&
                app.body.find("FF/65") != std::string::npos,
            "Application rejection displayed as a timeout or a saved reset");
  } else if (scenario == Scenario::Disconnect || scenario == Scenario::LostHold) {
    if (station.master >= 0) {
      pollfd p{station.master, POLLIN, 0};
      require(poll(&p, 1, 5) == 0, "Close or off sent after losing the reset transaction");
    }
    require(!app.close && !app.exitPending && app.lastResult == "Unconfirmed" &&
                app.modal == Modal::Info &&
                app.body.find("unconfirmed") != std::string::npos &&
                app.body.find("No power-off command sent") != std::string::npos,
            "Disconnect after reset did not warn the operator");
    require((app.body.find("65/00") != std::string::npos) == phone.sentReport,
            "Power hold failure misreported the handset reply");
  } else {
    require(app.lastResult == "Reported" &&
                app.progress.find("not verified") != std::string::npos,
            "Reset result reported persistence");
    require(app.close == requestExit && released, "Close did not wait for power release");
    if (requestExit) return;
    // Start the next backup as soon as the operator releases power. Stop
    // at the first station query so the test cannot use a real loader.
    app.perform(Backup);
    require(app.busy && station.command() == "status", "Backup could not acquire released port");
    station.reply("ERR fixture ends here");
    require(app.task.wait_for(std::chrono::seconds(4)) == std::future_status::ready,
            "Backup did not stop on missing station state");
    app.tick();
  }
}

void testBatteryRetry() {
  PortPair station;
  auto opt = stationOptions(station);
  Desktop app(opt);
  app.perform(Service);
  app.perform(SvcFbus);
  require(app.serviceForm.fbus, "Service bus selection");
  auto finishRead = [&] {
    require(app.task.wait_for(std::chrono::seconds(3)) == std::future_status::ready,
            "Service read did not finish");
    app.tick();
    require(!app.busy, "Service read left the GUI busy");
  };
  auto fbusFailure = [&](bool charger, bool released = true) {
    require(station.command() == (charger ? "fbus open charger" : "fbus open"),
            "Wrong bus or power source on service retry");
    station.reply(charger ? "FBUS OPEN gpio21=1" : "FBUS OPEN gpio21=0");
    if (charger) {
      for (unsigned i = 0; i < 30; ++i) {
        require(station.command() == "fbus read 100", "FBUS queried before the phone was ready");
        station.reply(i == 6 ? "FBUS 1e ff 00 d0 00 03 00 00 00 00 1e 2c" : "FBUS");
      }
    }
    const auto request = station.command();
    require(request.starts_with("fbus xact 5555") && request.find("1e000cd1") != std::string::npos,
            "Expected FBUS version query");
    // Two checksummed startup announcements in place of a version reply.
    const std::string boot = " 1e ff 00 d0 00 03 00 00 00 00 1e 2c";
    station.reply("FBUS" + boot + boot);
    require(station.command() == "fbus close", "Failed service must close before battery prompt");
    station.reply(released ? "FBUS CLOSED gpio21=0" : "FBUS CLOSED gpio21=1");
    if (!released) require(station.command() == "off", "Station did not request relay release");
    finishRead();
  };
  app.perform(SvcRead);
  fbusFailure(true, false);
  require(app.modal == Modal::Info && app.body.find("releasing") != std::string::npos,
          "Unconfirmed relay release allowed battery retry");
  app.perform(Cancel);
  app.perform(SvcRead);
  fbusFailure(true);
  require(app.modal == Modal::Question && app.question == Question::BatteryRead &&
              app.title.find("FBUS") != std::string::npos && app.focus == Cancel &&
              app.body.find("charged battery") != std::string::npos,
          "Missing retry instructions");
  app.key(Key::Escape);
  require(app.modal == Modal::Service && !app.busy && app.options.request.power == Power::BatteryRelay,
          "Cancel changed power mode or discarded the form");
  app.perform(SvcRead);
  fbusFailure(true);
  app.perform(Confirm);
  require(app.modal == Modal::Service && app.busy && app.options.request.power == Power::Button,
          "Battery retry did not restore the service form");
  fbusFailure(false);
  require(app.modal == Modal::Info && app.infoReturn == Modal::Service,
          "Battery failure must not loop");
  app.perform(Cancel);
  app.perform(SvcFbus);
  app.perform(Cancel);
  app.perform(PowerList);
  app.perform(Choice, int(Power::RelayOnly));
  app.perform(Service);
  app.perform(SvcRead);
  require(station.command() == "mbus open charger", "Expected charger for MBUS");
  station.reply("MBUS OPEN gpio21=1");
  const auto boot = mbusFrame(0xff, 0, 0xd0, Bytes{0}, 1);
  Bytes bad = boot;
  bad.back() ^= 1;
  for (auto fragment : {View(bad), View(boot).first(3), View(boot).subspan(3)}) {
    require(station.command() == "mbus read 20", "Unverified startup triggered service");
    station.reply("MBUS " + encode(fragment));
  }
  for (unsigned i = 0; i < 4; ++i) {
    require(station.command() == "mbus read 16", "Missing idle interval before service");
    station.reply("MBUS");
    require(station.command().starts_with("mbus xact 0000000000000000 "), "Missing wake-up");
    station.reply("MBUS");
    require(station.command().starts_with("mbus xact " + encode(mbusCommand(0x64, 1, true, {}, 0))),
            "Expected enable after boot");
    station.reply("MBUS " + encode(mbusAck(0x10, 0, 0)) + " " + encode(boot));
  }
  require(station.command() == "mbus close", "Unbounded MBUS retry");
  station.reply("MBUS CLOSED gpio21=0");
  finishRead();
  require(app.modal == Modal::Question && app.question == Question::BatteryRead &&
              app.title.find("MBUS") != std::string::npos, "Missing MBUS fallback");
  app.perform(Cancel);
  require(app.modal == Modal::Service, "Missing MBUS form after Cancel");
  opt.powerSpecified = false;
  require(Desktop(opt).options.request.power == Power::RelayOnly,
          "Opening the service tool again lost the selected power setup");
}

void test() {
  PortPair station;
  Desktop app(stationOptions(station));
  app.key(Key::F8);
  require(app.modal == Modal::Passthrough && app.bridge.mode == BridgeFbus, "F8 cable dialog");
  app.perform(BridgeMbus);
  app.perform(BridgeEcho);
  app.key(Key::Escape);
  require(app.modal == Modal::Passthrough && app.bridge.mode == BridgeMbus, "Echo lost its dialog");
  app.perform(BridgeEcho);
  app.perform(Choice, 2);
  require(app.bridge.echo == "off", "MBUS echo selection");
  app.perform(BridgeDsp);
  app.perform(BridgeStart);
  require(app.busy && station.command() == "fbus open 5510-dsp", "Wrong DSP open");
  station.reply("FBUS OPEN gpio21=0");
  require(station.command() == "fbus close", "Unsupported pin swap must close without polling");
  station.reply("FBUS CLOSED gpio21=0");
  finish(app);
  require(app.bridge.error.find("firmware") != std::string::npos, "No firmware upgrade hint");

  app.perform(BridgeMbus);
  app.perform(BridgeStart);
  require(station.command() == "mbus open charger", "MBUS omitted the selected relay");
  station.reply("MBUS OPEN gpio21=0");
  require(station.command() == "mbus close", "Unconfirmed charger allowed traffic");
  station.reply("MBUS CLOSED gpio21=0");
  finish(app);
  require(app.bridge.error.find("gpio21=1") != std::string::npos, "Relay mismatch went unnoticed");
  for (Control mode : {BridgeDsp, BridgeFbus, BridgeMbus, BridgeMbus}) {
    const bool mbus = mode == BridgeMbus;
    const std::string uart = mbus ? "mbus" : "fbus";
    const std::string prefix = mbus ? "MBUS" : "FBUS";
    const std::string suffix = mode == BridgeDsp ? " 5510-dsp" : "";
    const bool relay = mode != BridgeDsp && usesRelay(app.options.request.power);
    app.perform(mode);
    app.perform(BridgeStart);
    require(app.busy && station.command() == uart + " open" + (relay ? " charger" : suffix),
            "Wrong UART or charger used");
    app.perform(Write);
    app.perform(BridgePair);
    require(!app.bridge.pair && app.modal == Modal::Passthrough, "Busy bridge allowed a second task");
    station.reply(prefix + (relay ? " OPEN gpio21=1" : " OPEN gpio21=0") + suffix);
    const auto deadline = Clock::now() + std::chrono::seconds(5);
    int client = -1;
    bool transferred = false, closed = false, acked = false;
    const auto ack = mbusAck(0, 0x10, 7);
    const auto query = mbusCommand(0x64, 2, true, {}, 7);
    Bytes packet{0, 255, 13, 10};
    if (mbus) {
      packet = ack;
      append(packet, query);
    }
    while (Clock::now() < deadline) {
      auto cmd = station.command();
      app.tick();
      if (cmd == uart + " close") {
        require(transferred && app.stopping, "Premature station close");
        station.reply(prefix + " CLOSED gpio21=0");
        closed = true;
        break;
      }
      if (client < 0) {
        const auto path = app.copyText();
        require(path.starts_with("/dev/pts/"), "Ready port is missing or cannot be copied");
        client = open(path.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK);
        require(client >= 0, "Open desktop PTY");
        require(write(client, packet.data(), packet.size()) == ssize_t(packet.size()),
                "Send test packet");
      }
      if (cmd == uart + " read 4") {
        station.reply(prefix);
        if (transferred && !app.stopping) {
          uint8_t bytes[4]{};
          require(read(client, bytes, sizeof bytes) == 2 && bytes[0] == 0 && bytes[1] == 0xff,
                  "Binary response is corrupt");
          if (mode == BridgeDsp) app.key(Key::Escape);
          else app.perform(Stop);
        }
      } else {
        if (mbus && !acked) {
          require(cmd == "mbus xact " + encode(ack) + " 4", "Merged ACK with the next request");
          station.reply("MBUS " + encode(ack));
          acked = true;
          continue;
        }
        require(!transferred && cmd == uart + " xact " + encode(mbus ? query : packet) + " 4",
                "Wrong binary command");
        transferred = true;
        station.reply(prefix + (mbus ? " " + encode(query) : "") + " 00 ff");
      }
    }
    if (client >= 0) ::close(client);
    require(closed, "GUI stop never sent close");
    finish(app);
    require(app.bridge.error.empty() && app.bridge.status.sent == packet.size() && app.bridge.status.received == 2,
            "Incorrect transfer totals or failed shutdown");
    if (mbus) app.options.request.power = Power::Button;
  }
  app.perform(BridgeStart);
  app.perform(Stop);
  finish(app);
  app.perform(Cancel);
  require(app.modal == Modal::Closed && app.port == station.path, "Close lost the USB port");
}
}  // namespace
int main() {
  try {
    test();
    testBatteryRetry();
    testChargingWake();
    for (bool fb : {false, true}) {
      testSettingsReset(fb, reset_test::Scenario::Delayed);
      testSettingsReset(fb, reset_test::Scenario::Delayed, Power::BatteryRelay);
      testSettingsReset(fb, reset_test::Scenario::Delayed, Power::RelayOnly);
      testSettingsReset(fb, reset_test::Scenario::Delayed, Power::DualRelay, true);
      testSettingsReset(fb, reset_test::Scenario::Disconnect);
      testSettingsReset(fb, reset_test::Scenario::Rejected);
      testSettingsReset(fb, reset_test::Scenario::LostHold, Power::DualRelay, true);
    }
    std::cout << "PASS desktop MBUS/FBUS settings wait, disconnect, power release and backup ordering\n";
    std::cout << "PASS desktop FBUS wake, dual relay hold and release\n";
    std::cout << "PASS desktop passthrough sessions, pin-swap negotiation and cancellation\n";
  } catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
