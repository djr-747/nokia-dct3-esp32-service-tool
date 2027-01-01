#include "app.hpp"
#include "provision.hpp"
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
  join --model M -o FILE [PREFIX] MCU PPM [SETTINGS]   Use the same layout as split
  assemble --model M -o FILE PACK ...        DCT3 FIASCO, holes = FF
  plan --model M --base SOURCE [options] [IMAGE ...]
  plan --fast --model M [--base SOURCE] [options] [IMAGE ...]
  simulate --model M --base SOURCE [-o FILE] [options] [IMAGE ...]
  provision --model M --mcu FILE --ppm FILE --eeprom FILE --imei IMEI
            [--original-imei IMEI] [--cobba HEX] [--port PORT [--power SETUP]]
            [-o FILE] [--flash-crc HEX] [--seccode 12345] [--serial 9CHAR]
  provision --model M --base IMAGE_OR_BACKUP --imei IMEI
            [--original-imei IMEI] [--cobba HEX] [--port PORT [--power SETUP]]
            [-o FILE] [--flash-crc HEX] [--seccode 12345] [--serial 9CHAR]
  cobba --port PORT --model M [--power SETUP]
  service --port PORT --model M --imei IMEI [--cobba HEX] [--flash-crc HEX] [--simlock]
          [--no-reset] [--verify-only] [--power SETUP] [--bus mbus|fbus]
          A UI reset reply can precede the final save. Relay modes hold power after
          the reply. Press Ctrl+C once saving finishes. Use --no-reset to skip this step.
  service --port PORT --model M --read [--power SETUP] [--bus mbus|fbus] [--cobba HEX]
          [--store DIR] [--label TEXT]          Record identity into a store
  service --port PORT --wake [--power battery-relay|dual-relay]
          Wake from charging over FBUS only after mode 4. Dual relay stays on until Ctrl+C.
  service --port PORT --model M --power-off [--power SETUP]
          Send MBUS phone power-down (CE/1D) and exit

)"
#ifdef _WIN32
      "  bridge --port PORT --bus mbus|fbus|5510-dsp --tty COM_PORT\n"
#else
      "  bridge --port PORT --bus mbus|fbus|5510-dsp [--link COM_PATH | --tty DEVICE]\n"
#endif
      "         [--power SETUP] [--echo wire|local|off]  Echo applies to MBUS.\n"
      "         Bridge defaults to relay off. 5510-dsp swaps FBUS TX/RX with relay off.\n\n"
      R"(Board profiles, asset store and libraries
  store init|info [--store DIR]     Local board/profile and blob store
  board import --base DIR|FILE [--cobba HEX] [--imei IMEI] [--label TEXT]
               [--original-imei IMEI] [--msid HEX] [--flash-crc HEX]
               [--seccode CODE] [--serial 9CHAR] [--source TEXT]
               [--store DIR]                       NOR backup or image import
  board import --eeprom DIR|FILE --model M [--cobba HEX] [identity options]
               [--store DIR]                       External EEPROM backup/image import
  board list | board show COBBA_OR_RECOVERY [--store DIR]
  board identity COBBA_OR_RECOVERY --imei IMEI ... [--source TEXT] [--store DIR]
  board bind RECOVERY_ID --cobba HEX [--store DIR]
  board identity-diff COBBA BEFORE_REV AFTER_REV [--store DIR]
                                                 Compare two board identity revisions
  board export COBBA_OR_RECOVERY -o FILE.dct3profile [--store DIR]
  board import-bundle BUNDLE_FILE_OR_FOLDER [--store DIR] [--model M]
                                                 Import profile bundles and walk a
                                                 component tree into the library
  board compose COBBA --recipe RECIPE_ID -o FILE [--flash-crc HEX]
               [--flash-recipe FLASH_ID] [--source-snapshot ID]
               [--fiasco-scope program|mcu|ppm] [--fiasco-pack PACK]
               [--fiasco-version VERSION] [--eeprom-recipe none|fiasco|ID]
               [--fix-checksums] [--allow-checksum-mismatch] [--store DIR]
                                                 Compose recipe with board identity
  board postcheck COBBA --port PORT --model M [--power SETUP] [--bus mbus|fbus]
               [--store DIR]                     Live post-boot identity check
  board export COBBA_OR_RECOVERY -o FILE.dct3profile [--redacted] [--store DIR]
  library import [--model M] [--kind auto|firmware|eeprom|backup] [--name NAME]
                 [--tag TEXT] [--notes TEXT] [--store DIR] FILE|DIR ...
  library list [--model M] [--kind auto|firmware|eeprom|backup] [--store DIR]
  library show RECIPE_ID [--store DIR]
  library annotate RECIPE_ID [--layout K=V,...] [--patch K=V,...]
                 [--validation K=V,...] [--store DIR]
  library link EEPROM_RECIPE --flash-recipe FIRMWARE_RECIPE [--store DIR]
  library repair-models [--store DIR]            Reclassify recipes by path/content model

