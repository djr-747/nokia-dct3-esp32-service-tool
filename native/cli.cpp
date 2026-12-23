#include "app.hpp"
#include <map>
#include <set>
#include <sstream>
#include <algorithm>

namespace dct3 {
std::string help() {
  return std::string(Version) +
#ifdef DCT3_USB_ONLY
      "  (USB and offline)\nUsage  dct3 COMMAND [options] [file ...]"
#else
      "\nUsage  dct3 [image] | dct3 gui [options] [image ...]\n"
      "       dct3 COMMAND [options] [file ...]"
#endif
      R"(

Offline
  models [--detail] | chips | ports
  layout --model M --chip ID [--detail]    CPU, dump and chip sector addresses
  layout --base DIR [--detail]             Use the board and chip from a backup
  inspect [--custom] FILE ...        Decode flat images or DCT3 FIASCO
  fiasco [--model M] FILE|DIR        List checked MCU and PPM combinations
  compare FILE FILE                  Compare bytes and SHA-256
  audit --base DIR [READBACK]        Recheck backup pair and optional restore
  split --model M -o DIR [--start PPM] FILE
  join --model M -o FILE MCU PPM [SETTINGS]
  assemble --model M -o FILE PACK ...        DCT3 FIASCO, holes = FF
  plan --model M --base SOURCE [options] [IMAGE ...]
  simulate --model M --base SOURCE [-o FILE] [options] [IMAGE ...]
  provision --model M --mcu FILE --ppm FILE --eeprom FILE --imei IMEI
            [--cobba HEX] [--port PORT [--power charger|button]]
            [-o FILE] [--flash-crc HEX] [--seccode 12345] [--serial 9CHAR]
  provision --model M --base IMAGE_OR_BACKUP --imei IMEI
            [--cobba HEX] [--port PORT [--power charger|button]]
            [-o FILE] [--flash-crc HEX] [--seccode 12345] [--serial 9CHAR]
  cobba --port PORT --model M [--power charger|button]
  service --port PORT --model M --imei IMEI [--cobba HEX] [--flash-crc HEX] [--simlock]
          [--no-reset] [--verify-only] [--power charger|button] [--bus mbus|fbus]
  service --port PORT --model M --read [--power charger|button] [--bus mbus|fbus]
  service --port PORT --model M --power-off [--power charger|button]
          Send MBUS phone power-down (CE/1D) and exit

)"
#ifndef _WIN32
      "  bridge --port PORT --bus mbus|fbus [--link COM_PATH | --tty DEVICE]\n"
      "         [--echo wire|local|off]  Linux PTY for serial tools. Echo applies to MBUS.\n\n"
#endif
      R"(In-flash image checks (select the board with --model M)
  image check --model M FILE           Report MCU/PPM/PMM/EEPROM checksums and identity
  image fix   --model M FILE -o FILE   Repair checksums, security IMEI mirror and security code
               [--fix-imei] [--fix-seccode] [--clear-seccode-counter]
               Without --fix-* flags, checksums, IMEI mirror and security code are repaired.

KNK container (16-byte little-endian KNOK header plus flat flash bytes)
  knk info FILE                        Show start address, type, payload SHA-256
  knk import FILE -o FLAT              Strip the header to a flat image
  knk export --start HEX [--full] FILE -o FILE  Wrap a flat image; full must use 200000

External I2C EEPROM (select a board with --model M)
  eeprom read    --port PORT -o FILE             One complete binary image
  eeprom backup  --port PORT -o DIR              Two matching reads and manifest
  eeprom verify  --port PORT FILE|DIR            Compare the complete EEPROM
  eeprom check   FILE|DIR                        Check known record checksums
  eeprom repair  FILE|DIR -o FILE                Save a corrected copy offline
  eeprom provision --model M --imei IMEI --cobba HEX [--msid HEX] [--flash-crc HEX]
                   [--seccode 12345] FILE|DIR -o FILE
                                                 Write a coherent identity offline
  eeprom restore --port PORT FILE|DIR -o NEW_DIR --overwrite-eeprom --confirm SHA256
                 [--base PAIR]  Require the same phone and unchanged original bytes
  eeprom refresh --port PORT PAIR -o NEW_DIR --overwrite-eeprom --confirm SHA256
  Restore skips matching pages. Refresh rewrites the same bytes only. Both back up and verify.
  Hardware commands accept --power charger|button and --bt2 FILE.

Flash options
  --base SOURCE     Full dump or a two-read backup directory
  --chip ID         Offline geometry, e.g. 008988C2. Pair selects its own ID.
  --scope program   Replace MCU + PPM and preserve settings (default)
          mcu|ppm   Use the actual installed PPM marker
          eeprom    Replace only the in-flash EEPROM/settings partition
          raw       Place one binary at --start
          blank     Set --start through --end to FF, rebuild neighbours
          full      Exact full dump. Requires approval if EEPROM changes
  --custom          Accept nonstandard flat firmware and version markers
  --pack CODE       Select a FIASCO MCU and PPM from one release file or folder
  --lcd             Require LCD progress (on by default on supported panels)
  --no-lcd          Disable LCD and lighting for this operation
  --overwrite-eeprom  Allow settings changes. This can destroy phone identity.
  --fast            Fast blind write: erase + program with loader block CRCs.
                    No pre-flash read or backup required. --base is optional
                    and is recorded as a recovery image for restore. A failure
                    without it records a no-backup recovery marker.
  --fix-checksums   Repair MCU/PPM/PMM/EEPROM checksums in the composed image.
  --allow-checksum-mismatch
                    Continue writing/verifying an image with a checksum mismatch.
                    The GUI prompts to fix or continue instead of using this flag.
  --verify          In fast mode, also read back the full flash to the output.
  --no-verify       Skip wire readback and final full verification.
  --compress-read   LZ4-frame pages in both directions on the handset wire.
                    Uses the profile's BusC + high-SRAM probe; raw fallback.
  --compress-write  LZ4-frame write batches on the handset wire. Uses the
                    profile's BusC + high-SRAM probe; raw fallback.
  --busc HEX        Override the stock header word written to BusC 0x40000.
  --ram-kib N       Override the confirmed SRAM capacity in KiB (64..1024;
                    >=128 enables compressed transfer buffers).
  --pup-timing S,L,H  Resident payload write timing in microseconds
                    (setup, low, high, 1..40 each). Fixes the rate across
                    retries. Fast writes slow down automatically on late RX
                    unless overridden. BT2 entry stays at 13/6/3.
  --internal-ram     Early MAD2 recovery reads or a matching EEPROM refresh only.
                     ID, NOR read/backup/verify and serial EEPROM read/backup/verify.
                     Uses the internal API window. LCD and compression stay off.
  --bt2 FILE         Use a caller-supplied 956-byte loader for this run.
                    Requires station ESP32 firmware; no legacy loader is bundled.
  --read-timing L,H,G Resident payload read timing in microseconds
                    (low, high, inter-byte gap).
  --reply-timing L,H,G Resident reply timing in microseconds
                    (low, high, inter-byte gap).
  --serial 9CHAR    Provision the separate EEPROM device serial (A-Z, 0-9).
  --start HEX       CPU address, e.g. 200000
  --end HEX         Inclusive CPU address, e.g. 3FFFFF
  -o, --output PATH Always a new file or directory

Hardware  --port PORT [--power charger|button] [--model M]
  status                            Read bridge state without starting phone
  pulse --ms N                      Relay test, 100..10000 milliseconds
  id                                Cold start, BT2, ASIC and flash IDs
  read -o FILE [--start HEX] [--end HEX]
  backup -o DIR                     Two independent full reads with audits
  verify [--start HEX] FILE         Compare flat bytes or addressed 0B records
  verify --base DIR [options] [IMAGE ...]   Compare a composed target
  preflight --base DIR              Two VERIFY-only RAM probes
  write --base DIR --confirm SHA256 -o READBACK [options] [IMAGE ...]
  write --fast [--base BACKUP_IMAGE_OR_DIR] [--verify|--no-verify]
        --confirm SHA256 -o JOURNAL_OR_READBACK [options] [IMAGE ...]
)"
#ifndef DCT3_USB_ONLY
      R"(
