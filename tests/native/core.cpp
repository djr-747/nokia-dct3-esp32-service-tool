// Offline tests. The bridge is scripted and has no OS port handle.
#include "desktop.hpp"
#include "eeprom.hpp"
#include "provision.hpp"
#include "imagecheck.hpp"
#include "knk.hpp"
#include "service.hpp"
#include "store.hpp"
#include "viewer.hpp"
#include "json.hpp"
#include "zip.hpp"
#include "survey.hpp"
#include "../../firmware/handset/xfer_codec.h"
#include <family_images.h>
#include <emulator_images.h>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <fstream>
#include <future>
#include <numeric>
#include <iostream>
#include <sstream>
#include <thread>

using namespace dct3;
namespace {
unsigned tests = 0;
void check(bool ok, const std::string& what) {
  require(ok, "Test failed: " + what);
  ++tests;
}
// Wait for the worker before consuming its results. A tight event loop can
// starve the task on an instrumented build. A completion may start another job.
void finishDesktopJobs(ui::Desktop& desktop) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (desktop.busy) {
    require(desktop.task.valid(), "Busy desktop has no pending job");
    require(desktop.task.wait_until(deadline) == std::future_status::ready,
            "Timed out waiting for " + desktop.progress);
    desktop.tick();
  }
}
template <class Test>
void reject(Test fn, const std::string& what) {
  try {
    fn();
  } catch (const Error&) {
    ++tests;
    return;
  }
  throw Error("Expected rejection: " + what);
}
Bytes bytes(std::string_view s) { return {s.begin(), s.end()}; }
void writeWord(Bytes& data, unsigned pos, uint32_t value) {
  for (unsigned i = 0; i < 4; ++i) data[pos + 3 - i] = uint8_t(value >> (i * 8));
}
void copyAt(Bytes& data, unsigned pos, std::string_view text) {
  std::copy(text.begin(), text.end(), data.begin() + pos);
}
Bytes testImage() {
  Bytes data(2 * MiB, 255);
  data[0] = 0x20;
  data[1] = 0x65;
  copyAt(data, 0x100, "V 5.31\n28-06-01\nNSM-3\n");
  copyAt(data, 0x14d358, "PPM");
  data[0x14d35b] = 0;
  copyAt(data, 0x14d35c, "V 05.31\n28-06-01\nNSM-3\n");
  data[0x14d358 + 40] = 'A';
  data[0x1d0000] = 42;
  return data;
}
Bytes record(unsigned a, View data) {
  unsigned n = unsigned(data.size());
  Bytes out{11, uint8_t(a >> 16), uint8_t(a >> 8), uint8_t(a),
            0,  uint8_t(n >> 16), uint8_t(n >> 8), uint8_t(n),
            255};
  for (auto v : data) out[4] -= v;
  for (int i = 1; i < 8; ++i) out[8] -= out[i];
  append(out, data);
  return out;
}
void externalEeprom(const fs::path& dir) {
  unsigned count = 0;
  for (const auto& m : models) {
    const auto& memory = m.board.i2c;
    if (!memory.kib) continue;
    ++count;
    Bytes data(memory.bytes());
    for (size_t i = 0; i < data.size(); ++i) data[i] = uint8_t(11 * i + 9);
    const auto before = data;
    const auto checked = checkEeprom(m, data);
    const auto twice = checkEeprom(m, checked.corrected);
    check(checked.records.size() >= 2 && checked.changes && !twice.changes &&
              twice.corrected == checked.corrected && before == data,
          std::string(m.name) + " checksum repair reaches a fixed point");
    for (const auto& r : checked.records)
      std::copy_n(checked.corrected.begin() + r.offset, r.width, data.begin() + r.offset);
    check(data == checked.corrected, "Only EEPROM checksum bytes changed");
    reject([&] { checkEeprom(m, View(data).first(data.size() - 1)); }, "Truncated EEPROM");
    data.push_back(0xff);
    reject([&] { checkEeprom(m, data); }, "Oversized EEPROM");
    reject([&] { checkEeprom(m, Bytes(memory.bytes(), 255)); }, "Uniform EEPROM");
  }
  check(modelOf("8250").board.supply == modelOf("8210").board.supply &&
            modelOf("8210").board.supply == Supply::Ramp56C3,
        "8210 and 8250 share the 5.6 V supply ramp");
  check(modelOf("2100").board.supply == modelOf("3610").board.supply &&
            modelOf("5210").board.supply == Supply::Ramp54,
        "2100, 3610 and 5210 share the 5.4 V supply ramp");
  check(count == 11 && modelOf("5110").board.i2c.banked() &&
            modelOf("6110").board.i2c.bytes() == 8192 && modelOf("3210").board.i2c.scl == 3 &&
            !modelOf("5510").board.i2c.kib, "External EEPROM profile sizes and clock pins");
  const auto& car = modelOf("6090");
  const auto& chip6090 = car.board.i2c;
  {
    const std::array<uint8_t, 4> serial{0x00, 0x60, 0x90, 0x42};
    const std::array<uint8_t, 4> stock{0x94, 0x53, 0x45, 0x0B};
    const auto board = buildIdentity(car, "490154206090013", View(serial));
    check(board.flashCrc == stock, "6090 uses the NME-3 5.13 A flash CRC");
  }
  check(car.config == 0x61 && car.busc == 0x6a0f6120 && car.ramKib == 128 &&
            !car.apiRecovery() && car.panel == Panel::None && car.board.earlyHpi &&
            car.board.genOut1Vpp && car.needsResidentWriter() && !car.vpp() &&
            chip6090.bytes() == 8192 && !chip6090.banked() && chip6090.scl == 2 &&
            chip6090.writeControl == 3 && chip6090.records == RecordMap::Nme3 &&
            profileStatus(car) == "Experimental",
        "GM8B 2061, headless RS01, external D601 and controlled NOR supply");
  check(parse({"id", "--model", "6090", "--port", "absent"}).request.power == Power::Button &&
            parse({"id", "--model", "6090", "--port", "absent", "--power", "dual-relay"})
                    .request.power == Power::DualRelay,
        "6090 defaults to a manual start and preserves explicit power choices");
  reject([&] { parse({"gui", "--model", "6090", "--lcd"}); }, "6090 has no LCD loader");
  reject([&] { flashProfile("6090@1D"); }, "6090 requires a 2 MiB flash");
  reject([&] { flashProfile("6090@4I"); }, "6090 has no mapped A21");
  Bytes nme3(chip6090.bytes(), 1);
  nme3[0x74] = 7;
  nme3[0x75] = 9;
  const auto sums = checkEeprom(car, nme3);
  check(sums.records.size() == 2 && sums.records[0].offset == 0x3c &&
            sums.records[0].width == 4 && sums.records[1].offset == 0x14a &&
            sums.records[1].width == 2 && be(sums.corrected, 0x3c, 4) == 60 &&
            be(sums.corrected, 0x14a, 2) == 266 + 6 + 8 &&
            sums.corrected[0x11e] == 1 && sums.corrected[0x11f] == 1,
        "NME-3 uses its own sum width, range and calibration coverage");
  const auto& up8t = modelOf("6110").board;
  check(up8t.genOut1Vpp && up8t.i2c.scl == 2 && up8t.i2c.writeControl == 3 &&
            up8t.link == LinkPreset::Slow && !modelOf("6110").compressed(),
        "UP8T flash enable and EEPROM protection use separate MAD2 pins");
  Bytes known(2048, 1);
  known[0x74] = 0x91;
  known[0x75] = 0xa8;
  auto result = checkEeprom(modelOf("5110"), known);
  check(be(result.corrected, 0x3e, 2) == 62 && be(result.corrected, 0x11e, 2) == 220,
        "Big-endian record and tune checksums exclude two correction bytes");
  for (const char* phone : {"6110", "6130", "6150", "8810"}) {
    const auto& m = modelOf(phone);
    Bytes data(m.board.i2c.bytes(), 1);
    data[0x74] = 0xa7;
    data[0x75] = 0x3c;
    const unsigned field = m.board.i2c.records == RecordMap::Nsm1 ? 0x164 : 0x11e;
    const auto report = checkEeprom(m, data);
    check(be(report.corrected, field, 2) == field - 0x42 && report.corrected[0x74] == 0xa7 &&
              report.corrected[0x75] == 0x3c && report.records.back().offset == field,
          std::string(phone) + " omits both calibration bytes from the tune checksum");
    auto stale = report.corrected;
    stale[field + 1] ^= 14;
    const auto repaired = checkEeprom(m, stale);
    check(repaired.changes == 1 && repaired.corrected == report.corrected,
          "Repair of one stale checksum preserves all calibration data");
  }
  auto source = dir / "eeprom.bin", fixed = dir / "fixed.bin";
  saveNew(source, known);
  reject([&] { run(parse({"eeprom", "check", "--model", "5110", pathText(source)}), {}); },
         "Bad checksum must fail check");
  run(parse({"eeprom", "repair", "--model", "5110", pathText(source), "-o", pathText(fixed)}), {});
  run(parse({"eeprom", "check", "--model", "5110", pathText(fixed)}), {});
  check(readFile(source) == known && readFile(fixed) == result.corrected,
        "Offline repair preserves original");
  reject([&] { run(parse({"eeprom", "repair", "--model", "5110", pathText(source), "-o",
                           pathText(source)}), {}); }, "In-place EEPROM repair");
  reject([&] { parse({"eeprom", "read", "--model", "5510", "--port", "none", "-o", "out"}); },
         "Flash-only handset");
  reject([&] { parse({"eeprom", "restore", "--model", "5110", "--start", "200000"}); },
         "No partial EEPROM writes");
  reject([&] { run(parse({"eeprom", "restore", "--model", "5110", "--port", "absent",
                          pathText(source), "-o", pathText(dir / "missing")}), {}); },
         "EEPROM restore needs approval");

  auto api = parse({"id", "--model", "6150", "--port", "test", "--internal-ram"});
  check(api.request.internalRam && !api.request.lcd.value_or(true), "Internal RAM has no LCD");
  for (const auto flag : {"--lcd", "--compress-read", "--ram-kib", "--bt2", "--busc"}) {
    std::vector<std::string> args{"read", "--port", "test", "--model", "6150", "--internal-ram", flag};
    if (std::string_view(flag) == "--ram-kib") args.push_back("128");
    if (std::string_view(flag) == "--busc") args.push_back("6a0f6120");
    if (std::string_view(flag) == "--bt2") args.push_back("loader.bin");
    reject([&] { parse(args); }, std::string("Unsafe recovery option ") + flag);
  }
  reject([] { parse({"id", "--model", "3210", "--port", "test", "--internal-ram"}); },
         "Wrong HPI window");
  reject([] { parse({"id", "--model", "6150", "--port", "emu:1234", "--internal-ram"}); },
         "Internal RAM reader on the emulator protocol");
  reject([] { parse({"write", "--model", "6150", "--port", "test", "--internal-ram"}); },
         "Internal RAM NOR writes");
  reject([&] { parse({"eeprom", "restore", "--model", "5110", "--port", "test", "--internal-ram",
                      "--overwrite-eeprom", "--confirm", hash(known), "-o", "out", pathText(source)}); },
         "Internal RAM replacement EEPROM bytes");
  const auto rescue = dir / "rescue";
  fs::create_directories(rescue);
  saveNew(rescue / "A.bin", known);
  saveNew(rescue / "B.bin", known);
  saveText(rescue / "pair.txt", "DCT3-I2C/1 5110 2048 " + hash(known) + " unbound\n");
  reject([&] { (void)reviewEeprom(modelOf("5110"), rescue); },
         "Desktop must reject an unbound pair before showing restore approval");
  auto refuseBeforePort = [](const Options& job, const std::string& reason) {
    try {
      eepromCommand(job, {});
    } catch (const Error& e) {
      check(std::string_view(e.what()).find(reason) != std::string_view::npos,
            "EEPROM rejected before opening serial port: " + reason + " (" + e.what() + ")");
      return;
    }
    throw Error("Unexpected access to an unapproved EEPROM");
  };
  auto offline = parse({"eeprom", "read", "--model", "6090", "--port", "absent",
                        "-o", pathText(dir / "no-hardware.bin")});
  auto fileOnly = car;
  fileOnly.config = 0;
  offline.request.model = &fileOnly;
  for (const auto* action : {"read", "backup", "verify", "restore", "refresh"}) {
    offline.eepromAction = action;
    refuseBeforePort(offline, "offline EEPROM operations only");
  }
  for (const auto& invalid : {source, rescue}) {
    auto guarded = parse({"eeprom", "restore", "--model", "5110", "--port", "absent",
                          "--overwrite-eeprom", "--confirm", hash(known), "--base", pathText(invalid),
                          "-o", pathText(dir / "guard"), pathText(source)});
    refuseBeforePort(guarded, invalid == source ? "paired backup directory" : "no COBBA binding");
  }
  auto refresh = parse({"eeprom", "refresh", "--model", "5110", "--port", "absent", "--internal-ram",
                        "--overwrite-eeprom", "--confirm", hash(known), "-o", pathText(dir / "no-write"),
                        pathText(rescue)});
  refresh.approval = hash(result.corrected);
  refuseBeforePort(refresh, "--confirm");
  refresh.approval = hash(known);
  refresh.files = {source};
  refuseBeforePort(refresh, "matching pair");
  refresh.files = {rescue};
  refresh.request.internalRam = false;
  refuseBeforePort(refresh, "no COBBA binding");
  refresh.eepromAction = "restore";
  refuseBeforePort(refresh, "no COBBA binding");

  {
    // Offline external-EEPROM provisioning maps every known external record
    // layout, writes the stable canonical SIMlock pair, preserves the input,
    // and reaches a checksum-clean, idempotent result.
    struct Map {
      const char* model;
      uint16_t flid, simlOff, orig, faid704, faid706, faid705, faid707, sec;
      uint8_t pairs;
      bool verbatim, newKey;
    };
    static constexpr Map maps[] = {
        {"3210", 0x14, 0x20, 0x13C, 0, 0, 0, 0, 0x6C8, 10, true, false},
        {"5110", 0x14, 0x20, 0x5C, 0x304, 0x32C, 0x334, 0x335, 0x2A0, 1, false, true},
        {"5110i", 0x18, 0x44, 0x25C, 0x500, 0x528, 0x530, 0x531, 0x4A0, 20, true, false},
        {"5130", 0x14, 0x20, 0x5C, 0, 0, 0, 0, 0x2A0, 1, true, true},
        {"5190", 0x14, 0x20, 0x13C, 0, 0, 0, 0, 0x4A8, 10, true, false},
        {"6090", 0x14, 0x20, 0x5C, 0, 0, 0, 0, 0x328, 1, true, true},
        {"6110", 0x14, 0x20, 0x5C, 0, 0, 0, 0, 0x380, 1, false, true},
        {"6130", 0x14, 0x20, 0x5C, 0, 0, 0, 0, 0x3B0, 1, false, true},
        {"6150", 0x14, 0x20, 0x5C, 0, 0, 0, 0, 0x3CC, 1, false, false},
        {"6190", 0x14, 0x20, 0x13C, 0, 0, 0, 0, 0x4A8, 10, true, false},
        {"8810", 0x14, 0x20, 0x5C, 0, 0, 0, 0, 0x17F4, 1, true, true},
    };
    const auto cobba = decode("00160010");
    for (const auto& row : maps) {
      const auto& model = modelOf(row.model);
      Bytes data(model.board.i2c.bytes());
      for (size_t i = 0; i < data.size(); ++i) data[i] = uint8_t(i * 29u + 7u);
      const auto before = data;
      auto id = buildIdentity(model, "490154208210015", View(cobba));
      provisionEeprom(data, model, id, "12345");
      check(checkEeprom(model, data).changes == 0,
            std::string(row.model) + " offline provisioned EEPROM checksum clean");
      check(std::equal(id.imei.begin(), id.imei.end(), data.begin()) &&
                std::equal(id.imeiBcd.begin(), id.imeiBcd.end(), data.begin() + 0x0C) &&
                std::equal(id.faid.begin(), id.faid.end(), data.begin() + row.flid),
            std::string(row.model) + " offline provisioned low identity records");
      const auto canonical2 = encodeRom6Lock2(id.algo, View(cobba));
      if (row.verbatim)
        check(std::equal(id.lock1.begin(), id.lock1.end(), data.begin() + row.simlOff) &&
                  std::equal(canonical2.begin(), canonical2.end(),
                             data.begin() + row.simlOff + 12),
              std::string(row.model) + " offline provisioned verbatim pair");
      else
        check(!std::equal(id.lock1.begin(), id.lock1.end(), data.begin() + row.simlOff),
              std::string(row.model) + " offline provisioned masked pair");
      for (unsigned pair = 1; pair < row.pairs; ++pair)
        check(std::equal(data.begin() + row.simlOff,
                         data.begin() + row.simlOff + 24,
                         data.begin() + row.simlOff + pair * 24),
              std::string(row.model) + " offline provisioned pair slot");
      const auto luhn = uint8_t(luhnDigit(id.imei14) << 4) ^ 0x65u;
      bool orig = true;
      for (size_t i = 0; i < 7; ++i)
        orig &= data[row.orig + i] == uint8_t(id.imeiBcd[i] ^ 0x65u);
      orig &= data[row.orig + 7] == luhn;
      check(orig, std::string(row.model) + " offline original IMEI mirror");
      static constexpr std::array<uint8_t, 4> oldKey = {0x00, 0xFF, 0xFF, 0xFF};
      static constexpr std::array<uint8_t, 4> newKey = {0xE2, 0x16, 0x3B, 0xBC};
      const auto& key = row.newKey ? newKey : oldKey;
      const std::array<uint8_t, 4> packed{5, 0x12, 0x34, 0x50};
      for (size_t i = 0; i < 4; ++i)
        check(data[row.sec + i] == uint8_t(packed[i] ^ uint8_t(id.imei15[11 + i]) ^ key[i]),
              std::string(row.model) + " offline security-state cipher");
      check(data[row.sec + 4] == 0 && data[row.sec + 5] == 0 &&
                be(data, row.sec + 6, 2) ==
                    ((std::accumulate(id.imei15.begin(), id.imei15.end(), 17u)) & 0xFFFFu),
            std::string(row.model) + " offline security-state checksum");
      if (row.faid704) {
        check(std::equal(data.begin() + row.faid704, data.begin() + row.faid704 + 8,
                         data.begin() + row.faid706) && data[row.faid705] == 1 &&
                  data[row.faid707] == 1,
              std::string(row.model) + " offline FAID mirror records");
      }
      const auto once = data;
      provisionEeprom(data, model, id, "12345");
      check(data == once && before != data,
            std::string(row.model) + " offline provisioning fixed point");
      Bytes uniform(model.board.i2c.bytes(), 0x5A);
      reject([&] { provisionEeprom(uniform, model, id, "12345"); },
             std::string(row.model) + " rejects a uniform EEPROM");
    }
    auto id5110 = buildIdentity(modelOf("5110"), "490154208210015", View(cobba));
    Bytes sample(modelOf("5110").board.i2c.bytes());
    for (size_t i = 0; i < sample.size(); ++i) sample[i] = uint8_t(i * 7u + 3u);
    reject([&] { provisionEeprom(sample, modelOf("5110"), id5110, "1234"); },
           "external provisioning requires a five-digit security code");
    const auto src = dir / "ee-provision-in.bin";
    const auto out = dir / "ee-provision-out.bin";
    saveNew(src, sample);
    run(parse({"eeprom", "provision", "--model", "5110", "--imei", "490154208210015",
               "--msid", encode(View(id5110.msid.data(), id5110.msid.size())),
               pathText(src), "-o", pathText(out)}), {});
    auto expected = sample;
    provisionEeprom(expected, modelOf("5110"), id5110, "12345");
    check(readFile(out) == expected && readFile(src) == sample &&
              checkEeprom(modelOf("5110"), readFile(out)).changes == 0,
          "CLI external EEPROM provisioning uses MSID and preserves input");
    const auto deadOut = dir / "ee-provision-killed-faid.bin";
    run(parse({"eeprom", "provision", "--model", "5110", "--imei", "490154208210015",
               "--cobba", "00160010", "--flash-crc", "deadfa1d", pathText(src), "-o",
               pathText(deadOut)}),
        {});
    auto deadId = buildIdentity(modelOf("5110"), "490154208210015", View(cobba),
                                View(KilledFaidFlashSeed.data(), KilledFaidFlashSeed.size()));
    check(deadId.flashCrc == KilledFaidFlashSeed &&
              std::equal(deadId.faid.begin(), deadId.faid.end(), readFile(deadOut).begin() + 0x14) &&
              checkEeprom(modelOf("5110"), readFile(deadOut)).changes == 0,
          "CLI external EEPROM provisioning accepts the NokiX killed-FAID seed");
    reject([&] { run(parse({"eeprom", "provision", "--model", "5110", "--imei",
                            "490154208210015", "--cobba", "00160010", pathText(src),
                            "-o", pathText(out)}), {}); },
           "external EEPROM provisioning refuses an existing output");
    reject([&] { parse({"eeprom", "provision", "--model", "5510", "--imei",
                        "490154208210015", "--cobba", "00160010", pathText(src), "-o",
                        pathText(dir / "no-i2c.bin")}); },
           "external EEPROM provisioning rejects a flash-only model");
  }

  using namespace dct3::ui;
  Desktop desktop(parse({"gui", "--model", "5110", "--port", "unused-for-review"}));
  desktop.output = pathText(dir);
  desktop.options.fast = true;
  desktop.options.files = {source};
  desktop.options.request.overwrite = true;
  desktop.perform(SerialMemoryMenu);
  check(desktop.modal == Modal::Popup && desktop.items.size() == 7 &&
            desktop.items.front().title.find("2 KiB") != std::string::npos,
        "Desktop offers whole-chip operations for selected EEPROM size");
  desktop.perform(Choice, 6);
  check(desktop.modal == Modal::Browser && desktop.owner == EeRestore, "EEPROM file picker");
  desktop.browserText = pathText(fs::absolute(fixed));
  desktop.perform(SelectPath);
  check(desktop.modal == Modal::Question && !desktop.busy &&
            desktop.approved.command == "eeprom" && desktop.approved.eepromAction == "restore" &&
            !desktop.approved.fast && desktop.approved.approval == hash(result.corrected) &&
            desktop.approved.files == std::vector{fs::absolute(fixed)} &&
            desktop.body.find("Raw file") != std::string::npos &&
            desktop.approved.output.parent_path() == dir / "5110-NSE-1_unassigned" &&
            desktop.approved.output.filename().string().ends_with("_EEPROM-restore"),
        "EEPROM review isolated from NOR options");
  desktop.key(Key::Enter);
  check(desktop.modal == Modal::Closed && !desktop.busy && desktop.approved.approval.empty(),
        "Enter cancels an EEPROM restore");
  saveNew(dir / "A.bin", result.corrected);
  saveNew(dir / "B.bin", result.corrected);
  saveText(dir / "pair.txt", "DCT3-I2C/1 5110 2048 " + hash(result.corrected) + " " + hash(known));
  desktop.perform(EeRestore);
  desktop.browserText = pathText(fs::absolute(dir / "pair.txt"));
  desktop.perform(SelectPath);
  check(desktop.modal == Modal::Question &&
            desktop.body.find("handset must match") != std::string::npos &&
            desktop.approved.files == std::vector{fs::absolute(dir)}, "Paired EEPROM restore");
  desktop.perform(Cancel);
  desktop.perform(EeCheck);
  desktop.browserText = pathText(fs::absolute(dir / "pair.txt"));
  desktop.perform(SelectPath);
  finishDesktopJobs(desktop);
  check(!desktop.busy && desktop.lastResult == "Done" && desktop.options.files == std::vector{source},
        "Offline desktop EEPROM check preserves NOR state");
  Desktop other(parse({"gui", "--model", "5510"}));
  other.perform(SerialMemoryMenu);
  check(other.modal == Modal::Info && !other.busy, "No I2C menu on NOR-only profiles");
}

