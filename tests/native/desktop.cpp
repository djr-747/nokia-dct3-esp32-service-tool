// Exercise the desktop controller without a window server or a real serial port.
#include "desktop.hpp"
#include "eeprom.hpp"
#include "provision.hpp"
#include "image_fixture.hpp"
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
    require(app.items.size() == 7 && app.items.front().title.find(
                std::to_string(m.board.i2c.kib) + " KiB") != std::string::npos,
            "Wrong menu capacity");
    for (const auto action : {EeBackup, EeRead, EeCheck, EeRepair, EeProvision,
                              EeVerify, EeRestore})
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

void testEepromProvision(const fs::path& dir) {
  const auto& m = modelOf("5110");
  Options options;
  options.request.model = &m;
  options.output = dir;
  Desktop app(options);
  openMemory(app);
  pick(app, EeProvision);
  require(app.modal == Modal::EepromProvision, "EEPROM provision dialog did not open");
  TestCanvas canvas;
  app.paint(canvas);
  auto has = [&](Control id) {
    return std::count_if(app.controls.begin(), app.controls.end(),
                         [id](const Hit& h) { return h.id == id; }) == 1;
  };
  require(has(EepInput) && has(EepInputBrowse) && has(EepImei) && has(EepCobba) &&
              has(EepReadCobba) && has(EepSeccode) && has(EepFlashCrc) && has(EepOutput) &&
              has(EepReadIdentity) && has(EepFbus) && has(EepBuild),
          "EEPROM provision dialog lacks identity fields");
  app.perform(EepFbus);
  require(app.eepromForm.fbus, "EEPROM provision FBUS selector did not enable");
  app.perform(EepFbus);
  require(!app.eepromForm.fbus, "EEPROM provision FBUS selector did not disable");
  app.eepromForm.input = pathText(dir / "browse-start.bin");
  app.perform(EepInputBrowse);
  require(app.modal == Modal::Browser && app.owner == EepInputBrowse,
          "EEPROM file chooser did not open");
  app.browserText.clear();
  app.perform(NewFolder);
  require(app.modal == Modal::Browser && app.error.find("Enter a new folder name") != std::string::npos,
          "New folder without a name should report an error");
  app.browserText = "created-eeprom-folder";
  app.perform(NewFolder);
  const auto created = fs::canonical(dir / "created-eeprom-folder");
  require(fs::is_directory(created) && fs::equivalent(app.folder, created),
          "New folder did not create and enter the folder");
  app.perform(Cancel);
  require(app.modal == Modal::EepromProvision, "Cancel from EEPROM chooser did not return to form");
  app.port.clear();
  app.perform(EepReadIdentity);
  require(!app.busy && app.modal == Modal::EepromProvision && app.lastResult == "Error" &&
              app.progress.find("Select a port") != std::string::npos,
          "EEPROM identity read without a port should stay in the dialog");
  app.perform(EepReadCobba);
  require(!app.busy && app.modal == Modal::EepromProvision && app.lastResult == "Error" &&
              app.progress.find("Select a port") != std::string::npos,
          "EEPROM COBBA read without a port should stay in the dialog");
  Desktop emu(options);
  emu.port = "emu:8210";
  emu.perform(EeProvision);
  emu.perform(EepReadIdentity);
  require(!emu.busy && emu.modal == Modal::EepromProvision && emu.lastResult == "Error" &&
              emu.progress.find("physical ESP32 bridge") != std::string::npos,
          "EEPROM identity read rejects an emulator port");
  Bytes image(m.board.i2c.bytes());
  for (size_t i = 0; i < image.size(); ++i) image[i] = uint8_t(i * 13u + 5u);
  const auto source = dir / "eeprom-provision-source.bin";
  const auto target = dir / "eeprom-provision-result.bin";
  saveNew(source, image);
  app.eepromForm.input = pathText(source);
  app.eepromForm.imei = "490154208210015";
  app.eepromForm.cobba = "00160010";
  app.eepromForm.seccode = "12345";
  app.eepromForm.output = pathText(target);
  app.perform(EepBuild);
  finishOffline(app);
  const auto cobba = decode("00160010");
  auto id = buildIdentity(m, "490154208210015", View(cobba));
  auto expected = image;
  provisionEeprom(expected, m, id, "12345");
  require(readFile(target) == expected && readFile(source) == image &&
              checkEeprom(m, readFile(target)).changes == 0,
          "Desktop EEPROM provisioning produced an incorrect or damaged image");
}

