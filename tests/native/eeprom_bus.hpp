// Independent pin-level 24-series peripheral for the actual ARM service.
// No NOR mapping or host-side shortcut can satisfy a read or page program.
#include "../../firmware/handset/serial_eeprom.h"
enum class EeFault { None, Missing, Busy, Protect, Geometry, BadCrc, BadOffset, Stuck, ReadOnly, Changed, WcHigh, WriteNack };
struct EeBus {
  Bytes bytes;
  uint8_t clock, wc, port, dir = 0x90;
  unsigned pulses = 0;
  bool enabled() const { return (dir & wc) && !(port & wc); }
  bool active = false, reading = false, low = false, failed = false;
  unsigned bits = 0, shift = 0, byte = 0, address = 0, busy = 0, written = 0, pages = 0;
  unsigned starts = 0, stops = 0, readNacks = 0;
  EeFault fault;
  explicit EeBus(const SerialMemory& cfg, EeFault f)
      : bytes(cfg.bytes()), clock(1u << cfg.scl),
        wc(cfg.writeControl ? 1u << cfg.writeControl : 0), port(0xe1 | clock | wc), fault(f) {
    for (unsigned i = 0; i < bytes.size(); ++i) bytes[i] = uint8_t(71 * i + (i >> 7) * 13);
  }

  bool accept(unsigned value) {
    const bool banked = (bytes.size() == 2048) != (fault == EeFault::Geometry);
    if (!byte) {
      if (fault == EeFault::Missing || (value & (banked ? 0xf0u : 0xfeu)) != 0xa0) return false;
      if (busy) {
        --busy;
        return false;
      }
      if (banked) address = ((value & 14) << 7) | (address & 255);
      reading = value & 1u;
    } else if (!banked && byte == 1)
      address = value << 8;
    else if (byte == (banked ? 1u : 2u))
      address = (address & 0xff00u) | value;
    else {
      if (fault == EeFault::WriteNack) return false;
      if ((wc && !enabled()) || address >= bytes.size() || (address % 16) != written) {
        failed = true;
        return false;
      }
      if (fault != EeFault::Protect) bytes[address] = uint8_t(value);
      ++written;
      ++address;
    }
    ++byte;
    return true;
  }

  void write(uint8_t v) {
    const bool now = v & clock, was = port & clock, sda = v & 1;
    if ((v & ~(clock | wc | 1)) != 0xe0) failed = true;
    if (active && ((v ^ port) & wc)) failed = true;
    if (now && was && (v & 1) != (port & 1) && (dir & 1)) {
      if (sda) {
        ++stops;
        if (written) {
          if (written != 16 || (wc && !enabled())) failed = true;
          busy = fault == EeFault::Busy ? 255 : 2;
          ++pages;
          written = 0;
        }
        active = false;
      } else {
        ++starts;
        active = true;
        reading = false;
        byte = bits = shift = 0;
      }
      low = false;
    } else if (active && now && !was) {
      if (bits < 8) {
        if (reading) {
          if (dir & 1) failed = true;
          low = !(bytes[address % bytes.size()] & (0x80 >> bits));
          // The stable first chunk passes its CRC. The page read immediately
          // before programming returns a different bit. No page may be sent.
          if (fault == EeFault::Changed && readNacks == 1 && !bits) low = !low;
        } else {
          shift = ((shift << 1) | unsigned(sda)) & 255u;
        }
      } else if (reading) {
        if (!(dir & 1)) failed = true;
        if (sda) {
          ++readNacks;
          active = false;
        } else
          address = (address + 1) % bytes.size();
      } else {
        if (dir & 1) failed = true;
        low = accept(shift);
      }
      ++bits;
    } else if (!now && was) {
      low = false;
      if (bits == 9) bits = shift = 0;
    }
    port = v;
  }
};

void serialBus(uc_engine* arm, uc_mem_type type, uint64_t a, int n, int64_t value, void* context) {
  auto& b = *static_cast<EeBus*>(context);
  if (n != 1 || (a != 0x20020 && a != 0x20024)) b.failed = true;
  if (type == UC_MEM_READ) {
    uint8_t v = a == 0x20024 ? b.dir : b.port;
    if (a == 0x20020 && (b.low || b.fault == EeFault::Stuck)) v &= ~1;
    if (a == 0x20020 && b.fault == EeFault::WcHigh) v |= b.wc;
    if (uc_mem_write(arm, a, &v, 1) != UC_ERR_OK) b.failed = true;
  } else if (a == 0x20020)
    b.write(uint8_t(value));
  else {
    const bool was = b.enabled();
    b.dir = uint8_t(value);
    if (b.active && b.enabled() != was) b.failed = true;
    if (!was && b.enabled()) ++b.pulses;
    if ((b.dir & ~(b.clock | b.wc | 1)) != 0x90) b.failed = true;
  }
  if (b.failed) uc_emu_stop(arm);
}