void surveyTables(const fs::path& dir) {
  // Construct artificial data records in bus order. The second selector
  // width and the wildcard are independent of the chip catalogue.
  auto table = [](bool wide, std::initializer_list<uint32_t> ids) {
    Bytes data{0x55, 0x44, 0x33};
    unsigned index = 0;
    for (auto id : ids) {
      if (wide) data.push_back(0);
      data.push_back(++index);
      add32(data, id);
      data.push_back(0xff);
      data.push_back(0xff);
    }
    return data;
  };
  fs::create_directories(dir / "3330" / "release");
  fs::create_directories(dir / "3410");
  auto raw = table(false, {0x00898896, 0x0089ffff, 0x00200090, 0x00898896});
  saveNew(dir / "3330" / "release" / "a.fls", raw);
  saveNew(dir / "3410" / "b.FLS", table(true, {0x00200090, 0x00898896, 0x0089fefe}));
  saveNew(dir / "3410" / "one.fls", table(true, {0x00898890, 0x00898890, 0x0089ffff}));
  raw.resize(3 + 2 * 7 - 1);
  saveNew(dir / "3410" / "cut.fls", raw);
  const auto report = surveyFirmware(dir);
  check(report.find("4 images, 2 with tables, 2 distinct tables, 2 models") != std::string::npos &&
            report.find("| `00898896` | 1, 2, 4 | 3330, 3410 |") != std::string::npos,
        "Detect both selector widths and merge repeated entries");
  check(report.find("0089FEFE") != std::string::npos && report.find("0089FFFF") == std::string::npos &&
            report.find("00898890") == std::string::npos,
        "Report leads near known parts and exclude wildcards and weak matches");
}
void basics() {
  check(hash({}) == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
        "SHA empty");
  check(hash(bytes("abc")) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
        "SHA abc");
  check(hash(Bytes(1000000, 'a')) ==
            "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0",
        "SHA million");
  check(crc(bytes("123456789")) == 0xcbf43926, "IEEE CRC32");
  check(decode(encode(bytes("binary data"))) == bytes("binary data"), "hex round trip");
  reject([] { (void)decode("0123ab9"); }, "odd bytes");
  reject([] { (void)number("xxx"); }, "bad number");
  reject([] { (void)modelOf("NHM-5"); }, "ambiguous product");
  check(modelOf("nsm-3").settings == 0x3d0000 && modelOf("3210").vpp(), "models");
  for (const auto& m : models) {
    check(m.mib == 1 || m.mib == 2 || m.mib == 4, "geometry");
    check(m.ppm[0] > Base && m.ppm[0] < m.preserve() && m.preserve() <= m.end(), "partitions");
    check(exampleChip(m).size() == m.size(), "default plan capacity");
  }
  {
    auto layout = [](std::vector<std::string> args) {
      args.insert(args.begin(), "layout");
      std::string result;
      run(parse(args), {[&](const auto& row) { result += row + "\n"; }, {}, {}});
      return result;
    };
    auto top = layout({"--model", "6210", "--chip", "00898896"});
    check(top.find("200000-5EFFFF  000000-3EFFFF  000000-3EFFFF  63 x 64 KiB") != std::string::npos &&
          top.find("5F0000-5FFFFF  3F0000-3FFFFF  3F0000-3FFFFF  8 x 8 KiB") != std::string::npos,
          "Linear A21 CPU, file and chip offsets");
    auto direct = layout({"--model", "5210", "--chip", "00898896"});
    check(direct.find("3F0000-3FFFFF  1F0000-1FFFFF  3F0000-3FFFFF") != std::string::npos &&
          direct.find("400000-5FFFFF  200000-3FFFFF  000000-1FFFFF") != std::string::npos,
          "Direct A21 CPU, file and chip offsets");
    auto bottom = layout({"--model", "6250", "--chip", "00898897", "--detail"});
    check(bottom.find("200000-201FFF") != std::string::npos &&
          bottom.find("20E000-20FFFF") != std::string::npos &&
          bottom.find("71 sectors") != std::string::npos, "Individual bottom sectors");
    check(layout({"--model", "6210", "--chip", "001F00C8"}).find("unconfirmed") ==
              std::string::npos &&
              layout({"--model", "5110", "--chip", "0089889C"}).find("unconfirmed") ==
                  std::string::npos,
          "New flash families publish confirmed erase geometry");
    check(layout({"--model", "6210", "--chip", "001F00C9", "--detail"}).find("71 sectors") !=
              std::string::npos &&
              layout({"--model", "5110", "--chip", "001F00A3", "--detail"}).find("4 sectors") !=
                  std::string::npos,
          "Atmel 49BV sector maps match the device geometry");
    check(layout({"--model", "8210", "--chip", "000122C4", "--detail"}).find("35 sectors") !=
              std::string::npos &&
              layout({"--model", "5110", "--chip", "00890099", "--detail"}).find("11 sectors") !=
                  std::string::npos &&
              layout({"--model", "5110", "--chip", "008900A2", "--detail"}).find("16 sectors") !=
                  std::string::npos,
          "AMD 29LV160, Intel boot-block and uniform maps have exact sector counts");
    check(layout({"--model", "5110", "--chip", "000122DA", "--detail"}).find("19 sectors") !=
              std::string::npos,
          "AMD 29LV800 map has 19 boot and main sectors");
    reject([&] { layout({"--model", "6210"}); }, "layout without ID");
    reject([&] { layout({"--model", "6210", "--chip", "00B00048"}); }, "wrong layout capacity");
  }
  check(parse({"emu-flash", "--stay", "image.fls"}).request.port == "emu:8210", "emulator default");
  check(parse({"gui", "--port", "emu:8210", "--stay"}).stay, "desktop park preference");
  {
    auto f = parse({"write", "--fast", "--model", "8210", "--port", "COM1", "-o", "x.fls",
                    "img.fls"});
    check(f.fast && !f.verify && f.source.empty(), "fast write parse without base");
    auto fv = parse({"write", "--fast", "--verify", "--model", "8210", "--port", "COM1", "-o",
                     "x.fls", "img.fls"});
    check(fv.verify, "fast write verify parse");
    auto nv = parse({"write", "--base", "before", "--no-verify", "--model", "8210", "--port",
                     "COM1", "-o", "x.fls", "img.fls"});
    check(!nv.fast && !nv.verify, "safe write no-verify parse");
    auto fp = parse({"plan", "--fast", "--model", "8210", "--verify", "img.fls"});
    check(fp.fast && fp.verify && fp.source.empty(), "fast plan can preview a write without Base");
    auto p = parse({"provision", "--model", "8210", "--mcu", "mcu", "--ppm", "ppm", "--eeprom",
                    "ee", "--imei", "490154208210015", "--serial", "TEST00001", "-o", "out"});
    check(p.serial == "TEST00001", "provision serial parse");
    auto zr = parse({"verify", "--compress-read", "--busc", "590f6520", "--ram-kib", "128",
                     "page.fls"});
    check(zr.request.compressRead && zr.request.busc == 0x590f6520u &&
              zr.request.ramKib == 128,
          "compressed read and BusC overrides parse");
    auto zw = parse({"write", "--fast", "--compress-write", "--model", "8210", "--port", "COM1",
                     "-o", "x.fls", "img.fls"});
    check(zw.request.compressWrite && zw.request.compressRead, "explicit LZ4 write keeps LZ4 reads");
    for (auto command : {"gui", "read", "backup", "verify", "preflight", "emu-flash", "write"}) {
      std::vector<std::string> args{command};
      const bool writer = args[0] == "write" || args[0] == "emu-flash";
      if (args[0] == "write") args.insert(args.end(), {"--base", "before"});
      if (writer) args.push_back("after");
      auto defaults = parse(args);
      check(defaults.request.compressRead && defaults.request.compressWrite,
            std::string(command) + " prefers LZ4 by default");
      args.push_back("--no-compress-read");
      check(!parse(args).request.compressRead, "raw read control");
      if (writer || args[0] == "gui" || args[0] == "preflight") {
        args.back() = "--no-compress-write";
        auto raw = parse(args);
        check(raw.request.compressRead && !raw.request.compressWrite,
              "raw write keeps compressed readback");
      }
    }
    reject([] { parse({"verify", "--compress-read", "--no-compress-read"}); },
           "conflicting read modes");
    reject([] { parse({"gui", "--no-compress-write", "--compress-write"}); },
           "conflicting write modes");
    reject([] { parse({"backup", "--no-compress-write"}); }, "write flag on backup");
    auto rescue = parse({"read", "--model", "6150", "--port", "test", "--internal-ram"});
    check(!rescue.request.compressRead && !rescue.request.compressWrite &&
              modelOf("6150").compressed() && !modelOf("6110").compressed(),
          "6150 regular loader can use LZ4, internal RAM and 64 KiB boards use raw");
    auto tw = parse({"write", "--fast", "--pup-timing", "6,1,2", "--read-timing", "3,3,3",
                     "--reply-timing", "6,6,16", "--model", "8210", "--port", "COM1", "-o",
                     "x.fls", "img.fls"});
    check(tw.request.pupTiming && tw.request.pupTiming->setup == 6 &&
              tw.request.pupTiming->low == 1 && tw.request.pupTiming->high == 2 &&
              tw.request.readTiming && tw.request.readTiming->low == 3 &&
              tw.request.readTiming->high == 3 && tw.request.readTiming->gap == 3 &&
              tw.request.replyTiming && tw.request.replyTiming->low == 6 &&
              tw.request.replyTiming->high == 6 && tw.request.replyTiming->gap == 16,
          "resident payload timing overrides parse");
    reject([] {
      (void)parse({"read", "--pup-timing", "0,1,1", "page.fls"});
    }, "zero PUP payload timing");
    reject([] {
      (void)parse({"read", "--read-timing", "3,3", "page.fls"});
    }, "short read timing list");
    reject([] {
      (void)parse({"read", "--reply-timing", "6,6,41", "page.fls"});
    }, "out-of-range reply timing");
    reject([] {
      (void)parse({"read", "--compress-read", "--busc", "0", "page.fls"});
    }, "zero BusC override");
    reject([] {
      (void)parse({"read", "--compress-read", "--ram-kib", "64", "page.fls"});
    }, "out-of-range RAM override");
  }
  reject([] { run(parse({"read", "--port", "not-an-open-port", "-o", "unused.fls"}), {}); },
         "USB needs a model");
  reject([] { run(parse({"pulse", "--port", "emu:8210", "--ms", "100"}), {}); },
         "no physical relay on virtual cable");
  check(parse({"read", "--start", "20aff0", "--end", "20aff1"}).request.end == 0x20aff2,
        "inclusive end");
  reject([] { (void)parse({"write", "--oops", "foo"}); }, "unknown option");
  reject([] { (void)parse({"read", "--lcd", "--no-lcd"}); }, "conflicting LCD choices");
  reject([] { (void)parse({"emu-flash", "--scope", "blank", "--start", "201000"}); },
         "missing erase end");
  reject([] { (void)parse({"write", "--port", "auto", "img.fls"}); }, "write missing base");
  check(parse({"plan", "--model", "8210", "--scope", "eeprom", "--base", "x", "settings.bin"})
                .target.scope == Scope::Eeprom,
        "eeprom scope parse");
  reject([] { (void)parse({"emu-run", "--port", "emu:8210", "--port", "COM1"}); },
         "repeated option");
  reject(
      [] {
        auto o = parse({"emu-run", "--port", "/dev/ttyUSB0"});
        run(o, {});
      },
      "never route emu-run to USB");
  reject([] { (void)connectEmulator("emu:badhost:8210"); }, "non-local endpoint");
  reject([] { (void)connectEmulator("emu:80"); }, "out of range");
}
void virtualOrder() {
  unsigned writable = 0;
  for (const auto& chip : chips) {
    if (!chip.stationWritable()) continue;
    ++writable;
    Bytes base(chip.size(), 0x55), target = base;
    auto settings = chip.end() - Main;
    for (auto i : {0u, 7u, chip.size() / 2 - 1, chip.size() / 2, chip.size() - 1})
      target[i] = 0xea;
    for (auto map : {FlashMap::Direct, FlashMap::Linear}) {
      auto p = plan(chip, base, target, settings, 0, map, WriteOrder::Ascending);
      auto result = base;
      uint32_t end = Base;
      bool ascending = p.sectors.front().start == Base;
      for (const auto& s : p.sectors) {
        ascending &= s.start >= end && s.size == chip.sectorSize(s.start, map);
        uint32_t addr = s.start;
        unsigned erases = 0;
        for (const auto& batch : s.batches) {
          for (const auto& j : batch.jobs) {
            ascending &= j.address >= addr && j.address < s.start + s.size;
            addr = j.address;
            erases += j.op == Op::Erase;
          }
          executeOffline(result, chip, batch, map);
        }
        ascending &= erases == 1;
        end = s.start + s.size;
      }
      check(ascending && end == chip.end() && result == target,
            "ascending differential order and partial-sector preservation");
      auto physical = plan(chip, base, target, settings, 0, map);
      check(physical.sectors.back().start == Base, "physical recovery still leaves vectors last");
    }
  }
  check(writable == 51, "all writable NOR schedules checked");
  const auto& m = modelOf("5210");
  for (auto id : {"008988C4", "008988C5"}) {
    const auto& c = chipOf(id);
    Bytes image(c.size(), 0x55), target = image;
    std::fill_n(target.begin() + 0x1ffff9, 19, 0x66);
    auto p = fastPlan(m, c, target, Scope::Range, 0x3ffff9, 0x40000c, true, true);
    check(p.sectors.size() == 2 && p.sectors[0].start < 0x400000 &&
              p.sectors[1].start == 0x400000 && p.eraseCount == 2,
          "ascending fast emulator order across A21");
    for (const auto& s : p.sectors)
      for (const auto& b : s.batches) executeOffline(image, c, b, m.flashMap(true));
    identical(target, image);
    auto full = fastPlan(m, c, target, Scope::Full, 0, 0, false, true);
    check(full.sectors.size() == 71 && full.sectors.front().start == Base &&
              full.sectors.back().start + full.sectors.back().size == m.end(),
          "virtual fast full plan starts with vectors and ends at last sector");
  }
}
void fastWrite() {
  auto& m = modelOf("8210");
  auto& c = chipOf("008988C2");
  Bytes old(c.size(), 0x55), target(c.size(), 0xff);
  target[0] = 0x20;
  target[1] = 0x65;
  target[0x340000 - Base + 7] = 0x42;
  target[0x3d0000 - Base + 0x26] = 0x99;
  auto full = fastPlan(m, c, target, Scope::Full);
  check(full.sectors.size() == 39 && full.eraseCount == 39, "fast full plan erases all sectors");
  check(full.sectors.back().start == Base, "fast plan leaves reset vectors last");
  for (auto& sec : full.sectors) {
    check(sec.batches.front().jobs.front().op == Op::EraseBlind,
          "fast sector starts with blind erase");
    for (auto& b : sec.batches) (void)b.encode();
  }
  for (auto& sec : full.sectors)
    for (auto& b : sec.batches) executeOffline(old, c, b);
  identical(target, old);

  Bytes programImage(c.size(), 0x55), programTarget = programImage;
  programTarget[0x300000 - Base] = 0x12;
  programTarget[0x3d0000 - Base] = 0x42;
  auto program = fastPlan(m, c, programTarget, Scope::Program);
  check(program.sectors.size() == 29 && program.eraseCount == 29,
        "fast program excludes settings sectors");
  for (auto& sec : program.sectors)
    for (auto& b : sec.batches) executeOffline(programImage, c, b);
  check(std::equal(programTarget.begin(), programTarget.begin() + (0x3d0000 - Base),
                   programImage.begin()) &&
            programImage[0x3d0000 - Base] == 0x55,
        "fast program preserves settings sector");

  Bytes eepromImage(c.size(), 0x55), eepromTarget = eepromImage;
  // File offset 7 is in the program, outside the requested EEPROM scope.
  eepromTarget.at(7) = 0x12;
  eepromTarget[0x3d0000 - Base + 0x26] = 0x99;
  auto eeprom = fastPlan(m, c, eepromTarget, Scope::Eeprom);
  check(eeprom.sectors.size() == 10 && eeprom.eraseCount == 10 &&
            eeprom.sectors.front().start >= m.settings,
        "fast EEPROM plan covers only settings sectors");
  for (auto& sec : eeprom.sectors)
    for (auto& b : sec.batches) executeOffline(eepromImage, c, b);
  identical(View(eepromTarget).subspan(m.settings - Base), View(eepromImage).subspan(m.settings - Base));
  check(std::all_of(eepromImage.begin(), eepromImage.begin() + (m.settings - Base),
                    [](uint8_t b) { return b == 0x55; }),
        "fast EEPROM write preserves program");

  Bytes rangeTarget(c.size(), 0xff);
  const auto address = Base + 1;
  rangeTarget.at(address - Base) = 0x42;
  reject(
      [&] { (void)fastPlan(m, c, rangeTarget, Scope::Range, address, address + 1); },
      "fast partial sector needs base or full-sector range");
  auto partial = fastPlan(m, c, rangeTarget, Scope::Range, address, address + 1, true);
  Bytes rb(c.size(), 0x11);
  for (auto& sec : partial.sectors)
    for (auto& b : sec.batches) executeOffline(rb, c, b);
  identical(View(rangeTarget).first(Main), View(rb).first(Main));
  check(rb[Main] == 0x11, "Fast partial range leaves adjacent sectors untouched");
  check(scopeTouchesSettings(m, Scope::Full) && scopeTouchesSettings(m, Scope::Eeprom) &&
            !scopeTouchesSettings(m, Scope::Program) &&
            !scopeTouchesSettings(m, Scope::Range, Base, 0x3d0000) &&
            scopeTouchesSettings(m, Scope::Range, 0x3d0000, 0x3e0000),
        "settings scope detection");

  auto probe = probeBatch(target, Base, 1);
  auto erase = full.sectors.back().batches.front().jobs.front();
  Batch bad;
  bad.jobs = {probe.jobs[0], erase};
  reject([&] { (void)bad.encode(); }, "blind erase must be first job in a batch");
}
void compressedTransfers() {
  check(modelOf("8210").busc == 0x590f6520u && modelOf("8210").ramKib == 256 &&
            modelOf("8210").compressed(),
        "8210 BusC/SRAM inventory");
  check(modelOf("5210").busc == 0x590f6520u && modelOf("5210").ramKib == 512 &&
            modelOf("5210").compressed(),
        "5210 BusC/SRAM inventory");
  check(modelOf("3410").busc == 0xee176520u && modelOf("3410").ramKib == 512,
        "3410 BusC/SRAM inventory");
  check(modelOf("6210").busc == 0x7f0f6120u && modelOf("6210").ramKib == 512,
        "6210 BusC/SRAM inventory");
  check(modelOf("7110").busc == 0x590f6120u && modelOf("7110").compressed(),
        "7110 BusC inventory");
  check(modelOf("8810").busc == 0x6a0f6520u && modelOf("8810").ramKib == 256,
        "8810 BusC inventory");
  check(modelOf("5110").busc == 0x6a0f6120u && modelOf("5110").ramKib == 64 &&
            !modelOf("5110").compressed(),
        "64 KiB 5110 stays on raw RS01");
  for (const auto& m : models) {
    check(m.busc != 0 && (m.ramKib == 64 || m.ramKib >= 128),
          "every profile has an inventory entry");
    if (m.config) {
      check(m.config == uint8_t(m.busc >> 8) &&
                &secondaryFor(m.config) == (m.config == 0x61 ? &secondary61 : &secondary) &&
                &guestSecondaryFor(m.config) ==
                    (m.config == 0x61 ? &guestSecondary61 : &guestSecondary),
            "hardware and emulator BT2 startup selection");
    }
    check(m.compressed() == (m.busc != 0 && m.ramKib >= 128 && m.config != 0),
          "compression capability follows BusC, SRAM and BT2 config");
  }

  std::vector<uint16_t> hash(DCT3_XFER_HASH);
  auto roundTrip = [&](const Bytes& raw, bool requireLz4 = false) {
    Bytes frame(DCT3_XFER_HEADER + raw.size());
    const auto len = dct3_xfer_build(raw.data(), raw.size(), frame.data(), frame.size(), hash.data());
    check(len >= DCT3_XFER_HEADER && len <= DCT3_XFER_HEADER + raw.size(),
          "frame built within bound");
    check(dct3_xfer_get32(frame.data()) == DCT3_XFER_PREFIX &&
              dct3_xfer_get32(frame.data() + 4) == DCT3_XFER_MAGIC,
          "frame prefix and magic");
    Bytes out(raw.size());
    size_t produced = 0;
    uint32_t codec = 9, wire = 0;
    check(dct3_xfer_parse(frame.data(), len, out.data(), out.size(), &produced, &codec, &wire),
          "framed block decodes");
    check(produced == raw.size() && out == raw &&
              dct3_xfer_get32(frame.data() + 16) == wire,
          "framed round trip and wire length");
    if (requireLz4) check(codec == DCT3_XFER_LZ4 && wire < raw.size(), "LZ4 reduces block");
    return std::make_pair(frame, len);
  };
  const Bytes blank(4096, 0xff);
  auto blankFrame = roundTrip(blank, true);
  Bytes pattern(4096);
  for (size_t i = 0; i < pattern.size(); ++i) {
    pattern[i] = uint8_t((i % 64u) < 32u ? 0x55 : uint8_t(i * 13u + (i >> 5)));
  }
  roundTrip(pattern);
  Bytes random(4096);
  uint32_t rng = 0x12345678u;
  for (auto& b : random) {
    rng = rng * 1664525u + 1013904223u;
    b = uint8_t(rng >> 24);
  }
  roundTrip(random);
  Bytes maxRaw(DCT3_XFER_MAX_RAW);
  for (size_t i = 0; i < maxRaw.size(); ++i) maxRaw[i] = uint8_t(i < 4096 ? 0 : (i % 23));
  roundTrip(maxRaw);

  // Corrupt payload, CRC, lengths and decoder bounds must fail closed.
  Bytes bad = blankFrame.first;
  bad[bad.size() - 1] ^= 1;
  Bytes out(4096);
  size_t produced = 0;
  check(!dct3_xfer_parse(bad.data(), bad.size(), out.data(), out.size(), &produced, nullptr,
                         nullptr),
        "payload corruption rejected");
  bad = blankFrame.first;
  dct3_xfer_put32(bad.data() + 20, dct3_xfer_get32(bad.data() + 20) ^ 1);
  check(!dct3_xfer_parse(bad.data(), bad.size(), out.data(), out.size(), &produced, nullptr,
                         nullptr),
        "raw CRC mutation rejected");
  bad = blankFrame.first;
  dct3_xfer_put32(bad.data() + 16, 0x10000u);
  check(!dct3_xfer_parse(bad.data(), bad.size(), out.data(), out.size(), &produced, nullptr,
                         nullptr),
        "wire length mutation rejected");
  check(!dct3_xfer_parse(blankFrame.first.data(), blankFrame.second, out.data(), 2048,
                         &produced, nullptr, nullptr),
        "decompression output bound enforced");
  const uint8_t zeroOffset[] = {0x10, 'a', 0x00, 0x00};
  check(!dct3_lz4_decompress(zeroOffset, sizeof zeroOffset, out.data(), out.size(), &produced),
        "zero LZ4 offset rejected");
  const uint8_t shortToken[] = {0xf0};
  check(!dct3_lz4_decompress(shortToken, sizeof shortToken, out.data(), out.size(), &produced),
        "truncated LZ4 length rejected");
  uint8_t tiny[1];
  check(dct3_lz4_compress(blank.data(), blank.size(), tiny, 1, hash.data()) == 0,
        "compressor output bound enforced");
}
void images(const fs::path& dir) {
  auto& m = modelOf("8210");
  auto data = testImage();
  auto i = inspect(data);
  check(!i.packed && i.matches.size() == 1 && i.tags.size() == 2, "full image detection");
  check(ppmStart(m, data) == 0x34d358 && i.tags[1].pack == "A", "custom PPM");
  checkProduct(m, data);
  checkBanks(data);
  reject([] { checkBanks(Bytes(2 * MiB, 255)); }, "mirrored banks");
  auto other = data;
  other[12] = 7;
  other[0x14d800] = 5;
  other[0x1d0000] = 9;
  auto program = compose(m, data, {other}, {});
  check(program[12] == 7 && program[0x14d800] == 5 && !changesSettings(m, data, program),
        "protect settings");
  auto all = compose(m, data, {other}, {Scope::Full});
  check(all == other && changesSettings(m, data, all), "exact full");
  auto mcu = compose(m, data, {other}, {Scope::Mcu});
  auto ppm = compose(m, data, {other}, {Scope::Ppm});
  check(mcu[12] == 7 && mcu[0x14d800] == 255 && ppm[12] == 255 && ppm[0x14d800] == 5,
        "actual firmware boundary");
  auto settings = compose(m, data, {other}, {Scope::Eeprom});
  check(settings[12] == data[12] && settings[0x14d800] == data[0x14d800] &&
            settings[0x1d0000] == 9 && changesSettings(m, data, settings),
        "EEPROM scope replaces only settings");
  auto tail = View(data).subspan(m.settings - Base);
  Bytes settingsOnly(tail.begin(), tail.end());
  settingsOnly[0x120] = 0x44;
  settingsOnly[0x101] = 0x55;
  auto eepromOnly = compose(m, data, {settingsOnly}, {Scope::Eeprom});
  check(eepromOnly[0x1d0000 + 0x120] == 0x44 &&
            eepromOnly[0x1d0000 + 0x101] == 0x55 &&
            std::equal(eepromOnly.begin(), eepromOnly.begin() + (m.settings - Base),
                       data.begin()),
        "EEPROM partition image");
  reject([&] { (void)compose(m, data, {Bytes(123, 0)}, {Scope::Eeprom}); },
         "EEPROM image length");
  auto& noSettings = modelOf("5110");
  reject([&] {
    (void)compose(noSettings, Bytes(noSettings.size(), 0xff), {Bytes(0x1234, 0)},
                  {Scope::Eeprom});
  }, "EEPROM scope requires in-flash settings");
  auto withRaw = compose(m, data, {{11, 22, 33}}, {Scope::Program, 0, 0, true});
  check(withRaw[0] == 11 && withRaw[3] == data[3] && !changesSettings(m, data, withRaw),
        "arbitrary 0B prefix");
  reject([&] { (void)compose(m, data, {{22, 33}}, {Scope::Range, m.end() - 1}); },
         "range overflow");
  auto crossing = compose(m, data, {{1, 2}}, {Scope::Range, m.settings - 1});
  check(changesSettings(m, data, crossing) && crossing[0x1d0000] == 2, "crossing EEPROM");
  auto blank = compose(m, crossing, {}, {Scope::Erase, m.settings - 1, m.settings});
  check(blank[0x1cffff] == 255 && blank[0x1d0000] == 2, "one byte erase");
  reject([&] { (void)compose(m, data, {{1}}, {Scope::Erase, Base, Base + 1}); },
         "erase with input");
  reject([&] { (void)compose(m, data, {{}}, {Scope::Program}); }, "empty input");
  auto broken = other;
  broken[0x14d362] = '6';
  reject([&] { (void)compose(m, data, {broken}, {}); }, "version mismatch");
  auto pack = record(Base, View(data).first(4096));
  auto pack2 = record(0x34d358, View(data).subspan(0x14d358, 128));
  auto combo = assemble(m, {pack2, pack});
  check(combo[1] == 0x65 && combo[0x14d358] == 'P' && combo[0x1d0000] == 255, "pack addresses");
  auto unpacked = compose(m, data, {pack, pack2}, {});
  check(!changesSettings(m, data, unpacked), "assemble preserves EEPROM");
  {
    auto b = data;
    b[0x14d358 + 40] = 'B';
    auto pack3 = record(0x34d358, View(b).subspan(0x14d358, 128));
    auto merged = pack2;
    append(merged, pack3);
    append(merged, pack);  // MCU last, as in NHM-2 v5.42
    auto variants = embeddedPacks(merged, "release.fiasco");
    check(variants.size() == 2 && variants[1].pack == "B", "Multiple PPM choices");
    reject([&] { (void)assemble(m, {merged}); }, "ambiguous combination");
    auto alternative = assemble(m, {pack, pack3});
    identical(assemble(m, {selectEmbedded(merged, "b")}), alternative);
    reject([&] { (void)selectEmbedded(merged, "C"); }, "missing variant");
    auto damaged = merged;
    damaged[100] ^= 1;
    reject([&] { (void)selectEmbedded(damaged, "B"); }, "checksum in unselected pack");
    auto duplicate = merged;
    append(duplicate, pack3);
    reject([&] { (void)selectEmbedded(duplicate, "A"); }, "repeated PPM");
    auto crossed = pack;
    append(crossed, pack2);
    append(crossed, record(0x34d000, View(b).subspan(0x14d358, 128)));
    reject([&] { (void)selectEmbedded(crossed, "A"); }, "inconsistent package layout");
    auto tail = record(0x3cffff, Bytes{8, 9, 10});
    auto preserved = compose(m, data, {pack, pack2, tail}, {});
    check(preserved[0x1cffff] == 8 && !changesSettings(m, data, preserved), "clipped package");
    auto full = compose(m, data, {pack, pack2, tail}, {Scope::Full});
    check(full[0x1d0000] == 9 && full[0x1d0001] == 10 && full.back() == data.back(),
          "explicit settings");
    auto wrong = data;
    copyAt(wrong, 0x100, "V 5.31\n28-06-01\nNSM-3D\n");
    copyAt(wrong, 0x14d35c, "V 05.31\n28-06-01\nNSM-3D\n");
    auto otherModel = compose(m, data, {wrong}, {});
    check(firmwareWarning(m, otherModel).find("8250") != std::string::npos &&
              !changesSettings(m, data, otherModel),
          "cross-model warning, preserve settings");
    check(settingsLayoutWarning(m, otherModel, data).find("NSM-3D to NSM-3") != std::string::npos &&
              settingsLayoutWarning(m, data, otherModel).find("EEPROM layout") != std::string::npos &&
              settingsLayoutWarning(m, data, alternative).empty() &&
              settingsLayoutWarning(m, {}, data).empty(),
          "review cross-flash layouts in both directions without flagging pack changes");
    auto path = dir / "multi.fiasco";
    saveNew(path, merged);
    auto sha = hash(merged);
    auto selected = dir / "selected.fls";
    run(parse({"assemble", "--model", "8210", "-o", pathText(selected), "--pack", "b",
               pathText(path)}),
        {});
    identical(readFile(selected), alternative);
    check(sha == hash(readFile(path)), "preserve FIASCO source");
    auto package = parse(
        {"plan", "--model", "8210", "--base", pathText(selected), "--pack", "B", pathText(path)});
    auto exact = review(package, {}, false);
    check(exact.desired == alternative, "apply selected records, never record headers");
    package.target.scope = Scope::Range;
    package.target.start = Base;
    reject([&] { (void)review(package, {}, false); },
           "selected FIASCO cannot turn into raw record headers");
    reject(
        [&] {
          (void)parse({"plan", "--model", "8210", "--base", pathText(selected), "--scope", "raw",
                       "--pack", "B", pathText(path)});
        },
        "CLI raw placement and FIASCO selection");
    auto splitDir = dir / "release";
    fs::create_directories(splitDir);
    saveNew(splitDir / "untrusted.name", pack);
    saveNew(splitDir / "a.fiasco", pack2);
    saveNew(splitDir / "b.fiasco", pack3);
    saveNew(splitDir / "broken.fiasco", damaged);
    auto release = readFiascoFolder(splitDir, &m);
    check(release.packages.size() == 2 && release.select("b").files.size() == 2 &&
              release.warnings.size() == 1,
          "split release checked independently");
    reject([&] { (void)release.select(""); }, "ambiguous release");
    using namespace dct3::ui;
    Desktop ui(parse({"gui", "--port", "emu:8210", "--model", "8210"}));
    auto wait = [&] {
      finishDesktopJobs(ui);
      check(!ui.busy && ui.lastResult != "Error", "desktop FIASCO selection");
    };
    ui.drop({path});
    wait();
    check(ui.modal == Modal::Popup && ui.owner == Package && ui.items.size() == 2,
          "language popup");
    ui.key(Key::Down);
    ui.key(Key::Enter);
    wait();
    check(ui.options.packageCode == "B" && ui.summary.find("Pack B") != std::string::npos &&
              ui.options.target.scope == Scope::Program,
          "embedded pack selection");
    ui.drop({splitDir});
    wait();
    check(ui.modal == Modal::Popup && ui.items.size() == 2, "release directory menu");
    ui.key(Key::Enter);
    wait();
    check(ui.options.files.size() == 2 && ui.options.packageCode.empty(), "no stale pack code");
    ui.perform(ClearFiles);
    check(ui.options.files.empty(), "clear package");
  }
  reject([&] { (void)assemble(m, {pack, pack}); }, "record overlap");
  auto bad = pack;
  bad[8] ^= 1;
  reject([&] { (void)unpack(bad); }, "header checksum");
  bad = pack;
  bad.back() ^= 1;
  reject([&] { (void)unpack(bad); }, "body checksum");
  bad = pack;
  bad.pop_back();
  reject([&] { (void)unpack(bad); }, "truncation");
  split(m, data, dir / "parts");
  auto joined = dir / "joined.fls";
  run(parse({"join", "--model", "8210", "-o", pathText(joined),
             pathText(dir / "parts/mcu-200000.bin"), pathText(dir / "parts/ppm-34D358.bin"),
             pathText(dir / "parts/settings-3D0000.bin")}),
      {});
  identical(data, readFile(joined));
  reject([&] { saveNew(joined, program); }, "do not clobber");
  identical(data, readFile(joined));
}
void geometry() {
  const auto& b3 = chipOf("00898896");
  check(norTested(modelOf("6210"), b3) && !norTested(modelOf("5210"), b3) &&
            !norTested(modelOf("6210"), chipOf("00898897")) &&
            norBenchModels(b3).find("6210") != std::string::npos,
        "Write evidence is specific to the board and full chip ID");
  for (const auto& c : chips)
    if (c.family == Family::B3)
      check(c.stationWritable() && !c.standaloneWritable(), "B3 requires the RS01 station");
  check(b3.sectorSize(0x3effff) == Main && b3.sectorSize(0x3f0000) == Param &&
            b3.sectorStart(0x3fffff) == 0x3fe000 && b3.sectorSize(0x400000) == Main &&
            b3.sectorSize(0x5f0000) == Main && b3.sectorSize(0x5f0000, FlashMap::Linear) == Param,
        "Direct and inverted A21 give distinct B3 top block addresses");
  const auto& linear = modelOf("6210");
  const auto& direct = modelOf("5210");
  const auto blankB3 = Bytes(b3.size(), 0xff);
  const auto b3Plan = fastPlan(linear, b3, blankB3, Scope::Full);
  check(linear.invertedA21() && !direct.invertedA21() &&
            b3.sectorSize(0x3f0000, linear.flashMap()) == Main &&
            b3.sectorSize(0x5f0000, linear.flashMap()) == Param &&
            b3.sectorSize(0x5f0000, direct.flashMap()) == Main &&
            b3.sectorStart(0x5fffff, linear.flashMap()) == 0x5fe000,
        "Same B3 chip respects receiving board address wiring");
  const auto single = fastPlan(linear, b3, blankB3, Scope::Range, 0x3f0000, 0x3f2000, true);
  const auto other = fastPlan(direct, b3, blankB3, Scope::Range, 0x3f0000, 0x3f2000, true);
  check(single.sectors.size() == 1 && single.sectors[0].size == Main &&
            other.sectors.size() == 1 && other.sectors[0].size == Param,
        "Fast partial restore covers the full physical erase block");
  reject([&] { fastPlan(linear, b3, blankB3, Scope::Range, 0x3f0000, 0x3f2000); },
         "6210 partial erase needs the adjacent data");
  auto before = blankB3;
  before[0x1f0000] = before[0x3fc000] = 0;
  const auto changed = plan(b3, before, blankB3, linear.settings, 0, linear.flashMap());
  check(changed.eraseCount == 2 && changed.sectors[0].size == Main &&
            changed.sectors[1].size == Param, "6210 incremental sectors straddle A21");
  for (auto& s : changed.sectors)
    for (auto& batch : s.batches) executeOffline(before, b3, batch, linear.flashMap());
  identical(before, blankB3);
  check(b3Plan.eraseCount == 71 && b3Plan.sectors.back().start == Base &&
            std::count_if(b3Plan.sectors.begin(), b3Plan.sectors.end(),
                          [](const auto& s) { return s.size == Param; }) == 8,
        "B3 full restore covers 63 main and eight parameter blocks, vectors last");
  {
    std::vector<uint32_t> expected;
    for (uint32_t a = 0x590000; a >= 0x210000; a -= Main) expected.push_back(a);
    for (uint32_t a = 0x5fe000; a >= 0x5f0000; a -= Param) expected.push_back(a);
    for (uint32_t a = 0x5e0000; a >= 0x5a0000; a -= Main) expected.push_back(a);
    expected.push_back(Base);
    // Touch the first and last page of every sector in both planners.
    auto target = blankB3;
    for (const auto a : expected) {
      target[a - Base] = 0x12;
      target[a - Base + b3.sectorSize(a, linear.flashMap()) - 1] = 0x34;
    }
    auto checkOrder = [&](const Plan& p) {
      std::vector<uint32_t> order;
      bool pages = true;
      for (const auto& sector : p.sectors) {
        order.push_back(sector.start);
        std::vector<uint32_t> programmed;
        for (const auto& batch : sector.batches)
          for (const auto& job : batch.jobs)
            if (job.op == Op::Program) programmed.push_back(job.address);
        pages &= programmed == std::vector<uint32_t>{sector.start, sector.start + sector.size - Page};
      }
      check(order == expected && pages, "6210 sector schedule and ascending pages within each sector");
    };
    checkOrder(fastPlan(linear, b3, target, Scope::Full, 0, 0, true));
    checkOrder(plan(b3, blankB3, target, linear.settings, 0, linear.flashMap()));
  }
  const auto& bg = chipOf("00b00068");
  check(bg.stationWritable() && !bg.emulatorWritable() && bg.family == Family::Sharp &&
            bg.size() == modelOf("6090").size() && !bg.bottom &&
            bg.sectorSize(0x3effff) == Main && bg.sectorSize(0x3f0000) == Param &&
            bg.sectorStart(0x3fffff) == 0x3fe000,
        "GM8B Sharp BG/BGH top-boot boundary");
  const auto& sharp = chipOf("00b00048");
  check(sharp.stationWritable() && !sharp.bottom && sharp.size() == 2 * MiB &&
            sharp.sectorSize(Base) == Main && sharp.sectorStart(0x202000) == Base &&
            sharp.sectorSize(0x3effff) == Main && sharp.sectorSize(0x3f0000) == Param &&
            sharp.sectorStart(0x3f2000) == 0x3f2000 && sharp.sectorStart(0x3fffff) == 0x3fe000,
        "Sharp 0x48 has eight small sectors at the top of the array");
  const auto sharpPlan = fastPlan(modelOf("8210"), sharp, Bytes(sharp.size(), 0xff),
                                  Scope::Full, 0, 0, true);
  check(sharpPlan.eraseCount == 39 && sharpPlan.sectors.back().start == Base &&
            sharpPlan.sectors.back().size == Main,
        "Sharp full restore erases the vector block once, last");
  {
    auto& c = chipOf("008988C2");
    constexpr uint32_t block = 0x340000, settings = 0x3d0000;
    Bytes a(c.size(), 0xff), b = a;
    reject([&] { plan(c, a, a, settings, block); }, "no blank exercise");
    for (auto page : {0, 1, 2, 13, 14, 15}) a[block - Base + page * Page] = 0xa5;
    reject([&] { plan(c, a, b, settings, block); }, "no changed exercise");
    for (auto address : {Base, block + Page, settings, c.end() - Param, c.end()})
      reject([&] { plan(c, a, a, settings, address); }, "unsafe exercise range");
    reject([&] { plan(c, a, a, 0, block); }, "unknown settings map");
    check(plan(c, a, a, settings).sectors.empty(), "no implicit refresh");
    auto exercise = plan(c, a, a, settings, block);
    check(exercise.changes == 0 && exercise.eraseCount == 1 && exercise.programCount == 6 &&
              exercise.sectors.size() == 1 && exercise.sectors.front().batches.size() == 2,
          "exercise rebuilds just one block");
    b = a;
    for (auto& batch : exercise.sectors.front().batches) executeOffline(b, c, batch);
    identical(a, b);
  }
  auto expectedSectors = [](const Chip& c) -> unsigned {
    switch (c.shape) {
      case SectorMap::Param: return c.size() / Main + 7;
      case SectorMap::AmdBoot: return c.size() / Main + 3;
      case SectorMap::IntelBoot: return 3 + (c.size() - 128 * 1024) / (128 * 1024) + 1;
      case SectorMap::IntelBoot128: return 4;
      case SectorMap::IntelUniform: return c.size() / Main;
      case SectorMap::Atmel8192: return 4;
    }
    return 0;
  };
  for (auto& c : chips) {
    if (c.family == Family::Array && !c.stationWritable()) continue;
    unsigned sectors = 0;
    for (unsigned a = Base; a < c.end(); a += c.sectorSize(a)) {
      check(c.sectorStart(a) == a && c.sectorStart(a + c.sectorSize(a) - 1) == a,
            "sector endpoints");
      ++sectors;
    }
    check(sectors == expectedSectors(c), "sector count follows chip geometry");
    if (c.size() == 4 * MiB && c.shape == SectorMap::Param) {
      const uint32_t physicalParam = c.bottom ? 0x400000u : 0x3f0000u;
      const uint32_t linearParam = c.bottom ? Base : 0x5f0000u;
      check(c.sectorSize(physicalParam) == Param && c.sectorSize(linearParam, FlashMap::Linear) == Param &&
                c.sectorSize(linearParam) == Main && c.sectorSize(physicalParam, FlashMap::Linear) == Main,
            "4 MiB physical A21 wrap and linear emulator geometry");
    }
    Bytes base(c.size(), 0x55), dest = base;
    // Change both the first and last sectors, including a 0 to 1
    // transition. The rest of each erased sector has to be put back.
    dest.front() = 255;
    dest.back() = 255;
    const uint32_t second = c.sectorStart(Base + c.sectorSize(Base));
    dest[second - Base + 3] = 0xAA;
    auto result = plan(c, base, dest);
    check(result.eraseCount == 3 && result.sectors.size() == 3 && result.changes == 3,
          "minimal erases");
    check(result.sectors.back().start == Base, "reset vectors last");
    std::vector<Batch> batches;
    for (auto& section : result.sectors)
      for (auto& b : section.batches) {
        check(b.encode().size() == 16 + 4128 * b.jobs.size(), "wire size");
        batches.push_back(b);
        executeOffline(base, c, b);
      }
    identical(base, dest);
    auto chain1 = chain(batches);
    std::reverse(batches.begin(), batches.end());
    check(chain1.front() != chain(batches).front() && chain1.back() == Digest{}, "chain order");
    auto probe = probeBatch(base, Base, 1);
    auto& j = probe.jobs[0];
    Bytes answer = bytes("C3R1");
    add32(answer, be(probe.encode(), 12));
    add32(answer, Base);
    add32(answer, 0);
    add32(answer, j.after);
    add32(answer, crc(answer));
    probe.validate(answer);
    for (uint32_t status : {0x1a8u, 0x198u, 0x1a2u, 0x192u}) {
      auto refusal = answer;
      writeWord(refusal, 12, status);
      writeWord(refusal, 16, 0x2103de);
      writeWord(refusal, 20, crc(View(refusal).first(20)));
      bool stopped = false;
      try {
        probe.validate(refusal);
      } catch (const FlashRefusal& e) {
        const auto cause = (status & 8) ? "VPP latch/input/direction 2103DE" : "block protected";
        stopped = std::string_view(e.what()).find(cause) != std::string_view::npos;
      }
      check(stopped, "A checked supply or protection fault cannot trigger erase retries");
    }
    answer[12] ^= 1;
    reject([&] { probe.validate(answer); }, "corrupt result");
    base[14] ^= 1;
    reject([&] { executeOffline(base, c, probe); }, "stale source");
  }
}

