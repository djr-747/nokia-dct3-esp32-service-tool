// D3FP/1 uses a byte-level turnaround and a length-prefixed LOAD request.
// The desktop builds that transport from the same BT2 assembly as the ESP32.
// The only network endpoint the desktop can contact is IPv4 loopback.
#include "link.hpp"
#include "../firmware/handset/xfer_codec.h"
#include <algorithm>
#include <sstream>
#include <cstring>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <cerrno>
#include <arpa/inet.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <unistd.h>
#endif
namespace dct3 {
namespace {
#include <family_images.h>
#include <emulator_images.h>
#ifdef _WIN32
using Socket = SOCKET;
constexpr Socket Bad = INVALID_SOCKET;
void closeSocket(Socket s) { closesocket(s); }
struct Sockets {
  Sockets() {
    WSADATA d;
    require(!WSAStartup(MAKEWORD(2, 2), &d), "Windows Sockets failed");
  }
  ~Sockets() { WSACleanup(); }
};
#else
using Socket = int;
constexpr Socket Bad = -1;
void closeSocket(Socket s) { ::close(s); }
#endif
class Cable final : public Link {
  Socket sock = Bad;
  void ready(bool writing, std::chrono::steady_clock::time_point limit) {
    using namespace std::chrono;
    for (;;) {
      auto us = duration_cast<microseconds>(limit - steady_clock::now()).count();
      require(us > 0, "Emulator response timeout");
      timeval t{long(us / 1000000), long(us % 1000000)};
      fd_set fds;
      FD_ZERO(&fds);
      FD_SET(sock, &fds);
      int n =
          ::select(int(sock) + 1, writing ? nullptr : &fds, writing ? &fds : nullptr, nullptr, &t);
#ifndef _WIN32
      if (n < 0 && errno == EINTR) continue;
#endif
      require(n > 0, n ? "Emulator socket failed" : "Emulator response timeout");
      return;
    }
  }