void runSerial(const Model& m, bool writing, EeFault fault = EeFault::None, bool refresh = false,
               bool api = false) {
  const auto& cfg = m.board.i2c;
  const auto image = api && writing ? RamImage{apiRefresh, sizeof apiRefresh}
                     : api ? RamImage{apiEe, sizeof apiEe}
                     : writing ? eeWriteFor(m) : eeReadFor(m);
  require(image.data && image.size < 8192, "Missing EEPROM image");
  EeBus bus(cfg, fault);
  const auto original = bus.bytes;
  const auto offset = cfg.bytes() - EE_CHUNK;
  Bytes target(original.end() - EE_CHUNK, original.end());
  if (!refresh) {
    target.front() ^= 0xf0;
    target.back() ^= 0x25;
  }

  Wire b;
  if (api) {
    b.api = true;
    b.steps.front().length = 8;
  }
  b.legacy = m.panel == Panel::Legacy;
  const bool success = fault == EeFault::None;
  const bool wantWrite = writing || fault == EeFault::ReadOnly;
  const auto crcTag = crc(target) ^ uint32_t(fault == EeFault::BadCrc);
  const auto first = b.command(refresh ? EE_REFRESH : wantWrite ? EE_WRITE : EE_READ,
                               fault == EeFault::BadOffset ? offset + 1 : offset,
                               wantWrite ? crcTag : 0,
                               success ? (refresh ? 16 : writing ? 12 : 12 + EE_CHUNK) : 4,
                               writing && !refresh && !api ? View(target) : View{});
  if (success) {
    b.command(EE_READ, offset, 0, 12 + EE_CHUNK);
    b.command(EE_READ, 128, 0, 12 + EE_CHUNK);
    b.command(EE_READ, 256, 0, 12 + EE_CHUNK);
    b.command(stopOp, 0, 0, 8);
  }

  uc_engine* arm = nullptr;
  uc(uc_open(UC_ARCH_ARM, uc_mode(UC_MODE_ARM | UC_MODE_BIG_ENDIAN), &arm));
  auto release = std::unique_ptr<uc_engine, decltype(&uc_close)>(arm, &uc_close);
  uc(uc_ctl_set_cpu_model(arm, UC_CPU_ARM_926));
  const uint32_t base = api ? 0x10300 : 0;
  uc(uc_mem_map(arm, api ? 0x10000 : 0, api ? 4096 : 0x12000, UC_PROT_ALL));
  uc(uc_mem_map(arm, 0x20000, 4096, UC_PROT_ALL));
  uc(uc_mem_write(arm, base, image.data, image.size));
  Bytes option;
  add32(option, EE_OPTION(cfg.kib, cfg.scl, cfg.writeControl));
  uc(uc_mem_write(arm, base + 4, option.data(), 4));
  uint8_t idle = 7;
  uc(uc_mem_write(arm, b.legacy ? 0x20029 : 0x2006d, &idle, 1));
  uc_hook clk, out, busHook;
  auto cb = reinterpret_cast<void*>(&observe);
  uc(uc_hook_add(arm, &clk, UC_HOOK_MEM_READ, cb, &b, PUP, PUP + 1));
  uc(uc_hook_add(arm, &out, UC_HOOK_MEM_WRITE, cb, &b, 0x10000, 0x20fff));
  uc(uc_hook_add(arm, &busHook, UC_HOOK_MEM_READ | UC_HOOK_MEM_WRITE,
                 reinterpret_cast<void*>(&serialBus), &bus, 0x20020, 0x20024));
  uc(uc_emu_start(arm, base + 32, api ? 0x11000 : 0x10000, 7000000, 36000000));
  const auto& reply = b.steps[1].output;
  const auto label = std::string(m.name) + " EEPROM case " + std::to_string(int(fault)) +
                     " step " + std::to_string(b.index);
  require(!b.invalid && !bus.failed && b.index == b.steps.size() && be(b.steps[0].output) == hello,
          label + " bad PUP or GENIO sequence");
  require(bus.dir == 0x90 && bus.port == ((fault == EeFault::Stuck ? 0xe0 : 0xe1) | bus.clock | bus.wc),
          label + " stale GPIO direction or value");
  const unsigned wantPulses = (fault == EeFault::WcHigh || fault == EeFault::WriteNack) ? 1 : bus.pages;
  require(bus.pulses == (bus.wc ? wantPulses : 0), label + " write-control pulses");
  if (api)
    require(be(b.steps[0].output, 4) == (writing ? 0x41505246 : 0x41504931),
            "API EEPROM service signature");
  if (!success) {
    uint32_t reason = fault == EeFault::Changed ? EE_VERIFY :
                      fault == EeFault::WcHigh ? EE_CONTROL : fault == EeFault::WriteNack ? EE_NACK :
                      fault == EeFault::Missing ? EE_NACK : fault == EeFault::Busy ? EE_TIMEOUT :
                      fault == EeFault::Protect ? EE_VERIFY : fault == EeFault::Geometry ? EE_GEOMETRY :
                      fault == EeFault::BadCrc ? EE_CRC : fault == EeFault::BadOffset ? EE_RANGE :
                      fault == EeFault::Stuck ? EE_BUS : 7;
    require(be(reply) == (0x45520000u | reason), label + " wrong rejection " + hex(be(reply), 8));
    if (fault != EeFault::Busy && fault != EeFault::Protect)
      require(bus.pages == 0, label + " programmed an unapproved page");
    require(fault == EeFault::Busy ? bus.pages == 1 : original == bus.bytes,
            label + " unexpected mutation");
    return;
  }
  Bytes expected = original;
  if (writing) std::copy(target.begin(), target.end(), expected.begin() + offset);
  require(bus.bytes == expected && bus.pages == (refresh ? EE_CHUNK / EE_PAGE : writing ? 2u : 0u) &&
              bus.readNacks >= 3 && bus.stops && !bus.active, label + " page programming");
  if (refresh) require(be(reply, 12) == EE_CHUNK / EE_PAGE, label + " ACK-poll count");
  require(be(reply) == first && be(reply, 4) == offset &&
              be(reply, 8) == crc(View(expected).subspan(offset)), label + " bad response");
  for (unsigned i = writing ? 2 : 1; i < 5; ++i) {
    const auto& step = b.steps[i];
    const auto at = be(step.input, 12);
    auto data = View(expected).subspan(at, EE_CHUNK);
    require(be(step.output) == be(step.input, 20) && be(step.output, 4) == at &&
                be(step.output, 8) == crc(data) &&
                std::equal(data.begin(), data.end(), step.output.begin() + 12),
            label + " EEPROM data or address mismatch");
  }
}