Bytes bt2(std::string_view tag = {}) {
  Bytes f(46 + tag.size());
  f[0] = 0x90;
  f[1] = 0xa1;
  f[2] = 0x20;
  f[3] = 0x65;
  copyAt(f, 36, tag);
  writeWord(f, 37 + tag.size(), 0x008988c2);
  f.back() = 255;
  for (size_t i = 1; i + 1 < f.size(); ++i) f.back() -= f[i];
  return f;
}
// The native emulator integration tests exercise the real guest. Here
// the link deliberately sends bad replies that should never reach LOAD.
struct ScriptedGuest : Link {
  std::string hello = "D3FP/1 8210 A1 008988C2 2097152 parked";
  Bytes incoming;
  uint32_t accepted = 220;
  bool echo = false, badChecksum = false, badPage = false, framed = true;
  unsigned resets = 0, loads = 0;
  bool emulated() const override { return true; }
  void pause(unsigned) override {}
  void write(View packet) override {
    require(incoming.empty() && packet.size() >= 16 && be(packet) == 0x44334650 &&
                be(packet, 8) == packet.size() - 16,
            "Bad request shape");
    Bytes body;
    switch (be(packet, 4)) {
      case 1:
        body = bytes(hello);
        break;
      case 2: {
        ++resets;
        require(packet.size() == 974 && be(packet, 16, 2) == 956 &&
                    be(packet, 20) == 0x44435433 &&
                    std::equal(guestSecondary, guestSecondary + sizeof guestSecondary, packet.begin() + 18),
                "Wrong guest BT2");
        for (auto stamp : {113u, accepted, 45000u, 48059u}) add32(body, stamp);
        auto id = bt2();
        if (badChecksum) id.back() ^= 1;
        append(body, id);
        break;
      }
      case 3: {
        ++loads;
        Bytes page(Page, 0x42);
        if (framed) {
          const auto& model = modelOf("8210");
          require(be(packet, 12) == 4 + 2 * (Page + 8) && be(packet, 22) == Base &&
                      be(packet, 26) == Base + Page && be(packet, 34) == model.busc &&
                      be(packet, 38) == model.config, "Expected default LZ4 guest request");
          for (auto n : {100000u, 2000000u, 0u, 0u, 0x44525a31u}) add32(body, n);
          Bytes frame(2 * Page);
          std::array<uint16_t, DCT3_XFER_HASH> table{};
          const auto len = dct3_xfer_build(page.data(), page.size(), frame.data(),
                                           frame.size(), table.data());
          require(len > DCT3_XFER_HEADER && len < Page, "Guest LZ4 fixture");
          if (badPage) frame[len - 1] ^= 1;
          for (unsigned i = 0; i < 2; ++i) {
            const auto slot = View(frame).subspan(i * Page, Page);
            add32(body, Base + i * Page);
            append(body, slot);
            add32(body, crc(slot));
          }
          break;
        }
        require(
            be(packet, 12) == 4108 && be(packet, 30) == 0x44523334 && be(packet, 34) == 0x01006401,
            "Expected single page DR34 request");
        for (auto n : {100000u, 2000000u, 0u, 0u, 0x44523334u, Base}) add32(body, n);
        append(body, page);
        add32(body, crc(page) ^ unsigned(badPage));
        break;
      }
      case 4:
        break;
      default:
        throw Error("Unexpected guest request");
    }
    incoming = bytes(echo ? "D3FP" : "D3FR");
    add32(incoming, 0);
    add32(incoming, uint32_t(body.size()));
    add32(incoming, 1);
    append(incoming, body);
  }
  Bytes read(size_t count, unsigned) override {
    require(count <= incoming.size(), "Short emulator reply");
    Bytes data(incoming.begin(), incoming.begin() + count);
    incoming.erase(incoming.begin(), incoming.begin() + count);
    return data;
  }
};
void guestReplies() {
  ScriptedGuest g;
  for (bool framed : {false, true}) {
    g = {};
    g.framed = framed;
    Request req;
    if (!framed) req.compressRead = false;
    Session s(g, req, {});
    check(s.request.model == &modelOf("8210") && g.resets == 0, "detect without a start");
    check(s.capture(Base + 3, Base + 12) == Bytes(9, 0x42), "unaligned guest NOR read");
    s.resume();
    check(g.resets == 2 && g.loads == 1, "one reset per ARM upload");
  }
  g = {};
  g.echo = true;
  reject([&] { Session s(g, {}, {}); }, "request echo as a greeting");
  g = {};
  g.hello = "D3FP/1 8210 A1 008988C2 4194304 parked";
  reject([&] { Session s(g, {}, {}); }, "wrong emulator profile size");
  g = {};
  g.hello = "D3FP/1 8210 A1 00898890 2097152 running";
  reject(
      [&] {
        Session s(g, {}, {});
        s.capture(Base, Base + 1);
      },
      "BT2 chip differs from HELLO");
  check(g.loads == 0, "reject a conflicting board before LOAD");
  g = {};
  g.accepted = 113;
  reject(
      [&] {
        Session s(g, {}, {});
        s.identify();
      },
      "guest cycle stamps overlap");
  g = {};
  g.badChecksum = true;
  reject(
      [&] {
        Session s(g, {}, {});
        s.identify();
      },
      "BT2 checksum over D3FP");
  for (bool framed : {false, true}) {
    g = {};
    g.badPage = true;
    g.framed = framed;
    Request req;
    req.compressRead = framed;
    reject(
        [&] {
          Session s(g, req, {});
          s.capture(Base, Base + 1);
        },
        "D3FP page CRC");
    check(g.loads == 1, "Bad page rejected at LOAD");
  }
}
struct Bridge : Link {
  Bytes data = testImage(), frame = bt2(), in;
  std::string timing = "ack=46001 length=46900 received=210000 ready=213000 errors=0";
  size_t pos = 0;
  bool legacy = false, broken = false, dirty = false, failResident = false;
  std::vector<std::string> commands;
  void pause(unsigned) override {}
  void line(const std::string& s) { append(in, bytes(s + "\r\n")); }
  void write(View payload) override {
    std::string cmd(payload.begin(), payload.end());
    if (cmd.ends_with('\n')) cmd.pop_back();
    commands.push_back(cmd);
    if (cmd == "off") {
      in.clear();
      pos = 0;
      return;
    }
    check(pos == in.size(), "consume previous response");
    in.clear();
    pos = 0;
    if (cmd == "status") {
      line("STATE status ms=116 gpio21=0 mbus=0 white=0 blue=0");
      return;
    }
    if (cmd == "caps") {
      if (failResident) {
        line("CAPS DCT3/2 DR33 charger button chain DR34F RS01");
        return;
      }
      line(legacy ? "ERR use: status | pulse 100..10000 | off | probe | map | read"
                  : "CAPS DCT3/2 DR33 charger button reader DR34");
      return;
    }
    const std::string done = dirty ? "DONE gpio21=0 rest=2" : "DONE gpio21=0 rest=0";
    if (cmd == "bt2 default") {
      line("BT2 DEFAULT 956");
      return;
    }
    if (cmd == "probe 7 956 13 6 3") {
      line("RESULT mode=7 ack=46001 accept=46900 overflow=0 edges=1");
      line("BODY sent=7648 left=0 errors=0 dummy=00ff00");
      line("INFO n=" + std::to_string(frame.size()) + " hex=" + encode(frame));
      line("T 50000 2");
      line(done);
      return;
    }
    if (cmd.find("button") != std::string::npos) {
      line("WAIT off");
      line("ARMED button");
    }
    line("BOOT " + timing + " id=" + encode(frame));
    if (failResident) {
      line("FAIL rs_command seq=0 time=272885 errors=0");
      return;
    }
    if (cmd.starts_with("v2 id ")) {
      line(done);
      return;
    }
    std::istringstream s(cmd);
    std::string token, lcd;
    s >> token;
    if (token == "v2") {
      s >> token;
      check(token == "read", "script contains only reads");
      s >> token >> token >> token;
    }
    unsigned a, count, half, gap;
    check(bool(s >> std::hex >> a >> std::dec >> count >> half >> gap), "read command");
    s >> lcd;
    if (!lcd.empty()) check((number(lcd, 16) & 255) == count, "LCD page count");
    line(std::string("ALGO magic=") +
         (legacy        ? "44523332"
          : lcd.empty() ? "44523333"
                        : "44523334") +
         " errors=0 time=600000");
    for (unsigned i = 0; i < count; ++i, a += Page) {
      auto page = View(data).subspan(a - Base, Page);
      line("PAGE " + hex(a) + " " + hex(crc(page) ^ unsigned(broken), 8) + " " +
           std::to_string(1200000 + i * 800000));
      append(in, page);
    }
    line(done);
  }
  Bytes read(size_t n, unsigned) override {
    require(n <= in.size() - pos, "Unexpected bridge read");
    pos += n;
    return Bytes(in.begin() + pos - n, in.begin() + pos);
  }
};
void sessions(const fs::path& dir) {
  auto frame = bt2();
  auto id = decodeId(frame);
  check(id.chip == 0x008988c2 && id.asic == 0xa1 && id.product.empty(), "BT2 ASIC and chip");
  auto withTag = bt2("V  5.21\n03-05-00\nNSM-3\n(c) NMP.");
  const auto tagged = decodeId(withTag);
  check(withTag.size() == 77 && tagged.product == "NSM-3" && tagged.version == "5.21" &&
            tagged.chip == id.chip && !tagged.second,
        "BT2 variable-length MCU tag preserves the trailing IDs");
  auto prefixed = decodeId(bt2("V P5.23\n12-12-00\nNSM-1\n(c) NMP."));
  check(prefixed.product == "NSM-1" && prefixed.version == "P5.23" &&
            prefixed.summary().find("NSM-1 vP5.23") != std::string::npos,
        "Preserve the version prefix on early product records");
  for (const char* bad : {"P.23", "P5.2", "PP5.23", "X5.23", "P5.23x"})
    check(decodeId(bt2(std::string("V ") + bad + "\n12-12-00\nNSM-1\n")).product.empty(),
          "Reject malformed prefixed records");
  withTag[39] ^= 1;
  reject([&] { (void)decodeId(withTag); }, "BT2 checksum includes the product text");
  check(decodeId(bt2("V corrupt")).product.empty(), "ignore malformed product text");
  frame[3] = 0x73;
  reject([&] { (void)decodeId(frame); }, "ID CRC");
  frame = bt2();
  frame[2] = 0;
  frame.back() += 0x20;
  check(decodeId(frame).config == 0x65, "arbitrary first word");
  reject([&] { (void)decodeId(View(frame).first(10)); }, "short frame");
  auto opts = parse({"read", "--model", "8210", "--power", "button", "--port", "COM8", "--lcd"});
  auto failedBoot = [&](const std::string& timing, const std::string& expected) {
    Bridge bad;
    bad.timing = timing;
    bad.frame.clear();
    Session session(bad, opts.request, {});
    try {
      (void)session.identify();
    } catch (const Error& e) {
      check(std::string(e.what()).find(expected) != std::string::npos, expected);
      return;
    }
    throw Error("Accepted an incomplete bootstrap");
  };
  failedBoot("ack=0 length=0 received=0 ready=0 errors=0", "No ROM acknowledgement");
  failedBoot("ack=29117 length=29319 received=29959 ready=0 errors=8", "bus errors=8");
  failedBoot("ack=99970 length=100510 received=273000 ready=0 errors=0", "BT2 sync");
  Bridge cable;
  std::vector<std::string> seen;
  Observer obs{[&](const std::string& s) { seen.push_back(s); }, {}, {}};
  {
    Bridge wrong;
    wrong.frame = bt2("V 05.48\n12-12-00\nNSE-3\n(c) NMP.");
    wrong.failResident = true;
    Session s(wrong, opts.request, obs);
    check(std::find(seen.begin(), seen.end(), "DCT3 station") != seen.end(), "Station label");
    reject([&] { (void)s.identify(); }, "wrong board rejected the resident");
    check(seen.back().find("Selected 8210 (NSM-3). Firmware NSE-3 (6110)") != std::string::npos,
          "Report both profiles before the resident handshake fails");
    seen.clear();
  }
  {
    Session s(cable, opts.request, obs);
    check(std::find(seen.begin(), seen.end(), "DCT3 reader (read only)") != seen.end(),
          "Reader label");
    reject([&] { s.capture(Base + 33, Base + Page + 8); }, "multi-press legacy read");
    check(cable.commands.back() == "caps", "refused before prompting");
    check(s.identify().chip == 0x008988c2, "single press ID");
    check(std::count_if(seen.begin(), seen.end(),
                        [](const auto& line) { return line.starts_with("ARMED"); }) == 1,
          "manual prompts");
  }
  check(cable.commands.back() == "off", "release physical cable");
  opts.request.power = Power::RelayOnly;
  opts.request.lcd.reset();
  {
    Session s(cable, opts.request, {});
    auto payload = s.capture(Base + 33, Base + Page + 8);
    identical(payload, View(cable.data).subspan(33, Page - 25));
    check(cable.commands.back() == "v2 read 8210 charger 008988C2 200000 2 10 20 01006402",
          "older LCD reader");
    identical(s.capture(Base, Base + 7), View(cable.data).first(7));
    check(cable.commands.back() == "v2 read 8210 charger 008988C2 200000 1 10 20 01006401",
          "physical DR34 enables LCD by default");
  }
  cable.legacy = true;
  {
    Session s(cable, opts.request, {});
    identical(s.capture(Base, Base + 7), View(cable.data).first(7));
    check(cable.commands.back() == "read 200000 1 10 20", "legacy DR32 compatibility");
  }
  cable.legacy = false;
  cable.broken = true;
  reject(
      [&] {
        Session s(cable, opts.request, {});
        s.capture(Base, Base + 4);
      },
      "bad page CRC");
  cable.broken = false;
  cable.dirty = true;
  reject(
      [&] {
        Session s(cable, opts.request, {});
        s.capture(Base, Base + 4);
      },
      "line not at rest");
  cable.dirty = false;
  opts.request.directory = dir / "pair";
  {
    uint32_t previous = 0;
    bool first = false, second = false, backwards = false;
    Observer watch;
    watch.progress = [&](const std::string& label, uint32_t done, uint32_t total) {
      first |= label.find("pass 1") != std::string::npos;
      second |= label.find("pass 2") != std::string::npos;
      backwards |= done < previous || done > total || total != cable.data.size() / Page * 2;
      previous = done;
    };
    Session s(cable, opts.request, watch);
    s.backup();
    check(first && second && !backwards && previous == cable.data.size() / Page * 2,
          "One continuous progress range across both backup passes");
  }
  auto pair = readPair(opts.request.directory);
  check(!pair.emulated && pair.data == cable.data, "independent full backup pair");
  auto folder = pathText(opts.request.directory);
  seen.clear();
  run(parse({"layout", "--base", folder}), obs);
  check(!seen.empty() && seen[0].find("008988C2") != std::string::npos &&
            seen.back().find("39 sectors") != std::string::npos, "Geometry from audited backup");
  const auto restored = dir / "readback.fls";
  const auto evidence = dir / "readback.fls.audit";
  const auto auditRestored = parse({"audit", "--base", folder, pathText(restored)});
  fs::copy_file(opts.request.directory / "B.fls", restored);
  reject([&] { run(auditRestored, {}); }, "Missing full readback evidence");
  fs::copy_file(opts.request.directory / "A.audit", evidence);
  reject([&] { run(auditRestored, {}); }, "Readback evidence in the wrong direction");
  fs::copy_file(opts.request.directory / "B.audit", evidence, fs::copy_options::overwrite_existing);
  run(auditRestored, obs);
  check(seen.back().find("A, B and readback") != std::string::npos, "Readback and both backups");
  reject([&] {
    run(parse({"audit", "--base", folder, pathText(opts.request.directory / "B.fls")}), {});
  }, "Backup presented as a separate readback");
  {
    std::fstream bad(restored, std::ios::in | std::ios::out | std::ios::binary);
    bad.seekp(cable.data.size() - 1);
    bad.put(char(cable.data.back() ^ 1));
  }
  reject([&] { run(auditRestored, {}); }, "Damaged last page in a restored image");
  auto command = parse({"write", "--model", "8210", "--base", folder, "--scope", "raw", "--start",
                        "3d0000", "-o", pathText(dir / "target.fls"), pathText(dir / "small.fls")});
  saveNew(dir / "small.fls", {cable.data.data() + 4, 12});
  reject([&] { (void)review(command, {}, true); }, "refuse settings without opt-in");
  command.request.overwrite = true;
  auto review1 = review(command, {}, true);
  check(review1.changes.changes > 0, "explicit settings opt-in");
  command.request.port = "emu:8210";
  reject([&] { (void)review(command, {}, true); }, "mixed physical and emulator evidence");
  auto audit = opts.request.directory / "A.audit";
  fs::rename(audit, dir / "untouched.audit");
  saveText(audit, "DCT3-READ/2 8210 008988C2 charger 0\nEND " + hash(cable.data) + "\n");
  reject([&] { (void)readPair(opts.request.directory); }, "omitted page records");
  fs::remove(audit);
  fs::rename(dir / "untouched.audit", audit);
  auto second = opts.request.directory / "B.fls";
  fs::remove(second);
  fs::create_hard_link(opts.request.directory / "A.fls", second);
  reject([&] { (void)readPair(opts.request.directory); }, "same file for two passes");
}
void gui() {
  using namespace dct3::ui;
  Desktop a(parse({"gui", "--port", "emu:8210"}));
  check(a.emulated() && a.lcd(), "emulator default LCD");
  a.perform(Lcd);
  check(!a.lcd(), "honour checkbox");
  a.perform(Region, 3);
  check(a.first == "3D0000" && a.last == "3FFFFF", "EEPROM preset");
  a.perform(Region, 0);
  check(a.first == "200000" && a.last == "3FFFFF", "all preset");
  a.key(Key::F1);
  check(a.modal == Modal::Info, "quick help");
  a.key(Key::Escape);
  check(a.modal == Modal::Closed, "close help");
  a.modal = Modal::Question;
  a.approved.approval = "test";
  a.key(Key::Enter);
  check(a.modal == Modal::Closed && a.approved.approval.empty() && !a.busy, "Enter cancels writes");
  a.perform(PowerList);
  a.perform(Choice, int(Power::Button));
  check(!a.emulated() && a.options.request.power == Power::Button && !a.lcd(),
        "retain LCD override on power change");
  a.perform(Emulator);
  check(a.port == "emu:8210" && !a.lcd(), "explicit virtual transport keeps LCD preference");
  a.perform(Lcd);
  for (auto& m : models) {
    Desktop physical(parse({"gui", "--model", m.name}));
    check(physical.lcd() == (m.panel != Panel::None), "profile LCD default");
  }
}
void provisioning(const fs::path& dir) {
  // Synthetic model-specific examples are shared with the virtual phones.
  auto& m8210 = modelOf("8210");
  auto id = buildIdentity(m8210, "490154208210015", decode("00821042"), {}, {}, false);
  check(encode(View(id.msid.data(), id.msid.size())) == "83aae4bc2ab135c7ce2b60f3b6",
        "8210 MSID");
  check(encode(View(id.faid.data(), id.faid.size())) == "ed6fa0112428df9b3eb3d243",
        "8210 FAID");
  check(encode(View(id.lock1.data(), id.lock1.size())) == "2c8477897bd64c9854913e9b",
        "8210 SIMlock1");
  check(encode(View(id.lock2.data(), id.lock2.size())) == "3f4df8e14900c6c383f0c318",
        "8210 generic SIMlock2");
  check(encode(View(id.imei.data(), id.imei.size())) == "107e899e5b36ec1153db1cf8",
        "8210 IMEI record");
  auto canonical = buildIdentity(m8210, id.imei15, id.cobba);
  std::array<uint8_t, 4> crc{}, cobba{}, hash{};
  decodeMsid(View(id.msid), crc, cobba, hash);
  check(cobba == id.cobba, "MSID round trip with synthetic COBBA");
  for (auto [mode, record] : {std::pair{1, id.faid}, std::pair{2, id.lock1},
                              std::pair{2, id.lock2}, std::pair{3, id.imei}}) {
    const auto decoded = decodeRecord(View(record), id.algo, mode, View(id.cobba));
    const auto encoded = encodeRecord(View(decoded), id.algo, mode, View(id.cobba));
    check(encode(encoded) == encode(record), "Synthetic service record round trip");
  }
  check(id.imei14 == "49015420821001" && id.imei15 == "490154208210015", "IMEI Luhn");
  {
    std::string a, b;
    check(!parseImei("490154203210016", a, b), "bad IMEI check digit");
  }

  check(encode(mbusAck(0x10, 0x00, 0x01)) == "1f10007f0171", "MBUS ACK vector");
  auto b4 = mbusSecurity(0xB4, {}, 0x00);
  auto p4 = parseMbusFrame(View(b4));
  check(p4 && p4->dst == 0 && p4->src == 0x10 && p4->type == 0x40 && p4->seq == 0 &&
            encode(View(p4->payload)) == "0001b44f03",
        "MBUS B4 read MSID");
  auto b4e = mbusSecurity(0xB4, {}, 0x00, 0x57);
  auto p4e = parseMbusFrame(View(b4e));
  check(p4e && encode(View(p4e->payload)) == "0001b4570b", "EepromTools MBUS B4/57");
  {
    auto expected = [](uint8_t cmd, View record) {
      unsigned sum = cmd + 0x57;
      for (auto v : record) sum += v;
      Bytes result{0x00, 0x01, cmd, 0x57};
      append(result, record);
      result.push_back(uint8_t(sum));
      return result;
    };
    std::array<uint8_t, 20> d{};
    std::copy(canonical.imei.begin(), canonical.imei.end(), d.begin());
    std::copy(canonical.imeiBcd.begin(), canonical.imeiBcd.end(), d.begin() + 12);
    d[19] = 0x73;
    auto b6 = mbusSecurity(0xB6, View(d), 0x00, 0x57);
    auto p6 = parseMbusFrame(View(b6));
    check(p6 && p6->payload == expected(0xb6, d),
          "EepromTools MBUS B6/57");
    auto b8 = mbusSecurity(0xB8, View(canonical.faid), 0x00, 0x57);
    auto p8 = parseMbusFrame(View(b8));
    check(p8 && p8->payload == expected(0xb8, canonical.faid),
          "EepromTools MBUS B8/57");
    std::array<uint8_t, 24> pair{};
    std::copy(id.lock1.begin(), id.lock1.end(), pair.begin());
    std::copy(canonical.lock2.begin(), canonical.lock2.end(), pair.begin() + 12);
    const std::array<uint8_t, 2> suffix = {0xFF, 0x01};
    auto ba = mbusSecurity(0xBA, View(pair), 0x00, 0x57, View(suffix));
    auto pa = parseMbusFrame(View(ba));
    auto slots = expected(0xba, pair);
    append(slots, suffix);
    check(pa && pa->payload == slots,
          "EepromTools MBUS BA/57");
  }
  {
    // 8250 v6.04 selector 0x75 B6 carries an extra 0xFF byte after
    // the security-record checksum.
    std::array<uint8_t, 20> d{};
    std::copy(canonical.imei.begin(), canonical.imei.end(), d.begin());
    std::copy(canonical.imeiBcd.begin(), canonical.imeiBcd.end(), d.begin() + 12);
    d[19] = 0xFF;
    Bytes expected{0x00, 0x01, 0xB6, 0x75};
    append(expected, d);
    uint32_t sum = 0;
    for (size_t i = 1; i < expected.size(); ++i) sum += expected[i];
    expected.push_back(uint8_t((sum - 1) & 0xFF));
    expected.push_back(0xFF);
    const std::array<uint8_t, 1> suffix = {0xFF};
    auto b6 = mbusSecurity(0xB6, View(d), 0x00, 0x75, View(suffix));
    auto p6 = parseMbusFrame(View(b6));
    check(p6 && p6->payload == expected, "8250 MBUS B6/75");
  }
  auto prologue = mbusPrologue(0, 0x01);
  auto pp = parseMbusFrame(View(prologue));
  check(pp && encode(View(pp->payload)) == "00016402", "MBUS prologue 64/02");
  auto verify = mbusCommand(0x66, 0x00, true, {}, 0x02);
  auto pv = parseMbusFrame(View(verify));
  check(pv && encode(View(pv->payload)) == "00016600", "MBUS get IMEI");
  auto bad = b4;
  bad.back() ^= 1;
  check(!parseMbusFrame(View(bad)), "MBUS bad XOR rejected");

  Bytes eeprom(0x30000, 0xFF);
  const std::array<uint8_t, 6> prefix = {0xF0, 0xF0, 0xFF, 0xF8, 0x00, 0x01};
  const std::array<uint8_t, 6> magic = {'E', 'E', 'P', 'R', 'O', 'M'};
  std::copy(prefix.begin(), prefix.end(), eeprom.begin() + 0x10000);
  std::copy(magic.begin(), magic.end(), eeprom.begin() + 0x10006);
  uint32_t payload = 0;
  check(locateRom6Identity(View(eeprom), payload) && payload == 0x10026,
        "ROM6 EEPROM block locate");
  {
    Bytes twin(0x30000, 0xFF);
    std::copy(prefix.begin(), prefix.end(), twin.begin() + 0x10000);
    std::copy(magic.begin(), magic.end(), twin.begin() + 0x10006);
    std::copy(prefix.begin(), prefix.end(), twin.begin() + 0x20000);
    std::copy(magic.begin(), magic.end(), twin.begin() + 0x20006);
    uint32_t active = 0;
    check(locateRom6Identity(View(twin), active) && active == 0x20026,
          "ROM6 EEPROM locate prefers the last relocated active frame");
  }
  const std::array<uint8_t, 8> nsmSkel = {0x00, 0x00, 0x01, 0x00,
                                          0x00, 0x01, 0x18, 0x00};
  const std::array<uint8_t, 3> nsmTail = {0x01, 0x01, 0x00};
  std::copy(nsmSkel.begin(), nsmSkel.end(), eeprom.begin() + payload + 0x570);
  std::copy(nsmTail.begin(), nsmTail.end(), eeprom.begin() + payload + 0x58C);
  eeprom[payload + 0x58F] = 0x11;
  auto bakedId = buildIdentity(m8210, "490154208210015", decode("00821042"));
  const uint32_t calibOff = m8210.calibCksum - m8210.settings;
  eeprom[calibOff] = 0x7B;
  eeprom[calibOff + 1] = 0x26;
  bakeRom6Identity(eeprom, m8210, bakedId, "12345");
  const auto* base = eeprom.data() + payload;
  check(std::equal(bakedId.imei.begin(), bakedId.imei.end(), base) &&
            std::equal(bakedId.faid.begin(), bakedId.faid.end(), base + 0x14) &&
            std::equal(bakedId.lock1.begin(), bakedId.lock1.end(), base + 0x20) &&
            std::equal(bakedId.lock2.begin(), bakedId.lock2.end(), base + 0x2C) &&
            base[0x13] == 0xFF && base[0x110] == 0x12 && base[0x111] == 0x34 &&
            base[0x112] == 0x50,
        "ROM6 identity bake");
  uint32_t sum = 0;
  for (uint32_t i = 0; i < Rom6IdentitySecCsumOff; ++i) sum += base[i];
  check((uint32_t(base[0x11C]) << 24 | uint32_t(base[0x11D]) << 16 |
         uint32_t(base[0x11E]) << 8 | base[0x11F]) == (sum & 0xFFFFu),
        "ROM6 security checksum");
  {
    Bytes serialEe = eeprom;
    bakeRom6Identity(serialEe, m8210, bakedId, "12345", "TEST00001");
    const uint8_t serial[] = "TEST00001";
    check(std::equal(serial, serial + 9,
                     serialEe.begin() + payload + 0x128),
          "separate EEPROM device serial baked");
    reject(
        [&] { bakeRom6Identity(serialEe, m8210, bakedId, "12345", "bad"); },
        "device serial must be 9 uppercase alphanumerics");
  }
  {
    // Store-A journal field 0x11c shadows the flat security checksum. The
    // repair must append a resolved update instead of changing only flat bytes.
    Bytes journal(0x20000, 0xFF);
    const size_t frame = 0x10000;
    std::copy(prefix.begin(), prefix.end(), journal.begin() + frame);
    std::copy(magic.begin(), magic.end(), journal.begin() + frame + 6);
    journal[frame + 0x22] = 0x06;
    journal[frame + 0x23] = 0x00;  // flatLen 0x600
    const uint32_t jpay = uint32_t(frame + 0x26);
    std::copy(nsmSkel.begin(), nsmSkel.end(), journal.begin() + jpay + 0x570);
    std::copy(nsmTail.begin(), nsmTail.end(), journal.begin() + jpay + 0x58C);
    journal[jpay + 0x58F] = 0x11;
    const size_t jentry = jpay + 0x600;
    const std::array<uint8_t, 4> oldSum = {0, 0, 0, 0};
    std::array<uint8_t, 8> rec{};
    rec[0] = uint8_t(4 << 2);
    rec[2] = 0x01;
    rec[3] = 0x1c;
    uint8_t chk = uint8_t((0x01 + 0x1c) & 0xFF);
    for (uint8_t b : oldSum) chk = uint8_t(chk + b);
    rec[1] = chk;
    std::copy(oldSum.begin(), oldSum.end(), rec.begin() + 4);
    std::copy(rec.begin(), rec.end(), journal.begin() + jentry);
    bakeRom6Identity(journal, m8210, bakedId, "12345");
    std::array<uint8_t, 4> resolvedSum{};
    check(resolveRom6Field(View(journal), jpay, 0x11c, resolvedSum.data(), 4),
          "Store-A security checksum field resolves");
    uint32_t wantSum = 0;
    for (uint32_t i = 0; i < Rom6IdentitySecCsumOff; ++i) {
      uint8_t b = 0;
      require(resolveRom6Field(View(journal), jpay, uint16_t(i), &b, 1), "Resolve store field");
      wantSum += b;
    }
    check((uint32_t(resolvedSum[2]) << 8 | resolvedSum[3]) == (wantSum & 0xFFFFu),
          "Store-A journaled security checksum is updated, not shadowed");
  }
  uint32_t blockSum = 0;
  for (char c : bakedId.imei15) blockSum += uint8_t(c);
  const uint32_t faidExpected = (blockSum + 0x11) & 0xFFFFu;
  check(((uint32_t(base[0x56E]) << 8) | base[0x56F]) == faidExpected,
        "ROM6 FAID completeness");
  auto decodedImei = decodeRecord(View(base, 12), bakedId.algo, 3, View(bakedId.cobba));
  check(decodedImei[0] == 0x79 && decodedImei[1] == 0x29 && decodedImei[9] == 0x00 &&
            decodedImei[2] == 0x49 && decodedImei[3] == 0x01,
        "ROM6 IMEI decodes");

  auto mcu = Bytes(0x1C0000, 0xFF);
  auto ppm = Bytes(0x10000, 0xFF);
  saveNew(dir / "mcu.bin", mcu);
  saveNew(dir / "ppm.bin", ppm);
  saveNew(dir / "eeprom.bin", eeprom);
  auto out = dir / "provisioned.fls";
  run(parse({"provision", "--model", "8210", "--mcu", pathText(dir / "mcu.bin"), "--ppm",
             pathText(dir / "ppm.bin"), "--eeprom", pathText(dir / "eeprom.bin"), "--imei",
             "490154208210015", "--cobba", "00821042", "-o", pathText(out)}),
      {});
  auto image = readFile(out, m8210.size());
  check(image[0x1d0000 + 0x10026] == bakedId.imei[0], "CLI provision writes identity");
  {
    auto outSerial = dir / "provisioned-serial.fls";
    run(parse({"provision", "--model", "8210", "--mcu", pathText(dir / "mcu.bin"), "--ppm",
               pathText(dir / "ppm.bin"), "--eeprom", pathText(dir / "eeprom.bin"), "--imei",
               "490154208210015", "--cobba", "00821042", "--serial", "TEST00001", "-o",
               pathText(outSerial)}),
        {});
    auto imgSerial = readFile(outSerial, m8210.size());
    const uint8_t serial[] = "TEST00001";
    check(std::equal(serial, serial + 9,
                     imgSerial.begin() + 0x1e0026 + 0x128),
          "CLI provision writes separate EEPROM device serial");
  }
  check(image[0x1e866c] == 0x77 && image[0x1e866d] == 0xE2,
        "CLI provision repairs stale 8210 calibration checksum");
  {
    Bytes calibImage(m8210.size(), 0xFF);
    calibImage[0x1E866C] = 0x12;
    calibImage[0x1E866D] = 0x34;
    check(!repairCalibration(calibImage, m8210) && calibImage[0x1E866C] == 0x12 &&
              calibImage[0x1E866D] == 0x34,
          "calibration repair leaves a non-stale checksum untouched");
    calibImage[0x1E866C] = 0x7B;
    calibImage[0x1E866D] = 0x26;
    check(repairCalibration(calibImage, m8210) && calibImage[0x1E866C] == 0x77 &&
              calibImage[0x1E866D] == 0xE2,
          "calibration repair replaces the known stale checksum");
  }
  {
    saveNew(dir / "base.fls", image);
    auto reident = dir / "reident.fls";
    run(parse({"provision", "--model", "8210", "--base", pathText(dir / "base.fls"),
               "--imei", "490154203310018", "--cobba", "00821042", "-o",
               pathText(reident)}),
        {});
    auto img2 = readFile(reident, m8210.size());
    check(std::equal(image.begin(), image.begin() + 0x1d0000, img2.begin()),
          "provision --base preserves the program area");
    auto newId = buildIdentity(m8210, "490154203310018", decode("00821042"));
    const auto* nb = img2.data() + 0x1d0000 + 0x10026;
    check(std::equal(newId.imei.begin(), newId.imei.end(), nb) &&
              std::equal(newId.imeiBcd.begin(), newId.imeiBcd.end(), nb + 0x0C) &&
              std::equal(newId.faid.begin(), newId.faid.end(), nb + 0x14),
          "provision --base updates identity records");
  }
  reject(
      [&] {
        run(parse({"provision", "--model", "8210", "--mcu", pathText(dir / "mcu.bin"),
                   "--ppm", pathText(dir / "ppm.bin"), "--eeprom", pathText(dir / "eeprom.bin"),
                   "--imei", "490154208210015", "-o", pathText(dir / "missing.fls")}),
            {});
      },
      "provision requires COBBA or MSID");

  // Compact NVRAM blocks (64 KiB) belong at the model's active EEPROM offset,
  // not at the start of a larger settings partition.
  {
    auto& m3330 = modelOf("3330");
    Bytes ee3330(0x10000, 0xFF);
    std::copy(prefix.begin(), prefix.end(), ee3330.begin());
    std::copy(magic.begin(), magic.end(), ee3330.begin() + 6);
    saveNew(dir / "ee3330.bin", ee3330);
    Bytes mcu3330(m3330.preserve() - Base - 0x1000, 0xFF);
    Bytes ppm3330(0x1000, 0xFF);
    saveNew(dir / "mcu3330.bin", mcu3330);
    saveNew(dir / "ppm3330.bin", ppm3330);
    auto out3330 = dir / "provisioned-3330.fls";
    run(parse({"provision", "--model", "3330", "--mcu", pathText(dir / "mcu3330.bin"),
               "--ppm", pathText(dir / "ppm3330.bin"), "--eeprom", pathText(dir / "ee3330.bin"),
               "--imei", "490154203330016", "--cobba", "00333042", "-o",
               pathText(out3330)}),
        {});
    auto img3330 = readFile(out3330, m3330.size());
    auto id3330 = buildIdentity(m3330, "490154203330016", decode("00333042"));
    check(img3330[0x3f0000 + 0x26] == id3330.imei[0],
          "compact EEPROM placed at top of 3330 partition");
  }
  {
    auto& m5210 = modelOf("5210");
    Bytes ee5210(0x10000, 0xFF);
    std::copy(prefix.begin(), prefix.end(), ee5210.begin());
    std::copy(magic.begin(), magic.end(), ee5210.begin() + 6);
    saveNew(dir / "ee5210.bin", ee5210);
    Bytes mcu5210(m5210.preserve() - Base - 0x1000, 0xFF);
    Bytes ppm5210(0x1000, 0xFF);
    saveNew(dir / "mcu5210.bin", mcu5210);
    saveNew(dir / "ppm5210.bin", ppm5210);
    auto out5210 = dir / "provisioned-5210.fls";
    run(parse({"provision", "--model", "5210", "--mcu", pathText(dir / "mcu5210.bin"),
               "--ppm", pathText(dir / "ppm5210.bin"), "--eeprom", pathText(dir / "ee5210.bin"),
               "--imei", "490154205210018", "--cobba", "00521042", "-o",
               pathText(out5210)}),
        {});
    auto img5210 = readFile(out5210, m5210.size());
    auto id5210 = buildIdentity(m5210, "490154205210018", decode("00521042"));
    check(img5210[0x3e0000 + 0x26] == id5210.imei[0],
          "compact EEPROM placed below 5210 FFS tail");
  }
  // 5210/8855 store their identity, calibration and FAID checksums in a
  // Store-A journal: flat writes are shadowed by valid journal records.
  {
    auto& m5210 = modelOf("5210");
    Bytes ee(0x10000, 0xFF);
    static constexpr std::array<uint8_t, 6> storePrefix = {0xF0, 0xF0, 0xFF, 0xF8, 0x00, 0x01};
    std::copy(storePrefix.begin(), storePrefix.end(), ee.begin());
    std::copy(magic.begin(), magic.end(), ee.begin() + 6);
    ee[0x22] = 0x80;
    ee[0x23] = 0x00;
    auto flat = [&](size_t off) { return ee.begin() + ptrdiff_t(0x26 + off); };
    for (size_t i = 0; i < 0x8000; ++i) flat(i)[0] = 0xFF;
    flat(0x110)[0] = 0x12;
    flat(0x110)[1] = 0x34;
    flat(0x110)[2] = 0x50;
    for (size_t i = 0x122; i < 0x274; ++i) flat(i)[0] = uint8_t((i * 7 + 3) & 0xFF);
    flat(0x154)[0] = 0xFF;
    flat(0x154)[1] = 0xFF;
    uint32_t tune = 0;
    for (size_t i = 0x122; i < 0x274; ++i) tune += flat(i)[0];
    tune &= 0xFFFFu;
    flat(0x274)[0] = uint8_t(tune >> 8);
    flat(0x274)[1] = uint8_t(tune);
    flat(0x686)[0] = 0x03;
    flat(0x686)[1] = 0x0B;
    flat(0x699)[0] = 0x00;
    const std::array<uint8_t, 8> ck = {0x10, 0xB0, 0x01, 0x1C, 0x00, 0x00, 0x12, 0x34};
    std::copy(ck.begin(), ck.end(), flat(0x700));
    size_t jp = 0x8026;
    auto append = [&](uint16_t off, const uint8_t* d, size_t n) {
      uint8_t chk = uint8_t((off >> 8) + (off & 0xFFu));
      for (size_t i = 0; i < n; ++i) chk = uint8_t(chk + d[i]);
      ee[jp] = uint8_t(n << 2);
      ee[jp + 1] = chk;
      ee[jp + 2] = uint8_t(off >> 8);
      ee[jp + 3] = uint8_t(off);
      std::copy(d, d + n, ee.begin() + ptrdiff_t(jp + 4));
      jp += 4 + n + (n & 1u);
    };
    const std::array<uint8_t, 3> oldCode = {0x12, 0x34, 0x50};
    append(0x110, oldCode.data(), oldCode.size());
    const uint8_t oldTune[2] = {uint8_t(tune >> 8), uint8_t(tune)};
    append(0x274, oldTune, 2);
    const uint8_t oldFaid[2] = {0x03, 0x0B};
    append(0x686, oldFaid, 2);
    auto id = buildIdentity(m5210, "490154205210026", decode("00521042"));
    bakeRom6Identity(ee, m5210, id, "54321", "TEST05210");
    auto field = [&](uint16_t off, size_t len) {
      Bytes out(len);
      check(resolveRom6Field(View(ee), 0x26, off, out.data(), len),
            "Store-A field resolves");
      return out;
    };
    auto sc = field(0x110, 3);
    check(sc == Bytes({0x54, 0x32, 0x10}), "Store-A security code updated");
    auto sr = field(0x128, 9);
    check(std::string(sr.begin(), sr.end()) == "TEST05210",
          "Store-A device serial updated");
    uint32_t expectTune = 0;
    auto region = field(0x122, 0x152);
    for (uint8_t b : region) expectTune += b;
    expectTune &= 0xFFFFu;
    auto tv = field(0x274, 2);
    check(uint32_t((tv[0] << 8) | tv[1]) == expectTune,
          "Store-A tune checksum follows serial");
    auto fv = field(0x686, 2);
    check(fv[0] == 0x03 && fv[1] == 0x0A, "Store-A FAID expected follows IMEI");
    uint32_t expectSec = 0;
    auto secRegion = field(0, 0x11C);
    for (uint8_t b : secRegion) expectSec += b;
    expectSec &= 0xFFFFu;
    auto sv = field(0x11C, 4);
    check(sv == Bytes({0x00, 0x00, uint8_t(expectSec >> 8), uint8_t(expectSec)}),
          "Store-A security checksum updated");
    auto dv = field(0x706, 2);
    check(dv == Bytes({uint8_t(expectSec >> 8), uint8_t(expectSec)}),
          "Store-A checksum directory updated");
    auto enc = field(0x680, 4);
    check(enc == Bytes({0xD7, 0x72, 0x3B, 0x9A}),
          "5210 encrypted security-code record follows IMEI and code");
    auto gap = field(0x684, 2);
    check(gap == Bytes({0x00, 0x00}),
          "5210 security-state record reserved bytes are zero");
    auto idck = field(0x686, 2);
    check(idck == Bytes({0x03, 0x0A}),
          "5210 security-state record identity checksum follows IMEI");
  }
  // Original IMEI record offsets validated on physical hardware: NSM-3D
  // stores the encoded 8-byte record at logical 0x13C, NAM-1 at 0x15C; both
  // use the model's identity checksum field (0x254 / 0x274).
  {
    auto checkOrig = [&](const Model& model, Bytes& ee, uint32_t payload, uint16_t a8Off,
                         uint16_t csumField, std::string_view imei, View cobba,
                         const std::array<uint8_t, 8>& want) {
      auto flat = [&](size_t off) { return ee.begin() + ptrdiff_t(payload + off); };
      for (size_t i = 0; i < 0x8000; ++i) flat(i)[0] = uint8_t((i * 7 + 3) & 0xFF);
      flat(0x154)[0] = 0xFF;
      flat(0x154)[1] = 0xFF;
      flat(0x13C)[0] = 0x00;
      flat(a8Off)[0] = 0xFF;
      flat(0x144)[0] = 0x07;
      uint32_t oldSum = 0;
      for (size_t i = 0x120; i < csumField; ++i) oldSum += flat(i)[0];
      oldSum = (oldSum - flat(0x154)[0] - flat(0x154)[1]) & 0xFFFFu;
      flat(csumField)[0] = uint8_t(oldSum >> 8);
      flat(csumField)[1] = uint8_t(oldSum);
      auto id = buildIdentity(model, imei, cobba);
      bakeRom6Identity(ee, model, id, "12345", "TEST08250");
      check(std::equal(want.begin(), want.end(), flat(a8Off)),
            "original IMEI record written at firmware slot with check nibble");
      uint32_t newSum = 0;
      for (size_t i = 0x120; i < csumField; ++i) newSum += flat(i)[0];
      newSum = (newSum - flat(0x154)[0] - flat(0x154)[1]) & 0xFFFFu;
      check(uint32_t((flat(csumField)[0] << 8) | flat(csumField)[1]) == newSum,
            "original IMEI checksum field follows encoded record");
      if (a8Off != 0x144)
        check(flat(0x144)[0] == 0x07, "adjacent original IMEI donor bytes preserved");
    };
    auto& m8250 = modelOf("8250");
    Bytes ee8250(0x30000, 0xFF);
    std::copy(prefix.begin(), prefix.end(), ee8250.begin() + 0x10000);
    std::copy(magic.begin(), magic.end(), ee8250.begin() + 0x10006);
    ee8250[0x10022] = 0x80;
    ee8250[0x10023] = 0x00;
    checkOrig(m8250, ee8250, 0x10026, 0x13C, 0x254, "490154208210015",
              decode("00821042"),
              {0x2C, 0x64, 0x31, 0x45, 0xE7, 0x75, 0x64, 0x35});
    auto& m8210 = modelOf("8210");
    Bytes ee8210(0x30000, 0xFF);
    std::copy(prefix.begin(), prefix.end(), ee8210.begin() + 0x10000);
    std::copy(magic.begin(), magic.end(), ee8210.begin() + 0x10006);
    ee8210[0x10022] = 0x80;
    ee8210[0x10023] = 0x00;
    checkOrig(m8210, ee8210, 0x10026, 0x13C, 0x254, "490154208210015",
              decode("00821042"),
              {0x2C, 0x64, 0x31, 0x45, 0xE7, 0x75, 0x64, 0x35});
    auto& m3610 = modelOf("3610");
    Bytes ee3610(0xB0000, 0xFF);
    std::copy(prefix.begin(), prefix.end(), ee3610.begin() + 0xA0000);
    std::copy(magic.begin(), magic.end(), ee3610.begin() + 0xA0006);
    ee3610[0xA0022] = 0x80;
    ee3610[0xA0023] = 0x00;
    checkOrig(m3610, ee3610, 0xA0026, 0x15C, 0x274, "490154203610011",
              decode("00c549bb"),
              {0x2C, 0x64, 0x31, 0x45, 0x53, 0x75, 0x64, 0x75});
    auto& m3330 = modelOf("3330");
    Bytes ee3330(0x30000, 0xFF);
    std::copy(prefix.begin(), prefix.end(), ee3330.begin() + 0x10000);
    std::copy(magic.begin(), magic.end(), ee3330.begin() + 0x10006);
    ee3330[0x10022] = 0x80;
    ee3330[0x10023] = 0x00;
    checkOrig(m3330, ee3330, 0x10026, 0x13C, 0x256, "490154203330016",
              decode("00333042"),
              {0x2C, 0x64, 0x31, 0x45, 0x56, 0x55, 0x64, 0x05});
    auto& m6210 = modelOf("6210");
    Bytes ee6210(0x30000, 0xFF);
    std::copy(prefix.begin(), prefix.end(), ee6210.begin() + 0x10000);
    std::copy(magic.begin(), magic.end(), ee6210.begin() + 0x10006);
    ee6210[0x10022] = 0x80;
    ee6210[0x10023] = 0x00;
    checkOrig(m6210, ee6210, 0x10026, 0x13C, 0x254, "490154206210017",
              decode("00621042"),
              {0x2C, 0x64, 0x31, 0x45, 0x07, 0x75, 0x64, 0x15});
    auto& m3310 = modelOf("3310");
    Bytes ee3310(0x30000, 0xFF);
    std::copy(prefix.begin(), prefix.end(), ee3310.begin() + 0x10000);
    std::copy(magic.begin(), magic.end(), ee3310.begin() + 0x10006);
    ee3310[0x10022] = 0x80;
    ee3310[0x10023] = 0x00;
    checkOrig(m3310, ee3310, 0x10026, 0x13C, 0x256, "490154203310018",
              decode("00331042"),
              {0x2C, 0x64, 0x31, 0x45, 0x56, 0x75, 0x64, 0xE5});
  }
  {
    auto& m3310 = modelOf("3310");
    Bytes ee(0x10000, 0xFF);
    static constexpr std::array<uint8_t, 6> storePrefix = {0xF0, 0xF0, 0xFF, 0xF8, 0x00, 0x01};
    std::copy(storePrefix.begin(), storePrefix.end(), ee.begin());
    std::copy(magic.begin(), magic.end(), ee.begin() + 6);
    ee[0x22] = 0x80;
    ee[0x23] = 0x00;
    auto flat = [&](size_t off) { return ee.begin() + ptrdiff_t(0x26 + off); };
    for (size_t i = 0; i < 0x8000; ++i) flat(i)[0] = 0xFF;
    flat(0x110)[0] = 0x12;
    flat(0x110)[1] = 0x34;
    flat(0x110)[2] = 0x50;
    for (size_t i = 0x122; i < 0x256; ++i) flat(i)[0] = uint8_t((i * 11 + 5) & 0xFF);
    flat(0x154)[0] = 0xFF;
    flat(0x154)[1] = 0xFF;
    uint32_t oldCsum = 0;
    for (size_t i = 0x120; i < 0x256; ++i) oldCsum += flat(i)[0];
    oldCsum = (oldCsum - 0xFFu - 0xFFu) & 0xFFFFu;
    flat(0x256)[0] = uint8_t(oldCsum >> 8);
    flat(0x256)[1] = uint8_t(oldCsum);
    auto id = buildIdentity(m3310, "49015420331001", decode("00331042"));
    bakeRom6Identity(ee, m3310, id, "12345", "MP3310A01");
    auto field = [&](uint16_t off, size_t len) {
      Bytes out(len);
      check(resolveRom6Field(View(ee), 0x26, off, out.data(), len),
            "Store-A 3310 field resolves");
      return out;
    };
    auto win = field(0x120, 0x136);
    auto exp = field(0x154, 2);
    uint32_t sum = 0;
    for (uint8_t b : win) sum += b;
    sum = (sum - exp[0] - exp[1]) & 0xFFFFu;
    auto stored = field(0x256, 2);
    check(uint32_t((stored[0] << 8) | stored[1]) == sum,
          "Store-A 0x256 checksum follows serial");
    check(((stored[0] << 8) | stored[1]) != int(oldCsum),
          "Store-A 0x256 checksum changed with serial");
    auto enc = field(0x66C, 4);
    check(enc == Bytes({0xD7, 0x34, 0x3E, 0xD4}),
          "3310 encrypted security-code record follows IMEI and code");
  }
}
class FakeServicePhone final : public ServiceLink {
 public:
  explicit FakeServicePhone(std::array<uint8_t, 13> msid, uint8_t selector = 0x4F)
      : msid_(msid), selector_(selector) {}
  void write(View data) override {
    auto parsed = parseMbusFrame(data);
    if (!parsed || parsed->type == 0x7F) return;
    out_.insert(out_.end(), data.begin(), data.end());  // single-wire echo
    const auto ack = mbusAck(0x10, 0x00, parsed->seq);
    out_.insert(out_.end(), ack.begin(), ack.end());
    Bytes reply;
    uint8_t type = 0x40;
    if (parsed->type == 0xD1) {
      type = 0xD2;
      reply = {0x00, 0x01, 0x00, 0x03, 0x00};
    } else if (parsed->payload.size() >= 3) {
      const uint8_t cmd = parsed->payload[2];
      if (cmd == 0x64) {
        const uint8_t sub = parsed->payload.size() >= 4 ? parsed->payload[3] : 0x02;
        if (sub == 0x01) ++sawEnableExtended;
        reply = {0x01, 0x01, 0x64, sub, 0x01,
                 uint8_t(sub == 0x02 && selectorOnlyInEnable ? 0 : selector_)};
      } else if (cmd == 0xC8) {
        const uint8_t sub = parsed->payload.size() >= 4 ? parsed->payload[3] : 0x09;
        if (sub == 0x09) reply = {0x01, 0x01, 0xC8, 0x09, 0x00, 0x36, 0x00};
        else if (sub == 0x10) {
          reply = {0x01, 0x01, 0xC8, 0x10, 0x00};
          for (char c : softwareVersion) reply.push_back(uint8_t(c));
          reply.push_back(0);
        } else if (sub == 0x12) {
          reply = {0x01, 0x01, 0xC8, 0x12, 0x00};
          for (char c : languagePack) reply.push_back(uint8_t(c));
          reply.push_back(0);
        } else if (sub == 0x02) {
          reply = {0x01, 0x01, 0xC8, 0x02, 0x00};
          for (char c : mcuChecksum) reply.push_back(uint8_t(c));
          reply.push_back(0);
        } else if (sub == 0x0C) {
          reply = {0x01, 0x01, 0xC8, 0x0C, 0x00};
          for (char c : asicVersion) reply.push_back(uint8_t(c));
          reply.push_back(0);
        } else if (sub == 0x0D) {
          reply = {0x01, 0x01, 0xC8, 0x0D, 0x00};
          for (char c : cobbaVersion) reply.push_back(uint8_t(c));
          reply.push_back(0);
        } else if (sub == 0x03) {
          reply = {0x01, 0x01, 0xC8, 0x03, 0x00};
          for (char c : dspExternal) reply.push_back(uint8_t(c));
          reply.push_back(0);
        }
      } else if (cmd == 0x66) {
        reply = {0x01, 0x01, 0x66, 0x01};
        reply.insert(reply.end(), imei15.begin(), imei15.end());
        reply.push_back(0x00);
      } else if (cmd == 0xCC) {
        const uint8_t sub = parsed->payload.size() >= 4 ? parsed->payload[3] : 0x01;
        if (sub == 0x01) {
          reply = {0x01, 0x01, 0xCC, 0x01, 0x00};
          reply.insert(reply.end(), originalImei.begin(), originalImei.end());
          reply.push_back(0x00);
        } else {
          const std::string value = sub == 0x02 ? manufactureMonth
                                   : sub == 0x04 ? purchaseDate
                                                 : std::string();
          reply = {0x01, 0x01, 0xCC, sub, 0x00};
          for (char c : value) reply.push_back(uint8_t(c));
          reply.push_back(0);
        }
      } else if (cmd == 0x67) {
        sawLegacyImei = true;
        if (parsed->payload.size() == 18 && parsed->payload[3] <= 9) {
          imei15.clear();
          for (size_t i = 0; i < 15; ++i)
            imei15.push_back(char('0' + parsed->payload[3 + i]));
          reply = {0x01, 0x01, 0x67, 0x01};
        } else {
          reply = {0x01, 0x01, 0x67, 0x00};
        }
      } else if (cmd == 0xCD) {
        sawOriginalImei = true;
        if (parsed->payload.size() == 19 && parsed->payload[3] == 0x01) {
          lastOriginalImei.assign(parsed->payload.begin() + 4, parsed->payload.end());
          originalImei.clear();
          for (uint8_t digit : lastOriginalImei)
            originalImei.push_back(digit <= 9 ? char('0' + digit) : '?');
          reply = {0x01, 0x01, 0xCD, 0x01, 0x00};
        } else {
          reply = {0x01, 0x01, 0xCD, 0x01, 0x01};
        }
      } else if (cmd == 0xCA) {
        const uint8_t sub = parsed->payload.size() >= 4 ? parsed->payload[3] : 0x01;
        std::string value = sub == 0x01 ? productCode
                           : sub == 0x02 ? orderNumber
                           : sub == 0x03 ? productSerial
                           : sub == 0x04 ? basicProductCode
                                         : std::string();
        reply = {0x01, 0x01, 0xCA, sub, 0x00};
        for (char c : value) reply.push_back(uint8_t(c));
        reply.push_back(0);
      } else if (cmd == 0x6E) {
        reply = {0x01, 0x01, 0x6E, 0x01, 0x01};
        for (char c : securityCode) reply.push_back(uint8_t(c));
        reply.push_back(0);
      } else if (cmd == 0x8A) {
        reply = {0x01, 0x01, 0x8A, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00};
        reply.insert(reply.end(), simlockData.begin(), simlockData.end());
        reply.push_back(0);
      } else if (cmd == 0xB4) {
        if (parsed->payload.size() < 4 || parsed->payload[3] != selector_) {
          reply = {0x01, 0x01, 0xB5, 0x00, 0x00};
        } else {
          reply = {0x01, 0x01, 0xB5, 0x01, selector_};
          reply.insert(reply.end(), msid_.begin(), msid_.end());
          reply.push_back(0x00);
        }
      } else if (cmd == 0xB6) {
        sawImei = true;
        lastImeiPayload = parsed->payload;
        if (rejectB6) {
          reply = {0x01, 0x01, 0xB7, 0x00, 0x00};
        } else if (parsed->payload.size() >= 23 && parsed->payload[3] == selector_) {
          lastImeiRecord.assign(parsed->payload.begin() + 4, parsed->payload.begin() + 16);
          std::string digits;
          for (size_t i = 0; i < 7; ++i) {
            const uint8_t b = parsed->payload[16 + i];
            digits.push_back(char('0' + (b >> 4)));
            digits.push_back(char('0' + (b & 0x0F)));
          }
          imei15 = digits + char('0' + luhnDigit(digits));
          reply = {0x01, 0x01, 0xB7, 0x01, selector_, 0x00};
        } else {
          reply = {0x01, 0x01, 0xB7, 0x00, 0x00};
        }
      } else if (cmd == 0xB8) {
        sawFaid = true;
        if (parsed->payload.size() >= 4 + 12 + 1 && parsed->payload[3] == selector_) {
          lastFaid.assign(parsed->payload.begin() + 4, parsed->payload.begin() + 16);
          reply = {0x01, 0x01, 0xB9, 0x01, selector_, 0x00};
        } else {
          reply = {0x01, 0x01, 0xB9, 0x00, 0x00};
        }
      } else if (cmd == 0xBA) {
        sawSimlock = true;
        if (selector_ == 0x57 || selector_ == 0x7E || selector_ == 0x4F) {
          if (parsed->payload.size() == 31 && parsed->payload[3] == selector_ &&
              parsed->payload[29] == 0xFF) {
            lastSimlock.assign(parsed->payload.begin() + 4, parsed->payload.begin() + 28);
            lastSimlockSlot = parsed->payload[30];
            ++simlockSlots;
            reply = {0x01, 0x01, 0xBB, 0x01, selector_, 0x00};
          } else {
            reply = {0x01, 0x01, 0xBB, 0x00, 0x00};
          }
        } else if (selector_ == 0x75) {
          if (parsed->payload.size() == 30 && parsed->payload[3] == selector_ &&
              parsed->payload[29] == 0xFF) {
            lastSimlock.assign(parsed->payload.begin() + 4, parsed->payload.begin() + 28);
            ++simlockSlots;
            reply = {0x01, 0x01, 0xBB, 0x01, selector_, 0x00};
          } else {
            reply = {0x01, 0x01, 0xBB, 0x00, 0x00};
          }
        } else {
          reply = {0x01, 0x01, 0xBB, 0x00, 0x00};
        }
      } else if (cmd == 0xCE && parsed->payload.size() >= 8 &&
                 parsed->payload[3] == 0x1D) {
        sawPowerOff = true;
        lastPowerOff.assign(parsed->payload.begin(), parsed->payload.end());
        reply = {0x01, 0x01, 0xCE, 0x1D, 0x00};
      } else if (cmd == 0x65) {
        sawReset = true;
        reply = {0x01, 0x01, 0x65, 0x00};
      }
    }
    if (reply.empty()) return;
    const auto frame = mbusFrame(0x10, 0x00, type, View(reply), uint8_t(parsed->seq + 1));
    out_.insert(out_.end(), frame.begin(), frame.end());
  }
  Bytes read(unsigned timeoutMs) override {
    if (!out_.empty()) {
      Bytes result;
      result.swap(out_);
      return result;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(std::min(timeoutMs, 1u)));
    return {};
  }
  bool sawImei = false, sawFaid = false, sawSimlock = false, sawReset = false;
  bool sawOriginalImei = false, sawPowerOff = false, sawLegacyImei = false;
  unsigned sawEnableExtended = 0;
  bool rejectB6 = false, selectorOnlyInEnable = false;
  std::string imei15, originalImei = "656565656565656";
  std::string softwareVersion = "6.04", productCode = "0501234", languagePack = "A",
              mcuChecksum = "ABCD", asicVersion = "000000A1", cobbaVersion = "00AB82F1",
              dspExternal = "4.0", securityCode = "12345", orderNumber = "1234567",
              productSerial = "SN123456789", basicProductCode = "0501234",
              manufactureMonth = "012003", purchaseDate = "15062003";
  Bytes simlockData = {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                       0x00, 0x00, 0x00, 0x00};
  Bytes lastImeiPayload, lastOriginalImei, lastPowerOff;
  std::vector<uint8_t> lastImeiRecord, lastFaid, lastSimlock;
  unsigned simlockSlots = 0;
  uint8_t lastSimlockSlot = 0;