In-flash image checks and viewer (select the board with --model M)
  image check --model M FILE           Report MCU/PPM/PMM/EEPROM checksums and identity
  image fix   --model M FILE -o FILE   Repair checksums, security IMEI mirror and security code
               [--fix-imei] [--fix-seccode] [--clear-seccode-counter]
               Without --fix-* flags, checksums, IMEI mirror and security code are repaired.
  image view  --model M FILE [--cobba HEX] [--msid HEX]
                                       Decode blocks, identity fields, checksums and hex view
  image diff  --model M A B [--recipe ID --store DIR] [--cobba HEX] [--msid HEX]
                                       Semantic snapshot diff
  image edit  --model M FILE -o NEW [--imei IMEI] [--original-imei IMEI]
              [--cobba HEX | --msid HEX] [--flash-crc HEX] [--seccode CODE]
              [--serial 9CHAR] [--simlock-slot N:HEX] [--fix-simlock]
              [--clear-seccode-counter]  Staged semantic edit copy

KNK container (16-byte little-endian KNOK header plus flat flash bytes)
  knk info FILE                        Show start address, type, payload SHA-256
  knk import FILE -o FLAT              Strip the header to a flat image
  knk export --start HEX [--full] FILE -o FILE  Wrap a flat image; full must use 200000

External I2C EEPROM (select a board with --model M)
  Nokia 6090 (NME-3) uses 8192 bytes. Its RS01 loader has no display or lights.
  eeprom view    FILE|DIR [--cobba HEX] [--msid HEX]
                                                 Decode record map, identity, SIMlock and checksums
  eeprom diff    A B [--recipe ID --store DIR] [--cobba HEX] [--msid HEX]
                                                 Semantic snapshot diff
  eeprom edit    FILE|DIR -o NEW [--imei IMEI] [--original-imei IMEI]
                 [--cobba HEX | --msid HEX] [--flash-crc HEX] [--seccode CODE]
                 [--simlock-slot N:HEX] [--fix-simlock] [--clear-seccode-counter]
                                                 Staged semantic edit copy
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
  Hardware commands accept --power SETUP and --bt2 FILE.

Flash options
  --base SOURCE     Full dump or a two-read backup directory
  --chip ID         Offline geometry, e.g. 008988C2. Pair selects its own ID.
  --flash-mib N     Fitted NOR capacity (1, 2 or 4). Keep --model on the actual handset.
  --a21 direct|inverted   Address line wiring on a 4 MiB board
  --mcu-start HEX   First MCU byte (default 200000)
  --ppm-start HEX   First PPM byte (default detected from the installed image)
  --program-end HEX Last program byte, inclusive (default before settings)
  --scope program   Replace MCU + PPM and preserve settings (default)
          mcu|ppm   Use --ppm-start or the installed PPM marker
          eeprom    Replace only the in-flash EEPROM/settings partition
          raw       Place one binary at --start
          blank     Set --start through --end to FF, rebuild neighbours
          full      Exact full dump. Requires approval if EEPROM changes
  --custom          Flat firmware, including two files in MCU, PPM order with --ppm-start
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
  --allow-identity-change
                    Keep mismatched EEPROM identity or FAID for this command.
                    Use --store DIR --cobba HEX to check the current handset.
                    EEPROM approval and the target digest are still required.
  --recovery        Recovery write without a verified baseline. Implies --fast
                    and full readback verification; station firmware required.
  --verify          Read the full chip. A partial Fast write without a Base
                    compares all programmed sectors and saves the full capture.
  --no-verify       Skip wire readback and final full verification.
  NOR reads, writes and verify readbacks use LZ4 by default, with raw
  fallback for unsupported hardware. To force raw transfers use
  --no-compress-read    Raw reads, including backup and verification.
  --no-compress-write   Raw write batches. Verification is independent.
  --compress-read / --compress-write enable each direction explicitly.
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

