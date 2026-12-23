#include "desktop.hpp"
#include "eeprom.hpp"
#include <algorithm>
#include <chrono>
#include <cstring>
#include <sstream>
#include <iomanip>

namespace dct3::ui {
namespace {
constexpr Color Red = 0xa00000, Good = 0x006026, Blue = 0x0000a0;
std::string command(Control id) {
  switch (id) {
    case Inspect:
      return "inspect";
    case Identify:
      return "id";
    case State:
      return "status";
    case Resume:
      return "emu-run";
    case Read:
      return "read";
    case Backup:
      return "backup";
    case Write:
      return "write";
    case Verify:
      return "verify";
    case Audit:
      return "audit";
    case Compare:
      return "compare";
    case Split:
      return "split";
    case Join:
      return "join";
    case Assemble:
      return "assemble";
    case Preflight:
      return "preflight";
    case PlanIt:
      return "plan";
    case Simulate:
      return "simulate";
    default:
      throw Error("Unknown action");
  }
}
fs::path destination(const Options& opt, Control op, const std::string& s) {
  auto parent = s.empty() ? fs::current_path() / "dct3-output" : fromText(s);
  if (!s.empty() && !fs::is_directory(parent)) return parent;
  return parent / (std::string(opt.request.model->name) + "-" + opt.command + "-" + now() +
                   (op == Backup || op == Split ? "" : ".fls"));
}
uint32_t address(const std::string& s, const Model& m) {
  auto a = number(s, 16);
  require(a >= Base && a < m.end(), "Enter a CPU address between " + range(Base, m.end()));
  return a;
}
}  // namespace
void parseServiceIdentityLine(const std::string& line, Completion& result) {
  std::string_view text(line);
  if (text.starts_with("FBUS ")) text.remove_prefix(5);
  const size_t imeiAt = text.starts_with("Phone IMEI ")    ? 11
                        : text.starts_with("Service IMEI ") ? 13
                                                            : text.size();
  if (imeiAt < text.size()) {
    result.imei.assign(text.substr(imeiAt, 15));
    auto field = [&](std::string_view name, std::string& dst, size_t chars) {
      auto pos = text.find(name);
      if (pos != std::string_view::npos) dst.assign(text.substr(pos + name.size(), chars));
    };
    field("COBBA ", result.cobba, 8);
    field("MSID ", result.msid, 26);
    field("Flash CRC ", result.flashCrc, 8);
  }
  auto tail = [&](std::string_view name, std::string& dst) {
    if (!text.starts_with(name)) return;
    auto value = text.substr(name.size());
    while (!value.empty() &&
           (value.back() == ' ' || value.back() == '\r' || value.back() == '\t'))
      value.remove_suffix(1);
    if (!value.empty()) dst.assign(value);
  };
  tail("Security code ", result.seccode);
  tail("Product serial ", result.serial);
}
void applyEepromProvisionIdentity(EepromProvisionForm& form, const Completion& result) {
  auto digits = [](std::string_view s) {
    return !s.empty() && std::all_of(s.begin(), s.end(),
                                     [](unsigned char c) { return c >= '0' && c <= '9'; });
  };
  auto hex = [](unsigned char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
  };
  if (result.imei.size() == 15 && digits(result.imei)) form.imei = result.imei;
  if (result.cobba.size() == 8 &&
      std::all_of(result.cobba.begin(), result.cobba.end(),
                  [&](unsigned char c) { return hex(c); }))
    form.cobba = result.cobba;
  if (result.flashCrc.size() == 8 &&
      std::all_of(result.flashCrc.begin(), result.flashCrc.end(),
                  [&](unsigned char c) { return hex(c); }))
    form.flashCrc = result.flashCrc;
  if (result.seccode.size() == 5 && digits(result.seccode)) form.seccode = result.seccode;
}
void applyProvisionIdentity(ProvisionForm& form, const Completion& result) {
  auto digits = [](std::string_view s) {
    return !s.empty() && std::all_of(s.begin(), s.end(),
                                     [](unsigned char c) { return c >= '0' && c <= '9'; });
  };
  auto hex = [](unsigned char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
  };
  if (result.imei.size() == 15 && digits(result.imei)) form.imei = result.imei;
  if (result.cobba.size() == 8 &&
      std::all_of(result.cobba.begin(), result.cobba.end(),
                  [&](unsigned char c) { return hex(c); }))
    form.cobba = result.cobba;
  if (result.seccode.size() == 5 && digits(result.seccode)) form.seccode = result.seccode;
  if (result.serial.size() == 9 &&
      std::all_of(result.serial.begin(), result.serial.end(), [](unsigned char c) {
        return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
      }))
    form.serial = result.serial;
}
Desktop::Desktop(const Options& o) : options(o) {
  auto& m = o.request.model ? *o.request.model : modelOf("8210");
  options.request.model = &m;
  require(!options.geometry || options.geometry->size() == m.size(),
          "Choose an offline chip matching this profile");
  available = ports();
  port = o.request.port.empty() ? (available.size() == 1 ? available.front() : "") : o.request.port;
  source = pathText(o.source);
  output = pathText(o.output);
  first = hex(o.request.start ? o.request.start : Base);
  last = hex(o.request.end ? o.request.end - 1 : m.end() - 1);
  say(std::string(Version) +
          (emulated() ? "    Local emulator    D3FP/1" : "    ESP32 service cable    921600 8N1"),
      Blue);
  say(std::string("Nokia ") + m.name + "  /  " + m.product + "    " + std::to_string(m.mib) +
      " MiB    " + range(Base, m.end()));
  if (*m.note) say(m.note);
  if (!options.files.empty()) {
    advise();
    perform(Inspect);
  } else
    say("Ready. Open a flash file or choose ID to identify the phone.", Good);
}
Desktop::~Desktop() {
  stopping = true;
  if (task.valid()) task.wait();
}
void Desktop::resize(int width, int height) {
  w = width;
  h = height;
  dirty = true;
}
void Desktop::say(const std::string& message, Color color) {
  std::istringstream lines(message);
  std::string line;
  while (std::getline(lines, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    // Preserve the visible rows and the selected bytes while a job reports progress.
    if (logFromEnd || (focus == LogArea && (down == LogArea || anchor != extent))) ++logFromEnd;
    log.push_back({line, color});
    if (log.size() > 3000) {
      log.pop_front();
      if (focus == LogArea) {
        for (auto at : {&anchor, &extent})
          *at = at->row ? TextPoint{at->row - 1, at->byte} : TextPoint{};
      }
    }
  }
  dirty = true;
}
void Desktop::changePhone(const Model& m) {
  options.request.model = &m;
  options.geometry = nullptr;
  first = hex(Base);
  last = hex(m.end() - 1);
  say(std::string("Nokia ") + m.name + "  /  " + m.product + "   " + range(Base, m.end()) + "   " +
          profileStatus(m),
      Blue);
  if (*m.note) say(m.note);
  advise();
}
void Desktop::advise() {
  marker = 0;
  summary.clear();
  if (options.files.empty()) return;
  try {
    for (const auto& path : options.files) {
      auto bytes = readFile(path);
      if (!options.packageCode.empty()) bytes = selectEmbedded(bytes, options.packageCode);
      auto info = inspect(bytes, options.target.custom);
      for (const auto& t : info.tags) {
        if (t.ppm && t.address > Base && t.address < model().preserve()) {
          if (marker && marker != t.address) {
            summary = "Multiple PPM offsets";
            marker = 0;
            return;
          }
          marker = t.address;
        }
        if (summary.empty() || t.ppm)
          summary = (t.product == model().product ? "" : t.product + "   ") + "V " + t.version +
                    (t.pack.empty() ? "" : "   Pack " + t.pack);
      }
    }
  } catch (const std::exception&) {
    summary = "Inspect image";
  }
}
void Desktop::rangePreset(int value) {
  auto& m = model();
  auto ppm = marker ? marker : m.ppm[0];
  uint32_t a = Base, e = m.end();
  if (value == 1) e = ppm;
  if (value == 2) {
    a = ppm;
    e = m.preserve();
  }
  if (value == 3) {
    require(m.settings, "No settings partition in this flash");
    a = m.settings;
  }
  if ((value == 1 || value == 2) && !marker)
    say("Range uses a release example. Check the boundary against your image.");
  first = hex(a);
  last = hex(e - 1);
}
void Desktop::emit(Notice notice) {
  std::lock_guard guard(mutex);
  pending.push_back(std::move(notice));
}
void Desktop::scanRelease(const fs::path& path) {
  say("Checking FIASCO headers and data  " + pathText(path), Blue);
  stopping = false;
  progress = "Checking release";
  percent = 0;
  lastResult = "Working";
  task = std::async(std::launch::async, [this, path] {
    Completion result;
    try {
      auto release = readFiascoFolder(path, nullptr,
                                      [&] { require(!stopping.load(), "Release scan stopped"); });
      for (const auto& warning : release.warnings) emit({"Skipped  " + warning});
      require(!release.packages.empty(),
              "No complete FIASCO package. Try the release folder or Open an individual part.");
      result.packages = std::move(release.packages);
    } catch (const std::exception& e) {
      result.error = e.what();
    }
    return result;
  });
  busy = true;
}
void Desktop::startEeprom(Control op, const fs::path& input) {
  const auto& m = model();
  require(m.board.i2c.kib, "No external EEPROM on this profile");
  // Do not carry over NOR files, scope, fast mode or write permission.
  Options o;
  o.command = "eeprom";
  o.request.model = &m;
  o.request.power = options.request.power;
  o.request.bt2 = options.request.bt2;
  o.request.port = port;
  switch (op) {
    case EeRead: o.eepromAction = "read"; break;
    case EeBackup: o.eepromAction = "backup"; break;
    case EeCheck: o.eepromAction = "check"; break;
    case EeRepair: o.eepromAction = "repair"; break;
    case EeVerify: o.eepromAction = "verify"; break;
    case EeRestore: o.eepromAction = "restore"; break;
    default: throw Error("Unknown EEPROM operation");
  }
  if (op != EeCheck && op != EeRepair)
    require(!port.empty() && !emulated(), "Choose an ESP32 port for the external EEPROM");
  if (eepromInput(op)) {
    require(!input.empty(), "Choose an EEPROM file or backup directory");
    o.files.push_back(input.filename() == "pair.txt" ? input.parent_path() : input);
  }
  if (op != EeCheck && op != EeVerify) {
    auto dir = fromText(output);
    if (!fs::is_directory(dir)) dir = fs::current_path() / "dct3-output";
    o.output = dir / (std::string(m.name) + "-eeprom-" + o.eepromAction + "-" + now() +
                      (op == EeRead || op == EeRepair ? ".bin" : ""));
  }
  if (op == EeRestore) {
    const auto& path = o.files.front();
    const auto review = reviewEeprom(m, path);
    o.approval = review.digest;
    o.request.overwrite = true;
    title = "Restore the entire external EEPROM?";
    body = std::string("Nokia ") + m.name + "    " + m.product + "    " + port + "    " +
           powerName(o.request.power) + "    " + std::to_string(m.board.i2c.bytes()) + " bytes\n" +
           "Source    " + pathText(path) + "\n" +
           (review.handsetBound ? "The handset must match this backup.\n"
                                : "WARNING   Raw file. Check that it belongs to this handset.\n") +
           "WARNING   This replaces identity, settings and calibration.\n\n" +
           "Image SHA-256\n" + review.digest + "\n\n" +
           "Two matching reads will be saved before programming.\n" + pathText(o.output) +
           "\nKeep power connected until the full readback finishes.";
    approved = std::move(o);
    modal = Modal::Question;
    progress = "Waiting for confirmation";
    lastResult = "Review";
    setFocus(Nil);
    return;
  }
  launch(std::move(o), false);
}

void Desktop::start(Control op) {
  Options o = options;
  o.command = op == Write && emulated() ? "emu-flash" : command(op);
  o.request.verifyFull = o.verify;
  o.request.port = port;
  o.source = fromText(source);
  o.request.start = o.request.end = 0;
  o.target.start = o.target.end = 0;
  o.output.clear();
  o.approval.clear();
  if (op == Write || op == Backup || op == Read || op == Split || op == Assemble || op == Join ||
      op == Simulate)
    o.output = destination(o, op, output);
  if (op == Split && address(first, model()) != Base) o.target.start = address(first, model());
  if (op == Read || (op == Verify && o.source.empty())) o.request.start = address(first, model());
  if (op == Read) o.request.end = address(last, model()) + 1;
  if (op == Write || op == Simulate || op == PlanIt || (op == Verify && !o.source.empty())) {
    if (o.target.scope == Scope::Range || o.target.scope == Scope::Erase)
      o.target.start = address(first, model());
    if (o.target.scope == Scope::Erase) {
      o.target.end = address(last, model()) + 1;
      o.files.clear();
      o.packageCode.clear();
    }
  }
  if (op == Write) {
    require(!port.empty(), "Select a port");
    require(!fs::exists(o.output), "Choose a fresh readback path");
    approved = o;
    // Review is read-only. Approval to change settings only comes
    // from the separate button on the resulting warning dialog.
    o.request.overwrite = true;
  }
  if (op == Compare && o.files.size() == 1 && !o.source.empty()) {
    auto p = o.source;
    if (fs::is_directory(p))
      p /= "A.fls";
    else if (p.filename() == "pair.txt")
      p = p.parent_path() / "A.fls";
    require(o.packageCode.empty(),
            "Assemble the selected pack first to compare with a flat file");
    o.files.insert(o.files.begin(), p);
  }
  launch(std::move(o), op == Write);
}

void Desktop::launch(Options o, bool ask) {
  std::string label = ask ? "Review write" : o.command;
  if (o.command == "eeprom") label += " " + o.eepromAction;
  say("> " + label, Blue);
  if (!o.output.empty()) say("Output  " + pathText(o.output));
  progress = label;
  percent = 0;
  lastResult = "Working";
  stopping = false;
  task = std::async(std::launch::async, [this, o, ask] {
    Completion result;
    try {
      Observer obs{
          [this](const std::string& line) { emit({line}); },
          [this](const std::string& label, uint32_t n, uint32_t total) { emit({label, n, total}); },
          [this] { return stopping.load(); }};
      if (ask) {
        if (o.fast) {
          auto r = fastReview(o, obs, nullptr);
          if (!r.checksumIssues.empty() && !o.allowChecksumMismatch) {
            result.checksumPrompt = true;
            result.checksumIssues = std::move(r.checksumIssues);
            result.pending = o;
            return result;
          }
          auto& p = r.changes;
          auto& m = *r.model;
          std::string checksumNote;
          for (const auto& issue : r.checksumIssues)
            checksumNote += "WARNING: Image checksum mismatch: " + issue + "\n";
          result.overwrite = r.touchesSettings;
          result.digest = r.digest;
          result.review =
              std::string("Nokia ") + m.name + "    " + m.product + "    " + r.chip->name + "\n" +
              o.request.port + "    " +
              (r.emulated ? "Emulator" : powerName(o.request.power)) +
              "    FAST WRITE    " + ScopeLabels[int(o.target.scope)] + "\n" +
              quantity(p.changes, "changed byte") + "    " + quantity(p.eraseCount, "erase") +
              "    " + quantity(p.programCount, "page") + "\n" +
              (r.backupPath.empty()
                   ? "No backup image recorded; failure requires a full re-flash.\n"
                   : "Backup image  " + pathText(r.backupPath) + "\n") +
              (r.warning.empty() ? "" : r.warning + "\n") + checksumNote +
              std::string(
                  result.overwrite
                      ? "WARNING   Overwriting EEPROM can destroy the IMEI, identity and calibration."
                  : m.settings ? "EEPROM is not touched by this scope."
                               : "Settings are external to this flash.") +
              "\n\nFinal SHA-256\n" + result.digest + "\n\n" +
              (o.verify ? "Loader block CRC check + full readback will run."
                        : "Loader verifies every block by CRC; no pre-read or wire readback.") +
              "\n" +
              (r.emulated
                   ? (o.stay ? "The emulator will remain parked after the write."
                             : "The emulator will boot the written image.")
                   : "Keep power and both cables connected until the write finishes.");
        } else {
          auto reviewData = review(o, obs, true);
          if (!reviewData.checksumIssues.empty() && !o.allowChecksumMismatch) {
            result.checksumPrompt = true;
            result.checksumIssues = std::move(reviewData.checksumIssues);
            result.pending = o;
            return result;
          }
          auto& p = reviewData.changes;
          auto& m = *reviewData.source.model;
          std::string checksumNote;
          for (const auto& issue : reviewData.checksumIssues)
            checksumNote += "WARNING: Image checksum mismatch: " + issue + "\n";
          bool emu = reviewData.source.emulated;
          result.overwrite = changesSettings(m, reviewData.source.data, reviewData.desired);
          if (emu) result.sourceDigest = hash(reviewData.source.data);
          result.digest = reviewData.digest;
          result.review =
              std::string("Nokia ") + m.name + "    " + m.product + "    " +
              reviewData.source.chip->name + "\n" + o.request.port + "    " +
              (emu ? "Emulator" : powerName(o.request.power)) + "    " +
              ScopeLabels[int(o.target.scope)] + "\n" + quantity(p.changes, "changed byte") +
              "    " + quantity(p.eraseCount, "erase") + "    " +
              quantity(p.programCount, "page") + "\n" +
              (reviewData.warning.empty() ? "" : reviewData.warning + "\n") + checksumNote +
              std::string(
                  result.overwrite
                      ? "WARNING   Overwriting EEPROM can destroy the IMEI, identity and calibration."
                  : m.settings ? "EEPROM will be preserved."
                               : "Settings are external to this flash.") +
              "\n\nFinal SHA-256\n" + result.digest + "\n\n" +
              (emu ? (o.stay ? "The emulator will remain parked after verification."
                             : "The emulator will boot the verified image.")
                   : "Keep power and both cables connected until verification finishes.");
        }
      } else if (o.command == "status" && emulatorPort(o.request.port)) {
        auto req = o.request;
        req.model = nullptr;
        auto cable = connectEmulator(req.port);
        Session session(*cable, req, obs);
        result.detected = session.request.model;
      } else {
        if (o.command == "inspect" && o.files.size() == 1 && o.packageCode.empty() &&
            !o.target.custom) {
          const auto& path = o.files.front();
          auto data = readFile(path);
          if (data.front() == 11) result.packages = embeddedPacks(data, path);
        }
        if (result.packages.empty()) run(o, obs);
        if (o.command == "backup") result.pair = o.output;
      }
    } catch (const std::exception& e) {
      result.error = e.what();
    }
    return result;
  });
  busy = true;
}
void Desktop::tick() {
  if (!busy) return;
  const bool finished = task.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
  std::deque<Notice> changes;
  {
    std::lock_guard guard(mutex);
    changes.swap(pending);
  }
  for (auto& n : changes) {
    if (n.total) {
      percent = unsigned(100ull * n.done / n.total);
      progress = n.message + "    " + std::to_string(n.done) + " / " + std::to_string(n.total);
    } else {
      bool prompt = n.message.starts_with("ARMED") || n.message.starts_with("WAIT");
      if (prompt) progress = n.message;
      say(n.message, prompt || n.message.starts_with("WARNING") ? Red
                     : n.message.starts_with("Verified")        ? Good
                                                                : 0x000040);
    }
    dirty = true;
  }
  if (finished) endTask(task.get());
}
void Desktop::endTask(Completion result) {
  busy = false;
  dirty = true;
  if (!result.error.empty()) {
    say(result.error, Red);
    progress = stopping ? "Stopped" : result.error;
    lastResult = stopping ? "Stopped" : "Error";
  } else if (!result.cobba.empty() || !result.imei.empty() || !result.msid.empty() ||
             !result.flashCrc.empty() || !result.seccode.empty() || !result.serial.empty() ||
             result.forProvision || result.forEepromProvision) {
    if (!result.cobba.empty()) {
      provisionForm.cobba = result.cobba;
      serviceForm.cobba = result.cobba;
      eepromForm.cobba = result.cobba;
      say("COBBA " + result.cobba, Good);
    }
    if (!result.imei.empty()) serviceForm.imei = result.imei;
    if (!result.msid.empty()) serviceForm.msid = result.msid;
    if (!result.flashCrc.empty()) serviceForm.flashCrc = result.flashCrc;
    if (result.forProvision) {
      applyProvisionIdentity(provisionForm, result);
      say("Provision identity fields updated from handset", Good);
    }
    if (result.forEepromProvision) {
      applyEepromProvisionIdentity(eepromForm, result);
      say("EEPROM provision identity fields updated from handset", Good);
    }
    percent = 100;
    progress = "Ready";
    lastResult = "Done";
  } else if (!result.provisioned.empty() && !stopping) {
    options.files = {result.provisioned};
    options.packageCode.clear();
    options.target.scope = Scope::Full;
    options.target.custom = false;
    options.request.overwrite = true;
    advise();
    if (!source.empty() || options.fast) {
      output.clear();
      say(options.fast ? "Reviewing fast write of provisioned image" : "Reviewing write against Base  " + source,
          Blue);
      start(Write);
    } else {
      say("Choose a Base backup or enable Fast write, then Write to flash the provisioned image.",
          Blue);
      percent = 100;
      progress = "Ready";
      lastResult = "Done";
    }
  } else if (!result.eepromImage.empty() && !stopping) {
    say("EEPROM identity image ready  " + pathText(result.eepromImage), Good);
    percent = 100;
    progress = "Ready";
    lastResult = "Done";
  } else if (!result.packages.empty() && !stopping && !exitPending) {
    packages = std::move(result.packages);
    std::vector<Item> rows;
    for (size_t i = 0; i < packages.size(); ++i)
      rows.push_back({packages[i].summary(), Package, int(i)});
    progress = "Select a FIASCO language pack";
    lastResult = "Choose";
    say(quantity(packages.size(), "checked package") + ". Select a language pack.", Blue);
    popup(Package, std::move(rows), 0, std::min(760, w - 42));
  } else if (result.checksumPrompt && !stopping) {
    approved = std::move(result.pending);
    checksumQuestion = true;
    std::string lines = "Image checksum mismatch detected.\n\n";
    for (const auto& issue : result.checksumIssues) lines += "WARNING   " + issue + "\n";
    lines += "\nFix the checksums in the target image, or continue without fixing.\n"
             "Continuing with a damaged image may leave the handset unbootable.";
    title = "Image checksum mismatch";
    body = std::move(lines);
    modal = Modal::Question;
    progress = "Waiting for checksum choice";
    lastResult = "Review";
  } else if (!result.digest.empty() && !stopping) {
    approved.approval = result.digest;
    approved.reviewedSource = result.sourceDigest;
    approved.request.overwrite = result.overwrite;
    title = emulated() ? "Program the emulator?" : "Program the connected phone?";
    body = result.review;
    modal = Modal::Question;
    progress = "Waiting for confirmation";
    lastResult = "Review";
  } else {
    if (result.detected && std::string_view(result.detected->name) != model().name)
      changePhone(*result.detected);
    if (!result.pair.empty()) {
      source = pathText(result.pair);
      options.geometry = nullptr;
    }
    percent = 100;
    progress = "Ready";
    lastResult = "Done";
  }
  if (exitPending) close = true;
}
void Desktop::readCobba(bool forService) {
  if (busy) return;
  require(!port.empty(), "Select a port");
  require(!emulated(), "Emulator has no HPI COBBA read; enter COBBA manually");
  say(options.request.power == Power::Button
          ? "Read COBBA. Leave the phone off and press power briefly at ARMED."
          : "Read COBBA. Switch the phone off. The charger relay starts the loader.",
      Blue);
  stopping = false;
  progress = "Reading COBBA";
  percent = 0;
  lastResult = "Working";
  task = std::async(std::launch::async, [this, forService] {
    Completion result;
    try {
      Options o = options;
      o.command = "cobba";
      o.request.port = port;
      o.request.model = options.request.model;
      o.request.power = options.request.power;
      std::string serial;
      Observer obs{
          [this, &serial](const std::string& line) {
            if (line.rfind("COBBA ", 0) == 0) serial = line.substr(6);
            emit({line});
          },
          [this](const std::string& label, uint32_t n, uint32_t total) {
            emit({label, n, total});
          },
          [this] { return stopping.load(); }};
      run(o, obs);
      result.cobba = serial;
      result.cobbaForService = forService;
    } catch (const std::exception& e) {
      result.error = e.what();
    }
    return result;
  });
  busy = true;
}

void Desktop::buildProvision() {
  if (busy) return;
  require(!provisionForm.imei.empty(), "Enter the IMEI");
  const bool hasBase = !provisionForm.base.empty();
  const bool hasParts = !provisionForm.mcu.empty() || !provisionForm.ppm.empty() ||
                        !provisionForm.eeprom.empty();
  if (hasBase)
    require(!hasParts, "Use either Base or MCU/PPM/EEPROM, not both");
  else
    require(!provisionForm.mcu.empty() && !provisionForm.ppm.empty() &&
                !provisionForm.eeprom.empty(),
            "Choose a Base image or MCU, PPM and virgin EEPROM");
  require(!provisionForm.cobba.empty() || !port.empty(),
          "Enter COBBA or select a port for a live read");
  if (provisionForm.cobba.empty() && emulated())
    throw Error("Emulator has no HPI COBBA read; enter COBBA manually");
  fs::path outPath =
      provisionForm.output.empty()
          ? fs::current_path() / "dct3-output" /
                (std::string(model().name) + "-provisioned-" + now() + ".fls")
          : fromText(provisionForm.output);
  require(!fs::exists(outPath), "Choose a fresh provision output path");
  provisionForm.output = pathText(outPath);
  Options o = options;
  o.command = "provision";
  o.request.port = provisionForm.cobba.empty() ? port : "";
  o.request.power = options.request.power;
  o.request.model = options.request.model;
  o.source = fromText(provisionForm.base);
  o.mcu = fromText(provisionForm.mcu);
  o.ppm = fromText(provisionForm.ppm);
  o.eeprom = fromText(provisionForm.eeprom);
  o.imei = provisionForm.imei;
  o.cobba = provisionForm.cobba;
  o.seccode = provisionForm.seccode.empty() ? "12345" : provisionForm.seccode;
  o.serial = provisionForm.serial;
  o.output = outPath;
  o.msid.clear();
  o.flashCrc.clear();
  o.files.clear();
  o.packageCode.clear();
  modal = Modal::Closed;
  owner = Nil;
  setFocus(Nil);
  dirty = true;
  stopping = false;
  progress = "Provisioning";
  percent = 0;
  lastResult = "Working";
  task = std::async(std::launch::async, [this, o, outPath] {
    Completion result;
    try {
      Observer obs{
          [this](const std::string& line) { emit({line}); },
          [this](const std::string& label, uint32_t n, uint32_t total) {
            emit({label, n, total});
          },
          [this] { return stopping.load(); }};
      run(o, obs);
      result.provisioned = outPath;
    } catch (const std::exception& e) {
      result.error = e.what();
    }
    return result;
  });
  busy = true;
}

void Desktop::buildEepromProvision() {
  if (busy) return;
  require(!eepromForm.input.empty(), "Choose an EEPROM image or backup directory");
  require(!eepromForm.imei.empty(), "Enter the IMEI");
  require(!eepromForm.cobba.empty(), "Enter the COBBA serial");
  fs::path outPath =
      eepromForm.output.empty()
          ? fs::current_path() / "dct3-output" /
                (std::string(model().name) + "-eeprom-provision-" + now() + ".bin")
          : fromText(eepromForm.output);
  require(!fs::exists(outPath), "Choose a fresh provision output path");
  eepromForm.output = pathText(outPath);
  Options o;
  o.command = "eeprom";
  o.eepromAction = "provision";
  o.request.model = options.request.model;
  o.request.power = options.request.power;
  o.files = {fromText(eepromForm.input)};
  o.imei = eepromForm.imei;
  o.cobba = eepromForm.cobba;
  o.flashCrc = eepromForm.flashCrc;
  o.seccode = eepromForm.seccode.empty() ? "12345" : eepromForm.seccode;
  o.output = outPath;
  modal = Modal::Closed;
  owner = Nil;
  setFocus(Nil);
  dirty = true;
  stopping = false;
  progress = "Provisioning EEPROM";
  percent = 0;
  lastResult = "Working";
  task = std::async(std::launch::async, [this, o, outPath] {
    Completion result;
    try {
      Observer obs{
          [this](const std::string& line) { emit({line}); },
          [this](const std::string& label, uint32_t n, uint32_t total) {
            emit({label, n, total});
          },
          [this] { return stopping.load(); }};
      run(o, obs);
      result.eepromImage = outPath;
    } catch (const std::exception& e) {
      result.error = e.what();
    }
    return result;
  });
  busy = true;
}

void Desktop::runService(bool write, bool forProvision, bool forEepromProvision) {
  if (busy) return;
  require(!port.empty(), "Select a port");
  if (forProvision || forEepromProvision)
    require(!emulated(), "Read identity needs a physical ESP32 bridge");
  if (write) {
    require(!serviceForm.imei.empty(), "Enter the IMEI");
  }
  Options o = options;
  o.command = "service";
  o.request.port = port;
  o.request.power = options.request.power;
  o.request.model = options.request.model;
  o.bus = (forProvision        ? provisionForm.fbus
           : forEepromProvision ? eepromForm.fbus
                                : serviceForm.fbus)
              ? "fbus"
              : "mbus";
  o.readService = !write;
  if (write) {
    o.imei = serviceForm.imei;
    o.cobba = serviceForm.cobba;
    o.msid = serviceForm.msid;
    o.flashCrc = serviceForm.flashCrc;
    o.simlock = serviceForm.simlock;
    o.verifyOnly = serviceForm.verifyOnly;
    o.resetSettings = serviceForm.resetSettings;
  }
  if (write) {
    modal = Modal::Closed;
    owner = Nil;
    setFocus(Nil);
  }
  dirty = true;
  stopping = false;
  progress = write ? "Service identity write" : "Service identity read";
  percent = 0;
  lastResult = "Working";
  task = std::async(std::launch::async, [this, o, forProvision, forEepromProvision] {
    Completion result;
    result.forProvision = forProvision;
    result.forEepromProvision = forEepromProvision;
    try {
      Observer obs{
          [this, &result](const std::string& line) {
            parseServiceIdentityLine(line, result);
            emit({line});
          },
          [this](const std::string& label, uint32_t n, uint32_t total) {
            emit({label, n, total});
          },
          [this] { return stopping.load(); }};
      run(o, obs);
    } catch (const std::exception& e) {
      result.error = e.what();
    }
    return result;
  });
  busy = true;
}

void Desktop::quit() {
  if (busy) {
    exitPending = true;
    perform(Stop);
  } else
    close = true;
}
void Desktop::drop(std::vector<fs::path> paths) {
  if (paths.empty() || busy || modal != Modal::Closed) return;
  if (paths.size() == 1 && fs::is_directory(paths[0]) &&
      !fs::is_regular_file(paths[0] / "pair.txt")) {
    scanRelease(paths[0]);
    dirty = true;
    return;
  }
  if (paths.size() == 1 && (fs::is_directory(paths[0]) || paths[0].filename() == "pair.txt")) {
    source = pathText(paths[0]);
    options.geometry = nullptr;
    dirty = true;
    return;
  }
  options.files = std::move(paths);
  options.packageCode.clear();
  advise();
  perform(Inspect);
}
void Desktop::perform(Control id, int value) {
  dirty = true;
  if (busy && id != Stop && id != Exit && id != PageUp && id != PageDown && id != ScrollTrack)
    return;
  try {
    doAction(id, value);
  } catch (const std::exception& e) {
    if (modal == Modal::Browser)
      error = e.what();
    else {
      say(e.what(), Red);
      progress = e.what();
      lastResult = "Error";
    }
  }
}
void Desktop::doAction(Control id, int value) {
  switch (id) {
    case Provision:
      if (provisionForm.output.empty() || fs::exists(fromText(provisionForm.output)))
        provisionForm.output =
            pathText(fs::current_path() / "dct3-output" /
                     (std::string(model().name) + "-provisioned-" + now() + ".fls"));
      if (provisionForm.cobba.empty() && !serviceForm.cobba.empty())
        provisionForm.cobba = serviceForm.cobba;
      modal = Modal::Provision;
      owner = Nil;
      setFocus(ProvImei);
      dirty = true;
      return;
    case SerialMemoryMenu: {
      const auto& chip = model().board.i2c;
      if (!chip.kib) {
        alert("External EEPROM", std::string(model().name) +
              " has no separate EEPROM in this profile.\nUse Backup to save the NOR image.");
        return;
      }
      const auto size = std::to_string(chip.kib) + " KiB";
      popup(SerialMemoryMenu, {{"Back up " + size + " twice", EeBackup},
                               {"Read " + size + " once", EeRead},
                               {"Check file checksums...", EeCheck},
                               {"Repair a copy...", EeRepair},
                               {"Provision identity offline...", EeProvision},
                               {"Compare with phone...", EeVerify},
                               {"Restore entire EEPROM...", EeRestore}}, 0, 240);
      return;
    }
    case EeRead:
    case EeBackup:
      startEeprom(id);
      return;
    case EeCheck:
    case EeRepair:
    case EeVerify:
    case EeRestore:
      browse(id);
      return;
    case EeProvision: {
      if (eepromForm.output.empty() || fs::exists(fromText(eepromForm.output)))
        eepromForm.output =
            pathText(fs::current_path() / "dct3-output" /
                     (std::string(model().name) + "-eeprom-provision-" + now() + ".bin"));
      if (eepromForm.imei.empty())
        eepromForm.imei = !serviceForm.imei.empty() ? serviceForm.imei : provisionForm.imei;
      if (eepromForm.cobba.empty())
        eepromForm.cobba = !serviceForm.cobba.empty() ? serviceForm.cobba : provisionForm.cobba;
      if (eepromForm.flashCrc.empty() && !serviceForm.flashCrc.empty())
        eepromForm.flashCrc = serviceForm.flashCrc;
      modal = Modal::EepromProvision;
      owner = Nil;
      setFocus(EepImei);
      dirty = true;
      return;
    }
    case EepInputBrowse:
      browse(id);
      return;
    case EepReadCobba:
      readCobba(false);
      return;
    case EepReadIdentity:
      runService(false, false, true);
      return;
    case EepFbus:
      eepromForm.fbus = !eepromForm.fbus;
      return;
    case EepBuild:
      buildEepromProvision();
      return;
    case Service:
      if (serviceForm.imei.empty() && !provisionForm.imei.empty())
        serviceForm.imei = provisionForm.imei;
      if (serviceForm.cobba.empty() && !provisionForm.cobba.empty())
        serviceForm.cobba = provisionForm.cobba;
      modal = Modal::Service;
      owner = Nil;
      setFocus(SvcImei);
      dirty = true;
      return;
    case PowerOffPhone: {
      require(!port.empty(), "Select a port");
      require(!emulated(), "MBUS power-off needs a physical ESP32 bridge");
      Options o = options;
      o.command = "service";
      o.request.port = port;
      o.request.power = options.request.power;
      o.request.model = options.request.model;
      o.bus = "mbus";
      o.powerOffService = true;
      o.readService = false;
      o.files.clear();
      o.packageCode.clear();
      launch(std::move(o), false);
      return;
    }
    case ProvBaseBrowse:
    case ProvMcuBrowse:
    case ProvPpmBrowse:
    case ProvEepromBrowse:
      browse(id);
      return;
    case ProvReadCobba:
      readCobba(false);
      return;
    case ProvReadIdentity:
      runService(false, true);
      return;
    case ProvFbus:
      provisionForm.fbus = !provisionForm.fbus;
      return;
    case ProvBuild:
      buildProvision();
      return;
    case SvcReadCobba:
      readCobba(true);
      return;
    case SvcRead:
      runService(false);
      return;
    case SvcWrite:
      runService(true);
      return;
    case SvcSimlock:
      serviceForm.simlock = !serviceForm.simlock;
      return;
    case SvcVerifyOnly:
      serviceForm.verifyOnly = !serviceForm.verifyOnly;
      return;
    case SvcFbus:
      serviceForm.fbus = !serviceForm.fbus;
      return;
    case SvcReset:
      serviceForm.resetSettings = !serviceForm.resetSettings;
      return;
    case FastWrite:
      options.fast = !options.fast;
      options.verify = !options.fast;
      say(options.fast ? "Fast write enabled: no pre-read or backup; loader CRC verifies blocks."
                       : "Safe write enabled: Base backup and full verification.",
          Blue);
      return;
    case VerifyFull:
      options.verify = !options.verify;
      say(options.verify ? "Full readback verification enabled."
                         : "Full readback verification disabled; loader block CRCs remain.",
          Blue);
      return;
    case CompressRead:
      options.request.compressRead = !options.request.compressRead;
      say(options.request.compressRead
              ? "Compressed reads enabled: model BusC + SRAM probe, LZ4 with raw fallback."
              : "Compressed reads disabled: raw RS01 reads.",
          Blue);
      return;
    case CompressWrite:
      options.request.compressWrite = !options.request.compressWrite;
      say(options.request.compressWrite
              ? "Compressed writes enabled: model BusC + SRAM probe, LZ4 with raw fallback."
              : "Compressed writes disabled: raw RS01 writes.",
          Blue);
      return;
    case Menu:
      chooseMenu(value);
      return;
    case Phone: {
      std::vector<Item> list;
      int current = 0;
      for (auto& m : models) {
        if (std::string_view(model().name) == m.name) current = int(list.size());
        list.push_back(
            {std::string(m.name) + "    " + m.product + "    " + std::to_string(m.mib) + " MiB",
             Phone, int(list.size())});
      }
      popup(Phone, std::move(list), current, 215);
      return;
    }
    case PortList: {
      available = ports();
      std::vector<Item> list;
      available.push_back("emu:8210");
      if (emulated() && port != "emu:8210") available.push_back(port);
      for (auto& s : available) list.push_back({s, PortList, int(list.size())});
      if (list.empty()) {
        say("No USB ports found. Type a device path or COM port.");
        setFocus(Port);
        return;
      }
      int current = int(std::find(available.begin(), available.end(), port) - available.begin());
      popup(PortList, std::move(list), current, 216);
      return;
    }
    case Refresh:
      if (emulated()) {
        start(State);
        return;
      }
      available = ports();
      if (available.size() == 1) port = available[0];
      if (available.empty()) port.clear();
      say("USB serial ports found  " + std::to_string(available.size()));
      return;
    case Mode: {
      std::vector<Item> list;
      for (auto s : ScopeLabels) list.push_back({s, Mode, int(list.size())});
      popup(Mode, std::move(list), int(options.target.scope), 171);
      return;
    }
    case ChipList: {
      std::vector<Item> list = {{"Automatic from backup", ChipList, -1}};
      int current = 0;
      for (size_t i = 0; i < std::size(chips); ++i) {
        auto& c = chips[i];
        if (c.size() != model().size() || !c.stationWritable()) continue;
        if (options.geometry && options.geometry->id == c.id) current = int(list.size());
        list.push_back({hex(c.id, 8) + "   " + c.name, ChipList, int(i)});
      }
      popup(ChipList, std::move(list), current, 280);
      return;
    }
    case Relay:
    case Button:
      if (emulated()) {
        available = ports();
        port = available.size() == 1 ? available.front() : "";
      }
      options.request.power = id == Relay ? Power::Charger : Power::Button;
      say(id == Relay ? "Charger mode. Use a relay board on GPIO21 and remove the battery."
                      : "Button mode. Fit the battery, unplug the charger and press power briefly at each ARMED.");
      return;
    case Emulator:
      if (!emulated()) port = "emu:8210";
      say("Local emulator selected. Detect reads its profile. Run returns control to the handset.",
          Blue);
      return;
    case Lcd:
      if (model().panel == Panel::None) throw Error("No display loader for this profile");
      options.request.lcd = !lcd();
      if (lcd() && !emulated() && !displayTested(model()))
        say("This display has no bench record. Test it with a short read.");
      return;
    case Stay:
      options.stay = !options.stay;
      return;
    case ImageFile:
      browse(Open);
      return;
    case Chips:
      perform(ChipList);
      return;
    case Custom:
      require(options.packageCode.empty(), "Open a flat image before selecting Custom");
      options.target.custom = !options.target.custom;
      advise();
      return;
    case Region:
      rangePreset(value);
      return;
    case Open:
    case Package:
    case Add:
    case PickSource:
    case PickOutput:
    case SaveLog:
      browse(id);
      return;
    case ClearFiles:
      options.files.clear();
      options.packageCode.clear();
      advise();
      return;
    case ClearBase:
      source.clear();
      return;
    case ClearOutput:
      output.clear();
      return;
    case ClearLog:
      if (focus == LogArea) setFocus(Nil);
      log.clear();
      logFromEnd = 0;
      return;
    case Help:
      alert("Quick start",
            "1   Select the handset model and ESP32 port. Check tests the bridge.\n"
            "2   Charger relay needs a relay board and no battery. For Power button,\n"
            "     use a charged battery and press power briefly when ARMED appears.\n"
            "3   ID reads the flash and COBBA IDs. Backup compares two full reads.\n"
            "4   Also back up any separate I2C chip under Phone > External EEPROM.\n"
            "5   Choose the verified backup as Base. Open the image or use File >\n"
            "     FIASCO package. Plan and Simulate work offline. End is inclusive.\n"
            "6   Review the changes and digest before Write. Fast skips the pre-read\n"
            "     and initial backup. Enable Verify for a complete readback.\n\n"
            "Flash > Provision image prepares a copy with the handset's identity.\n"
            "Phone > Service / identity uses MBUS or FBUS on a powered phone.\n"
            "Phone > Power off phone (MBUS) sends the CE/1D power-down test.\n"
            "For an emulator with FLASHPORT=8210, choose Emulator and Detect.\n\n"
            "F2 ID    F3 Read    F4 Backup    F5 Plan    F6 Simulate    F7 Verify\n"
            "Drag over messages or click a status field. Ctrl+C copies the selection.\n"
            "Ctrl+A selects all messages. End returns to the latest message.\n"
            "Ctrl+O Open    Ctrl+S Save log    Esc Close menu / request stop");
      return;
    case About:
      alert("About DCT3 Flasher",
            std::string(Version) +
                "\n\nNative C++ desktop and command line\nESP32 synchronous service "
                "interface\n\nSelect a board profile for wiring and memory layout.\n"
                "The station selects the NOR driver from the detected chip ID.\n"
                "See the README for hardware tests and docs/native.md for recovery.");
      return;
    case Profile: {
      auto& m = model();
      alert("Selected profile",
            std::string("Nokia ") + m.name + "   " + m.product + "   " + profileStatus(m) +
                "\n\nFlash    " + range(Base, m.end()) + "\nPPM     " +
                hex(marker ? marker : m.ppm[0]) + (marker ? "  (image)" : "  (example)") +
                "\nSettings    " +
                (m.settings ? range(m.settings, m.end()) : m.board.i2c.kib
                    ? "I2C EEPROM    " + std::to_string(m.board.i2c.kib) + " KiB" : "Unknown") +
                (m.mib == 4 ? (m.invertedA21() ? "\nFlash wiring    Inverted A21" :
                                                "\nFlash wiring    Direct A21") : "") +
                "\nLoader    " + (m.config ? hex(0x2000 | m.config, 4) : "Unknown") +
                "\nOffline chip    " +
                (options.geometry ? options.geometry->name : "From backup or assumed C3 top boot") +
                "\n\n" + m.note);
      return;
    }
    case ChecksumFix:
    case ChecksumContinue: {
      if (modal != Modal::Question || !checksumQuestion) return;
      Options next = approved;
      if (id == ChecksumFix) {
        next.fixChecksums = true;
        next.allowChecksumMismatch = false;
      } else {
        next.fixChecksums = false;
        next.allowChecksumMismatch = true;
      }
      next.approval.clear();
      next.reviewedSource.clear();
      modal = Modal::Closed;
      checksumQuestion = false;
      approved = next;
      setFocus(Nil);
      launch(std::move(next), true);
      return;
    }
    case Stop:
      if (busy && !stopping.exchange(true)) {
        say("Stopping at the next safe boundary. Keep power connected.", Red);
        progress = "Stop requested";
      }
      return;
    case Exit:
      quit();
      return;
    case Cancel:
      dismiss();
      return;
    case Confirm: {
      if (modal == Modal::Question) {
        modal = Modal::Closed;
        setFocus(Nil);
        launch(std::move(approved), false);
        approved = Options{};
      } else
        dismiss();
      return;
    }
    case Choice:
      selectItem(value);
      return;
    case UpOne:
      readFolder(folder.parent_path());
      return;
    case Folder:
      chooseFile(true);
      return;
    case NewFolder: {
      require(!browserText.empty(), "Enter a new folder name");
      fs::path target = folder / fromText(browserText);
      require(!fromText(browserText).is_absolute(), "Enter a folder name, not a full path");
      std::error_code ec;
      require(!fs::exists(target, ec), "Folder or file already exists");
      require(fs::create_directory(target, ec), "Cannot create folder");
      readFolder(target);
      return;
    }
    case FileItem:
      if (value >= 0 && value < int(entries.size())) {
        highlight = value;
        browserText = entries[value].name;
        setFocus(PathInput, false);
      }
      return;
    case SelectPath:
      chooseFile(false);
      return;
    case PageUp:
    case PageDown:
      selectScroll(id == PageUp ? -1 : 1);
      return;
    case ScrollTrack:
      selectScroll(value);
      return;
    case Nil:
    case LogArea:
    case StatusArea:
    case Port:
    case First:
    case Last:
    case Source:
    case Output:
    case PathInput:
    case ProvBase:
    case ProvMcu:
    case ProvPpm:
    case ProvEeprom:
    case ProvImei:
    case ProvCobba:
    case ProvSeccode:
    case ProvSerial:
    case ProvOutput:
    case SvcImei:
    case SvcCobba:
    case SvcMsid:
    case SvcFlashCrc:
      return;
    default:
      start(id);
      return;
  }
}
}  // namespace dct3::ui