Emulator   --port emu:8210  (IPv4 loopback, never opens a USB device)
  emu-flash [--fast [--verify|--no-verify]] [--scope program|mcu|ppm|raw|full|blank]
            [-o READBACK] [--stay] [IMAGE ...]
  emu-run                   Boot or resume the parked emulator
  status, id, read, verify, backup, preflight and write also accept emu:PORT.
  Set FLASHPORT=8210 when launching the native emulator. This port is
  the default for emu-flash and emu-run. Use --stay to hold for a read.

The emulator reports its model.
)"
#endif
      R"(
On USB, choose --model except for status
and pulse. PORT may be COM3, /dev/ttyUSB0, or auto with one serial port.
Charger mode (default) requires a relay board. Remove the battery.
Without a relay, fit the battery, unplug the charger and use --power button.
At WAIT turn the phone off. At ARMED press power briefly, including on retries.
Use a fresh backup, then plan before writing.
)"
#ifndef DCT3_USB_ONLY
      "A bare invocation opens the desktop. "
#endif
      "Exit 0 means success.\n";
}

namespace {
const std::map<std::string, std::string> allowed = {
    {"gui", "model port power base output chip scope start end custom snapshot stay "
            "compress-read compress-write busc ram-kib pup-timing read-timing reply-timing"},
    {"ports", ""},
    {"models", "detail"},
    {"chips", ""},
    {"layout", "model chip detail base"},
    {"help", ""},
    {"version", ""},
    {"inspect", "custom"},
    {"fiasco", "model"},
    {"compare", ""},
    {"audit", "base"},
    {"split", "model start output"},
    {"assemble", "model output"},
    {"join", "model output"},
    {"plan", "model base chip scope custom start end fix-checksums allow-checksum-mismatch"},
    {"simulate", "model base chip scope custom start end output fix-checksums allow-checksum-mismatch"},
    {"provision",
     "model base mcu ppm eeprom imei cobba msid flash-crc seccode serial output port power bt2"},
    {"cobba", "port power model bt2"},
#ifndef _WIN32
    {"bridge", "port bus tty link echo"},
#endif
    {"eeprom", ""},
    {"image", "model output fix-checksums fix-imei fix-seccode clear-seccode-counter"},
    {"knk", ""},
    {"service", "port power model imei cobba msid flash-crc simlock no-reset verify-only read power-off bus"},
    {"status", "port"},
    {"pulse", "port power ms"},
    {"id", "port power model bt2"},
    {"read",
     "port power model start end output compress-read busc ram-kib pup-timing read-timing reply-timing bt2"},
    {"backup",
     "port power model output custom compress-read busc ram-kib pup-timing read-timing reply-timing bt2"},
    {"emu-flash",
     "port model start end output scope custom overwrite-eeprom stay fast verify no-verify "
     "compress-read compress-write busc ram-kib pup-timing read-timing reply-timing "
     "fix-checksums allow-checksum-mismatch"},
    {"emu-run", "port"},
    {"verify",
     "port power model base scope custom start end compress-read pup-timing read-timing reply-timing busc ram-kib bt2 "
     "fix-checksums allow-checksum-mismatch"},
    {"preflight", "port power model base pup-timing read-timing reply-timing bt2"},
    {"write",
     "port power model base scope custom start end output confirm overwrite-eeprom fast verify "
     "no-verify compress-read compress-write busc ram-kib pup-timing read-timing reply-timing bt2 "
     "fix-checksums allow-checksum-mismatch"}};
}
std::vector<unsigned> timingList(const std::string& text, unsigned count) {
  std::vector<unsigned> values;
  std::istringstream in(text);
  std::string item;
  while (std::getline(in, item, ',')) {
    require(!item.empty() && item.size() <= 2 &&
                item.find_first_not_of("0123456789") == std::string::npos,
            "Bad timing value in " + text);
    values.push_back(number(item));
    require(values.size() <= count, "Too many timing values in " + text);
  }
  require(values.size() == count && text.find(',') != std::string::npos,
          "Expected " + std::to_string(count) + " comma-separated timing values");
  return values;
}
Options parse(const std::vector<std::string>& args) {
  Options o;
  if (args.empty()) {
#ifdef DCT3_USB_ONLY
    o.command = "help";
#endif
    return o;
  }
  auto cmd = args[0];
#ifdef DCT3_USB_ONLY
  require(!cmd.starts_with("emu-"), "Use the desktop build for an emulator connection");
#endif
  if (cmd == "-h" || cmd == "--help") cmd = "help";
  if (cmd == "--version") cmd = "version";
  size_t idx = 1;
  if (!allowed.contains(cmd)) {
    require(args.size() == 1 && fs::is_regular_file(fromText(cmd)),
            "Unknown command '" + cmd + "'. See dct3 --help");
    cmd = "gui";
    idx = 0;
  }
  o.command = cmd;
  if (cmd == "emu-flash" || cmd == "emu-run") o.request.port = "emu:8210";
  auto valid = " " + allowed.at(cmd) + " ";
  if (cmd == "gui" || cmd == "assemble" || cmd == "verify" || cmd == "plan" || cmd == "simulate" ||
      cmd == "write" || cmd == "emu-flash")
    valid += "pack ";
  if (cmd == "eeprom") {
    static const std::map<std::string, std::string> argsForAction = {
        {"check", ""}, {"repair", "output"},
        {"provision", "imei cobba msid flash-crc seccode output"},
        {"read", "port power bt2 output"},
        {"backup", "port power bt2 output"}, {"verify", "port power bt2"},
        {"restore", "port power bt2 output overwrite-eeprom confirm base"},
        {"refresh", "port power bt2 output overwrite-eeprom confirm"}};
    require(idx < args.size() && argsForAction.contains(args[idx]),
            "Choose eeprom read, backup, verify, check, repair, provision, restore or refresh");
    o.eepromAction = args[idx++];
    valid = " model " + argsForAction.at(o.eepromAction) + " ";
  }
  if (cmd == "image") {
    require(idx < args.size() && (args[idx] == "check" || args[idx] == "fix"),
            "Choose image check or image fix");
    o.imageAction = args[idx++];
    valid = std::string(" model ") + (o.imageAction == "fix" ? "output " : "") +
            " fix-checksums fix-imei fix-seccode clear-seccode-counter ";
  }
  if (cmd == "knk") {
    require(idx < args.size() && (args[idx] == "info" || args[idx] == "import" ||
                                  args[idx] == "export"),
            "Choose knk info, knk import or knk export");
    o.knkAction = args[idx++];
    valid = " output start full ";
  }
  if (cmd == "id" || cmd == "read" || cmd == "backup" || cmd == "verify" ||
      (cmd == "eeprom" && (o.eepromAction == "read" || o.eepromAction == "backup" ||
                            o.eepromAction == "verify" || o.eepromAction == "refresh")))
    valid += "internal-ram ";
  std::string pack;
  if (cmd == "gui" || cmd == "emu-flash" || cmd == "read" || cmd == "backup" || cmd == "write" ||
      cmd == "preflight" || cmd == "verify")
    valid += "lcd no-lcd ";
  std::set<std::string> seen;
  bool filesOnly = false;
  for (size_t i = idx; i < args.size(); ++i) {
    auto arg = args[i];
    if (!filesOnly && arg == "--") {
      filesOnly = true;
      continue;
    }
    if (filesOnly || !arg.starts_with("-")) {
      o.files.push_back(fromText(arg));
      continue;
    }
    if (arg == "-o") arg = "--output";
    require(arg.starts_with("--") && arg.size() > 2, "Unknown switch " + arg);
    auto key = arg.substr(2);
    require(valid.find(" " + key + " ") != std::string::npos && key.find(' ') == std::string::npos,
            "Unexpected " + arg + " for " + cmd);
    require(seen.insert(key).second, "Repeated " + arg);
    if (key == "internal-ram") {
      o.request.internalRam = true;
      continue;
    }
    if (key == "custom") {
      o.target.custom = true;
      continue;
    }
    if (key == "lcd" || key == "no-lcd") {
      require(!o.request.lcd.has_value(), "Choose either --lcd or --no-lcd");
      o.request.lcd = key == "lcd";
      continue;
    }
    if (key == "detail") {
      o.detailed = true;
      continue;
    }
    if (key == "full") {
      o.knkFull = true;
      continue;
    }
    if (key == "stay") {
      o.stay = true;
      continue;
    }
    if (key == "overwrite-eeprom") {
      o.request.overwrite = true;
      continue;
    }
    if (key == "fast") {
      o.fast = true;
      continue;
    }
    if (key == "fix-checksums") {
      o.fixChecksums = true;
      continue;
    }
    if (key == "allow-checksum-mismatch") {
      o.allowChecksumMismatch = true;
      continue;
    }
    if (key == "verify" || key == "no-verify") {
      o.verify = key == "verify";
      o.verifySpecified = true;
      continue;
    }
    if (key == "compress-read" || key == "compress-write") {
      (key == "compress-read" ? o.request.compressRead : o.request.compressWrite) = true;
      continue;
    }
    if (key == "simlock") {
      o.simlock = true;
      continue;
    }
    if (key == "verify-only") {
      o.verifyOnly = true;
      continue;
    }
    if (key == "no-reset") {
      o.resetSettings = false;
      continue;
    }
    if (key == "read") {
      o.readService = true;
      continue;
    }
    if (key == "power-off") {
      o.powerOffService = true;
      continue;
    }
    if (key == "fix-checksums" || key == "fix-imei" || key == "fix-seccode" ||
        key == "clear-seccode-counter") {
      if (key == "fix-checksums") o.imageChecksums = true;
      else if (key == "fix-imei") o.imageImei = true;
      else if (key == "fix-seccode") o.imageSeccode = true;
      else o.imageClearCounter = true;
      continue;
    }
    require(++i < args.size() && !args[i].empty(), "Missing value for " + arg);
    auto v = args[i];
    if (key == "model")
      o.request.model = &modelOf(v);
    else if (key == "pack")
      pack = v;
    else if (key == "chip")
      o.geometry = &chipOf(v);
    else if (key == "busc") {
      auto n = number(v, 16);
      require(n != 0, "BusC override must be nonzero");
      o.request.busc = n;
    } else if (key == "ram-kib") {
      auto n = number(v);
      require(n >= 64 && n <= 1024, "RAM size must be 64..1024 KiB");
      o.request.ramKib = uint16_t(n);
    } else if (key == "pup-timing") {
      const auto t = timingList(v, 3);
      require(t[0] >= 1 && t[0] <= 40 && t[1] >= 1 && t[1] <= 40 && t[2] >= 1 && t[2] <= 40,
              "PUP payload timing values must be 1..40 us");
      o.request.pupTiming = Request::PayloadTiming{t[0], t[1], t[2]};
    } else if (key == "read-timing") {
      const auto t = timingList(v, 3);
      require(t[0] >= 1 && t[0] <= 24 && t[1] >= 1 && t[1] <= 24 && t[2] <= 40,
              "Read timing must be low/high 1..24 us and gap 0..40 us");
      o.request.readTiming = Request::Timing{t[0], t[1], t[2]};
    } else if (key == "reply-timing") {
      const auto t = timingList(v, 3);
      require(t[0] >= 1 && t[0] <= 24 && t[1] >= 1 && t[1] <= 24 && t[2] <= 40,
              "Reply timing must be low/high 1..24 us and gap 0..40 us");
      o.request.replyTiming = Request::Timing{t[0], t[1], t[2]};
    } else if (key == "bt2") {
      o.request.bt2 = readFile(fromText(v));
      require(o.request.bt2.size() == 956, "A supplied BT2 loader must be exactly 956 bytes");
    } else if (key == "port")
      o.request.port = v;
    else if (key == "tty")
      o.tty = fromText(v);
    else if (key == "link")
      o.portLink = fromText(v);
    else if (key == "echo")
      o.echo = v;
    else if (key == "base")
      o.source = fromText(v);
    else if (key == "output")
      o.output = fromText(v);
    else if (key == "mcu")
      o.mcu = fromText(v);
    else if (key == "ppm")
      o.ppm = fromText(v);
    else if (key == "eeprom")
      o.eeprom = fromText(v);
    else if (key == "imei")
      o.imei = v;
    else if (key == "cobba")
      o.cobba = v;
    else if (key == "msid")
      o.msid = v;
    else if (key == "flash-crc")
      o.flashCrc = v;
    else if (key == "seccode")
      o.seccode = v;
    else if (key == "serial")
      o.serial = v;
    else if (key == "bus") {
      require(v == "mbus" || v == "fbus", "Choose mbus or fbus");
      o.bus = v;
    }
    else if (key == "snapshot")
      o.snapshot = fromText(v);
    else if (key == "confirm")
      o.approval = lower(v);
    else if (key == "ms")
      o.pulseMs = number(v);
    else if (key == "power") {
      require(v == "charger" || v == "button", "Choose charger or button");
      o.request.power = v == "charger" ? Power::Charger : Power::Button;
    } else if (key == "scope") {
      auto it = std::find(std::begin(ScopeNames), std::end(ScopeNames), v);
      require(it != std::end(ScopeNames), "Unknown scope " + v);
      o.target.scope = Scope(it - std::begin(ScopeNames));
    } else if (key == "start" || key == "end") {
      auto n = number(v, 16);
      require(n >= Base && n < Base + 4 * MiB,
              "Use absolute CPU addresses in the range 200000..5FFFFF");
      if (key == "start")
        o.target.start = o.request.start = n;
      else
        o.target.end = o.request.end = n + 1;
    }
  }
  if (o.request.internalRam) {
    auto& r = o.request;
    require(r.model && r.model->apiRecovery() &&
                !r.port.empty() && !emulatorPort(r.port),
            "--internal-ram requires an early MAD2 board and an ESP32 port");
    require(!r.lcd.value_or(false) && !r.compressRead && !r.busc && !r.ramKib &&
                !seen.contains("bt2"), "Internal RAM recovery uses built-in BT2 and raw reads without LCD");
    r.lcd = false;
  }
  if (cmd == "image") {
    require(o.request.model, "Select a model with --model");
    require(o.files.size() == 1, "Supply one flash image");
    require(o.imageAction == "check" || !o.output.empty(),
            "Use -o FILE for image fix");
    return o;
  }
  if (cmd == "knk") {
    require(o.files.size() == 1, "Supply one KNK or flat flash file");
    if (o.knkAction == "info")
      require(o.output.empty() && !seen.contains("start") && !seen.contains("full"),
              "knk info takes one file and no output or export options");
    else
      require(!o.output.empty(), "Specify a new -o path for knk " + o.knkAction);
    if (o.knkAction == "export")
      require(seen.contains("start"), "Specify the flat image CPU start address with --start");
    else
      require(!seen.contains("start") && !seen.contains("full"),
              "--start and --full apply only to knk export");
    return o;
  }
  if (cmd == "eeprom") {
    const auto& action = o.eepromAction;
    require(o.request.model && o.request.model->board.i2c.kib,
            "Choose a --model with an external I2C EEPROM");
    require(!seen.contains("base") || !o.source.empty(), "Supply a paired EEPROM backup for --base");
    const bool input = action != "backup" && action != "read";
    require(o.files.size() == unsigned(input),
            input ? "Supply one binary image or backup directory" : "Unexpected EEPROM input");
    if (action != "verify" && action != "check") require(!o.output.empty(), "Specify a new -o path");
    if (action != "check" && action != "repair" && action != "provision")
      require(!o.request.port.empty() && !emulatorPort(o.request.port), "Choose an ESP32 --port");
    return o;
  }
  if (cmd == "bridge") {
    require(seen.contains("bus") && !o.request.port.empty() && !emulatorPort(o.request.port) &&
                o.files.empty(), "Use bridge --port DEVICE --bus mbus|fbus");
    require(!(seen.contains("link") && seen.contains("tty")), "Choose --link or --tty");
    require((!seen.contains("link") || !o.portLink.empty()) &&
                (!seen.contains("tty") || !o.tty.empty()), "Supply a nonempty terminal path");
    require(!seen.contains("echo") || o.bus == "mbus", "--echo applies only to MBUS");
    require(o.echo == "wire" || o.echo == "off" || o.echo == "local", "Choose wire, off or local echo");
    return o;
  }
  if (cmd == "audit") {
    require(!o.source.empty() && o.files.size() <= 1, "Use audit --base DIR [READBACK]");
    return o;
  }
  if (cmd == "fiasco") {
    require(o.files.size() == 1, "Supply a FIASCO release file or folder");
    return o;
  }
  if (!pack.empty()) {
    require(o.files.size() == 1 && !o.target.custom &&
                (o.target.scope == Scope::Program || o.target.scope == Scope::Full) &&
                !o.target.start && !o.target.end,
            "Use --pack with one file or folder in Program or Full mode");
    o.choose(readFiascoFolder(o.files.front(), o.request.model).select(pack));
  }
  if (!o.verifySpecified) o.verify = !o.fast;
  bool target = cmd == "simulate" || cmd == "plan" || cmd == "write" || cmd == "emu-flash" ||
                (cmd == "verify" && !o.source.empty());
  if (target) {
    require(cmd == "emu-flash" || o.fast || !o.source.empty(),
            "Supply --base with a dump or backup directory, or use --fast");
    auto scope = o.target.scope;
    if (scope == Scope::Range && !o.target.start) o.target.start = Base;
    require(bool(o.target.start) == (scope == Scope::Range || scope == Scope::Erase),
            "Only raw and blank require --start");
    require(bool(o.target.end) == (scope == Scope::Erase), "Only blank requires --end");
    if (scope == Scope::Erase)
      require(o.files.empty() && !o.target.custom, "Blank range takes no input image or --custom");
    else
      require(!o.files.empty(), "Supply the target image");
  } else if (cmd == "verify") {
    require(!seen.contains("scope") && !o.target.end, "Use --base to verify a composed target");
  } else if (cmd != "gui" && cmd != "inspect" && cmd != "compare" && cmd != "split" &&
             cmd != "assemble" && cmd != "join" && cmd != "provision" && cmd != "service") {
    require(o.files.empty(), "Unexpected files for " + cmd);
  }
  return o;
}
}  // namespace dct3
