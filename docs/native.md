# DCT3 Flasher 0.2.7

The Linux and Windows desktops share a C++20 programming engine with the
CLI. The flasher uses the MAD2 boot ROM. It works without a stock firmware
startup beacon. On a physical phone the ESP32 generates the clocks and
controls power. On the development emulator the ARM core executes the
secondary and the same type of RAM algorithms against the NOR peripheral.

Identity values in command examples are placeholders. Replace them with
values for a handset you are authorized to service. Keep actual handset
identifiers and flash images out of Git.

| Second backup pass | Full readback after a write |
| --- | --- |
| [![The Windows desktop halfway through its second complete NOR read](images/workstation-backup.png)](images/workstation-backup.png) | [![A verified 8210 backup selected as Base during final readback at 80 percent](images/workstation-readback.png)](images/workstation-readback.png) |

The Windows build is connected to a simulated 8210 in these examples. The
[handset emulator](images/desktop-emulator.png) also shows progress on the LCD.

## Desktop workspace

The desktop groups automatic outputs by model, product code and COBBA under
`dct3-output` or the output folder you select. The date and time are UTC.
An example workspace for a single handset looks like this.

```text
dct3-output/
  8210-NSM-3_00821042/
    2026-12-26_09-15-02Z_NOR-backup/
      A.fls  B.fls  A.audit  B.audit  pair.txt
    2026-12-26_09-23-00Z_NOR-edited.fls
    2026-12-26_09-28-36Z_write-MCU-PPM/
      readback.fls  readback.fls.audit  readback.fls.write.log
```

Unassigned captures and emulator sessions use distinct folders. Repeated
operations in the same second get a numeric suffix. An explicit new output
filename keeps its exact path. Existing exports and CLI paths stay in place.

Open **Library** with **Ctrl+L**. The active handset is independent of the
selection in the tree. **Phone → Profile details** shows the model defaults.
**F10** opens the menu bar. **F8** opens [serial passthrough](wine.md)
for FBUS, MBUS or 5510 Music DSP servicing.

## Messages and status

Drag to select text in **Messages**. Double-click a line to select it
or press Ctrl+A in the pane to select the log. Ctrl+C copies the selection.
Click a field in the bottom status bar to select its complete value, even
if the display cuts it short. Drag across a field to select part of it.
Selection works during a transfer. Home and End move to the oldest and
newest messages. End resumes following the live log. In a terminal,
Ctrl+C still requests a stop. Redact identifiers before sharing logs.

Click a value in the library, a message or a preview to select its full text.
**Ctrl+A** selects the whole record or message. **Ctrl+C** copies the selection.
Use **Ctrl+V** in an editable field or right-click for clipboard commands.
Copying a wrapped path or digest preserves the original value.

## Phones with a separate EEPROM

Choose **Phone > External EEPROM** after selecting the receiving board.
The menu shows the capacity and offers a paired backup, a single read,
checksum check, offline repair, comparison and full restore. Select a
backup directory or its `pair.txt` to retain the handset check. Choosing
a raw binary file drops that association. Files go to the selected
output directory or a time-stamped name in `dct3-output`. The flash
scope, selected firmware and Fast checkbox have no effect here.
See [external EEPROM recovery](eeprom.md) for CLI commands, offline identity
provisioning and limits.

## Virtual and physical write order

The parked emulator writes from the lowest selected CPU byte address
upwards. The first sector contains the reset vectors when the scope
includes them. The preview, simulation of an emulator backup, differential
write and fast write follow that order. Pages within each sector also
advance upwards. A partial erase block is rebuilt with its surrounding
bytes preserved. The file offset is always the CPU address minus
`0x200000`.

A physical handset retains its recovery order. Program sectors and then
settings are visited downwards, with the vector sector last. Independent
backup read passes keep their original directions.

## Open the emulator and desktop

Use a **full, flat backup** as the starting handset. Its file size must
match the profile. A custom program to be flashed later may be much smaller.
For the local NSM-3 bench, run the following in this project's directory.

```sh
tools/start-emulator backup/A.fls custom.fls
```

The first file supplies the phone's original v5.31 pack A flash, including
settings. The optional second file opens the saved MADos installation for
review. The shortcut starts the emulator parked before boot with a fresh
SIM output path. No programming takes place at launch.

1. Check **Emulator**, `emu:8210` and the model. **Detect** reads the board
   configuration without starting a flash operation.
2. Choose **Open** to replace the selection. **Add** combines addressed
   files. For a custom binary, select **Custom FLS**. Leave **MCU + PPM**
   selected to preserve EEPROM.
3. Click **Write**. The desktop reads the emulator, calculates the complete
   target, then shows the changed bytes, erase count, page count and SHA-256.
   Review the destination and select **Write flash**. Enter cancels a write.
   Select **Fast** to skip the pre-read and wire readback; loader block CRCs
   verify every erase/program job. **Verify** adds a full readback after a
   fast write.
4. Watch the LCD and desktop. Each changed block gets a fresh read. The host
   verifies the complete image before it lets the emulator boot. Keep
   **Stay in flash mode** checked to take more reads first.
5. **Run emulator** resumes or reboots the parked phone. The verified
   readback in `dct3-output/` can seed the next session. The input file
   stays untouched. Firmware may update its settings journal after boot.

For a full backup with no product string, choose the hardware explicitly.
The options below also select the measured bench silicon. The default
8210 emulator profile instead supplies A2 and 00898890.

```sh
tools/start-emulator --model 8210 --asic A1 --chip 008988C2 ./custom-full.fls
```

Use `--boot` to let the phone run immediately, `--only` to omit the
desktop, and `--port 18210` to change the TCP port. `DCT3_EMU` can name
an alternative local emulator checkout. The helper uses the emulator's
Linux resource wrapper, a two-hour session limit and a 16 MiB log cap.
Close both windows when finished. Use the desktop directly to connect
to an existing session.

```sh
dist/linux/dct3 gui --port emu:8210
```

