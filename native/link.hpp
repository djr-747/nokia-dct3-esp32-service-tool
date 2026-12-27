#pragma once
#include "core.hpp"
#include "power.hpp"
#include "../firmware/handset/progress.h"
#include <memory>
#include <chrono>
namespace dct3 {
enum class ReadPass { Single, First, Second };
enum class PowerPrompt {
  None, SwitchOff, PressPower, StartingService, HoldingPower, SavingSettings, ReleaseAfterReset
};
struct Observer {
  std::function<void(const std::string&)> log;
  std::function<void(const std::string&, uint32_t, uint32_t)> progress;
  std::function<bool()> cancelled;
  std::function<void(PowerPrompt)> prompt{};
  // Closing the window or terminating a task must not authorize cutting a
  // switched handset supply after a settings reset.
  std::function<bool()> releasePower{};
  void powerPrompt(PowerPrompt state) const {
    if (prompt) prompt(state);
  }
  void say(const std::string& line) const {
    if (log) log(line);
  }
  void update(std::string label, uint32_t i, uint32_t n) const {
    if (progress) progress(label, i, n);
  }
  void readProgress(const std::string& label, uint32_t done, uint32_t total, ReadPass pass) const {
    if (pass == ReadPass::Single) return update(label, done, total);
    const bool second = pass == ReadPass::Second;
    update(label + (second ? " (pass 2 of 2)" : " (pass 1 of 2)"),
           (second ? total : 0) + done, 2 * total);
  }
  bool stopping() const { return cancelled && cancelled(); }
  void checkpoint() const { require(!stopping(), "Stopped at a transaction boundary"); }
};
struct Link {
  virtual ~Link() = default;
  virtual void write(View data) = 0;
  virtual Bytes read(size_t size, unsigned timeoutMs) = 0;
  virtual void pause(unsigned ms);
  virtual bool emulated() const { return false; }
  std::string line(unsigned timeoutMs = 4000, size_t limit = 512, const Observer* wait = nullptr);
  void command(std::string text);
};
std::string resolvePort(const std::string& name);
std::unique_ptr<Link> openPort(const std::string& name);
std::unique_ptr<Link> connectEmulator(const std::string& endpoint);
inline bool emulatorPort(std::string_view name) { return name.starts_with("emu:"); }
std::vector<std::string> ports();
struct Identity {
  uint8_t asic = 0;
  uint16_t config = 0;
  uint32_t chip = 0, second = 0;
  std::string product, version;
  std::string summary() const;
};
Identity decodeId(View frame);
enum class WriteVerification { None, LoaderCrc, WrittenSectors, Full };
struct StationState {
  std::string report;
  bool phoneActive;
};
StationState stationState(Link& link);
struct Request {
  const Model* model = nullptr;
  std::string port;
  std::string expectedCobba;  // Canonical lower-case hex when the operation targets a board.
  Power power = Power::BatteryRelay;
  fs::path directory, result;
  uint32_t start = 0, end = 0;
  bool overwrite = false, arbitrary = false, verifyFull = true;
  bool recovery = false;
  // Prefer LZ4 for NOR data in both directions. SETUP must still confirm
  // the station, BusC mapping and upper SRAM before any framed transfers.
  bool compressRead = true, compressWrite = true;
  bool internalRam = false;
  std::optional<uint32_t> busc;
  std::optional<uint16_t> ramKib;
  std::optional<bool> lcd;
  // Optional caller-supplied BT2 loader, used only with a physical station.
  Bytes bt2;
  // Optional bench overrides. Explicit payload timing stays fixed across retries.
  struct Timing {
    unsigned low, high, gap;
  };
  struct PayloadTiming {
    unsigned setup, low, high;
  };
  std::optional<Timing> readTiming;
  std::optional<Timing> replyTiming;
  std::optional<PayloadTiming> pupTiming;
};
struct Pair {
  const Model* model;
  const Chip* chip;
  Bytes data;
  bool emulated = false;
  uint8_t asic = 0;
  SettingsReadback settings = SettingsReadback::Unmapped;
};
Pair readPair(const fs::path& dir);
void auditReadback(const fs::path& file, const Pair& original);
struct Session {
  Link& link;
  Request request;
  Observer obs;
  bool modern = false, station = false;
  Identity id;
  Session(Link& link, Request request, Observer obs);
  ~Session();
  Session(const Session&) = delete;
  Session& operator=(const Session&) = delete;
  Identity identify();
  void finish();
  void pulse(unsigned ms);
  void resume();
  Bytes capture(uint32_t start, uint32_t end, bool reverse = false,
                const std::string& label = "Reading", LcdStage stage = LCD_READ);
  SettingsReadback backup();
  std::string openEeprom(bool restore, bool refresh);
  Bytes readEeprom(const std::string& label, ReadPass pass = ReadPass::Single);
  void writeEeprom(View image, const std::string& approval, bool refresh);
  std::array<uint8_t, 4> cobba();
  std::string connectedCobba() const { return haveCobba ? encode(cobbaIdentity) : std::string(); }
  // Return the final image digest, including live partitions retained by the selected scope.
  std::string restore(const Pair& pair, View target, Scope scope, const std::string& approval,
                      bool preflight, uint32_t refresh = 0,
                      const std::function<void(View, View)>& beforeWrite = {},
                      ProgramBounds bounds = {});
  WriteVerification fastWrite(View desired, Scope scope, uint32_t start, uint32_t end,
                              const std::string& approval, const fs::path& backupPath = {},
                              const std::optional<Digest>& backupDigest = {});