 private:
  std::array<uint8_t, 13> msid_{};
  uint8_t selector_ = 0x4F;
  Bytes out_;
};
// The bench 8210 sends three D0 frames after a short off interval. The
// first service request can be acknowledged just before shutdown cuts its
// reply in the length bytes. Expose the same boundaries as the USB polls.
class CyclingPhone final : public ServiceLink {
 public:
  FakeServicePhone phone, other;
  bool charger = true, changeBoard = false, changeSelector = false;
  bool dropWrite = false, neverReady = false;
  unsigned hello = 0, reads = 0, b4 = 0, b6 = 0, remaining = 0, boots = 0;
  explicit CyclingPhone(const ProvisionIdentity& id)
      : phone(id.msid), other(buildIdentity(modelOf("8210"), id.imei15, decode("00123456")).msid) {
    phone.imei15 = phone.originalImei = id.imei15;
  }
  Power power() const override { return charger ? Power::RelayOnly : Power::Button; }
  void write(View data) override {
    const auto f = parseMbusFrame(data);
    require(f.has_value(), "Expected framed MBUS query");
    if (f->type == 0x7f) return;
    const auto cmd = f->type == 0x40 ? f->payload.at(2) : 0;
    if (cmd == 0xb6) ++b6;
    if (cmd == 0x64 && f->payload.at(3) == 1) {
      remaining = neverReady ? 0u : 2u;
      if (boots && changeSelector) {
        append(in, mbusFrame(0x10, 0, 0x40, Bytes{1, 1, 0x64, 3, 1, 0x57}, 2));
        return;
      }
    } else if (dropWrite ? cmd == 0xb6 : (cmd == 0x64 || !remaining)) {
      if (cmd == 0x64) ++hello;
      ++boots;
      append(in, data);
      append(in, mbusAck(0x10, 0x00, f->seq));
      append(in, Bytes{0x1f, 0x10, 0x00, 0x40, 0x01, 0x05});
      idle = 4;
      return;
    } else if (!dropWrite) {
      --remaining;
      ++reads;
    }
    if (cmd == 0xb4) ++b4;
    auto& active = cmd == 0xb4 && b4 > 1 && changeBoard ? other : phone;
    active.write(data);
    append(in, active.read(0));
  }
  Bytes read(unsigned) override {
    if (in.empty() && idle) {
      if (!--idle) {
        const auto boot = mbusFrame(0xff, 0, 0xd0, Bytes{0}, 1);
        for (int i = 0; i < 3; ++i) append(in, boot);
      }
      return {};
    }
    Bytes fragment(in.begin(), in.begin() + std::min<size_t>(in.size(), 7));
    in.erase(in.begin(), in.begin() + ptrdiff_t(fragment.size()));
    return fragment;
  }
 private:
  unsigned idle = 0;
  Bytes in;
};

