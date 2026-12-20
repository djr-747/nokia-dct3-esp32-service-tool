// Exercise the desktop controller without a window server or a real serial port.
#include "desktop.hpp"
#include "eeprom.hpp"
#include <algorithm>
#include <iostream>
#include <unistd.h>

using namespace dct3;
using namespace dct3::ui;
namespace {
struct TestCanvas final : Canvas {
  void fill(Rect, Color) override {}
  void text(int, int, const std::string&, Face, Color) override {}
  int measure(const std::string& s, Face) override {
    return 8 * std::count_if(s.begin(), s.end(), [](unsigned char c) { return (c & 0xc0) != 0x80; });
  }
  void clip(Rect) override {}
  void unclip() override {}
  Color pixel(int, int) override { return 0; }
};

void testSelection() {
  Desktop app({});
  TestCanvas canvas;
  auto box = [&](Control id, int part = 0) {
    app.paint(canvas);
    for (auto& hit : app.controls)
      if (hit.id == id && hit.v == part) return hit.box;
    throw Error("Missing selectable text");
  };
  app.perform(ClearLog);
  app.say("AéB\nsecond line\nthird");
  auto pane = box(LogArea);
  auto x = pane.x, y = pane.y + 8, h = Desktop::LogHeight;
  app.press(canvas, x + 8, y);
  app.mouse(canvas, x + 16, y);
  app.release(canvas, x + 16, y);
  require(app.copyText() == "é", "Selection split a UTF-8 character");
  app.press(canvas, x + 24, y + h);
  app.release(canvas, x + 8, y);
  require(app.copyText() == "éB\nsec", "Backwards multiline selection");
  app.press(canvas, x + 16, y + h, true);
  app.release(canvas, x + 16, y + h);
  require(app.copyText() == "second line", "Double click should copy one line");
  app.key(Key::Other, "a", true);
  require(app.copyText() == "AéB\nsecond line\nthird", "Select entire log");
  app.port = "COM33";
  app.progress = "Selected board " + std::string(128, 'x');
  app.busy = true;
  auto status = box(StatusArea);
  app.press(canvas, status.x, status.y);
  app.release(canvas, status.x, status.y);
  auto before = app.progress;
  app.progress = "new status";
  require(app.copyText() == before, "Lost or truncated the selected live status");
  auto port = box(StatusArea, 1);
  app.press(canvas, port.x + 24, port.y);
  app.release(canvas, port.x + 40, port.y);
  require(app.copyText() == "33", "Status substring selection");
  app.key(Key::Other, "A", true);
  require(app.copyText() == "COM33", "Select complete status field");
  for (int i = 0; i < 3000; ++i) app.say("line " + std::to_string(i));
  pane = box(LogArea);
  app.press(canvas, pane.x, pane.y + 8, true);
  app.release(canvas, pane.x, pane.y + 8);
  auto first = app.copyText();
  app.say("new output");
  app.paint(canvas);
  require(first == "line " + std::to_string(3000 - app.logRows) && app.copyText() == first &&
              app.logFromEnd == 1, "Selection moved when the live log rolled over");
  app.key(Key::Home);
  require(app.logFromEnd == 3000 - app.logRows, "Log Home");
  app.key(Key::End);
  app.say("following");
  require(app.logFromEnd == 0, "End should resume following new messages");
  app.busy = false;
  app.key(Key::F1);
  require(app.modal == Modal::Info && app.title == "Quick start", "Help shortcut");
  app.key(Key::Escape);
  app.perform(ClearLog);
  require(app.copyText().empty(), "Clear retained selected text");
  auto input = box(Port);
  app.press(canvas, input.x + 1, input.y + 1);
  app.release(canvas, input.x + 1, input.y + 1);
  require(app.copyText() == "COM33", "Field copy changed");
}

void pick(Desktop& app, Control id) {
  const auto item = std::find_if(app.items.begin(), app.items.end(),
                                 [id](const Item& entry) { return entry.id == id; });
  require(app.modal == Modal::Popup && item != app.items.end(), "Missing desktop menu entry");
  app.perform(Choice, int(item - app.items.begin()));
}
void openMemory(Desktop& app) {
  app.perform(Menu, 1);
  pick(app, SerialMemoryMenu);
}
void selectInput(Desktop& app, Control op, const fs::path& file) {
  openMemory(app);
  pick(app, op);
  require(app.modal == Modal::Browser && app.owner == op, "No EEPROM file picker");
  app.browserText = pathText(fs::absolute(file));
  app.perform(fs::is_directory(file) ? Folder : SelectPath);
}
void finishOffline(Desktop& app) {
  require(app.busy && app.task.valid(), "Offline task did not start");
  app.task.wait();
  app.tick();
  require(!app.busy && app.lastResult == "Done", "Offline EEPROM task failed: " + app.progress);
}
void test(const fs::path& dir) {
  Options options;
  options.request.port = pathText(dir / "no-device");
  for (const auto& m : models) {
    options.request.model = &m;
    Desktop app(options);
    require(app.lcd() == (m.panel != Panel::None), "Incorrect default LCD state");
    if (app.lcd()) {
      app.perform(Lcd);
      require(!app.lcd(), "LCD opt-out failed");
    }
    openMemory(app);
    if (!m.board.i2c.kib) {
      require(app.modal == Modal::Info && !app.busy, "Serial EEPROM offered on NOR-only model");
      continue;
    }
    require(app.items.size() == 6 && app.items.front().title.find(
                std::to_string(m.board.i2c.kib) + " KiB") != std::string::npos,
            "Wrong menu capacity");
    for (const auto action : {EeBackup, EeRead, EeCheck, EeRepair, EeVerify, EeRestore})
      require(std::count_if(app.items.begin(), app.items.end(), [action](const Item& item) {
                return item.id == action;
              }) == 1, "Missing EEPROM action");
  }
  const auto& m = modelOf("5110");
  options.request.model = &m;
  options.output = dir;
  options.fast = true;  // The EEPROM menu must not inherit NOR fast-write mode.
  options.request.power = Power::Button;
  Desktop app(options);
  Bytes original(m.board.i2c.bytes());
  for (unsigned i = 0; i < original.size(); ++i) original[i] = uint8_t(i * 13);
  const auto valid = checkEeprom(m, original).corrected;
  const auto pair = dir / "backup";
  require(fs::create_directory(pair), "Cannot make test directory");
  saveNew(pair / "A.bin", valid);
  saveNew(pair / "B.bin", valid);
  saveText(pair / "pair.txt", "DCT3-I2C/1 5110 2048 " + hash(valid) + " " + hash(Bytes{1}) + "\n");
  selectInput(app, EeCheck, pair / "pair.txt");
  finishOffline(app);
  auto damaged = valid;
  damaged[0x3e] ^= 1;
  saveNew(dir / "bad.bin", damaged);
  selectInput(app, EeRepair, dir / "bad.bin");
  finishOffline(app);
  unsigned repaired = 0;
  for (const auto& entry : fs::directory_iterator(dir)) {
    if (!entry.path().filename().string().starts_with("5110-eeprom-repair-")) continue;
    ++repaired;
    require(readFile(entry.path()) == valid, "Repaired copy incorrect");
  }
  require(repaired == 1 && readFile(dir / "bad.bin") == damaged, "Repair altered the input");
  for (const auto& source : {pair, pair / "pair.txt", pair / "A.bin"}) {
    selectInput(app, EeRestore, source);
    const bool raw = source.filename() == "A.bin";
    const auto& o = app.approved;
    require(app.modal == Modal::Question && !app.busy && o.eepromAction == "restore" &&
                !o.fast && o.request.power == Power::Button && o.request.overwrite &&
                o.files.size() == 1 && o.files.front() == (raw ? source : pair) &&
                o.approval == hash(valid) && app.body.find(o.approval) != std::string::npos &&
                (app.body.find("Raw file") != std::string::npos) == raw,
            "Incorrect whole-chip restore review");
    app.perform(Cancel);
    require(!app.busy && app.approved.approval.empty() && app.modal == Modal::Closed,
            "Cancel retained EEPROM write approval");
  }
}
}  // namespace

int main() {
  const auto dir = fs::absolute("build/native/desktop-" + std::to_string(getpid()));
  try {
    require(fs::create_directory(dir), "Cannot make test workspace");
    testSelection();
    test(dir);
    fs::remove_all(dir);
    std::cout << "Desktop text selection, LCD defaults, I2C menus, offline repair and restore review passed\n";
  } catch (const std::exception& e) {
    std::cerr << e.what() << "\n";
    return 1;
  }
}
