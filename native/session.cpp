#include "link.hpp"
#include "service.hpp"
#include "power.hpp"
#include <algorithm>
#include <array>
#include <map>
#include <sstream>
#include <iomanip>
namespace dct3 {
namespace {
using std::to_string;
struct StartError : Error {
  using Error::Error;
};
using Fields = std::map<std::string, std::string>;
Fields fields(const std::string& report, std::string prefix) {
  require(report.starts_with(prefix + " "), "Expected " + prefix + " from ESP32");
  std::istringstream in(report.substr(prefix.size() + 1));
  Fields result;
  std::string item;
  while (in >> item) {
    auto i = item.find('=');
    require(i != std::string::npos && i > 0 &&
                result.emplace(item.substr(0, i), item.substr(i + 1)).second,
            "Bad ESP32 fields");
  }
  return result;
}
const std::string& field(const Fields& f, const std::string& name) {
  auto it = f.find(name);
  require(it != f.end(), "ESP32 omitted " + name);
  return it->second;
}
uint32_t get(const Fields& f, const std::string& name, int radix = 10) {
  return number(field(f, name), radix);
}
constexpr auto Done = "DONE gpio21=0 rest=0";
bool fastC3(const Request& r, const Identity& id) {
  const auto* part = findChip(id.chip);
  return r.model && r.model->board.link == LinkPreset::FastC3 && id.asic == 0xa1 && part &&
         part->mib == r.model->mib && part->family == Family::C3 && !part->bottom;
}
Request::Timing residentReadTiming(const Request& r, const Identity& id, bool compressed) {
  if (r.readTiming) return *r.readTiming;
  if (r.internalRam || (r.model && r.model->board.link == LinkPreset::Slow)) return {16, 16, 30};
  if (fastC3(r, id))
    return compressed ? Request::Timing{4, 4, 4} : Request::Timing{6, 6, 12};
  // Conservative cycle-accurate timings for boards not swept on this bench.
  return compressed ? Request::Timing{6, 6, 12} : Request::Timing{10, 10, 20};
}
Request::Timing residentReplyTiming(const Request& r, const Identity& id) {
  // Reply words arrive through separate ARM send_buffer calls. Keep a larger
  // turnaround window than the single-call page payload stream needs.
  if (r.replyTiming) return *r.replyTiming;
  if (fastC3(r, id))
    return {6, 6, 40};
  return {16, 16, 30};
}
// Setup, clock low and clock high in microseconds. Slow boards and EEPROM
// start at the conservative end. Only automatic fast NOR writes step down.
constexpr std::array<Request::PayloadTiming, 3> PayloadTimings{{{8, 1, 2}, {13, 6, 3}, {16, 8, 6}}};
std::string timingText(Request::PayloadTiming t, char sep) {
  return to_string(t.setup) + sep + to_string(t.low) + sep + to_string(t.high);
}
void sameDevice(const Identity& a, const Identity& b) {
  // BT2 returns the first two bytes of the current flash, which can change
  // during the last erase. They do not identify the physical device.
  require(a.asic == b.asic && a.chip == b.chip && a.second == b.second,
          "Handset identity changed during transaction");
}
enum class Capture { First, Second, Readback };
std::string auditCapture(const fs::path& path, View bytes, const Model& m, const Chip& c,
                         Capture pass, bool emulated) {
  const bool reverse = pass != Capture::First;
  const auto data = readFile(path);
  std::istringstream s(std::string(data.begin(), data.end()));
  std::string type, model, chip, power, digest;
  unsigned direction = 0, count = 0, auditChunk = 0;
  require(
      bool(s >> type >> model >> chip >> power >> direction) &&
          (emulated ? type == "DCT3-EMU-READ/2" || type == "DCT3-EMU-READ/3"
                    : type == "DCT3-READ/2" || type == "DCT3-READ/3" || type == "DCT3-READ/4") &&
          model == profileKey(m) && chip == hex(c.id, 8) &&
          (emulated ? power == "guest" : power == "charger" || power == "button") &&
          direction == unsigned(reverse),
      "Invalid backup header");
  if (type == "DCT3-EMU-READ/3" || type == "DCT3-READ/4")
    require(bool(s >> auditChunk) && auditChunk >= 1 && auditChunk <= 32,
            "Invalid backup segment size");
  const bool resumable = type == "DCT3-READ/4";
  const bool rs01 = resumable || type == "DCT3-READ/3";
  uint32_t sequence = 0, ack = 0, ready = 0;
  std::string opened;
  const auto boundary = [&] {
    return power + " " + to_string(ack) + " " + to_string(ready) +
           (resumable ? " " + to_string(sequence) : "");
  };
  if (rs01) {
    const uint32_t pageSequence = reverse ? m.size() / Page : 0u;
    require(bool(s >> type >> ack >> ready >> sequence) && type == "OPEN" && ack > 0 &&
                ack < ready && ready < 26000000 &&
                (pass == Capture::Readback ? sequence <= 32768u - m.size() / Page :
                 resumable ? sequence <= pageSequence + 1u :
                             sequence == pageSequence || sequence == pageSequence + 1u),
            "Bad resident backup handshake");
    opened = boundary();
  }
  std::vector<bool> seen(m.size() / Page);
  unsigned segments = 0;
  uint32_t block = 0, left = 0;
  unsigned restarts = 0;
  while (s >> type) {
    if (type == "REOPEN") {
      require(resumable && !left && ++restarts <= 2 &&
                  bool(s >> ack >> ready >> sequence) && ack > 0 && ack < ready &&
                  ready < 26000000 && sequence <= 1,
              "Invalid resident restart");
    } else if (type == "SEG") {
      std::string address;
      uint32_t n, first, last;
      require(!left && bool(s >> address >> n >> first >> last) &&
                  (rs01 ? first == sequence + 1 && last == sequence + n
                        : first > 0 && first < last && last < 26000000),
              "Invalid backup handshake or command sequence");
      restarts = 0;
      sequence += n;
      block = number(address, 16);
      const uint32_t chunk = auditChunk ? auditChunk : (reverse ? 25u : 24u);
      const auto segmentCount = (m.size() / Page + chunk - 1) / chunk;
      require(segments < segmentCount, "Too many segments");
      uint32_t start = Base + Page * chunk * (reverse ? segmentCount - 1 - segments : segments);
      require(block == start && n == std::min(chunk, (m.end() - start) / Page),
              "Unexpected backup segment");
      left = n;
      ++segments;
    } else if (type == "PAGE") {
      std::string address, check;
      require(left && bool(s >> address >> check >> digest), "Bad page evidence");
      uint32_t a = number(address, 16);
      require(a == block && a >= Base && a < m.end() && a % Page == 0 && !seen[(a - Base) / Page],
              "Duplicate or missed page");
      auto page = bytes.subspan(a - Base, Page);
      require(number(check, 16) == crc(page) && digest == hash(page), "Corrupt page at " + address);
      seen[(a - Base) / Page] = true;
      ++count;
      --left;
      block += Page;
    } else if (type == "END") {
      require(!left && !restarts && count == m.size() / Page && bool(s >> digest) &&
                  digest == hash(bytes) && !(s >> type),
              "Backup is incomplete or has changed");
      // B starts in the session that completed A, even after a retry.
      return resumable && !reverse ? boundary() : opened;
    } else
      throw Error("Invalid backup evidence row");
  }
  throw Error("Missing backup trailer");
}
}  // namespace
Identity decodeId(View f) {
  require(f.size() >= 46 && f.size() <= 146 && f[0] == 0x90 && f[1] != 0 && f[1] != 0xff &&
              f[f.size() - 10] == 0,
          "Invalid BT2 frame");
  uint8_t sum = 0;
  for (uint8_t b : f.subspan(1)) sum += b;
  auto payload = f.subspan(36, f.size() - 46);
  require(sum == 255 && std::find(payload.begin(), payload.end(), 0) == payload.end(),
          "BT2 checksum or terminator error");
  Identity id{f[1], uint16_t(be(f, 2, 2)), be(f, f.size() - 9), be(f, f.size() - 5), {}, {}};
  require(id.chip != 0 && id.chip != 0xffffffffu, "Blank flash identifier");
  const auto tags = markers(payload);
  if (!tags.empty()) {
    id.version = tags.front().version;
    id.product = tags.front().product;
  }
  return id;
}
std::string Identity::summary() const {
  auto c = findChip(chip);
  auto detail = product.empty() ? std::string("No product string") : product + " v" + version;
  return "ASIC " + hex(asic, 2) + "  Header " + hex(config, 4) + "  ID " + hex(chip, 8) + "  " +
         (c ? c->name : "Unknown chip") + (second ? " + " + hex(second, 8) : "") + "  " + detail;
}

Session::Session(Link& l, Request r, Observer o)
    : link(l), request(std::move(r)), obs(std::move(o)) {
  if (link.emulated()) {
    obs.say(emuStatus());
    require(request.bt2.empty(), "--bt2 applies only to a physical station ESP32");
    modern = true;
    station = true;
    hasLcd = familyLcd = true;
    return;
  }
  auto state = stationState(link);
  obs.say(state.report);
  phoneActive = state.phoneActive;
  link.command("caps");
  auto caps = link.line();
  if (caps.ends_with(" RS01")) {
    caps.resize(caps.size() - 5);
    supportsResident = true;
  }
  if (caps.ends_with(" DR34F")) {
    hasLcd = familyLcd = true;
    caps.resize(caps.size() - 6);
  } else if (caps.ends_with(" DR34")) {
    hasLcd = true;
    caps.resize(caps.size() - 5);
  }
  if (caps == "CAPS DCT3/2 DR33 charger button chain") {
    modern = true;
    station = true;
  } else if (caps == "CAPS DCT3/2 DR33 charger button reader")
    modern = true;
  else
    require(caps.starts_with("ERR use: status | pulse 100..10000 | off | probe | map | read"),
            "Unrecognised ESP32 interface");
  require(!request.internalRam || supportsResident, "Update the bridge for internal RAM recovery");
  selectBt2();
  obs.say(station  ? "DCT3 station"
          : modern ? "DCT3 reader (read only)"
                   : "Legacy DR32 reader. Use 8210 + charger.");
  if (supportsResident) obs.say("RS01  One start per operation unless recovery is needed");
}
void Session::selectBt2() {
  if (!request.bt2.empty()) {
    require(station && supportsResident && !link.emulated(),
            "--bt2 requires the current physical station ESP32 firmware");
    const auto checksum = crc(request.bt2);
    link.command("bt2 load " + hex(checksum, 8));
    const auto ready = link.line();
    require(ready == "BT2 READY 956",
            ready.starts_with("ERR use:")
                ? "--bt2 requires station firmware with caller-supplied BT2 support"
                : "ESP32 did not accept the supplied BT2 transfer");
    link.write(request.bt2);
    require(link.line(4000) == "BT2 LOADED 956", "ESP32 rejected or truncated the supplied BT2");
    obs.say("Using supplied BT2 956 bytes  CRC-32 " + hex(checksum, 8));
  } else if (station && supportsResident && !link.emulated()) {
    link.command("bt2 default");
    const auto selected = link.line();
    require(selected == "BT2 DEFAULT 956" || selected.starts_with("ERR use:"),
            "ESP32 could not select the source-built BT2: " + selected);
  }
}
Session::~Session() {
  if (!link.emulated()) try {
      link.command("off");
    } catch (...) {
    }
}
StationState stationState(Link& link) {
  link.command("status");
  auto report = link.line();
  auto f = fields(report, "STATE status");
  require(!get(f, "gpio21"), "Charger is already active. Wait for the station to release "
                             "the relay before starting another operation.");
  const auto mbus = get(f, "mbus"), blue = get(f, "blue"), white = get(f, "white");
  require((mbus | blue | white) <= 1, "Invalid station pin state");
  return {report, bool(mbus || blue || white)};
}
void Session::pulse(unsigned ms) {
  require(!link.emulated() && usesRelay(request.power),
          "Pulse needs the physical charger relay");
  require(ms >= 100 && ms <= 10000, "Pulse must be 100..10000 milliseconds");
  link.command("pulse " + to_string(ms));
  auto on = fields(link.line(), "STATE on");
  require(get(on, "gpio21") == 1, "Relay did not go high");
  auto off = fields(link.line(ms + 2000), "STATE timeout");
  auto elapsed = get(off, "ms") - get(on, "ms");
  require(!get(off, "gpio21") && elapsed + 20 >= ms && elapsed <= ms + 20,
          "Unexpected timer cutoff");
  obs.say("Relay pulse complete, " + to_string(elapsed) + " ms. GPIO21 low.");
}
std::string Session::message(unsigned timeout) {
  for (unsigned i = 0; i < 4; ++i) {
    auto r = link.line(timeout, 512, i ? &obs : nullptr);
    if (r == "ARMED button" || r == "WAIT off") {
      require(modern && request.power == Power::Button, "Unexpected manual-power prompt");
      obs.powerPrompt(r == "ARMED button" ? PowerPrompt::PressPower : PowerPrompt::SwitchOff);
      obs.say(r == "ARMED button" ? "ARMED - press power briefly now, then release."
                                  : "WAIT - switch the phone off. Reseat the battery if needed.");
      timeout = r == "ARMED button" ? 63000 : 94000;
      continue;
    }
    if (i) obs.powerPrompt(PowerPrompt::None);
    if (request.power == Power::Button && r == "ERR button_timeout_or_cancelled")
      throw StartError("No power-button start within 60 seconds");
    if (request.power == Power::Button && r == "ERR not_rest")
      throw StartError("Phone still powered. Disconnect the charger and reseat the battery");
    if (r == "FAIL rs_ram_readback") {
      const bool rescue = !request.internalRam && request.model && request.model->apiRecovery();
      throw Error(std::string("Handset RAM did not retain the uploaded service. No service ran.") +
                  (rescue ? " Try --internal-ram for a read-only backup." : ""));
    }
    if (r.starts_with("ERR ") || r.starts_with("FAIL ")) throw Error(r);
    return r;
  }
  throw Error("Unexpected power prompts");
}
std::string Session::prefix() const {
  require(request.model && request.model->config, "Select a model with a known BT2 configuration");
  return profileKey(*request.model) + " " +
         (link.emulated() ? "guest" : stationPower(request.power));
}
void Session::prepareStart() {
  if (resident) return;
  if (firstStart && !link.emulated()) obs.say(flashStartHint(request.power, request.model));
  if (!firstStart) link.pause(1050);
  firstStart = false;
}
Identity Session::boot(const std::string& s) {
  auto f = fields(s, "BOOT");
  const auto ack = get(f, "ack"), length = get(f, "length");
  const auto received = get(f, "received"), ready = get(f, "ready"), errors = get(f, "errors");
  const auto frame = field(f, "id");
  const auto fail = [&](const std::string& reason) {
    throw StartError(reason + " (us: ack=" + to_string(ack) + " length=" + to_string(length) +
                " received=" + to_string(received) + " ready=" + to_string(ready) +
                ", bus errors=" + to_string(errors) + ", ID bytes=" + to_string(frame.size() / 2) +
                ")");
  };
  if (!ack) fail("No ROM acknowledgement");
  if (!length) fail("ROM did not accept the BT2 length");
  if (errors) fail("PUP bus errors during bootstrap");
  if (!received) fail("No TX-low transition after BT2 upload");
  if (!ready) fail("BT2 sync did not reach frame ready");
  if (!(ack < length && length < received && received < ready && ready < 26000000))
    fail("Invalid ROM handshake timing");
  if (frame.size() < 2 * 46) fail("Incomplete BT2 identity frame");
  auto result = decodeId(decode(frame));
  require(request.model, "Missing profile");
  return result;
}
// BT2 can return a valid product even if the selected board cannot run RS01.
// Firmware can be cross-flashed. Always keep the operator's hardware profile.
static void reportBoot(const Observer& obs, const Identity& id, const Model& board) {
  obs.say(id.summary());
  if (id.product.empty() || id.product == board.product) return;
  std::string names;
  for (const auto& m : models)
    if (id.product == m.product) {
      if (!names.empty()) names += "/";
      names += m.name;
    }
  obs.say(std::string("Selected ") + board.name + " (" + board.product + "). Firmware " +
          id.product + (names.empty() ? "" : " (" + names + ")") +
          ". Keeping the selected hardware profile.");
}
Identity Session::identify() {
  obs.checkpoint();
  auto p = prefix();
  obs.say("Identify " + p);
  if (!(modern && supportsResident)) prepareStart();
  bool reportedByResident = false;
  if (link.emulated()) {
    id = emuBoot();
    obs.say("Guest ROM ACK " + std::to_string(guestAck) + " cycles, BT2 ready " +
            std::to_string(guestReady) + " cycles");
  } else if (modern && supportsResident) {
    beginResident(false);
    reportedByResident = true;
  } else if (modern) {
    link.command("v2 id " + p);
    id = boot(message());
    require(message() == Done, "Bus did not return to rest");
  } else {
    require(p == "8210 charger", "Update the ESP32 for this model or button mode");
    link.command("probe 7 956 13 6 3");
    auto result = fields(message(), "RESULT");
    auto body = fields(message(), "BODY");
    auto info = fields(message(), "INFO");
    const auto frame = decode(field(info, "hex"));
    require(get(result, "mode") == 7 && get(result, "ack") > 0 &&
                get(result, "accept") > get(result, "ack") && get(body, "sent") == 7648 &&
                !get(body, "errors") && !get(body, "left") && field(body, "dummy") == "00ff00" &&
                get(info, "n") == frame.size() && !get(result, "overflow") &&
                get(result, "edges") <= 1024,
            "Invalid legacy probe");
    for (unsigned i = 0; i < get(result, "edges"); ++i)
      require(message().starts_with("T "), "Missing trace samples");
    require(message() == Done, "Legacy probe did not return to rest");
    id = decodeId(frame);
  }
  if (!reportedByResident) reportBoot(obs, id, *request.model);
  return id;
}
void Session::dropResident() {
  resident = false;
  sequence = 0;
  xferTried = xferReady = false;
  if (link.emulated()) return;
  link.command("off");
  // A rejected command can leave diagnostics or page bytes in flight.
  // Never prompt for another start before the station has released the bus.
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
  while (std::chrono::steady_clock::now() < deadline) {
    const auto reply = link.line(6000, Page + 512);
    if (!reply.starts_with("STATE off ")) continue;
    require(!get(fields(reply, "STATE off"), "gpio21"), "Charger still on after recovery");
    if (request.power == Power::Button)
      obs.say("WAIT - keep the same phone connected. Wait for ARMED before pressing power.");
    // The station discards a caller-supplied loader at every explicit OFF.
    if (!request.bt2.empty()) selectBt2();
    return;
  }
  throw Error("Station did not confirm OFF. Check the service cable before restarting.");
}
std::string Session::slowPayloadOnRetry(const std::string& report) {
  if (request.pupTiming || request.model->board.link == LinkPreset::Slow ||
      payloadStep + 1 >= PayloadTimings.size() || !report.starts_with("FAIL rs_send "))
    return {};
  // The first 24 bytes are the command header, clocked separately. Only
  // widen the payload window when the released data line still sampled low.
  try {
    const auto f = fields(report, "FAIL rs_send");
    const auto op = get(f, "op", 16);
    if ((op != 0x43334231 && op != 0x43334258) || get(f, "first_bit") < 24 * 8 ||
        !get(f, "errors") || get(f, "active") != 1 || field(f, "clk") != "0/0" ||
        field(f, "rx") != "0/1")
      return {};
  } catch (const Error&) {
    return {};
  }
  const auto previous = PayloadTimings[payloadStep++];
  return "Handset RX stayed low. PUP write timing " + timingText(previous, '/') + " -> " +
         timingText(PayloadTimings[payloadStep], '/') + " us.";
}
// SETUP and every restart must keep the same loader role. A failed
// pre-read of a safe write still needs the writer for the subsequent bind.
const Chip& Session::prepareTransfer(NorTransfer transfer) {
  const bool writing = transfer != NorTransfer::Read;
  const bool reading = transfer != NorTransfer::Write;
  const auto& chip = device(writing);
  if (!(reading && request.compressRead) && !(writing && request.compressWrite)) return chip;
  if (!ensureTransfer() && supportsResident && !resident) {
    // A rejected probe normally keeps the loader alive. If the wire failed
    // during setup, recheck the phone on a fresh start and stay raw on it.
    device(writing);
    xferTried = true;
  }
  return chip;
}
void Session::restartResident(NorTransfer transfer) {
  dropResident();
  if (usesRelay(request.power)) {
    obs.say(std::string(relayReleased(request.power)) + " Restarting the same phone.");
    link.pause(500);
  }
  prepareTransfer(transfer);
}
void Session::prepareRelayStart() {
  if (!phoneActive || link.emulated() || !usesRelay(request.power)) return;
  if (cutsSupply(request.power)) {
    // Allow residual charge to decay between operations. A phone that stays
    // alive with these contacts open indicates a different physical setup.
    for (unsigned attempt = 0; attempt < 10; ++attempt) {
      obs.checkpoint();
      link.pause(100);
      phoneActive = stationState(link).phoneActive;
      if (!phoneActive) return;
    }
    throw Error(request.power == Power::DualRelay
                    ? "Phone still powered. Check that GPIO21 low disconnects both relays."
                    : "Phone still powered. Relay only needs the battery removed and the charger "
                      "connected through the relay. Check the power setup.");
  }
  obs.say("Phone already on. Requesting MBUS shutdown before the flash loader starts.");
  powerDownPhone(link, request.power, obs);
  phoneActive = false;
}

void Session::beginResident(bool writing, bool eeprom, bool refresh) {
  // Only retry a missed manual start. A different handset, unexpected
  // bootstrap response or explicit chip refusal must stop the operation.
  bool triedPowerDown = false;
  for (unsigned attempt = 1;; ++attempt) {
    try {
      openResident(writing, eeprom, refresh);
      return;
    } catch (const StartError& e) {
      if (request.power != Power::Button || attempt == 3 || obs.stopping()) throw;
      obs.say("Button start failed (" + std::string(e.what()) + "). Retry " +
              to_string(attempt) + "/2.");
      dropResident();
    } catch (const Error& e) {
      if (!link.emulated() && usesRelay(request.power) && !triedPowerDown &&
          std::string_view(e.what()).find("ERR not_rest") != std::string_view::npos &&
          !obs.stopping()) {
        triedPowerDown = true;
        // Drain the station's follow-up error line from the rejected v3 open
        // before opening the MBUS service bus.
        for (unsigned drain = 0; drain < 3; ++drain) {
          try {
            (void)link.line(250);
          } catch (const Error&) {
            break;
          }
        }
        dropResident();
        phoneActive = stationState(link).phoneActive;
        continue;
      }
      throw;
    }
  }
}
void Session::openResident(bool writing, bool eeprom, bool refresh) {
  obs.checkpoint();
  require(request.model && !request.model->dualBankRisk,
          "This bootstrap does not yet confirm a second flash; use a verified single-flash profile");
  require(!writing || station, "Install the station ESP32 build for writes");
  require(!request.internalRam || (request.bt2.empty() && request.model->apiRecovery() &&
                                  (!writing || (eeprom && refresh && request.overwrite))),
          "Internal RAM recovery only allows reads or a same-byte EEPROM refresh");
  const std::string mode = request.internalRam && writing ? "apieerefresh"
                           : request.internalRam ? (eeprom ? "apieeread" : "apiread")
                           : eeprom ? (writing ? "eerestore" : "eeread")
                                    : (writing ? "write" : "read");
  prepareRelayStart();
  obs.say("Start " + profileKey(*request.model) + "    " + powerName(request.power, request.model) +
          "    " + (writing && !eeprom ? "NOR writer" : mode));
  prepareStart();
  link.command("v3 open " + prefix() + " " + mode);
  const auto report = message();
  const auto found = boot(report);
  if (id.chip) {
    sameDevice(id, found);
    if (request.internalRam)
      require(id.config == found.config && id.product == found.product && id.version == found.version,
              "Internal RAM recovery stopped because the firmware identification changed");
  }
  id = found;
  reportBoot(obs, id, *request.model);
  const auto f = fields(report, "BOOT");
  romAck = get(f, "ack");
  bootReady = get(f, "ready");
  // The bridge sends BOOT even if it has to refuse the detected NOR.
  // Consume its failure first, then explain the specific ID or size problem.
  std::string ready;
  try {
    ready = message(6000);
  } catch (const Error& e) {
    if (!eeprom && std::string_view(e.what()).starts_with("FAIL rs_command")) {
      const auto* chip = findChip(id.chip);
      require(chip, "Unknown flash ID " + hex(id.chip, 8));
      require(chip->size() == request.model->size(),
              "Flash capacity differs from the selected board. Check Flash layout.");
      require(!id.second, "Dual flash detected. Separate bank mapping required.");
      require(!writing || chip->stationWritable(),
              "No station writer for " + hex(id.chip, 8) + " (" + chip->name + ")");
    }
    throw;
  }
  const auto r = fields(ready, "RESIDENT");
  require(get(r, "magic", 16) == 0x52533031 && get(r, "time") > bootReady &&
              get(r, "time") < 26000000 &&
              get(r, "gpio21") == unsigned(usesRelay(request.power)) &&
              field(r, "mode") == mode,
          "Bad resident handshake or charger state");
  if (eeprom)
    require(get(r, "eebytes") == request.model->board.i2c.bytes(),
            "Station EEPROM capacity differs from the selected profile");
  if (writing && !eeprom) {
    const auto genout = r.contains("genout1") ? get(r, "genout1") : 0;
    require(genout == unsigned(request.model->board.genOut1Vpp),
            "Station and host disagree on VPP wiring. Update the station before writing.");
    const auto detected = r.contains("a21inv") ? get(r, "a21inv") : 0;
    require(detected == unsigned(request.model->invertedA21()),
            "Station and host disagree on flash A21 wiring. Update the station before writing.");
  }
  eepromMode = eeprom;
  residentWriter = writing && !eeprom;
  sequence = 0;
  resident = true;
  xferTried = xferReady = false;
  xferSupported = r.contains("xfer") && get(r, "xfer") == 1;
  obs.say("RS01  ACK " + to_string(romAck) + " us  BT2 " + to_string(bootReady) + " us  Ready " +
          field(r, "time") + " us");
  if (r.contains("supply") && get(r, "supply", 16)) {
    auto v = get(r, "supply", 16), clock = (v >> 8) & 15;
    require(
        (v & 0xfffff000u) == 0x43030000u && (v & 255) == ((clock == 1 || clock == 3) ? 10u : 14u),
        "Unexpected CCONT setup report");
    obs.say("CTSI clock nibble " + hex(clock, 1) + "  CCONT 03 sequence " +
            ((v & 255) == 10 ? "0A" : "0C 0D 0E"));
  }
  if (request.internalRam) {
    require(get(r, "api") == 1 && !r.contains("cobba") && !xferSupported && !haveCobba,
            "Expected an internal RAM service without a COBBA ID");
    obs.say("Internal RAM recovery. DSP held in reset. No COBBA ID or handset binding.");
  } else {
    auto cobba = decode(field(r, "cobba"));
    require(cobba.size() == cobbaIdentity.size(), "Bad COBBA identity in bootstrap reply");
    require(request.expectedCobba.empty() || encode(cobba) == request.expectedCobba,
            "Connected COBBA " + field(r, "cobba") + " differs from the selected handset " +
                request.expectedCobba + ". Check the cable and active handset.");
    require(!haveCobba || std::equal(cobba.begin(), cobba.end(), cobbaIdentity.begin()),
            "COBBA identity changed during transaction");
    std::copy(cobba.begin(), cobba.end(), cobbaIdentity.begin());
    haveCobba = true;
    obs.say("COBBA " + field(r, "cobba"));
  }
  // Entry and BT2 stay at the safe 13/6/3 timing. Choose the hot resident
  // payload rate only after the loader is running, so startup negotiation
  // cannot lock in a slow rate or rely on pre-start station state.
  if (supportsResident) {
    const auto preset = request.model->board.link == LinkPreset::Slow
                            ? PayloadTimings.back() : PayloadTimings[payloadStep];
    const auto timing = eeprom ? PayloadTimings.back() : request.pupTiming.value_or(preset);
    const auto args = timingText(timing, ' ');
    const auto expected = "PUP timing " + args;
    link.command("pup timing " + args);
    const auto writeReply = link.line(4000);
    require(writeReply == expected, "Resident payload timing was not accepted: " + writeReply);
    const auto read = residentReplyTiming(request, id);
    const auto readExpected = "PUP read " + to_string(read.low) + " " + to_string(read.high) +
                              " " + to_string(read.gap);
    link.command("pup read " + to_string(read.low) + " " + to_string(read.high) + " " +
                 to_string(read.gap));
    const auto readReply = link.line(4000);
    require(readReply == readExpected, "Resident read timing was not accepted: " + readReply);
  }
}

bool Session::ensureTransfer() {
  if (!request.compressRead && !request.compressWrite) return false;
  if (xferTried) return xferReady;
  xferTried = true;
  if (!request.model) return false;
  const auto& m = *request.model;
  const uint32_t busc = request.busc.value_or(m.busc);
  const uint32_t ramKib = request.ramKib.value_or(m.ramKib);
  const auto fallback = [&](const std::string& why) {
    obs.say("Compressed transfers unavailable (" + why + "); raw RS01 fallback");
    xferReady = false;
    return false;
  };
  if (!busc || !m.config || ramKib < 128)
    return fallback("no verified BusC/SRAM entry for " + std::string(m.name));
  if (link.emulated()) {
    xferBusc = busc;
    xferRamKib = ramKib;
    xferReady = true;
    obs.say("Compressed transfers  BusC " + hex(busc, 8) + "  SRAM probe " +
            std::to_string(ramKib) + " KiB  LZ4");
    return true;
  }
  if (!resident || !xferSupported)
    return fallback("resident firmware has no compressed-transfer support");
  obs.checkpoint();
  link.command("v3 setup " + hex(busc, 8) + " " + std::to_string(ramKib) + " " +
               hex(m.config, 2));
  const auto reply = link.line(6000);
  if (reply.starts_with("ERR setup")) {
    try {
      const auto keptLine = link.line(4000);
      const auto f = fields(keptLine, "KEPT");
      if (get(f, "seq") == sequence + 1u &&
          get(f, "gpio21") == unsigned(usesRelay(request.power)))
        ++sequence;
      else
        dropResident();
    } catch (...) {
      dropResident();
    }
    return fallback(reply);
  }
  if (reply.starts_with("ERR ") || reply.starts_with("FAIL ")) {
    dropResident();
    return fallback(reply);
  }
  const auto setup = fields(reply, "SETUP ok");
  require(get(setup, "busc", 16) == busc && get(setup, "ram") == ramKib,
          "Station confirmed a different BusC or SRAM size. Check the station firmware.");
  kept(1);
  xferBusc = busc;
  xferRamKib = ramKib;
  xferReady = true;
  obs.say("BusC " + hex(busc, 8) + " readback + main-SRAM probe OK  " +
          std::to_string(ramKib) + " KiB  compressed transfers ready");
  return true;
}

void Session::kept(unsigned count) {
  auto f = fields(message(), "KEPT");
  require(get(f, "seq") == sequence + count &&
              get(f, "gpio21") == unsigned(usesRelay(request.power)),
          "Unexpected resident sequence or charger state");
  sequence += count;
}
void Session::finish() {
  if (!resident) return;
  // With a battery, STOP alone can leave the loader running for seconds.
  // With switched supplies acknowledge STOP before the relay cuts power.
  const bool powerDown = !cutsSupply(request.power) && !link.emulated();
  link.command(powerDown ? "v3 close powerdown" : "v3 close");
  auto closed = link.line(6000);
  // RS01 drops the charger for a second before sending POWE. Without a
  // battery the phone can already be off. Some stations then report the
  // whole 24-byte shutdown header low, followed by a separate DONE. Only
  // accept that exact close diagnostic with a confirmed idle station.
  if (powerDown && request.power == Power::BatteryRelay &&
      closed == "FAIL rs_send seq=" + to_string(sequence + 1) +
                    " op=504f5745 value=00000000 bits=192 first_bit=0 first_low=1 errors=192"
                    " pins=0 active=1 clk=0/1 rx=0/0") {
    const auto idle = message();
    require(idle == Done, "Charger released but idle was not confirmed: " + idle);
    obs.say("Station idle. The phone lost power when the relay opened. Check the selected battery setup.");
    closed = idle;
  }
  if (closed.starts_with("ERR ") || closed.starts_with("FAIL ")) throw Error(closed);
  bool idle = true;
  if (closed != Done && closed.starts_with("DONE ")) {
    // With a battery attached the handset can remain powered after the
    // charger relay drops, so its FCLK/TX lines may legitimately still be
    // active even though the station has released RS01 and GPIO21 is low.
    const auto f = fields(closed, "DONE");
    require(get(f, "gpio21") == 0, "Service lines or charger still active: " + closed);
    if (const auto rest = get(f, "rest")) {
      idle = false;
      obs.say("Handset lines still active (rest=" + to_string(rest) +
              "). Switch the phone off before the next start.");
    }
    closed = Done;
  }
  require(closed == Done, "Service lines or charger still active: " + closed);
  resident = false;
  phoneActive = false;
  xferTried = xferReady = false;
  if (xferReadRaw || xferWriteRaw) {
    std::ostringstream s;
    s << "Compressed transfer  ";
    if (xferReadRaw)
      s << "read " << quantity(size_t(xferReadWire), "byte") << " for " << xferReadRaw << " raw";
    if (xferReadRaw && xferWriteRaw) s << "; ";
    if (xferWriteRaw)
      s << "write " << quantity(size_t(xferWriteWire), "byte") << " for " << xferWriteRaw
        << " raw";
    obs.say(s.str());
    xferReadRaw = xferReadWire = xferWriteRaw = xferWriteWire = 0;
  }
  obs.say("RS01  " + to_string(sequence) + " commands on this start. GPIO21 low." +
          (idle ? " Service lines idle." : ""));
}
const Chip& Session::device(bool writing) {
  // Even a short legacy read would need one press to identify the chip and
  // a second to fetch data. Refuse before the first power prompt.
  if (!link.emulated() && !supportsResident) {
    require(
        request.power != Power::Button,
        "Install the RS01 ESP32 firmware for a single power-button start. ID is still available.");
    if (!id.chip)
      obs.say(
          "Older ESP32 firmware cycles the charger between transfers. Install RS01 for one start.");
  }
  if (supportsResident && !resident)
    beginResident(writing);
  else if (!id.chip)
    identify();
  auto c = findChip(id.chip);
  require(c && c->size() == request.model->size(),
          "Unknown chip or capacity differs from the selected flash window. Check Flash layout.");
  require(!id.second, "Dual flash detected. Separate bank mapping required.");
  if (!modern)
    require(id.asic == 0xa1 && id.chip == LegacyChip && id.config == 0x2065,
            "Legacy reader requires A1, header 2065 and 008988C2");
  if (writing) {
    require(station, "Install the station ESP32 build for writes");
    require(link.emulated() || resident || !request.model->needsResidentWriter(),
            "This board needs the RS01 station for its flash wiring");
    require(!request.model->vpp(), "This board requires external VPP for NOR programming.");
    require(link.emulated() || !request.model->dualBankRisk, "Dual-bank hardware is read only");
    if (link.emulated())
      require(c->emulatorWritable(), "No emulator writer for this part");
    else
      require(supportsResident ? c->stationWritable()
                               : id.asic == 0xa1 && c->standaloneWritable(),
              "No writer for this station and flash chip");
    if (!link.emulated() && !norTested(*request.model, *c))
      obs.say("No recorded bench write for " + std::string(request.model->name) +
              " with flash ID " + hex(c->id, 8) + ". Keep a verified backup.");
  }
  return *c;
}
void Session::evidence(const std::string& s) {
  if (!transcript.empty()) transcript += s + "\n";
}
uint32_t Session::lcdTag(LcdStage stage, unsigned done, unsigned end, unsigned total,
                         unsigned units) const {
  // A GUI session can keep the previous handset's display preference.
  if (request.internalRam || !request.lcd.value_or(true) ||
      (request.model && request.model->panel == Panel::None)) return 0;
  // Older DR34 bridges have just the tested 8210/C3 code. DR34F selects
  // a prelinked panel driver for the model and the detected flash size.
  bool available =
      hasLcd && request.model &&
      (familyLcd || (request.model->board.layout == Layout::Journal && id.chip == LegacyChip));
  if (!available) {
    require(!request.lcd.value_or(false), "Update the ESP32 to DR34F for this handset display");
    return 0;
  }
  require(total && done <= end && end <= total && units && units <= 32, "Invalid LCD progress");
  return (uint32_t(stage) << 24) | ((done * 100 / total) << 16) | ((end * 100 / total) << 8) |
         units;
}
Bytes Session::segment(uint32_t a, unsigned pages, bool fast, uint32_t progress) {
  require(request.model && a >= Base && a < request.model->end() && a % Page == 0 && pages &&
              pages <= 32 && pages <= (request.model->end() - a) / Page,
          "Out-of-range handset read");
  device(false);
  prepareStart();
  const bool compressed = request.compressRead && xferReady;
  if (link.emulated()) return emuRead(a, pages, progress, compressed);
  require(!compressed || resident, "Compressed reads require the one-start resident service");
  auto cmd = resident ? std::string(compressed ? "v3 readz " : "v3 read ")
             : modern ? "v2 read " + prefix() + " " + hex(id.chip, 8) + " "
                      : std::string("read ");
  Request::Timing timing{fast ? 9u : 10u, fast ? 9u : 10u, fast ? 18u : 20u};
  if (request.readTiming) {
    require(resident, "The timing diagnostic requires RS01");
    timing = *request.readTiming;
  } else if (resident) {
    timing = residentReadTiming(request, id, compressed);
  }
  std::string delays = resident
                           ? " " + to_string(timing.low) + " " + to_string(timing.high) + " " +
                                 to_string(timing.gap)
                           : " " + to_string(timing.low) + " " + to_string(timing.gap);
  link.command(cmd + hex(a) + " " + to_string(pages) + delays +
               (progress ? " " + hex(progress, 8) : ""));
  uint32_t last = 0;
  auto segmentHeader = "SEG " + hex(a) + " " + to_string(pages) + " ";
  if (resident) {
    evidence(segmentHeader + to_string(sequence + 1) + " " + to_string(sequence + pages));
  } else {
    auto report = message();
    sameDevice(id, boot(report));
    auto f = fields(report, "BOOT");
    auto alg = fields(message(), "ALGO");
    require(field(alg, "magic") == (progress ? "44523334"
                                    : modern ? "44523333"
                                             : "44523332") &&
                !get(alg, "errors") && get(alg, "time") > get(f, "ready"),
            "Reader signature failed");
    last = get(alg, "time");
    evidence(segmentHeader + field(f, "ack") + " " + field(f, "ready"));
  }
  Bytes bytes;
  bytes.reserve(pages * Page);
  for (unsigned i = 0; i < pages; ++i) {
    // The ESP32 sends PAGE/PAGEZ only after the ARM reply and the entire
    // page have passed its checks. Keep USB timeouts for other messages short.
    const auto header = resident ? message(ResidentPageWaitMs + 4000) : message();
    std::istringstream row(header);
    std::string tag, address, checksum, extra;
    uint32_t stamp = 0, wireLen = 0;
    const auto expected = a + i * Page;
    const bool pagez = compressed && header.starts_with("PAGEZ ");
    const bool ok = pagez ? bool(row >> tag >> address >> checksum >> wireLen >> stamp) &&
                                tag == "PAGEZ" && !(row >> extra)
                          : bool(row >> tag >> address >> checksum >> stamp) &&
                                tag == "PAGE" && !(row >> extra);
    if (!ok) {
      // Never echo a malformed line. It may contain bytes of handset data.
      throw Error("Malformed PAGE header for 0x" + hex(expected) + " (" + to_string(header.size()) +
                  " bytes, previous time " + to_string(last) + " us)");
    }
    if (compressed && !pagez) throw Error("Compressed read returned a raw PAGE header");
    require(number(address, 16) == expected, "Wrong page address, expected 0x" + hex(expected) +
                                                 ", got 0x" + hex(number(address, 16)));
    require(stamp > last && (resident ? stamp - last < 4000000 : stamp < 26000000),
            "Bad page timestamp at 0x" + hex(expected) + " (" + to_string(stamp) +
                " us, previous " + to_string(last) + " us)");
    auto page = link.read(Page, 4000);
    require(page.size() == Page && crc(page) == number(checksum, 16),
            "Page CRC error at 0x" + address);
    if (compressed) {
      require(wireLen > 0 && wireLen <= Page, "Invalid compressed page wire length");
      xferReadRaw += Page;
      xferReadWire += wireLen;
    }
    evidence("PAGE " + address + " " + checksum + " " + hash(page));
    append(bytes, page);
    last = stamp;
  }
  if (resident)
    kept(pages);
  else
    require(message() == Done, "Service lines or charger still active");
  return bytes;
}

unsigned Session::segmentPages(bool reverse) const {
  if (link.emulated() && request.compressRead && xferReady) return 16;
  // The entire segment must be repeated on a transport error. Keep each
  // replay short on slow boards, with distinct boundaries for the two passes.
  if (resident && request.model->board.link == LinkPreset::Slow) return reverse ? 5 : 4;
  return reverse ? 25 : 24;
}

Bytes Session::capture(uint32_t first, uint32_t end, bool reverse, const std::string& label,
                       LcdStage stage) {
  require(request.model && Base <= first && first < end && end <= request.model->end(),
          "Read outside flash");
  obs.checkpoint();
  const auto transfer = residentWriter ? NorTransfer::ReadWrite : NorTransfer::Read;
  prepareTransfer(transfer);
  const uint32_t lo = first & ~(Page - 1), hi = (end + Page - 1) & ~(Page - 1);
  const uint32_t chunk = segmentPages(reverse), total = (hi - lo) / Page;
  const auto pass = stage == LCD_BACKUP_A ? ReadPass::First
                    : stage == LCD_BACKUP_B ? ReadPass::Second : ReadPass::Single;
  Bytes bytes(hi - lo);
  uint32_t n = (total + chunk - 1) / chunk, done = 0;
  for (uint32_t i = 0; i < n; ++i) {
    obs.checkpoint();
    uint32_t off = (reverse ? n - 1 - i : i) * chunk, count = std::min(total - off, chunk);
    obs.readProgress(label, done, total, pass);
    const uint32_t address = lo + off * Page;
    const uint32_t progress = lcdTag(stage, done, done + count, total, count);
    unsigned retries = 0;
    for (;;) {
      const size_t evidenceStart = transcript.size();
      try {
        // A cold restart can itself time out. Charge it to this segment's
        // retry budget and record only the start that provided its pages.
        if (retries) {
          restartResident(transfer);
          evidence("REOPEN " + to_string(romAck) + " " + to_string(bootReady) + " " +
                   to_string(sequence));
        }
        auto data = segment(address, count, reverse, progress);
        std::copy(data.begin(), data.end(), bytes.begin() + off * Page);
        break;
      } catch (const Error& e) {
        const std::string_view failure = e.what();
        const bool transient =
            failure == "ESP32 response timeout" || failure == "USB disconnected" ||
            failure == "Short USB read or disconnect" || (retries && !resident ? failure.starts_with("FAIL rs_ready ") :
             failure.starts_with("FAIL rs_")) ||
            failure.starts_with("FAIL xfer_") || failure.starts_with("Malformed PAGE header") ||
            failure.starts_with("Page CRC error") || failure.starts_with("Wrong page address") ||
            failure.starts_with("Bad page timestamp") ||
            failure.starts_with("Invalid compressed page");
        if (failure == "Stopped at a transaction boundary") throw;
        if (!supportsResident || link.emulated() || !transient)
          throw Error("Read segment " + hex(address) + " failed: " + std::string(failure));
        transcript.resize(evidenceStart);
        if (retries >= 2)
          throw Error("Read segment " + hex(address) + " failed after 3 attempts: " +
                      std::string(failure));
        obs.checkpoint();
        ++retries;
        obs.say("Read segment " + hex(address) + " failed (" + std::string(failure) +
                "); restarting resident and retrying (" + to_string(retries) + "/2)");
      }
    }
    done += count;
    obs.readProgress(label, done, total, pass);
  }
  if (first == Base && end == request.model->end() && !link.emulated()) checkBanks(bytes);
  return {bytes.begin() + (first - lo), bytes.begin() + (end - lo)};
}

void Session::beginAudit(bool reverse) {
  const bool emuZ = link.emulated() && request.compressRead && xferReady;
  transcript = (link.emulated() ? (emuZ ? "DCT3-EMU-READ/3 " : "DCT3-EMU-READ/2 ")
                : resident      ? "DCT3-READ/4 "
                                : "DCT3-READ/2 ") +
               profileKey(*request.model) + " " + hex(id.chip, 8) + " " +
               (link.emulated() ? "guest" : stationPower(request.power)) + " " + to_string(reverse) +
               (emuZ || resident ? " " + to_string(segmentPages(reverse)) : "") + "\n";
  if (resident)
    evidence("OPEN " + to_string(romAck) + " " + to_string(bootReady) + " " + to_string(sequence));
}
SettingsReadback Session::backup() {
  auto dir = request.directory;
  require(!dir.empty() && !fs::exists(dir), "Choose a new backup directory");
  auto& chip = prepareTransfer(NorTransfer::Read);
  require(fs::create_directories(dir), "Cannot create backup directory");
  auto& m = *request.model;
  Bytes first;
  for (unsigned pass = 0; pass < 2; ++pass) {
    auto name = std::string(pass ? "B" : "A");
    beginAudit(pass);
    auto data = capture(Base, m.end(), pass, "Backup", pass ? LCD_BACKUP_B : LCD_BACKUP_A);
    if (!request.arbitrary && !link.emulated()) checkProduct(m, data, true);
    evidence("END " + hash(data));
    saveNew(dir / (name + ".fls"), data);
    saveText(dir / (name + ".audit"), transcript);
    transcript.clear();
    obs.say(name + ".fls  " + hash(data));
    if (!pass) first = std::move(data);
    else identical(first, data);
  }
  finish();
  saveText(dir / "pair.txt", std::string(link.emulated() ? "DCT3-EMU-PAIR/2 " : "DCT3-PAIR/2 ") +
                                 profileKey(m) + " " + hex(chip.id, 8) + " " + hash(first) + " " +
                                 hex(id.asic, 2) + "\n");
  const auto settings = readPair(dir).settings;
  obs.say("Verified two independent reads. Backup " + pathText(dir));
  if (settings == SettingsReadback::Incomplete)
    obs.say("WARNING   Backup saved. Store A has no single complete live generation with a "
            "readable field 0701. Let the phone finish startup and make another backup.");
  if (settings == SettingsReadback::Matched)
    obs.say("Verified storage readback. Live Store A and field 0701 match across both reads. "
            "This does not establish which operation wrote the field.");
  return settings;
}

std::array<uint8_t, 4> Session::cobba() {
  require(!link.emulated(), "HPI COBBA read requires a physical handset");
  device(false);
  if (supportsResident && haveCobba) {
    // The RS01 open reply carries the COBBA read made during bootstrap. No
    // separate resident command was sent, so the operation sequence remains 0.
    return cobbaIdentity;
  }
  link.command("v3 cobba");
  auto line = message(8000);
  require(line.starts_with("COBBA ") && line.size() == 14, "Bad COBBA reply from handset");
  const uint32_t w0 = number(line.substr(6, 4), 16);
  const uint32_t w1 = number(line.substr(10, 4), 16);
  kept(1);
  return {uint8_t(w0 >> 8), uint8_t(w0), uint8_t(w1 >> 8), uint8_t(w1)};
}

void auditReadback(const fs::path& file, const Pair& original) {
  auto evidence = file;
  evidence += ".audit";
  auto data = readFile(file, original.model->size());
  auditCapture(evidence, data, *original.model, *original.chip, Capture::Readback, original.emulated);
  identical(original.data, data);
}

Pair readPair(const fs::path& dir) {
  auto header = readFile(dir / "pair.txt");
  std::istringstream s(std::string(header.begin(), header.end()));
  std::string type, name, chip, digest;
  require(bool(s >> type >> name >> chip >> digest) &&
              (type == "DCT3-PAIR/2" || type == "DCT3-EMU-PAIR/2"),
          "Invalid backup pair");
  bool emulated = type == "DCT3-EMU-PAIR/2";
  std::string asic, extra;
  uint32_t silicon = 0;
  if (s >> asic) {
    silicon = number(asic, 16);
    require(silicon > 0 && silicon < 255 && !(s >> extra), "Invalid backup ASIC");
  }
  const auto& m = flashProfile(name);
  const auto& c = chipOf(chip);
  require(c.size() == m.size(), "Backup chip capacity mismatch");
  auto a = readFile(dir / "A.fls", m.size()), b = readFile(dir / "B.fls", m.size());
  require(!fs::equivalent(dir / "A.fls", dir / "B.fls") && hash(a) == digest,
          "Missing independent full backups or digest mismatch");
  identical(a, b);
  if (!emulated) checkBanks(a);
  auto first = auditCapture(dir / "A.audit", a, m, c, Capture::First, emulated);
  auto second = auditCapture(dir / "B.audit", b, m, c, Capture::Second, emulated);
  require(first == second, "Mismatched backup session between passes");
  const auto settings = checkStoredSettings(m, a, b);
  return {&m, &c, std::move(a), emulated, uint8_t(silicon), settings};
}
}  // namespace dct3