void serviceBootReads(const ProvisionIdentity& id) {
  ServiceOptions options;
  options.timeoutMs = 100;
  options.settleMs = 0;
  unsigned progress = 0, total = 0;
  options.progress = [&](const std::string&, uint32_t n, uint32_t end) {
    check(n >= progress && n <= end, "MBUS read progress stays monotonic");
    progress = n;
    total = end;
  };
  CyclingPhone link(id);
  const auto result = readServiceIdentity(link, options);
  check(result.haveMsid && result.msid == id.msid && result.imei15 == id.imei15 &&
            result.originalImei == id.imei15 && result.softwareVersion == link.phone.softwareVersion &&
            result.haveSimlock && result.restarts == link.boots && result.restarts > 1 &&
            link.b4 == 2 && link.b6 == 0 && link.hello == 1 && link.reads == total &&
            progress == total && link.phone.sawEnableExtended == 1 + link.boots,
        "MBUS identity resumes only outstanding reads and checks the handset across boots");
  options.progress = {};
  CyclingPhone changed(id);
  changed.changeBoard = true;
  reject([&] { readServiceIdentity(changed, options); }, "Changed handset during MBUS read");
  check(changed.b4 == 2, "Handset change is caught at the final identity check");
  CyclingPhone selector(id);
  selector.changeSelector = true;
  reject([&] { readServiceIdentity(selector, options); }, "Changed MBUS selector");
  check(selector.reads == 0, "No reads on selector change");
  CyclingPhone endless(id);
  endless.neverReady = true;
  reject([&] { readServiceIdentity(endless, options); }, "Phone restarts before any reply");
  check(endless.boots == 4, "Bounded restart count per read");
  CyclingPhone battery(id);
  battery.charger = false;
  reject([&] { readServiceIdentity(battery, options); }, "Battery mode phone restarted");
  check(battery.boots == 1, "Battery mode does not retry a rebooting phone");
  CyclingPhone write(id);
  write.dropWrite = true;
  reject([&] { runServiceProvision(write, id, options); }, "Restart during MBUS write");
  check(write.b6 == 1 && !write.phone.sawLegacyImei && !write.phone.sawFaid &&
            !write.phone.sawReset, "No automatic write or legacy fallback after restart");
}
void serviceProvisioning() {
  auto fb = parse({"service", "--port", "/dev/null", "--model", "8210", "--read", "--bus",
                   "fbus"});
  check(fb.bus == "fbus" && fb.service == ServiceOperation::Read, "service --bus fbus parse");
  auto mb = parse({"service", "--port", "/dev/null", "--model", "8210", "--read"});
  check(mb.bus == "mbus" && mb.request.power == Power::BatteryRelay,
        "service defaults to MBUS with battery and charger relay");
  for (const auto setup : {Power::RelayOnly, Power::BatteryRelay, Power::DualRelay, Power::Button}) {
    auto o = parse({"gui", "--power", powerArgument(setup)});
    check(o.request.power == setup && o.powerSpecified, "Explicit bench setup");
    check(std::string(stationPower(setup)) == (setup == Power::Button ? "button" : "charger"),
          "Both relay options use the same wire protocol");
    if (usesRelay(setup))
      reject([&] { parse({"bridge", "--port", "test", "--bus", "5510-dsp",
                          "--power", powerArgument(setup)}); }, "5510 DSP must not drive the relay");
  }
  check(parse({"id", "--port", "test", "--model", "8210", "--power", "charger"})
                .request.power == Power::RelayOnly, "Legacy charger scripts use relay only");
  reject([] { parse({"gui", "--power", "guess"}); }, "Cannot infer the battery from GPIO21");
  auto nr = parse({"service", "--port", "/dev/null", "--model", "8210", "--imei",
                   "490154208210015", "--no-reset"});
  check(!nr.resetSettings, "service --no-reset parse");
  check(parse({"service", "--port", "/dev/null", "--model", "8210", "--power-off"})
            .service == ServiceOperation::PowerOff,
        "service --power-off parse");
  reject([] { (void)parse({"service", "--bus", "can", "--read"}); }, "invalid service bus");
  reject([] { parse({"service", "--read", "--power-off"}); }, "Conflicting read and power off");
  reject([] { parse({"service", "--power-off", "--bus", "fbus"}); }, "FBUS power off");
  reject([] { parse({"service", "--read", "--imei", "490154208210015"}); }, "Read and write");
  reject([] { parse({"service", "--read", "--simlock"}); }, "Write options on a read");
  reject([] { parse({"service", "--power-off", "--cobba", "00821042"}); }, "COBBA on power off");
  reject([] { parse({"service", "--read", "image.fls"}); }, "Image on a service read");
  reject([] { parse({"service", "--imei", "invalid"}); }, "Invalid IMEI before connecting");
  reject([] { parse({"service", "--read", "--label", "bench"}); }, "Label without store");
  check(parse({"service", "--read", "--cobba", "00821042"}).cobba == "00821042",
        "Service read can be bound to an expected handset");
  auto& m = modelOf("8210");
  auto id = buildIdentity(m, "490154208210015", decode("00821042"));
  serviceBootReads(id);
  FakeServicePhone phone(id.msid);
  phone.imei15 = "000000000000000";
  ServiceOptions options;
  options.writeSimlock = true;
  options.settleMs = 0;
  auto result = runServiceProvision(phone, id, options);
  check(result.msidMatched && result.verified && result.resetSent && result.resetReported &&
            result.resetIssue.empty(), "service provisioning result");
  check(result.romver == "6", "service DSP ROM version");
  check(phone.sawImei && phone.sawFaid && phone.sawSimlock && phone.sawReset,
        "service writes IMEI, FAID, SIMlock and reset");
  check(phone.imei15 == id.imei15, "service IMEI readback");

  FakeServicePhone verify(id.msid);
  verify.imei15 = id.imei15;
  ServiceOptions verifyOnly;
  verifyOnly.verifyOnly = true;
  verifyOnly.settleMs = 0;
  auto verified = runServiceProvision(verify, id, verifyOnly);
  check(verified.verified && !verified.resetSent && !verify.sawImei && !verify.sawFaid &&
            !verify.sawSimlock && !verify.sawReset,
        "service verify-only");

  FakeServicePhone noReset(id.msid);
  noReset.imei15 = "000000000000000";
  ServiceOptions noResetOptions;
  noResetOptions.settleMs = 0;
  noResetOptions.resetSettings = false;
  auto noResetResult = runServiceProvision(noReset, id, noResetOptions);
  check(noResetResult.verified && noResetResult.originalVerified && !noResetResult.resetSent &&
            !noReset.sawReset,
        "service --no-reset skips 65/08");

  // Selector 0x57 uses ten slots and an explicit suffix per slot.
  auto serviceId = buildIdentity(m, id.imei15, id.cobba, {}, {}, false);
  FakeServicePhone eeprom(serviceId.msid, 0x57);
  eeprom.imei15 = "000000000000000";
  ServiceOptions slotOptions;
  slotOptions.writeSimlock = true;
  slotOptions.settleMs = 0;
  auto result57 = runServiceProvision(eeprom, serviceId, slotOptions);
  check(result57.msidMatched && result57.verified && result57.resetSent,
        "Selector 0x57 service result");
  check(eeprom.imei15 == serviceId.imei15, "Selector 0x57 IMEI readback");
  check(encode(eeprom.lastImeiRecord) == encode(id.imei), "Service B6 record");
  check(encode(eeprom.lastFaid) == encode(id.faid), "Service B8 record");
  check(encode(eeprom.lastSimlock) == encode(id.lock1) + encode(id.lock2),
        "Service BA writes the ROM6 pair");
  check(eeprom.simlockSlots == 10 && eeprom.lastSimlockSlot == 0x0A,
        "Service BA writes all ten 0x57 slots");

  // Selector 0x4F also carries the canonical ROM6 lock pair on ROM6 models
  // (3310 v5.79); the generic service pair leaves the phone SIM-rejected.
  {
    auto& m3310 = modelOf("3310");
    auto id3310 = buildIdentity(m3310, "490154203310018", decode("00331042"), {}, {}, false);
    auto canonical3310 = buildIdentity(m3310, id3310.imei15, id3310.cobba);
    check(encode(View(id3310.lock2.data(), 12)) !=
              encode(View(canonical3310.lock2.data(), 12)),
          "3310 generic and canonical SIMlock2 differ");
    FakeServicePhone eeprom3310(id3310.msid, 0x4F);
    eeprom3310.imei15 = "000000000000000";
    auto result3310 = runServiceProvision(eeprom3310, id3310, slotOptions);
    check(result3310.verified && eeprom3310.simlockSlots == 10 &&
              encode(eeprom3310.lastSimlock) ==
                  encode(id3310.lock1) + encode(canonical3310.lock2),
          "service BA/4F writes canonical ROM6 pair");
  }

  // Selector 0x7E (5210 v5.40) uses the same ten-slot BA form; the generic
  // single BA frame is physically rejected by the handset with status 0.
  auto& m5210 = modelOf("5210");
  auto id5210 = buildIdentity(m5210, "490154205210026", decode("00521042"));
  FakeServicePhone eeprom5210(id5210.msid, 0x7E);
  eeprom5210.imei15 = "000000000000000";
  auto result5210 = runServiceProvision(eeprom5210, id5210, slotOptions);
  check(result5210.msidMatched && result5210.verified && result5210.resetSent,
        "5210 selector 0x7E provisioning result");
  check(eeprom5210.simlockSlots == 10 && eeprom5210.lastSimlockSlot == 0x0A,
        "service BA writes all ten 0x7E slots");
  check(encode(eeprom5210.lastSimlock) == encode(id5210.lock1) + encode(id5210.lock2),
        "service BA/7E writes canonical ROM6 pair");

  // Selector 0x75 (8250 v6.04) uses the extended B6 form with a trailing
  // 0xFF after the security-record checksum.
  auto& m8250 = modelOf("8250");
  auto id8250 = buildIdentity(m8250, "490154208250763", decode("00ab82f1"));
  FakeServicePhone eeprom8250(id8250.msid, 0x75);
  eeprom8250.imei15 = "000000000000000";
  auto result8250 = runServiceProvision(eeprom8250, id8250, slotOptions);
  check(result8250.msidMatched && result8250.verified && result8250.resetSent,
        "8250 selector 0x75 provisioning result");
  check(eeprom8250.imei15 == id8250.imei15, "8250 selector 0x75 IMEI readback");
  Bytes expected8250{0x00, 0x01, 0xB6, 0x75};
  append(expected8250, id8250.imei);
  append(expected8250, id8250.imeiBcd);
  expected8250.push_back(0xFF);
  uint32_t sum8250 = 0;
  for (size_t i = 1; i < expected8250.size(); ++i) sum8250 += expected8250[i];
  expected8250.push_back(uint8_t((sum8250 - 1) & 0xFF));
  expected8250.push_back(0xFF);
  check(eeprom8250.lastImeiPayload == expected8250, "service B6/75 frame trailing 0xFF");
  check(eeprom8250.sawOriginalImei && eeprom8250.originalImei == id8250.imei15 &&
            result8250.originalVerified,
        "service writes and verifies original IMEI with CD/01");
  Bytes expectedCd{0x00, 0x01, 0xCD, 0x01};
  for (char c : id8250.imei15) expectedCd.push_back(uint8_t(c - '0'));
  check(eeprom8250.lastOriginalImei.size() + 4 == expectedCd.size() &&
            std::equal(eeprom8250.lastOriginalImei.begin(), eeprom8250.lastOriginalImei.end(),
                       expectedCd.begin() + 4),
        "service CD/01 carries 15 numeric IMEI digits");
  check(eeprom8250.simlockSlots == 1, "service BA/75 uses the trailing 0xFF form");

  // Online service auto-derives COBBA and flash seed from the full B4 MSID
  // without the user supplying --cobba or --flash-crc.
  FakeServicePhone autoPhone(serviceId.msid, 0x57);
  autoPhone.imei15 = "000000000000000";
  auto autoResult = runServiceProvision(autoPhone, m, id.imei15, std::nullopt,
                                        std::nullopt, std::nullopt, slotOptions);
  check(autoResult.haveMsid && autoResult.verified && autoPhone.imei15 == id.imei15,
        "Service derives COBBA and flash seed from B4 MSID");
  check(autoPhone.lastImeiRecord == eeprom.lastImeiRecord && autoPhone.lastFaid == eeprom.lastFaid,
        "Service auto-derived records match the explicit synthetic identity");

  // Normal service prologue sends 64/01 before 64/02 and can take the selector
  // from the 64/01 reply when 64/02 omits it.
  {
    FakeServicePhone orderPhone(id.msid);
    orderPhone.imei15 = id.imei15;
    orderPhone.selectorOnlyInEnable = true;
    ServiceOptions readOptions;
    readOptions.settleMs = 0;
    auto read = readServiceIdentity(orderPhone, readOptions);
    check(orderPhone.sawEnableExtended == 1, "Service prologue sends 64/01");
    check(read.selector == 0x4F && orderPhone.selectorOnlyInEnable,
          "Service selector falls back to 64/01 reply");
    check(read.productCode == orderPhone.productCode &&
              read.languagePack == orderPhone.languagePack &&
              read.asicVersion == orderPhone.asicVersion &&
              read.cobbaVersion == orderPhone.cobbaVersion &&
              read.dspExternal == orderPhone.dspExternal &&
              read.securityCode == orderPhone.securityCode &&
              read.orderNumber == orderPhone.orderNumber &&
              read.productSerial == orderPhone.productSerial &&
              read.basicProductCode == orderPhone.basicProductCode &&
              read.manufactureMonth == orderPhone.manufactureMonth &&
              read.purchaseDate == orderPhone.purchaseDate,
          "Service --read decodes legacy identity info");
    check(read.haveSimlock && read.simlock[0] == "factory open 00000",
          "Service --read decodes SIMlock state");
  }

  // Legacy selector 0x4F falls back to the direct 67 IMEI command when B6
  // is rejected, then verifies the result through 66.
  {
    FakeServicePhone legacyPhone(id.msid);
    legacyPhone.imei15 = "000000000000000";
    legacyPhone.rejectB6 = true;
    ServiceOptions legacyOptions;
    legacyOptions.settleMs = 0;
    auto legacy = runServiceProvision(legacyPhone, id, legacyOptions);
    check(legacyPhone.sawLegacyImei && legacy.verified &&
              legacyPhone.imei15 == id.imei15,
          "Legacy 67 IMEI fallback writes and verifies");
  }

  FakeServicePhone powerPhone(id.msid);
  ServiceOptions powerOptions;
  powerOptions.timeoutMs = 200;
  auto power = runServicePowerDown(powerPhone, powerOptions);
  check(power.powerDownSent && powerPhone.sawPowerOff &&
            encode(powerPhone.lastPowerOff) == "0001ce1d00040000",
        "MBUS CE/1D phone power down command");
}

void putBE16(Bytes& b, size_t off, uint16_t v) {
  b[off] = uint8_t(v >> 8);
  b[off + 1] = uint8_t(v);
}
void putBE32(Bytes& b, size_t off, uint32_t v) {
  b[off] = uint8_t(v >> 24);
  b[off + 1] = uint8_t(v >> 16);
  b[off + 2] = uint8_t(v >> 8);
  b[off + 3] = uint8_t(v);
}
uint16_t imageSum16(View b, size_t start, size_t length) {
  uint16_t s = 0;
  for (size_t i = 0; i < length; i += 2)
    s = uint16_t(s + uint16_t((uint16_t(b[start + i]) << 8) | b[start + i + 1]));
  return s;
}
uint16_t imageSumBytes(View b, size_t start, size_t length) {
  uint16_t s = 0;
  for (size_t i = 0; i < length; ++i) s = uint16_t(s + b[start + i]);
  return s;
}
Bytes imageTestImage() {
  constexpr size_t imageSize = 2 * MiB;
  Bytes d(imageSize, 0xFF);
  // MCU header block + one MCU block.
  d[0] = 0x20;
  d[1] = 0x65;
  for (size_t i = 0x24; i < 0x240000 - 0x200000; ++i)
    d[i] = uint8_t((i * 37 + 11) & 0xFF);
  d[0x24] = 0x20;
  d[0x25] = 0x00;
  d[0x26] = 0x24;
  d[0x27] = 0x23;
  d[0x28] = 0xFF;
  d[0x29] = 0xFF;
  for (size_t i = 0x2a; i < 0x30; ++i) d[i] = 0xFF;
  d[0x23fffe - 0x200000] = 0xFF;
  d[0x23ffff - 0x200000] = 0xFF;
  // PPM header and one checked block, then the sentinel block.
  const size_t ppmOff = 0x240000 - 0x200000;
  copyAt(d, ppmOff, std::string_view("PPM\0", 4));
  d[ppmOff + 0x28] = 'A';
  const size_t ppmBlock = ppmOff + 44;
  const size_t ppmCount = 0x2c1ce4 - 0x24002c;
  putBE32(d, ppmBlock + 4, uint32_t(ppmCount));
  putBE32(d, ppmBlock + 20, 1);
  for (size_t i = 0; i < ppmCount; ++i)
    if (i >= 4 && i < 8) continue;
    else if (i >= 20 && i < 24) continue;
    else d[ppmBlock + i] = uint8_t((i * 19 + 7) & 0xFF);
  uint32_t ppmSum = 0;
  for (size_t i = ppmBlock + 4; i < ppmBlock + ppmCount; i += 4)
    ppmSum += (uint32_t(d[i]) << 24) | (uint32_t(d[i + 1]) << 16) |
              (uint32_t(d[i + 2]) << 8) | d[i + 3];
  putBE32(d, ppmBlock, ppmSum);
  const size_t sentinel = ppmBlock + ppmCount;
  putBE32(d, sentinel + 4, 0x24);
  putBE32(d, sentinel + 20, 0);
  // EEPROM block with identity, security IMEI mirror and checksums.
  const size_t ee = 0x3e0000 - 0x200000;
  copyAt(d, ee, std::string_view("\xF0\xF0\xFF\xF8" "\x00" "\x01" "EEPROM", 12));
  for (size_t i = 0x20; i < 0x27c; ++i) d[ee + i] = uint8_t((i * 13 + 3) & 0xFF);
  const std::array<uint8_t, 6> imei = {0x35, 0x01, 0x04, 0x20, 0x95, 0x32};
  for (size_t i = 0; i < 6; ++i) {
    d[ee + 0x32 + i] = imei[i];
    d[ee + 0x162 + i] = uint8_t(imei[i] ^ 0x65u);
  }
  d[ee + 0x136] = 0x12;
  d[ee + 0x137] = 0x34;
  d[ee + 0x138] = 0x50;
  putBE16(d, ee + 0x144, imageSumBytes(d, ee + 0x26, 0x144 - 0x26 - 1));
  putBE16(d, ee + 0x27a,
          uint16_t(imageSumBytes(d, ee + 0x146, 0x27a - 0x146 - 1) - 0x1FE));
  // PMM block: security-code entry followed by an enabled counter entry.
  const size_t pmm = 0x3f0000 - 0x200000;
  copyAt(d, pmm, std::string_view("\xF0\xF0\xFF\xF8" "\x00" "\x02" "PMM\0", 10));
  auto putPmm = [&](size_t off, uint8_t enable, uint8_t id, uint16_t len,
                    uint16_t next, std::string_view value) {
    d[pmm + off] = enable;
    d[pmm + off + 1] = id;
    putBE16(d, pmm + off + 4, 0x55FF);
    putBE16(d, pmm + off + 8, len);
    putBE16(d, pmm + off + 10, next);
    std::copy(value.begin(), value.end(), d.begin() + ptrdiff_t(pmm + off + 12));
    putBE16(d, pmm + off + 6,
            imageSumBytes(d, pmm + off + 12, len));
  };
  putPmm(0x20, 0xF4, 0x4A, 6, 0x32, std::string_view("12345\0", 6));
  putPmm(0x32, 0xF4, 0x48, 1, 0x3F, std::string_view("\0", 1));
  putBE16(d, pmm + 0x3F + 4, 0xFFFF);
  // MCU checksum and footer.
  uint16_t mcu = imageSum16(d, 0x24, 0x240000 - 0x200024);
  putBE16(d, 0x22, mcu);
  const size_t footer = 0x2cfffa - 0x200000;
  putBE16(d, footer, mcu);
  putBE32(d, footer + 2, 0x11223344u);
  return d;
}
void imageTests(const fs::path& dir) {
  auto& model = modelOf("8210");
  auto good = imageTestImage();
  auto report = analyzeImage(model, good);
  check(report.ok() && report.mcuBlocks.size() == 2 && report.ppmBlocks.size() == 1 &&
            report.pmmBlocks.size() == 1 && report.eepromBlocks.size() == 1 &&
            report.pmmBlocks[0].entries.size() == 2 && report.endOfPpm == 0x2d0000,
        "Image analysis detects blocks and checksums");

  // Corrupt each checksum family and repair it in place.
  {
    auto bad = good;
    bad[0x200100 - 0x200000] ^= 0x5A;
    auto r = analyzeImage(model, bad);
    check(!r.mcuChecksumOk && !r.ok(), "Image MCU checksum mismatch detected");
    ImageRepairOptions o;
    o.checksums = true;
    auto fixed = repairImage(model, bad, o);
    check(fixed.after.ok() && fixed.after.mcuChecksumOk && fixed.data[0x200100 - 0x200000] == bad[0x200100 - 0x200000],
          "Image MCU checksum targeted repair");
  }
  {
    auto bad = good;
    bad[0x24002c - 0x200000] ^= 0xFF;
    auto r = analyzeImage(model, bad);
    check(!r.ppmBlocks[0].checksumOk, "Image PPM checksum mismatch detected");
    ImageRepairOptions o;
    o.checksums = true;
    auto fixed = repairImage(model, bad, o);
    check(fixed.after.ok(), "Image PPM checksum targeted repair");
  }
  {
    auto bad = good;
    bad[0x3e0144 - 0x200000] ^= 0x11;
    bad[0x3e027a - 0x200000] ^= 0x22;
    auto r = analyzeImage(model, bad);
    check(!r.eepromBlocks[0].checksum1Ok && !r.eepromBlocks[0].checksum2Ok,
          "Image EEPROM checksums mismatch detected");
    ImageRepairOptions o;
    o.checksums = true;
    auto fixed = repairImage(model, bad, o);
    check(fixed.after.ok(), "Image EEPROM checksum targeted repair");
  }
  {
    auto bad = good;
    bad[0x3e0162 - 0x200000] ^= 0x40;
    auto r = analyzeImage(model, bad);
    check(!r.eepromBlocks[0].imeiMirrorOk, "Image security IMEI mirror mismatch detected");
    ImageRepairOptions o;
    o.checksums = o.imeiMirror = true;
    auto fixed = repairImage(model, bad, o);
    check(fixed.after.ok() && fixed.after.eepromBlocks[0].imeiMirrorOk,
          "Image security IMEI mirror repair");
  }
  {
    auto bad = good;
    const size_t pos = 0x3f0000 - 0x200000 + 0x20 + 12;
    std::copy_n("00000\0", 6, bad.begin() + ptrdiff_t(pos));
    putBE16(bad, 0x3f0000 - 0x200000 + 0x20 + 6, imageSumBytes(bad, pos, 6));
    auto r = analyzeImage(model, bad);
    check(!r.eepromBlocks[0].pmmSecurityCodeOk && !r.ok(),
          "Image PMM security code mismatch detected");
    ImageRepairOptions o;
    o.checksums = o.securityCode = true;
    auto fixed = repairImage(model, bad, o);
    check(fixed.after.ok() && std::equal(fixed.data.begin() + ptrdiff_t(pos),
                                         fixed.data.begin() + ptrdiff_t(pos + 6),
                                         "12345\0"),
          "Image PMM security code repair");
  }
  {
    auto bad = good;
    const size_t pos = 0x3f0000 - 0x200000 + 0x32 + 12;
    bad[pos] = 7;
    putBE16(bad, 0x3f0000 - 0x200000 + 0x32 + 6, imageSumBytes(bad, pos, 1));
    ImageRepairOptions o;
    o.checksums = o.clearCounter = true;
    auto fixed = repairImage(model, bad, o);
    check(fixed.after.ok() && fixed.data[pos] == 0 && bad[pos] == 7,
          "Image PMM security counter clear");
  }
  // NokiX kill_faid_check changes MCU code and erases the four-byte PPM-end
  // flash seed, so the MCU checksum must still be repaired for real flashing.
  // kill_mcu_check genuinely bypasses the MCU checksum check.
  {
    auto killed = good;
    std::copy(KilledFaidFlashSeed.begin(), KilledFaidFlashSeed.end(),
              killed.begin() + ptrdiff_t(0x200300 - 0x200000));
    const size_t footer = 0x2cfffa - 0x200000;
    std::fill(killed.begin() + ptrdiff_t(footer + 2),
              killed.begin() + ptrdiff_t(footer + 6), uint8_t(0xFF));
    auto r = analyzeImage(model, killed);
    check(r.faidCheckKilled && r.faidBypassed() && !r.mcuChecksumBypassed() &&
              !r.mcuChecksumOk && r.ppmEndChecksumKilled && !r.ok(),
          "NokiX kill_faid_check is recognized; MCU checksum still checked");
    auto mismatches = imageChecksumMismatches(r);
    check(mismatches.size() == 1 && mismatches[0].find("MCU checksum") != std::string::npos,
          "NokiX kill_faid_check reports stale MCU checksum");
    auto fixed = repairImage(model, killed, ImageRepairOptions{true, false, false, false});
    const std::array<uint8_t, 4> erased = {0xFF, 0xFF, 0xFF, 0xFF};
    check(fixed.after.faidCheckKilled && fixed.after.mcuChecksumOk && fixed.after.ok() &&
              fixed.after.footerFound &&
              fixed.after.mcuChecksumFooter == fixed.after.mcuChecksumComputed &&
              fixed.after.ppmEndChecksumKilled &&
              std::equal(KilledFaidFlashSeed.begin(), KilledFaidFlashSeed.end(),
                         fixed.data.begin() + ptrdiff_t(0x200300 - 0x200000)) &&
              std::equal(erased.begin(), erased.end(),
                         fixed.data.begin() + ptrdiff_t(footer + 2)),
          "Checksum repair fixes MCU checksum and preserves FAID sentinel/erased seed");
  }
  {
    auto killed = good;
    const uint8_t killedHeader[8] = {0xDE, 0xAD, 0x20, 0x00,
                                     0x22, 0x20, 0x00, 0x23};
    std::copy(killedHeader, killedHeader + 8, killed.begin() + 0x22);
    auto r = analyzeImage(model, killed);
    check(r.mcuChecksumKilled && r.mcuChecksumBypassed() &&
              imageChecksumMismatches(r).empty() && r.ok(),
          "NokiX kill_mcu_check header is recognized and parsed correctly");
    auto fixed = repairImage(model, killed, ImageRepairOptions{true, false, false, false});
    check(fixed.data == killed && fixed.changes.empty(),
          "Checksum repair preserves NokiX kill_mcu header patch");
  }
  {
    auto killed = good;
    std::copy(KilledFaidFlashSeed.begin(), KilledFaidFlashSeed.end(),
              killed.begin() + ptrdiff_t(0x200300 - 0x200000));
    killed = repairImage(model, killed, ImageRepairOptions{true, false, false, false}).data;
    killed[0x24002c - 0x200000] ^= 0xFF;  // independent PPM checksum damage
    auto r = analyzeImage(model, killed);
    auto mismatches = imageChecksumMismatches(r);
    check(r.faidCheckKilled && mismatches.size() == 1 &&
              mismatches[0].find("PPM block") != std::string::npos,
          "Killed FAID bypass does not hide other checksum damage");
    ImageRepairOptions o;
    o.checksums = true;
    auto fixed = repairImage(model, killed, o);
    check(fixed.after.faidCheckKilled && fixed.after.ok() &&
              fixed.after.ppmBlocks[0].checksumOk &&
              std::equal(fixed.data.begin() + ptrdiff_t(0x200300 - 0x200000),
                         fixed.data.begin() + ptrdiff_t(0x200304 - 0x200000),
                         killed.begin() + ptrdiff_t(0x200300 - 0x200000)),
          "Killed image repair fixes independent PPM checksum only");
  }
  {
    auto bad = good;
    bad[0x200100 - 0x200000] ^= 0x5A;
    auto badPath = dir / "workflow-bad.fls";
    auto fixedPath = dir / "workflow-fixed.fls";
    auto keptPath = dir / "workflow-kept.fls";
    auto goodPath = dir / "workflow-good.fls";
    saveNew(goodPath, good);
    saveNew(badPath, bad);
    reject([&] {
      run(parse({"simulate", "--model", "8210", "--base", pathText(goodPath), "--scope", "full",
                 "--custom", pathText(badPath)}), {});
    }, "Standard workflow prompts/refuses a checksum mismatch");
    run(parse({"simulate", "--model", "8210", "--base", pathText(goodPath), "--scope", "full",
               "--custom", "--fix-checksums", pathText(badPath), "-o", pathText(fixedPath)}), {});
    auto fixedReport = analyzeImage(model, readFile(fixedPath));
    check(fixedReport.mcuChecksumOk && imageChecksumMismatches(fixedReport).empty() &&
              readFile(fixedPath) != bad,
          "Standard workflow --fix-checksums repairs the target image");
    run(parse({"simulate", "--model", "8210", "--base", pathText(goodPath), "--scope", "full",
               "--custom", "--allow-checksum-mismatch", pathText(badPath), "-o",
               pathText(keptPath)}), {});
    check(readFile(keptPath) == bad, "Standard workflow confirmation keeps the original bytes");
    auto killed = readFile(fixedPath);
    std::copy(KilledFaidFlashSeed.begin(), KilledFaidFlashSeed.end(),
              killed.begin() + ptrdiff_t(0x200300 - 0x200000));
    const size_t footer = 0x2cfffa - 0x200000;
    std::fill(killed.begin() + ptrdiff_t(footer + 2),
              killed.begin() + ptrdiff_t(footer + 6), uint8_t(0xFF));
    auto killedStalePath = dir / "workflow-killed-stale.fls";
    saveNew(killedStalePath, killed);
    reject([&] {
      run(parse({"simulate", "--model", "8210", "--base", pathText(killedStalePath),
                 "--scope", "full", "--custom", pathText(killedStalePath)}), {});
    }, "Standard workflow still checks MCU checksum on kill_faid_check image");
    auto killedFixed = repairImage(model, killed, ImageRepairOptions{true, false, false, false});
    auto killedPath = dir / "workflow-killed.fls";
    saveNew(killedPath, killedFixed.data);
    run(parse({"simulate", "--model", "8210", "--base", pathText(killedPath), "--scope", "full",
               "--custom", pathText(killedPath)}), {});
    auto killedProvPath = dir / "workflow-killed-provisioned.fls";
    std::vector<std::string> provisionLog;
    Observer provisionObs{[&](const std::string& row) { provisionLog.push_back(row); }, {}, {}};
    run(parse({"provision", "--model", "8210", "--base", pathText(killedPath), "--imei",
               "490154208210015", "--cobba", "00821042", "-o", pathText(killedProvPath)}),
        provisionObs);
    auto idDead = buildIdentity(model, "490154208210015", decode("00821042"),
                                View(KilledFaidFlashSeed.data(), KilledFaidFlashSeed.size()));
    auto killedImage = readFile(killedProvPath, model.size());
    check(std::equal(idDead.faid.begin(), idDead.faid.end(),
                     killedImage.begin() + ptrdiff_t(0x1e0026 + 0x14)) &&
              std::any_of(provisionLog.begin(), provisionLog.end(), [](const std::string& row) {
                return row.find("flash seed DEADFA1D") != std::string::npos;
              }),
          "Offline provision derives killed-FAID identity from DEADFA1D seed");
  }
  auto source = dir / "image.fls", fixedPath = dir / "image-fixed.fls";
  saveNew(source, good);
  run(parse({"image", "check", "--model", "8210", pathText(source)}), {});
  reject([&] { parse({"image", "fix", "--model", "8210", pathText(source)}); },
         "Image fix needs output");
  auto bad = good;
  bad[0x200100 - 0x200000] ^= 1;
  auto badPath = dir / "image-bad.fls";
  saveNew(badPath, bad);
  reject([&] { run(parse({"image", "check", "--model", "8210", pathText(badPath)}), {}); },
         "Image check rejects mismatch");
  run(parse({"image", "fix", "--model", "8210", pathText(badPath), "-o", pathText(fixedPath)}), {});
  run(parse({"image", "check", "--model", "8210", pathText(fixedPath)}), {});
  check(readFile(fixedPath).size() == good.size(), "Image fixed image saved");
}

