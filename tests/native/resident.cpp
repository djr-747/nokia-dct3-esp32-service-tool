// Exercise the actual big-endian service from its entry vector. Model only
// the peripheral register interfaces. No special-case host RAM patches.
#include "core.hpp"
#include "../../firmware/handset/xfer_codec.h"
#include "../../firmware/handset/nor_status.h"
#include "../../firmware/handset/board_option.h"
#include <algorithm>
#include <iostream>
#include <unicorn/unicorn.h>
#include <family_images.h>
#include <station_images.h>
using namespace dct3;
namespace {
#include "nor_probe.hpp"
RamImage writerImage(const Model& m, uint32_t id, uint8_t (&buf)[PackedWriter::Limit]) {
  const auto packed = residentWriterFor(m, id);
  const auto result = packed.unpack(writerDictionary, buf);
  require(result.data && crc(View(result.data, result.size)) == packed.checksum,
          "Resident image reconstruction failed");
  return result;
}
constexpr unsigned PUP = 0x20019, hello = 0x52533031, readOp = 0x52454144,
                   stopOp = 0x53544f50, powerOp = 0x504f5745;
void uc(uc_err e) { require(e == UC_ERR_OK, uc_strerror(e)); }
#include "bt2_bus.hpp"
struct Step {
  Bytes input;
  size_t length;
  Bytes output;
};
struct Wire {
  unsigned device = 0, mode = 0xff, probes = 0, jedecStep = 0;
  uint32_t chipId = 0;
  Bytes array, commands, pixels, ccont, kicks;
  std::vector<Step> steps{{{}, 16, {}}};
  unsigned rx = 0, index = 0, bits = 0, byte = 0, busy = 0;
  unsigned reset = 0, led = 0, lightMask = 0, lightRegister = 0;
  uint8_t cfg = 0, expectedCfg = 0;
  bool high = true, invalid = false, legacy = false, split = false, api = false;
  bool headless = false, topBootWrite = false, vpp = false, ctrl2Selected = false;
  bool stopPowerOff = false, poweredOff = false;
  unsigned pending = 0, commandAddress = 0, eraseCount = 0, wordCount = 0;
  unsigned errorStatus = 0, switches = 0;
  uint32_t command(uint32_t op, uint32_t arg, uint32_t lcd, size_t expected, View data = {}) {
    Bytes input;
    for (auto word : {hello, unsigned(steps.size()), op, arg, lcd}) add32(input, word);
    uint32_t check = crc(input);
    add32(input, check);
    append(input, data);
    steps.push_back({std::move(input), expected, {}});
    return check;
  }
};
// Independent x16 bus for B3 and Sharp top-boot tests. Readback uses
// its own backing store, never Unicorn's last command word. A C3 query,
// unlock command or mutation without the board supply asserted is a test failure.
void topBootBus(uc_engine* arm, uc_mem_type type, unsigned a, int n, unsigned value, Wire& b) {
  const unsigned pos = a - Base;
  if (n != 2 || (a & 1) || pos + 2 > b.array.size()) {
    b.invalid = true;
    return;
  }
  if (type == UC_MEM_READ) {
    uint16_t v = 0;
    if (b.pending) b.invalid = true;
    if (b.mode == 0xff)
      v = uint16_t((b.array[pos] << 8) | b.array[pos + 1]);
    else if (b.mode == 0x90 && pos <= 2)
      v = pos ? b.device : b.chipId >> 16;
    else if (b.mode == 0x70)
      v = 0x80 | b.errorStatus;
    else
      b.invalid = true;
    uint8_t data[] = {uint8_t(v >> 8), uint8_t(v)};
    if (uc_mem_write(arm, a, data, 2) != UC_ERR_OK) b.invalid = true;
    return;
  }
  if (b.pending) {
    if (!b.vpp || a != b.commandAddress) b.invalid = true;
    if (b.pending == 0x20) {
      const unsigned size = pos >= b.array.size() - 65536 ? 8192 : 65536;
      if (a % size || value != 0xd0) b.invalid = true;
      if (!b.errorStatus) std::fill_n(b.array.begin() + pos, size, 0xff);
      ++b.eraseCount;
    } else {
      if (!b.errorStatus) {
        b.array[pos] &= uint8_t(value >> 8);
        b.array[pos + 1] &= uint8_t(value);
      }
      ++b.wordCount;
    }
    b.pending = 0;
    b.mode = 0x70;
  } else if (value == 0x90 || value == 0xff || value == 0x50)
    b.mode = value;
  else if ((value == 0x20 || value == 0x40) && b.vpp && b.mode == 0xff) {
    b.pending = value;
    b.commandAddress = a;
  } else
    b.invalid = true;
}
uint8_t expectedGensio(Panel panel) {
  return panel == Panel::Legacy || panel == Panel::Split || panel == Panel::Wide ||
                 panel == Panel::Mirror96 || panel == Panel::Navi
             ? 0x25
             : 0x21;
}
bool splitConfigWrite(uint32_t a, uint8_t v) {
  switch (a) {
    case 0x20070: return v == 0x00;
    case 0x20071: return v == 0x02;
    case 0x20072: return v == 0xa0;
    case 0x20073: return (v & ~0x0cu) == 0x63;
    case 0x200b0: return v == 0xff;
    case 0x200b1: return v == 0xfd;
    case 0x200b2: return v == 0x5f;
    case 0x200b3: return v == 0x00;
    case 0x200af: return v == 0x60;
    case 0x2006f: return v == 0x04;
    case 0x200ef: return v == 0x00;
    case 0x200ad: return v == 0xcf;
    case 0x200ed: return v == 0x20;
    case 0x200ae: return v == 0x20;
    case 0x200ee: return v == 0x80;
    default: return false;
  }
}
void observe(uc_engine* arm, uc_mem_type type, uint64_t a, int n, int64_t val, void* ctx) {
  auto& b = *static_cast<Wire*>(ctx);
  // No GENIO lights, CTRL outputs, LCD commands or pixels on the radio unit.
  if (b.headless && type == UC_MEM_WRITE &&
      (a == 0x20020 || a == 0x20024 || a == 0x2002b || a == 0x2002c ||
       a == 0x20032 || a == 0x20033 || a == 0x20072 || a == 0x200b2 || a == 0x200b3))
    b.invalid = true;
  if (b.api) {
    if (a >= 0x10000 && a < 0x11000) {
      // Direct byte stores corrupt the other byte of an API halfword.
      // Only stack and retired BT2 scratch space may be written.
      if (type == UC_MEM_WRITE && (n < 2 || (a & 1) || a + n > 0x10300)) {
        b.invalid = true;
        uc_emu_stop(arm);
      }
      return;
    }
    if (a == 0x20002 && val != 0) b.invalid = true;
  }
  auto& step = b.steps[b.index];
  if (a == 0x10a000 || (a >= 0x110000 && a < 0x120000)) return;
  if (a >= 0x40000 && a < 0x40004) return;
  const uint32_t hpi = b.legacy ? 0x10000 : 0x11000;
  if (a >= hpi + 0x800 && a < hpi + 0x1000) {
    if (type != UC_MEM_WRITE || n != 2 || (a & 1)) b.invalid = true;
    return;
  }
  if (a >= Base && b.topBootWrite)
    topBootBus(arm, type, unsigned(a), n, unsigned(val), b);
  else if (a >= Base)
    flashProbe(arm, type, a, n, val, b);
  else if (n != 1)
    b.invalid = true;
  else if (type == UC_MEM_READ) {
    uint8_t v = 0;
    if (a == PUP) {
      if (b.rx < step.input.size())
        v = 0x60;
      else {
        b.high = !b.high;
        v = b.high ? 64 : 0;
      }
    } else if (b.rx < step.input.size())
      v = step.input[b.rx++];
    else {
      if (!b.high || b.bits != 8) b.invalid = true;
      step.output.push_back(uint8_t(b.byte));
      b.byte = b.bits = 0;
      if (step.output.size() == step.length) {
        b.rx = 0;
        ++b.index;
      }
    }
    if (uc_mem_write(arm, a, &v, 1) != UC_ERR_OK) b.invalid = true;
  } else if (a == PUP) {
    if (b.high) {
      if (b.bits || val != (b.busy % 2 ? 0 : 128)) b.invalid = true;
      ++b.busy;
    } else {
      if (b.bits >= 8 || (val & 127))
        b.invalid = true;
      else
        b.byte |= ((val >> 7) & 1u) << b.bits++;
    }
  } else if (a == 0x20002) {
    // Model the DSP mailbox peripheral. The real resident must install its
    // entry point, release reset, read the results and pack both ID words.
    if (val == 1) {
      uint8_t branch[4], program[48];
      const uint8_t result[] = {0xc0, 0xbb, 0xa5, 0x5a, 0x01, 0x23, 0x04, 0x56, 0, 1};
      if (uc_mem_read(arm, hpi + 0xe00, branch, 4) != UC_ERR_OK ||
          be(View(branch, 4)) != 0xf0730c00 ||
          uc_mem_read(arm, hpi + 0x800, program, sizeof program) != UC_ERR_OK ||
          be(View(program), 14, 2) != (b.legacy ? 0u : 1u) ||
          be(View(program), 46, 2) != (b.legacy ? 0xe820u : 0xe810u) ||
          uc_mem_write(arm, hpi + 0xfc0, result, sizeof result) != UC_ERR_OK)
        b.invalid = true;
    } else if (val != 0)
      b.invalid = true;
  } else if (b.topBootWrite && b.legacy && a == 0x20022) {
    // CHAPS, audio and the unrelated low bit must survive both transitions.
    if (val != (b.vpp ? 0x31 : 0x33)) b.invalid = true;
    b.vpp = !b.vpp;
    ++b.switches;
  } else if (b.topBootWrite && a == 0x20072) {
    if (b.legacy || val != 0xa1) b.invalid = true;
    b.ctrl2Selected = true;
  } else if (b.topBootWrite && a == 0x200b2) {
    if (!b.ctrl2Selected || val != 0xde) b.invalid = true;
  } else if (b.topBootWrite && a == 0x20032) {
    if (b.legacy || val != (b.vpp ? 0x42 : 0x63)) b.invalid = true;
    b.vpp = !b.vpp;
    ++b.switches;
  } else if (a == 0x20003)
    b.kicks.push_back(uint8_t(val));
  else if (a == (b.legacy ? 0x2002a : 0x2002c)) {
    b.ccont.push_back(uint8_t(val));
    if (b.stopPowerOff && b.index == b.steps.size() && val == 0 &&
        b.ccont.size() >= 2 && b.ccont[b.ccont.size() - 2] == 0x28) {
      b.poweredOff = true;
      uc_emu_stop(arm);
    }
  }
  else if (a == (b.legacy ? 0x20028 : 0x2002d))
    b.cfg = uint8_t(val);
  else if (a == (b.legacy ? 0x2002b : 0x2002e)) {
    if (b.cfg != b.expectedCfg) b.invalid = true;
    b.pixels.push_back(uint8_t(val));
  } else if (a == (b.legacy ? 0x2002c : 0x2006e)) {
    if (b.cfg != b.expectedCfg) b.invalid = true;
    b.commands.push_back(uint8_t(val));
  } else if (b.split && splitConfigWrite(uint32_t(a), uint8_t(val))) {
    // Accepted stock Split GENSIO/CTRL-IO preinit value.
  } else if (a == 0x20073) {
    if ((val & ~0x0cu) != 0x23) b.invalid = true;
  } else if (a == 0x200b3 || a == 0x20033) {
    if (b.legacy || !b.lightMask ||
        (val & ~b.lightMask) != ((a == 0x200b3 ? 0x7eu : 0x09u) & ~b.lightMask))
      b.invalid = true;
  } else if (a != 0x2000d && a != 0x20020 && a != 0x20024 && a != 0x20032 && a != 0x20072 &&
             a != (b.legacy ? 0x20028 : 0x2002d))
    b.invalid = true;
  if (a == b.lightRegister && (val & b.lightMask)) ++b.led;
  if (b.invalid || (b.index == b.steps.size() && (!b.stopPowerOff || b.poweredOff)))
    uc_emu_stop(arm);
}

#include "eeprom_bus.hpp"

void testInternalRead(const Model& m, RamImage image, bool rejected = false) {
  Wire b;
  b.api = b.legacy = true;
  b.steps.front().length = 8;
  const auto addr = m.end() - Page;
  const auto check = b.command(readOp, rejected ? m.end() : addr, 0, rejected ? 4 : 12 + Page);
  if (!rejected) b.command(stopOp, 0, 0, 8);
  Bytes page(Page);
  for (unsigned i = 0; i < page.size(); ++i) page[i] = uint8_t(i * 43 + (i >> 4));
  uc_engine* arm = nullptr;
  uc(uc_open(UC_ARCH_ARM, uc_mode(UC_MODE_ARM | UC_MODE_BIG_ENDIAN), &arm));
  auto close = std::unique_ptr<uc_engine, decltype(&uc_close)>(arm, &uc_close);
  uc(uc_ctl_set_cpu_model(arm, UC_CPU_ARM_926));
  // Deliberately leave external SRAM and its low alias unmapped.
  uc(uc_mem_map(arm, 0x10000, 4096, UC_PROT_ALL));
  uc(uc_mem_map(arm, 0x20000, 4096, UC_PROT_ALL));
  uc(uc_mem_map(arm, addr, Page, UC_PROT_READ));
  uc(uc_mem_write(arm, addr, page.data(), page.size()));
  uc(uc_mem_write(arm, 0x10300, image.data, image.size));
  uint8_t idle = 7, bank = 0x2f;
  uc(uc_mem_write(arm, 0x20029, &idle, 1));
  uc(uc_mem_write(arm, 0x20073, &bank, 1));
  uc_hook clk, out;
  auto cb = reinterpret_cast<void*>(&observe);
  uc(uc_hook_add(arm, &clk, UC_HOOK_MEM_READ, cb, &b, PUP, PUP + 1));
  uc(uc_hook_add(arm, &out, UC_HOOK_MEM_WRITE, cb, &b, 0x10000, 0x20fff));
  uc(uc_emu_start(arm, 0x10320, 0x11000, 7000000, 36000000));
  require(!b.invalid && b.index == b.steps.size() && be(b.steps[0].output) == hello &&
              be(b.steps[0].output, 4) == 0x41504931, "API reader handshake or write outside stack");
  const auto& r = b.steps[1].output;
  if (rejected) {
    require(be(r) == 0x45520007, "API reader accepted a page past the end of flash");
    return;
  }
  uint8_t after = 0;
  uc(uc_mem_read(arm, 0x20073, &after, 1));
  require(be(r) == check && be(r, 4) == addr && be(r, 8 + Page) == crc(page) &&
              std::equal(page.begin(), page.end(), r.begin() + 8) && after == bank &&
              be(b.steps[2].output, 4) == stopOp, "API NOR data, CRC, bank restore or STOP");
}
void run(const Model& m, const Chip* chip, bool dark = false, bool corrupt = false,
         int clock = -1, bool powerDown = false, bool invalidDisplay = false) {
  uint8_t writer[PackedWriter::Limit];
  auto image = chip ? writerImage(m, chip->id, writer) : residentReaderFor(m);
  require(image.data && image.size <= 8192, "Missing RS01 code");
  Wire b;
  b.stopPowerOff = powerDown;
  if (clock >= 0 || m.board.supply == Supply::Ramp54) b.steps.front().length = 20;
  const auto p = m.panel;
  b.legacy = m.board.earlyHpi;
  b.headless = p == Panel::None;
  if (b.headless) dark = !invalidDisplay;
  b.split = p == Panel::Split;
  b.expectedCfg = expectedGensio(p);
  const bool lights = !b.headless && p != Panel::Rom4 && p != Panel::Navi;
  b.lightRegister = b.legacy ? 0x20020 : 0x20033;
  b.lightMask = !lights ? 0 : b.legacy ? 0x40 : p == Panel::Business ? 0x20 : 2;
  // Enough space for JEDEC unlock addresses (Atmel 8192 uses word 0x5555)
  // and the two pages used by the read/verify exchange.
  b.array.resize(0x10000);
  for (unsigned i = 0; i < b.array.size(); ++i) b.array[i] = uint8_t(i * 53 + (i >> 8));
  b.device = chip ? chip->id & 65535 : 0;
  b.chipId = chip ? chip->id : 0;
  auto batch = probeBatch(b.array, Base, 1);
  auto packet = batch.encode();
  auto first = b.command(readOp, Base, dark ? 0 : 0x01003201, 4108);
  uint32_t job = 0;
  if (chip) job = b.command(0x43334231, unsigned(packet.size()), dark ? 0 : 0x04006401, 28, packet);
  auto last = b.command(readOp, Base + Page, dark ? 0 : 0x07326401, 4108);
  auto close = b.command(powerDown ? powerOp : stopOp, 0, 0, 8);
  if (corrupt || invalidDisplay) {
    if (corrupt) b.steps[1].input[9] ^= 1;
    b.steps.resize(2);
    b.steps[1].length = 4;
  }
  uc_engine* arm = nullptr;
  uc(uc_open(UC_ARCH_ARM, uc_mode(UC_MODE_ARM | UC_MODE_BIG_ENDIAN), &arm));
  auto release = std::unique_ptr<uc_engine, decltype(&uc_close)>(arm, &uc_close);
  uc(uc_ctl_set_cpu_model(arm, UC_CPU_ARM_926));
  uc(uc_mem_map(arm, 0, 0x12000, UC_PROT_ALL));
  uc(uc_mem_map(arm, 0x20000, 4096, UC_PROT_ALL));
  uc(uc_mem_map(arm, Base, b.array.size(), chip ? UC_PROT_ALL : UC_PROT_READ));
  uc(uc_mem_write(arm, 0, image.data, image.size));
  uc(uc_mem_write(arm, Base, b.array.data(), b.array.size()));
  auto put = [&](unsigned addr, uint8_t v) { uc(uc_mem_write(arm, addr, &v, 1)); };
  uint32_t boardOpt = (m.invertedA21() ? RS_INVERT_A21 : 0) |
                      (m.board.genOut1Vpp ? RS_GENOUT1_VPP : 0);
  if (m.board.supply == Supply::Ramp54) boardOpt |= RS_RAMP54;
  else if (clock >= 0 && m.board.supply == Supply::Ramp56C3) boardOpt |= RS_RAMP56;
  for (unsigned i = 0; i < 4; ++i) put(4 + i, uint8_t(boardOpt >> (24 - 8 * i)));
  if (clock >= 0) put(0x20000, uint8_t(0xa0 | clock));
  put(0x2000d, 0xa1);
  const uint8_t initialMux = 0x2f;
  put(0x20073, initialMux);
  put(0x200b3, 0x7e);
  put(0x20033, 0x09);
  put(b.legacy ? 0x20029 : 0x2006d, 7);
  uc_hook clk, out, probe;
  auto cb = reinterpret_cast<void*>(&observe);
  uc(uc_hook_add(arm, &clk, UC_HOOK_MEM_READ, cb, &b, PUP, PUP + 1));
  uc(uc_hook_add(arm, &out, UC_HOOK_MEM_WRITE, cb, &b, 0x10000, Base + b.array.size() - 1));
  if (chip) uc(uc_hook_add(arm, &probe, UC_HOOK_MEM_READ, cb, &b, Base, Base + b.array.size() - 1));
  auto result = uc_emu_start(arm, 32, 0x10000, 8000000, 12000000);
  if (result || b.invalid || (!corrupt && b.index != b.steps.size())) {
    uint32_t pc = 0, sp = 0;
    uc(uc_reg_read(arm, UC_ARM_REG_PC, &pc));
    uc(uc_reg_read(arm, UC_ARM_REG_SP, &sp));
    std::cerr << m.name << "  " << hex(b.device) << " pc=" << hex(pc) << " sp=" << hex(sp)
              << " step=" << b.index << " rx=" << b.rx << " busy=" << b.busy
              << " invalid=" << b.invalid << "\n";
  }
  uc(result);

  require(!b.invalid && b.index && be(b.steps[0].output) == hello, "Bad RS01 handshake");
  const bool ramp54 = m.board.supply == Supply::Ramp54;
  const bool ramp56 = clock >= 0 && m.board.supply == Supply::Ramp56C3;
  const auto offset = (ramp54 || ramp56) ? 8u : 4u;
  require(be(b.steps[0].output, offset) == 0x434f4242 &&
              be(b.steps[0].output, offset + 4) == 0x12 &&
              be(b.steps[0].output, offset + 8) == 0x3456,
          "Bad HPI identity in RS01 bootstrap");
  if (corrupt || invalidDisplay) {
    require(b.index == 2 && be(b.steps[1].output) == (invalidDisplay ? 0x45520007u : 0x45520003u) &&
                b.pixels.empty() && b.commands.empty() &&
                b.probes == 0 && b.kicks.size() == 1,
            "Damaged command executed");
    return;
  }
  require(b.index == b.steps.size() && b.busy == 2 * b.index, "Missing RS01 replies");
  // RS01 restores the mux before drawing the read progress bar.
  uint8_t mux;
  uc(uc_mem_read(arm, 0x20073, &mux, 1));
  require((mux & 0x0c) == (initialMux & 0x0c), "RS01 changed the saved NOR mux");
  const bool hasRamp = ramp54 || ramp56;
  const bool staged = hasRamp && clock != 1 && clock != 3;
  Bytes expectedCcont, expectedKicks;
  auto watchdog = [&](uint8_t value) {
    append(expectedCcont, Bytes{0x28, value});
    // A zero value is a CCONT power-off request; the ASIC watchdog is not
    // loaded with zero (that resets the MAD on hardware).
    if (value) expectedKicks.push_back(value);
  };
  auto supplyWrite = [&](uint8_t reg, uint8_t value) {
    append(expectedCcont, Bytes{uint8_t(reg << 3), value});
  };
  watchdog(0x31);
  if (ramp54) {
    supplyWrite(0, 0);
    supplyWrite(1, 0);
  }
  if (clock >= 0) {
    require(be(b.steps.front().output, 4) ==
                (0x43030000u | unsigned(clock << 8) | (staged ? 14u : 10u)),
            "Wrong clock or CCONT report");
  }
  if (hasRamp) {
    if (!staged) {
      supplyWrite(3, 0x0a);
    } else {
      supplyWrite(3, 0x0c);
      for (unsigned i = 0; i < 64; ++i) watchdog(0x31);
      supplyWrite(3, 0x0d);
      for (unsigned i = 0; i < 64; ++i) watchdog(0x31);
      supplyWrite(3, 0x0e);
    }
    supplyWrite(4, 0x20);
    watchdog(0x20);
    supplyWrite(6, ramp54 ? 0x54 : 0x56);
    supplyWrite(7, 0x00);
  }
  for (unsigned i = 1; i < b.index - 1; ++i) watchdog(0x31);
  if (powerDown) watchdog(0);
  require(b.kicks == expectedKicks, "Missing CTSI watchdog service");
  require(b.ccont == expectedCcont, "Bad watchdog register or value");
  require(!powerDown || b.poweredOff, "Explicit powerdown did not request CCONT power-off");
  auto match = [&](size_t idx, unsigned offset, uint32_t check) {
    Bytes result;
    add32(result, check);
    add32(result, Base + offset);
    auto slice = View(b.array).subspan(offset, Page);
    append(result, slice);
    add32(result, crc(slice));
    require(result == b.steps[idx].output, "Page data, echo, address or CRC differs");
  };
  match(1, 0, first);
  if (chip) {
    const unsigned probes = chip->family == Family::C3 || chip->family == Family::ST ? 1 : 0;
    require(b.probes == probes && be(b.steps[2].output) == job, "Unexpected flash probe");
    batch.validate(View(b.steps[2].output).subspan(4));
  }
  match(b.index - 2, Page, last);
  require(be(b.steps.back().output) == close &&
              be(b.steps.back().output, 4) == (powerDown ? powerOp : stopOp),
          "Bad exit");
  unsigned width =
      p == Panel::Wide || p == Panel::Mirror96 || p == Panel::Navi || p == Panel::Business ? 96
                                                                                           : 84;
  unsigned banks = width == 84 ? 6 : p == Panel::Business ? 8 : 9;
  auto frames = !dark ? chip ? 4u : 2u : 0u;
  require(b.pixels.size() == frames * banks * width, "Unexpected number of LCD bytes");
  require(b.led == unsigned(lights && !dark), "Only the startup page should light the panel");
  uint8_t latch = 0;
  uc(uc_mem_read(arm, b.lightRegister, &latch, 1));
  require(!(latch & b.lightMask), "Lights stayed on after close");
  if (!dark) {
    bool mirror = p == Panel::Mirror84 || p == Panel::Mirror96;
    for (unsigned frame : {0u, frames - 1}) {
      unsigned offset = (frame * banks + (banks - 6) / 2) * width;
      auto pixel = [&](unsigned x, unsigned bank) {
        x += (width - 84) / 2;
        return b.pixels[offset + bank * width + (mirror ? width - 1 - x : x)];
      };
      require(pixel(2, 2) == (frame ? 0x1f : 0x7f), "Expected READ then VERIFY");
      for (unsigned i = 0; i < 80; ++i)
        require(pixel(2 + i, 3) == (frame || i < 40 ? 0xbd : 0x81), "Wrong RS01 progress bar");
    }
  }
}

void runXfer(const Model& m, const Chip& chip, bool mirror = false) {
  uint8_t writer[PackedWriter::Limit];
  auto image = writerImage(m, chip.id, writer);
  require(image.data && image.size <= 8192, "Missing compressed resident writer");
  Wire b;
  b.array.resize(2 * Page);
  for (unsigned i = 0; i < b.array.size(); ++i)
    b.array[i] = uint8_t(i * 37u + (i >> 7) + 11u);
  b.device = chip.id & 65535;
  b.chipId = chip.id;
  b.legacy = m.board.earlyHpi;
  b.headless = m.panel == Panel::None;
  b.split = m.panel == Panel::Split;
  b.expectedCfg = expectedGensio(m.panel);
  auto batch = probeBatch(b.array, Base, 1);
  auto raw = batch.encode();
  std::vector<uint16_t> hash(DCT3_XFER_HASH);
  Bytes frame(DCT3_XFER_HEADER + raw.size());
  auto frameLen = dct3_xfer_build(raw.data(), raw.size(), frame.data(), frame.size(), hash.data());
  require(frameLen >= DCT3_XFER_HEADER, "Cannot build writer frame");
  frame.resize(frameLen);
  Bytes rframe(DCT3_XFER_HEADER + Page + 128);
  auto readFrameLen =
      dct3_xfer_build(b.array.data(), Page, rframe.data(), rframe.size(), hash.data());
  require(readFrameLen >= DCT3_XFER_HEADER, "Cannot build read frame");
  rframe.resize(readFrameLen);
  auto setup = b.command(0x53555450u, m.busc, (128u << 8) | m.config, 12);
  const auto readCmd = mirror ? b.command(readOp, Base, 0, 12 + Page)
                              : b.command(0x52445831u, Base, 0, 8 + readFrameLen);
  const auto batchCmd = mirror ? 0 : b.command(0x43334258u, (uint32_t)frame.size(), 0, 28, frame);
  auto close = b.command(stopOp, 0, 0, 8);

  uc_engine* arm = nullptr;
  uc(uc_open(UC_ARCH_ARM, uc_mode(UC_MODE_ARM | UC_MODE_BIG_ENDIAN), &arm));
  auto release = std::unique_ptr<uc_engine, decltype(&uc_close)>(arm, &uc_close);
  uc(uc_ctl_set_cpu_model(arm, UC_CPU_ARM_926));
  alignas(4096) uint8_t bank[65536]{};
  if (mirror) {
    // A16 is absent. Both main SRAM windows and the loader share one bank.
    for (unsigned at : {0u, 0x100000u, 0x110000u})
      uc(uc_mem_map_ptr(arm, at, sizeof bank, UC_PROT_ALL, bank));
    uc(uc_mem_map(arm, 0x10000, 0x2000, UC_PROT_ALL));
  } else {
    uc(uc_mem_map(arm, 0, 0x12000, UC_PROT_ALL));
    uc(uc_mem_map(arm, 0x100000, 0x20000, UC_PROT_ALL));
  }
  uc(uc_mem_map(arm, 0x20000, 0x1000, UC_PROT_ALL));
  uc(uc_mem_map(arm, 0x40000, 0x1000, UC_PROT_ALL));
  uc(uc_mem_map(arm, Base, b.array.size(), UC_PROT_ALL));
  uc(uc_mem_write(arm, 0, image.data, image.size));
  uc(uc_mem_write(arm, Base, b.array.data(), b.array.size()));
  auto put = [&](unsigned addr, uint8_t v) { uc(uc_mem_write(arm, addr, &v, 1)); };
  if (b.headless) put(4, RS_GENOUT1_VPP >> 24);
  put(0x2000d, 0xa1);
  put(0x20073, 0x2f);
  put(0x200b3, 0x7e);
  put(0x20033, 0x09);
  put(b.legacy ? 0x20029 : 0x2006d, 7);
  uc_hook clk, out, probe;
  auto cb = reinterpret_cast<void*>(&observe);
  uc(uc_hook_add(arm, &clk, UC_HOOK_MEM_READ, cb, &b, PUP, PUP + 1));
  uc(uc_hook_add(arm, &out, UC_HOOK_MEM_WRITE, cb, &b, 0x10000, Base + b.array.size() - 1));
  uc(uc_hook_add(arm, &probe, UC_HOOK_MEM_READ, cb, &b, Base, Base + b.array.size() - 1));
  auto result = uc_emu_start(arm, 32, 0x10000, 8000000, 80000000);
  if (result || b.invalid || b.index != b.steps.size()) {
    uint32_t pc = 0, sp = 0;
    uc(uc_reg_read(arm, UC_ARM_REG_PC, &pc));
    uc(uc_reg_read(arm, UC_ARM_REG_SP, &sp));
    std::cerr << m.name << " xfer pc=" << hex(pc) << " sp=" << hex(sp) << " step=" << b.index
              << " rx=" << b.rx << " busy=" << b.busy << " invalid=" << b.invalid << "\n";
  }
  uc(result);
  require(!b.invalid && b.index == b.steps.size(), "Compressed resident transfer did not complete");
  require(be(b.steps[0].output) == hello, "Bad RS01 greeting");
  auto& so = b.steps[1].output;
  if (mirror) {
    const auto& rawPage = b.steps[2].output;
    require(so.size() == 12 && be(so) == setup && be(so, 4) == 0x53555450u && be(so, 8) == 3,
            "Mirrored 64 KiB SRAM accepted as a second bank");
    require(rawPage.size() == 12 + Page && be(rawPage) == readCmd && be(rawPage, 4) == Base &&
                std::equal(rawPage.begin() + 8, rawPage.end() - 4, b.array.begin()) &&
                be(rawPage, 8 + Page) == crc(View(b.array).first(Page)) &&
                be(b.steps[3].output) == close && be(b.steps[3].output, 4) == stopOp,
            "Raw read after rejected SRAM setup failed");
    require(std::equal(image.data, image.data + image.size, bank),
            "SRAM probe modified the resident through the upper bank");
    return;
  }
  require(so.size() == 12 && be(so) == setup && be(so, 4) == 0x53555450u && be(so, 8) == 0,
          "Resident BusC/SRAM setup failed");
  uint8_t busBytes[4] = {};
  uc(uc_mem_read(arm, 0x40000, busBytes, 4));
  require(be(View(busBytes, 4)) == m.busc, "BusC readback differs");
  auto& ro = b.steps[2].output;
  require(ro.size() == 8 + rframe.size() && be(ro) == readCmd && be(ro, 4) == Base,
          "Resident READX reply header mismatch");
  Bytes page(Page);
  size_t produced = 0;
  uint32_t codec = 0, wire = 0;
  require(dct3_xfer_parse(ro.data() + 8, rframe.size(), page.data(), page.size(), &produced,
                           &codec, &wire) &&
              produced == Page,
          "Resident READX frame did not decode");
  require(std::equal(page.begin(), page.end(), b.array.begin()), "Resident READX data mismatch");
  auto& bo = b.steps[3].output;
  require(bo.size() == 28 && be(bo) == batchCmd, "Resident BATCHX reply length/check mismatch");
  batch.validate(View(bo).subspan(4));
  require(be(b.steps[4].output) == close && be(b.steps[4].output, 4) == stopOp,
          "Bad compressed resident stop");
}
struct ProgRun {
  unsigned status = 0;
  Bytes array;
  bool valid = false;
};
struct ProgBus {
  const Chip* chip = nullptr;
  Bytes array;
  uint32_t reportedId = 0;
  unsigned mode = 0xff, state = 0, pending = 0, pendingOffset = 0;
  bool invalid = false;
  unsigned u1 = 0, u2 = 0;
};
void progBus(uc_engine* arm, uc_mem_type type, uint64_t a, int n, int64_t raw, void* ctx) {
  auto& b = *static_cast<ProgBus*>(ctx);
  const unsigned off = unsigned(a - Base);
  b.invalid |= n != 2 || (a & 1) || off + 2 > b.array.size();
  if (b.invalid) return;
  const uint16_t value = uint16_t(raw);
  const bool jedec = b.chip->family == Family::Amd || b.chip->family == Family::Atmel;
  if (b.chip->family == Family::Atmel && b.chip->shape == SectorMap::Atmel8192) {
    b.u1 = 0xAAAA;
    b.u2 = 0x5554;
  } else if (jedec) {
    b.u1 = 0x0AAA;
    b.u2 = 0x0554;
  }
  if (type == UC_MEM_READ) {
    uint16_t word = 0;
    if (b.mode == 0x90) {
      if (off == 0)
        word = uint16_t(b.reportedId >> 16);
      else if (off == 2)
        word = uint16_t(b.reportedId);
      else {
        b.invalid = true;
        return;
      }
    } else if (b.mode == 0x98) {
      uint8_t cfi[] = {'Q', 'R', 'Y', 3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                                 0,   0,   0,   0, 21, 1, 0, 0, 0, 2, 30, 0, 0, 1, 7, 0, 32, 0};
      const uint32_t total = b.chip->size();
      const unsigned logMiB = total == 1 * MiB ? 0u : total == 2 * MiB ? 1u : 2u;
      cfi[0x27 - 0x10] = uint8_t(20 + logMiB);
      cfi[0x2d - 0x10] = uint8_t(total / 0x10000u - 2);
      if (b.chip->bottom) std::swap_ranges(cfi + 0x1d, cfi + 0x21, cfi + 0x21);
      const unsigned index = off / 2;
      if (index < 0x10 || index >= 0x10 + sizeof cfi) {
        b.invalid = true;
        return;
      }
      word = uint16_t(cfi[index - 0x10]);
    } else if (b.mode == 0x80 || b.mode == 0x81) {
      word = 0x0080;
    } else {
      word = uint16_t((uint16_t(b.array[off]) << 8) | b.array[off + 1]);
    }
    uint8_t bytes[2] = {uint8_t(word >> 8), uint8_t(word)};
    if (uc_mem_write(arm, a, bytes, 2) != UC_ERR_OK) b.invalid = true;
    return;
  }
  // Writes: emulate the command state machine for the selected family.
  if (jedec) {
    if (off == 0 && value == 0xF0) {
      b.mode = 0xff;
      b.state = 0;
      return;
    }
    if (off == b.u1 && value == 0xAA) {
      b.state = b.state == 3 ? 4 : 1;
      return;
    }
    if (off == b.u2 && value == 0x55 && (b.state == 1 || b.state == 4)) {
      b.state = b.state == 1 ? 2 : 5;
      return;
    }
    if (off == b.u1 && value == 0x90 && b.state == 2) {
      b.mode = 0x90;
      b.state = 0;
      return;
    }
    if (off == b.u1 && value == 0x80 && b.state == 2) {
      b.state = 3;
      return;
    }
    if (off == b.u1 && value == 0xA0 && b.state == 2) {
      b.state = 6;
      return;
    }
    if (value == 0x30 && b.state == 5) {
      const uint32_t cpu = Base + off;
      const uint32_t start = b.chip->sectorStart(cpu, FlashMap::Direct) - Base;
      const uint32_t size = b.chip->sectorSize(cpu, FlashMap::Direct);
      if (start != off) {
        b.invalid = true;
        return;
      }
      std::fill_n(b.array.begin() + ptrdiff_t(start), size, uint8_t(0xFF));
      b.mode = 0xff;
      b.state = 0;
      return;
    }
    if (b.state == 6) {
      b.array[off] &= uint8_t(value >> 8);
      b.array[off + 1] &= uint8_t(value);
      b.mode = 0xff;
      b.state = 0;
      return;
    }
    b.invalid = true;
    return;
  }
  // Intel/ST/Sharp command set used by the remaining validated writers.
  if (value == 0x50 || value == 0xff) {
    b.mode = 0xff;
    b.state = 0;
    return;
  }
  if (value == 0x90) {
    b.mode = 0x90;
    return;
  }
  if (value == 0x98 && off == 0xaa) {
    b.mode = 0x98;
    return;
  }
  if (value == 0x20) {
    b.pending = 1;
    b.pendingOffset = off;
    return;
  }
  if (value == 0xd0 && b.pending == 1 && off == b.pendingOffset) {
    const uint32_t cpu = Base + off;
    const uint32_t start = b.chip->sectorStart(cpu, FlashMap::Direct) - Base;
    const uint32_t size = b.chip->sectorSize(cpu, FlashMap::Direct);
    if (start != off) {
      b.invalid = true;
      return;
    }
    std::fill_n(b.array.begin() + ptrdiff_t(start), size, uint8_t(0xFF));
    b.pending = 0;
    b.mode = 0x80;
    return;
  }
  if (value == 0x40) {
    b.pending = 2;
    b.pendingOffset = off;
    return;
  }
  if (b.pending == 2 && off == b.pendingOffset) {
    b.array[off] &= uint8_t(value >> 8);
    b.array[off + 1] &= uint8_t(value);
    b.pending = 0;
    b.mode = 0x80;
    return;
  }
  b.invalid = true;
}
ProgRun runStandaloneWriter(const Chip& chip, const Batch& batch, View initial,
                            uint32_t reportedId) {
  const uint8_t* code = writerFor(chip.id);
  require(code && chip.standaloneWritable(), "Missing standalone writer");
  ProgRun out;
  ProgBus bus;
  bus.chip = &chip;
  bus.array.assign(initial.begin(), initial.end());
  bus.reportedId = reportedId;
  uc_engine* arm = nullptr;
  uc(uc_open(UC_ARCH_ARM, uc_mode(UC_MODE_ARM | UC_MODE_BIG_ENDIAN), &arm));
  auto release = std::unique_ptr<uc_engine, decltype(&uc_close)>(arm, &uc_close);
  uc(uc_ctl_set_cpu_model(arm, UC_CPU_ARM_926));
  uc(uc_mem_map(arm, 0, 0x30000, UC_PROT_ALL));
  uc(uc_mem_map(arm, Base, chip.size(), UC_PROT_ALL));
  uc(uc_mem_write(arm, 0, code, 4096));
  const auto wire = batch.encode();
  require(wire.size() <= 0xc000, "Standalone writer batch too large");
  uc(uc_mem_write(arm, 0x1000, wire.data(), wire.size()));
  uint8_t initialMux = 0x2f;
  uc(uc_mem_write(arm, 0x20073, &initialMux, 1));
  uc_hook flash, stop;
  uc(uc_hook_add(arm, &flash, UC_HOOK_MEM_READ | UC_HOOK_MEM_WRITE,
                 reinterpret_cast<void*>(&progBus), &bus, Base, Base + chip.size() - 1));
  uc(uc_hook_add(arm, &stop, UC_HOOK_MEM_WRITE,
                 reinterpret_cast<void*>(+[](uc_engine* eng, uc_mem_type, uint64_t, int, int64_t,
                                              void*) { uc_emu_stop(eng); }),
                 nullptr, 0xe014, 0xe017));
  const uint32_t entry = be(View(code, 4));
  uc(uc_emu_start(arm, entry, 0x30000, 8000000, 8000000));
  require(!bus.invalid, "Standalone writer issued an invalid NOR command");
  uint8_t reply[24];
  uc(uc_mem_read(arm, 0xe000, reply, sizeof reply));
  require(be(View(reply, 4)) == 0x43335231 && crc(View(reply, 20)) == be(View(reply, 24), 20),
          "Standalone writer reply is malformed");
  out.status = be(View(reply, 24), 12);
  if (!out.status) batch.validate(View(reply, 24));
  out.array = std::move(bus.array);
  out.valid = true;
  return out;
}
void exerciseNewWriters() {
  unsigned tested = 0;
  for (const auto& c : chips) {
    if (c.family != Family::Amd && c.family != Family::Atmel && c.family != Family::I28F008 &&
        c.family != Family::ST && c.family != Family::Sharp)
      continue;
    Bytes initial(c.size(), 0x55);
    uint32_t sector = 0, sectorSize = 0;
    for (uint32_t a = Base; a < c.end();) {
      const uint32_t n = c.sectorSize(a, FlashMap::Direct);
      if (!sector || n < sectorSize) {
        sector = a;
        sectorSize = n;
      }
      a += n;
    }
    require(sector && sectorSize >= Page && sectorSize % Page == 0, "Bad test sector");
    Bytes program(Page);
    for (size_t i = 0; i < program.size(); ++i) program[i] = uint8_t(i * 7 + (i >> 8) + 3);
    Bytes erased(sectorSize, 0xFF);
    Bytes beforeSector(initial.begin() + ptrdiff_t(sector - Base),
                       initial.begin() + ptrdiff_t(sector - Base + sectorSize));
    Batch good{{Job{Op::Erase, sector, sectorSize, crc(beforeSector), crc(erased), {}},
                Job{Op::Program, sector, Page, crc(Bytes(Page, 0xFF)), crc(program), program}}};
    auto result = runStandaloneWriter(c, good, initial, c.id);
    Bytes expected = initial;
    std::fill_n(expected.begin() + ptrdiff_t(sector - Base), sectorSize, uint8_t(0xFF));
    std::copy(program.begin(), program.end(), expected.begin() + ptrdiff_t(sector - Base));
    require(result.status == NOR_OK && result.array == expected,
            hex(c.id, 8) + " standalone writer erase/program mismatch");
    auto wrongId = runStandaloneWriter(c, good, initial, c.id ^ 0x00010000u);
    require(wrongId.status == NOR_WRONG_DEVICE && wrongId.array == initial,
            hex(c.id, 8) + " writer accepted a mismatched flash ID");
    const uint32_t badLength = c.sectorSize(Base, FlashMap::Direct) == Page ? 2 * Page : Page;
    require(badLength <= c.size(), "Bad geometry test length");
    Batch wrongGeometry{{Job{Op::Erase, Base, badLength, crc(View(initial).first(badLength)),
                             crc(Bytes(badLength, 0xFF)), {}}}};
    auto badGeom = runStandaloneWriter(c, wrongGeometry, initial, c.id);
    require(badGeom.status == NOR_BAD_JOB && badGeom.array == initial,
            hex(c.id, 8) + " writer accepted a wrong sector length");
    ++tested;
  }
  require(tested == 36, "Unexpected new-writer test count");
}

void exerciseTopBoot(const Model& m, uint32_t writerId, uint32_t observedId,
                     unsigned address, unsigned size, unsigned expectedStatus = 0) {
  const bool early = m.board.earlyHpi;
  uint8_t writer[PackedWriter::Limit];
  const auto image = writerImage(m, writerId, writer);
  require(image.data && image.size <= 8192, "Missing top-boot service");
  Wire b;
  b.topBootWrite = true;
  b.legacy = early;
  b.device = observedId & 0xffff;
  b.chipId = observedId;
  b.headless = m.panel == Panel::None;
  b.errorStatus = expectedStatus & 0x100 ? expectedStatus & 255 : 0;
  b.lightRegister = early ? 0x20020 : 0x20033;
  b.lightMask = early ? 0x40 : 0x20;
  b.expectedCfg = expectedGensio(m.panel);
  b.array.resize(m.size(), 0x55);
  Bytes expected = b.array;
  const Bytes blank(size, 255), page(Page, 0x96);
  const Batch batch{{Job{Op::EraseBlind, address, size, crc(blank), crc(blank), {}},
                     Job{Op::Program, address, Page, crc(Bytes(Page, 255)), crc(page), page}}};
  const auto body = batch.encode();
  const auto tag = b.command(0x43334231, body.size(), b.headless ? 0 : 0x05006402, 28, body);
  if (!expectedStatus) {
    b.command(stopOp, 0, 0, 8);
    auto target = expected.begin() + (address - Base);
    std::copy(blank.begin(), blank.end(), target);
    std::copy(page.begin(), page.end(), target);
  }
  uc_engine* arm = nullptr;
  uc(uc_open(UC_ARCH_ARM, uc_mode(UC_MODE_ARM | UC_MODE_BIG_ENDIAN), &arm));
  auto release = std::unique_ptr<uc_engine, decltype(&uc_close)>(arm, &uc_close);
  uc(uc_ctl_set_cpu_model(arm, UC_CPU_ARM_926));
  uc(uc_mem_map(arm, 0, 0x12000, UC_PROT_ALL));
  uc(uc_mem_map(arm, 0x20000, 0x1000, UC_PROT_ALL));
  uc(uc_mem_map(arm, Base, b.array.size(), UC_PROT_ALL));
  uc(uc_mem_write(arm, 0, image.data, image.size));
  auto put = [&](unsigned addr, uint8_t v) { uc(uc_mem_write(arm, addr, &v, 1)); };
  put(0x20073, 0x2f);
  put(4, early ? 0x10 : 0x80);  // GENOUT1 on NSE-1 and GM8B, inverted A21 on NPE-3.
  put(0x20022, 0x31);
  put(0x20029, 7);
  put(0x20072, 0x80);  // Keep unrelated pins unchanged while enabling both outputs.
  put(0x200b2, 0xff);
  put(0x20032, 0x42);
  put(0x200b3, 0x7e);
  put(0x20033, 0x09);
  put(0x2006d, 7);
  uc_hook clk, out, flash;
  auto cb = reinterpret_cast<void*>(&observe);
  uc(uc_hook_add(arm, &clk, UC_HOOK_MEM_READ, cb, &b, PUP, PUP + 1));
  uc(uc_hook_add(arm, &out, UC_HOOK_MEM_WRITE, cb, &b, 0x10000, Base + b.array.size() - 1));
  uc(uc_hook_add(arm, &flash, UC_HOOK_MEM_READ, cb, &b, Base, Base + b.array.size() - 1));
  uc(uc_emu_start(arm, 32, 0x10000, 8000000, 32000000));
  const auto& reply = b.steps[1].output;
  require(!b.invalid && b.index == b.steps.size() && !b.pending && !b.vpp && b.mode == 0xff &&
              b.array == expected && reply.size() == 28 && be(reply) == tag &&
              be(reply, 16) == expectedStatus && crc(View(reply).subspan(4, 20)) == be(reply, 24),
          "Top-boot command/geometry error at " + hex(address));
  require(b.switches == (expectedStatus ? (b.errorStatus ? 2u : 0u) : 4u) &&
              b.eraseCount == unsigned(!expectedStatus || b.errorStatus) &&
              b.wordCount == (expectedStatus ? 0u : Page / 2),
          "Top-boot mutation or VPP count");
  if (!expectedStatus) batch.validate(View(reply).subspan(4));
}

void exerciseB3(unsigned address, unsigned size, unsigned expectedStatus = 0,
                unsigned device = 0x8896, bool early = false) {
  exerciseTopBoot(modelOf(early ? "5110" : "6210"), early ? 0x00898892 : 0x00898896,
                  0x00890000 | device, address, size, expectedStatus);
}
void runXferMany(const Model& m, const Chip& chip, unsigned count) {
  uint8_t writer[PackedWriter::Limit];
  auto image = writerImage(m, chip.id, writer);
  require(image.data && image.size <= 8192, "Missing compressed resident writer");
  Wire b;
  b.array.resize(2 * Page);
  for (unsigned i = 0; i < b.array.size(); ++i)
    b.array[i] = uint8_t(i * 73u ^ (i >> 7) ^ (i >> 13));
  b.device = chip.id & 65535;
  b.chipId = chip.id;
  b.legacy = m.panel == Panel::Legacy;
  b.split = m.panel == Panel::Split;
  b.expectedCfg = expectedGensio(m.panel);
  const bool lights = m.panel != Panel::Rom4 && m.panel != Panel::Navi;
  b.lightRegister = b.legacy ? 0x20020 : 0x20033;
  b.lightMask = !lights ? 0 : b.legacy ? 0x40 : m.panel == Panel::Business ? 0x20 : 2;
  auto setup = b.command(0x53555450u, m.busc, (128u << 8) | m.config, 12);
  std::vector<uint16_t> hash(DCT3_XFER_HASH);
  std::vector<Bytes> frames;
  std::vector<uint32_t> checks, addresses;
  for (unsigned i = 0; i < count; ++i) {
    const uint32_t address = Base + (i & 1u) * Page;
    Bytes frame(DCT3_XFER_HEADER + Page + 128);
    auto frameLen =
        dct3_xfer_build(b.array.data() + (address - Base), Page, frame.data(), frame.size(),
                        hash.data());
    require(frameLen >= DCT3_XFER_HEADER, "Cannot build repeated read frame");
    frame.resize(frameLen);
    const uint8_t pct = uint8_t(i * 100u / count);
    const uint32_t lcd = 0x01000000u | (uint32_t(pct) << 16) | (uint32_t(pct) << 8) | 1u;
    checks.push_back(b.command(0x52445831u, address, lcd, 8 + frame.size()));
    addresses.push_back(address);
    frames.push_back(std::move(frame));
  }
  auto close = b.command(stopOp, 0, 0, 8);

  uc_engine* arm = nullptr;
  uc(uc_open(UC_ARCH_ARM, uc_mode(UC_MODE_ARM | UC_MODE_BIG_ENDIAN), &arm));
  auto release = std::unique_ptr<uc_engine, decltype(&uc_close)>(arm, &uc_close);
  uc(uc_ctl_set_cpu_model(arm, UC_CPU_ARM_926));
  uc(uc_mem_map(arm, 0, 0x12000, UC_PROT_ALL));
  uc(uc_mem_map(arm, 0x100000, 0x20000, UC_PROT_ALL));
  uc(uc_mem_map(arm, 0x20000, 0x1000, UC_PROT_ALL));
  uc(uc_mem_map(arm, 0x40000, 0x1000, UC_PROT_ALL));
  uc(uc_mem_map(arm, Base, b.array.size(), UC_PROT_ALL));
  uc(uc_mem_write(arm, 0, image.data, image.size));
  uc(uc_mem_write(arm, Base, b.array.data(), b.array.size()));
  auto put = [&](unsigned addr, uint8_t v) { uc(uc_mem_write(arm, addr, &v, 1)); };
  put(0x2000d, 0xa1);
  put(0x20073, 0x2f);
  put(0x200b3, 0x7e);
  put(0x20033, 0x09);
  put(0x2006d, 7);
  uc_hook clk, out, probe;
  auto cb = reinterpret_cast<void*>(&observe);
  uc(uc_hook_add(arm, &clk, UC_HOOK_MEM_READ, cb, &b, PUP, PUP + 1));
  uc(uc_hook_add(arm, &out, UC_HOOK_MEM_WRITE, cb, &b, 0x10000, Base + b.array.size() - 1));
  uc(uc_hook_add(arm, &probe, UC_HOOK_MEM_READ, cb, &b, Base, Base + b.array.size() - 1));
  auto result = uc_emu_start(arm, 32, 0x10000, 60000000, 200000000);
  if (result || b.invalid || b.index != b.steps.size()) {
    uint32_t pc = 0, sp = 0;
    uc(uc_reg_read(arm, UC_ARM_REG_PC, &pc));
    uc(uc_reg_read(arm, UC_ARM_REG_SP, &sp));
    std::cerr << m.name << " xfer-many pc=" << hex(pc) << " sp=" << hex(sp)
              << " step=" << b.index << " rx=" << b.rx << " busy=" << b.busy
              << " invalid=" << b.invalid << "\n";
  }
  uc(result);
  require(!b.invalid && b.index == b.steps.size(), "Repeated compressed reads did not complete");
  require(be(b.steps[0].output) == hello, "Bad repeated-read greeting");
  require(be(b.steps[1].output) == setup && be(b.steps[1].output, 4) == 0x53555450u &&
              be(b.steps[1].output, 8) == 0,
          "Repeated compressed setup failed");
  Bytes bus(4);
  require(uc_mem_read(arm, 0x40000, bus.data(), bus.size()) == UC_ERR_OK &&
              be(bus) == m.busc,
          "BusC changed during repeated compressed reads");
  Bytes page(Page);
  for (unsigned i = 0; i < count; ++i) {
    const auto& ro = b.steps[2 + i].output;
    require(ro.size() == 8 + frames[i].size() && be(ro) == checks[i] &&
                be(ro, 4) == addresses[i],
            "Repeated READX reply header mismatch");
    size_t produced = 0;
    require(dct3_xfer_parse(ro.data() + 8, frames[i].size(), page.data(), page.size(), &produced,
                            nullptr, nullptr) &&
                produced == Page,
            "Repeated READX frame did not decode");
    const uint32_t off = (addresses[i] - Base) & (b.array.size() - 1);
    require(std::equal(page.begin(), page.end(), b.array.begin() + off),
            "Repeated READX page data mismatch");
  }
  require(be(b.steps.back().output) == close && be(b.steps.back().output, 4) == stopOp,
          "Bad repeated-read stop");
}
}  // namespace
int main() {
  try {
    for (const auto* m : {&modelOf("6150"), &modelOf("8810")})
      for (bool internal : {false, true})
        for (auto fault : {BootCase::Normal, BootCase::Ram, BootCase::Erased, BootCase::LongTag,
                           BootCase::MissingNul, BootCase::BadSlot, BootCase::BadSum,
                           BootCase::BadTrailer, BootCase::Oversize})
          testBoot(*m, internal, fault);
    const auto& gm8b = modelOf("6090");
    for (auto fault : {BootCase::Normal, BootCase::Erased, BootCase::Ram, BootCase::BadSum})
      testBoot(gm8b, false, fault);
    std::cout << "BT2 checked the upload before ARM handoff on both BusC profiles\n";
    testSerialEeprom();
    for (bool invalid : {false, true}) {
      testInternalRead(modelOf("5110"), {api1, sizeof api1}, invalid);
      testInternalRead(modelOf("6150"), {api2, sizeof api2}, invalid);
    }
    std::cout << "Internal RAM NOR and EEPROM readers passed without external SRAM\n";
    unsigned readers = 0, writers = 0;
    for (const auto& m : models) {
      if (!m.config) continue;
      run(m, nullptr);
      ++readers;
      for (const auto& c : chips) {
        if (m.vpp() || c.size() != m.size() || !c.stationWritable()) continue;
        run(m, &c);
        ++writers;
      }
    }
    run(modelOf("8210"), nullptr, true);
    run(modelOf("8210"), &chipOf("008988C2"), true);
    run(modelOf("8210"), &chipOf("008988C2"), false, true);
    for (int clock : {0, 1, 3, 15}) run(modelOf("8210"), &chipOf("008988C2"), true, false, clock);
    run(modelOf("8210"), &chipOf("008988C2"), false, false, -1, true);
    run(modelOf("8210"), nullptr, false, false, 2);
    runXfer(modelOf("6110"), chipOf("00898892"), true);
    runXfer(modelOf("8210"), chipOf("008988C2"));
    runXfer(modelOf("5210"), chipOf("008988C4"));
    runXfer(modelOf("6210"), chipOf("00898896"));
    run(gm8b, nullptr, false, false, -1, false, true);  // Forged LCD tag.
    runXfer(gm8b, chipOf("00B00068"));
    exerciseTopBoot(gm8b, 0x00898890, 0x00898890, 0x280000, Main);
    exerciseTopBoot(gm8b, 0x00b00068, 0x00b00068, 0x3e0000, Main);
    exerciseTopBoot(gm8b, 0x00b00068, 0x00b00068, 0x3f0000, Param);
    exerciseTopBoot(gm8b, 0x00b00068, 0x00b00068, 0x3fe000, Param);
    exerciseTopBoot(gm8b, 0x00b00068, 0x00b00068, 0x3f0000, Main, 1);
    exerciseTopBoot(gm8b, 0x00b00068, 0x00b00069, 0x3f0000, Param, 2);
    exerciseTopBoot(gm8b, 0x00b00068, 0x00890068, 0x3f0000, Param, 2);
    exerciseTopBoot(gm8b, 0x00b00068, 0x00b00068, 0x3fe000, Param, 0x1a2);
    exerciseTopBoot(gm8b, 0x00b00068, 0x00b00068, 0x280000, Main, 0x1a8);
    std::cout << "6090 headless read, write, VPP and failure cases passed\n";
    exerciseB3(0x3e0000, Main);
    exerciseB3(0x3f0000, Main);
    exerciseB3(0x400000, Main);
    exerciseB3(0x5e0000, Main);
    exerciseB3(0x5f0000, Param);
    exerciseB3(0x5fe000, Param);
    exerciseB3(0x3f0000, Param, 1);  // Wrong physical geometry.
    exerciseB3(0x5f0000, Main, 1);
    exerciseB3(0x5f0000, Param, 2, 0x8897);  // Wrong chip.
    exerciseB3(0x5f0000, Param, 0x1a2);       // WP# asserted.
    exerciseB3(0x280000, Main, 0, 0x8892, true);
    exerciseB3(0x2f2000, Param, 0, 0x8892, true);
    exerciseB3(0x2f2000, Param, 0x1a8, 0x8892, true);
    exerciseB3(0x400000, Main, 0x1a8);        // VPP low.
    runXferMany(modelOf("5210"), chipOf("008988C4"), 70);
    exerciseNewWriters();
    std::cout << "Standalone new-family writers passed; RS01  " << readers << " profiles  " << writers
              << " writer probes  single-start read, VERIFY, read, stop and watchdogs OK\n";
  } catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
