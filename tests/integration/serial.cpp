// Linux developer check. Talks to the compiled CLI through a fresh PTY.
// Compile the actual DCT3/2 command parser with simulated pins and an in-memory
// NOR. The test never takes a device path or enumerates the USB bus.
#include "core.hpp"
#include "../native/reset_phone.hpp"
#include <family_images.h>
#include <station_images.h>
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <iostream>
#include <fstream>
#include <cstdio>
#include <poll.h>
#include <pty.h>
#include <sstream>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

namespace {
using namespace dct3;
using std::string;
using std::to_string;
using esp_timer_handle_t = int;
constexpr unsigned ESP_OK = 0, CHARGER = 21, WHITE = 18;
constexpr size_t PAGE = Page, JOB_BYTES = 4128;
uint8_t request[16 + 6 * JOB_BYTES + 32], bootConfig = 0x65;
uint32_t t0 = 0;
bool manualStart = false, batchSucceeded = false, powered = false, timer = false, locked = false;
int master = -1;
Bytes image(2 * MiB);
const Model* eeBoard = nullptr;
const char* installedProduct = nullptr;
const Model* norBoard = &modelOf("8210");
const Chip* norChip = &chipOf("008988c2");
bool omitWiring = false;
uint32_t injectedStatus = 0;
Bytes serialImage;
unsigned eeWrites = 0;
bool badEeHash = false, badEeRead = false;
unsigned transientEeErrors = 0, failedEeReads = 0;
std::vector<Batch> expected;
unsigned sent = 0, reads = 0, starts = 0, keys = 0;
bool corrupt = false, legacy = false;
bool loseReply = false;
unsigned offsToContinue = 0, missedStarts = 0, busyPins = 0, suppliedStarts = 0;
bool rejectedStart = false, expectDark = false, staleCobba = false;
bool busyAfterOff = false;
pid_t cancelAtArm = -1;
bool holdKey = false;
Bytes suppliedBt2;
void ready(short events) {
  pollfd target{master, events, 0};
  require(poll(&target, 1, 12000) > 0 && (target.revents & events),
          "Virtual UART disconnected or timed out");
}
struct {
  void send(View data) {
    while (!data.empty()) {
      ready(POLLOUT);
      auto n = ::write(master, data.data(), std::min<size_t>(data.size(), 307));
      require(n > 0, "PTY write failed");
      data = data.subspan(size_t(n));
    }
  }
  void write(const uint8_t* data, size_t size) { send(View(data, size)); }
  void println(const string& text = {}) {
    string line = text + "\r\n";
    send(View(reinterpret_cast<const uint8_t*>(line.data()), line.size()));
    if (text == "ARMED button" && cancelAtArm > 0) {
      usleep(80000);
      require(kill(cancelAtArm, SIGINT) == 0, "Cannot cancel manual prompt");
      cancelAtArm = -1;
    }
  }
  template <typename... Args>
  void printf(string fmt, Args... args) {
    // Arduino's unsigned long is the same width as its uint32_t.
    for (std::string_view s : {"%lu", "%04lx", "%06lx", "%08lx"}) {
      size_t at = 0;
      while ((at = fmt.find(s, at)) != string::npos) fmt.erase(at + s.size() - 2, 1);
    }
    if (omitWiring && fmt.starts_with("RESIDENT ")) {
      const auto pos = fmt.find(" a21inv=");
      if (pos != string::npos) fmt.replace(pos, string::npos, "\n");
    }
    char line[512];
    int n = std::snprintf(line, sizeof line, fmt.c_str(), args...);
    require(n >= 0 && size_t(n) < sizeof line, "PTY output overflow");
    write(reinterpret_cast<const uint8_t*>(line), size_t(n));
  }
  int available() {
    int n = 0;
    require(ioctl(master, FIONREAD, &n) == 0, "PTY status failed");
    return n;
  }
  size_t read(uint8_t* dest, size_t count) {
    ready(POLLIN);
    auto n = ::read(master, dest, std::min<size_t>(count, 113));
    require(n > 0, "PTY read failed");
    return size_t(n);
  }
  string command() {
    string text;
    while (text.size() < 144) {
      uint8_t c;
      read(&c, 1);
      if (c == '\n') return text;
      text += char(c);
    }
    throw Error("Overlong serial command");
  }
} Serial;

uint32_t millis() {
  using namespace std::chrono;
  return uint32_t(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}
uint32_t micros() {
  static uint32_t t;
  return t += 1000;
}
void delay(unsigned n) {
  if (n == 1 && !timer) usleep(1000);
}
uint32_t pins() {
  if (!busyPins) return 0;
  --busyPins;
  return 6;
}
void clearTrace() {}
void clk(bool high) { locked = !high; }
void releaseBus() { locked = false; }
bool tx() {
  if (timer || holdKey) return false;
  ++keys;
  return true;
}
bool gpio_get_level(int pin) {
  require(pin == CHARGER, "Relay pin");
  return powered;
}
void gpio_set_level(int pin, int value) {
  require(pin == CHARGER, "Relay pin");
  if (value) {
    require(!manualStart && timer && locked, "Unsafe automatic start");
    ++starts;
  }
  powered = value;
}
void gpio_pullup_dis(int pin) { require(pin == WHITE, "Unexpected pin"); }
int esp_timer_start_once(int, uint32_t limit) {
  require(!timer && limit == 26000000, "Invalid timer");
  timer = true;
  return ESP_OK;
}
void esp_timer_stop(int) { timer = false; }
uint32_t bigEndian(const uint8_t* p) { return be(View(p, 4)); }
int mbedtls_sha256(const uint8_t* p, size_t n, uint8_t* out, int mode) {
  auto digest = sha(View(p, n));
  if (eeBoard && badEeHash) digest[0] ^= 1;
  std::copy(digest.begin(), digest.end(), out);
  return mode;
}

void readPages(uint32_t start, unsigned pages, unsigned half, unsigned gap, uint32_t id,
               const uint8_t* code, size_t size, uint32_t lcd) {
  require(locked && timer && powered != manualStart && bootConfig == (eeBoard ? eeBoard->config : norBoard->config), "Boot sequencing");
  if (!(eeBoard ? eeBoard : norBoard)->board.chargerStart)
    require(manualStart && !powered, "Unexpected charger start on the 6090");
  rejectedStart = missedStarts != 0;
  if (rejectedStart) {
    --missedStarts;
    Serial.println("BOOT ack=0 length=0 received=0 ready=0 errors=0 id=");
    return;
  }
  Bytes bt(46);
  bt[0] = 0x90;
  bt[1] = (eeBoard ? eeBoard : norBoard)->board.earlyHpi ? 0x23 : 0xa1;
  bt[2] = image[0];
  bt[3] = eeBoard ? eeBoard->config : image[1];
  for (unsigned i = 0; i < 4; ++i) bt[37 + i] = uint8_t(norChip->id >> (24 - 8 * i));
  if (eeBoard) {
    // A NOR without any writer mapping must not prevent serial access.
    bt[38] = 0x1f;
    bt[39] = 0x00;
    bt[40] = 0xa0;
  }
  bt.back() = 255;
  if (eeBoard) {
    auto tag = string("V P5.23\n12-12-00\n") +
               (installedProduct ? installedProduct : eeBoard->product) + "\n(c) NMP.";
    bt.insert(bt.begin() + 36, tag.begin(), tag.end());
  }
  for (size_t i = 1; i + 1 < bt.size(); ++i) bt.back() -= bt[i];
  Serial.println("BOOT ack=46001 length=46900 received=210000 ready=213000 errors=0 id=" +
                 encode(bt));
  if (!id) return;
  require(id == 0x008988c2 && lcd && code == lcdClassic2 && size == sizeof lcdClassic2,
          "Expected 8210 LCD loader");
  require((half == 10 && gap == 20) || (half == 9 && gap == 18), "Unexpected timing");
  ++reads;
  Serial.println("ALGO magic=44523334 errors=0 time=600000");
  for (unsigned i = 0; i < pages; ++i) {
    const uint32_t a = start + i * Page;
    auto part = View(image).subspan(a - Base, Page);
    Serial.println("PAGE " + hex(a) + " " + hex(crc(part) ^ unsigned(corrupt), 8) + " " +
                   to_string(1200000 + i * 800000));
    Serial.send(part);
  }
}
void handleBatch(size_t count, const uint8_t* code, uint32_t id, uint32_t lcd) {
  require(id == 0x008988c2 && lcd && code == lcdWriterFor(modelOf("8210"), 0x008988c2) && sent < expected.size(),
          "Unexpected writer upload");
  const auto& batch = expected.at(sent++);
  identical(batch.encode(), View(request, count));
  Serial.println("ACCEPTED ack=46001 ready=213000");
  executeOffline(image, chipOf("008988C2"), batch);
  // The RAM loader finished its first erase and page rebuild, but the
  // bridge did not receive the reply. The host must not assume success.
  if (loseReply && sent == 3) {
    require(batch.jobs.front().op == Op::Erase || batch.jobs.front().op == Op::EraseBlind,
            "Expected erase before lost reply");
    batchSucceeded = false;
    Serial.println("FAIL reply sent=700000 finished=1200000");
    return;
  }
  Bytes reply;
  for (auto n : {0x43335231u, bigEndian(request + 12), batch.jobs.back().address, 0u,
                 batch.jobs.back().after})
    add32(reply, n);
  add32(reply, crc(reply));
  Serial.println("C3 sent=700000 finished=1200000 result=" + encode(reply));
  batchSucceeded = true;
}
#define DCT3_STATION 1
#include "family_protocol.h"
#include "resident_stub.hpp"
#include "resident_protocol.h"
#undef DCT3_STATION

enum class CloseFault { None, ChargerOff, WrongOperation, StillPowered };
CloseFault closeFault = CloseFault::None;
void serve(pid_t child, int stopAtBatch) {
  for (;;) {
    auto line = Serial.command();
    if (stopAtBatch >= 0 && sent == unsigned(stopAtBatch) &&
        (line.starts_with("v3 job ") || line.starts_with("v3 jobz "))) {
      require(kill(child, SIGINT) == 0, "Cannot signal the private test process");
      stopAtBatch = -1;
    }
    if (line == "status")
      Serial.println("STATE status ms=116 gpio21=0 mbus=0 white=0 blue=0");
    else if (line == "caps")
      Serial.println(string("CAPS DCT3/2 DR33 charger button chain DR34F") +
                     (legacy ? "" : " RS01"));
    else if (!legacy && line == "bt2 default")
      Serial.println("BT2 DEFAULT 956");
    else if (line.starts_with("bt2 load ")) {
      require(line.substr(9) == hex(crc(suppliedBt2), 8) && suppliedBt2.size() == 956 &&
                  !timer && !locked && !powered, "Invalid supplied loader request");
      Serial.println("BT2 READY 956");
      Bytes bytes(suppliedBt2.size());
      for (size_t at = 0; at < bytes.size();)
        at += Serial.read(bytes.data() + at, bytes.size() - at);
      identical(suppliedBt2, bytes);
      ++suppliedStarts;
      Serial.println("BT2 LOADED 956");
    } else if (line.starts_with("pup timing ")) {
      unsigned setup = 0, low = 0, high = 0;
      char extra = 0;
      require(sscanf(line.c_str() + 11, "%u %u %u %c", &setup, &low, &high, &extra) == 3 &&
                  setup >= 1 && setup <= 40 && low >= 1 && low <= 40 && high >= 1 && high <= 40,
              "Bad resident payload timing");
      pupPaySetup = uint8_t(setup);
      pupPayLow = uint8_t(low);
      pupPayHigh = uint8_t(high);
      Serial.println("PUP timing " + std::to_string(setup) + " " + std::to_string(low) + " " +
                     std::to_string(high));
      require(timer && locked && powered != manualStart, "Timing changed outside resident");
      continue;
    }
    else if (line.starts_with("pup read ")) {
      unsigned low = 0, high = 0, gap = 0;
      char extra = 0;
      require(sscanf(line.c_str() + 9, "%u %u %u %c", &low, &high, &gap, &extra) == 3 &&
                  low >= 1 && low <= 24 && high >= 1 && high <= 24 && gap <= 40,
              "Bad resident read timing");
      pupReadLow = uint8_t(low);
      pupReadHigh = uint8_t(high);
      pupReadGap = uint8_t(gap);
      Serial.println("PUP read " + std::to_string(low) + " " + std::to_string(high) + " " +
                     std::to_string(gap));
      require(timer && locked && powered != manualStart, "Read timing changed outside resident");
      continue;
    }
    else if (line == "off") {
      abortResident(0);
      clearPlan();
      require(!powered && !timer && !manualStart && !locked, "Pins active after OFF");
      Serial.println("STATE off ms=0 gpio21=0 mbus=0 white=0 blue=0");
      if (offsToContinue) {
        --offsToContinue;
        if (busyAfterOff) busyPins = 3;
        continue;
      }
      return;
    } else if (!legacy && line.starts_with("v3 ")) {
      if (line == "v3 close powerdown" && closeFault != CloseFault::None) {
        const string op = closeFault == CloseFault::WrongOperation ? "52454144" : "504f5745";
        Serial.println("FAIL rs_send seq=1 op=" + op +
                       " value=00000000 bits=192 first_bit=0 first_low=1 errors=192"
                       " pins=0 active=1 clk=0/1 rx=0/0");
        if (closeFault == CloseFault::StillPowered) Serial.println("DONE gpio21=1 rest=0");
      }
      runResident(line.c_str() + 3, 0);
      if (residentActive()) {
        require(timer && locked && powered != manualStart, "Lost power during operation");
        continue;
      }
    } else if (line.starts_with("v2 "))
      runFamily(line.c_str() + 3, 0);
    else
      throw Error("Unexpected PTY request " + line);
    require(!powered && !timer && !manualStart && !locked,
            "Pins still active at a command boundary");
  }
}
// Optional Win64 check. Use an explicitly selected, disposable test
// prefix. Refuse an existing port mapping and clean up only our symlink.
fs::path winePrefix;
bool usbOnly = false;
struct GuestPort {
  fs::path mapping;
  string tty;
  explicit GuestPort(const char* path) : tty(path) {
    if (winePrefix.empty()) return;
    mapping = winePrefix / "dosdevices/com247";
    fs::create_symlink(tty, mapping);
  }
  ~GuestPort() {
    std::error_code ec;
    if (!mapping.empty() && fs::read_symlink(mapping, ec) == tty && !ec) fs::remove(mapping, ec);
  }
};
void invoke(const fs::path& dir, const string& name, std::vector<string> args, bool success,
            int stopAtBatch = -1, const std::function<void(pid_t)>& service = {}) {
  int slave = -1;
  char tty[128] = {};
  require(
      openpty(&master, &slave, tty, nullptr, nullptr) == 0 && string(tty).starts_with("/dev/pts/"),
      "Cannot allocate private PTY");
  GuestPort port(tty);
  if (winePrefix.empty())
    args.insert(args.begin(), usbOnly ? "dist/cli/dct3" : "dist/linux/dct3");
  else
    args.insert(args.begin(), {"wine64", usbOnly ? "dist/cli/dct3.exe" : "dist/windows/dct3.exe"});
  args.insert(args.end(), {"--model", eeBoard ? eeBoard->name : norBoard->name, "--port",
                           winePrefix.empty() ? tty : "COM247"});
  if (!eeBoard && norBoard != &modelOf(norBoard->name)) {
    args.insert(args.end(), {"--flash-mib", std::to_string(norBoard->mib)});
    if (norBoard->mib == 4)
      args.insert(args.end(), {"--a21", norBoard->invertedA21() ? "inverted" : "direct"});
  }
  std::vector<char*> argv;
  for (auto& a : args) argv.push_back(a.data());
  argv.push_back(nullptr);
  const auto child = fork();
  require(child >= 0, "Cannot create test process");
  if (!child) {
    close(master);
    close(slave);
    const int fd = open((dir / (name + ".log")).c_str(), O_CREAT | O_EXCL | O_WRONLY, 0600);
    if (fd < 0 || dup2(fd, STDOUT_FILENO) < 0 || dup2(fd, STDERR_FILENO) < 0) _exit(126);
    close(fd);
    alarm(180);
    execvp(argv[0], argv.data());
    _exit(127);
  }
  try {
    if (holdKey) cancelAtArm = child;
    if (service) service(child);
    else serve(child, stopAtBatch);
  } catch (...) {
    kill(child, SIGKILL);
    waitpid(child, nullptr, 0);
    close(slave);
    close(master);
    throw;
  }
  close(slave);
  // A service session ends with a final station reply. Dropping the PTY
  // master here can discard that line before the client has consumed it.
  if (!service) close(master);
  int status = 0;
  const auto waited = waitpid(child, &status, 0);
  if (service) {
    const auto extra = Serial.available();
    close(master);
    require(!extra, "Unexpected station command after service finished");
  }
  require(waited == child && WIFEXITED(status) &&
              WEXITSTATUS(status) == (stopAtBatch >= 0 || holdKey ? 130 : success ? 0 : 1),
          "Unexpected CLI result. See " + pathText(dir / (name + ".log")));
  std::cout << "PASS " << name << " on a private PTY" << std::endl;
}
// Wine helpers can inherit the console and append diagnostics after waitpid.
// Read the bytes present when the CLI exited. Images and write journals still
// go through readFile, which rejects any change during a read.
string consoleOutput(const fs::path& path) {
  const auto size = fs::file_size(path);
  require(size && size <= 32 * MiB, "Invalid test log size");
  string text(size, '\0');
  std::ifstream in(path, std::ios::binary);
  require(bool(in.read(text.data(), std::streamsize(size))), "Short test log " + pathText(path));
  return text;
}
void runResetTests(const fs::path& dir) {
  using reset_test::Scenario;
  for (bool fb : {false, true}) {
    const string bus = fb ? "fbus" : "mbus";
    const string tag = fb ? "FBUS" : "MBUS";
    norBoard = &modelOf(fb ? "3395" : "3410");
    norChip = &chipOf("00898896");
    const auto saved = reset_test::settingsImage(*norBoard, fb ? 0x60c : 0x644);
    image = saved;
    image[norBoard->settings - Base + 3] = 0xf0;  // unfinished rotation
    auto runService = [&](reset_test::Phone& phone, pid_t child, bool relay) {
      require(Serial.command() == bus + (relay ? " open charger" : " open"), "Wrong reset bus");
      Serial.println(tag + (relay ? " OPEN gpio21=1" : " OPEN gpio21=0"));
      unsigned holds = 0;
      for (;;) {
        auto line = Serial.command();
        require(line.starts_with(bus + " "), "Unexpected station command during reset");
        std::istringstream in(line.substr(bus.size() + 1));
        string op, data;
        in >> op;
        Bytes reply;
        if (op == "xact") {
          in >> data;
          phone.write(decode(data));
          reply = std::exchange(phone.pending, {});
        } else if (op == "read") {
          unsigned ms = 0;
          in >> ms;
          if (!phone.resets) {
            if (!fb && ms == 20) reply = mbusFrame(0xff, 0, 0xd0, Bytes{1}, 1);
          } else if (!phone.sentReport) {
            if (phone.scenario == Scenario::Disconnect) {
              Serial.println("ERR disconnected");
              return;
            }
            reply = phone.read(ms);
          } else {
            require(relay && phone.ackedReport && ms == 100 && ++holds <= 5,
                    "Bad power hold after reset");
            if (holds == 3) {
              image = saved;
              require(kill(child, SIGINT) == 0, "Cannot request operator release");
              usleep(20000);
            }
          }
        } else if (op == "close") {
          require(phone.ackedReport && (phone.scenario == Scenario::Rejected || !relay || holds >= 3),
                  "Settings interrupted by close");
          if (!relay && phone.scenario == Scenario::Delayed) image = saved;
          Serial.println(tag + " CLOSED gpio21=0");
          return;
        } else throw Error("Unexpected reset command");
        Serial.println(tag + (reply.empty() ? "" : " " + encode(reply)));
      }
    };
    auto attempt = [&](const string& label, Scenario scenario) {
      reset_test::Phone phone(fb, scenario);
      // SIGINT is a native console event. Under Wine exercise the fitted
      // battery path for the successful reset, and a relay for failures.
      const bool relay = winePrefix.empty() || scenario != Scenario::Delayed;
      invoke(dir, bus + label,
             {"service", "--bus", bus, "--power", relay ? "dual-relay" : "button",
              "--imei", phone.identity.imei15}, scenario == Scenario::Delayed, -1,
             [&](pid_t child) { runService(phone, child, relay); });
      auto output = consoleOutput(dir / (bus + label + ".log"));
      require(phone.resets == 1 && phone.writes == 3 &&
                  output.find("settings reset sent") != string::npos,
              "Settings reset missing or identity write replayed");
      return output;
    };
    {
      const auto lost = attempt("-disconnected", Scenario::Disconnect);
      require(lost.find("Persistence unconfirmed") != string::npos &&
                  lost.find("No power-off command sent") != string::npos,
              "Missing CLI power warning after disconnect");
      const auto blocked = dir / (bus + "-blocked");
      invoke(dir, bus + "-still-on", {"backup", "--power", "dual-relay", "-o", pathText(blocked)},
             false, -1, [&](pid_t) {
               require(Serial.command() == "status", "Backup failed to check the current supply");
               Serial.println("STATE status ms=116 gpio21=1 mbus=0 white=0 blue=0");
             });
      require(!fs::exists(blocked), "Backup continued while the station held power");
    }
    require(attempt("-rejected", Scenario::Rejected).find("FF/65") != string::npos,
            "CLI ignored the phone's rejection");
    auto output = attempt("-reset", Scenario::Delayed);
    const auto base = dir / (bus + "-saved");
    auto checkPair = [&](const fs::path& out, const string& name, const string& expected) {
      const auto store = dir / (name + "-library");
      invoke(dir, name, {"backup", "--power", "dual-relay", "--store", pathText(store),
                          "-o", pathText(out)}, true);
      const auto snapshots = store / "boards/00123456/snapshots";
      const auto meta = consoleOutput(fs::directory_iterator(snapshots)->path());
      require(meta.find("settings_readback") != string::npos && meta.find(expected) != string::npos,
              "Incorrect settings warning in the handset library");
    };
    checkPair(base, bus + "-backup", "matched");
    identical(saved, readFile(base / "A.fls"));
    identical(saved, readFile(base / "B.fls"));
    require(output.find("Persistence has not been verified") != string::npos,
            "CLI failed to distinguish handset reply from persistence");
    require(consoleOutput(dir / (bus + "-backup.log")).find("Verified storage readback") != string::npos,
            "Missing independent storage check");
    image[norBoard->settings - Base + 3] = 0xf0;
    checkPair(dir / (bus + "-interrupted"), bus + "-partial", "incomplete");
    require(consoleOutput(dir / (bus + "-partial.log")).find("WARNING   Backup saved") != string::npos,
            "No warning about matching reads captured during rotation");
  }
}

void checkRecordedPair(const fs::path& store) {
  // No --cobba or previous library. RS01 reports 00123456 in the bootstrap.
  const auto snapshots = store / "boards/00123456/snapshots";
  require(fs::is_directory(snapshots) && !fs::is_empty(snapshots) &&
              fs::is_empty(store / "recovery") && fs::is_empty(store / "library/backup"),
          "First backup was not filed under the detected handset");
}
void runEepromTests(const fs::path& dir) {
  image[0] = 0x20;
  for (const auto& name : {"5110", "6090", "6110", "6150", "8810"}) {
    eeBoard = &modelOf(name);
    serialImage.resize(eeBoard->board.i2c.bytes());
    for (unsigned i = 0; i < serialImage.size(); ++i) serialImage[i] = uint8_t(i * 17 + (i >> 7));
    const auto original = serialImage;
    const auto before = eeWrites;
    const string prefix = string(name) + "-";
    auto file = [&](const string& s) { return pathText(dir / (prefix + s)); };
    if (eeBoard->apiRecovery()) {
      invoke(dir, prefix + "api-backup",
             {"eeprom", "backup", "--internal-ram", "-o", file("api")}, true);
      require(readFile(dir / (prefix + "api") / "A.bin") == original &&
                  readFile(dir / (prefix + "api") / "B.bin") == original && eeWrites == before,
              "Internal EEPROM reads changed the chip");
      invoke(dir, prefix + "api-verify",
             {"eeprom", "verify", "--internal-ram", file("api")}, true);
    }
    invoke(dir, prefix + "backup",
           {"eeprom", "backup", "--store", file("library"), "-o", file("pair")}, true);
    checkRecordedPair(dir / (prefix + "library"));
    require(readFile(dir / (prefix + "pair") / "A.bin") == original &&
                readFile(dir / (prefix + "pair") / "B.bin") == original, "Bad EEPROM pair");
    if (name == std::string_view("6110")) {
      installedProduct = "NSE-1";
      invoke(dir, prefix + "cross-flashed",
             {"eeprom", "verify", "--power", "relay-only", file("pair")}, true);
      installedProduct = nullptr;
      require(eeWrites == before && serialImage == original, "A firmware label changed I2C selection");
      transientEeErrors = 2;
      const auto failures = failedEeReads;
      invoke(dir, prefix + "retry-read", {"eeprom", "verify", file("pair")}, true);
      require(!transientEeErrors && failedEeReads == failures + 2 && eeWrites == before &&
                  serialImage == original, "Did not recover an EEPROM read in place");
    }
    invoke(dir, prefix + "verify", {"eeprom", "verify", file("pair")}, true);
    serialImage.back() ^= 0x25;
    const auto old = serialImage;
    auto restore = [&](const string& s, bool success) {
      invoke(dir, prefix + s, {"eeprom", "restore", file("pair"), "--confirm", hash(original),
                              "--overwrite-eeprom", "-o", file(s)}, success);
    };
    auto refresh = [&](const string& s, bool success) {
      invoke(dir, prefix + s, {"eeprom", "refresh", file("pair"), "--confirm", hash(original),
                              "--overwrite-eeprom", "-o", file(s)}, success);
    };
    refresh("different", false);
    auto apiRefreshPair = [&](const string& s, bool success) {
      invoke(dir, prefix + s, {"eeprom", "refresh", "--internal-ram", file("api"),
                               "--confirm", hash(original), "--overwrite-eeprom", "-o", file(s)}, success);
    };
    if (eeBoard->apiRecovery()) apiRefreshPair("api-different", false);
    require(eeWrites == before && serialImage == old, "Refresh accepted different data");
    if (name == std::string_view("5110")) {
      badEeHash = true;
      restore("bad-hash", false);
      badEeHash = false;
      badEeRead = true;
      const auto failures = failedEeReads;
      invoke(dir, prefix + "corrupt", {"eeprom", "read", "-o", file("bad.bin")}, false);
      badEeRead = false;
      require(failedEeReads == failures + 3, "Persistent read corruption exceeded the retry limit");
      require(!fs::exists(file("bad.bin")) && eeWrites == before && serialImage == old,
              "Failed EEPROM transfer wrote data");
    }
    restore("restore", true);
    const auto saved = dir / (prefix + "restore");
    require(serialImage == original && readFile(saved / "readback.bin") == original &&
                readFile(saved / "A.bin") == old && readFile(saved / "B.bin") == old &&
                eeWrites == before + original.size() / 128, "EEPROM preimages or readback differ");
    refresh("refresh", true);
    require(serialImage == original && readFile(dir / (prefix + "refresh") / "readback.bin") == original &&
                eeWrites == before + 2 * original.size() / 128, "Incomplete EEPROM refresh");
    if (eeBoard->apiRecovery()) {
      apiRefreshPair("api-refresh", true);
      const auto path = dir / (prefix + "api-refresh");
      require(serialImage == original && readFile(path / "readback.bin") == original &&
                  readFile(path / "A.bin") == original && readFile(path / "B.bin") == original &&
                  eeWrites == before + 3 * original.size() / 128,
              "Internal RAM refresh preimages, page count or readback differ");
    }
    if (name == std::string_view("6110")) {
      auto repaired = original;
      repaired[0x11f] ^= 0x12;
      saveNew(file("repaired.bin"), repaired);
      const auto written = eeWrites;
      auto guarded = [&](const string& output, const string& source, bool success) {
        invoke(dir, prefix + output,
               {"eeprom", "restore", file("repaired.bin"), "--base", file(source),
                "--confirm", hash(repaired), "--overwrite-eeprom", "-o", file(output)}, success);
      };
      staleCobba = true;
      guarded("wrong-phone", "pair", false);
      staleCobba = false;
      guarded("stale-base", "restore", false);
      require(eeWrites == written && serialImage == original && !fs::exists(file("wrong-phone")) &&
                  readFile(dir / (prefix + "stale-base") / "B.bin") == original,
              "Restore ignored a different phone or changed EEPROM contents");
      guarded("bound-repair", "pair", true);
      require(eeWrites == written + repaired.size() / 128 && serialImage == repaired &&
                  readFile(dir / (prefix + "bound-repair") / "readback.bin") == repaired,
              "Bound EEPROM repair failed");
    }
  }
}
void runMapTests(const fs::path& dir) {
  // Same top-boot IC and address range, two different A21 connections.
  // Exercise the real host, station packet checks and the simulated NOR.
  struct Case {
    const char* name;
    uint32_t top;
  };
  const Case boards[] = {{"6210", 0x5f0000}, {"6250", 0x5f0000}, {"5210", 0x3f0000},
                         {"3330", 0x3f0000}, {"3350", 0x3f0000}, {"3410", 0x5f0000},
                         {"5110", 0x2f0000}, {"6090", 0x3f0000},
                         {"8210@4D", 0x3f0000}, {"8210@4I", 0x5f0000}};
  for (auto [name, top] : boards) {
    norBoard = &flashProfile(name);
    const auto& m = *norBoard;
    norChip = &chipOf(m.mib == 1 ? "00898892" : m.mib == 2 ? "00B00068" :
                      std::string_view(m.name) == "8210" ? "008988C4" : "00898896");
    const string prefix = string(name) + "-";
    auto path = [&](const string& s) { return pathText(dir / (prefix + s)); };
    image.assign(m.size(), 0xff);
    for (uint32_t pos = 0; pos < image.size(); pos += Param) {
      for (unsigned i = 0; i < 32; ++i) image[pos + i] = uint8_t((pos >> (13 + (i % 8))) + i);
    }
    image[0] = 0x20;
    image[1] = m.config;
    const auto original = image;
    saveNew(dir / (prefix + "original.fls"), original);
    auto target = image;
    target[m.size() / 2 - 0xedcc] = 0x35;
    target[m.size() - 0x2db8] = 0x2b;
    saveNew(dir / (prefix + "full.fls"), target);
    auto restore = [&](const string& label, bool success) {
      sent = 0;
      const unsigned previousStarts = starts, previousKeys = keys;
      std::vector<string> args{"write", "--fast", "--scope", "full", "--overwrite-eeprom", "--base",
                               path("original.fls"), "--custom", "--verify", "--confirm",
                               hash(target), "-o", path(label + ".fls"), path("full.fls")};
      invoke(dir, prefix + label, args, success);
      require(starts == previousStarts + unsigned(m.board.chargerStart) &&
                  keys == previousKeys + unsigned(!m.board.chargerStart),
              "Unexpected relay or manual start count for " + label);
      if (!success) {
        identical(image, original);
        require(!fs::exists(dir / (prefix + label + ".fls")), "Result saved after a refusal");
      }
    };
    expected.clear();
    const auto plan = fastPlan(m, *norChip, target, Scope::Full, 0, 0, true);
    require(plan.sectors.size() == m.size() / Main + 7 && plan.sectors.back().start == Base,
            "Full restore sector count or order");
    for (const auto& s : plan.sectors) {
      const bool small = s.start >= top && s.start < top + Main;
      require(s.size == (small ? Param : Main), "Physical erase map differs from schematic");
      for (const auto& batch : s.batches) expected.push_back(batch);
    }
    if (prefix == "6090-") {
      // Let the real station parse the ID. A known name alone never permits a write.
      const auto* supported = norChip;
      const auto loads = serviceLoads;
      auto unknown = *supported;
      unknown.id = 0x00b00069;
      norChip = &unknown;
      restore("unknown-id", false);
      norChip = &chipOf("00B000EA");
      restore("read-only", false);
      norChip = &chipOf("00898892");
      restore("wrong-size", false);
      require(!sent && serviceLoads == loads, "Loaded a service for an ineligible 6090 write");
      require(consoleOutput(path("unknown-id.log")).find("Unknown flash ID 00B00069") != string::npos &&
                  consoleOutput(path("read-only.log")).find("No station writer for 00B000EA") != string::npos &&
                  consoleOutput(path("wrong-size.log")).find("Flash capacity differs") != string::npos,
              "Wrong explanation for a rejected 6090 write");
      norChip = supported;
    }
    if (prefix == "6210-") {
      omitWiring = true;
      restore("old-station", false);
      require(!sent, "Sent a packet to an older station with incompatible wiring");
      omitWiring = false;
      for (const auto status : {0x1a8u, 0x198u, 0x1a2u, 0x192u, 2u, 3u, 6u, 7u, 8u, 9u}) {
        injectedStatus = status;
        const auto cause = "refused-" + hex(status, 3);
        restore(cause, false);
        const auto report = consoleOutput(dir / (prefix + cause + ".log"));
        require(sent == 1 && report.find("Handset status 0x" + hex(status, 3)) != string::npos &&
                    report.find("retrying") == string::npos, "Repeated a rejected operation");
      }
      injectedStatus = 0;
    }
    const auto& counter = m.compressed() ? readzCalls : reads;
    const auto pages = counter;
    restore("restore", true);
    require(sent == expected.size() && counter - pages == m.size() / Page, "Incomplete mapped restore");
    identical(image, target);
    identical(readFile(dir / (prefix + "restore.fls")), target);
    if (prefix != "3330-" && prefix != "8210@4D-") continue;
    // A real two-pass backup, cross-model program and readback through
    // both ends of RS01. A donor product never selects the power or LCD.
    invoke(dir, prefix + "backup", {"backup", "-o", path("base")}, true);
    const bool fitted = prefix == "8210@4D-";
    const string donor = fitted ? "NSM-4" : "NHM-5";
    const uint32_t ppm = fitted ? 0x490000 : 0x421ff9;
    const uint32_t end = fitted ? 0x580000 : 0x53fff7;
    auto proposed = image;
    const string tag = "V 5.31\n28-06-01\n" + donor + "\n";
    std::copy(tag.begin(), tag.end(), proposed.begin() + 0x100);
    const string header = string("PPM\0", 4) + tag;
    std::copy(header.begin(), header.end(), proposed.begin() + (ppm - Base));
    proposed[ppm - Base + 40] = 'A';
    proposed[end - Base - 1] = 0x27;
    auto donorBytes = proposed;
    donorBytes[end - Base] ^= 0x81;
    saveNew(dir / (prefix + "donor.fls"), donorBytes);
    auto final = proposed;
    // A live change in the custom tail must survive the write.
    image[end - Base + 1] ^= 0x70;
    final[end - Base + 1] = image[end - Base + 1];
    expected = {probeBatch(image, Base, 1), probeBatch(image, Base, 6)};
    const auto scoped = dct3::plan(*norChip, image, final, m.settings, 0, m.flashMap());
    for (const auto& sector : scoped.sectors)
      for (const auto& batch : sector.batches) expected.push_back(batch);
    sent = 0;
    invoke(dir, prefix + "cross",
           {"write", "--base", path("base"), "--ppm-start", hex(ppm), "--program-end",
            hex(end - 1), "--confirm", hash(proposed), "-o", path("cross.fls"),
            path("donor.fls")}, true);
    require(sent == expected.size() && consoleOutput(dir / (prefix + "cross.log")).find(donor)
                                           != string::npos,
            "Cross-model warning or requested flash batches missing");
    identical(image, final);
    identical(readFile(dir / (prefix + "cross.fls")), final);
    if (!fitted) continue;

    // No Base is available for the surrounding bytes. A short, aligned PPM
    // covers one whole sector. Read the chip and verify exactly that sector.
    Bytes patch(Main, 0xff);
    patch[0] = 0x49;
    patch.back() = 0x82;
    saveNew(dir / (prefix + "patch.bin"), patch);
    Bytes planImage(m.size(), 0xff);
    std::copy(patch.begin(), patch.end(), planImage.begin() + (ppm - Base));
    std::copy(patch.begin(), patch.end(), final.begin() + (ppm - Base));
    const auto partial = fastPlan(m, *norChip, planImage, Scope::Ppm, ppm, ppm + Main);
    expected.clear();
    for (const auto& sector : partial.sectors)
      for (const auto& batch : sector.batches) expected.push_back(batch);
    sent = 0;
    invoke(dir, prefix + "short",
           {"write", "--fast", "--verify", "--scope", "ppm", "--ppm-start", hex(ppm),
            "--program-end", hex(end - 1), "--custom", "--confirm", hash(planImage), "-o",
            path("short.fls"), path("patch.bin")}, true);
    identical(image, final);
    identical(readFile(dir / (prefix + "short.fls")), final);
    const auto log = consoleOutput(dir / (prefix + "short.fls.write.log"));
    require(sent == expected.size() && partial.sectors.size() == 1 &&
                log.find("verified-sector " + hex(ppm)) != string::npos &&
                log.find("readback " + hash(final)) != string::npos &&
                log.find("verified " + hash(planImage)) == string::npos,
            "Unwritten bytes were erased or treated as verified");
  }
}

void runButtonTests(const fs::path& dir) {
  auto log = [&](const string& name) {
    return consoleOutput(dir / (name + ".log"));
  };
  // A missed ROM handshake can leave a phone running from its battery.
  // Releasing the bus must precede the next user prompt and boot attempt.
  busyAfterOff = true;
  missedStarts = offsToContinue = 1;
  suppliedBt2.assign(956, 0x5a);
  saveNew(dir / "test.bt2", suppliedBt2);
  invoke(dir, "button-rearm", {"id", "--power", "button", "--bt2",
                               pathText(dir / "test.bt2")}, true);
  const auto messages = log("button-rearm");
  const auto waiting = messages.find("WAIT - switch");
  require(!starts && keys == 2 && !offsToContinue && !busyPins && suppliedStarts == 2 &&
              messages.find("No ROM acknowledgement") < waiting && waiting != string::npos &&
              messages.find("ARMED -", waiting) != string::npos, "Manual restart sequence");
  keys = 0;
  missedStarts = 3;
  offsToContinue = 2;
  invoke(dir, "button-limit", {"id", "--power", "button"}, false);
  require(!starts && keys == 3 && !offsToContinue && !missedStarts,
          "Manual start retries were not bounded");
  keys = 0;
  if (winePrefix.empty()) {
    holdKey = true;
    invoke(dir, "button-cancel", {"id", "--power", "button"}, false);
    holdKey = false;
    require(!starts && !keys && log("button-cancel").find("Stopped at a transaction boundary") !=
                                  string::npos, "Cancellation did not disarm button mode");
  }
  auto slice = [&](const string& label, bool success) {
    invoke(dir, label,
           {"read", "--power", "button", "--start", "200000", "--end", "201fff",
            "-o", pathText(dir / (label + ".fls"))}, success);
  };
  badReadAt = reads + readzCalls;
  offsToContinue = 1;
  slice("button-resume", true);
  identical(readFile(dir / "button-resume.fls"), View(image).first(2 * Page));
  require(!starts && keys == 2 && !offsToContinue && log("button-resume").find("WAIT - switch") !=
                                                       string::npos, "Missing manual read retry");
  keys = 0;
  badReadAt = reads + readzCalls;
  offsToContinue = 1;
  staleCobba = true;
  slice("button-swap", false);
  require(!starts && keys == 2 && !offsToContinue && !fs::exists(dir / "button-swap.fls") &&
              log("button-swap").find("COBBA identity changed") != string::npos,
          "Manual recovery accepted a different phone");
  staleCobba = busyAfterOff = false;
  badReadAt = ~0u;
  expectDark = true;
  invoke(dir, "button-dark", {"read", "--power", "button", "--no-lcd", "--start", "200000",
                              "--end", "200fff", "-o", pathText(dir / "dark.fls")}, true);
  expectDark = false;
  require(!starts && keys == 3, "Manual recovery energized a charger relay");
  keys = reads = readzCalls = 0;
}

// Reproduce the final vector-sector transfer of a small custom program.
// Use generated bytes so no handset backup or third-party image is needed.
void runPayloadRetries(const fs::path& dir) {
  norChip = &chipOf("00B00048");
  const auto& board = *norBoard;
  Bytes program(5 * Main);
  uint32_t state = 3;
  for (auto& b : program) {
    state = state * 1664525u + 1013904223u;
    b = uint8_t(state >> 24);
  }
  program[0] = 0x20;
  program[1] = board.config;
  program[0xc6b7] = 5;
  // This replay fixture intentionally erases the rest of the program area.
  // A short Custom file only covers the bytes it actually contains.
  program.resize(board.preserve() - Base, 0xff);
  saveNew(dir / "payload.fls", program);
  Bytes target(board.size(), 0xff);
  std::copy(program.begin(), program.end(), target.begin());
  const auto plan = fastPlan(board, *norChip, target, Scope::Program);
  using Timings = std::vector<std::array<unsigned, 3>>;
  auto test = [&](const string& name, PinFault fault, const Timings& wanted) {
    pinFault = fault;
    const bool manual = name == "override", framed = name == "compressed";
    const auto before = starts, pages = reads + readzCalls;
    const auto label = "late-rise-" + name;
    const auto output = dir / (label + ".fls");
    std::vector<string> args{"write", "--fast", "--custom", "--no-verify", "--lcd",
                             "--scope", "program", "--confirm", hash(target), "-o",
                             pathText(output), pathText(dir / "payload.fls")};
    if (manual) args.insert(args.end(), {"--pup-timing", "11,5,4"});
    if (!framed) args.push_back("--no-compress-write");
    expected.clear();
    for (const auto& sec : plan.sectors) {
      retryFromBatch = expected.size();
      for (const auto& batch : sec.batches) expected.push_back(batch);
    }
    sent = setupCalls = 0;
    // The first replay may also fail. Never speed back up when the
    // earlier batches in a sector pass, or advance past the slow preset.
    const auto failures = unsigned(wanted.size() - 1);
    retryTimings.clear();
    offsToContinue = pinFailures = failures;
    const auto original = image;
    const bool swap = name == "swap";
    staleCobba = swap;
    invoke(dir, label, args, !swap);
    staleCobba = false;
    const auto log = consoleOutput(dir / (label + ".fls.write.log"));
    require(starts == before + 1 + failures && !offsToContinue && !pinFailures &&
                reads + readzCalls == pages && !fs::exists(output), "Bad payload retry sequence");
    if (swap) {
      require(!sent && log.find("COBBA identity changed") != string::npos &&
                  log.find("complete ") == string::npos, "Replayed a sector on another phone");
      return;
    }
    require(sent == 3 && sent == expected.size() && setupCalls == (framed ? 2u : 0u),
            "Wrong sector replay or compression setup");
    if (fault == PinFault::DelayedReport)
      require(log.find("value=000050b0 bits=49344 first_bit=47354 ") != string::npos,
              "Missing legacy 2 KiB boundary diagnostic");
    require(log.find("retry 1 at 38 from 36 FAIL rs_send ") != string::npos &&
                (framed || log.find("first_bit=47354 ") != string::npos) &&
                (log.find("8/1/2 -> 13/6/3") != string::npos) == (!manual && fault != PinFault::Clock) &&
                (log.find("13/6/3 -> 16/8/6") != string::npos) == (failures > 1) &&
                log.find("complete " + hash(target)) != string::npos, "Bad payload retry journal");
    retryTimings.push_back({pupPaySetup, pupPayLow, pupPayHigh});
    require(retryTimings == wanted, "Bad PUP timing on sector replay");
    const auto end = board.preserve() - Base;
    identical(View(target).first(end), View(image).first(end));
    identical(View(original).subspan(end), View(image).subspan(end));
  };
  test("swap", PinFault::LateRise, {{8, 1, 2}, {13, 6, 3}});
  test("raw", PinFault::LateRise, {{8, 1, 2}, {13, 6, 3}, {16, 8, 6}, {16, 8, 6}});
  test("older-station", PinFault::DelayedReport, {{8, 1, 2}, {13, 6, 3}});
  test("compressed", PinFault::LateRise, {{8, 1, 2}, {13, 6, 3}});
  test("override", PinFault::LateRise, {{11, 5, 4}, {11, 5, 4}});
  test("clock", PinFault::Clock, {{8, 1, 2}, {8, 1, 2}});
}
void runTests(const fs::path& dir, bool full, bool recovery) {
  for (unsigned i = 0; i < image.size(); ++i) image[i] = uint8_t((i * 19u) ^ (i >> 11) ^ (i >> 19));
  image[0] = 0x20;
  image[1] = 0x65;
  auto path = [&](const string& name) { return pathText(dir / name); };
  legacy = true;
  invoke(dir, "legacy-no-multiple-presses",
         {"read", "--power", "button", "--start", "200000", "--end", "200fff", "-o",
          path("older.fls")},
         false);
  require(!keys && !starts && !fs::exists(dir / "older.fls"),
          "Old firmware started a multi-press read");
  invoke(dir, "legacy-id", {"id", "--power", "button"}, true);
  require(keys == 1 && !starts, "Old firmware single-press ID");
  keys = 0;
  legacy = false;
  if (recovery) {
    closeFault = CloseFault::ChargerOff;
    invoke(dir, "id-relay-off", {"id"}, true);
    closeFault = CloseFault::WrongOperation;
    invoke(dir, "id-wrong-operation", {"id"}, false);
    closeFault = CloseFault::StillPowered;
    invoke(dir, "id-not-idle", {"id"}, false);
    closeFault = CloseFault::None;
    require(starts == 3 && !keys, "Unexpected additional start during shutdown");
    starts = 0;
  }
  if (recovery || !full) runButtonTests(dir);
  invoke(dir, "read",
         {"read", "--power", "button", "--start", "200FF9", "--end", "201080", "-o",
          path("slice.fls")},
         true);
  identical(View(image).subspan(0xff9, 0x88), readFile(dir / "slice.fls"));
  require(keys == 1 && !starts && reads == 0 && readzCalls == 2,
          "Expected two default LZ4 pages from a single press");
  corrupt = true;
  invoke(dir, "bad-crc", {"read", "--no-compress-read", "--start", "200000", "--end", "200FFF", "-o", path("bad.fls")},
         false);
  require(!fs::exists(dir / "bad.fls") && starts == 1, "CRC rejection");
  corrupt = false;
  if (!full) return;
  invoke(dir, "backup",
         {"backup", "--power", "button", "--store", path("library"), "-o", path("before")},
         true);
  checkRecordedPair(dir / "library");
  require(starts == 1 && keys == 2, "Manual backup start count");
  identical(image, readFile(dir / "before/A.fls"));
  identical(image, readFile(dir / "before/B.fls"));
  if (recovery) {
    // Reject a page partway through a later segment. The discarded attempt
    // must leave no PAGE rows, and pass B continues the reopened session.
    const auto before = starts;
    badReadAt = reads + readzCalls + 28;
    // A real battery-out 8210 sometimes misses RS01 ready on the first restart.
    failReadyAtStart = before + 2;
    offsToContinue = 2;
    invoke(dir, "backup-reopen", {"backup", "-o", path("reopened")}, true);
    failReadyAtStart = ~0u;
    require(starts == before + 3 && !offsToContinue, "Backup did not use its second retry");
    identical(image, readFile(dir / "reopened/A.fls"));
    identical(image, readFile(dir / "reopened/B.fls"));
    const auto a = readFile(dir / "reopened/A.audit");
    const auto log = string(a.begin(), a.end());
    require(log.find("\nREOPEN 46001 213000 1\nSEG 218000 24 2 25\n") != string::npos,
            "Missing evidence for restarted read segment");
    starts = before;
    badReadAt = ~0u;
  }
  Bytes patch(19, 255), target = image;
  patch[10] = 0x42;
  std::copy(patch.begin(), patch.end(), target.begin() + 0xfff9);
  saveNew(dir / "patch.bin", patch);
  expected = {probeBatch(image, Base, 1), probeBatch(image, Base, 6)};
  auto changes = plan(chipOf("008988C2"), image, target, 0x3d0000);
  require(changes.eraseCount == 2, "Expected both sides of the sector boundary to erase");
  for (const auto& sector : changes.sectors)
    for (const auto& batch : sector.batches) expected.push_back(batch);
  auto write = [&](const string& label, const string& name, bool success) {
    invoke(dir, label,
           {"write", "--power", recovery ? "charger" : "button", "--base", path("before"),
            "--scope", "raw", "--start", "20FFF9", "--confirm", hash(target), "-o", path(name),
            path("patch.bin")},
           success);
  };
  if (recovery) {
    auto logged = [&](const string& file, const string& phrase) {
      if (!file.ends_with(".write.log"))
        return consoleOutput(dir / file).find(phrase) != string::npos;
      const auto data = readFile(dir / file);
      return string(data.begin(), data.end()).find(phrase) != string::npos;
    };
    Bytes partial = image;
    executeOffline(partial, chipOf("008988C2"), expected.at(2));
    loseReply = true;
    write("lost-reply", "interrupted.fls", false);
    loseReply = false;
    require(sent == 3 && !fs::exists(dir / "interrupted.fls") &&
                logged("lost-reply.log", "FAIL rs_command") &&
                logged("interrupted.fls.write.log", "request 2 ") &&
                !logged("interrupted.fls.write.log", "ok 2") &&
                !logged("interrupted.fls.write.log", "complete "),
            "Lost ACK was not recorded as an interrupted operation");
    identical(partial, image);
    sent = 0;
    image[0x180000] ^= 1;
    write("unrelated", "wrong.fls", false);
    require(!sent && !fs::exists(dir / "wrong.fls") && !fs::exists(dir / "wrong.fls.write.log") &&
                logged("unrelated.log",
                       "Live flash differs from the backup and every known resume point"),
            "Unrelated byte should prevent resume before any writer upload");
    image[0x180000] ^= 1;
    identical(partial, image);
    // An exact prefix must be replayed only in memory. Expect both
    // fresh probes, then the first outstanding batch without re-erasing.
    expected.erase(expected.begin() + 2);
    expected[0] = probeBatch(image, Base, 1);
    expected[1] = probeBatch(image, Base, 6);
  }
  write("write", "result.fls", true);
  require(keys == (recovery ? 2u : 3u) && starts == (recovery ? 4u : 1u),
          "Each command must use exactly one start");
  require(sent == expected.size(), "Missing writer jobs");
  identical(target, image);
  identical(target, readFile(dir / "result.fls"));
  if (!recovery) {
    // Program/raw writes preserve the handset settings. A live settings
    // partition may change between backup and write; keep the new settings
    // instead of rejecting the write or restoring the stale backup copy.
    const std::string driftBase = "before-settings-drift";
    invoke(dir, "backup-settings-drift",
           {"backup", "--power", "button", "-o", path(driftBase)}, true);
    const auto driftPair = readFile(dir / driftBase / "A.fls");
    Bytes driftPatch(19, 255);
    driftPatch[10] = 0x43;
    saveNew(dir / "drift-patch.bin", driftPatch);
    Bytes driftTarget = driftPair;
    std::copy(driftPatch.begin(), driftPatch.end(),
              driftTarget.begin() + (0x21FFF9 - Base));
    const auto driftDigest = hash(driftTarget);
    expected = {probeBatch(driftPair, Base, 1), probeBatch(driftPair, Base, 6)};
    auto driftPlan = plan(chipOf("008988C2"), driftPair, driftTarget,
                          modelOf("8210").settings, 0, modelOf("8210").flashMap(false));
    for (const auto& sector : driftPlan.sectors)
      for (const auto& batch : sector.batches) expected.push_back(batch);
    const size_t settingsOffset = modelOf("8210").settings - Base;
    image[settingsOffset] ^= 0x55;
    const auto liveSettings = Bytes(image.begin() + settingsOffset, image.end());
    sent = 0;
    invoke(dir, "write-settings-drift",
           {"write", "--power", "button", "--base", path(driftBase), "--scope", "raw",
            "--start", "21FFF9", "--confirm", driftDigest, "-o",
            path("settings-drift.fls"), path("drift-patch.bin")},
           true);
    require(std::equal(liveSettings.begin(), liveSettings.end(),
                       image.begin() + settingsOffset) &&
                std::equal(driftPatch.begin(), driftPatch.end(),
                           image.begin() + (0x21FFF9 - Base)) &&
                readFile(dir / "settings-drift.fls") == image,
            "Program write did not preserve live settings drift");
    const auto driftLog = consoleOutput(dir / "write-settings-drift.log");
    require(driftLog.find("Live EEPROM changed since backup") != std::string::npos,
            "Settings-drift program write did not report preserved EEPROM");

    // A full target identical to Base would roll back the newer settings.
    // A digest alone cannot authorize that replacement.
    const auto beforeRefusal = image;
    sent = 0;
    invoke(dir, "write-unapproved-drift",
           {"write", "--power", "button", "--custom", "--base", path(driftBase),
            "--scope", "full", "--confirm", hash(driftPair), "-o",
            path("unapproved-drift.fls"), path(driftBase + "/A.fls")}, false);
    require(image == beforeRefusal && sent == 0 &&
                consoleOutput(dir / "write-unapproved-drift.log").find(
                    "Live EEPROM differs") != std::string::npos,
            "Unapproved full restore did not stop before replacing live settings");

    invoke(dir, "write-other-handset",
           {"write", "--power", "button", "--custom", "--base", path(driftBase),
            "--scope", "full", "--overwrite-eeprom", "--cobba", "deadcafe",
            "--confirm", hash(driftPair), "-o", path("other-handset.fls"),
            path(driftBase + "/A.fls")}, false);
    require(image == beforeRefusal && sent == 0 &&
                consoleOutput(dir / "write-other-handset.log").find(
                    "differs from the selected handset") != std::string::npos,
            "A valid cross-model donor disabled the physical handset check");

    // Full writes plan from the live read, so drifted sectors are rewritten
    // to the approved target instead of rejecting the full replacement.
    Bytes fullDriftTarget = image;
    fullDriftTarget[0x180000] ^= 0x66;
    fullDriftTarget[settingsOffset] ^= 0x33;
    saveNew(dir / "settings-drift-full-target.fls", fullDriftTarget);
    expected = {probeBatch(image, Base, 1), probeBatch(image, Base, 6)};
    auto fullDriftPlan = plan(chipOf("008988C2"), image, fullDriftTarget,
                              modelOf("8210").settings, 0, modelOf("8210").flashMap(false));
    for (const auto& sector : fullDriftPlan.sectors)
      for (const auto& batch : sector.batches) expected.push_back(batch);
    sent = 0;
    invoke(dir, "write-settings-drift-full",
           {"write", "--power", "button", "--custom", "--base", path(driftBase),
            "--scope", "full", "--overwrite-eeprom", "--confirm", hash(fullDriftTarget), "-o",
            path("settings-drift-full.fls"), path("settings-drift-full-target.fls")},
           true);
    require(image == fullDriftTarget &&
                readFile(dir / "settings-drift-full.fls") == fullDriftTarget,
            "Full write did not rewrite drifted settings against the live read");

    // EEPROM-only writes preserve a cross-flashed live program instead of
    // rejecting it against the stored Base backup.
    const std::string eepromBase = "before-eeprom-live-drift";
    invoke(dir, "backup-eeprom-live-drift",
           {"backup", "--power", "button", "-o", path(eepromBase)}, true);
    const auto eepromPairData = readFile(dir / eepromBase / "A.fls");
    Bytes eepromDesired = eepromPairData;
    eepromDesired[settingsOffset + 0x20] ^= 0x5a;
    saveNew(dir / "eeprom-desired.fls", eepromDesired);
    Bytes eepromLive = eepromPairData;
    eepromLive[0x180000] ^= 0x77;
    eepromLive[settingsOffset + 0x20] ^= 0x11;
    image = eepromLive;
    Bytes eepromFinal = eepromLive;
    eepromFinal[settingsOffset + 0x20] = eepromDesired[settingsOffset + 0x20];
    expected = {probeBatch(image, Base, 1), probeBatch(image, Base, 6)};
    auto eepromPlan = plan(chipOf("008988C2"), image, eepromFinal,
                           modelOf("8210").settings, 0, modelOf("8210").flashMap(false));
    for (const auto& sector : eepromPlan.sectors)
      for (const auto& batch : sector.batches) expected.push_back(batch);
    sent = 0;
    invoke(dir, "write-eeprom-live-drift",
           {"write", "--power", "button", "--base", path(eepromBase), "--scope", "eeprom",
            "--overwrite-eeprom", "--confirm", hash(eepromDesired), "-o",
            path("eeprom-live-drift.fls"), path("eeprom-desired.fls")},
           true);
    require(image == eepromFinal && readFile(dir / "eeprom-live-drift.fls") == eepromFinal,
            "EEPROM write did not preserve cross-flashed live program");
    require(consoleOutput(dir / "write-eeprom-live-drift.log").find(
                "preserving the current program for EEPROM write") != std::string::npos,
            "EEPROM live-program preservation was not reported");

    Bytes fastTarget = image;
    fastTarget[0x180000] ^= 0x5a;
    fastTarget[0x1d0000] ^= 0x01;
    saveNew(dir / "fast-target.fls", fastTarget);
    expected.clear();
    auto fastPlanData = fastPlan(modelOf("8210"), chipOf("008988C2"), fastTarget, Scope::Full);
    for (const auto& sec : fastPlanData.sectors)
      for (const auto& batch : sec.batches) expected.push_back(batch);
    sent = 0;
    const unsigned readsBefore = reads + readzCalls;
    invoke(dir, "write-fast",
           {"write", "--fast", "--custom", "--overwrite-eeprom", "--power", "button", "--scope",
            "full", "--confirm", hash(fastTarget), "-o", pathText(dir / "fast-result.fls"),
            pathText(dir / "fast-target.fls")},
           true);
    require(reads + readzCalls == readsBefore, "Fast write read flash back over the wire");
    require(sent == expected.size(), "Fast write missed batches");
    identical(fastTarget, image);
    require(!fs::exists(dir / "fast-result.fls"),
            "Fast write without --verify claimed a readback");
    auto fastLog = readFile(dir / "fast-result.fls.write.log");
    const std::string fastText(fastLog.begin(), fastLog.end());
    require(fastText.find("mode fast") != std::string::npos &&
                fastText.find("backup none") != std::string::npos &&
                fastText.find("complete " + hash(fastTarget)) != std::string::npos,
            "Fast write journal missing mode, backup marker or completion");

    Bytes verifyTarget = fastTarget;
    verifyTarget[0x190000] ^= 0x3c;
    saveNew(dir / "fast-verify-target.fls", verifyTarget);
    expected.clear();
    auto verifyPlan = fastPlan(modelOf("8210"), chipOf("008988C2"), verifyTarget, Scope::Full);
    for (const auto& sec : verifyPlan.sectors)
      for (const auto& batch : sec.batches) expected.push_back(batch);
    sent = 0;
    invoke(dir, "write-fast-verify",
           {"write", "--fast", "--verify", "--custom", "--overwrite-eeprom", "--power", "button",
            "--scope", "full", "--confirm", hash(verifyTarget), "-o",
            pathText(dir / "fast-verify-readback.fls"), pathText(dir / "fast-verify-target.fls")},
           true);
    require(sent == expected.size(), "Fast verify write missed batches");
    identical(verifyTarget, image);
    identical(verifyTarget, readFile(dir / "fast-verify-readback.fls"));
    require(fs::exists(dir / "fast-verify-readback.fls.audit"), "Fast verify missing audit");

    Bytes failTarget = verifyTarget;
    failTarget[0x1a0000] ^= 0x11;
    saveNew(dir / "fast-fail-target.fls", failTarget);
    expected.clear();
    auto failPlan = fastPlan(modelOf("8210"), chipOf("008988C2"), failTarget, Scope::Full);
    for (const auto& sec : failPlan.sectors)
      for (const auto& batch : sec.batches) expected.push_back(batch);
    sent = 0;
    loseReply = true;
    invoke(dir, "write-fast-fail",
           {"write", "--fast", "--custom", "--overwrite-eeprom", "--power", "button", "--scope",
            "full", "--confirm", hash(failTarget), "-o", pathText(dir / "fast-fail.fls"),
            pathText(dir / "fast-fail-target.fls")},
           false);
    loseReply = false;
    auto failLog = readFile(dir / "fast-fail.fls.write.log");
    const std::string failText(failLog.begin(), failLog.end());
    require(failText.find("failed ") != std::string::npos &&
                failText.find("recovery no-backup-image") != std::string::npos,
            "Fast failure without backup must log a recovery marker");
    auto failOut = consoleOutput(dir / "write-fast-fail.log");
    require(failOut.find("fast write failed without a backup image") != std::string::npos,
            "Fast failure without backup must report recovery guidance");

    // A transient reply failure must drop the charger and resume from the
    // failed sector's first batch after reopening the resident loader.
    Bytes retryTarget = target;
    retryTarget[0x170000] ^= 0x11;
    saveNew(dir / "fast-retry-target.fls", retryTarget);
    auto retryPlan = fastPlan(modelOf("8210"), chipOf("008988C2"), retryTarget, Scope::Full);
    std::vector<Batch> all;
    std::vector<size_t> resume;
    for (const auto& sec : retryPlan.sectors) {
      const size_t first = all.size();
      for (const auto& batch : sec.batches) {
        all.push_back(batch);
        resume.push_back(first);
      }
    }
    size_t failAt = 0;
    for (size_t i = 0; i < all.size(); ++i)
      if (resume[i] < i) {
        failAt = i;
        break;
      }
    require(failAt > 0, "Fast retry test needs a multi-batch sector");
    expected = all;
    if (winePrefix.empty()) {
      // Send SIGINT while the first batch in a multi-batch sector is on
      // the wire. Expect all bytes in that sector, then a clean stop.
      const auto first = resume[failAt];
      auto end = failAt + 1;
      while (end < all.size() && resume[end] == first) ++end;
      require(end < all.size(), "No sector after the stop test");
      auto partial = image;
      for (size_t i = 0; i < end; ++i) executeOffline(partial, *norChip, all[i]);
      sent = 0;
      invoke(dir, "write-fast-stop",
             {"write", "--fast", "--custom", "--overwrite-eeprom", "--power", "button",
              "--scope", "full", "--confirm", hash(retryTarget), "-o",
              pathText(dir / "fast-stop.fls"), pathText(dir / "fast-retry-target.fls")},
             false, int(first));
      identical(partial, image);
      const auto journal = readFile(dir / "fast-stop.fls.write.log");
      const string text(journal.begin(), journal.end());
      require(sent == end && text.find("retry ") == string::npos &&
                  text.find("Stopped at a transaction boundary") != string::npos,
              "Stop interrupted an erase unit or entered retry handling");
    }
    retryFromBatch = resume[failAt];
    failAtBatch = int(failAt);
    sent = 0;
    offsToContinue = 1;
    const unsigned beforeManual = keys, beforeRelay = starts;
    busyAfterOff = true;
    invoke(dir, "write-fast-retry",
           {"write", "--fast", "--custom", "--overwrite-eeprom", "--power", "button", "--scope",
            "full", "--confirm", hash(retryTarget), "-o", pathText(dir / "fast-retry.fls"),
            pathText(dir / "fast-retry-target.fls")},
           true);
    busyAfterOff = false;
    require(!offsToContinue && failAtBatch == -1 && keys == beforeManual + 2 &&
                starts == beforeRelay && !busyPins, "Fast retry did not reopen on button power");
    const auto report = consoleOutput(dir / "write-fast-retry.log");
    require(report.find("WAIT - switch") != string::npos &&
                report.find("dropping charger") == string::npos, "Wrong fast write power prompts");
    identical(retryTarget, image);
    auto retryLog = readFile(dir / "fast-retry.fls.write.log");
    const std::string retryText(retryLog.begin(), retryLog.end());
    require(retryText.find("retry 1 at ") != std::string::npos &&
                retryText.find("PUP write timing") == std::string::npos &&
                retryText.find("complete " + hash(retryTarget)) != std::string::npos,
            "Fast retry journal missing retry or completion");

    // Each completed batch advances the progress point. Transient failures
    // scattered across the operation must reset the per-point retry budget
    // instead of exhausting one global budget before a long flash completes.
    Bytes progressTarget = target;
    progressTarget[0x150000] ^= 0x77;
    saveNew(dir / "fast-retry-progress-target.fls", progressTarget);
    auto progressPlan =
        fastPlan(modelOf("8210"), chipOf("008988C2"), progressTarget, Scope::Full);
    std::vector<Batch> progressAll;
    std::vector<size_t> progressResume;
    for (const auto& sec : progressPlan.sectors) {
      const size_t first = progressAll.size();
      for (const auto& batch : sec.batches) {
        progressAll.push_back(batch);
        progressResume.push_back(first);
      }
    }
    injectedFailures.clear();
    unsigned sectorNumber = 0;
    for (size_t i = 0; i < progressAll.size();) {
      const size_t first = i;
      size_t end = i;
      while (end + 1 < progressAll.size() && progressResume[end + 1] == first) ++end;
      if ((sectorNumber++ % 3) == 0 && injectedFailures.size() < 12)
        injectedFailures.push_back(
            {progressAll[end].encode(), progressAll[first].encode()});
      i = end + 1;
    }
    require(injectedFailures.size() >= 10, "Progress retry test needs ten sectors");
    const size_t progressRetries = injectedFailures.size();
    expected = progressAll;
    sent = 0;
    offsToContinue = unsigned(progressRetries);
    invoke(dir, "write-fast-retry-progress",
           {"write", "--fast", "--custom", "--overwrite-eeprom", "--power", "button", "--scope",
            "full", "--confirm", hash(progressTarget), "-o",
            pathText(dir / "fast-retry-progress.fls"),
            pathText(dir / "fast-retry-progress-target.fls")},
           true);
    require(!offsToContinue && injectedFailures.empty(),
            "Progress retry did not recover at every forward progress point");
    identical(progressTarget, image);
    auto progressLog = readFile(dir / "fast-retry-progress.fls.write.log");
    const std::string progressText(progressLog.begin(), progressLog.end());
    size_t progressCount = 0;
    for (size_t at = progressText.find("retry 1 at "); at != std::string::npos;
         at = progressText.find("retry 1 at ", at + 1)) {
      ++progressCount;
    }
    require(progressCount == progressRetries &&
                progressText.find("complete " + hash(progressTarget)) != std::string::npos,
            "Progress retry journal missing per-point retries or completion");

    // Repeating the same failed batch without crossing the high-water mark
    // must still stop after the bounded eight retries.
    progressTarget[0x160000] ^= 0x5c;
    saveNew(dir / "fast-retry-stall-target.fls", progressTarget);
    auto stallPlan =
        fastPlan(modelOf("8210"), chipOf("008988C2"), progressTarget, Scope::Full);
    std::vector<Batch> stallAll;
    std::vector<size_t> stallResume;
    for (const auto& sec : stallPlan.sectors) {
      const size_t first = stallAll.size();
      for (const auto& batch : sec.batches) {
        stallAll.push_back(batch);
        stallResume.push_back(first);
      }
    }
    injectedFailures.clear();
    size_t stallAt = 0;
    while (stallAt < stallAll.size() && stallResume[stallAt] == stallAt) ++stallAt;
    require(stallAt > 0 && stallAt < stallAll.size(), "Stall test needs mid-sector batch");
    const Bytes stallBatch = stallAll[stallAt].encode();
    const Bytes stallSector = stallAll[stallResume[stallAt]].encode();
    for (int i = 0; i < 9; ++i)
      injectedFailures.push_back({stallBatch, stallSector});
    image = progressTarget;
    expected = stallAll;
    sent = 0;
    offsToContinue = 8;
    invoke(dir, "write-fast-retry-stall",
           {"write", "--fast", "--custom", "--overwrite-eeprom", "--power", "button", "--scope",
            "full", "--confirm", hash(progressTarget), "-o",
            pathText(dir / "fast-retry-stall.fls"),
            pathText(dir / "fast-retry-stall-target.fls")},
           false);
    require(!offsToContinue && injectedFailures.empty(),
            "Stall retry did not stop at the bounded retry limit");
    auto stallLog = readFile(dir / "fast-retry-stall.fls.write.log");
    const std::string stallText(stallLog.begin(), stallLog.end());
    require(stallText.find("retry 8 at ") != std::string::npos &&
                stallText.find("failed ") != std::string::npos,
            "Stall retry journal missing bounded failure");
    image = progressTarget;
    injectedFailures.clear();

    // Compressed resident read/write transport through the real ESP32
    // station parser and simulated RS01 handset.
    Bytes firstPage(image.begin(), image.begin() + Page);
    saveNew(dir / "compressed-page.fls", firstPage);
    reads = setupCalls = readzCalls = jobzCalls = 0;
    delayNextReadx = true;
    invoke(dir, "verify-compressed-read",
           {"verify", "--no-lcd", "--busc", "590f6520", "--ram-kib", "256",
            "--start", "200000",
            path("compressed-page.fls")},
           true);
    require(!delayNextReadx && reads == 0 && readzCalls == 1 && setupCalls == 1 &&
                xferSetupBusc == 0x590f6520u,
            "Compressed read did not use READX after BusC setup");
    reads = readzCalls = setupCalls = 0;
    invoke(dir, "verify-compress-fallback",
           {"verify", "--compress-read", "--ram-kib", "64", "--start", "200000",
            path("compressed-page.fls")},
           true);
    require(reads == 1 && readzCalls == 0 && setupCalls == 0,
            "Unsupported compressed read did not fall back to raw RS01");
    for (bool dropped : {false, true}) {
      const auto prior = starts;
      reads = setupCalls = readzCalls = 0;
      loseSetup = dropped;
      rejectSetup = !dropped;
      offsToContinue = unsigned(dropped);
      invoke(dir, dropped ? "verify-setup-interrupted" : "verify-setup-rejected",
             {"verify", "--start", "200000", path("compressed-page.fls")}, true);
      require(reads == 1 && !readzCalls && setupCalls == 1 && !offsToContinue &&
                  starts == prior + 1 + unsigned(dropped),
              "Unconfirmed SETUP did not fall back to raw on a valid loader");
      rejectSetup = false;
    }
    Bytes compressedTarget = image;
    compressedTarget[0x180000] ^= 0x2a;
    compressedTarget[0x1d0000] ^= 0x55;
    saveNew(dir / "compressed-target.fls", compressedTarget);
    expected.clear();
    auto compressedPlan =
        fastPlan(modelOf("8210"), chipOf("008988C2"), compressedTarget, Scope::Full);
    for (const auto& sec : compressedPlan.sectors)
      for (const auto& batch : sec.batches) expected.push_back(batch);
    sent = setupCalls = readzCalls = jobzCalls = 0;
    const unsigned readsBeforeZ = reads;
    invoke(dir, "write-fast-compressed",
           {"write", "--fast", "--verify", "--no-lcd",
            "--custom", "--overwrite-eeprom", "--scope", "full", "--confirm",
            hash(compressedTarget), "-o", path("compressed-result.fls"),
            path("compressed-target.fls")},
           true);
    require(setupCalls == 1 && jobzCalls == expected.size() && sent == expected.size() &&
                readzCalls > 0 && reads == readsBeforeZ,
            "Compressed fast write/readback did not use the framed paths");
    identical(compressedTarget, image);
    identical(compressedTarget, readFile(dir / "compressed-result.fls"));
    require(fs::exists(dir / "compressed-result.fls.audit"), "Compressed write missing audit");

    // A fast write that only requests compressed readback must program with
    // raw batches first and enable BusC/READX only when verification begins.
    Bytes readbackTarget = compressedTarget;
    readbackTarget[0x170000] ^= 0x42;
    saveNew(dir / "fast-compress-read-target.fls", readbackTarget);
    expected.clear();
    auto readbackPlan =
        fastPlan(modelOf("8210"), chipOf("008988C2"), readbackTarget, Scope::Full);
    for (const auto& sec : readbackPlan.sectors)
      for (const auto& batch : sec.batches) expected.push_back(batch);
    sent = setupCalls = readzCalls = jobzCalls = setupAfterSent = 0;
    invoke(dir, "write-fast-compress-read",
           {"write", "--fast", "--no-compress-write", "--verify", "--no-lcd", "--custom",
            "--overwrite-eeprom", "--scope", "full", "--confirm", hash(readbackTarget), "-o",
            path("fast-compress-read-result.fls"),
            path("fast-compress-read-target.fls")},
           true);
    require(setupCalls == 1 && setupAfterSent == expected.size() && jobzCalls == 0 &&
                readzCalls > 0 && sent == expected.size(),
            "Compressed readback setup ran before raw fast-write batches");
    identical(readbackTarget, image);
    identical(readbackTarget, readFile(dir / "fast-compress-read-result.fls"));
  }
  if (recovery) runPayloadRetries(dir);
  require(powerdowns > 0, "Write completion did not request CCONT powerdown");
  std::cout << "PASS simulated UART, " << keys << " button starts, " << starts << " relay starts, "
            << reads << " page reads, " << sent << " verified batches, SHA-256 " << hash(image)
            << std::endl;
}
}  // namespace
int main(int argc, char** argv) {
  try {
    umask(0077);
    bool full = false, recovery = false, serialOnly = false, maps = false, resets = false;
    for (int i = 1; i < argc; ++i) {
      if (string(argv[i]) == "--usb-only")
        usbOnly = true;
      else if (string(argv[i]) == "--maps")
        maps = true;
      else if (string(argv[i]) == "--service")
        resets = true;
      else if (string(argv[i]) == "--eeprom")
        serialOnly = true;
      else if (string(argv[i]) == "--full")
        full = true;
      else if (string(argv[i]) == "--recovery")
        full = recovery = true;
      else if (string(argv[i]) == "--wine") {
        const char* prefix = std::getenv("DCT3_TEST_WINEPREFIX");
        require(prefix && fs::path(prefix).is_absolute() &&
                    fs::is_directory(fs::path(prefix) / "dosdevices"),
                "Set DCT3_TEST_WINEPREFIX to a prepared, isolated Wine prefix");
        winePrefix = fs::canonical(prefix);
        require(setenv("WINEPREFIX", winePrefix.c_str(), 1) == 0, "Cannot select test prefix");
      } else
        throw Error(
            "Use --full for backup and write, --recovery to inject a lost reply, --maps for "
            "address mapping, --service for UI reset and backup, --eeprom for serial EEPROM, "
            "--usb-only for the smaller build "
            "or --wine for the Win64 CLI");
    }
    auto dir = fs::path("build/native") / ("pty-" + std::to_string(getpid()));
    require(fs::create_directories(dir), "Cannot create private test directory");
    std::cout << "Logs in " << dir << std::endl;
    if (resets)
      runResetTests(dir);
    else if (maps)
      runMapTests(dir);
    else if (serialOnly)
      runEepromTests(dir);
    else
      runTests(dir, full, recovery);
    fs::remove_all(dir);
  } catch (const std::exception& e) {
    std::cerr << e.what() << "\n";
    return 1;
  }
}
