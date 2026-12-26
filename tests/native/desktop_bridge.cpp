// Drive the actual GUI task and cancellation loop with a simulated station.
#include "desktop.hpp"
#include "service.hpp"
#include <fcntl.h>
#include <iostream>
#include <poll.h>
#include <pty.h>
#include <unistd.h>

namespace {
using namespace dct3;
using namespace dct3::ui;
using Clock = std::chrono::steady_clock;

struct PortPair {
  char path[128]{};
  int master, slave;
  PortPair() { require(openpty(&master, &slave, path, nullptr, nullptr) == 0, "openpty"); }
  ~PortPair() { ::close(slave); ::close(master); }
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
    std::cout << "PASS desktop passthrough sessions, pin-swap negotiation and cancellation\n";
  } catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
