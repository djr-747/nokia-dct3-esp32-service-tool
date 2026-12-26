#include "skin.hpp"
#include "power.hpp"

namespace dct3::ui {
void Desktop::bridgeAction(Control id) {
  if (id == Passthrough) {
    modal = Modal::Passthrough;
    owner = Nil;
    bridge.status = {};
    bridge.error.clear();
    setFocus(port.empty() || emulated() ? Port : bridge.mode);
    return;
  }
  if (modal != Modal::Passthrough) return;
  bridge.error.clear();
  if (id == BridgeStart) {
    startBridge();
    return;
  }
  if (id == BridgeEcho) {
    popup(BridgeEcho, {{"Wire", BridgeEcho, 0}, {"Local", BridgeEcho, 1},
                       {"Off", BridgeEcho, 2}},
          bridge.echo == "wire" ? 0 : bridge.echo == "local" ? 1 : 2, 104);
    return;
  }
  if (id == BridgePair) {
#ifndef _WIN32
    bridge.pair = !bridge.pair;
    setFocus(BridgePath);
#endif
  } else {
    bridge.mode = id;
    setFocus(id);
  }
  bridge.status = {};
}

void Desktop::startBridge() {
  require(!port.empty() && !emulated(), "Choose the USB port connected to the ESP32.");
  Options o;
  o.request.port = port;
  o.request.power = bridge.mode == BridgeDsp ? Power::Button : options.request.power;
  o.bus = bridge.mode == BridgeDsp ? "5510-dsp" : bridge.mode == BridgeMbus ? "mbus" : "fbus";
  if (bridge.mode == BridgeMbus) o.echo = bridge.echo;
  if (bridge.pair) {
    require(!bridge.tty.empty(), "Enter the bridge end of the serial port pair.");
    o.tty = fromText(bridge.tty);
  } else {
    o.portLink = fromText(bridge.link);
  }
  bridge.status = {};
  startTask("Opening serial passthrough...", [this, o = std::move(o)]
            (Completion& result, const Observer& obs) {
    result.passthrough = true;
    passthrough(o, obs, [this](const BridgeStatus& status) {
      std::lock_guard guard(mutex);
      pendingBridge = status;
    });
  });
  lastResult = "Starting";
  setFocus(Stop);
}

void Desktop::paintBridge(Canvas& c) {
  Skin p{c, *this};
  constexpr int width = 612, height = 430;
  Rect dialog{(w - width) / 2, (h - height) / 2, width, height};
  p.window(dialog, "Serial passthrough");
  const int x = dialog.x + 16, right = dialog.x + width - 16, inner = right - x;
  int y = dialog.y + 40;
  p.word(x, y + 12, "ESP32 port");
  p.input({x + 105, y, inner - 125, 24}, Port, port, "Choose the USB port on the station");
  p.push({right - 20, y, 20, 24}, PortList, "");
  y += 44;
  p.group({x, y, inner, 119}, "Phone connection");
  const bool dsp = bridge.mode == BridgeDsp;
  const bool mbus = bridge.mode == BridgeMbus;
  p.choice(x + 14, y + 24, BridgeFbus, "FBUS", !mbus && !dsp, true);
  p.choice(x + 14, y + 51, BridgeMbus, "MBUS", mbus, true);
  p.choice(x + 14, y + 78, BridgeDsp, "5510 Music DSP", dsp, true);
  p.word(x + 170, y + 24, "115200  8N1     TX 18   RX 19");
  p.word(x + 170, y + 51, "9600      8O1     Single wire");
  p.word(x + 170, y + 78, "115200  8N1     TX 19   RX 18     (swapped)");
  p.word(x + 404, y + 51, "Echo", Normal, mbus ? Black : Shadow);
  p.combo({right - 118, y + 39, 104, 24}, mbus ? BridgeEcho : Nil,
          !mbus ? "" : bridge.echo == "wire" ? "Wire" : bridge.echo == "local" ? "Local" : "Off");
  auto note = [&](int middle, const std::string& text, Color ink) {
    p.value({x + 11, middle - 9, inner - 22, 18}, text, text, Normal, ink);
  };
  note(y + 101, dsp ? "Power the DSP separately. Relay off. Do not swap the wires twice."
                    : bridgePowerHint(options.request.power), dsp ? Navy : Deep);
  y += 138;
  p.group({x, y, inner, 76}, "Serial port for the service tool");
#ifdef _WIN32
  p.word(x + 14, y + 24, "Bridge end");
  p.input({x + 119, y + 12, inner - 133, 24}, BridgePath, bridge.tty, "COM port, e.g. COM8");
  note(y + 54, "Use a virtual COM pair. Open the other end in the service tool.", Deep);
#else
  p.choice(x + 14, y + 24, BridgePair, "Use existing pair", bridge.pair);
  p.input({x + 170, y + 12, inner - 184, 24}, BridgePath, bridge.pair ? bridge.tty : bridge.link,
          bridge.pair ? "Bridge end, e.g. /dev/tnt0" : "Optional link, e.g. /tmp/dct3-com");
  note(y + 54, bridge.pair ? "Open the other end of the pair in the service tool."
                           : "Start creates a virtual serial port. Stop removes the port and link.",
       Deep);
#endif
  y += 88;
  const auto& status = bridge.status;
  const bool running = !status.endpoint.empty();
  p.well({x, y, inner, 64});
  if (!bridge.error.empty()) {
    auto lines = p.wrap(bridge.error, inner - 24, Normal);
    for (int i = 0; i < std::min(3, int(lines.size())); ++i)
      p.value({x + 7, y + 5 + i * 18, inner - 14, 18}, lines[i], bridge.error, Normal, Red);
  } else {
    const string state = !busy ? "Stopped" : stopping ? "Stopping..." :
                         running ? "Running" : "Starting...";
    p.word(x + 10, y + 18, state, Bold, running && !stopping ? 0x006026 : Navy);
    if (running) {
      p.value({x + 111, y + 8, inner - 276, 20},
              clipped(status.endpoint, inner - 282, c, Fixed, true), status.endpoint, Fixed);
      p.word(right - 155, y + 18, "Ctrl+C copies port", Normal, Deep);
    }
    p.word(x + 10, y + 43, "Sent   " + std::to_string(status.sent) + " bytes", Fixed);
    p.word(x + 273, y + 43, "Received   " + std::to_string(status.received) + " bytes", Fixed);
  }
  y = dialog.y + height - 40;
  p.push({right - 300, y, 94, 27}, BridgeStart, "Start");
  p.push({right - 199, y, 94, 27}, Stop, "Stop");
  p.push({right - 94, y, 94, 27}, Cancel, "Close");
}
}  // namespace dct3::ui