void knkTests(const fs::path& dir) {
  const auto payload = bytes("KNK test payload");
  const auto full = makeKnk(0x200000, KnkKind::Full, payload);
  check(full.size() == KnkHeaderSize + payload.size() &&
            std::equal(full.begin(), full.begin() + 4, "KNOK") &&
            full[4] == 0 && full[5] == 0 && full[6] == 0x20 && full[7] == 0 &&
            full[8] == 2 && full[9] == 0 && full[10] == 0 && full[11] == 0,
        "KNK header layout and little-endian full address/type");
  uint8_t sum = 0;
  for (size_t i = 0; i < 12; ++i) sum = uint8_t(sum + full[i]);
  check(full[12] == uint8_t(0xFF - sum) && full[13] == 0 && full[14] == 0 &&
            full[15] == 0 && hasKnkHeader(full),
        "KNK header complement checksum matches the legacy writer");
  const auto parsed = parseKnk(full);
  check(parsed.start == 0x200000 && parsed.kind == KnkKind::Full && parsed.data == payload,
        "KNK parse round-trip");
  check(!hasKnkHeader(payload) && !hasKnkHeader(View(full).first(15)),
        "Non-KNK or short input is not treated as a container");
  reject([] { parseKnk(View(std::array<uint8_t, 15>{}.data(), 15)); }, "KNK short header");
  reject([&] { parseKnk(bytes("NOPE")); }, "KNK bad header ID");
  {
    auto bad = full;
    bad[12] ^= 1;
    reject([&] { parseKnk(bad); }, "KNK bad header checksum");
  }
  {
    auto bad = full;
    bad[8] = 3;
    uint8_t s = 0;
    for (size_t i = 0; i < 12; ++i) s = uint8_t(s + bad[i]);
    bad[12] = uint8_t(0xFF - s);
    reject([&] { parseKnk(bad); }, "KNK unknown file type");
  }
  auto flat = dir / "knk-flat.fls";
  auto fullPath = dir / "knk-full.knk";
  auto partialPath = dir / "knk-partial.knk";
  auto imported = dir / "knk-imported.fls";
  saveNew(flat, payload);
  run(parse({"knk", "export", "--start", "200000", "--full", pathText(flat), "-o",
             pathText(fullPath)}), {});
  const auto written = parseKnk(readFile(fullPath));
  check(written.start == 0x200000 && written.kind == KnkKind::Full && written.data == payload,
        "KNK CLI export writes a full container");
  run(parse({"knk", "import", pathText(fullPath), "-o", pathText(imported)}), {});
  check(readFile(imported) == payload, "KNK CLI import strips the header");
  run(parse({"knk", "info", pathText(fullPath)}), {});
  run(parse({"knk", "export", "--start", "240000", pathText(flat), "-o",
             pathText(partialPath)}), {});
  const auto partial = parseKnk(readFile(partialPath));
  check(partial.start == 0x240000 && partial.kind == KnkKind::Partial &&
            partial.data == payload,
        "KNK CLI export supports partial images at another address");
  reject([] { parse({"knk", "export", "flat.fls", "-o", "out.knk"}); },
         "KNK export needs --start");
  reject([&] {
    run(parse({"knk", "export", "--start", "240000", "--full", pathText(flat), "-o",
               pathText(dir / "knk-bad-full.knk")}), {});
  }, "KNK full export must start at 200000");
  reject([] { parse({"knk", "import", "in.knk"}); }, "KNK import needs output");
  reject([] { parse({"knk", "info", "--start", "200000", "in.knk"}); },
         "KNK info rejects export options");
  reject([&] {
    run(parse({"knk", "import", pathText(fullPath), "-o", pathText(imported)}), {});
  }, "KNK import refuses an existing output");
}


const ViewField* findViewField(const MemoryView& v, const std::string& prefix) {
  for (const auto& sec : v.sections)
    for (const auto& f : sec.fields)
      if (f.name.starts_with(prefix)) return &f;
  return nullptr;
}

void viewerTests(const fs::path& dir) {
  // Per-model external EEPROM decoding across every I2C profile.
  for (const auto& m : models) {
    if (!m.board.i2c.kib) continue;
    Bytes data(m.board.i2c.bytes());
    for (size_t i = 0; i < data.size(); ++i) data[i] = uint8_t(i * 29u + 7u);
    auto id = buildIdentity(m, "490154208210015", decode("00160010"));
    provisionEeprom(data, m, id, "12345");
    auto view = inspectMemory(m, data, true);
    auto* imei = findViewField(view, "IMEI BCD");
    auto* orig = findViewField(view, "Original IMEI mirror");
    auto* sec = findViewField(view, "Security state 0x0701");
    auto* flid = findViewField(view, "FLID/FAID");
    auto* sim = findViewField(view, "SIMlock pair 1");
    bool allCks = true;
    bool hasCks = false;
    for (const auto& section : view.sections)
      if (section.name == "Checksums")
        for (const auto& f : section.fields) {
          hasCks = true;
          allCks &= f.checksum == "OK";
        }
    check(imei && imei->value == "490154208210015" && orig &&
              orig->value == "490154208210015" && sec &&
              sec->value.find("12345") != std::string::npos && flid &&
              !flid->value.empty() && sim && sim->length == 24 && hasCks && allCks &&
              view.warnings.empty(),
          std::string(m.name) + " external EEPROM decoded identity, SIMlock and checksums");
  }

  // In-flash ROM6 decode across two model families and NokiX markers.
  auto clean = imageTestImage();
  auto& m8210 = modelOf("8210");
  auto id8210 = buildIdentity(m8210, "490154208210015", decode("00821042"));
  provisionRom6Image(clean, m8210, id8210, "12345", "TEST00001");
  ImageRepairOptions repair;
  repair.checksums = true;
  repair.securityCode = true;
  clean = repairImage(m8210, clean, repair).data;
  check(analyzeImage(m8210, clean).ok(), "In-flash viewer fixture checksums are clean");
  {
    auto cross = clean;
    copyAt(cross, 0x100, "V 5.22\n20-04-01\nNSB-7\n");
    putBE16(cross, m8210.calibCksum - Base, m8210.calibStale);
    const auto& fw = modelOf("8290");
    check(&settingsProfile(m8210, cross) == &fw && &settingsProfile(m8210, clean) == &m8210,
          "Unambiguous firmware selects EEPROM offsets without changing the physical board");
    provisionRom6Image(cross, m8210, id8210, "45123", "TEST00001");
    auto decoded = inspectRom6Identity(m8210, cross);
    auto crossView = inspectMemory(m8210, cross, false);
    const auto* sec = findViewField(crossView, "Security state 0x0701");
    check(decoded.seccode == "45123" && decoded.securityOffset == rom6SecurityCodeOffset(fw) &&
              sec && sec->start == 0x1e0026 + decoded.securityOffset &&
              be(cross, m8210.calibCksum - Base, 2) == m8210.calibStale,
          "Cross-flash viewer and provisioner agree on firmware offsets and calibration");
    copyAt(cross, 0x180, "V 5.31\n20-04-01\nNSM-3\n");
    check(&settingsProfile(m8210, cross) == &m8210,
          "Ambiguous MCU tags must not silently select a different EEPROM layout");
    auto other = clean;
    copyAt(other, 0x100, "V 5.31\n20-04-01\nNHM-6\n");
    check(&settingsProfile(m8210, other) == &m8210,
          "A different flash size cannot redirect in-flash EEPROM fields");
  }
  auto view = inspectMemory(m8210, clean, false);
  check(findViewField(view, "IMEI BCD") &&
            findViewField(view, "IMEI BCD")->value == "490154208210015" &&
            findViewField(view, "Original IMEI mirror") &&
            findViewField(view, "Original IMEI mirror")->value == "490154208210015" &&
            findViewField(view, "Security code") &&
            findViewField(view, "Security code")->value == "12345" &&
            findViewField(view, "Device serial") &&
            findViewField(view, "Device serial")->value == "TEST00001" &&
            findViewField(view, "FLID/FAID") && findViewField(view, "MCU header checksum") &&
            findViewField(view, "PPM block 1") && findViewField(view, "PMM entry 1.1") &&
            findViewField(view, "EEPROM checksum 1") &&
            std::any_of(view.sections.begin(), view.sections.end(), [](const ViewSection& s) {
              return s.name.find("Calibration") != std::string::npos;
            }),
        "In-flash viewer decodes MCU/PPM/PMM/EEPROM, identity, checksums and calibration");
  auto view3310 = [&] {
    auto img = imageTestImage();
    auto& m3310 = modelOf("3310");
    auto id = buildIdentity(m3310, "490154203310018", decode("00331042"));
    provisionRom6Image(img, m3310, id, "12345", "SER331001");
    repair.checksums = true;
    repair.securityCode = true;
    img = repairImage(m3310, img, repair).data;
    return inspectMemory(m3310, img, false);
  }();
  check(findViewField(view3310, "IMEI BCD") &&
            findViewField(view3310, "IMEI BCD")->value == "490154203310018" &&
            findViewField(view3310, "Security state 0x0701") &&
            findViewField(view3310, "Security state 0x0701")->value.find("12345") !=
                std::string::npos,
        "In-flash viewer decodes NHM-5/3310 identity and security state");

  // Diff classifications: identity, firmware, checksum-only, calibration and NokiX.
  MemoryEditOptions edit;
  edit.imei = "490154203310018";
  edit.cobba = "00821042";
  edit.seccode = "54321";
  edit.serial = "NEWSER123";
  auto edited = editMemory(m8210, clean, false, edit);
  check(!edited.diff.identical() && edited.diff.identityChanged &&
            !edited.diff.firmwareChanged && !edited.diff.calibrationChanged &&
            edited.diff.checksumOnly == false &&
            findViewField(edited.after, "IMEI BCD")->value == "490154203310018" &&
            findViewField(edited.after, "Security code")->value == "54321" &&
            analyzeImage(m8210, edited.data).ok() &&
            clean == repairImage(m8210, clean, repair).data,
        "In-flash semantic edit changes identity without mutating source and repairs checksums");
  edit.flashCrc = "deadfa1d";
  auto seeded = editMemory(m8210, clean, false, edit);
  auto seededId = buildIdentity(m8210, "490154203310018", decode("00821042"),
                                View(KilledFaidFlashSeed.data(), KilledFaidFlashSeed.size()));
  const size_t seededPayload = 0x3e0000 - 0x200000 + 0x26;
  check(std::equal(seededId.faid.begin(), seededId.faid.end(),
                   seeded.data.begin() + ptrdiff_t(seededPayload + 0x14)),
        "In-flash semantic edit honours explicit flash seed/CRC override");
  auto firmware = clean;
  firmware[0x200100 - 0x200000] ^= 0x5A;
  auto fdiff = diffMemory(m8210, clean, firmware, false);
  check(fdiff.firmwareChanged && !fdiff.settingsChanged && !fdiff.identityChanged &&
            !fdiff.checksumOnly && !fdiff.ranges.empty() &&
            fdiff.ranges.front().label.find("firmware") != std::string::npos,
        "Diff classifies firmware/program change");
  auto checksumOnly = clean;
  checksumOnly[0x22] ^= 0xFF;
  auto cdiff = diffMemory(m8210, clean, checksumOnly, false);
  check(cdiff.checksumOnly && !cdiff.firmwareChanged && !cdiff.settingsChanged &&
            !cdiff.identityChanged && !cdiff.ranges.empty() &&
            cdiff.ranges.front().label.find("checksum") != std::string::npos,
        "Diff classifies checksum-only change");
  auto killed = imageTestImage();
  std::copy(KilledFaidFlashSeed.begin(), KilledFaidFlashSeed.end(),
            killed.begin() + ptrdiff_t(0x200300 - 0x200000));
  const size_t footer = 0x2cfffa - 0x200000;
  std::fill(killed.begin() + ptrdiff_t(footer + 2),
            killed.begin() + ptrdiff_t(footer + 6), uint8_t(0xFF));
  ImageRepairOptions krepair;
  krepair.checksums = true;
  killed = repairImage(m8210, killed, krepair).data;
  auto kdiff = diffMemory(m8210, clean, killed, false);
  check(kdiff.nokiXChanged, "Diff classifies NokiX patch change");
  auto kedit = editMemory(m8210, killed, false, edit);
  auto kre = analyzeImage(m8210, kedit.data);
  check(kre.faidCheckKilled && kre.ok() &&
            findViewField(kedit.after, "NokiX kill_faid_check"),
        "In-flash edit preserves NokiX kill_faid_check bypass");
  auto killMcu = clean;
  const uint8_t killedHeader[8] = {0xDE, 0xAD, 0x20, 0x00,
                                   0x22, 0x20, 0x00, 0x23};
  std::copy(killedHeader, killedHeader + 8, killMcu.begin() + 0x22);
  auto mcuEdit = editMemory(m8210, killMcu, false, edit);
  auto mre = analyzeImage(m8210, mcuEdit.data);
  check(mre.mcuChecksumKilled && mre.mcuChecksumBypassed() && mre.ok() &&
            findViewField(mcuEdit.after, "NokiX kill_mcu_check"),
        "In-flash edit preserves NokiX kill_mcu_check bypass");

  // External EEPROM edit, calibration diff and plausibility warning.
  auto& m5110 = modelOf("5110");
  Bytes ee(2048);
  for (size_t i = 0; i < ee.size(); ++i) ee[i] = uint8_t(i * 7u + 3u);
  auto eid = buildIdentity(m5110, "490154208210015", decode("00511042"));
  provisionEeprom(ee, m5110, eid, "12345", "490154203310018");
  auto eeView = inspectMemory(m5110, ee, true);
  check(std::any_of(eeView.warnings.begin(), eeView.warnings.end(), [](const std::string& w) {
          return w.find("Original IMEI mirror differs") != std::string::npos;
        }) && checkEeprom(m5110, ee).changes == 0,
        "Plausibility warning survives valid EEPROM checksums");
  auto calEe = ee;
  calEe[0x75] ^= 0x01;
  auto eeCalDiff = diffMemory(m5110, ee, calEe, true);
  check(eeCalDiff.calibrationChanged && eeCalDiff.settingsChanged,
        "EEPROM diff classifies calibration/tune change");
  MemoryEditOptions eedit;
  eedit.imei = "490154208210015";
  eedit.cobba = "00511042";
  eedit.seccode = "54321";
  eedit.fixSimlock = true;
  auto eedited = editMemory(m5110, ee, true, eedit);
  check(eedited.diff.identityChanged && eedited.diff.settingsChanged &&
            checkEeprom(m5110, eedited.data).changes == 0 &&
            decodeEepromIdentity(m5110, eedited.data).seccode == "54321" &&
            ee != eedited.data,
        "EEPROM semantic edit updates security code and keeps checksums valid");

  // CLI view/diff/edit smoke tests.
  auto cleanPath = dir / "viewer-clean.fls";
  auto editedFile = dir / "viewer-edited.fls";
  auto damagedPath = dir / "viewer-damaged.fls";
  saveNew(cleanPath, clean);
  auto badImage = clean;
  badImage[0x200100 - 0x200000] ^= 0x5A;
  saveNew(damagedPath, badImage);
  std::vector<std::string> log;
  Observer obs{[&](const std::string& line) { log.push_back(line); }, {}, {}};
  run(parse({"image", "view", "--model", "8210", pathText(cleanPath)}), obs);
  check(std::any_of(log.begin(), log.end(), [](const std::string& l) {
          return l.find("[MCU]") != std::string::npos;
        }) &&
            std::any_of(log.begin(), log.end(), [](const std::string& l) {
              return l.find("IMEI BCD") != std::string::npos;
            }),
        "CLI image view prints decoded sections and identity fields");
  log.clear();
  run(parse({"image", "diff", "--model", "8210", pathText(cleanPath),
             pathText(damagedPath)}), obs);
  check(!log.empty() && log.front().find("firmware") != std::string::npos,
        "CLI image diff reports semantic classification");
  run(parse({"image", "edit", "--model", "8210", pathText(cleanPath), "-o",
             pathText(editedFile), "--imei", "490154203310018", "--cobba", "00821042",
             "--seccode", "54321"}), obs);
  check(readFile(cleanPath) == clean && fs::is_regular_file(editedFile) &&
            inspectRom6Identity(m8210, readFile(editedFile)).imei == "490154203310018",
        "CLI image edit writes a new file and preserves the source");
  auto eePath = dir / "viewer-ee.bin";
  saveNew(eePath, ee);
  log.clear();
  run(parse({"eeprom", "view", "--model", "5110", pathText(eePath)}), obs);
  check(std::any_of(log.begin(), log.end(), [](const std::string& l) {
          return l.find("SIMlock pair 1") != std::string::npos;
        }),
        "CLI eeprom view prints SIMlock slots");
  log.clear();
  run(parse({"eeprom", "diff", "--model", "5110", pathText(eePath),
             pathText(eePath)}), obs);
  check(!log.empty() && log.front() == "Byte-identical", "CLI eeprom diff reports identical");
  auto eeEdited = dir / "viewer-ee-edited.bin";
  run(parse({"eeprom", "edit", "--model", "5110", pathText(eePath), "-o", pathText(eeEdited),
             "--imei", "490154208210015", "--cobba", "00511042", "--seccode", "54321",
             "--fix-simlock"}), obs);
  check(readFile(eePath) == ee && fs::is_regular_file(eeEdited) &&
            decodeEepromIdentity(m5110, readFile(eeEdited, 2048)).seccode == "54321",
        "CLI eeprom edit writes a new file and preserves the source");

  // Provenance origins flow from snapshot context into decoded fields.
  {
    MemoryContext svc;
    svc.origin = "service-read";
    svc.cobba = "00821042";
    auto svcView = inspectMemory(m8210, clean, false, svc);
    auto* imei = findViewField(svcView, "IMEI BCD");
    auto* cobba = findViewField(svcView, "COBBA");
    auto* crc = findViewField(svcView, "Flash CRC");
    auto* msid = findViewField(svcView, "MSID");
    check(imei && imei->origin == "service-read" && cobba &&
              cobba->value == "00821042" && crc && !crc->value.empty() && msid &&
              !msid->value.empty() && imei->origin != "image-read",
          "Viewer applies service-read provenance and decodes COBBA/MSID/Flash CRC");
    MemoryContext hw{"hardware-read", "00511042", ""};
    auto hwView = inspectMemory(m5110, ee, true, hw);
    auto* hwImei = findViewField(hwView, "IMEI BCD");
    auto* hwCobba = findViewField(hwView, "COBBA");
    check(hwImei && hwImei->origin == "hardware-read" && hwCobba &&
              hwCobba->value == "00511042",
          "EEPROM viewer applies hardware-read provenance and COBBA context");
    MemoryContext user{"user-asserted", "", ""};
    auto userView = inspectMemory(m5110, ee, true, user);
    check(findViewField(userView, "IMEI BCD") &&
              findViewField(userView, "IMEI BCD")->origin == "user-asserted",
          "Viewer applies user-asserted provenance");
  }

  // Full identity delta: IMEI, original IMEI, COBBA, MSID, Flash CRC,
  // security code and SIMlock slot change.
  std::array<uint8_t, 24> slotBytes{};
  for (size_t i = 0; i < slotBytes.size(); ++i) slotBytes[i] = uint8_t(i * 3 + 1);
  MemoryEditOptions full;
  full.imei = "490154203310018";
  full.originalImei = "490154203237518";
  full.cobba = "00160010";
  // Use a value different from the fixture's PPM footer (11223344).
  full.flashCrc = "11223345";
  full.seccode = "54321";
  full.serial = "NEWSER123";
  full.simlockSlot = "2:" + encode(View(slotBytes.data(), slotBytes.size()));
  auto fullEdit = editMemory(m8210, clean, false, full);
  auto hasDelta = [&](std::string_view prefix) {
    return std::any_of(fullEdit.diff.identityDelta.begin(), fullEdit.diff.identityDelta.end(),
                       [&](const std::string& d) { return d.starts_with(prefix); });
  };
  check(hasDelta("IMEI:") && hasDelta("Original IMEI:") && hasDelta("COBBA:") &&
            hasDelta("MSID:") && hasDelta("Flash CRC:") && hasDelta("Security code:") &&
            hasDelta("SIMlock:"),
        "Diff identity delta reports all identity fields including SIMlock");
  check(findViewField(fullEdit.after, "COBBA") &&
            findViewField(fullEdit.after, "COBBA")->value == "00160010" &&
            findViewField(fullEdit.after, "Flash CRC") &&
            findViewField(fullEdit.after, "Flash CRC")->value == full.flashCrc &&
            findViewField(fullEdit.after, "MSID") &&
            !findViewField(fullEdit.after, "MSID")->value.empty() &&
            analyzeImage(m8210, fullEdit.data).ok(),
        "Edited image decodes new COBBA, Flash CRC and MSID with valid checksums");
  {
    View partition = View(fullEdit.data).subspan(m8210.settings - Base);
    uint32_t payload = 0;
    require(locateRom6Identity(partition, payload), "Edited identity frame missing");
    size_t slotOff = size_t(m8210.settings - Base) + payload + 0x20 + 24;
    check(std::equal(slotBytes.begin(), slotBytes.end(),
                     fullEdit.data.begin() + ptrdiff_t(slotOff)),
          "In-flash SIMlock slot edit writes the requested 24-byte pair slot");
  }
  check(std::any_of(fullEdit.warnings.begin(), fullEdit.warnings.end(),
                    [](const std::string& w) {
                      return w.find("Original IMEI mirror differs") != std::string::npos;
                    }),
        "Original-IMEI plausibility warning retained after edit");
  auto fullEditPath = dir / "viewer-full-edit.fls";
  saveNew(fullEditPath, fullEdit.data);
  log.clear();
  run(parse({"image", "diff", "--model", "8210", "--cobba", "00160010",
             pathText(cleanPath), pathText(fullEditPath)}), obs);
  auto cliHas = [&](std::string_view needle) {
    return std::any_of(log.begin(), log.end(), [&](const std::string& row) {
      return row.find(needle) != std::string::npos;
    });
  };
  check(cliHas("identity  COBBA:") && cliHas("identity  MSID:") &&
            cliHas("identity  Flash CRC:") && cliHas("identity  Security code:") &&
            cliHas("identity  SIMlock:") && cliHas("identity  Original IMEI:"),
        "CLI image diff --cobba prints the full identity delta");

  // EEPROM SIMlock slot edit and original mirror warning retention.
  {
    auto& m3210 = modelOf("3210");
    Bytes bigEe(m3210.board.i2c.bytes());
    for (size_t i = 0; i < bigEe.size(); ++i) bigEe[i] = uint8_t(i * 11u + 9u);
    auto bigId = buildIdentity(m3210, "490154208210015", decode("00321042"));
    provisionEeprom(bigEe, m3210, bigId, "12345");
    auto layout = eepromLayout(m3210);
    MemoryEditOptions se;
    se.imei = "490154208210015";
    se.originalImei = "490154203310018";
    se.cobba = "00321042";
    se.seccode = "54321";
    se.simlockSlot = "2:" + encode(View(slotBytes.data(), slotBytes.size()));
    auto res = editMemory(m3210, bigEe, true, se);
    const size_t off = layout.simlockOff;
    check(std::equal(slotBytes.begin(), slotBytes.end(),
                     res.data.begin() + ptrdiff_t(off + 24)) &&
              std::equal(bigEe.begin() + ptrdiff_t(off),
                         bigEe.begin() + ptrdiff_t(off + 24),
                         res.data.begin() + ptrdiff_t(off)) &&
              std::equal(bigEe.begin() + ptrdiff_t(off + 48),
                         bigEe.begin() + ptrdiff_t(off + 72),
                         res.data.begin() + ptrdiff_t(off + 48)) &&
              checkEeprom(m3210, res.data).changes == 0 &&
              std::any_of(res.diff.identityDelta.begin(), res.diff.identityDelta.end(),
                          [](const std::string& d) { return d.starts_with("SIMlock:"); }) &&
              std::any_of(res.warnings.begin(), res.warnings.end(),
                          [](const std::string& w) {
                            return w.find("Original IMEI mirror differs") != std::string::npos;
                          }),
          "EEPROM SIMlock slot edit preserves other slots and retained warnings");
  }
  {
    auto CLI_slot = dir / "viewer-ee-slot.bin";
    log.clear();
    run(parse({"eeprom", "edit", "--model", "5110", pathText(eePath), "-o",
               pathText(CLI_slot), "--imei", "490154208210015", "--cobba", "00511042",
               "--simlock-slot", "1:" + encode(View(slotBytes.data(), slotBytes.size()))}),
        obs);
    check(fs::is_regular_file(CLI_slot) &&
              std::equal(slotBytes.begin(), slotBytes.end(),
                         readFile(CLI_slot, 2048).begin() + eepromLayout(m5110).simlockOff),
          "CLI eeprom edit --simlock-slot writes a new slot edit file");
  }

  // Checksum repair warnings when a source mismatch would otherwise be re-signed.
  {
    auto corruptEe = ee;
    corruptEe[0x90] ^= 0x01;
    MemoryEditOptions w;
    w.imei = "490154208210015";
    w.cobba = "00511042";
    w.seccode = "54321";
    auto warned = editMemory(m5110, corruptEe, true, w);
    check(std::any_of(warned.warnings.begin(), warned.warnings.end(), [](const std::string& x) {
            return x.find("Checksum repair would sign over source EEPROM data") !=
                   std::string::npos;
          }),
          "EEPROM edit warns when checksum repair would bless stale/corrupted data");
    auto corruptFlash = clean;
    corruptFlash[0x200100 - 0x200000] ^= 0x5A;
    auto warnedFlash = editMemory(m8210, corruptFlash, false, edit);
    check(std::any_of(warnedFlash.warnings.begin(), warnedFlash.warnings.end(),
                      [](const std::string& x) {
                        return x.find("Checksum repair would sign over a source checksum mismatch") !=
                               std::string::npos;
                      }),
          "In-flash edit warns when checksum repair would bless corrupted firmware");
  }

  // Edited snapshot feeds Compose and normal write review.
  {
    auto wroot = dir / "viewer-workflow-store";
    Store wstore(wroot);
    wstore.init();
    wstore.ensureBoard("00821042", "8210", "NSM-3", "user-asserted");
    IdentityRecord rec;
    rec.imei = "490154203310018";
    rec.originalImei = "490154203310018";
    rec.seccode = "54321";
    rec.serial = "NEWSER123";
    rec.source = "user-asserted";
    rec.provenance["imei"] = "user-asserted";
    wstore.addIdentity("00821042", rec);
    auto recipeSource = dir / "viewer-workflow-recipe.fls";
    saveNew(recipeSource, clean);
    LibraryImportOptions lo;
    lo.model = &m8210;
    lo.kind = "firmware";
    lo.name = "viewer-recipe";
    auto recipe = importLibraryAsset(wstore, recipeSource, lo);
    SnapshotRecord snap;
    snap.kind = "edited-copy";
    snap.trust = "generated";
    snap.model = "8210";
    snap.digest = hash(edited.data);
    snap.source = "viewer-test";
    auto editedSnap =
        wstore.addBoardSnapshot("00821042", snap, {{"source", "edited.fls", edited.data}});
    auto composedPath = dir / "viewer-workflow-composed.fls";
    auto comp = composeBoardRecipe(wstore, "00821042", recipe.id, composedPath,
                                   {.fixChecksums = true, .sourceSnapshot = editedSnap});
    auto composedData = readFile(composedPath);
    check(comp.sourceSnapshot == editedSnap && !comp.snapshot.empty() &&
              std::any_of(comp.warnings.begin(), comp.warnings.end(),
                          [](const std::string& w) {
                            return w.find("Composed from board snapshot") != std::string::npos;
                          }) &&
              analyzeImage(m8210, composedData).ok() &&
              inspectRom6Identity(m8210, composedData).imei == "490154203310018",
          "Edited snapshot feeds board composition with linked source snapshot");
    auto composedCli = dir / "viewer-workflow-composed-cli.fls";
    log.clear();
    run(parse({"board", "compose", "00821042", "--recipe", recipe.id, "--source-snapshot",
               editedSnap, "--store", pathText(wroot), "-o", pathText(composedCli)}), obs);
    check(fs::is_regular_file(composedCli) &&
              std::any_of(log.begin(), log.end(), [](const std::string& l) {
                return l.find("Composed from board snapshot") != std::string::npos;
              }),
          "CLI board compose --source-snapshot composes from an edited snapshot");
    auto workflowInput = dir / "viewer-workflow-input.fls";
    saveNew(workflowInput, edited.data);
    std::vector<std::string> writeLog;
    Observer wobs{[&](const std::string& row) { writeLog.push_back(row); }, {}, {}};
    auto wrOpts = parse({"write", "--fast", "--model", "8210", "--port", "COM1", "--scope",
                         "full", "--custom", "--store", pathText(wroot), "--cobba",
                         "00821042", pathText(workflowInput)});
    auto wr = fastReview(wrOpts, wobs, nullptr);
    check(wr.digest == hash(edited.data) && wr.checksumIssues.empty() &&
              !writeLog.empty(),
          "Edited output feeds the normal fast write review unchanged");

    // Identity-revision diff API and CLI.
    wstore.ensureBoard("00331042", "3310", "NHM-5", "user-asserted");
    IdentityRecord revA;
    revA.imei = "490154203310018";
    revA.originalImei = "490154203310018";
    revA.cobba = "00331042";
    revA.msid = "0102030405060708090a0b0c0d";
    revA.flashCrc = "aabbccdd";
    revA.seccode = "12345";
    revA.simlock = "closed";
    revA.serial = "OLD123456";
    revA.faid = "11";
    revA.source = "service-read";
    revA.provenance["imei"] = "service-read";
    revA.provenance["msid"] = "service-read";
    auto revAId = wstore.addIdentity("00331042", revA);
    IdentityRecord revB = revA;
    revB.imei = "490154208210015";
    revB.originalImei = "490154203237518";
    revB.cobba = "00160010";
    revB.msid = "0d0c0b0a090807060504030201";
    revB.flashCrc = "11223344";
    revB.seccode = "54321";
    revB.simlock = "open";
    revB.serial = "NEW123456";
    revB.faid = "22";
    revB.source = "user-asserted";
    revB.provenance["imei"] = "user-asserted";
    revB.provenance["msid"] = "service-read";
    auto revBId = wstore.addIdentity("00331042", revB);
    auto storedIds = wstore.identities("00331042");
    IdentityRecord storedA = revA, storedB = revB;
    for (const auto& r : storedIds) {
      if (r.id == revAId) storedA = r;
      if (r.id == revBId) storedB = r;
    }
    auto idiff = diffIdentities(storedA, storedB);
    auto hasChanged = [&](const std::vector<IdentityFieldDiff>& rows, const char* name) {
      return std::any_of(rows.begin(), rows.end(), [&](const IdentityFieldDiff& f) {
        return f.name == name && f.changed;
      });
    };
    check(!idiff.identical() && idiff.beforeId == revAId && idiff.afterId == revBId &&
              hasChanged(idiff.fields, "IMEI") &&
              hasChanged(idiff.fields, "Original IMEI") &&
              hasChanged(idiff.fields, "COBBA") && hasChanged(idiff.fields, "MSID") &&
              hasChanged(idiff.fields, "Flash CRC") &&
              hasChanged(idiff.fields, "Security code") &&
              hasChanged(idiff.fields, "SIMlock") &&
              hasChanged(idiff.provenance, "source") &&
              hasChanged(idiff.provenance, "imei") &&
              !hasChanged(idiff.provenance, "msid") &&
              diffIdentities(storedA, storedA).identical(),
          "Identity revision diff compares all identity fields and provenance");
    log.clear();
    run(parse({"board", "identity-diff", "00331042", revAId, revBId, "--store",
               pathText(wroot)}), obs);
    auto cliIdentityHas = [&](std::string_view needle) {
      return std::any_of(log.begin(), log.end(), [&](const std::string& row) {
        return row.find(needle) != std::string::npos;
      });
    };
    check(cliIdentityHas("Identity diff 00331042") &&
              cliIdentityHas("field IMEI: 490154203310018 -> 490154208210015") &&
              cliIdentityHas("field SIMlock: closed -> open") &&
              cliIdentityHas("provenance source: service-read -> user-asserted") &&
              cliIdentityHas("provenance imei: service-read -> user-asserted") &&
              cliIdentityHas("provenance msid: service-read -> service-read  unchanged"),
          "CLI board identity-diff prints field and provenance changes");
    reject([&] {
      run(parse({"board", "identity-diff", "00331042", revAId, "rev-missing", "--store",
                 pathText(wroot)}), obs);
    }, "CLI board identity-diff rejects an unknown revision");
  }
}