 private:
  std::string message(unsigned timeout = 4000);
  Identity boot(const std::string& s);
  const Chip& device(bool writing = false);
  Bytes segment(uint32_t start, unsigned count, bool fast, uint32_t progress = 0);
  bool hasLcd = false, familyLcd = false;
  bool supportsResident = false, resident = false, phoneActive = false;
  uint32_t sequence = 0, romAck = 0, bootReady = 0;
  void beginResident(bool writing, bool eeprom = false, bool refresh = false);
  void selectBt2();
  void openResident(bool writing, bool eeprom, bool refresh);
  enum class NorTransfer { Read, Write, ReadWrite };
  const Chip& prepareTransfer(NorTransfer transfer);
  void restartResident(NorTransfer transfer);
  bool residentWriter = false;
  unsigned payloadStep = 0;
  std::string slowPayloadOnRetry(const std::string& report);
  bool eepromMode = false;
  void kept(unsigned count);
  unsigned segmentPages(bool reverse) const;
  void beginAudit(bool reverse);
  std::string saveReadback(View desired, std::span<const Sector> written = {});
  uint32_t lcdTag(LcdStage stage, unsigned done, unsigned end, unsigned total,
                  unsigned units) const;
  std::string prefix() const;
  std::string transcript;
  void evidence(const std::string& s);
  void sendJob(unsigned index, const Batch& b, const Digest& next, uint32_t progress,
               unsigned shown = ~0u);
  void dropResident();
  void prepareRelayStart();
  bool ensureTransfer();
  bool xferSupported = false, xferTried = false, xferReady = false;
  uint32_t xferBusc = 0, xferRamKib = 0;
  uint64_t xferReadRaw = 0, xferReadWire = 0, xferWriteRaw = 0, xferWriteWire = 0;
  bool firstStart = true;
  void prepareStart();
  std::string emuStatus();
  Identity emuBoot();
  Bytes emuLoad(View code, unsigned expected);
  Bytes emuRead(uint32_t a, unsigned count, uint32_t progress, bool compressed = false);
  void emuJob(unsigned index, const Batch& batch, uint32_t progress, bool compressed = false);
  Bytes emuExchange(uint32_t command, View input = {}, uint32_t expected = 0);
  uint32_t emuAsic = 0, emuChip = 0, guestAck = 0, guestReady = 0;
  std::array<uint8_t, 4> cobbaIdentity{};
  bool haveCobba = false;
};
std::string now();
}  // namespace dct3
