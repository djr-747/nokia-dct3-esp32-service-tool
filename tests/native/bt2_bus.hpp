// Clock the actual 956-byte bootstrap. Provide only PUP signals, a two-word
// NOR identity and the uploaded bytes. A missing SRAM cell must never run code.
struct BootBus {
  Bytes upload, sent, nor;
  size_t frame = 0, at = 0;
  unsigned bits = 0, byte = 0, markers = 0, failedCell = ~0u, tagReads = 0;
  uint8_t config = 0, device = 0x48;
  bool high = true, bad = false, injected = false;
};
void bootBus(uc_engine* arm, uc_mem_type type, uint64_t a, int n, int64_t value, void* opaque) {
  auto& b = *static_cast<BootBus*>(opaque);
  const auto count = b.sent.size();
  if (type == UC_MEM_WRITE && (a == 0x20020 || a == 0x20022 || a == 0x20024 ||
                               a == 0x2002b || a == 0x2002c || a == 0x20033 || a == 0x200b3))
    b.bad = true;
  if (a >= Base) {
    if (type == UC_MEM_WRITE) {
      if (a != Base || n != 2) b.bad = true;
      b.nor.push_back(uint8_t(value));
    } else {
      uint8_t config = 0;
      if (uc_mem_read(arm, 0x40002, &config, 1) != UC_ERR_OK || config != b.config) b.bad = true;
      if (b.nor.size() == 2 && a >= Base + 0x301 &&
          (n != 1 || a != Base + 0x301 + b.tagReads++ || b.tagReads > 64)) b.bad = true;
      if (b.nor.size() == 1) {
        const uint8_t id[] = {0, 0xb0, 0, b.device};
        if (uc_mem_write(arm, Base, id, sizeof id) != UC_ERR_OK) b.bad = true;
      }
    }
  } else if (a == b.failedCell && type == UC_MEM_READ) {
    uint32_t zero = 0;
    if (n != 4 || uc_mem_write(arm, a, &zero, 4) != UC_ERR_OK) b.bad = true;
    b.injected = true;
  } else if (a == PUP || a == PUP + 1) {
    if (n != 1) b.bad = true;
    if (type == UC_MEM_READ) {
      uint8_t data = 0;
      if (count == b.frame && b.at < b.upload.size()) {
        data = a == PUP ? 0x20 : b.upload[b.at++];
      } else if (a == PUP) {
        b.high = !b.high;
        data = b.high ? 0x40 : 0;
      } else {
        if (!b.high || b.bits != 8) b.bad = true;
        b.sent.push_back(uint8_t(b.byte));
        b.byte = b.bits = 0;
        if (b.sent.size() == b.frame + 4) uc_emu_stop(arm);
      }
      if (uc_mem_write(arm, a, &data, 1) != UC_ERR_OK) b.bad = true;
    } else if (b.high && !b.bits &&
               ((!count && !b.markers) || (count == 3 && b.markers == 1) || count == b.frame)) {
      // Entry, frame ready, upload busy, and the optional RAM error reply.
      if (value != (b.markers == 0 || b.markers == 3 ? 0 : 128)) b.bad = true;
      ++b.markers;
    } else if (b.bits >= 8 || (b.high && (count >= 3 || b.bits)) || (value & 127)) {
      b.bad = true;
    } else {
      b.byte |= unsigned(value >> 7 & 1) << b.bits++;
    }
  }
  if (b.bad) uc_emu_stop(arm);
}