 public:
  explicit Cable(const std::string& name) {
    require(emulatorPort(name), "Use emu:PORT");
    auto n = number(name.substr(4));
    require(n >= 1024 && n <= 65535, "Use emu:1024 through emu:65535");
#ifdef _WIN32
    static Sockets sockets;
#endif
    sock = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    require(sock != Bad, "Cannot allocate a local socket");
    sockaddr_in dest{};
    dest.sin_family = AF_INET;
    dest.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    dest.sin_port = htons(uint16_t(n));
    if (
#ifndef _WIN32
        sock >= FD_SETSIZE ||
#endif
        ::connect(sock, reinterpret_cast<sockaddr*>(&dest), sizeof(dest)) != 0) {
      closeSocket(sock);
      sock = Bad;
      throw Error("No local emulator on " + name +
                  ". Start it with FLASHPORT=" + std::to_string(n));
    }
    int yes = 1;
    setsockopt(sock, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&yes), sizeof(yes));
  }
  ~Cable() {
    if (sock != Bad) closeSocket(sock);
  }
  bool emulated() const override { return true; }
  void pause(unsigned) override {}
  void write(View data) override {
    auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!data.empty()) {
      ready(true, limit);
      int flags = 0;
#ifdef MSG_NOSIGNAL
      flags |= MSG_NOSIGNAL;
#endif
      auto n = ::send(sock, reinterpret_cast<const char*>(data.data()), int(data.size()), flags);
      require(n > 0, "Emulator disconnected during send");
      data = data.subspan(size_t(n));
    }
  }
  Bytes read(size_t count, unsigned ms) override {
    auto limit = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    Bytes out(count);
    size_t offset = 0;
    while (offset < count) {
      ready(false, limit);
      auto n = ::recv(sock, reinterpret_cast<char*>(out.data() + offset), int(count - offset), 0);
      require(n > 0, "Emulator closed the cable");
      offset += size_t(n);
    }
    return out;
  }
};
void add16(Bytes& bytes, unsigned val) {
  bytes.push_back(uint8_t(val >> 8));
  bytes.push_back(uint8_t(val));
}
void put32(Bytes& bytes, unsigned pos, uint32_t v) {
  for (int i = 3; i >= 0; --i) {
    bytes.at(pos + i) = uint8_t(v);
    v >>= 8;
  }
}
}  // namespace
std::unique_ptr<Link> connectEmulator(const std::string& name) {
  return std::make_unique<Cable>(name);
}
Bytes Session::emuExchange(uint32_t op, View input, uint32_t expected) {
  require(link.emulated() && input.size() <= 32768, "Invalid emulator request");
  Bytes packet = {'D', '3', 'F', 'P'};
  add32(packet, op);
  add32(packet, uint32_t(input.size()));
  add32(packet, expected);
  append(packet, input);
  link.write(packet);
  auto header = link.read(16, 15000);
  auto n = be(header, 8);
  require(be(header) == 0x44334652 && be(header, 12) == 1 && n <= 16 + 4 + 32 * 4104,
          "Unexpected emulator reply");
  auto reply = link.read(n, 6000);
  if (be(header, 4)) throw Error("Emulator: " + std::string(reply.begin(), reply.end()));
  return reply;
}
std::string Session::emuStatus() {
  auto buff = emuExchange(1);
  std::string text(buff.begin(), buff.end());
  std::istringstream s(text);
  std::string magic, name, asic, chip, state, extra;
  uint32_t size;
  require(bool(s >> magic >> name >> asic >> chip >> size >> state) && !(s >> extra) &&
              magic == "D3FP/1" && (state == "parked" || state == "running"),
          "Invalid emulator greeting");
  auto& m = modelOf(name);
  emuAsic = number(asic, 16);
  emuChip = number(chip, 16);
  if (!request.model) request.model = &m;
  require(std::string_view(request.model->name) == name,
          "Emulator is configured for Nokia " + name);
  require(size == request.model->size() && emuAsic > 0 && emuAsic < 255,
          "Emulator flash capacity or ASIC differs from the selected configuration");
  return "Emulator  " + text;
}
Identity Session::emuBoot() {
  auto& m = *request.model;
  require(m.config, "Unknown BT2 configuration");
  Bytes rom;
  const auto& image = guestSecondaryFor(m.config);
  add16(rom, sizeof image);
  append(rom, image);
  auto data = emuExchange(2, rom);
  require(data.size() >= 16 + 46, "Short emulator handshake");
  guestAck = be(data);
  guestReady = be(data, 12);
  require(guestAck > 0 && guestAck < be(data, 4) && be(data, 4) < be(data, 8) &&
              be(data, 8) < guestReady,
          "Invalid ARM ROM cycle order");
  auto seen = decodeId(View(data).subspan(16));
  require(seen.asic == emuAsic && seen.chip == emuChip && !seen.second,
          "BT2 response does not match emulator hardware");
  return seen;
}
Bytes Session::emuLoad(View code, unsigned expected) {
  require(!code.empty() && !(code.size() & 3) && code.size() <= 32762,
          "Invalid ARM program length " + std::to_string(code.size()));
  Bytes packet;
  add16(packet, unsigned(code.size()) + 4);
  append(packet, code);
  uint32_t sum = 0;
  for (unsigned i = 0; i < code.size(); i += 2) sum += be(code, i, 2);
  add16(packet, 0 - sum);
  add16(packet, 0);
  auto result = emuExchange(3, packet, expected);
  require(result.size() == 16 + expected && guestReady < be(result) && be(result) < be(result, 4),
          "Incomplete guest execution");
  return result;
}
Bytes Session::emuRead(uint32_t a, unsigned count, uint32_t progress, bool compressed) {
  auto& m = *request.model;
  auto seen = emuBoot();
  require(id.asic == seen.asic && id.chip == seen.chip, "Virtual handset changed");
  evidence("SEG " + hex(a) + " " + std::to_string(count) + " " + std::to_string(guestAck) + " " +
           std::to_string(guestReady));
  Bytes out;
  out.reserve(count * Page);
  if (compressed) {
    require(m.config && xferReady && xferBusc, "Compressed emulator read setup missing");
    const uint8_t* image = readerzFor(m.mib);
    require(image, "No compressed emulator reader for this capacity");
    Bytes code(image, image + 4096);
    put32(code, 4, a);
    put32(code, 8, a + count * Page);
    put32(code, 16, xferBusc);
    put32(code, 20, m.config);
    auto result = emuLoad(code, 4 + count * 2 * (Page + 8));
    require(!be(result, 8) && !be(result, 12) && be(result, 16) == 0x44525a31u,
            "Invalid compressed guest reader reply");
    for (unsigned i = 0; i < count; ++i) {
      const size_t pos = 20 + size_t(i) * 2 * (Page + 8);
      const uint32_t start = a + i * Page;
      const uint32_t addr0 = be(result, pos), crc0 = be(result, pos + 4 + Page);
      const uint32_t addr1 = be(result, pos + Page + 8),
                     crc1 = be(result, pos + Page + 8 + 4 + Page);
      auto slot0 = View(result).subspan(pos + 4, Page);
      auto slot1 = View(result).subspan(pos + Page + 8 + 4, Page);
      require(addr0 == start && addr1 == start + Page && crc(slot0) == crc0 &&
                  crc(slot1) == crc1,
              "Compressed guest page slot CRC mismatch");
      Bytes area(2 * Page);
      std::copy(slot0.begin(), slot0.end(), area.begin());
      std::copy(slot1.begin(), slot1.end(), area.begin() + Page);
      require(dct3_xfer_get32(area.data()) == DCT3_XFER_PREFIX &&
                  dct3_xfer_get32(area.data() + 4) == DCT3_XFER_MAGIC,
              "Compressed guest frame magic mismatch");
      const uint32_t wireLen = dct3_xfer_get32(area.data() + 16);
      require(wireLen > 0 && wireLen <= 2 * Page - DCT3_XFER_HEADER,
              "Compressed guest frame length");
      Bytes page(Page);
      size_t produced = 0;
      require(dct3_xfer_parse(area.data(), DCT3_XFER_HEADER + wireLen, page.data(), page.size(),
                              &produced, nullptr, nullptr) &&
                  produced == Page,
              "Compressed guest page CRC or LZ4 error");
      evidence("PAGE " + hex(start) + " " + hex(crc(page), 8) + " " + hash(page));
      xferReadRaw += Page;
      xferReadWire += wireLen;
      append(out, page);
    }
    return out;
  }
  auto image = m.mib == 1 ? reader1 : m.mib == 2 ? reader2 : reader4;
  auto selected = progress ? lcdReaderFor(m) : RamImage{image, sizeof reader2};
  require(selected.data, "No display reader for this phone");
  Bytes code(selected.data, selected.data + selected.size);
  if (progress) put32(code, 16, progress);
  put32(code, 4, a);
  put32(code, 8, a + count * Page);
  auto result = emuLoad(code, 4 + count * (Page + 8));
  require(!be(result, 8) && !be(result, 12) && be(result, 16) == be(code, 12),
          "Invalid guest read reply");
  for (unsigned i = 0; i < count; ++i) {
    size_t pos = 20 + i * (Page + 8);
    auto start = a + i * Page;
    auto view = View(result).subspan(pos + 4, Page);
    auto sum = be(result, pos + 4 + Page);
    require(be(result, pos) == start && crc(view) == sum, "Guest page address or CRC mismatch");
    evidence("PAGE " + hex(start) + " " + hex(sum, 8) + " " + hash(view));
    append(out, view);
  }
  return out;
}
void Session::emuJob(unsigned index, const Batch& batch, uint32_t progress, bool compressed) {
  auto seen = emuBoot();
  require(seen.chip == id.chip && seen.asic == id.asic, "Emulator hardware changed");
  auto raw = batch.encode();
  Bytes reply;
  if (compressed) {
    require(request.model->config && xferReady && xferBusc, "Compressed emulator write setup missing");
    const uint8_t* code = emulatorWriterZFor(id.chip);
    require(code, "No compressed emulator RAM writer for this part");
    Bytes body(code, code + 4096);
    put32(body, 16, xferBusc);
    put32(body, 20, request.model->config);
    Bytes frame(DCT3_XFER_HEADER + raw.size());
    std::vector<uint16_t> hash(DCT3_XFER_HASH);
    const size_t len =
        dct3_xfer_build(raw.data(), raw.size(), frame.data(), frame.size(), hash.data());
    require(len >= DCT3_XFER_HEADER, "Cannot frame emulator batch");
    frame.resize(len);
    const uint32_t wireLen = dct3_xfer_get32(frame.data() + 16);
    // BT2 stores complete 32-bit words. Padding is outside the compressed
    // frame and its CRC, but included in the LOAD length and word sum.
    while (frame.size() & 3) frame.push_back(0);
    if (frame.size() < 4144) frame.resize(4144, 0);
    append(body, frame);
    reply = emuLoad(body, 24);
    batch.validate(View(reply).subspan(16));
    xferWriteRaw += raw.size();
    xferWriteWire += wireLen;
  } else {
    auto code = progress ? guestLcdWriterFor(*request.model, id.chip) : guestWriterFor(id.chip);
    require(code, "No emulator RAM writer for this part");
    Bytes body(code, code + 4096);
    if (progress) put32(body, 16, progress);
    append(body, raw);
    reply = emuLoad(body, 24);
    batch.validate(View(reply).subspan(16));
  }
  auto erased = be(reply, 12), words = be(reply, 8);
  auto& jobs = batch.jobs;
  require(erased == std::count_if(jobs.begin(), jobs.end(),
                                  [](const Job& j) {
                                    return j.op == Op::Erase || j.op == Op::EraseBlind;
                                  }) &&
              (!words || std::any_of(jobs.begin(), jobs.end(),
                                     [](const Job& j) { return j.op == Op::Program; })),
          "Unexpected guest NOR activity");
  obs.say("Emulator batch " + std::to_string(index) + "  " + hex(jobs.back().address) + "  " +
          quantity(words, "word") + "  " + quantity(erased, "erase") + "  CRC OK" +
          (compressed ? " (framed)" : ""));
}
void Session::resume() {
  require(link.emulated(), "RUN is only available on an emulator port");
  require(emuExchange(4).empty(), "Unexpected emulator RUN response");
  obs.say("Emulator released to boot from NOR");
}
}  // namespace dct3