void storeTests(const fs::path& dir) {
  // Small JSON value round-trip and rejection checks.
  {
    auto j = parseJson(R"({"schema":1,"ok":true,"name":"a\nb\"c","items":[1,2,null,"x"],"nested":{"k":"hé"}})");
    check(j["schema"].asInt() == 1 && j["ok"].asBool() && j["name"].asString() == "a\nb\"c" &&
              j["items"].array().size() == 4 && j["nested"]["k"].asString() == "hé",
          "JSON parse and typed access");
    auto dumped = j.dump(2);
    auto again = parseJson(dumped);
    check(again["name"].asString() == j["name"].asString() &&
              again["nested"]["k"].asString() == "hé",
          "JSON dump/parse round-trip preserves strings");
    reject([] { parseJson("{bad}"); }, "JSON rejects bare keys");
    reject([] { parseJson("{\"a\":1,\"a\":2}"); }, "JSON rejects duplicate keys");
    reject([] { parseJson("{\"a\":1} trailing"); }, "JSON rejects trailing data");
  }
  check(normalizeCobba("0x00331042") == "00331042" &&
            normalizeCobba("0033104a") == "0033104A",
        "COBBA normalisation accepts 0x and lower-case hex");
  reject([] { normalizeCobba("331042"); }, "COBBA requires eight hex digits");
  reject([] { normalizeCobba("003310ZZ"); }, "COBBA rejects non-hex digits");

  auto root = dir / "store";
  Store store(root);
  check(!store.initialized(), "Store is absent before init");
  store.init();
  check(store.initialized() && store.metadata()["schema"].asInt() == StoreSchemaVersion,
        "Store init writes versioned metadata");
  store.init();
  check(store.initialized(), "Store init is idempotent");
  auto payload = bytes("store blob payload");
  auto digest = store.putBlob(payload);
  check(digest == hash(payload) && store.hasBlob(digest) && store.readBlob(digest) == payload,
        "Content-addressed blob round-trip");
  check(store.putBlob(payload) == digest, "Duplicate blob reuses content address");
  {
    auto blobPath = store.blobPath(digest);
    auto bad = payload;
    bad[0] ^= 1;
    saveNew(blobPath.parent_path() / "tamper.tmp", bad);
    auto saved = readFile(blobPath);
    fs::remove(blobPath);
    saveNew(blobPath, bad);
    reject([&] { (void)store.readBlob(digest); }, "Damaged store blob is detected");
    fs::remove(blobPath);
    saveNew(blobPath, saved);
    fs::remove(blobPath.parent_path() / "tamper.tmp");
  }

  const auto& m8210 = modelOf("8210");
  auto norPath = dir / "8210-store.fls";
  saveNew(norPath, imageTestImage());
  BoardImportOptions opt;
  opt.model = &m8210;
  opt.cobba = "0x00821042";
  opt.label = "bench-8210";
  opt.imei = "490154208210015";
  opt.originalImei = "490154208210015";
  opt.seccode = "12345";
  opt.source = "service-read";
  auto imported = importBoardAsset(store, norPath, opt);
  check(imported.bound && imported.board == "00821042" && imported.kind == "nor-read" &&
            imported.trust == "single-read" && !imported.snapshot.empty() &&
            !imported.identity.empty(),
        "Board import creates a bound profile, snapshot and identity revision");
  {
    BoardImportOptions profileOnly;
    profileOnly.model = &m8210;
    profileOnly.cobba = "0x00ab82f1";
    profileOnly.label = "new-workspace";
    profileOnly.imei = "490154208210015";
    profileOnly.originalImei = "490154208210015";
    profileOnly.seccode = "12345";
    profileOnly.source = "service-read";
    Store profileStore(dir / "profile-store");
    profileStore.init();
    auto created = ensureHandsetProfile(profileStore, profileOnly);
    auto prof = profileStore.board("00AB82F1");
    auto idsNew = profileStore.identities("00AB82F1");
    check(created.created && created.owner == "00AB82F1" && !created.identity.empty() &&
              profileStore.snapshots("00AB82F1").empty() && idsNew.size() == 1 &&
              idsNew[0].imei == "490154208210015" && idsNew[0].source == "service-read" &&
              prof["hardware"]["model"].asString() == "8210",
          "Identify-only handset creates a board workspace without a backup snapshot");
    bool intakeEvent = false;
    for (const auto& e : fs::directory_iterator(profileStore.root / "boards" / "00AB82F1" / "history")) {
      auto b = readFile(e.path());
      auto ev = parseJson(std::string(b.begin(), b.end()));
      if (ev["type"].stringOr() == "profile-create" &&
          ev["identity_revision"].stringOr() == created.identity)
        intakeEvent = true;
    }
    check(intakeEvent, "Identify-only profile records an intake history event");
    profileOnly.imei = "490154203310018";
    profileOnly.source = "user-asserted";
    auto updated = ensureHandsetProfile(profileStore, profileOnly);
    check(!updated.created && profileStore.identities("00AB82F1").size() == 2,
          "Updating an identify-only profile adds an identity revision");
  }
  auto profile = store.board("00821042");
  auto snaps = store.snapshots("00821042");
  auto ids = store.identities("00821042");
  check(profile["hardware"]["model"].asString() == "8210" &&
            profile["labels"].array().size() == 1 && snaps.size() == 1 &&
            snaps[0].trust == "single-read" && snaps[0].model == "8210" &&
            snaps[0].audit == "checksums-ok" && ids.size() == 1 &&
            ids[0].imei == opt.imei && ids[0].source == "service-read" &&
            ids[0].provenance["imei"].asString() == "service-read",
        "Board profile stores hardware, label, snapshot and identity provenance");
  auto second = importBoardAsset(store, norPath, opt);
  check(second.snapshot != imported.snapshot && store.snapshots("00821042").size() == 2 &&
            store.storeSummary()["blobs"].asInt() == 2,
        "Importing the same bytes twice reuses the blob and adds a snapshot");
  // One blob for our explicit payload plus one for the NOR image.
  auto recOpt = opt;
  recOpt.cobba.clear();
  recOpt.source = "user-asserted";
  recOpt.imei = "490154208210015";
  recOpt.sramFailed = true;
  auto rec = importBoardAsset(store, norPath, recOpt);
  auto recSnapshot = parseJson(std::string([&] {
    auto b = readFile(store.root / "recovery" / rec.recovery / "snapshots" /
                      (rec.snapshot + ".json"));
    return std::string(b.begin(), b.end());
  }()));
  check(!rec.bound && !rec.recovery.empty() && store.recovery(rec.recovery)["status"].asString() ==
            "awaiting-cobba" && store.recoveries().size() == 1 &&
            store.recovery(rec.recovery)["hardware"]["sram_hpi_status"].asString() == "failed" &&
            recSnapshot["kind"].asString() == "untrusted-before" &&
            recSnapshot["trust"].asString() == "single-read",
        "Import without COBBA creates unbound recovery with SRAM state and untrusted-before evidence");
  store.bindRecovery(rec.recovery, "00821042");
  check(store.recovery(rec.recovery)["status"].asString() == "bound" &&
            store.recovery(rec.recovery)["bound_to"].asString() == "00821042" &&
            store.snapshots("00821042").size() == 3 &&
            store.identities("00821042").size() >= 2,
        "Binding a recovery record merges snapshots and identity into the board");
  reject([&] { store.bindRecovery(rec.recovery, "00821043"); },
         "A recovery record binds only once");

  auto& m5110 = modelOf("5110");
  Bytes ee(2048, 1);
  ee[0x74] = 0x91;
  ee[0x75] = 0xA8;
  auto checked = checkEeprom(m5110, ee);
  auto eeValid = checked.corrected;
  auto cobba5110 = normalizeCobba("00511042");
  auto handsetDigest = hash(decode(cobba5110));
  auto eepromPair = dir / "ee-pair";
  fs::create_directories(eepromPair);
  saveNew(eepromPair / "A.bin", eeValid);
  saveNew(eepromPair / "B.bin", eeValid);
  saveText(eepromPair / "pair.txt",
           "DCT3-I2C/1 5110 2048 " + hash(eeValid) + " " + handsetDigest + "\n");
  BoardImportOptions eo;
  eo.model = &m5110;
  eo.cobba = cobba5110;
  eo.source = "eeprom-read";
  auto eei = importBoardAsset(store, eepromPair, eo);
  check(eei.bound && eei.kind == "eeprom-pair" && eei.trust == "verified-pair" &&
            store.snapshots(cobba5110).size() == 1 &&
            store.snapshots(cobba5110)[0].handset == handsetDigest,
        "External EEPROM pair imports with handset binding");
  auto wrong = eo;
  wrong.cobba = "00511043";
  reject([&] { (void)importBoardAsset(store, eepromPair, wrong); },
         "EEPROM pair rejects another COBBA");
  auto unboundPair = dir / "ee-unbound";
  fs::create_directories(unboundPair);
  saveNew(unboundPair / "A.bin", eeValid);
  saveNew(unboundPair / "B.bin", eeValid);
  saveText(unboundPair / "pair.txt", "DCT3-I2C/1 5110 2048 " + hash(eeValid) + " unbound\n");
  eo.cobba.clear();
  auto eeu = importBoardAsset(store, unboundPair, eo);
  check(!eeu.bound && eeu.kind == "eeprom-pair" && eeu.trust == "verified-pair",
        "Unbound EEPROM pair becomes a recovery record");
  eo.cobba = cobba5110;
  reject([&] { (void)importBoardAsset(store, unboundPair, eo); },
         "Unbound EEPROM pair cannot bind to a COBBA");
  auto eeBadPath = dir / "5110-bad.bin";
  saveNew(eeBadPath, ee);
  BoardImportOptions eo2;
  eo2.model = &m5110;
  eo2.eeprom = true;
  eo2.cobba = cobba5110;
  auto eeb = importBoardAsset(store, eeBadPath, eo2);
  check(eeb.bound && eeb.kind == "eeprom-read" && eeb.trust == "single-read" &&
            eeb.detected["eeprom_changes"].asInt() == int64_t(checked.changes),
        "Single EEPROM import records checksum mismatch and single-read trust");
  Bytes eeProv(2048);
  for (size_t i = 0; i < eeProv.size(); ++i) eeProv[i] = uint8_t(i * 29u + 7u);
  auto id5110 = buildIdentity(m5110, "490154208210015", decode(cobba5110));
  provisionEeprom(eeProv, m5110, id5110, "12345");
  auto decoded = decodeEepromIdentity(m5110, eeProv);
  check(decoded.imei == "490154208210015" && decoded.originalImei == "490154208210015" &&
            decoded.seccode == "12345",
        "External EEPROM identity decodes IMEI, original IMEI and security code");
  auto eeProvPath = dir / "5110-provisioned.bin";
  saveNew(eeProvPath, eeProv);
  BoardImportOptions eoAuto;
  eoAuto.model = &m5110;
  eoAuto.eeprom = true;
  eoAuto.cobba = "00511044";
  auto eeAuto = importBoardAsset(store, eeProvPath, eoAuto);
  auto autoIds = store.identities("00511044");
  check(eeAuto.bound && eeAuto.identity == autoIds.front().id &&
            autoIds.front().imei == "490154208210015" &&
            autoIds.front().seccode == "12345" &&
            autoIds.front().source == "eeprom-image" &&
            autoIds.front().provenance["imei"].asString() == "eeprom-image",
        "Board import fills missing identity fields from the EEPROM image");

  // CLI paths and descriptors.
  std::vector<std::string> log;
  Observer obs{[&](const std::string& row) { log.push_back(row); }, {}, {}};
  run(parse({"store", "info", "--store", pathText(root)}), obs);
  check(!log.empty() && log.back().find("Boards 3") != std::string::npos,
        "CLI store info reports board counts");
  log.clear();
  run(parse({"board", "show", "00821042", "--store", pathText(root)}), obs);
  check(!log.empty() && log[0].find("Board 00821042") != std::string::npos,
        "CLI board show prints board profile");
  log.clear();
  run(parse({"board", "identity", "00821042", "--imei", "490154208210015",
             "--source", "mbus-service", "--store", pathText(root)}), obs);
  check(!log.empty() && log.back().find("mbus-service") != std::string::npos &&
            store.identities("00821042").back().source == "mbus-service",
        "CLI board identity records a service-read identity revision");
  log.clear();
  run(parse({"board", "list", "--store", pathText(root)}), obs);
  check(log.size() >= 3 &&
            std::any_of(log.begin(), log.end(), [](const std::string& row) {
              return row.find("00821042") != std::string::npos;
            }),
        "CLI board list prints boards and recovery records");
  log.clear();
  run(parse({"board", "import", "--store", pathText(root), "--model", "8210", "--cobba",
             "00821044", "--label", "cli-board", pathText(norPath)}), obs);
  check(!log.empty() && log[0].find("00821044") != std::string::npos &&
            store.boardExists("00821044"),
        "CLI board import creates a bound board");
  reject([&] { parse({"board", "import", "--store", pathText(root)}); },
         "Board import requires an input");
  reject([&] { parse({"store", "init", "extra"}); }, "Store takes no positional input");
  {
    auto svcResult = ServiceResult{};
    auto svcId = buildIdentity(modelOf("8210"), "490154208210015", decode("00160010"));
    svcResult.imei15 = svcId.imei15;
    svcResult.originalImei = svcId.imei15;
    svcResult.haveMsid = true;
    svcResult.msid = svcId.msid;
    svcResult.flashCrc = svcId.flashCrc;
    svcResult.cobba = svcId.cobba;
    svcResult.securityCode = "12345";
    svcResult.productSerial = "DEVICE123";
    svcResult.softwareVersion = "V 5.31";
    svcResult.productCode = "NSM-3";
    svcResult.asicVersion = "A1";
    svcResult.cobbaVersion = "00160010";
    svcResult.haveSimlock = true;
    svcResult.simlock = {"factory open 5", "factory open 5", "factory open 5",
                         "factory open 5"};
    auto owner = recordServiceIdentity(store, svcResult, modelOf("8210"), "mbus", "b7");
    auto board = store.board(owner);
    auto ids = store.identities(owner);
    check(owner == "00160010" && board["labels"].array().size() == 1 &&
              board["hardware"]["software_version"].asString() == "V 5.31" &&
              ids.size() == 1 && ids[0].source == "mbus-service" &&
              ids[0].imei == svcId.imei15 && ids[0].originalImei == svcId.imei15 &&
              ids[0].msid == encode(View(svcId.msid.data(), svcId.msid.size())) &&
              ids[0].flashCrc == encode(View(svcId.flashCrc.data(), svcId.flashCrc.size())) &&
              ids[0].seccode == "12345" && ids[0].serial == "DEVICE123" &&
              ids[0].provenance["msid"].asString() == "mbus-service" &&
              ids[0].simlock.find("factory open 5") != std::string::npos,
          "Service read records COBBA-keyed identity and service metadata");
    svcResult.requireHandset(owner);
    reject([&] { svcResult.requireHandset("00160011"); }, "Wrong live service handset");
    for (auto imei : {"", "000000000000000", "656565656565656", "490154208210016"}) {
      auto broken = svcResult;
      broken.imei15 = imei;
      broken.securityCode = "99999";
      broken.originalImei = "656565656565656";
      check(recordServiceIdentity(store, broken, modelOf("8210"), "mbus").empty() &&
                store.identities(owner).size() == 1 && store.boardIdentity(owner).seccode == "12345",
            "An invalid service identity cannot replace or add a revision");
    }
    auto partial = svcResult;
    partial.originalImei = "656565656565656";
    partial.productSerial = "X??";
    partial.securityCode = "00000";
    recordServiceIdentity(store, partial, modelOf("8210"), "fbus");
    auto sanitized = store.identities(owner).back();
    check(sanitized.imei == svcId.imei15 && sanitized.originalImei.empty() &&
              sanitized.serial.empty() && sanitized.seccode.empty(),
          "Invalid ancillary service fields do not contaminate valid identity records");
    ServiceResult noMsid;
    reject([&] { noMsid.requireHandset(owner); }, "Missing service COBBA cannot confirm the target");
    noMsid.cobba.fill(0xff);
    reject([&] { noMsid.requireHandset(owner); }, "Blank service COBBA cannot confirm the target");
    noMsid.cobba.fill(0);
    noMsid.imei15 = svcId.imei15;
    noMsid.originalImei = svcId.imei15;
    noMsid.securityCode = "12345";
    auto recOwner = recordServiceIdentity(store, noMsid, modelOf("8210"), "fbus");
    check(recOwner.starts_with("unbound-") &&
              store.recovery(recOwner)["status"].asString() == "awaiting-cobba",
          "Service read without COBBA creates an unbound recovery record");
    check(parse({"service", "--read", "--store", pathText(root), "--model", "8210",
                 "--port", "tty"}).storeRoot == root,
          "service --read accepts --store");
    reject([] { parse({"service", "--store", "store", "--model", "8210", "--port", "tty",
                       "--imei", "490154208210015"}); },
           "service --store requires --read");
  }

  // Library recipes, metadata detection and deduplication.
  LibraryImportOptions lo;
  lo.model = &m8210;
  lo.name = "bench-8210-fw";
  lo.tag = "tested";
  lo.notes = "synthetic fixture";
  auto lr = importLibraryAsset(store, norPath, lo);
  check(!lr.existing && lr.type == "firmware" && lr.format == "flat-nor" &&
            lr.detected["checksums_ok"].asBool(),
        "Library imports flat NOR with decoded checksum metadata");
  auto recipe = store.recipe(lr.id);
  check(recipe["name"].asString() == "bench-8210-fw" && recipe["model"].asString() == "8210" &&
            recipe["tags"].array().size() == 1 && recipe["files"].array().size() == 1,
        "Recipe stores model, name, tags and source file reference");
  auto beforeBlobs = store.storeSummary()["blobs"].asInt();
  auto lr2 = importLibraryAsset(store, norPath, lo);
  check(lr2.existing && lr2.id == lr.id && store.recipes().size() == 1,
        "Identical library import deduplicates to the existing recipe");
  lo.name = "bench-8210-fw-copy";
  auto lr3 = importLibraryAsset(store, norPath, lo);
  check(!lr3.existing && lr3.id != lr.id && store.recipes().size() == 2 &&
            store.storeSummary()["blobs"].asInt() == beforeBlobs,
        "A new recipe name reuses the source blob");
  auto knkPath = dir / "store.knk";
  saveNew(knkPath, makeKnk(0x200000, KnkKind::Full, payload));
  LibraryImportOptions ko;
  ko.name = "knk-fixture";
  auto kr = importLibraryAsset(store, knkPath, ko);
  check(kr.format == "knk" && kr.type == "firmware" &&
            kr.detected["knk_start"].asString() == "200000" &&
            kr.detected["payload_sha256"].asString() == hash(payload),
        "Library imports KNK with container metadata");
  auto eeGoodPath = dir / "5110-good.bin";
  saveNew(eeGoodPath, eeValid);
  LibraryImportOptions eelo;
  eelo.model = &m5110;
  eelo.kind = "eeprom";
  eelo.name = "5110-ee";
  auto erg = importLibraryAsset(store, eeGoodPath, eelo);
  check(erg.type == "eeprom" && erg.format == "external-eeprom" &&
            erg.detected["checksums_ok"].asBool(),
        "Library imports external EEPROM checksum metadata");
  log.clear();
  run(parse({"library", "list", "--model", "8210", "--store", pathText(root)}), obs);
  check(!log.empty() && log[0].find(lr.id) != std::string::npos,
        "CLI library list filters by model");
  log.clear();
  run(parse({"library", "show", lr.id, "--store", pathText(root)}), obs);
  check(!log.empty() && log[0].find(lr.id) != std::string::npos &&
            log[0].find("bench-8210-fw") != std::string::npos,
        "CLI library show displays recipe metadata");

  // Identify decoded identity fields from a provisioned flat image, then
  // compose a stored recipe with board identity replacement.
  auto baseImagePath = dir / "8210-base.fls";
  saveNew(baseImagePath, imageTestImage());
  auto boardImagePath = dir / "8210-board-id.fls";
  run(parse({"provision", "--model", "8210", "--base", pathText(baseImagePath),
             "--imei", "490154208210015", "--cobba", "00821042", "-o",
             pathText(boardImagePath)}), {});
  auto boardImage = readFile(boardImagePath);
  auto viewId = inspectRom6Identity(m8210, boardImage);
  check(viewId.imei == "490154208210015" && viewId.originalImei == "490154208210015" &&
            viewId.seccode == "12345",
        "In-flash ROM6 identity decode finds IMEI, original IMEI and security code");
  auto donorImagePath = dir / "8210-donor.fls";
  run(parse({"provision", "--model", "8210", "--base", pathText(baseImagePath),
             "--imei", "490154203310018", "--cobba", "00160010", "-o",
             pathText(donorImagePath)}), {});
  LibraryImportOptions donorRecipeOpt;
  donorRecipeOpt.model = &m8210;
  donorRecipeOpt.name = "donor-8210-recipe";
  auto donorRecipe = importLibraryAsset(store, donorImagePath, donorRecipeOpt);
  check(donorRecipe.detected["donor_imei"].asString() == "490154203310018" &&
            store.recipe(donorRecipe.id)["detected"]["donor_imei"].asString() ==
                "490154203310018",
        "Library recipe records donor identity metadata");
  auto composedPath = dir / "8210-composed.fls";
  auto composed = composeBoardRecipe(store, "00821042", donorRecipe.id, composedPath, {.fixChecksums = true});
  auto composedId = inspectRom6Identity(m8210, readFile(composedPath));
  check(composed.donorReplaced && composed.donorImei == "490154203310018" &&
            !composed.warnings.empty() && composedId.imei == "490154208210015" &&
            composedId.originalImei == "490154208210015" &&
            composedId.seccode == "12345" &&
            analyzeImage(m8210, readFile(composedPath)).ok() &&
            store.snapshots("00821042").back().kind == "composed-target",
        "Recipe composition replaces donor identity with board identity");
  log.clear();
  auto cliComposedPath = dir / "8210-cli-composed.fls";
  run(parse({"board", "compose", "00821042", "--recipe", donorRecipe.id, "--fix-checksums",
             "-o", pathText(cliComposedPath), "--store", pathText(root)}), obs);
  check(std::any_of(log.begin(), log.end(), [](const std::string& row) {
          return row.find("Composed") != std::string::npos;
        }) &&
            inspectRom6Identity(m8210, readFile(cliComposedPath)).imei == "490154208210015",
        "CLI board compose builds and records a target for the board identity");
  reject([] { parse({"board", "compose", "00821042"}); },
         "Board compose needs recipe and output");
  // NokiX kill_faid_check recipe composition keeps the bypass and uses DEADFA1D.
  {
    auto killed = imageTestImage();
    std::copy(KilledFaidFlashSeed.begin(), KilledFaidFlashSeed.end(),
              killed.begin() + ptrdiff_t(0x200300 - 0x200000));
    const size_t footer = 0x2cfffa - 0x200000;
    std::fill(killed.begin() + ptrdiff_t(footer + 2),
              killed.begin() + ptrdiff_t(footer + 6), uint8_t(0xFF));
    ImageRepairOptions repair;
    repair.checksums = true;
    auto fixed = repairImage(m8210, killed, repair);
    check(fixed.after.faidCheckKilled && fixed.after.ok(), "Killed donor fixture repaired");
    auto killedPath = dir / "8210-killed.fls";
    saveNew(killedPath, fixed.data);
    LibraryImportOptions ko;
    ko.model = &m8210;
    ko.name = "nokiX-killed";
    auto kr = importLibraryAsset(store, killedPath, ko);
    check(kr.detected["faid_check_killed"].asBool(),
          "Library import records NokiX kill_faid_check metadata");
    auto killedOut = dir / "8210-killed-composed.fls";
    auto kc = composeBoardRecipe(store, "00821042", kr.id, killedOut, {.fixChecksums = true});
    auto killedImage = readFile(killedOut);
    auto killedReport = analyzeImage(m8210, killedImage);
    auto deadId = buildIdentity(m8210, "490154208210015", decode("00821042"),
                                View(KilledFaidFlashSeed.data(), KilledFaidFlashSeed.size()));
    const size_t payload = 0x3e0000 - 0x200000 + 0x26;
    check(killedReport.faidCheckKilled && killedReport.ok() &&
              std::equal(deadId.faid.begin(), deadId.faid.end(),
                         killedImage.begin() + ptrdiff_t(payload + 0x14)) &&
              std::any_of(kc.warnings.begin(), kc.warnings.end(), [](const std::string& w) {
                return w.find("kill_faid_check") != std::string::npos;
              }),
          "NokiX recipe composition derives FAID/MSID from DEADFA1D");
  }
  // Recipe annotation and external EEPROM recipe seed coupling.
  {
    Json updates = Json::makeObject();
    Json layout = Json::makeObject();
    layout["settings"] = "0x3d0000";
    layout["ppm"] = "0x340000";
    Json patch = Json::makeObject();
    patch["kill_faid_check"] = true;
    Json validation = Json::makeObject();
    validation["emulator_booted"] = true;
    validation["registered"] = true;
    updates["layout"] = layout;
    updates["patch"] = patch;
    updates["validation"] = validation;
    auto annotated = annotateRecipe(store, kr.id, updates);
    check(annotated["revision"].asInt() == 1 &&
              annotated["layout"]["settings"].asString() == "0x3d0000" &&
              annotated["patch"]["kill_faid_check"].asBool() &&
              annotated["validation"]["registered"].asBool(),
          "Recipe annotation stores layout, patch and validation metadata");
    log.clear();
    run(parse({"library", "show", kr.id, "--store", pathText(root)}), obs);
    check(std::any_of(log.begin(), log.end(), [](const std::string& row) {
            return row.find("patch kill_faid_check=true") != std::string::npos;
          }) &&
              std::any_of(log.begin(), log.end(), [](const std::string& row) {
                return row.find("validation registered=true") != std::string::npos;
              }),
          "CLI library show prints annotation metadata");
    IdentityRecord bid;
    bid.imei = "490154208210015";
    bid.originalImei = "490154208210015";
    bid.seccode = "12345";
    bid.source = "user-asserted";
    store.addIdentity("00511042", bid);
    auto linked = linkRecipeToFlash(store, erg.id, kr.id);
    check(linked == erg.id &&
              store.recipe(erg.id)["paired_flash_recipe"].asString() == kr.id,
          "EEPROM recipe links to a paired flash recipe");
    auto eeComposePath = dir / "5110-linked-eeprom.bin";
    auto ecc = composeBoardRecipe(store, "00511042", erg.id, eeComposePath);
    auto expectedDead = buildIdentity(m5110, "490154208210015", decode("00511042"),
                                      View(KilledFaidFlashSeed.data(),
                                           KilledFaidFlashSeed.size()), std::nullopt, false);
    auto eeOut = readFile(eeComposePath, m5110.board.i2c.bytes());
    check(std::equal(expectedDead.faid.begin(), expectedDead.faid.end(),
                     eeOut.begin() + 0x14) &&
              checkEeprom(m5110, eeOut).changes == 0 &&
              std::any_of(ecc.warnings.begin(), ecc.warnings.end(), [](const std::string& w) {
                return w.find("Paired flash recipe") != std::string::npos;
              }),
          "External EEPROM composition uses the paired flash recipe seed automatically");
    // External EEPROM cross-flash warning for provision and restore.
    auto otherEe = eeValid;
    auto otherId = buildIdentity(m5110, "490154203310018", decode("00511044"));
    provisionEeprom(otherEe, m5110, otherId);
    auto otherEePath = dir / "5110-other-identity.bin";
    saveNew(otherEePath, otherEe);
    check(decodeEepromIdentity(m5110, otherEe).imei == "490154203310018",
          "Cross-flash EEPROM fixture carries donor IMEI");
    auto otherOut = dir / "5110-other-out.bin";
    reject([&] {
      run(parse({"eeprom", "provision", "--model", "5110", "--imei", "490154208210015",
                 "--cobba", "00511044", "--store", pathText(root), pathText(otherEePath),
                 "-o", pathText(otherOut)}), {});
    }, "EEPROM provision rejects another board identity by default");
    run(parse({"eeprom", "provision", "--model", "5110", "--imei", "490154208210015",
               "--cobba", "00511044", "--store", pathText(root), "--allow-identity-change",
               pathText(otherEePath), "-o", pathText(otherOut)}), {});
    check(decodeEepromIdentity(m5110, readFile(otherOut, 2048)).imei == "490154208210015",
          "EEPROM provision explicit override rewrites donor identity");
    auto restoreOut = dir / "ee-restore-cross-out";
    reject([&] {
      run(parse({"eeprom", "restore", "--model", "5110", "--port", "absent", "--store",
                 pathText(root), "--cobba", "00511044", "--output", pathText(restoreOut),
                 pathText(otherEePath)}), {});
    }, "EEPROM restore rejects another board identity by default");
    try {
      run(parse({"eeprom", "restore", "--model", "5110", "--port", "absent", "--store",
                 pathText(root), "--cobba", "00511044", "--allow-identity-change", "--output",
                 pathText(restoreOut), pathText(otherEePath)}), {});
      throw Error("EEPROM restore unexpectedly opened a missing port");
    } catch (const Error& e) {
      check(std::string(e.what()).find("another board identity") == std::string::npos &&
                std::string(e.what()).find("overwrite-eeprom") != std::string::npos,
            "EEPROM restore allow-identity-change passes the cross-flash gate");
    }
  }
  // Write history, pre-write rollback snapshot and readback recording.
  {
    auto writeReadback = dir / "recorded-readback.fls";
    saveNew(writeReadback, boardImage);
    auto beforeSnaps = store.snapshots("00821042").size();
    auto prewriteId = recordPrewriteSnapshot(store, "00821042", m8210, boardImage,
                                             "verified-pair", pathText(boardImagePath),
                                             "test rollback baseline");
    auto prewriteSnap = store.snapshots("00821042").back();
    WriteRecord write;
    write.mode = "recovery";
    write.targetPath = pathText(boardImagePath);
    write.targetSha = hash(boardImage);
    write.readback = writeReadback;
    write.journal = "journal.log";
    write.verification = WriteVerification::Full;
    write.recipe = "donor-recipe";
    write.identityRevision = "rev-test";
    write.allowIdentityChange = true;
    write.warnings = {"test warning"};
    write.prewriteSnapshot = prewriteId;
    write.backupPath = pathText(dir / "rollback-backup.fls");
    write.backupDigest = "aabbccdd";
    write.chip = &chipOf("008988C2");
    auto verifiedId = recordWriteResult(store, "00821042", m8210, write);
    auto snaps = store.snapshots("00821042");
    auto profile = store.board("00821042");
    check(prewriteSnap.kind == "pre-write" && prewriteSnap.trust == "verified-pair" &&
              prewriteSnap.digest == hash(boardImage) &&
              snaps.size() == beforeSnaps + 2 && snaps.back().kind == "write-readback" &&
              snaps.back().trust == "verified-readback" &&
              verifiedId == snaps.back().id &&
              profile["last_write"]["readback_snapshot"].asString() == verifiedId &&
              profile["last_write"]["mode"].asString() == "recovery" &&
              profile["last_write"]["recipe"].asString() == "donor-recipe" &&
              profile["last_write"]["prewrite_snapshot"].asString() == prewriteId &&
              profile["last_write"]["backup_sha256"].asString() == "aabbccdd" &&
              profile["last_write"]["allow_identity_change"].asBool(),
          "Write result links pre-write rollback snapshot, backup digest and readback metadata");
    check(verifiedWriteFlashCrc(store, "00821042") == "11223344",
          "Post-boot comparison uses the last fully verified firmware's PPM seed");
    {
      auto custom = write;
      custom.programEnd = m8210.settings - 0x2000;
      custom.readback = dir / "custom-boundary.fls";
      Bytes moved(m8210.size(), 0xff);
      writeWord(moved, m8210.settings - Base - 4, 0xAABBCCDD);
      writeWord(moved, custom.programEnd - Base - 4, 0x1234FF56);
      saveNew(custom.readback, moved);
      custom.targetSha = hash(moved);
      recordWriteResult(store, "00821042", m8210, custom);
      check(verifiedWriteFlashCrc(store, "00821042") == "1234ff56" &&
                readImageFlashSeed(m8210, boardImage, custom.programEnd) ==
                    readImageFlashSeed(m8210, boardImage),
            "Custom fallback boundary is recorded without overriding a detected PPM footer");
    }
    write.verification = WriteVerification::WrittenSectors;
    write.targetSha = hash(Bytes(m8210.size(), 0xff));
    recordWriteResult(store, "00821042", m8210, write);
    const auto partial = store.snapshots("00821042").back();
    check(partial.trust == "single-read" && partial.audit == "written-sectors" &&
              partial.digest == hash(boardImage) && !snapshotUsableAsBase(partial) &&
              verifiedWriteFlashCrc(store, "00821042").empty() &&
              !store.board("00821042")["last_write"]["verify_full"].asBool() &&
              store.board("00821042")["last_write"]["verification"].asString() == "written-sectors",
          "Sector-only verification cannot promote an unverified readback to a Base");
    write.verification = WriteVerification::Full;
    reject([&] { recordWriteResult(store, "00821042", m8210, write); },
           "Do not trust a file that changed after full readback");
    auto post = parse({"board", "postcheck", "00821042", "--port", "COM1", "--model", "8210",
                       "--store", pathText(root)});
    check(post.command == "board" && post.boardAction == "postcheck" &&
              post.request.port == "COM1" && post.request.model == &m8210,
          "CLI board postcheck parses board, port and model");
  }
  // Cross-flash identity mismatch warning and explicit override.
  auto crossLog = [&](bool allow) {
    log.clear();
    std::vector<std::string> args{"simulate", "--model", "8210", "--base",
                                  pathText(boardImagePath), "--scope", "full", "--custom",
                                  "--fix-checksums", "--store", pathText(root), "--cobba",
                                  "00821042"};
    if (allow) args.push_back("--allow-identity-change");
    args.push_back(pathText(donorImagePath));
    return args;
  };
  reject([&] { run(parse(crossLog(false)), {}); },
         "Full cross-flash with another board identity is refused by default");
  log.clear();
  run(parse(crossLog(true)), obs);
  check(std::any_of(log.begin(), log.end(), [](const std::string& row) {
          return row.find("Identity mismatch") != std::string::npos;
        }) &&
            std::any_of(log.begin(), log.end(), [](const std::string& row) {
              return row.find("--allow-identity-change") != std::string::npos;
            }),
        "Cross-flash identity override prints a visible warning");
  log.clear();
  auto sameLog = parse({"simulate", "--model", "8210", "--base", pathText(composedPath),
                        "--scope", "full", "--custom", "--store", pathText(root), "--cobba",
                        "00821042", pathText(composedPath)});
  run(sameLog, obs);
  check(std::none_of(log.begin(), log.end(), [](const std::string& row) {
          return row.find("Identity mismatch") != std::string::npos;
        }),
        "Matching board identity does not raise a cross-flash warning");
  {
    auto recovery = parse({"write", "--model", "8210", "--recovery", "--scope", "full",
                           "--overwrite-eeprom", "--confirm", hash(composedId.imei.empty()
                                                                       ? boardImage
                                                                       : boardImage),
                           "--output", pathText(dir / "recovery-write-out.fls"),
                           pathText(boardImagePath)});
    check(recovery.recovery && recovery.fast && recovery.verify,
          "Recovery write implies fast mode and full verification");
    reject([] {
      parse({"write", "--model", "8210", "--recovery", "--no-verify", "--confirm", "00",
             "--output", "out", "img.fls"});
    }, "Recovery write rejects --no-verify");
    reject([] {
      parse({"plan", "--model", "8210", "--recovery", "--base", "base.fls", "img.fls"});
    }, "Recovery write flag is rejected on plan");
    log.clear();
    Observer recObs{[&](const std::string& row) { log.push_back(row); }, {}, {}};
    auto r = fastReview(parse({"write", "--model", "8210", "--recovery", "--scope", "full",
                               "--overwrite-eeprom", "--custom", "--confirm",
                               hash(boardImage), "--output",
                               pathText(dir / "recovery-journal.fls"),
                               pathText(boardImagePath)}),
                        recObs);
    check(r.touchesSettings && std::any_of(log.begin(), log.end(), [](const std::string& row) {
            return row.find("Recovery write: no verified baseline") != std::string::npos;
          }),
          "Recovery fast review prints the no-baseline warning");
  }

  // Minimal ZIP container used by portable profile bundles.
  {
    auto zip = makeZip({{"a.txt", bytes("hello")}, {"dir/b.bin", payload}});
    auto entries = readZip(zip);
    check(entries.size() == 2 && entries[0].name == "a.txt" &&
              entries[0].data == bytes("hello") && entries[1].name == "dir/b.bin" &&
              entries[1].data == payload,
          "Stored ZIP writer/reader round-trip");
    auto bad = zip;
    auto it = std::search(bad.begin(), bad.end(), payload.begin(), payload.end());
    check(it != bad.end(), "ZIP payload present");
    it[0] ^= 0x5A;
    reject([&] { (void)readZip(bad); }, "ZIP rejects CRC-corrupted data");
    reject([] { (void)makeZip({{"../escape", bytes("x")}}); }, "ZIP rejects unsafe names");
    reject([] { (void)makeZip({{"same", bytes("a")}, {"same", bytes("b")}}); },
           "ZIP rejects duplicate names");
  }

  // Portable profile bundle export/import and conflict-safe merge.
  auto bundle = dir / "8210.dct3profile";
  log.clear();
  run(parse({"board", "export", "00821042", "-o", pathText(bundle), "--store", pathText(root)}),
      obs);
  check(!log.empty() && log[0].find("Exported profile 00821042") != std::string::npos &&
            fs::is_regular_file(bundle),
        "CLI board export writes a profile bundle");
  auto zipEntries = readZip(readFile(bundle));
  check(std::any_of(zipEntries.begin(), zipEntries.end(), [](const ZipEntry& e) {
          return e.name == "manifest.json";
        }) &&
            std::any_of(zipEntries.begin(), zipEntries.end(), [](const ZipEntry& e) {
              return e.name == "boards/00821042/profile.json";
            }),
        "Profile bundle contains manifest and board metadata");
  auto root2 = dir / "store2";
  Store store2(root2);
  store2.init();
  auto sourceSnaps = store.snapshots("00821042").size();
  auto sourceIds = store.identities("00821042").size();
  log.clear();
  run(parse({"board", "import-bundle", pathText(bundle), "--store", pathText(root2)}), obs);
  check(!log.empty() && log[0].find("Imported board 00821042") != std::string::npos &&
            store2.boardExists("00821042") &&
            store2.snapshots("00821042").size() == sourceSnaps &&
            store2.identities("00821042").size() == sourceIds,
        "Profile bundle imports board, snapshots and identity revisions");
  bool blobsOk = true;
  for (const auto& snap : store2.snapshots("00821042"))
    for (const auto& f : snap.files) blobsOk &= store2.hasBlob(f.sha256);
  check(blobsOk, "Imported profile snapshot blobs are present and hashed");
  auto again = importProfileBundle(store2, bundle);
  check(again.merged && again.snapshots == 0 && again.identities == 0 && again.blobs == 0 &&
            store2.snapshots("00821042").size() == sourceSnaps,
        "Re-importing a profile bundle is idempotent");
  run(parse({"board", "identity", "00821042", "--imei", "490154208210015",
             "--source", "fbus-service", "--store", pathText(root)}), obs);
  auto bundle2 = dir / "8210-merged.dct3profile";
  exportProfileBundle(store, "00821042", bundle2);
  auto merged = importProfileBundle(store2, bundle2);
  check(merged.merged && merged.identities == 1 && merged.snapshots == 0 &&
            store2.identities("00821042").size() == sourceIds + 1,
        "Profile import merges new identity revisions without duplicating snapshots");
  auto entriesForTamper = readZip(readFile(bundle));
  bool tampered = false;
  for (auto& e : entriesForTamper) {
    if (e.name.starts_with("blobs/sha256/")) {
      e.data[0] ^= 1;
      tampered = true;
      break;
    }
  }
  check(tampered, "Bundle has a blob to tamper with");
  auto badBundle = dir / "tampered.dct3profile";
  saveNew(badBundle, makeZip(entriesForTamper));
  reject([&] { (void)importProfileBundle(store2, badBundle); },
         "Profile bundle rejects a corrupted blob");
  check(store2.recipe(donorRecipe.id)["id"].asString() == donorRecipe.id &&
            store2.hasBlob(store.recipe(donorRecipe.id)["files"].array().front()["sha256"].asString()),
        "Board bundle includes referenced recipe metadata and source blob");
  auto redactedBundle = dir / "8210-redacted.dct3profile";
  exportProfileBundle(store, "00821042", redactedBundle, true);
  auto redactedEntries = readZip(readFile(redactedBundle));
  bool redactedHasBlob = false, redactedHasImei = false, redactedFlag = false;
  for (const auto& e : redactedEntries) {
    if (e.name.starts_with("blobs/sha256/")) redactedHasBlob = true;
    if (e.name == "manifest.json") {
      auto m = parseJson(std::string(e.data.begin(), e.data.end()));
      redactedFlag = m["redacted"].asBool() && m["blobs"].array().empty();
    }
    if (e.name.starts_with("boards/00821042/identity/")) {
      std::string text(e.data.begin(), e.data.end());
      redactedHasImei = text.find("490154208210015") != std::string::npos;
    }
  }
  check(redactedFlag && !redactedHasBlob && !redactedHasImei,
        "Redacted diagnostic bundle omits blobs and sensitive identity values");
  reject([&] { (void)importProfileBundle(store2, redactedBundle); },
         "Redacted diagnostic bundle cannot be imported as a profile");
  auto recoveryBundle = dir / "ee-unbound.dct3profile";
  exportProfileBundle(store, eeu.recovery, recoveryBundle);
  auto recoveryImport = importProfileBundle(store2, recoveryBundle);
  check(recoveryImport.recovery && !recoveryImport.merged &&
            store2.recovery(eeu.recovery)["status"].asString() == "awaiting-cobba" &&
            fs::is_directory(store2.root / "recovery" / eeu.recovery / "snapshots"),
        "Recovery records export and import as unbound recovery records");

  // Bundle tree walker: classify profiles, FIASCO releases, flat NOR,
  // external EEPROMs/pairs, in-flash NVRAM and Wintesla service files.
  {
    auto tree = dir / "component-tree";
    auto fiData = testImage();
    auto mcuPack = record(Base, View(fiData).first(4096));
    auto ppmPack = record(0x34d358, View(fiData).subspan(0x14d358, 128));
    auto fiB = fiData;
    fiB[0x14d358 + 40] = 'B';
    auto ppmPackB = record(0x34d358, View(fiB).subspan(0x14d358, 128));
    Bytes combinedFiasco = ppmPack;
    append(combinedFiasco, ppmPackB);
    append(combinedFiasco, mcuPack);
    fs::create_directories(tree / "profiles");
    fs::create_directories(tree / "8210" / "firmware");
    fs::create_directories(tree / "8210" / "firmware" / "split");
    fs::create_directories(tree / "8210" / "nvram");
    fs::create_directories(tree / "5110");
    fs::create_directories(tree / "5110" / "backup");
    fs::create_directories(tree / "wintesla");
    saveNew(tree / "profiles" / "8210.dct3profile", readFile(bundle));
    saveNew(tree / "8210" / "firmware" / "8210-release.fiasco", combinedFiasco);
    saveNew(tree / "8210" / "firmware" / "split" / "mcu.fiasco", mcuPack);
    saveNew(tree / "8210" / "firmware" / "split" / "ppm.fiasco", ppmPack);
    saveNew(tree / "8210" / "firmware" / "8210-full.fls", imageTestImage());
    saveNew(tree / "8210" / "nvram" / "8210-virgin-nvram.bin", Bytes(0x10000, 0xFF));
    saveNew(tree / "5110" / "5110-eeprom.bin", eeValid);
    saveNew(tree / "5110" / "backup" / "A.bin", eeValid);
    saveNew(tree / "5110" / "backup" / "B.bin", eeValid);
    saveText(tree / "5110" / "backup" / "pair.txt",
             "DCT3-I2C/1 5110 2048 " + hash(eeValid) + " " + handsetDigest + "\n");
    saveNew(tree / "wintesla" / "service-note.tia", bytes("wintesla component payload"));
    saveText(tree / "README.txt", "not a firmware component\n");
    auto treeStoreRoot = dir / "tree-store";
    Store treeStore(treeStoreRoot);
    treeStore.init();
    auto result = importBundleTree(treeStore, tree);
    auto hasComp = [&](const std::string& cls, const std::string& type,
                       const std::string& format) {
      return std::any_of(result.components.begin(), result.components.end(),
                         [&](const BundleTreeComponent& c) {
                           return c.classification == cls && c.type == type &&
                                  (format.empty() || c.format == format) &&
                                  c.status != "skipped";
                         });
    };
    check(hasComp("profile-bundle", "profile", "dct3profile") &&
              treeStore.boardExists("00821042") &&
              hasComp("fiasco", "firmware", "fiasco") &&
              hasComp("fiasco-folder", "firmware", "fiasco-folder") &&
              hasComp("firmware", "firmware", "flat-nor") &&
              hasComp("eeprom", "eeprom", "external-eeprom") &&
              hasComp("eeprom-pair", "eeprom", "external-eeprom-pair") &&
              hasComp("nvram", "eeprom", "in-flash-nvram") &&
              hasComp("wintesla", "firmware", "flat") &&
              std::any_of(result.components.begin(), result.components.end(),
                          [](const BundleTreeComponent& c) {
                            return c.path == "README.txt" && c.classification == "ignored" &&
                                   c.status == "skipped";
                          }) &&
              result.skipped == 1 && result.profiles == 1 && result.imported >= 7,
          "Bundle tree walks folders and classifies profiles, FIASCO, EEPROM, NVRAM and Wintesla");
    check(std::any_of(treeStore.recipes().begin(), treeStore.recipes().end(),
                      [](const Json& r) {
                        return r["type"].stringOr() == "eeprom" &&
                               r["format"].stringOr() == "in-flash-nvram" &&
                               r["model"].stringOr() == "8210";
                      }) &&
              std::any_of(treeStore.recipes().begin(), treeStore.recipes().end(),
                          [](const Json& r) {
                            return r["type"].stringOr() == "eeprom" &&
                                   r["format"].stringOr() == "external-eeprom-pair";
                          }) &&
              std::any_of(treeStore.recipes().begin(), treeStore.recipes().end(),
                          [](const Json& r) {
                            return r["format"].stringOr() == "fiasco-folder";
                          }),
          "Bundle tree puts classified components into the firmware/EEPROM library");
    auto treeStoreRoot2 = dir / "tree-store-cli";
    Store treeStore2(treeStoreRoot2);
    treeStore2.init();
    log.clear();
    run(parse({"board", "import-bundle", pathText(tree), "--store", pathText(treeStoreRoot2)}),
        obs);
    check(std::any_of(log.begin(), log.end(), [](const std::string& l) {
            return l.find("in-flash-nvram") != std::string::npos;
          }) &&
              std::any_of(log.begin(), log.end(), [](const std::string& l) {
                return l.find("fiasco-folder") != std::string::npos;
              }) &&
              std::any_of(log.begin(), log.end(), [](const std::string& l) {
                return l.find("component") != std::string::npos &&
                       l.find("imported") != std::string::npos;
              }),
          "CLI board import-bundle walks a component folder into the library");
    // FIASCO composition: actual version/pack selection, MCU/PPM/both scopes,
    // and optional library EEPROM/NVRAM included with MCU + PPM.
    {
      auto fiascoId = std::string(), folderId = std::string();
      for (const auto& c : result.components) {
        if (c.classification == "fiasco" && c.format == "fiasco") fiascoId = c.id;
        if (c.classification == "fiasco-folder" && c.format == "fiasco-folder")
          folderId = c.id;
      }
      require(!fiascoId.empty(), "Combined FIASCO recipe missing");
      auto programOut = dir / "fiasco-program.fls";
      auto comp = composeBoardRecipe(treeStore, "00821042", fiascoId, programOut,
          {.fixChecksums = true, .fiascoScope = "program", .fiascoPack = "B",
           .fiascoVersion = "5.31", .eepromChoice = "none"});
      auto programData = readFile(programOut, m8210.size());
      auto info = inspect(programData);
      bool packB = false, mcuTag = false;
      for (const auto& tag : info.tags) {
        if (tag.ppm && tag.pack == "B") packB = true;
        if (!tag.ppm && tag.version.find("5.31") != std::string::npos) mcuTag = true;
      }
      auto programSnaps = treeStore.snapshots("00821042");
      check(comp.writeScope == "program" && mcuTag && packB &&
                !programSnaps.empty() && programSnaps.back().writeScope == "program" &&
                programSnaps.back().audit == "not-run" &&
                std::any_of(comp.warnings.begin(), comp.warnings.end(),
                            [](const std::string& w) {
                              return w.find("FIASCO MCU v5.31") != std::string::npos;
                            }) &&
                std::any_of(comp.warnings.begin(), comp.warnings.end(),
                            [](const std::string& w) {
                              return w.find("pack B") != std::string::npos;
                            }),
            "FIASCO composition selects actual MCU version and PPM pack for MCU + PPM");
      reject([&] {
        (void)composeBoardRecipe(treeStore, "00821042", fiascoId,
                                 dir / "fiasco-ambiguous.fls",
          {.fixChecksums = true, .fiascoScope = "program", .fiascoPack = "",
           .fiascoVersion = "5.31", .eepromChoice = "none"});
      }, "FIASCO composition requires a PPM pack when multiple packages exist");
      auto mcuOut = dir / "fiasco-mcu.fls";
      auto mcuComp = composeBoardRecipe(treeStore, "00821042", fiascoId, mcuOut,
          {.fixChecksums = true, .fiascoScope = "mcu", .fiascoPack = "",
           .fiascoVersion = "5.31", .eepromChoice = "none"});
      auto mcuInfo = inspect(readFile(mcuOut, m8210.size()));
      bool mcuOnly = !mcuInfo.tags.empty();
      for (const auto& tag : mcuInfo.tags) mcuOnly &= !tag.ppm;
      check(mcuComp.writeScope == "mcu" && mcuOnly,
            "FIASCO composition supports MCU-only output");
      auto ppmOut = dir / "fiasco-ppm.fls";
      auto ppmComp = composeBoardRecipe(treeStore, "00821042", fiascoId, ppmOut,
          {.fixChecksums = true, .fiascoScope = "ppm", .fiascoPack = "A",
           .fiascoVersion = "5.31", .eepromChoice = "none"});
      auto ppmInfo = inspect(readFile(ppmOut, m8210.size()));
      bool ppmOnly = !ppmInfo.tags.empty();
      for (const auto& tag : ppmInfo.tags) ppmOnly &= tag.ppm && tag.pack == "A";
      check(ppmComp.writeScope == "ppm" && ppmOnly,
            "FIASCO composition supports PPM-only output by pack id");

      // Coherent full FIASCO from the saved program area plus optional library NVRAM.
      auto cleanBase = imageTestImage();
      auto baseIdentity = buildIdentity(m8210, "490154208210015", decode("00821042"));
      provisionRom6Image(cleanBase, m8210, baseIdentity, "12345", "TEST00001");
      ImageRepairOptions baseRepair;
      baseRepair.checksums = true;
      baseRepair.imeiMirror = true;
      baseRepair.securityCode = true;
      cleanBase = repairImage(m8210, cleanBase, baseRepair).data;
      const uint32_t ppmAddr = 0x240000;
      Bytes mcuData(cleanBase.begin(), cleanBase.begin() + (ppmAddr - Base));
      copyAt(mcuData, 0x100, "V 5.31\n28-06-01\nNSM-3\n");
      Bytes ppmData(cleanBase.begin() + (ppmAddr - Base),
                    cleanBase.begin() + (m8210.settings - Base));
      copyAt(ppmData, 4, "V 05.31\n28-06-01\nNSM-3\n");
      ppmData[40] = 'A';
      auto fullRec = record(Base, View(mcuData));
      auto ppmRec = record(ppmAddr, View(ppmData));
      auto fullDir = dir / "full-fiasco-release";
      fs::create_directories(fullDir);
      saveNew(fullDir / "NSM-3__mcu__v5.31__test.fiasco", fullRec);
      saveNew(fullDir / "NSM-3__ppm__v5.31__packA.fiasco", ppmRec);
      LibraryImportOptions fo;
      fo.model = &m8210;
      fo.name = "8210/NSM-3/v5.31-full";
      auto fullRecipe = importLibraryAsset(treeStore, fullDir, fo);
      auto nvPath = dir / "8210/nvram/8210-settings.bin";
      fs::create_directories(nvPath.parent_path());
      Bytes nvData(cleanBase.begin() + (m8210.settings - Base), cleanBase.end());
      saveNew(nvPath, nvData);
      LibraryImportOptions no;
      no.model = &m8210;
      no.kind = "eeprom";
      no.name = "8210/nvram/8210-settings.bin";
      auto nvRecipe = importLibraryAsset(treeStore, nvPath, no);
      require(nvRecipe.format == "in-flash-nvram", "NVRAM fixture recipe format");
      auto fullOut = dir / "fiasco-full-eeprom.fls";
      auto fullComp = composeBoardRecipe(treeStore, "00821042", fullRecipe.id, fullOut,
          {.fixChecksums = true, .fiascoScope = "program", .fiascoPack = "A",
           .fiascoVersion = "5.31", .eepromChoice = nvRecipe.id});
      auto composedFull = readFile(fullOut, m8210.size());
      auto latestId = treeStore.identities("00821042").back().imei;
      auto fullSnaps = treeStore.snapshots("00821042");
      check(fullComp.writeScope == "full" && !fullSnaps.empty() &&
                fullSnaps.back().writeScope == "full" && fullSnaps.back().audit == "checksums-ok" &&
                analyzeImage(m8210, composedFull).ok() &&
                inspectRom6Identity(m8210, composedFull).imei == latestId &&
                std::any_of(fullComp.warnings.begin(), fullComp.warnings.end(),
                            [](const std::string& w) {
                              return w.find("Library EEPROM") != std::string::npos;
                            }),
            "FIASCO MCU + PPM composition can include a library EEPROM/NVRAM recipe");

    // Board-first Base: a stored verified backup snapshot can be used directly
    // as the base reference; single-read snapshots cannot satisfy safe write.
    {
      SnapshotRecord verified;
      verified.kind = "nor-pair";
      verified.trust = "verified-pair";
      verified.model = "8210";
      verified.chip = hex(chipOf("008988C2").id, 8);
      verified.asic = "A1";
      verified.audit = "verified";
      verified.digest = hash(cleanBase);
      auto verifiedId = treeStore.addBoardSnapshot(
          "00821042", verified, {{"A", "A.fls", cleanBase}, {"B", "B.fls", cleanBase}});
      auto ref = boardSnapshotReference("00821042", verifiedId);
      Options o;
      o.request.model = &m8210;
      o.storeRoot = treeStoreRoot;
      o.source = fromText(ref);
      o.target.scope = Scope::Program;
      o.files = {fullOut};
      std::vector<std::string> baseLog;
      Observer obs{[&](const std::string& line) { baseLog.push_back(line); }, {}, {}};
      auto r = review(o, obs, false);
      check(r.verified && r.source.chip && r.source.chip->id == chipOf("008988C2").id &&
                r.source.model == &m8210 &&
                std::any_of(baseLog.begin(), baseLog.end(), [](const std::string& l) {
                  return l.find("Verified pair") != std::string::npos;
                }),
            "Board snapshot reference supplies a verified Base pair to review");

      SnapshotRecord single;
      single.kind = "nor-read";
      single.trust = "single-read";
      single.model = "8210";
      single.chip = hex(chipOf("008988C2").id, 8);
      single.audit = "not-run";
      single.digest = hash(composedFull);
      auto singleId = treeStore.addBoardSnapshot(
          "00821042", single, {{"source", "single.fls", composedFull}});
      SnapshotRecord readback;
      readback.kind = "write-readback";
      readback.trust = "verified-readback";
      readback.model = "8210";
      readback.chip = hex(chipOf("008988C2").id, 8);
      readback.asic = "A1";
      readback.audit = "verified";
      readback.digest = hash(composedFull);
      auto readbackId = treeStore.addBoardSnapshot(
          "00821042", readback, {{"readback", "readback.fls", composedFull}});
      Options fromReadback = o;
      fromReadback.source = fromText(boardSnapshotReference("00821042", readbackId));
      auto rr = review(fromReadback, obs, false);
      check(rr.verified && rr.source.chip &&
                rr.source.chip->id == chipOf("008988C2").id,
            "Verified write readback snapshot works as a Base reference");
      Options bad = o;
      bad.source = fromText(boardSnapshotReference("00821042", singleId));
      bad.command = "write";
      reject([&] { (void)review(bad, obs, true); },
             "not a verified two-read backup");
      Options boardDir = o;
      boardDir.source = treeStoreRoot / "boards" / "00821042";
      boardDir.command = "write";
      reject([&] { (void)review(boardDir, obs, true); }, "missing pair.txt");

      LibraryImportOptions backupLib;
      backupLib.model = &m8210;
      backupLib.kind = "backup";
      backupLib.name = "8210/NSM-3/verified-backup.fls";
      auto backupRecipe = importLibraryAsset(treeStore, fullOut, backupLib);
      check(backupRecipe.type == "backup" &&
                treeStore.recipe(backupRecipe.id)["type"].stringOr() == "backup" &&
                std::any_of(treeStore.recipes().begin(), treeStore.recipes().end(),
                            [&](const Json& recipe) {
                              return recipe["id"].stringOr() == backupRecipe.id &&
                                     recipe["type"].stringOr() == "backup";
                            }),
            "Backup library recipes are stored and listed separately");
    }
    }

    // Progress callback advances for each component, and directory model hints
    // beat a stale UI-selected model hint.
    auto hintTree = dir / "hint-tree";
    fs::create_directories(hintTree / "3610" / "NAM-1" / "nvram");
    saveNew(hintTree / "3610" / "NAM-1" / "nvram" /
                "3610 NAM-1 EEPROM base (borrowed 2100 NAM-2).bin",
            Bytes(0x10000, 0xFF));
    auto hintRoot = dir / "hint-store";
    Store hintStore(hintRoot);
    hintStore.init();
    std::vector<std::pair<uint32_t, uint32_t>> progressEvents;
    auto hintResult = importBundleTree(
        hintStore, hintTree, &m8210,
        [&](std::string_view, uint32_t done, uint32_t total) {
          progressEvents.emplace_back(done, total);
        });
    check(!progressEvents.empty() && progressEvents.back().first == progressEvents.back().second &&
              hintResult.components.size() == 1 &&
              hintResult.components[0].classification == "nvram" &&
              hintResult.components[0].model == "3610",
          "Bundle tree reports progress and prefers folder model hints over UI hint");

    auto fwTree = dir / "fw-content-tree";
    fs::create_directories(fwTree);
    auto img3310 = testImage();
    copyAt(img3310, 0x100, "V 5.31\n28-06-01\nNHM-5\n");
    copyAt(img3310, 0x14d35c, "V 05.31\n28-06-01\nNHM-5\n");
    saveNew(fwTree / "unlabelled-release.fls", img3310);
    auto fwRoot = dir / "fw-content-store";
    Store fwStore(fwRoot);
    fwStore.init();
    auto fwResult = importBundleTree(fwStore, fwTree, &m8210);
    check(fwResult.components.size() == 1 &&
              fwResult.components[0].classification == "firmware" &&
              fwResult.components[0].model == "3310",
          "Bundle tree identifies 3310 firmware from its own tags instead of selected profile");
    LibraryImportOptions wrong;
    wrong.model = &m8210;
    wrong.name = "3310/NHM-5/v5.59/3310-firmware.fls";
    wrong.tag = "bundle-tree";
    auto wrongRecipe = importLibraryAsset(fwStore, fwTree / "unlabelled-release.fls", wrong);
    check(wrongRecipe.model == "8210", "Fixture recipe starts with the old selected-model value");
    check(repairLibraryModels(fwStore) >= 1 && fwStore.recipe(wrongRecipe.id)["model"].asString() ==
              "3310",
          "Library model repair reclassifies stored recipes from path/content");
  }
}

}  // namespace
int main() {
  try {
    fs::path dir = fs::path("build/native") /
                   ("test-" + now() + "-" +
                    std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    require(fs::create_directories(dir), "Cannot create test directory");
    basics();
    surveyTables(dir / "survey");
    externalEeprom(dir / "serial");
    images(dir);
    geometry();
    virtualOrder();
    fastWrite();
    compressedTransfers();
    guestReplies();
    sessions(dir);
    gui();
    provisioning(dir);
    imageTests(dir);
    knkTests(dir);
    storeTests(dir);
    viewerTests(dir);
    serviceProvisioning();
    fs::remove_all(dir);
    std::cout << tests << " native checks passed\n";
  } catch (const std::exception& e) {
    std::cerr << e.what() << "\n";
    return 1;
  }
}