void testChecksumPrompt(const fs::path& dir) {
  auto good = image_fixture::make();
  auto bad = good;
  bad[0x200100 - 0x200000] ^= 0x5A;  // breaks the MCU checksum
  const auto goodPath = dir / "image-good.fls";
  const auto badPath = dir / "image-bad.fls";
  saveNew(goodPath, good);
  saveNew(badPath, bad);
  auto makeOptions = [&] {
    auto o = parse({"write", "--fast", "--model", "8210", "--port", "COM1", "--scope", "full",
                    "--custom", "--base", pathText(goodPath), pathText(badPath)});
    return o;
  };
  auto waitTask = [](Desktop& app) {
    require(app.busy && app.task.valid(), "Desktop task did not start");
    app.task.wait();
    app.tick();
  };
  {
    Desktop app({});
    app.options = makeOptions();
    app.port = "COM1";
    app.source = pathText(goodPath);
    app.output = pathText(dir / "prompt-fixed.fls");
    app.perform(Write);
    waitTask(app);
    require(app.modal == Modal::Question && app.checksumQuestion &&
                app.title == "Image checksum mismatch" &&
                app.body.find("MCU checksum") != std::string::npos,
            "GUI did not prompt on an image checksum mismatch");
    TestCanvas canvas;
    app.paint(canvas);
    require(std::count_if(app.controls.begin(), app.controls.end(),
                          [](const Hit& h) { return h.id == ChecksumFix; }) == 1 &&
                std::count_if(app.controls.begin(), app.controls.end(),
                              [](const Hit& h) { return h.id == ChecksumContinue; }) == 1,
            "Checksum prompt lacks fix/continue choices");
    app.perform(ChecksumFix);
    waitTask(app);
    require(app.modal == Modal::Question && !app.checksumQuestion &&
                app.approved.fixChecksums && app.approved.approval.size() == 64 &&
                app.body.find("WARNING: Image checksum mismatch") == std::string::npos,
            "Fix checksums did not re-enter the normal write review");
    app.perform(Cancel);
    require(app.modal == Modal::Closed && !app.busy && app.approved.approval.empty(),
            "Cancel after checksum fix kept write approval");
  }
  {
    Desktop app({});
    app.options = makeOptions();
    app.port = "COM1";
    app.source = pathText(goodPath);
    app.output = pathText(dir / "prompt-kept.fls");
    app.perform(Write);
    waitTask(app);
    require(app.modal == Modal::Question && app.checksumQuestion,
            "Second GUI checksum prompt missing");
    app.perform(ChecksumContinue);
    waitTask(app);
    require(app.modal == Modal::Question && !app.checksumQuestion &&
                app.approved.allowChecksumMismatch && !app.approved.fixChecksums &&
                app.body.find("WARNING: Image checksum mismatch") != std::string::npos,
            "Continue anyway did not keep the mismatch warning in write review");
    app.perform(Cancel);
  }
}