void testSerialEeprom() {
  unsigned count = 0;
  for (const auto& m : models) {
    // A file layout alone (6090) must never select a physical EEPROM service.
    if (!m.config || !m.board.i2c.kib) {
      require(!eeReadFor(m).data && !eeWriteFor(m).data,
              "Unexpected serial EEPROM service for " + std::string(m.name));
      continue;
    }
    runSerial(m, false);
    if (m.board.earlyHpi) {
      runSerial(m, false, EeFault::None, false, true);
      runSerial(m, false, EeFault::ReadOnly, false, true);
      runSerial(m, false, EeFault::ReadOnly, true, true);
      runSerial(m, true, EeFault::ReadOnly, false, true);
      runSerial(m, true, EeFault::None, true, true);
    }
    runSerial(m, true);
    runSerial(m, true, EeFault::None, true);
    ++count;
  }
  for (const auto fault : {EeFault::Missing, EeFault::Busy, EeFault::Protect, EeFault::Geometry,
                           EeFault::BadCrc, EeFault::BadOffset, EeFault::Stuck, EeFault::ReadOnly})
    runSerial(modelOf("5110"), fault != EeFault::ReadOnly, fault);
  for (const auto fault : {EeFault::Missing, EeFault::Busy, EeFault::Changed, EeFault::Geometry,
                           EeFault::BadCrc, EeFault::BadOffset, EeFault::Stuck, EeFault::WcHigh,
                           EeFault::WriteNack})
    runSerial(modelOf("6150"), true, fault, true, true);
  runSerial(modelOf("5110"), true, EeFault::BadCrc, true);
  runSerial(modelOf("5110"), false, EeFault::ReadOnly, true);
  for (const auto fault : {EeFault::Geometry, EeFault::WcHigh, EeFault::WriteNack})
    runSerial(modelOf("6110"), true, fault);
  std::cout << count << " serial EEPROM profiles, read, restore and refresh ARM bus tests passed\n";
}