enum class BootCase { Normal, Ram, Erased, LongTag, MissingNul, BadSlot, BadSum, BadTrailer, Oversize };
void testBoot(const Model& m, bool internal, BootCase fault) {
  const bool broken = fault == BootCase::Ram;
  const bool parked = fault == BootCase::BadSum || fault == BootCase::BadTrailer ||
                      fault == BootCase::Oversize;
  const auto& image = internal ? apiBt2For(m.config) : secondaryFor(m.config);
  const RamImage code = internal ? RamImage{apiRefresh, sizeof apiRefresh} : residentReaderFor(m);
  const uint32_t entry = internal ? 0x10320 : 0x20;
  std::string tag = "V P5.23\n12-12-00\nNSM-1\n(c) NMP.";
  if (fault == BootCase::LongTag) tag.resize(63, ' ');
  if (fault == BootCase::MissingNul) tag.resize(64, ' ');
  const bool absent = fault == BootCase::BadSlot || fault == BootCase::Erased;
  const auto expectedTag = absent || tag.size() >= 64 ? std::string{} : tag;
  const Bytes header = fault == BootCase::Erased ? Bytes{255, 255} : Bytes{0x20, m.config};
  BootBus bus;
  bus.config = m.config;
  if (m.panel == Panel::None) bus.device = 0x68;
  bus.frame = 3 + 46 + expectedTag.size();
  if (broken) bus.failedCell = entry;
  add32(bus.upload, m.busc);
  auto half = [&](uint16_t v) {
    bus.upload.push_back(uint8_t(v >> 8));
    bus.upload.push_back(uint8_t(v));
  };
  half(code.size + 4);
  View body(code.data, code.size);
  append(bus.upload, body);
  unsigned sum = 0;
  for (size_t i = 0; i < body.size(); i += 2) sum += be(body, i, 2);
  half(uint16_t(0u - sum + (fault == BootCase::BadSum)));
  half(fault == BootCase::BadTrailer);
  if (fault == BootCase::Oversize) {
    bus.upload.resize(4);
    half(internal ? 0xcc8 : 0x2004);
  }

  alignas(4096) uint8_t api[4096]{};
  uc_engine* arm = nullptr;
  uc(uc_open(UC_ARCH_ARM, uc_mode(UC_MODE_ARM | UC_MODE_BIG_ENDIAN), &arm));
  auto release = std::unique_ptr<uc_engine, decltype(&uc_close)>(arm, &uc_close);
  uc(uc_ctl_set_cpu_model(arm, UC_CPU_ARM_926));
  if (!internal) uc(uc_mem_map(arm, 0, 0x10000, UC_PROT_ALL));
  // The high stack alias shares the same 4 KiB backing as the BT2 code.
  for (auto addr : {0x10000, 0x1f000})
    uc(uc_mem_map_ptr(arm, addr, sizeof api, UC_PROT_ALL, api));
  for (auto addr : {0x20000, 0x40000, 0x200000})
    uc(uc_mem_map(arm, addr, 4096, UC_PROT_ALL));
  uc(uc_mem_write(arm, 0x10000, image, sizeof image));
  auto poke = [&](unsigned a, const Bytes& bytes) {
    uc(uc_mem_write(arm, a, bytes.data(), bytes.size()));
  };
  poke(0x20000, {0x24});
  poke(0x20073, {0x2f});
  poke(Base, header);
  if (fault == BootCase::Erased)
    poke(Base + 0x3c, {255, 255, 255, 255});
  else if (fault == BootCase::BadSlot)
    poke(Base + 0x3c, {0, 2, 0, 0x18});  // MMIO, outside the tag window
  else
    poke(Base + 0x3c, {0, 0x20, 0x01, 0x20});
  poke(Base + 0x120, {0, 0x20, 0x03, 0x01});
  uc(uc_mem_write(arm, Base + 0x301, tag.c_str(), tag.size() + 1));
  uc_hook hook;
  uc(uc_hook_add(arm, &hook, UC_HOOK_MEM_READ | UC_HOOK_MEM_WRITE,
                 reinterpret_cast<void*>(&bootBus), &bus, 1, 0));
  uc(uc_emu_start(arm, 0x10001, entry, 3000000, 2000000));
  uint32_t pc = 0, cpsr = 0;
  uc(uc_reg_read(arm, UC_ARM_REG_PC, &pc));
  uc(uc_reg_read(arm, UC_ARM_REG_CPSR, &cpsr));
  const auto label = std::string(m.name) + (internal ? " API" : " SRAM") +
                     " BT2 case " + std::to_string(int(fault));
  require(!bus.bad && bus.nor == Bytes{0x90, 0xff} && bus.at == bus.upload.size() &&
              bus.markers == (broken ? 4u : 3u) && bus.injected == broken,
          label + " handshake or upload failed at " + hex(pc, 8));
  require(bus.tagReads == (absent ? 0 : std::min(tag.size() + 1, size_t(64))),
          label + " unbounded product read");
  Bytes expected{0, 255, 0, 0x90, 0x24, header[0], header[1]};
  for (unsigned i = 0; i < 32; ++i) expected.push_back(0);
  for (char c : expectedTag) expected.push_back(uint8_t(c));
  expected.push_back(0);
  add32(expected, 0x00b00000 | bus.device);
  add32(expected, 0);
  uint8_t check = 255;
  for (size_t i = 4; i < expected.size(); ++i) check -= expected[i];
  expected.push_back(check);
  if (parked) {
    uint8_t instruction[2]{};
    uc(uc_mem_read(arm, pc, instruction, 2));
    require(pc != entry && instruction[0] == 0xe7 && instruction[1] == 0xfe,
            label + " invalid upload did not park");
  } else if (broken) {
    add32(expected, 0x52414d21);
    require(pc != entry, label + " executed an invalid image");
  } else {
    Bytes retained(body.size());
    uc(uc_mem_read(arm, entry - 32, retained.data(), retained.size()));
    require(pc == entry && (cpsr & 0xe0) == 0xc0 &&
                std::equal(retained.begin(), retained.end(), body.begin()),
            label + " incorrect RAM handoff");
  }
  require(bus.sent == expected, label + " unexpected identity or RAM reply");
}
