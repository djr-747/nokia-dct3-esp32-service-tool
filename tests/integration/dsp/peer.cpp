// Linux-only, private PTY for the emulator's normal FBUSPORT. Only D1
// queries or fixed offsets inside the guest's synthetic 4 KiB fixture.
// No handset port argument exists.
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <termios.h>
#include <pty.h>
#include <poll.h>
#include <unistd.h>
#include <sys/wait.h>
#include <cerrno>
#include <fstream>
#include <vector>
#include <algorithm>
using namespace std::chrono;
int main(int argc, char** argv) {
  if (argc != 4) return 2;
  const bool upload = std::getenv("PAGE_UPLOAD");
  const bool page = upload || std::getenv("PAGE_XFER");
  const bool damage = std::getenv("BREAK_SECOND_XOR");
  std::array<unsigned char, 4096> expected{};
  if (page) {
    std::ifstream f(argv[2], std::ios::binary);
    f.seekg(0x4000);
    if (!f.read(reinterpret_cast<char*>(expected.data()), expected.size()) || damage) return 2;
  }
  int master = -1, slave = -1;
  char name[128] = {};
  if (openpty(&master, &slave, name, nullptr, nullptr)) return 2;
  termios raw{};
  if (tcgetattr(slave, &raw)) return 2;
  cfmakeraw(&raw);
  if (tcsetattr(slave, TCSANOW, &raw)) return 2;
  auto pid = fork();
  if (pid < 0) return 2;
  if (pid == 0) {
    close(slave);
    close(master);
    setenv("FBUSPORT", name, 1);
    execv(argv[1], argv + 1);
    _exit(126);
  }
  auto start = steady_clock::now();
  auto next = start + milliseconds(700);
  std::vector<unsigned char> reply;
  int status = 0;
  unsigned sent = 0;
  std::fprintf(stderr, "[wire] pid=%d port=%s\n", pid, name);
  for (;;) {
    if (steady_clock::now() >= next &&
        (page ? sent < 16 && reply.size() == sent * (upload ? 10 : 266) : sent < 10)) {
      std::vector<unsigned char> data = {0x1e, 0, 0x0c, 0xd1, 0,    7, 0, 1,
                                         0,    3, 0,    1,    0x60, 0, 0, 0};
      if (sent) data[12] = 0x40 | (sent & 7);
      if (page) {
        data[3] = 0xfe;
        data[5] = 8;
        data[7] = sent;
      }
      if (upload) {
        data.resize(266);
        data[3] = 0xfc;
        data[4] = 1;
        data[5] = 2;
        std::copy_n(expected.begin() + sent * 256, 256, data.begin() + 8);
      }
      size_t end = data.size() - 2;
      for (size_t i = 0; i < end; ++i) data[end + (i & 1)] ^= data[i];
      if (sent == 1 && damage) data[15] ^= 1;
      std::array<unsigned char, 32> sync;
      sync.fill(0x55);
      if (((!page || !sent) && write(master, sync.data(), sync.size()) != 32) ||
          write(master, data.data(), data.size()) != ssize_t(data.size()))
        return 3;
      std::fprintf(stderr, "[wire] %02X sent n=%u seq=%02x xor=%02x%02x\n", data[3], ++sent,
                   page ? data[7] : data[12], data[end], data[end + 1]);
      next = steady_clock::now() + milliseconds(page ? 0 : 600);
    }
    pollfd p{master, POLLIN, 0};
    if (poll(&p, 1, 10) > 0 && (p.revents & POLLIN)) {
      unsigned char chunk[512];
      auto n = read(master, chunk, sizeof chunk);
      if (n <= 0 || reply.size() + n > 65536) return 4;
      reply.insert(reply.end(), chunk, chunk + n);
    }
    int rc = waitpid(pid, &status, WNOHANG);
    if (rc == pid) break;
    if (rc < 0 && errno != EINTR) return 5;
  }
  unsigned good = 0;
  std::vector<unsigned char> received;
  std::vector<unsigned> acks;
  for (size_t i = 0; i + 8 <= reply.size();) {
    if (reply[i] != 0x1e) {
      ++i;
      continue;
    }
    size_t len = 8 + (((unsigned(reply[i + 4]) << 8) + reply[i + 5] + 1) & ~1u);
    if (len > reply.size() - i) {
      ++i;
      continue;
    }
    unsigned char crc[2] = {};
    for (size_t j = 0; j < len; ++j) crc[j & 1] ^= reply[i + j];
    if (crc[0] || crc[1]) {
      ++i;
      continue;
    }
    ++good;
    if (page && len == 266 && reply[i + 1] == 0x0c && reply[i + 2] == 0 && reply[i + 3] == 0xfd &&
        reply[i + 4] == 1 && reply[i + 5] == 2 && !reply[i + 6] && reply[i + 7] + 1u == good)
      received.insert(received.end(), reply.begin() + i + 8, reply.begin() + i + 264);
    if (len == 10 && reply[i + 1] == 0x0c && reply[i + 2] == 0 && reply[i + 3] == 0x7f &&
        !reply[i + 4] && reply[i + 5] == 2 && reply[i + 6] == (upload ? 0xfc : 0xd1))
      acks.push_back(reply[i + 7]);
    if (len == 10 && reply[i + 3] == 0x7f)
      std::fprintf(stderr, "[wire] ack=%02x seq=%02x xor=%02x%02x\n", reply[i + 6], reply[i + 7],
                   reply[i + 8], reply[i + 9]);
    std::fprintf(stderr, "[wire] frame dest=%02x src=%02x type=%02x size=%zu checksum=OK\n",
                 reply[i + 1], reply[i + 2], reply[i + 3], len);
    i += len;
  }
  std::fprintf(stderr, "[wire] done sent=%u bytes=%zu good=%u\n", sent, reply.size(), good);
  if (upload) {
    if (sent != 16 || good != 16 || reply.size() != 160 || acks.size() != 16) return 7;
    for (unsigned i = 0; i < 16; ++i)
      if (acks[i] != i) return 7;
    std::fprintf(stderr,
                 "[wire] PASS 4096 bytes in 16 frames, ARM compared uploaded RAM with fixture\n");
  } else if (page) {
    if (sent != 16 || good != 16 || reply.size() != 4256 ||
        !std::equal(expected.begin(), expected.end(), received.begin(), received.end()))
      return 7;
    std::fprintf(stderr, "[wire] PASS 4096 bytes in 16 frames, exact fixture match\n");
  }
  if (damage && (sent != 10 || good != 9 || reply.size() != 90 ||
                 acks != std::vector<unsigned>{0, 2, 3, 4, 5, 6, 7, 0, 1}))
    return 8;
  close(slave);
  close(master);
  return WIFEXITED(status) ? WEXITSTATUS(status) : 6;
}