Hardware  --port PORT [--power SETUP] [--model M]
  status                            Read bridge state without starting phone
  pulse --ms N                      Relay test, 100..10000 milliseconds
  id                                Cold start, BT2, ASIC and flash IDs
  read -o FILE [--start HEX] [--end HEX] [--store DIR] [--cobba HEX]
  backup -o DIR [--store DIR] [--cobba HEX]  Two independent full reads with audits
  verify [--start HEX] FILE         Compare flat bytes or addressed 0B records
  verify --base DIR [options] [IMAGE ...]   Compare a composed target
  preflight --base DIR [--cobba HEX]   Two VERIFY-only RAM probes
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
Choose the physical setup with --power SETUP
  battery-relay  Charged battery and charger relay (default for handsets).
                 MBUS shuts down a running phone before the loader starts.
                 The relay stays on for MBUS and FBUS service.
  dual-relay     GPIO21 connects the battery and charger together.
                 Both disconnect after the operation.
  relay-only     Remove the battery. Supports all loader operations including
                 NOR writes and external EEPROM. Service may restart.
                 The older spelling charger still selects this setup.
  button         Manual start, relay off (default for 6090 and bridge).
                 Flash, EEPROM and COBBA start off. At WAIT switch off or
                 reseat the battery. At ARMED briefly press power once.
                 Switch on normally before MBUS or FBUS service.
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
            "busc ram-kib pup-timing read-timing reply-timing store"},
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
    {"plan", "model base chip scope custom start end fast verify no-verify fix-checksums allow-checksum-mismatch "
             "store cobba imei allow-identity-change"},
    {"simulate", "model base chip scope custom start end output fix-checksums allow-checksum-mismatch "
                 "store cobba imei allow-identity-change"},
    {"provision",
     "model base mcu ppm eeprom imei original-imei cobba msid flash-crc seccode serial output port power bt2"},
    {"cobba", "port power model bt2"},
    {"bridge", "port bus tty link echo power"},
    {"eeprom", ""},
    {"image", "model output fix-checksums fix-imei fix-seccode clear-seccode-counter"},
    {"knk", ""},
    {"store", ""},
    {"board", ""},
    {"library", ""},
    {"service", "port power model imei cobba msid flash-crc simlock no-reset verify-only read wake power-off bus store label"},
    {"status", "port"},
    {"pulse", "port power ms"},
    {"id", "port power model bt2"},
    {"read",
     "port power model start end output busc ram-kib pup-timing read-timing reply-timing bt2 store cobba"},
    {"backup",
     "port power model output custom busc ram-kib pup-timing read-timing reply-timing bt2 store cobba"},
    {"emu-flash",
     "port model start end output scope custom overwrite-eeprom stay fast verify no-verify "
     "busc ram-kib pup-timing read-timing reply-timing "
     "fix-checksums allow-checksum-mismatch store cobba imei allow-identity-change recovery"},
    {"emu-run", "port"},
    {"verify",
     "port power model base scope custom start end pup-timing read-timing reply-timing busc ram-kib bt2 "
     "fix-checksums allow-checksum-mismatch store cobba imei allow-identity-change"},
    {"preflight", "port power model base pup-timing read-timing reply-timing bt2 store cobba"},
    {"write",
     "port power model base scope custom start end output confirm overwrite-eeprom fast verify "
     "no-verify busc ram-kib pup-timing read-timing reply-timing bt2 "
     "fix-checksums allow-checksum-mismatch store cobba imei allow-identity-change recovery"}};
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
  if (cmd == "gui" || cmd == "layout" || cmd == "id" || cmd == "read" || cmd == "backup" ||
      cmd == "preflight" || cmd == "cobba" || cmd == "assemble" || cmd == "join" ||
      cmd == "split" || cmd == "plan" || cmd == "simulate" || cmd == "verify" ||
      cmd == "write" || cmd == "emu-flash" || cmd == "fiasco")
    valid += "flash-mib a21 ";
  if (cmd == "gui" || cmd == "plan" || cmd == "simulate" || cmd == "split" || cmd == "join" ||
      cmd == "verify" || cmd == "write" || cmd == "emu-flash")
    valid += "mcu-start ppm-start program-end ";
  unsigned fittedMiB = 0;
  std::optional<FlashMap> wiring;
  if (cmd == "eeprom") {
    static const std::map<std::string, std::string> argsForAction = {
        {"check", ""}, {"repair", "output"},
        {"view", "cobba msid"}, {"diff", "recipe store cobba msid"},
        {"edit", "output imei original-imei seccode serial cobba msid flash-crc fix-simlock simlock-slot clear-seccode-counter"},
        {"provision", "imei cobba msid flash-crc seccode output store allow-identity-change"},
        {"read", "port power bt2 output store cobba"},
        {"backup", "port power bt2 output store cobba"}, {"verify", "port power bt2"},
        {"restore", "port power bt2 output overwrite-eeprom confirm base cobba store allow-identity-change"},
        {"refresh", "port power bt2 output overwrite-eeprom confirm cobba store allow-identity-change"}};
    require(idx < args.size() && argsForAction.contains(args[idx]),
            "Choose eeprom read, backup, verify, check, repair, view, diff, edit, provision, restore or refresh");
    o.eepromAction = args[idx++];
    valid = " model " + argsForAction.at(o.eepromAction) + " ";
  }
  if (cmd == "image") {
    require(idx < args.size() && (args[idx] == "check" || args[idx] == "fix" ||
                                  args[idx] == "view" || args[idx] == "diff" ||
                                  args[idx] == "edit"),
            "Choose image check, image fix, image view, image diff or image edit");
    o.imageAction = args[idx++];
    if (o.imageAction == "view") valid = " model cobba msid ";
    else if (o.imageAction == "diff") valid = " model recipe store cobba msid ";
    else if (o.imageAction == "edit")
      valid = " model output imei original-imei seccode serial cobba msid flash-crc "
              "clear-seccode-counter fix-simlock simlock-slot ";
    else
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
  if (cmd == "store") {
    require(idx < args.size() && (args[idx] == "init" || args[idx] == "info"),
            "Choose store init or store info");
    o.storeAction = args[idx++];
    valid = " store ";
  }
  if (cmd == "board") {
    require(idx < args.size() && (args[idx] == "list" || args[idx] == "show" ||
                                  args[idx] == "import" || args[idx] == "identity" ||
                                  args[idx] == "bind" || args[idx] == "export" ||
                                  args[idx] == "import-bundle" || args[idx] == "compose" ||
                                  args[idx] == "identity-diff" || args[idx] == "postcheck"),
            "Choose board list, show, import, identity, bind, identity-diff, export, import-bundle, compose or postcheck");
    o.boardAction = args[idx++];
    valid = " store model base eeprom cobba imei original-imei msid flash-crc seccode serial "
            "simlock-state source label output recipe flash-recipe source-snapshot "
            "fiasco-scope fiasco-pack fiasco-version eeprom-recipe "
            "fix-checksums allow-checksum-mismatch port power bus redacted ";
    if (o.boardAction == "compose" || o.boardAction == "import") valid += "flash-mib a21 ";
  }
  if (cmd == "library") {
    require(idx < args.size() && (args[idx] == "import" || args[idx] == "list" ||
                                  args[idx] == "show" || args[idx] == "annotate" ||
                                  args[idx] == "link" || args[idx] == "repair-models"),
            "Choose library import, list, show, annotate, link or repair-models");
    o.libraryAction = args[idx++];
    valid = " store model kind name tag notes layout patch validation flash-recipe ";
    if (o.libraryAction == "import") valid += "flash-mib a21 ";
  }
  if (cmd == "id" || cmd == "read" || cmd == "backup" || cmd == "verify" ||
      (cmd == "eeprom" && (o.eepromAction == "read" || o.eepromAction == "backup" ||
                            o.eepromAction == "verify" || o.eepromAction == "refresh")))
    valid += "internal-ram ";
  std::string pack;
  if (cmd == "gui" || cmd == "emu-flash" || cmd == "read" || cmd == "backup" || cmd == "write" ||
      cmd == "preflight" || cmd == "verify")
    valid += "lcd no-lcd compress-read no-compress-read ";
  if (cmd == "gui" || cmd == "emu-flash" || cmd == "write" || cmd == "preflight")
    valid += "compress-write no-compress-write ";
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
    if (cmd == "service" && arg == "--power-on") arg = "--wake";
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
    if (key == "allow-identity-change") {
      o.allowIdentityChange = true;
      continue;
    }
    if (key == "recovery") {
      o.recovery = true;
      continue;
    }
    if (key == "redacted") {
      o.redacted = true;
      continue;
    }
    if (key == "fix-simlock") {
      o.fixSimlock = true;
      continue;
    }
    if (key == "verify" || key == "no-verify") {
      o.verify = key == "verify";
      o.verifySpecified = true;
      continue;
    }
    if (key == "compress-read" || key == "no-compress-read") {
      require(!o.compressReadSpecified, "Choose either --compress-read or --no-compress-read");
      o.request.compressRead = key == "compress-read";
      o.compressReadSpecified = true;
      continue;
    }
    if (key == "compress-write" || key == "no-compress-write") {
      require(!o.compressWriteSpecified, "Choose either --compress-write or --no-compress-write");
      o.request.compressWrite = key == "compress-write";
      o.compressWriteSpecified = true;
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
    if (key == "read" || key == "wake" || key == "power-off") continue;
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
    else if (key == "flash-mib") {
      fittedMiB = number(v);
      require(fittedMiB == 1 || fittedMiB == 2 || fittedMiB == 4, "Choose --flash-mib 1, 2 or 4");
    } else if (key == "a21") {
      require(v == "direct" || v == "inverted", "Choose --a21 direct or inverted");
      wiring = v == "direct" ? FlashMap::Direct : FlashMap::Linear;
    } else if (key == "pack")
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
    else if (key == "original-imei")
      o.originalImei = v;
    else if (key == "simlock-state")
      o.simlockState = v;
    else if (key == "simlock-slot")
      o.simlockSlot = v;
    else if (key == "source-snapshot")
      o.sourceSnapshot = v;
    else if (key == "source")
      o.sourceKind = v;
    else if (key == "label")
      o.label = v;
    else if (key == "name")
      o.name = v;
    else if (key == "kind")
      o.kind = v;
    else if (key == "tag")
      o.tag = v;
    else if (key == "notes")
      o.notes = v;
    else if (key == "store")
      o.storeRoot = fromText(v);
    else if (key == "recipe")
      o.recipe = v;
    else if (key == "flash-recipe")
      o.flashRecipe = v;
    else if (key == "fiasco-scope")
      o.fiascoScope = v;
    else if (key == "fiasco-pack")
      o.fiascoPack = v;
    else if (key == "fiasco-version")
      o.fiascoVersion = v;
    else if (key == "eeprom-recipe")
      o.eepromRecipe = v;
    else if (key == "layout")
      o.annotationLayout = v;
    else if (key == "patch")
      o.annotationPatch = v;
    else if (key == "validation")
      o.annotationValidation = v;
    else if (key == "bus") {
      require(v == "mbus" || v == "fbus" || (cmd == "bridge" && v == "5510-dsp"),
              cmd == "bridge" ? "Choose mbus, fbus or 5510-dsp" : "Choose mbus or fbus");
      o.bus = v;
    }
    else if (key == "snapshot")
      o.snapshot = fromText(v);
    else if (key == "confirm")
      o.approval = lower(v);
    else if (key == "ms")
      o.pulseMs = number(v);
    else if (key == "power") {
      const auto setup = parsePower(v);
      require(setup.has_value(), "Choose battery-relay, relay-only, dual-relay or button");
      o.request.power = *setup;
      o.powerSpecified = true;
    } else if (key == "scope") {
      auto it = std::find(std::begin(ScopeNames), std::end(ScopeNames), v);
      require(it != std::end(ScopeNames), "Unknown scope " + v);
      o.target.scope = Scope(it - std::begin(ScopeNames));
    } else if (key == "start" || key == "end" || key == "mcu-start" ||
               key == "ppm-start" || key == "program-end") {
      auto n = number(v, 16);
      require(n >= Base && n < Base + 4 * MiB,
              "Use absolute CPU addresses in the range 200000..5FFFFF");
      if (key == "mcu-start") o.target.bounds.mcu = n;
      else if (key == "ppm-start") o.target.bounds.ppm = n;
      else if (key == "program-end") o.target.bounds.end = n + 1;
      else if (key == "start") o.target.start = o.request.start = n;
      else o.target.end = o.request.end = n + 1;
    }
  }
  if (fittedMiB || wiring) {
    require(o.request.model, "Select the receiving handset with --model");
    const auto& board = *o.request.model;
    if (!fittedMiB) fittedMiB = board.mib;
    require(!wiring || fittedMiB == 4, "--a21 is only available with 4 MiB NOR");
    const auto map = wiring.value_or(fittedMiB == 4 ? board.flashMap() : FlashMap::Direct);
    o.request.model = &configuredWindow(board, fittedMiB, map);
  }
  if (cmd != "gui" && o.request.model && !o.request.model->board.chargerStart && !o.powerSpecified)
    o.request.power = Power::Button;
  if (o.request.model && o.request.model->panel == Panel::None)
    require(!o.request.lcd.value_or(false), "This model has no local display. Omit --lcd.");
  if (o.target.bounds.specified()) {
    require(programScope(o.target.scope), "Program boundaries apply only to program, mcu or ppm");
    require(cmd != "split" || !o.target.start || !o.target.bounds.ppm,
            "Use either --start or --ppm-start with split");
    require(cmd != "verify" || !o.source.empty(), "Use --base to verify a composed program");
    if (o.request.model) o.target.bounds.validate(*o.request.model);
  }
  if (o.request.internalRam) {
    auto& r = o.request;
    require(r.model && r.model->apiRecovery() &&
                !r.port.empty() && !emulatorPort(r.port),
            "--internal-ram requires an early MAD2 board and an ESP32 port");
    require(!r.lcd.value_or(false) && !seen.contains("compress-read") && !r.busc && !r.ramKib &&
                !seen.contains("bt2"), "Internal RAM recovery uses built-in BT2 and raw reads without LCD");
    r.compressRead = r.compressWrite = false;
    r.lcd = false;
  }
  if (cmd == "store") {
    require(o.files.empty(), "store takes no positional arguments");
    return o;
  }
  if (cmd == "board") {
    if (o.boardAction == "list")
      require(o.files.empty(), "board list takes no positional arguments");
    else if (o.boardAction == "show" || o.boardAction == "identity" ||
             o.boardAction == "bind")
      require(o.files.size() == 1, "Supply one board COBBA or recovery ID");
    else if (o.boardAction == "export")
      require(o.files.size() == 1 && !o.output.empty(),
              "Use board export COBBA_OR_RECOVERY -o FILE.dct3profile");
    else if (o.boardAction == "postcheck")
      require(o.files.size() == 1 && !o.request.port.empty(),
              "Use board postcheck COBBA --port PORT --model M");
    else if (o.boardAction == "import-bundle")
      require(o.files.size() == 1, "Use board import-bundle BUNDLE|FOLDER");
    else if (o.boardAction == "compose")
      require(o.files.size() == 1 && !o.recipe.empty() && !o.output.empty(),
              "Use board compose COBBA --recipe ID -o FILE");
    else if (o.boardAction == "identity-diff")
      require(o.files.size() == 3,
              "Use board identity-diff COBBA BEFORE_REV AFTER_REV");
    else if (o.boardAction == "import") {
      require(o.files.size() <= 1 && (!o.files.empty() || !o.source.empty() || !o.eeprom.empty()),
              "Supply one input with --base, --eeprom or a positional image");
      require(o.files.empty() || (o.source.empty() && o.eeprom.empty()),
              "Supply one import input");
    }
    return o;
  }
  if (cmd == "library") {
    if (o.libraryAction == "list" || o.libraryAction == "repair-models")
      require(o.files.empty(), "library " + o.libraryAction + " takes no positional arguments");
    else if (o.libraryAction == "show" || o.libraryAction == "annotate")
      require(o.files.size() == 1, "Supply one RECIPE_ID");
    else if (o.libraryAction == "link")
      require(o.files.size() == 1 && !o.flashRecipe.empty(),
              "Use library link EEPROM_RECIPE --flash-recipe FIRMWARE_RECIPE");
    else
      require(!o.files.empty(), "Supply one or more files or FIASCO folders");
    return o;
  }
  if (cmd == "image") {
    require(o.request.model, "Select a model with --model");
    if (o.imageAction == "diff") {
      require(o.files.size() == 2 && o.output.empty(), "Use image diff --model M FILE FILE");
    } else {
      require(o.files.size() == 1, "Supply one flash image");
      if (o.imageAction == "view")
        require(o.output.empty(), "image view takes no output");
      else if (o.imageAction == "edit")
        require(!o.output.empty() && !fs::exists(o.output),
                "Choose a new -o FILE for image edit");
      else if (o.imageAction == "fix")
        require(!o.output.empty(), "Choose a new -o FILE for image fix");
      else
        require(o.output.empty(), "image check takes no output");
    }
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
    if (action == "view" || action == "diff" || action == "edit") {
      if (action == "diff")
        require(o.files.size() == 2 && o.output.empty(), "Use eeprom diff --model M FILE FILE");
      else {
        require(o.files.size() == 1, "Supply one EEPROM image or backup directory");
        if (action == "view") require(o.output.empty(), "eeprom view takes no output");
        else require(!o.output.empty() && !fs::exists(o.output),
                     "Choose a new -o path for eeprom edit");
      }
      return o;
    }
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
    // Existing bridge invocations use a separately powered phone.
    if (!seen.contains("power")) o.request.power = Power::Button;
    require(o.bus != "5510-dsp" || !usesRelay(o.request.power),
            "5510 music DSP uses separate power. Omit --power or choose button.");
    require(seen.contains("bus") && !o.request.port.empty() && !emulatorPort(o.request.port) &&
                o.files.empty(), "Use bridge --port DEVICE --bus mbus|fbus|5510-dsp");
#ifdef _WIN32
    require(!seen.contains("link") && !o.tty.empty(),
            "Use --tty with one end of a virtual COM port pair on Windows");
#endif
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
  if (cmd == "service") {
    require(o.files.empty(), "Service takes no image files");
    require(seen.count("read") + seen.count("wake") + seen.count("power-off") +
                seen.count("imei") == 1,
            "Choose one service operation with --read, --wake, --power-off or --imei IMEI");
    if (seen.contains("wake")) {
      require(!seen.contains("bus") || o.bus == "fbus", "Wake from charging uses FBUS.");
      require(!seen.contains("cobba"), "Wake takes no identity arguments.");
      requireWakePower(o.request.power);
      o.bus = "fbus";
      o.service = ServiceOperation::Wake;
    } else if (seen.contains("power-off")) {
      require(o.bus == "mbus" && !seen.contains("cobba"),
              "Power off uses MBUS and takes no identity arguments");
      o.service = ServiceOperation::PowerOff;
    } else if (seen.contains("read")) {
      o.service = ServiceOperation::Read;
    }
    require(o.service == ServiceOperation::Read || !(seen.contains("store") || seen.contains("label")),
            "Recording a service identity requires --read");
    require(!seen.contains("label") || !o.storeRoot.empty(), "--label requires --store DIR");
    if (seen.contains("imei")) {
      std::string shortImei, fullImei;
      require(parseImei(o.imei, shortImei, fullImei), "Enter a valid 14 or 15 digit IMEI");
    } else {
      for (auto key : {"msid", "flash-crc", "simlock", "no-reset", "verify-only"})
        require(!seen.contains(key), std::string("--") + key + " requires --imei");
    }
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
  if (o.recovery) {
    require(cmd == "write" || cmd == "emu-flash", "--recovery applies to write or emu-flash");
    require(!o.verifySpecified || o.verify, "--recovery requires full readback verification");
    o.fast = true;
    o.verify = true;
  }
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
             cmd != "assemble" && cmd != "join" && cmd != "provision") {
    require(o.files.empty(), "Unexpected files for " + cmd);
  }
  return o;
}
}  // namespace dct3