The emulator accepts `./run fubu gui FW=/path/to/full.fls FLASHPORT=8210 FLASHWAIT=1`
in its own checkout. The emulator's `docs/development-flasher.md` covers
launch options, SIM storage and headless boot. See the [D3FP/1 wire
protocol](protocol.md#emulator-cable) for the connection details.

**Backups from 0.2.** If you read a 4 MiB 3330 or 5510 over D3FP with
LCD progress enabled, repeat the read from the original firmware image
with 0.2.1 or later. Compare the full dump with that image before using
it for a restore. The old reader could return the lower 2 MiB twice.
Page CRCs still passed because the reader calculated them from the
bytes it actually read.
The listener binds to IPv4 loopback and has no authentication. Use it only
on a trusted machine. The flasher never switches an `emu:` connection to USB.

## Use the CLI

Use `dist/linux/dct3` on Linux or `dist\windows\dct3.exe` in a Windows
console. The GUI-only Win64 build is `dct3-gui.exe`. On Linux the
following examples assume `d=dist/linux/dct3`. Run `"$d" --help` for
all commands. Exit code 0 indicates success, 1 an error and 130 an
interrupted operation. Progress goes to stderr. Choose fresh output names.

With `tools/start-emulator --only backup/A.fls` open in
another terminal, try

```sh
d=dist/linux/dct3
"$d" status --port emu:8210
"$d" id --port emu:8210
"$d" emu-flash --custom --stay -o dct3-output/mados.fls custom.fls
"$d" verify --port emu:8210 dct3-output/mados.fls
"$d" emu-run
```

`emu-flash` and `emu-run` default to `emu:8210`. Other connected commands
need `--port`. The emulator reports the model. An explicit `--model` must
match. `id`, `read`, `backup`, `verify` and `preflight` leave the emulator
parked. A status query only reads its greeting.

For a small change, provide an absolute CPU **byte address** in hex.
The end address is inclusive. The file may start or end within a page.
Here is a round trip on a disposable emulator.

```sh
"$d" emu-flash --scope raw --start 20FFF9 --stay -o dct3-output/patched.fls patch.bin
"$d" verify --port emu:8210 --start 20FFF9 --custom patch.bin
"$d" emu-flash --scope full dct3-output/patched.fls.before
```

A successful write normally produces `.before` (emulator), `.write.log`,
the verified readback and `.audit`. If the image already matches, there
is no programming journal and the live comparison supplies the readback.
All user-specified output paths are new. The tool creates missing parent
directories. The desktop can also take an existing directory in **Output**
and generate a filename. The CLI requires a filename for a single file.

## Images and settings

| Desktop mode | CLI | Effect |
| --- | --- | --- |
| MCU + PPM | `--scope program` | Default. Replace program content and preserve the model's settings range. |
| MCU only | `--scope mcu` | Stop at the installed PPM marker. |
| PPM only | `--scope ppm` | Start at the installed marker and stop before settings. |
| EEPROM only | `--scope eeprom` | Replace only the in-flash settings/EEPROM partition. Accepts the split `settings-*.bin` partition or a full image. Requires `--overwrite-eeprom` before a write. |
| Raw at address | `--scope raw --start HEX` | Overlay exactly one binary. Omitting the start in the CLI uses 200000. |
| Full flash | `--scope full` | Replace every byte from an exact-size flat image. With addressed FIASCO, include supplied settings records and retain unsupplied settings. |
| Erase range | `--scope blank --start HEX --end HEX` | Set the selected bytes to FF and reconstruct neighbouring data. Supply no image. |

### Cross-flashing and custom layouts

Choose the receiving **Phone** first. Its board profile controls BT2,
power, display, SRAM and I²C wiring. Keep it selected if the installed
program or a donor reports a different product. A full image must match
the fitted capacity. A partial image must fit the chosen CPU range. No
model-pair list is required. Chip detection, erase geometry, identity
review and EEPROM approval still apply. Matching sizes alone cannot
guarantee boot or RF compatibility.

When the MCU product changes, review shows both product codes and calls
out the EEPROM layout. The viewer and provisioning tools use the MCU's
record offsets when one matching model has the same capacity and settings
partition. An unknown or ambiguous MCU keeps the board defaults. This
choice does not move data, resize a partition or convert an old layout.

On the bench, an 8210 running 8290 v5.22 reported an invalid IMEI after
switching to 8210 v5.31 with the 8290 settings and a refreshed FAID.
The program and full readback had both verified. Restoring the same
handset's v5.31 settings resolved the issue. MBUS and FBUS then reported
the expected identity. If a phone behaves this way, keep the original
backup and prepare a copy with settings for the installed firmware.

Open **Flash → Flash layout** for a nonstandard chip or program. Use the
matching station build for modified memory maps. The **NOR capacity** and
4 MiB A21 setting must match the hardware. Changing them does not resize
a backup or move the bytes in a file. Save a new verified backup for that
configuration. For example, an offline map for a modified 8210 uses

```sh
dct3 layout --model 8210 --flash-mib 4 --a21 direct --chip 008988C4 --detail
```

Use `--a21 inverted` only if that is how the board is wired. A 4 MiB
program from another model can be planned against a 4 MiB backup of the
modified phone. The physical chip still has to match the selected window.

The MCU and PPM split is a software convention. In a stock image the tool
looks for a PPM marker. Model examples are suggestions. For relocated
code or a nonstandard split, supply explicit CPU addresses in hexadecimal.
**MCU start** is the first MCU byte, **PPM start** is the first PPM byte
and **Last program byte** is inclusive. Leave fields empty for defaults.
For a custom image without a recognised PPM footer, the last four bytes
through that boundary supply the flash CRC. A write range that reaches
the board's settings area still needs EEPROM review. To provision a
copy, choose **Full flash** or **EEPROM only**.
Choose **Custom** to treat the input as flat bytes, including a binary
that happens to begin with `0B`. In the library, **Open original image**
stages a flat image without rebuilding its identity.

For example, with code already relocated for a 3330 and a PPM pack made
for that build, first compare the proposed ranges offline. These addresses
are examples. Take the actual values from your build.

```sh
dct3 plan --model 3330 --base before --custom --scope program \
  --mcu-start 210003 --ppm-start 421FF9 --program-end 53FFF6 mcu.bin ppm.bin
dct3 simulate --model 3330 --base before --custom --scope program \
  --mcu-start 210003 --ppm-start 421FF9 --program-end 53FFF6 \
  -o simulated.fls mcu.bin ppm.bin
```

The two files are supplied in MCU, PPM order. The tool places bytes at
the requested addresses. It does not relocate executable code. A safe
write rebuilds the affected sectors and retains the live bytes outside
the requested span. Use the same limits for split and join. The
`--scope raw` mode places one file at a single address. `--scope full`
requires the full capacity and can change the settings. Use **Plan** and
**Simulate** to review the result before connecting a writer.

### FIASCO releases

Use **File → FIASCO package** on an individual combined release or a
folder of split files. Dropping a combined image opens the language
chooser. An entry shows the product, version, PPM code and CPU address.
A local folder is scanned one level deep. The host recognises components
by their bytes, including older numeric filenames. It never launches a
package installer. For individual components use **Open** and **Add**.

```sh
d=dist/linux/dct3
pkg=/path/to/release.fiasco
"$d" fiasco --model 8210 "$pkg"
"$d" inspect --pack A "$pkg"
"$d" assemble --model 8210 --pack A "$pkg" -o release-A.fls
"$d" simulate --model 8210 --base before --pack A "$pkg" -o preview.fls
"$d" emu-flash --port emu:8210 --model 8210 --stay --pack A "$pkg" -o checked.fls
"$d" verify --port emu:8210 --model 8210 --pack A "$pkg"
```

Substitute a folder and one of the listed codes to use split files. If
the same code occurs in multiple releases, select the exact files or
use a folder containing one release. A `0B` record has a nine-byte
header with a 24-bit CPU address, payload checksum, 24-bit length and
header checksum. The host validates the checksums, ranges and overlaps.
Combined releases contain several alternatives at one PPM address.
Even unselected records must pass their checksums. Exactly one MCU and
one named PPM are used. Never concatenate all languages.

A complete MCU and PPM starting at `200000` fills unrepresented program
bytes with FF. A partial addressed overlay preserves gaps. Program mode
clips supplied records at the receiving board's protected tail. Use
**Full flash** and explicit EEPROM approval for changes in that tail.
Offline `assemble` starts from FF, including in any missing EEPROM area.
Use `simulate --base` for an image with the receiver's preserved bytes.
Direct `verify --pack` checks only supplied addresses, including any
supplied settings. Add `--base` for the full composed target. Do not use
Raw for package headers. Raw is available for deliberate binary patches.

**Overwriting EEPROM can destroy the original IMEI, handset identity
and calibration.** On the 8210 the protected range is `3D0000–3FFFFF`.
A raw patch, a blank range or a full replacement that changes any of these
bytes requires the explicit warning button or `--overwrite-eeprom`. The
checkbox for custom images does not approve EEPROM replacement.

With an active handset, [identity review](store.md#reviewing-an-identity-before-writing)
checks the assembled EEPROM and FAID before final confirmation. For an
offline CLI check, pass `--store DIR --cobba HEX` when planning. If you
intentionally keep a mismatch, repeat `--allow-identity-change` on the
write. The checksum decision, EEPROM permission and digest still apply.

![Confirmation for a change to EEPROM](images/eeprom-warning.png)

An intentional, exact restore on a disposable **emulator** can use

```sh
"$d" emu-flash --scope full --overwrite-eeprom backup/A.fls
```

## Provisioning a handset

`dct3 provision` builds a complete, provisioned flat image from a model,
MCU, PPM, virgin EEPROM, IMEI and COBBA serial (or a 13-byte MSID). It
derives the MSID/COBBA identity, FLASH-ID/FAID, SIMlock records, IMEI
records, security code, EEPROM checksums and FAID completion using the
same algorithms as the emulator. The COBBA serial can be supplied with
`--cobba HEX`, or read live from a physical handset through the HPI DSP
program by passing `--port` and `--power`:

With `--port`, `provision` runs the initial BT2/RS01 identify, reads COBBA
through HPI in that same startup, and uses the cached COBBA to build the
identity records. Do not pass `--cobba` when the live handset should supply
it.

```sh
"$d" provision --model 8210 \
  --mcu mcu.bin --ppm ppm.bin --eeprom "8210 virgin eeprom 003D0000.fls" \
  --imei IMEI_8210 --port /dev/ttyUSB0 --power relay-only \
  -o provisioned.fls
```

Security code and the separate device serial are provisioned too:

- `--seccode CODE` (default `12345`) is packed as 3-byte BCD at ROM6
  identity offset `0x110` and covered by the security checksum. The
  encrypted security-state field `0x0701` (four ciphertext bytes, two zero
  bytes and the 16-bit identity checksum) is refreshed at the same time so
  its record follows the IMEI key and the chosen code. The logical offsets
  are `0x66C` on 3310/3315, `0x664` on 2100, `0x674` on 3330/3350/3610/5510,
  `0x644` on 3410, `0x568` on 8210/8250/8850, `0x680` on 5210/8855,
  `0x56C` on 8890, `0x510` on 3390, `0x60C` on 3395 and `0x9D4` on 8290.
- `--serial 9CHAR` writes the separate 9-character production/device
  serial (uppercase `A-Z` and `0-9`, for example `DEVICE123`) in plaintext
  at identity offset `0x128`. It is distinct from the IMEI SNR and the
  COBBA serial. If `--serial` is omitted, the existing value from the
  supplied EEPROM or `--base` image is preserved.

On flash EEPROM profiles using the Store-A `EEPROM` frame, provisioning
writes and resolves journal fields rather than relying on flat bytes
alone: changed security codes, serials, pair slots and identity records
are appended as framed updates when an existing journal record shadows
them. The firmware's original-IMEI/calibration checksum occupies a
model-specific field `F` (observed at logical `0x1E0`, `0x252`, `0x254`,
`0x256`, `0x270` and `0x274` across DCT3 profiles) and equals
`sum(resolved[0x120..F-1]) - (resolved[0x154] + resolved[0x155])`; when a
locally even field in the identity block matches that relation before
provisioning, the tool recomputes it after the serial or identity changes. The Sec checksum is summed over the resolved view, and
the `10 b0 01 1c` checksum directory is refreshed. The 5210 and 8855
layouts additionally carry a journaled FAID expected value at logical
`0x686` (`sum(IMEI15 ASCII) + addend`) that is updated after an IMEI
change. The original-IMEI mirror is also baked into its model-specific
resolved slot: logical `0x13C` on the NHM-2/3/5/6/9, NPM-5, NPE-3,
NPB-1/1BB, NSB-6/7 and NSM-2/3/3D families, and `0x15C` on NAM-1/2,
NSM-4 and NSM-5. Both use the firmware encoding: BCD14 XOR `0x65`, then
the Luhn check nibble in the high nibble of byte 7 (zero low nibble) XOR
`0x65`. Supply the complete factory EEPROM partition
(`factory-default.bin`, 512 KiB) for the 5210; the older 64 KiB compact
NVRAM blob is not a complete bootable EEPROM.

On supported models `provision` also repairs a known-stale DSP calibration
checksum in the stock/virgin EEPROM (8210: `3E866C` `7B26` -> `77E2`;
6250: `5FAAEE` `7095` -> `6D57`) so the firmware self-test passes without
`CONTACT SERVICE`. Only the known stale value is rewritten; an already
calibrated EEPROM is left unchanged. Verify the resulting image in the
emulator with `ROM6_IDENTITY=0` before writing it to a handset.

External EEPROM profiles use the offline `dct3 eeprom provision` workflow
described in [external EEPROM recovery](eeprom.md#provision-identity-offline).
It writes the handset identity, canonical SIMlock pair slots, original-IMEI
mirror, security-state record and FAID-derived records per model and
recalculates every known checksum. It was validated against emulator
online-service exports across 3210, 5110, 5110i, 5130, 5190, 6110, 6130,
6150, 6190 and 8810. With emulator provisioning disabled (`EE5110_RAW=1`),
all ten offline-provisioned images booted with zero resets; their identity,
security, original-IMEI, SIMlock and FAID fields match the online written
state (with the offline security-state and 5110/5110i FAID-derived records
made coherent as noted in the emulator open issues). On 6110/6130/6150 the
cosim DSP reports COBBA `00160010` while the HLE profile reports the model
COBBA, so use the matching MSID/COBBA when provisioning an image for cosim.

The emulator booted provisioned 8210, 3310, 3350 and 5210 images.
The 3350 and 5210 accepted the live MBUS service sequence. For a
registration check keep the emulator identity provisioner off
(`ROM6_IDENTITY=0`), set `DSP54_COSIM=1`, provide the matching
`DSP54_RATIO_NUM=7 DSP54_RATIO_DEN=2` and the handset COBBA registers
(`DSP54_COBBA_REG5`/`DSP54_COBBA_REG6`, for example `0x331`/`0x042` on
3310); without the ratio the identity-off boot stalls at BTS stage 0.
The online MBUS-provisioned and offline-provisioned images for the
ROM6 in-flash profiles (including 3390/3395 and the custom 3310 v6
image) both reached `REGISTERED` with zero resets under that setup; their
resolved identity, security, original-IMEI, SIMlock and FAID fields
match. Some emulator-only baseline quirks remain: the 2100 firmware does
not bring up an MBUS service stack, the 5510 emulator cannot cold-boot a
saved runtime PMM block (clearing that block or booting the offline
baseline registers), and 5210 provisioning from `factory-default.bin`
needs the stock embedded-EEPROM baseline in this emulator. These are
emulator baseline limitations rather than identity mismatches. The physical 3310 returned
the complete provisioned v5.79 image
over RS01. Its post-boot MBUS check is outstanding. The
[bench ledger](../README.md#physical-handset-tests) records physical HPI
and NOR results separately.

To change the identity of an already-provisioned image without rebuilding
the MCU/PPM area, pass an existing flat image or verified backup directory
with `--base` instead of `--mcu`/`--ppm`/`--eeprom`:

```sh
"$d" provision --model 8210 --base backup/A.fls \
  --imei IMEI_8210 --cobba COBBA_8210 -o reidentified.fls
```

The command preserves the program area and non-identity EEPROM bytes and
recomputes the identity block, pair slots, FAID completion and checksums.
Write the result with the normal `dct3 write --scope full
--overwrite-eeprom` flow so the RS01 safety boundary, full readback and
verification still apply. On 8210 v5.31 the resulting 0x120-byte ROM6
identity block matches the block produced by a physical EepromTool
write with the same COBBA, IMEI and flash seed.

For an image patched with NokiX `kill_faid_check`, the patch replaces the
flash comparison/seed with `DEADFA1D` and erases the four-byte PPM-end
seed. When `provision` detects that signature it uses `DEADFA1D` as the
flash seed for the FAID/MSID records and reports
`NokiX kill_faid_check detected: flash seed DEADFA1D`. An explicit
`--flash-crc` or `--msid` still overrides it, with a warning when it
differs from `DEADFA1D`. `kill_mcu_check` keeps the PPM-end seed, so the
normal image-seed path applies. For the separate I²C EEPROM workflow, pass
`--flash-crc deadfa1d` (or the handset's `--msid`) when the paired flash
image has `kill_faid_check`.

To read only the handset COBBA identity, use `dct3 cobba --port PORT
--model M [--power SETUP]`. Choose the [power setup](#power-and-recovery)
that matches the wiring. `dct3 service` talks directly to the handset
over MBUS or FBUS.

The desktop **Provision image...** dialog can use the service command to
prepopulate its identity fields. Choose the ESP32 port and power mode,
leave **Use FBUS** clear for MBUS or enable it for FBUS, then press
**Read identity** on the powered phone. Valid IMEI, COBBA, five-digit
security code and nine-character device serial values from the handset
replace the corresponding form fields; missing or malformed optional
values leave the current field unchanged. The modal stays open while the
task runs, and **Read COBBA** still reads COBBA through the cold-start
BT2/HPI path when preferred.

### Waking a charging phone

Select **Battery + relay** or **Dual relay** and leave a charged battery
fitted. Begin with the handset off so the tool can see it start charging.
Choose **Phone → Wake from charging (FBUS)** or run

```sh
dct3 service --port /dev/ttyUSB0 --wake --power battery-relay
```

The station uses standard FBUS at 115200 baud. After the startup `D0`,
the host waits four seconds and asks for phone status (`04/01`). Only
a matching `04/02` response in mode `04` permits the mapped Power key
(`0C/42`, key `0D`). The host presses it once, listens during the
1.35-second hold and sends key-up even if the second `D0` arrived early.
The second beacon confirms a restart. Check the display for normal
startup and network registration.

**Battery + relay** releases the charger after restart. **Dual relay**
keeps both supplies connected until **Stop** or **Ctrl+C**. The sequence
was observed on an 8210 running 8290 v5.22. Other firmware may behave
differently. The command uses the stock keypad service and leaves handset
firmware untouched. It is independent of the 5510 Music DSP cable mode.

### Service command behavior

The normal MBUS service prologue sends `64/01` (enable extended
commands) before `64/02` (enable service mode) and reads the
security-record selector from either reply; the FBUS path negotiates the
same selector from its enable reply. The selector is `0x4F` for the older
NokTool and Rolis exchange, `0x57` for the 8210 v5.31 exchange used by
EepromTool, `0x7E` on the 5210 v5.40 path, and `0x75` on the 8250 v6.04
service exchange. `B4` MSID read, `B6` IMEI write, `B8` FAID write
and `BA` SIMlock write all use that selector, and the tool checks both the
reply status and the selector echo. On selector `0x75`, `B6` carries an
extra `0xFF` after the security-record checksum; without it the IMEI does
not commit. `--verify-only` reads and checks the IMEI without writing;
`--simlock` includes `BA`. `--power-off` sends the MBUS `CE/1D 00 04 00 00`
phone-test power-down command (also available from the desktop **Phone**
menu). With **Battery + relay**, a live phone gets this request before
the flash loader starts. The host waits for idle service lines after the
relay opens. If the lines stay active, switch the phone off manually and
retry. An idle phone needs no shutdown request. Except for selector `0x75`, `BA` writes all ten
EEPROM pair slots with the `ff 01..ff 0a` suffix for every advertised
selector, including the extended-command selectors such as `0x4F`, `0x57`,
`0x7E`, `0x46`, `0x4B`, `0x4C`, `0x58`, `0x59`, `0x5A` and `0x7D`. The
paths carry the canonical ROM6 SIMlock-2 record (byte 8 set) on ROM6
revisions; the generic Lock2 record leaves ROM6 firmware SIM-locked and
non-registering. Selector `0x75` keeps its single `BA` frame with the
trailing `0xFF`. For selector `0x4F`, if `B6`
is rejected or its IMEI does not commit, the tool falls back to the direct
legacy `67` write and verifies with `66`. The service write order is
`B6` IMEI, `B8` FAID, `BA` SIMlock, `66` IMEI verify, then `CD/01`
original IMEI and `CC/01` readback. `CD/01` carries the 15 IMEI digits as
numeric byte values (`3,5,0,...`), matching the 8250 service protocol.
To skip the final UI settings reset, pass `--no-reset` or clear
**Reset settings after writing**. On a physical bridge use
`--power button` when the handset is already powered on. For a charger
start with the battery fitted use `--power battery-relay` or, when both
supplies switch together, `--power dual-relay`.

### UI settings reset and storage readback

The identity checks finish before the optional reset. **Verify only**
and `--no-reset` skip the reset and its power hold. A reset can change
personal preferences. The workstation sends it once and never retries
the write after a lost reply.

1. **Sent** means the station took the `65/08` request. FBUS sends
   `00 01 65 08 00` with the single-frame count and the next sequence
   number while extended commands are enabled.
2. **Reported** requires the matching link acknowledgement and the
   handset's `01 01 65 00` application reply. `01 01 FF 65` is a rejection.
   An ACK alone, a startup beacon, a fresh identity read or a relay
   acknowledgement cannot establish persistence.
3. **Storage readback** is a separate check during a fresh two-pass
   NOR backup. On known in-flash layouts the tool looks for a single
   live Store A, checks journal framing and resolves all eight bytes of
   field `0701`. It checks the entries supplying those bytes and ignores
   stale check bytes on unrelated or superseded entries. A match confirms
   what the two reads contain. It cannot tell
   which command wrote the value or whether every setting has its default
   value. An incomplete store produces a warning and preserves the raw
   backup. The Library marks that copy for review, skips automatic Base
   selection and leaves the handset identity alone. You can still select
   the copy for recovery. Let the phone finish startup and take a new
   backup before relying on it for a restore.

The handset can still be programming NOR after **Reported**. Keep
power connected. With **Battery + button**, leave the battery fitted
and wait for saving to finish before switching off. All relay modes
hold the port after the report. This also prevents a subsequent backup
from requesting an automatic MBUS shutdown on **Battery + relay**.
Wait for saving to finish before choosing **Release charger** on that
setup or **Release power** with **Dual relay** or **Relay only**.
Click the button, or use Tab and Enter. In the CLI press **Ctrl+C**
after the report to release the relay. If you close the desktop window
during a reset, it waits for you to release the relay. An unconfirmed
result keeps the window open so you can read the warning.
There is no validated service-port signal for the final NOR operation.
For unattended identity checks use **Verify only**. A write with
`--no-reset` skips both the settings reset and the operator hold.

If the phone gives no valid reply within 45 seconds, the command reports
**Unconfirmed** and the CLI exits with an error. This deadline bounds
the reply wait. It gives no guarantee about hardware save time. On a
timeout, lost connection or early Stop with a switched supply, the host
avoids sending a power-off command. If the station still has power, its
independent charger cutoff remains in effect, normally 26 seconds from
the last bus transaction. Check the phone and relay before reconnecting.
The updated station releases the UART at cutoff. With an older station,
restart the ESP32 after cutoff if it still reports a busy bus.

To check a specific stored value, compare a new backup with a known-good
image for the same handset and firmware. Use **Compare snapshots** in
the Library or run

```sh
dct3 image diff --model 3410 known-good.fls backup/after-reset/A.fls
```

The comparison follows each live Store A generation to its current field
`0701`. It reports a match, a difference or an incomplete store separately
from other changes. A byte-for-byte match of that field verifies its value
against the reference, even if the journal moved. It cannot establish that
all other preferences were reset.

`service --read` reports the software version, product code, order
number, product and basic product serials, manufacture/purchase dates,
MCU checksum, ASIC and COBBA versions, external DSP version, language
pack, security code and decoded SIMlock state where the handset supports
the query. Legacy queries are best-effort so unsupported commands do not
turn a valid read into a failure.

The connected 8210 handset (running compatible 8250 v6.04 firmware) was
re-read over both MBUS and FBUS after the prologue and decoder changes.
Both paths negotiated selector `0x75` and returned software version
`V 6.04`, product code, language pack, MCU checksum, ASIC, COBBA,
internal and external DSP versions, security code, order and serial
fields, manufacture month and four decoded SIMlock states, alongside the
existing IMEI, original IMEI, COBBA, MSID and Flash CRC fields.

For MBUS and FBUS writes, a full `B4` MSID supplies the COBBA serial,
flash seed and free hash automatically. `--cobba`, `--msid` and
`--flash-crc` are optional overrides (or fallbacks for firmware whose
`B4` returns only the short B5 reply). The user only needs to supply the
IMEI; `--flash-crc` is not normally required. If an override conflicts
with the handset-reported COBBA or flash seed, the tool refuses the
write before sending records.

On an 8210 running v5.31, EepromTool writes zero to byte 9 of the IMEI
record. The older NokTool exchange used `FF`. Both values were accepted.
The project uses zero. When the phone updates its settings it can move
the active bank from `3E0000` to `3D0000`. Compare the active bank after
a restart.

The 8210 retained the service writes after a power cycle. A subsequent
`66` request returned the expected identity. The 5210 running v5.40 used
selector `7E` over MBUS and FBUS. Its original identity was restored and
checked in a fresh FBUS session. The 3350 path with selector `4F` was
tested in the emulator.

The FBUS path negotiates the same selector from its enable reply and is
verified against the emulator. It needs GPIO18 (`WHITE`) set to push-pull
after `fbus.begin()`: the PUP
`initBus()` leaves it open-drain, which leaves the FBUS TX line low and
prevents the phone from receiving commands. With that fix the 8210
receives valid `1E FF 00 D0` / `1E 14 00 F4` boot frames and answers
FBUS D1/66. The PUP/MBUS path remains the physical flashing safety
boundary.

### In-flash image checks

The offline image checker recognises the flat DCT3 in-flash layout:
MCU block table and 16-bit MCU checksum/footer, 32-bit PPM block
checksums, PMM linked entries with 16-bit data checksums, and the EEPROM
frame with its two additive checksum fields. It also reports the IMEI
security mirror, security code and PMM security-counter state.

```sh
"$d" image check --model 8210 backup.fls
"$d" image fix --model 8210 backup.fls -o fixed.fls
"$d" image fix --model 8210 backup.fls -o fixed.fls --fix-checksums
"$d" image fix --model 8210 backup.fls -o fixed.fls --fix-seccode --clear-seccode-counter
```

Repair writes only the computed header fields or the exact PMM entry
length; it never overwrites a whole PMM block. Without `--fix-*` flags,
`image fix` repairs checksums, the security-IMEI mirror and the PMM
security code. NokiX `kill_faid_check` (the `DEADFA1D` comparison sentinel
and erased PPM-end seed) is recognized as an intentional FAID bypass, but
its MCU code patch still changes the MCU checksum: `image fix --fix-checksums`
updates the MCU header and footer checksum while preserving the sentinel and
erased seed. NokiX `kill_mcu_check` (the `DEAD` checksum and pseudo
block-table entry) genuinely bypasses the MCU checksum check, so its patched
header bytes are preserved. Independent PPM/EEPROM/PMM damage is still
checked and repaired in both cases.

The normal `plan`, `simulate`, `write`, `emu-flash` and `verify --base`
commands check the composed image with the same analyser. A mismatch
prints each damaged checksum and stops unless `--fix-checksums` repairs the
composed target or `--allow-checksum-mismatch` confirms continuing. The
desktop shows an **Image checksum mismatch** dialog with **Fix checksums &
review**, **Write anyway** and **Cancel** choices; the normal write review
then shows the repaired image or keeps the warning if continuing. This is
separate from the I²C EEPROM `check`/`repair` commands and from the
transport CRC checks in the flash protocol.

### KNK containers

The older tools also store flat flash data in a `.KNK` file: a 16-byte
little-endian header with the `KNOK` identifier, CPU start address, a file
type (`1` partial or `2` full) and an 8-bit complement checksum in the low
byte of the final word, followed by the raw flash bytes.

```sh
"$d" knk info backup.knk
"$d" knk import backup.knk -o backup.fls
"$d" knk export --start 200000 --full backup.fls -o backup.knk
"$d" knk export --start 240000 backup.fls -o partial.knk
```

`knk info` and `knk import` validate the `KNOK` identifier, header checksum
and known file type. `knk export` writes a partial container by default;
`--full` requires start address `200000` and marks the payload as full
flash. Export and import reject an existing output path. The KNK container
is only a wrapper: commands such as `image check`, `plan` and `write`
continue to consume flat images after `knk import`.

## LCD progress and lighting

The RAM algorithm draws the stage, percentage, bar and **KEEP POWER ON**,
then writes the panel over MAD2 GENSIO. The 8210 uses a 504-byte 84 × 48
frame. The 3310 uses the 84 × 48 Split driver over its GENSIO ports.
Wider profiles have their own reset, geometry, pixel layout and
initialisation. The emulator presents guest writes on the handset display
and reports the state of the cable separately.

![Progress drawn by the RAM algorithm](images/8210-loader.png)

| Stage | What has completed |
| --- | --- |
| READ | Requested flash pages during a read or emulator review |
| BACKUP A, BACKUP B | Pages of that independent pass |
| CHECK | Live source comparison or the verification probes before programming |
| ERASE, WRITE | Work within the approved programming batches |
| VERIFY | Block readback or the final full read |
| ERROR | A RAM job returned an error. The bar stays at the previous completed job. |

A percentage applies to the **current pass**. It can restart when the host
moves from reading to programming or to full verification. The bar uses
completed pages or jobs, so a long erase can hold it still. Only the host
can compare the full readback and report a final match. The initial ROM
handshake and BT2 upload happen before display code runs. Only the
host's final verification establishes success.

- Progress is automatic on supported hardware and emulator builds. Use
  `--no-lcd` or clear **LCD + lights** to suppress display and lighting.
  `--lcd` requires the selected panel driver. DR32 has no panel driver.
- The RS01 loader requests lights after its first frame and releases
  them after the first transfer. The LCD stays active. The
  [test ledger](../README.md#physical-handset-tests) distinguishes a
  visible screen from a light output alone. The 3310 needed
  the stock flash-header/power-init CTRL I/O directions and GENSIO
  configuration latches (`0x70-73`, `0xB0-B3`, `0xAF/6F/EF`, `0xAD/ED/AE/EE`)
  before display access because BT2/PUP does not execute that firmware
  init. Its panel path polls only GENSIO write-ready bit 0 and starts one
  write transaction per frame instead of rewriting CFG between the home
  command and pixel data. GENSIO CFG is `0x25` for Split/Wide/Mirror96/
  Navi and `0x21` for Classic/Gen84/Business/Rom4/Mirror84; Legacy uses
  `0x25` at its `0x28` port. Other boards still need bench tests. The 3210
  and 7110 need separate COBBA lighting support.
- The emulator observed panel data from all 28 display profiles. It
  shows the first observed light pulse for 600 ms. Some profiles have
  only one observed light output. See [the coverage table](resident.md#display-coverage).
- DR34 adds four header bytes at offset `0x10` for stage, start percentage,
  end percentage and unit count. RS01 carries this tag in each command.
  A missing GENSIO ready indication disables further drawing for that
  upload. Payload CRCs and writer results remain mandatory.

## Offline and bench commands

Offline work opens no service connection. For example, inspect the backup
and run the planned operations in host memory.

```sh
d=dist/linux/dct3
"$d" models --detail
"$d" chips
"$d" layout --model 6210 --chip 00898896
"$d" layout --base dct3-output/6210-original --detail
"$d" inspect backup/A.fls
"$d" split --model 8210 -o dct3-output/parts backup/A.fls
"$d" simulate --model 8210 --base backup/A.fls --chip 008988C2 \
    --custom -o dct3-output/simulated.fls custom.fls
```

`split` accepts an explicit PPM address via `--start`. To reverse the
operation, pass the resulting MCU, PPM and settings files in order to
`join --model 8210 -o combined.fls`. Use `compare A.fls B.fls` for exact
byte comparison and SHA-256. **Plan** and **Simulate** take a full image
or a verified pair as **Base**. Geometry from a raw file is an offline
assumption unless specified with `--chip`.

### Real ESP32

See [the measured pin map](../PINS.md) before connecting anything.
For normal FBUS the cable used here has white on GPIO18 **into the phone**
and blue on GPIO19 **out of the phone**. The dedicated **5510 Music DSP**
mode swaps the ESP32 UART to TX19 and RX18. See the
[5510 wiring notes](../PINS.md#nokia-5510-music-dsp). GPIO25 drives MBUS open-drain. GPIO27
samples it. GPIO21 switches the charger positive. GPIO22 is reserved.

Use a port such as `/dev/ttyUSB0` or `COM3`. `auto` requires one serial
port. `status` checks the bridge without requesting a relay pulse. A
normal USB connection may reset the development board. Close other
serial programs. The examples assume the **new reader or station**
application is installed. These commands start a handset when requested.

```sh
d=dist/linux/dct3
port=/dev/ttyUSB0
"$d" ports
"$d" status --port "$port"
"$d" id --model 8210 --port "$port" --power battery-relay
"$d" read --model 8210 --port "$port" --lcd --start 200000 --end 20FFFF -o first64k.fls
"$d" backup --model 8210 --port "$port" -o before
"$d" audit --base before
```

### Power and recovery

Select **Power** to match the bench. The desktop remembers the choice
in an initialized store. An explicit `--power` takes priority. Both the
desktop and CLI use the same station commands. GPIO21 reports its logic
level only. The station cannot tell whether a battery is fitted or which
contacts actually closed.

The **6090** defaults to **Radio + button** (`--power button`). GM8B
ties VCHAR and ICHAR to ground, so charger detection cannot start this
radio. Wait for `ARMED` with the radio off. Follow progress on the
computer. The [station support](flash-catalogue.md#nokia-6090-radio)
has been tested only on simulated buses.

- **Battery + relay** (`--power battery-relay`, the handset default) keeps the
  battery connected. GPIO21 switches the charger. Start with the phone
  off, or let the workstation request MBUS shutdown if the phone is on.
  The loader releases the charger and requests CCONT shutdown at the end.
- **Dual relay** (`--power dual-relay`) connects the battery and charger
  together on GPIO21 high. Both disconnect when the job ends. The host
  waits for the loader to acknowledge STOP before releasing the relay.
- **Relay only** (`--power relay-only`, also `--power charger`) uses
  the charger with the battery removed. It supports all available BT2
  operations including NOR writes, I²C writes, verification and recovery.
  A running-firmware service session may be too short without a battery.
- **Battery + button** (`--power button`) leaves GPIO21 low. Disconnect the
  charger and fit a charged battery directly. For flash, EEPROM or COBBA
  leave the phone off. At **WAIT** switch off or reseat the battery.
  At **ARMED** press the key briefly and release it. The station allows
  90 seconds for idle lines and 60 seconds for a start. Stop or Ctrl+C
  cancels a pending prompt. A complete backup normally takes one press.
  For MBUS and FBUS, turn the phone on normally and wait for startup.

For service with a relay, the host holds GPIO21 high through the session.
The charger can wake the phone from off. A service packet requires running
firmware. MBUS listens for a checksummed startup broadcast. FBUS allows
three seconds for the firmware to start with a battery fitted. **Relay only**
can resume individual MBUS identity queries across short boots. The host
checks COBBA and the flash seed again before accepting a combined result.

If a relay-powered identity read fails, the desktop offers **Retry** only
after confirming that GPIO21 is low. Fit a battery independently of any
relay, switch on and wait for startup. Retry repeats the read in manual
mode. Cancel keeps the previous power setup. A terminal prompts once.
Scripts exit with a message to repeat the read with `--power button`.
This fallback never replays a write. After a matched full readback on a
selected handset, the desktop offers a separate post-boot service check.

Use `pulse --port PORT --ms 1000` for a relay test. On a dual-relay bench
that pulse connects both supplies.

- `status` should report `RS01  One start per operation`. Legacy bridges
  cycle the charger between segments. The host refuses multi-start button
  transfers on them. Single ID remains available on button-capable v2
  firmware. DR32 is restricted to the original 8210 charger procedure.
  See [the one-start protocol](resident.md) for timers and abort behaviour.

If the ROM misses a button start, the host releases the bus and arms
again, up to twice. Each retry needs a fresh press. Keep the same phone
on the cable. A normal restart checks the ASIC, flash ID and COBBA against
the first successful start. [Internal RAM recovery](resident.md#internal-ram-recovery)
checks the ASIC, chip ID, header and firmware strings instead. These values
can match on two phones. A mismatch stops the operation. If you selected
a BT2 file, the host loads it again after each reset of the station session.

On a read error the host retries the affected segment up to twice. A fast
write retries from the first batch of the interrupted sector. A normal
write stops on a lost reply. Follow the recovery procedure below to
compare the live flash with the approved plan before continuing. Never
remove the battery or disconnect the cable during a live transfer.

### Backup, approval and recovery

The default write path requires a verified pair from this tool. Fast mode can
use a backup as a recovery image. The directory contains `A.fls`, `B.fls`,
both audit files and `pair.txt`. A reads segments in ascending order and B
in descending order. Most boards use 24 pages per segment on A and 25 on B.
The 6210 and 6250 use four and five. Each segment reads its pages in ascending
order. Both passes fetch every page from the chip. The RS01 loader enters at
`13/6/3` and then uses the board's payload timing. The [slow profile](resident.md#command-timing-and-failed-reads)
uses `16/16/30` on both passes. Every 4 KiB page has an
address, CRC32 and SHA-256. Both files must match byte-for-byte. A physical
pair and an emulator pair are distinct.

After restoring an original dump, run `dct3 audit --base before readback.fls`
to check the backup pair, the separate reverse readback and its
`readback.fls.audit` records. All three files must match. For a deliberate
firmware change, compare the readback against the prepared target instead.

With the write-capable station installed, `preflight` sends two VERIFY
batches. It does no erase or programming. First review the simulated
result and keep the backup and journal outside the work directory.

```sh
"$d" plan --model 8210 --base before --custom target.fls
"$d" simulate --model 8210 --base before --custom target.fls -o proposed.fls
"$d" preflight --model 8210 --port "$port" --base before
```

Only when ready to change a **physical phone**, supply the exact target
hash printed by Plan. Review the model, port, file and EEPROM range first.

```sh
"$d" write --model 8210 --port "$port" --base before --custom target.fls \
    --confirm "$approved_target_sha256" -o readback.fls
```

The station binds a one-use SHA-256 chain over the encoded batches. It
checks packet order, ranges, chip and write permissions before sending
each batch to the already-running handset. The C3 algorithm checks the live manufacturer, part and CFI
geometry. A change from zero to one needs an erase. Other changes can
program directly. Unchanged bytes in an erased block are rebuilt.
One batch contains at most six jobs within one physical block. The reset
vector sector goes last. The host reads each changed block back from
the array and compares it, keeping the RS01 session open.
The final verification uses a complete reverse-segment read and compares
the saved file with the approved target.

### Sector order

For a parked emulator, preview, simulation, safe retry planning and
fast writes follow ascending CPU addresses, including the vector sector
first when selected. The physical order below is used for recovery.

On hardware both write paths process program sectors from high to low, then settings
sectors from high to low. If the sector at `0x200000` needs writing, it
goes last. Within each sector the loader programs pages at increasing
addresses. File offsets, word order and the [board address map](flash-catalogue.md#four-mib-address-maps)
stay the same.

For example, a full 6210 write on the Intel `00898896` starts at
`0x590000` and works down to `0x210000`. The settings pass starts at
`0x5FE000` and ends at `0x5A0000`. The final erase covers `0x200000–0x20FFFF`.

The host chooses this order. On the supported NSM-3 settings move it
installs the replacement journal at `0x3E0000` before retiring the copy
at `0x3D0000`. Delaying the vector sector leaves the original reset
instructions in place until the last erase. A partial image can still
fail to boot. The handset's mask ROM can accept BT2 even with blank
vectors, as tested on the Sharp 8210.

### Fast write path

The full pre-read/preflight/full-readback path is the safe default. For a
faster recovery or provisioning flash, `--fast` (and the desktop **Fast**
checkbox) skips the pre-flash live read, the `--base` requirement, the
two VERIFY probes and the per-sector/final wire readbacks:

```sh
"$d" write --fast --model 8210 --port "$port" --scope full \
    --overwrite-eeprom --confirm "$approved_target_sha256" \
    -o journal-base.fls target.fls
```

Check the exact erase units first with `plan --fast` and the same input,
layout and chip. Fast mode skips the live pre-read. Each selected sector
uses the `EraseBlind` (`C3J1` op 4) job, then programs against the erased
baseline. A short custom file ends at its last byte. Supply a Base for
partial sectors or gaps between MCU and PPM so the plan can rebuild those
bytes from the backup. If those bytes may have changed, use a safe write. The ARM
loader still checks the chip/CFI geometry, erases, programs and verifies
every programmed word and block CRC (`after_crc`) and returns the checked
`C3R1` reply. The host validates the batch chain and every reply. No full
readback is sent over the wire unless `--verify` is supplied.

For whole sectors, `--base IMAGE_OR_DIR` is optional. The journal records
the path and digest of a supplied backup for recovery. Fast mode assumes
those bytes are current. Without `--base`, the journal records `backup none`. If a fast
write fails without a backup image, the journal receives
`recovery no-backup-image` and the error reports that a complete image
must be re-flashed. With a backup it records the backup path. `--verify`
reads back the entire flash for a complete target. For a partial fast plan
without a Base, only the written sectors can be compared. The journal and
history identify that limited check. It cannot become a verified Base.
`--no-verify` may also be used on the safe path to skip wire readbacks
while retaining the live pre-read and plan. The emulator supports the
same fast flags (`emu-flash --fast [--verify|--no-verify]`).

A fast write to an 8210 with Intel `008988C2` took 787 seconds on charger
power. It erased 39 sectors and programmed 476 pages in 97 batches. A
separate `dct3 verify` took 317 seconds and matched the complete image
at `200000–3FFFFF`.

On a transport failure the host records `retry N at <batch> from <sector-batch>`
in the write journal and sends `off`. It starts the resident again, checks the
handset identity and binds the remaining plan from the **first batch of the
interrupted sector**. This erases and rebuilds that sector. The host allows
eight retries at a given point. Only advancing beyond the furthest completed
batch resets that count. A checked refusal from the flash chip stops the write.

If the station reports `FAIL rs_send` with `clk=0/0 rx=0/1` during a write
payload, it saw a low data line after releasing it for a one. In Fast mode
the GUI and CLI increase the setup, low and high times on successive retries
from `8/1/2` to `13/6/3` to `16/8/6` µs. The log and journal show each change.
The slower timing holds for the rest of that write, including compressed
batches. A new write starts at the board default. Boards already at
`16/8/6` stay there. An explicit `--pup-timing` fixes the timing for the run.
The host can do this with existing RS01 stations that report the pin levels.

With a directly fitted battery, a lost loader session can leave the phone
on even after the relay opens. A partially flashed phone may be unable to
answer MBUS shutdown. If the station reports `ERR not_rest`, wait for the
transfer to stop before switching off or disconnecting power. Check the cable and contacts before another
attempt. A phone with a partly written program may need a fresh flash through
the mask ROM.

**Stop** in the desktop or Ctrl+C in the terminal requests a stop at a transaction boundary. During
programming, the tool finishes and verifies the current erase block first.
Keep all connections stable. On a transport or power failure preserve
the starting files, `.before` and `.write.log`. For hardware, reuse the
same verified pair, target and hash with a fresh readback path. A retry
is allowed only if the complete live flash matches an exact prefix of the
approved batches. If it differs, preserve a new read for diagnosis.
For the emulator, keep it parked and select a new output path. Review
the remaining changes against the current NOR or restore `.before`.

## Compressed transfers and BusC

The CLI and a new desktop workspace request LZ4 for NOR reads and writes
by default. This includes both backup passes, live comparisons, preflight
batches, Verify and write readbacks. Compression changes the transfer on
the handset wire. Saved files, hashes and the decision to run a readback
are independent. A fast write still needs `--verify` for wire readback.

The **Flash** menu has separate **LZ4 reads and verification** and
**LZ4 writes** switches. The desktop remembers existing choices in the
workspace store. Explicit command-line switches take precedence. Use
`--no-compress-read` or `--no-compress-write` to force raw transfers in
one direction, or both together to disable LZ4. `--compress-read` and
`--compress-write` still work for scripts that select LZ4 explicitly.

```sh
"$d" read --model 5210 --port /dev/ttyUSB0 -o phone.fls
"$d" verify --model 5210 --port /dev/ttyUSB0 phone.fls
"$d" verify --no-compress-read --model 5210 --port /dev/ttyUSB0 phone.fls
```

The board profile supplies the BusC word and SRAM size. The handset
checks BusC readback and tests that addresses 64 KiB apart are independent.
If SRAM wraps at that boundary or the probe fails, the tool falls back to
raw RS01. The 5110, 5110i and 6110 profiles select raw transfers directly.
See the [resident protocol](resident.md) for the probe and timing limits.

Each framed block has a 28-byte header: `C3B1` container prefix, `C3Z1`
magic, codec (0 raw / 1 LZ4), uncompressed length, wire length and both
block CRC-32 values. Wire writes carry the frame at high SRAM `0x116800`,
decompress into bounded `0x110000` storage, verify both CRCs and then hand
the original `C3B1` batch to the existing loader writer, which still checks
every page word and block CRC before and after programming. Wire reads
stage the page and compress into a bounded high-SRAM frame before sending;
the ESP32 validates the frame and decompresses to the same PAGE/PAGEZ
contract. The physical link uses `SETUP`/`READX`/`BATCHX` resident commands;
the emulator uses `readerz1/2/4` and `writerz<chip>` guests that execute the
same codec, BusC write/readback and high-SRAM probe on the real ARM model.
A block that would grow under LZ4 travels uncompressed in the same
checked frame. A loader that cannot use the upper SRAM bank falls back
to ordinary raw RS01. Internal RAM recovery, I²C and service-bus traffic
do not use this transport.

The implementation lives in
[`xfer_codec.h`](../firmware/handset/xfer_codec.h); host/ESP tests cover
round trips, corrupt frames, length/CRC rejection and bounded decompression.
`make check-emulator-compressed` exercises compressed backup audit and
full framed write/readback on every catalogue profile with a verified loader
configuration: 2100, 3315,
3310, 3330, 3350, 3410, 3610, 5130, 5190, 5210, 5510, 6130, 6150,
6190, 6210, 6250, 7110, 8210, 8250, 8290, 8810, 8850, 8855 and 8890
(1, 2 and 4 MiB; BusC `6a0f6120`, `590f6520`, `ee176520`, `7f0f6120` and
`6a0f6520`; 128–512 KiB main SRAM), with additional Intel B3 1/2/4 MiB
chip probes (`00898892`, `00898890`, `00898896`). The 3210 is read-only on
this rig because it requires external VPP, so the suite verifies its
compressed read and confirms the write refusal before any flash batch. The
5110, 5110i and 6110 profiles (64 KiB main SRAM) are exercised with compression
requested and must log the automatic raw RS01 fallback and use the
`DCT3-EMU-READ/2` audit. Every compressible catalogue entry's BusC word and
configuration byte match the first four bytes of the corresponding stock
fixture.

For a fast write with `--no-compress-write --verify`, the loader programs
raw batches and defers `SETUP` until final readback. With LZ4 writes
enabled, `SETUP` runs before the first batch. The audit records the
sequence and page grouping after setup.

The ESP32 chooses the bulk payload timing only after `RESIDENT`:
`--pup-timing S,L,H`, `--read-timing L,H,G` and `--reply-timing L,H,G`
override the model defaults.
The 5210 A1 / `008988C4` defaults are `8/1/2` for writes (effective 8 us
low + 2 us high), `4/4/4` for compressed payload reads, `6/6/12` for raw
reads and `6/6/40` reply words. The 5110, 6110, 6210 and 6250 use the [slow link
profile](resident.md#command-timing-and-failed-reads) with `16/8/6` writes
and `16/16/30` for both kinds of read and all replies. Other profiles use
`8/1/2` writes, `6/6/12` compressed reads, `10/10/20` raw reads and
`16/16/30` replies. BT2 uploads use `13/6/3`.

On the 5210, faster write timings (`6/1/2` and `7/1/2`) passed short
tests but produced single-bit errors at `550000` on a full write. The
`8/1/2` setting passed that sector and a full 4 MiB transfer. With the
LCD enabled, writing the 3610 NAM-1 v5.11 image took 8 min 25 s over
one charger start. All 173 batches passed their loader CRC checks.
The handset booted and responded over MBUS and FBUS.

A full compressed 5210 read transferred 2,619,785 bytes for a 4 MiB
image. In separate 128 KiB tests, `4/4/4` data with `6/6/40` replies
took 13.25 s. The same bytes took 26.78 s at `10/10/20`.

The CCONT and non-Split LCD drivers wait for transaction-ready before
selecting `CFG` and between the command and data phases. Without these
waits, the CCONT watchdog reload failed after display updates. The
3310 Split panel uses one `CFG` write per frame and polls write-ready
bit 0 between bytes. With this sequence, the 3310 displayed progress
during an 88-batch v5.79 write that took 4 min 20 s.

The receiving board determines how the CPU sees a 4 MiB chip. On a
top-boot 5210 the eight small sectors occupy `3F0000–3FFFFF`. The 3410,
6210 and 6250 invert A21, placing them at `5F0000–5FFFFF`. The native emulator
uses a linear map. See the [address map and schematics](flash-catalogue.md#four-mib-address-maps)
before adding a new board.

## Supported scope

The [shared catalogue](../firmware/dct3_service/catalogue.h) lists 29
profiles and 58 chip IDs. See the [current bench ledger](../README.md#physical-handset-tests). Identification, array reading, erase geometry
and programming are separate capabilities. A product tag in a file is
evidence about its contents. It cannot prove which silicon is present.

| Target | Evidence and limits |
| --- | --- |
| Physical hardware | See the [model and chip results](../README.md#physical-handset-tests) and the [Sharp recovery test](sharp-lh28f160bve.md). |
| ESP32 station | RS01 uses the [flash writer catalogue](../README.md#flash-catalogue), board wiring and detected capacity. Standalone and LCD writer images are packed in a dictionary for the station build. The older standalone handset path requires A1. |
| New flash families | Source-built writers for AMD/Fujitsu 29LV, Atmel 49BV, ST M28W/M29W and older Intel 28F parts are exercised in Unicorn for erase, program, wrong-ID and wrong-sector-length rejection. No physical handset writes were added to the bench ledger. |
| Native emulator | RAM transfers on 5110, 8210, 3330 and 5510 with 1, 2 and 4 MiB Intel top-boot B3 and C3. LCD tests on 30 profiles. |
| 3210 | NOR reads and backups only. The external VPP circuit has yet to be built. The station has no support for it and rejects NOR writes before the first batch. |
| 7110, dual devices | Possible second flash. Physical writes disabled. Separate bank mapping is required for a second ID. |
| 6090 (NME-3) | [2061 BT2 and headless RS01](flash-catalogue.md#nokia-6090-radio), single 2 MiB NOR, [8 KiB D601](eeprom.md#nokia-6090). Experimental, no physical test. |
| Other chips | Some entries only support array reads or offline planning. |

Do not infer other handset compatibility from the catalogue. The
[protocol measurements](protocol.md) refer to the original NSM-3 setup.
Device-specific restore records and raw images stay in the local bench archive.

## Build and validate

For USB and offline work, `make cli` builds `dist/cli/dct3` with GNU
Make and a C++20 toolchain with static libraries. `make windows-cli`
uses MinGW-w64 and produces `dist/cli/dct3.exe`. This build talks to
an already programmed ESP32. It omits the desktop, sockets and D3FP
payloads. Run it with no arguments for help. The Windows CLI imports
only KERNEL32 and msvcrt.

The full host executables have no Python, Qt or other application
runtime dependency. The Windows binaries use the platform libraries
GDI32, KERNEL32, msvcrt, SHELL32, USER32 and WS2_32. The static Linux
build uses X11 for its desktop and runs CLI commands without a display.
X11 still needs a functioning X server or XWayland, core fonts and a
24-bit visual. The static linker warns that optional Xlib locale and
resolver facilities may require matching glibc modules.

For a source build use GNU Make, a C++20 compiler, the Arm GNU embedded
compiler and binutils, and the X11, XCB, Xau and Xdmcp development
archives. The 956-byte BT2 images are assembled from `firmware/handset/bt2.S`.
The station selects a hardware image by profile. The emulator client uses
the same source with [D3FP/1 framing](protocol.md#emulator-cable).
Physical station commands accept `--bt2 FILE` to transfer a
caller-supplied 956-byte loader into ESP32 RAM for that run. The host and
station compare its CRC-32 before selecting it. A later run without `--bt2`
selects the source-built image again. Supplied loader files are not bundled
or copied into the repository. For example:

```sh
dct3 id --model 8210 --port /dev/ttyUSB0 --bt2 ./BT2.bin
```

Successful transfer confirms only that the file reached the station intact;
the handset must still return a valid identity frame. The source-built
bootstrap has passed identify and HPI COBBA reporting on the 3310, and a
second bench run selected as 5210
reported the 4 MiB Intel `008988c4` flash and a COBBA value omitted from the
repository. The current station build later wrote a full provisioned v5.40
image to the 5210. All 169 batches passed loader CRCs and the handset booted.
The phone was booted before the full readback, which first differed at `599BC1`
in settings; this is consistent with startup changing handset settings. Bytes
before that address matched. The current source-built station also passed a
paired full compressed backup and full fast write-back on the 3310. Both
512-page backup reads matched; all 88 write batches passed loader CRCs, and the
compressed full readback matched the backup. A subsequent one-page compressed
read with LCD progress enabled completed. The operator observed both
the LCD and LEDs. We did not check the 3310 boot after the write.

```sh
make -j4 desktop
make -j4 windows WINCXX=x86_64-w64-mingw32-g++-posix
make check-native
```

The Windows target cross-compiles on Linux with a 64-bit MinGW-w64
toolchain supporting C++ threads. The CLI binary can also open the
desktop. The GUI binary selects the Windows subsystem. Both executables
handled 6090 file repairs under Wine 11.0 on Ubuntu 26.04.1 LTS. In earlier
tests under Wine 10.0, the GUI identified a physical 6110, completed a fast
write with loader CRC checks
and read its 8 KiB EEPROM. The [bench ledger](../README.md#physical-handset-tests)
distinguishes that run from the full Linux readback. The serial test
suite uses simulated handsets. Native Windows and its USB serial drivers
remain untested. See [Wine port selection](wine.md#using-the-windows-flasher).

### Release files

Start from a fresh clone of the release commit with no previous build
outputs. The source archive comes from HEAD. Packaging uses Git, GNU tar,
gzip, coreutils, diff, zip and unzip on Linux. Use Arduino CLI with the
classic `esp32:esp32:esp32` board and the matching core listed in the
README. The release target runs the native, ledger, desktop and ESP32
image checks. It leaves the serial port alone.

For the ESP32 compile timestamp and binary archive dates, the build uses
`SOURCE_DATE_EPOCH` if set. Otherwise it uses the commit date or the
timestamp Git stored on `LICENSE` in the extracted source. To compare two
builds use the same toolchain versions and fresh build directories.

```sh
make -j4 release WINCXX=x86_64-w64-mingw32-g++-posix
make check-release
(cd dist && sha256sum -c SHA256SUMS)
```

| File in `dist/` | Contents |
| --- | --- |
| `dct3-flasher-linux-x86_64.tar.gz` | Linux desktop and CLI in one executable |
| `dct3-flasher-win64.zip` | Windows desktop and console executables |
| `dct3-esp32.zip` | Merged 4 MiB reader and station images, checksums and installation instructions |
| `dct3-source.tar.gz` | Source, tests and documentation from HEAD |

Publish the four archives together with `SHA256SUMS`. The source tarball
records the commit ID. `make check-release` repeats the final package check
without recompiling. It compares the source tree with HEAD, checks the
archive entries and hashes, compares each executable and ESP32 image with
its build output and runs the extracted Linux program with `--version`.

Run `make portable` for just the hosts and `HOST-SHA256SUMS` or
`make bridge-package` for the ESP32 images. The host archives include the
quick start guide, pin map, wiring diagram, licence and component notices. See [bridge installation](../README.md#install-the-esp32-bridge)
for the difference between an Arduino build and a merged image.

### Build targets

| Command | Output or check |
| --- | --- |
| `make family` | `build/family/dct3_service.ino.bin`, RS01 and DR33/34 read-only bridge |
| `make station` | `build/station/dct3_service.ino.bin`, NOR and external EEPROM station |
| `make reader` | DR32 read-only build using the native packer |
| `make check-bridges` | Rebuild and inspect the two family applications for the expected RAM images and excluded writers |
| `make check-native` | Image parsing, per-chip sector geometry, KNK container round-trip/checksum checks, SHA-256, scripted bridge, actual ESP32 parser with fake GPIO, UI safeguards and checksum prompts |
| `make check-lcd` | Execute linked big-endian DR34/C3 verification and standalone new-family writers in Unicorn, checking the Split panel NOR mux, PUP data, LCD commands, pixels, timeout handling, erase/program commands, wrong IDs and wrong sector lengths |
| `make check-cli` | Exercise the USB-only CLI with simulated NOR and external EEPROM on private pseudo-terminals |
| `make check-win-cli` | Run the same USB-only checks under Wine with a disposable test prefix |
| `make check-serial` | Run the packaged Linux CLI against the compiled ESP32 parser on private pseudo-terminals with simulated GPIOs and in-memory NOR |
| `make check-maps` | Exercise the same 4 MiB Intel part on six board profiles, check station compatibility and inject VPP and write-protection failures |
| `make check-win-maps` | Repeat the board and chip mapping tests with the Windows executable under Wine |
| `make check-win-serial` | Exercise the Win64 executable with the same data through Wine using a temporary COM247 mapping |
| `make check-recovery` | Lose the first programming reply, reject unrelated flash changes and resume from the verified partial write over a Linux PTY |
| `make check-win-recovery` | Repeat the interruption and recovery checks with the Win64 executable under Wine |
| `make check-emulator` | Compare cross-sector writes and restores on isolated loopback ports. With LCD enabled on 3330 and 5510, also check all 4 MiB before and after changing 19 bytes across `0x400000` and after restoration |
| `make check-service` | Run the reset and backup tests below, then verify identity writes without a UI reset on generated 8210, 3350 and 5210 images in the emulator |
| `make check-service-backup` | Use private MBUS and FBUS station ports to test a delayed save, rejection, disconnect and immediate backup. Check both full reads and the Library warning for an interrupted save |
| `make check-win-service-backup` | Repeat the station checks under Wine with a directly fitted battery for the successful reset. The Linux check exercises Ctrl+C on the held relay |
| `make check-panels` | Check single-page display output and disabled controls across 28 emulated profiles |
| `make check-fiasco` | Check combined multi-PPM releases from the local corpus in `FIASCO_DIR` |
| `make check-emu-fiasco` | Flash 8250 and 3310 packs on a virtual 8210 and verify the supplied addresses and retained tail |
| `make check-refresh` | Rebuild one C3 block in an isolated emulator and compare the full image |
| `make check-cross-flash` | NR1 on an emulated 8210 while keeping the original EEPROM. Pass `--whole` to `tests/integration/cross-flash.sh` to test full NR1. |
| `make check-dsp` | Private ROM6 controls and [DSP mailbox experiment](dsp-accif.md) |
| `make check` | Native checks and README ledger consistency |
| `make check-eeprom` | External EEPROM backups, failure cases and full restores over private pseudo-terminals |
| `make check-win-eeprom` | Run the EEPROM serial tests with the Windows build under Wine |
| `make survey FIRMWARE_DIR=PATH` | Report chip IDs and selector values found in local firmware tables |
| `make source` | Source archive from the current commit, excluding private bench utilities |

Unicorn is a developer-only dependency of `check-lcd`. The default
discovers its headers and shared library under the local virtual environment.
Override `UNICORN_PREFIX` for a directory containing `include/unicorn` and
`lib/libunicorn.so.2`.

The serial checks run entirely on Linux. They allocate a new PTY for
each command, exercise short UART transfers, confirm that a deliberately
bad page CRC produces no file, take a two-pass backup and write a 19-byte
patch across a sector boundary. They also exercise single-start button
and charger sessions, error cleanup and journal recovery. The Wine variant expects
`wine64` and `DCT3_TEST_WINEPREFIX` set to the absolute path of a prepared
test prefix. It creates a new COM247 link to the PTY and removes it on
exit. An existing mapping causes the test to stop. These tests establish
host and bridge compatibility. They provide no electrical measurements.

In separate [UI reset](#ui-settings-reset-and-storage-readback) replays,
the emulator stayed powered after the service client received `65/00`
and exited. The trace continued to log NOR programming on both buses.

| Firmware | Later program requests on MBUS | Later program requests on FBUS | Final field `0701` |
| --- | ---: | ---: | --- |
| 3410 v5.46 | 53,130 | 53,157 | Matched the reference on both buses |
| 3395 v4.03 A | 9,550 | 9,525 | Matched the reference on both buses |

The counts start at the log position recorded when the client returned.
They depend on the starting image and emulator scheduling. They give no
hardware timing bound. The 3395 started with a different field value.

All four completed images registered on the simulated network after a
cold boot. Each retained the reference value through 123 million
instructions without a restart, even though other settings changed.
A separate 3410 capture interrupted during rotation had no live Store A,
so the comparison correctly reported that it could not read the field.

The recovery variants discard the reply after the first erase and five
page writes have reached simulated NOR. They check that the journal leaves
that request unconfirmed. An unrelated bit flip must block all writer
uploads. Once the bit is restored, the same target and backup must pass
both read-only probes, skip the completed batch and produce a byte-exact
full readback without a second erase of the first sector.

The emulator checks require the sibling development
checkout, native headless binary and private image fixtures. To exercise
a single different backup from this directory, run

```sh
tests/integration/emulator.sh 8210 008988C2 "$PWD/backup.fls" A1 MODEL=8210
```

The 8210 C3 case also changes the first bytes and the last parameter
byte on a private copy, tests the default EEPROM protection and the
explicit override, restores everything and rereads twice.

Keep the logs and inputs private. Successful integration checks remove
their temporary firmware copies. Failed checks retain the session directory
under `build/emu/` to diagnose the first differing byte.

### Where to change the code

- [Catalogue](../firmware/dct3_service/catalogue.h) defines profiles,
  capacity and NOR geometry shared with the ESP32.
- [Image composition](../native/images.cpp) and [NOR planner](../native/nor.cpp)
  build a complete target and ordered block plan.
- [Host session](../native/session.cpp), [restore](../native/restore.cpp)
  and [emulator transport](../native/emulator.cpp) negotiate capabilities,
  capture evidence and verify readback.
- [Desktop controller](../native/desktop.cpp) runs operations off the UI
  thread. [X11](../native/x11.cpp) and [Win32](../native/win32.cpp)
  provide the windows, drawing and input.
- [ESP32 protocol](../firmware/dct3_service/family_protocol.h) validates
  requests. [PUP code](../firmware/dct3_service/pup.cpp) performs the
  timing-critical bus transactions locally.
- The [reader](../firmware/handset/reader.S), [writer](../firmware/handset/writer.c)
  and [display driver](../firmware/handset/lcd.c) execute on the handset
  from SRAM. The host cannot supply arbitrary register addresses through
  the LCD fields.