void testProvisionIdentity() {
  Completion result;
  parseServiceIdentityLine(
      "Phone IMEI 350115302196359  Original IMEI 350115302196359  "
      "COBBA 00ad4945  MSID 837ff0b2e1a79b67aed1e81894  Flash CRC 78a9f62c",
      result);
  parseServiceIdentityLine("Security code 12345", result);
  parseServiceIdentityLine("Product serial MR1283284   ", result);
  require(result.imei == "350115302196359" && result.cobba == "00ad4945" &&
              result.msid == "837ff0b2e1a79b67aed1e81894" &&
              result.flashCrc == "78a9f62c" && result.seccode == "12345" &&
              result.serial == "MR1283284",
          "MBUS service identity parser");
  Completion fbus;
  parseServiceIdentityLine("FBUS Software version V  6.04", fbus);
  parseServiceIdentityLine("FBUS Security code 54321", fbus);
  parseServiceIdentityLine("FBUS Product serial AB1234567", fbus);
  parseServiceIdentityLine(
      "FBUS Phone IMEI 490154203237518  Original IMEI 490154203237518  "
      "COBBA 12345678  MSID 0102030405060708090a0b0c0d  Flash CRC aabbccdd",
      fbus);
  require(fbus.imei == "490154203237518" && fbus.cobba == "12345678" &&
              fbus.seccode == "54321" && fbus.serial == "AB1234567",
          "FBUS service identity parser");

  ProvisionForm form;
  form.imei = "old";
  form.cobba = "old";
  form.seccode = "00000";
  form.serial = "OLDSERIAL";
  applyProvisionIdentity(form, result);
  require(form.imei == result.imei && form.cobba == result.cobba &&
              form.seccode == "12345" && form.serial == "MR1283284",
          "Provision identity fields are prepopulated");
  Completion invalid;
  parseServiceIdentityLine("Security code ?????", invalid);
  parseServiceIdentityLine("Product serial ????????", invalid);
  const auto saved = form;
  applyProvisionIdentity(form, invalid);
  require(form.imei == saved.imei && form.cobba == saved.cobba &&
              form.seccode == saved.seccode && form.serial == saved.serial,
          "Invalid service identity values do not overwrite provision fields");
  EepromProvisionForm eform;
  eform.imei = "old";
  eform.cobba = "old";
  eform.seccode = "00000";
  eform.flashCrc = "old";
  applyEepromProvisionIdentity(eform, result);
  require(eform.imei == result.imei && eform.cobba == result.cobba &&
              eform.seccode == "12345" && eform.flashCrc == result.flashCrc,
          "EEPROM provision identity fields are prepopulated");
  const auto savedEeprom = eform;
  applyEepromProvisionIdentity(eform, invalid);
  require(eform.imei == savedEeprom.imei && eform.cobba == savedEeprom.cobba &&
              eform.seccode == savedEeprom.seccode && eform.flashCrc == savedEeprom.flashCrc,
          "Invalid service identity values do not overwrite EEPROM fields");

  Desktop app({});
  app.port.clear();
  app.perform(Provision);
  require(app.modal == Modal::Provision, "Provision dialog did not open");
  TestCanvas canvas;
  app.paint(canvas);
  auto has = [&](Control id) {
    return std::count_if(app.controls.begin(), app.controls.end(),
                         [id](const Hit& h) { return h.id == id; }) == 1;
  };
  require(has(ProvReadIdentity) && has(ProvFbus) && has(ProvReadCobba) && has(ProvBuild),
          "Provision dialog lacks MBUS/FBUS identity controls");
  app.perform(ProvFbus);
  require(app.provisionForm.fbus, "Provision FBUS selector did not enable");
  app.perform(ProvFbus);
  require(!app.provisionForm.fbus, "Provision FBUS selector did not disable");
  app.perform(ProvReadIdentity);
  require(!app.busy && app.modal == Modal::Provision && app.lastResult == "Error" &&
              app.progress.find("Select a port") != std::string::npos,
          "Provision identity read without a port should stay in the dialog");
  Desktop emu({});
  emu.port = "emu:8210";
  emu.perform(Provision);
  emu.perform(ProvReadIdentity);
  require(!emu.busy && emu.modal == Modal::Provision && emu.lastResult == "Error" &&
              emu.progress.find("physical ESP32 bridge") != std::string::npos,
          "Provision identity read rejects an emulator port");
}

}  // namespace

int main() {
  const auto dir = fs::absolute("build/native/desktop-" + std::to_string(getpid()));
  try {
    require(fs::create_directory(dir), "Cannot make test workspace");
    testSelection();
    test(dir);
    testChecksumPrompt(dir);
    testProvisionIdentity();
    testEepromProvision(dir);
    fs::remove_all(dir);
    std::cout << "Desktop text selection, LCD defaults, I2C menus, offline repair and restore review passed\n";
  } catch (const std::exception& e) {
    std::cerr << e.what() << "\n";
    return 1;
  }
}
