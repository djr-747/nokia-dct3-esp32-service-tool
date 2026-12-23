// Optional developer check. Execute the linked big-endian algorithms, including
// the LCD and PUP code, without a cable. Unicorn is never linked into dct3.
#include "core.hpp"
#include <algorithm>
#include <iostream>
#include <unicorn/unicorn.h>
#include <family_images.h>
#include <station_images.h>
#include <emulator_images.h>
using namespace dct3;
namespace {
constexpr unsigned PUP = 0x20019;
void uc(uc_err e) { require(e == UC_ERR_OK, uc_strerror(e)); }
struct Wire {
  uint8_t byte = 0;
  unsigned bits = 0;
  unsigned busy = 0;
  bool high = true, invalid = false;
  Bytes reply, pixels, commands;
  Bytes array;
  unsigned device = 0x88c2, mode = 0xff, probes = 0, jedecStep = 0;
  uint32_t chipId = 0x008988c2;
  size_t disconnect = 0;
  unsigned clocks = 0, direction = 0, ledDirection = 0;
  Bytes backlight;
  size_t expected = 4 + 2 * (Page + 8);
};
#include "nor_probe.hpp"
void observe(uc_engine* arm, uc_mem_type type, uint64_t a, int n, int64_t value, void* context) {
  Wire& b = *static_cast<Wire*>(context);
  if (a >= Base) {
    flashProbe(arm, type, a, n, value, b);
  } else if (type == UC_MEM_WRITE) {
    if (a == PUP) {
      if (b.high) {
        if (n != 1 || b.bits || b.reply.size() % 4104 || value != (b.busy % 2 ? 0 : 128))
          b.invalid = true;
        ++b.busy;
        if (b.disconnect && b.busy == 2) {
          // A later ready signal must not resurrect half-initialised glass.
          const uint8_t recovered = 7;
          if (uc_mem_write(arm, 0x2006d, &recovered, 1) != UC_ERR_OK) b.invalid = true;
        }
      } else if (n != 1 || b.bits >= 8)
        b.invalid = true;
      else
        b.byte |= ((value >> 7) & 1u) << b.bits++;
    } else if (a == 0x2000d) {
      if (n != 1 || value != 0xad || b.direction) b.invalid = true;
      ++b.clocks;
    } else if (a == 0x20072) {
      if (n != 1 || value != 0xa0 || b.clocks != 1) b.invalid = true;
      ++b.direction;
    } else if (a == 0x200b3) {
      if (n != 1 || value != 0x7c || b.direction != 1) b.invalid = true;
      ++b.ledDirection;
    } else if (a == 0x20033) {
      // Only the common LED bit may change. In particular retain VPP.
      if (n != 1 || b.ledDirection != 1 || (value & ~2) != 0x29 ||
          ((value & 2) && b.pixels.size() != 504))
        b.invalid = true;
      b.backlight.push_back(uint8_t(value));
    } else if (a == 0x2002e) {
      b.pixels.push_back(uint8_t(value));
      if (b.disconnect && b.pixels.size() == b.disconnect) {
        const uint8_t stuck = 2;
        if (uc_mem_write(arm, 0x2006d, &stuck, 1) != UC_ERR_OK) b.invalid = true;
      }
    } else if (a == 0x2006e)
      b.commands.push_back(uint8_t(value));
    else if (a >= 0x10000 && a != 0x20032 && a != 0x20073 && a != 0x2002d)
      b.invalid = true;
  } else if (a == PUP) {
    b.high = !b.high;
    uint8_t s = b.high ? 64 : 0;
    if (uc_mem_write(arm, PUP, &s, 1) != UC_ERR_OK) b.invalid = true;
  } else if (a == PUP + 1) {
    if (!b.high || b.bits != 8) b.invalid = true;
    b.reply.push_back(b.byte);
    b.byte = b.bits = 0;
  }
  if (b.invalid || b.reply.size() == b.expected) uc_emu_stop(arm);
}

auto openArm() {
  uc_engine* arm = nullptr;
  uc(uc_open(UC_ARCH_ARM, uc_mode(UC_MODE_ARM | UC_MODE_BIG_ENDIAN), &arm));
  auto release = std::unique_ptr<uc_engine, decltype(&uc_close)>(arm, &uc_close);
  uc(uc_ctl_set_cpu_model(arm, UC_CPU_ARM_926));
  uc(uc_mem_map(arm, 0, 0x10000, UC_PROT_ALL));
  uc(uc_mem_map(arm, 0x20000, 4096, UC_PROT_ALL));
  return release;
}

// The first write maps NOR. The second comes from split_preinit(), before
// either the DR34 reader or the D3FP writer touches the flash array.
void muxWrite(uc_engine* arm, uc_mem_type, uint64_t, int, int64_t value, void* context) {
  auto& writes = *static_cast<Bytes*>(context);
  writes.push_back(uint8_t(value));
  if (writes.size() == 2) uc_emu_stop(arm);
}

void testSplitMux(View code, bool writer, uint8_t mapped) {
  auto cpu = openArm();
  auto* arm = cpu.get();
  Bytes algorithm(code.begin(), code.end());
  if (algorithm.size() < 20 || algorithm.size() > 0x1000) throw Error("Bad Split LCD image");
  algorithm[16] = writer ? 4 : 1;  // CHECK or READ
  algorithm[18] = 100;
  algorithm[19] = 1;
  if (writer) {
    algorithm.resize(0x1000);
    append(algorithm, probeBatch(Bytes(Page), Base, 1).encode());
  }
  uc(uc_mem_write(arm, 0, algorithm.data(), algorithm.size()));
  const uint8_t initial = 0x2f;
  uc(uc_mem_write(arm, 0x20073, &initial, 1));
  Bytes writes;
  uc_hook hook;
  uc(uc_hook_add(arm, &hook, UC_HOOK_MEM_WRITE, reinterpret_cast<void*>(&muxWrite), &writes,
                 0x20073, 0x20073));
  uc(uc_emu_start(arm, be(algorithm), 0x10000, 2000000, 1000000));
  require(writes == Bytes{mapped, uint8_t(mapped | 0x40)},
          writer ? "D3FP writer LCD changed NOR mux" : "DR34 reader LCD changed NOR mux");
}

void test(uint8_t ready, bool writer = false, bool mismatch = false, size_t disconnect = 0) {
  auto cpu = openArm();
  auto* arm = cpu.get();
  uc(uc_mem_map(arm, Base, 2 * Page, writer ? UC_PROT_READ | UC_PROT_WRITE : UC_PROT_READ));
  Bytes data(2 * Page);
  for (unsigned i = 0; i < data.size(); ++i) data[i] = uint8_t(i * 39 + (i >> 7));
  Wire b;
  b.disconnect = disconnect;
  Bytes algorithm;
  auto batch = probeBatch(data, Base, 2);
  if (writer) {
    b.array = data;
    if (mismatch) b.array[Page + 3] ^= 1;
    b.expected = 24;
    const uint8_t* classic = lcdWriterFor(modelOf("8210"), 0x008988c2);
    require(classic != nullptr, "Missing 8210 Classic display writer");
    algorithm.assign(classic, classic + 4096);
    append(algorithm, batch.encode());
    algorithm[16] = 4;  // CHECK
  } else {
    algorithm.assign(std::begin(lcdClassic2), std::end(lcdClassic2));
    algorithm[10] = 0x20;  // end 0x202000
    algorithm[16] = 1;     // READ
  }
  algorithm[17] = 0;
  algorithm[18] = 100;
  algorithm[19] = 2;
  uc(uc_mem_write(arm, 0, algorithm.data(), algorithm.size()));
  const uint8_t ctsi = 0xa1, dir = 0x80, ctrl = 0x29, dirB = 0x7e;
  uc(uc_mem_write(arm, 0x2000d, &ctsi, 1));
  uc(uc_mem_write(arm, 0x20072, &dir, 1));
  uc(uc_mem_write(arm, 0x20033, &ctrl, 1));
  uc(uc_mem_write(arm, 0x200b3, &dirB, 1));
  uc(uc_mem_write(arm, 0x2006d, &ready, 1));
  uc(uc_mem_write(arm, Base, data.data(), data.size()));
  uc_hook clock, out, probe;
  auto cb = reinterpret_cast<void*>(&observe);
  uc(uc_hook_add(arm, &clock, UC_HOOK_MEM_READ, cb, &b, PUP, PUP + 1));
  uc(uc_hook_add(arm, &out, UC_HOOK_MEM_WRITE, cb, &b, 0x10000, Base + 2 * Page - 1));
  if (writer) uc(uc_hook_add(arm, &probe, UC_HOOK_MEM_READ, cb, &b, Base, Base + 2 * Page - 1));
  uc(uc_emu_start(arm, be(algorithm), 0x10000, 8000000, 8000000));
  Bytes expected;
  add32(expected, 0x44523334);
  for (unsigned i = 0; i < data.size(); i += Page) {
    auto page = View(data).subspan(i, Page);
    add32(expected, Base + i);
    append(expected, page);
    add32(expected, crc(page));
  }
  require(!b.invalid && b.reply.size() == b.expected, "PUP timing or flash access failure");
  require(b.clocks == 1 && b.direction == 1 && b.ledDirection == 1,
          "Expected one display clock, reset and LED setup");
  if (writer) {
    require(b.busy == 2 && b.probes == 2 && b.mode == 0xff,
            "Expected two C3 probes and one busy interval");
    if (mismatch) {
      require(be(b.reply) == 0x43335231 && be(b.reply, 8) == Base + Page && be(b.reply, 12) == 8 &&
                  crc(View(b.reply).first(20)) == be(b.reply, 20),
              "Expected VERIFY_ERROR on second page");
    } else
      batch.validate(b.reply);
  } else
    require(b.busy == 6 && b.reply == expected, "Read data or CRC mismatch");
  uint8_t stage = 0;
  uc(uc_mem_read(arm, 16, &stage, 1));
  require(stage == ((ready & 3) == 3 && !disconnect ? algorithm[16] : 0),
          "Display timeout must disarm the current upload");
  if (disconnect) {
    require(b.pixels.size() == disconnect && b.commands.size() == 8 + 2 * (disconnect / 504),
            "Display restarted midway through the upload");
    require(b.backlight == (disconnect < 504 ? Bytes{0x29} : Bytes{0x2b, 0x29}),
            "Lights remained on after display timeout");
  } else if ((ready & 3) == 3) {
    require(b.backlight == Bytes{0x2b, 0x29}, "Expected lights on after frame 1 and off at exit");
    require(b.pixels.size() == 3 * 504, "Expected three LCD frames");
    require(
        b.commands == Bytes{0x21, 0xc4, 5, 0x14, 0x20, 0x0c, 0x40, 0x80, 0x40, 0x80, 0x40, 0x80},
        "LCD init or cursor commands changed");
    for (unsigned f = 0; f < 3; ++f) {
      auto frame = View(b.pixels).subspan(f * 504, 504);
      const auto done = (mismatch && f == 2) ? 1 : f;
      // First column of R (READ), C (CHECK) or E (ERROR) and its second column.
      auto name = be(frame, 2 * 84 + 2, 2);
      require(name == ((mismatch && f == 2) ? 0x7f49u
                       : writer             ? 0x3e41u
                                            : 0x7f09u),
              "Wrong LCD stage");
      for (unsigned i = 0; i < 80; ++i)
        require(frame[3 * 84 + 2 + i] == (i < 40 * done ? 0xbd : 0x81), "Wrong bar width");
    }
  } else
    require(b.pixels.empty() && b.commands.empty(), "Unexpected data on stalled LCD");
  std::cout << (writer ? (mismatch ? "ERROR" : "CHECK") : "READ") << "  GENSIO " << unsigned(ready)
            << "  " << b.pixels.size() << " LCD bytes  " << b.reply.size() << " PUP bytes OK\n";
}
}  // namespace
int main() {
  try {
    // The 2 MiB path leaves bit 3 set. The 4 MiB path needs both bits clear.
    testSplitMux(lcdSplit2, false, 0x2b);
    testSplitMux(guestLcdSplit008988C2, true, 0x2b);
    testSplitMux(lcdSplit4, false, 0x23);
    testSplitMux(guestLcdSplit008988C4, true, 0x23);
    testSplitMux(guestLcdSplit00898896, true, 0x23);
    std::cout << "Split LCD preserves the 2 MiB and 4 MiB NOR mux on DR34 and D3FP\n";
    for (auto status : {3, 7, 0, 1, 2}) {
      test(status);
      test(status, true);
    }
    test(7, true, true);
    for (size_t after : {137, 504 + 137}) {
      test(7, false, false, after);
      test(7, true, false, after);
    }
  } catch (const std::exception& e) {
    std::cerr << e.what() << "\n";
    return 1;
  }
}
