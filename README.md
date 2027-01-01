# Nokia DCT3 ESP32 service tool

Back up a Nokia DCT3 handset, inspect its firmware and restore it over USB.
An ESP32 connects the phone’s FBUS and MBUS pins to the Windows or Linux
desktop. The same operations are available from the command line.

**[Download 0.2.7](https://github.com/djr-747/nokia-dct3-esp32-service-tool/releases/tag/v0.2.7)** · [Get started](#get-started) · [First backup](#first-backup) · [Handset library](#board-profiles-and-libraries) · [Wiring](#esp32-wiring) · [What’s new](#changelog)

[![DCT3 Flasher programming an 8210 at 67 percent, with the MCU, PPM and EEPROM map above the sector verification log](docs/images/workstation-write.png)](docs/images/workstation-write.png)

*Writing v5.31 with language pack A. The green messages show which sectors have passed readback. The Windows screenshots use simulated handsets and sample data.*

| [Handset library](#board-profiles-and-libraries) | [Snapshot viewer](#offline-image-checks) |
| --- | --- |
| [![Handset backups and history beside a FIASCO release with five PPM packs](docs/images/library-components.png)](docs/images/library-components.png) | [![A selected MCU header checksum highlights the matching bytes in the snapshot viewer](docs/images/snapshot-viewer.png)](docs/images/snapshot-viewer.png) |
| Keep each phone’s backups together. Pick a firmware release by MCU version and PPM pack. | Select a field to find its bytes, check a stored value or compare two snapshots. |

## Get started

**Nokia 6090 (NME-3)** support is experimental. Use the matching 0.2.7 host and ESP32 images for the [GM8B radio](docs/release-0.2.7.md). The loader has passed simulated tests only. You can still [check or repair an 8 KiB EEPROM file](docs/eeprom.md#nokia-6090) without a phone or ESP32.

1. Download the [Windows x64](https://github.com/djr-747/nokia-dct3-esp32-service-tool/releases/download/v0.2.7/dct3-flasher-win64.zip) or [Linux x86-64](https://github.com/djr-747/nokia-dct3-esp32-service-tool/releases/download/v0.2.7/dct3-flasher-linux-x86_64.tar.gz) package and the matching [ESP32 images](https://github.com/djr-747/nokia-dct3-esp32-service-tool/releases/download/v0.2.7/dct3-esp32.zip). Check the [release hashes](https://github.com/djr-747/nokia-dct3-esp32-service-tool/releases/download/v0.2.7/SHA256SUMS) before extracting.
2. With the phone disconnected, [install the ESP32 bridge](#install-the-esp32-bridge). Start with the read-only `family.bin` for backups. Use `station.bin` when you need to write.
3. Open `dct3-gui.exe` on Windows or `./dct3` on Linux. Select the USB port and click **Check**. Look for **DCT3 reader (read only)** or **DCT3 station**.
4. Check the [wiring](#esp32-wiring), select the physical board under **Phone** and match **Power** to your bench. Make a [verified backup](#first-backup) before changing anything.

> **Risk of device damage and data loss.** Direct 3.3 V wiring has worked across many bench cycles without damaging a phone, but the risk remains. A wrong board profile, an incorrect image or a power interruption can destroy settings and leave the handset unable to start. Use a level-shifted interface, check the pinout and save verified backups before writing. Use this tool at your own risk.

> **IMEI and identity records.** Changing an IMEI may be illegal in many jurisdictions. This program is released to support device repair and restoration, including restoring the correct IMEI and identity records in flash or I²C EEPROM. What you do with this software is between you and God.

We tested the 6090 file tools and simulated station under Wine 11.0 on Ubuntu 26.04.1 LTS. Earlier tests under Wine 10.0 included identifying and programming a physical 6110. Native Windows and its USB serial drivers still need testing.

### Choose the power setup

The ESP32 reports the state of GPIO21. It cannot detect a battery. **Battery + relay** is the handset default. The 6090 defaults to **Radio + button** with the charger relay off.

| Power | Flash, COBBA and external EEPROM | MBUS and FBUS service |
| --- | --- | --- |
| **Battery + relay** · `--power battery-relay` | Leave a charged battery in. The tool requests MBUS shutdown if the phone is running, checks for idle lines and starts the loader. | The charger relay wakes the phone and stays on during service. This is the default setup. |
| **Dual relay** · `--power dual-relay` | GPIO21 switches the battery and charger together. The loader acknowledges completion before both supplies disconnect. | Start connects both supplies. They stay on for the whole session and disconnect at the end. |
| **Relay only** · `--power relay-only` | Remove the battery. The relay powers all supported loader operations, including NOR programming and I²C reads and writes. | The phone can restart repeatedly. Use a battery for a steady session. |
| **Battery + button** · `--power button` | Fit a charged battery and unplug the charger. Start with the phone off. At `WAIT` switch off or reseat the battery. Press power briefly at `ARMED`. | Switch on normally and wait for startup before choosing a service action. The relay stays off. |
| **Radio + button** · `--power button` | 6090 only. Leave the radio off until `ARMED`. The charger relay stays off. | The radio uses its own power supply. Physical service operation remains untested. |

All relay setups use GPIO21 to control the charger's positive lead. The older spelling `--power charger` selects **Relay only**. If a relay-powered identity read fails, the desktop can retry just that read after you switch on manually. [Power and recovery](docs/native.md#power-and-recovery) covers timing, retries and the supported bridge versions.

## First backup

Click **Identify** (**F2**) and check the flash chip and product code. If the phone has been cross-flashed, keep **Phone** set to the board in your hand. Its profile sets the loader, SRAM layout and power controls.

Click **Backup** (**F4**). The tool reads the entire NOR twice and compares the results. A verified backup becomes **Base**. Open **Library** (**Ctrl+L**) and expand the handset’s **Backups and snapshots** to find the verified pair. If the phone has a [separate I²C EEPROM](#external-i²c-eeprom), back up that chip too.

### Backup from the command line

For a 6210 with a charger relay and the battery removed, start with the phone off and choose a new output directory.

```sh
dct3 id --model 6210 --port /dev/ttyUSB0 --power relay-only
dct3 backup --model 6210 --port /dev/ttyUSB0 --power relay-only --compress-read -o dct3-output/6210-original
dct3 audit --base dct3-output/6210-original
```

The last command checks both images and their page records offline. Keep the whole directory.

### Backup without a relay

Fit the battery and leave the charger disconnected. Start with the phone off.

```sh
dct3 backup --model 6210 --port /dev/ttyUSB0 --power button -o dct3-output/6210-button
dct3 audit --base dct3-output/6210-button
```

One press at `ARMED` normally covers both reads. Keep the same phone connected throughout. If a transfer fails, wait for the tool to release the bus. At `WAIT`, switch the phone off or reseat the battery if it stays on. Press power briefly at the next `ARMED`. The tool checks the flash and COBBA IDs again before it resumes. See [recovery](docs/native.md#power-and-recovery) for retry limits and write behaviour.

### Backup with faulty SRAM

If BT2 identifies the chip but reports that handset RAM did not retain the service, some early MAD2 phones can still run a small reader in the processor’s internal RAM. The [recovery commands](docs/resident.md#internal-ram-recovery) use `--internal-ram`. They leave the DSP in reset, so there is no COBBA ID, LCD progress or compression. Keep the handset and its backups together. This mode cannot program NOR or restore a different EEPROM image.

## Board profiles and libraries

Press **Ctrl+L** and choose **Use handset**. You can now browse other phones and firmware without changing the active handset. The library groups each phone’s records by its COBBA ID. Captures without a confirmed ID stay in **Recovery records** until you link them to a phone.

- Expand the handset for **Hardware**, **Identity**, **Backups and snapshots** and **History**. **Handset → Delete identity revision** removes a bad read while keeping the backups.
- Select a model in **Firmware library** to see its memory map, flash chips and known EEPROM records. Open a FIASCO release to see the MCU, PPM pack codes and PMM alongside the filenames.
- Select a value and press **Ctrl+C** to copy it in full. Choose **View snapshot** to inspect a saved image or **Prepare write** to review it.

| Model profile | Write review |
| --- | --- |
| [![8210 profile with a 2 MiB flash map, internal EEPROM, known chips and logical record offsets](docs/images/model-profile.png)](docs/images/model-profile.png) | [![Identity mismatch with options to provision a copy, use the image as-is or cancel](docs/images/identity-review.png)](docs/images/identity-review.png) |
| Check the board’s defaults before choosing firmware. | Compare the image with the saved handset before replacing EEPROM. |

**MCU + PPM** keeps the phone’s settings. If an FLS or assembled FIASCO would replace EEPROM, [identity review](docs/store.md#reviewing-an-identity-before-writing) checks the saved identifiers and FAID against the target firmware. On a mismatch you can provision a copy, keep the image as-is for this review or cancel. Writing still requires confirmation.

Automatic [desktop outputs](docs/native.md#desktop-workspace) are grouped by handset. The [library guide](docs/store.md) covers importing, comparing and exporting records.

## LCD progress

On supported phones the loader shows the current operation and progress on the handset LCD. The lights come on for the first transfer. The display continues with the backlight off. Wait for the final verification result on the computer.

[<img src="docs/images/8210-loader.png" width="270" alt="An emulated 8210 shows WRITE at 53 percent and KEEP POWER ON on the handset LCD">](docs/images/8210-loader.png)

*The 8210 emulator during a write. [Compare the handset and desktop displays](docs/images/desktop-emulator.png) or check [which panels and LEDs we tested on real phones](#physical-handset-tests).*

Clear **LCD + lights** or use `--no-lcd` to leave the display and lights off. Use `--lcd` to require display support.

The 6090 service runs in the radio unit. The separate RTE-2HJ handset controls its own LCD and lights. Follow progress on the computer. The 6090 loader omits the display driver. The CLI rejects `--lcd` for this model.

## Hardware support

During a normal start, BT2 identifies the flash chip and loads the service into handset RAM. The service reads the COBBA ID through HPI before it accepts a command. The host receives both IDs in the same start. The build assembles BT2 and the handset services from source in this repository.

NOR reads, write batches and verification use [LZ4](docs/native.md#compressed-transfers-and-busc) by default when the loader and working SRAM support it. Existing desktop preferences are retained. The **Flash** menu and `--no-compress-read` / `--no-compress-write` control each direction independently.

Choose the board for its wiring, memory window, BusC settings, display, power sequence and EEPROM layout. The station selects the NOR algorithm from the ID returned by BT2. RS01 is the service running on the handset. D3FP is the emulator interface. Boards with the same memory window can use the same part. The selected phone name never substitutes for a chip ID.

The [board profiles](firmware/dct3_service/boards.inc) and [flash parts](firmware/dct3_service/flash_chips.inc) are independent build inputs. The [bench ledger](native/bench.hpp) records completed tests. Run `make ledger` after changing either catalogue or recording a test. `make check-ledger` checks this page against the source.

<!-- BEGIN generated ledger -->
### Flash catalogue

The catalogue recognises 58 manufacturer and device IDs. Each ID contains two big-endian 16-bit words. The last two columns show which writers are compiled for the physical station and the emulator.

| Maker | Part family | 128 KiB | 256 KiB | 512 KiB | 1 MiB | 2 MiB | 4 MiB | RS01 write | D3FP write |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| AMD | 29LV bottom | — | — | — | `0001225B` | — | — | Yes | No |
| AMD | 29LV top | — | — | — | `000122DA` | `000122C4` | — | Yes | No |
| Atmel | 49BV bottom | — | — | — | `001F00A0` | `001F00C0` | `001F00C8` | Yes | No |
| Atmel | 49BV top | — | — | — | `001F00A3` | `001F00C2` | `001F00C9` | Yes | No |
| Fujitsu | 29LV bottom | — | — | — | `0004225B` | — | — | Yes | No |
| Fujitsu | 29LV top | — | — | — | `000422DA` | — | — | Yes | No |
| Intel | 28F008 bottom | `00890095` | `0089007D` | `00890079` | `00890099` | — | — | Yes | No |
| Intel | 28F008 top | `00890094` | `0089007C` | `00890070` `00890078` `00890089` | `00890098` `0089009C` `008900A1` `008900A2` `008900A6` `0089889C` | — | — | Yes | No |
| Intel | Array only | — | — | — | — | — | `80898896` | No | No |
| Intel | B3 bottom | — | — | — | `00898893` | `00898891` `008988F4` | `00898897` | Yes | No |
| Intel | B3 top | — | — | — | `00898892` | `00898890` `008988F3` | `00898896` | Yes | Yes |
| Intel | C3 bottom | — | — | — | `008988C1` | `008988C3` | `008988C5` | Yes | No |
| Intel | C3 top | — | — | — | `008988C0` | `008988C2` | `008988C4` | Yes | Yes |
| Micron | C3 top | — | — | — | — | `002C4492` | — | Yes | Yes |
| ST | 29LV bottom | — | — | — | `0020005B` | — | — | Yes | No |
| ST | 29LV top | — | — | — | `002000D7` | — | — | Yes | No |
| ST | M28W160T bottom | — | — | — | — | `00200091` | — | Yes | No |
| ST | M28W160T top | — | — | — | `00208892` | `002088CE` `00200090` | `002088BA` `002088BC` | Yes | No |
| Sharp | Array only | — | — | — | `00B0004A` `00B00060` `00B00061` | `00B000D0` `00B000E8` `00B000EA` | — | No | No |
| Sharp | LH28F160BG/BGH top | — | — | — | — | `00B00068` | — | Yes | No |
| Sharp | LH28F160BVE top | — | — | — | — | `00B00048` | — | Yes | No |

### Physical handset tests

| Phone | Board or unit | Flash ID | Completed on the bench | Observations |
| --- | --- | --- | --- | --- |
| 3310 | NHM-5 | `00200090` | BT2, HPI, two matching reads and 88 write batches. Compressed 2 MiB readback matched. | LCD and LEDs observed. No post-write boot check. |
| 5110 | NSE-1 | `00898892` | BT2 and HPI on ASIC 23, v5.04. Restored all 23 sectors in 52 batches without retries. The 1 MiB readback matched both backups. All 128 I²C pages went busy on rewrite. All 2 KiB matched after a power cycle. Both record checks passed. | LCD and LEDs observed. I²C rewrite used the original bytes. |
| 5210 | NSM-5 | `008988C4` | BT2, HPI and 169 batches of a provisioned v5.40 image. Booted. Program area matched. | Read after boot. First difference at 0x599BC1 in settings. |
| 6110 | NSE-3 | `00898892` | BT2 and HPI on ASIC 23, v5.48. Restored all 23 sectors in 52 batches without write retries. The 1 MiB readback matched both backups. Repaired one checksum byte in the 8 KiB I²C EEPROM. All bytes matched the repaired file after a power cycle. Both record checks passed. | LEDs observed. Cracked LCD prevented a visual check. No post-write boot check. |
| 6150 | NSM-1 | `00B00048` | ASIC 24, P5.23. Two matching 2 MiB NOR reads in internal RAM mode. All 1,024 I²C pages went busy on rewrite. The 16 KiB readback matched after a power cycle. Both record checks passed. | External SRAM failed readback. No COBBA ID, NOR write or display test. I²C rewrite used the original bytes. |
| 6210 | NPE-3 | `00898896` | BT2 and HPI. All 71 sectors restored in 188 batches without retries. 4 MiB matched both backups. | LCD and LEDs observed. Cold ID returned v5.56. |
| 8210 | #1, NSM-3 | `00B00048` | BT2 and HPI with erased vectors. Restored 94 batches. All 2 MiB matched both backups. | Cold ID recovered v5.21. Booted. |
| 8210 | #2, NSM-3 | `008988C2` | Full restore and matching 2 MiB readback. | LCD and LEDs observed. Booted. |
<!-- END generated ledger -->

On 26 December 2026, the **8210 with Intel 008988C2** ran 8210 v5.31 pack A and then returned to its original 8290 v5.22 pack A image. The bench used GPIO21 to switch the battery and charger together. Both releases passed MBUS and FBUS identity checks with the [corresponding EEPROM settings](docs/native.md#cross-flashing-and-custom-layouts). All 512 pages matched the original backup on restore and again on a cold verification after boot.

In a separate **6110 test under Wine**, the Windows GUI completed a fast write. The loader confirmed all 53 batches by CRC. This run omitted full NOR readback. The subsequent 8 KiB I²C read matched the repaired EEPROM file byte for byte. The 52-batch restore in the table used Linux and included full NOR readback.

The catalogue includes per-part sector maps and source-built writers for the legacy NOR families listed above. Array-only entries supply a name and capacity when the handset returns the ID. Some parts may need a different ID command. Recognition alone provides no evidence of a successful hardware read or write. The station also checks ASIC support, capacity, bank count and board power control. The 7110 needs a confirmed bank map. The physical handset table lists completed bench tests only.

The [6090 radio](docs/flash-catalogue.md#nokia-6090-radio) uses 2061 BT2. Its RS01 service can program one matching 2 MiB chip. The [8 KiB EEPROM](docs/eeprom.md#nokia-6090) has a separate service. Both passed simulated tests. We have yet to test a physical 6090.

> **Nokia 3210** — You can read and back up the NOR flash. Erasing and programming the NOR require an external programming voltage (VPP). We haven’t built the VPP circuit or added support for it to the tool. The charger relay only switches handset power.

On the 6150, the NOR programming supply passes through the [UI board](docs/resident.md#vpp-and-ccont-supply). Identification and backups can work on a bare board.

Run `dct3 chips` to see which writers are built and which handsets have a recorded write for each ID. A new combination can use the matching writer. The tool reports when that combination has no bench result.

Run `dct3 layout --model 6210 --chip 00898896` or `dct3 layout --base BACKUP_DIR` to compare CPU addresses, file offsets and chip offsets. Add `--detail` to list each sector.

See the [4 MiB sector maps](docs/flash-catalogue.md#four-mib-address-maps) for the 3330, 3350, 3410, 5210, 6210 and 6250. The [firmware survey](docs/flash-catalogue.md#evidence-from-firmware) lists IDs found in stock driver tables. The physical tests above apply to those individual handsets. An emulator run or a compiled writer is a separate result.

## Offline provisioning

On models that store settings in NOR, `provision` can prepare a complete image on disk. Use a verified backup and the receiving handset's original IMEI and COBBA ID. For an 8210, set `IMEI` and `COBBA` to the values recorded for that phone and run

```sh
dct3 provision --model 8210 --base dct3-output/8210-original \
  --imei "$IMEI" --cobba "$COBBA" -o dct3-output/8210-prepared.fls
dct3 inspect dct3-output/8210-prepared.fls
```

The command works offline and leaves the input unchanged. In the desktop **Provision image** dialog, **Read identity** uses MBUS or FBUS (enable **Use FBUS** for FBUS) on the selected port and power mode to fill IMEI, COBBA, security code and device serial from a powered phone before building the image. **Read COBBA** remains available for the cold-start HPI path. Review the new file before writing. The [provisioning guide](docs/native.md) also covers separate MCU, PPM and EEPROM inputs and reading COBBA during bootstrap. For phones with a separate serial EEPROM, use `dct3 eeprom provision` or the External EEPROM menu entry described below.

## Cross-flashing and custom firmware

Keep **Phone** set to the receiving board. **Flash → Flash layout** sets the fitted NOR capacity, A21 mapping on 4 MiB boards, and optional MCU start, PPM start and last program byte. Select **Custom** for a flat image or a separate MCU and PPM. The tool checks the chip, capacity and addressed ranges. A different firmware product is a warning. There is no list of allowed model pairs.

Use **Plan** and **Simulate** to check the exact bytes before writing. Keep a verified backup from the receiving handset. See [custom layouts](docs/native.md#cross-flashing-and-custom-layouts) for relocated code, nonstandard chips and CLI examples.

[![Custom 4 MiB layout with separate MCU start, PPM start and last program byte on an 8210](docs/images/flash-layout.png)](docs/images/flash-layout.png)

*Example for a modified 8210 with 4 MiB fitted. Use the actual chip and image boundaries for your phone.*

## Offline image checks

`dct3 image check --model M FILE` inspects the in-flash MCU, PPM,
PMM and EEPROM block checksums and identity fields. `dct3 image fix --model
M FILE -o FIXED` repairs them in a copy with exact entry-sized writes.
`--fix-checksums`, `--fix-imei`, `--fix-seccode` and
`--clear-seccode-counter` narrow the repair. NokiX-killed FAID/MCU checks
are recognised rather than treated as accidental damage; `kill_faid_check`
still has its MCU header/footer checksum repaired while `kill_mcu_check`
keeps its header bypass.
The normal offline and write commands also check the composed target:
without `--fix-checksums`, a mismatch stops with an error unless
`--allow-checksum-mismatch` is supplied, and the desktop asks whether to fix
the checksums or write anyway. See [native usage](docs/native.md#in-flash-image-checks).
Older `.KNK` files carry a 16-byte little-endian `KNOK` header instead of
raw flash bytes. Use `dct3 knk info FILE`, `dct3 knk import FILE -o FLAT`
or `dct3 knk export --start HEX [--full] FLAT -o FILE` to inspect, strip or
wrap the container.

`dct3 image view --model M FILE [--cobba HEX] [--msid HEX]` decodes
MCU/PPM/PMM/EEPROM blocks, identity fields, checksums, provenance origins and
NokiX markers. `dct3 image diff --model M A B` reports semantic change groups,
byte ranges and the identity delta (IMEI, original IMEI, COBBA, MSID, Flash
CRC, security code, SIMlock); add `--recipe ID --store DIR` for recipe notes
and `--cobba HEX`/`--msid HEX` to decode encoded identity fields. `dct3 image
edit --model M FILE -o NEW` stages identity, security-code, original-IMEI
mirror, flash-seed, SIMlock slot (`--simlock-slot INDEX:48HEX`) and
security-counter edits into a new copy, never the source blob. Checksum repair
warnings call out when stale source data would otherwise be re-signed. The
desktop profile tree exposes **View snapshot...**, **Edit copy...**,
**Diff with...**, **Compose snapshot...** and **Use for write...**; the editor
shows a preview diff and **Save as snapshot** stores the new derived image
with a linked edit history event. Identity revisions can be compared
field-by-field with `dct3 board identity-diff COBBA BEFORE_REV AFTER_REV
[--store DIR]` or **Diff identity...** in the profile tree. Edited snapshots
can feed board composition (`board compose --source-snapshot ID`) and normal
write review. **Import bundle** also walks a folder tree of `.fls`/`.bin`/
`.fiasco`/KNK/Wintesla files, profile bundles, EEPROM pairs and NVRAM blobs,
classifies each component and puts detected firmware/EEPROM recipes into the
library.

## External I²C EEPROM

These boards hold settings in a separate chip. A NOR dump leaves that memory out. Select the receiving board so the tool uses the right capacity, addressing and checksum layout.

<!-- BEGIN serial capacities -->
| EEPROM size | Handsets |
| --- | --- |
| 2 KiB | 5110, 5130 |
| 4 KiB | 5110i, 5190 |
| 8 KiB | 6090, 6110, 6130, 6190 |
| 16 KiB | 3210, 6150 |
| 32 KiB | 8810 |
<!-- END serial capacities -->

For the **[Nokia 6090](docs/eeprom.md#nokia-6090)** select **6090 → EEPROM**. Use **Check file checksums** or **Repair a copy** for a saved 8,192-byte D601 file. The station can also back up and restore D601 separately from the 2 MiB NOR. The 6110 uses a different record layout at the same size.

For phones with a supported loader, choose **Phone → External EEPROM**. The menu shows the chip size. Use **Back up** to save two reads. Select the backup folder or its `pair.txt` when restoring so the tool checks the handset identity. **Repair a copy** and **Provision identity offline...** work offline. Provisioning writes the handset IMEI, COBBA, security code and model-specific identity records into a new EEPROM file; see [external EEPROM](docs/eeprom.md#provision-identity-offline) for the record map and CLI example.

To back up a 6110 and check its records offline, run

```sh
dct3 eeprom backup --model 6110 --port /dev/ttyUSB0 --power relay-only -o dct3-output/6110-original
dct3 eeprom check --model 6110 dct3-output/6110-original
```

Backup compares two complete reads. Repair updates known checksum fields in a separate file. Restore saves the current chip first, skips matching pages and verifies every byte. For a repair, pass the original backup directory to `eeprom restore --base` to check the phone and its starting contents. See [EEPROM sizes, record checks and recovery](docs/eeprom.md) for supported boards and test coverage.

## Waking a charging phone

[![Phone menu with Wake from charging (FBUS) highlighted](docs/images/wake-detail.png)](docs/images/wake.png)

Choose **Phone → Wake from charging (FBUS)** with a charged battery and the charger relay connected. Start with the phone off. The tool waits for the startup beacon, checks for charging mode and sends the mapped Power key once. With **Dual relay**, leave the window open to keep the handset powered. **Stop** disconnects both supplies.

```sh
dct3 service --port /dev/ttyUSB0 --wake --power battery-relay
```

The sequence worked on an 8210 running 8290 v5.22. It uses the handset's existing FBUS keypad service. [Wake and reset details](docs/native.md#waking-a-charging-phone) cover the startup checks and power controls.

## After a UI settings reset

[![The phone has reported a reset and the station is holding power](docs/images/release-detail.png)](docs/images/release.png)

An identity write can also reset UI settings. Clear **Reset settings after writing** or pass `--no-reset` to skip it. **Verify only** always skips it.

**Reset reported** means the phone answered. Flash programming can continue afterwards. Keep power connected. All relay modes hold the connection after the report. Wait for saving to finish before choosing **Release power** or **Release charger**, or pressing **Ctrl+C** in the CLI. A timeout or disconnect leaves the result **unconfirmed**. Check the phone and relay before taking a backup.

On supported layouts, compare a fresh backup against a known-good image with **Compare snapshots** or `image diff`. The result shows whether the stored value of field `0701` matches. [How the storage check works](docs/native.md#ui-settings-reset-and-storage-readback).

## Serial passthrough

Select the ESP32 port and choose **Phone → Serial passthrough** (**F8**).
Select **FBUS**, **MBUS** or **5510 music DSP**, then **Start**. Open the
client port in the service program. Close that program's connection and
press **Stop** to return the ESP32 to the flasher. Normal FBUS and MBUS
follow the selected power setup. The CLI `bridge` command defaults to a
separately powered phone. Add `--power battery-relay` for a charger start.

- On Linux, use the displayed pseudo-terminal, a link to it, or an existing
  serial pair. Some clients only list conventional serial ports.
- On Windows, use an existing virtual COM pair. If the bridge opens COM8,
  select its partner, for example COM9, in the service program.
- **5510 music DSP** needs the updated ESP32 firmware and a cable that
  supports [reversed UART directions](PINS.md#nokia-5510-music-dsp). It
  swaps TX and RX for the external service tool. Standard FBUS keeps its usual pinout.
  Both modes use the APB clock at 115200 baud with the [retrohack.eu](https://retrohack.eu/gsm/nokia-5510-dsp-repair-tool/) timing fix.

[![Serial passthrough with 5510 Music DSP selected, TX on GPIO19, RX on GPIO18 and COM8 as the bridge port](docs/images/passthrough-5510.png)](docs/images/passthrough-5510.png)

*With 5510 Music DSP selected, the ESP32 swaps TX and RX and leaves the relay off. Power the DSP separately.*

### Legacy service tools under Wine

With the handset powered up, the Linux host can present the ESP32 as a serial port. Choose an unused COM number in an existing Wine prefix. For example, with `WINEPREFIX` set to that prefix, run

```sh
dct3 bridge --port /dev/ttyUSB0 --bus mbus --link "$WINEPREFIX/dosdevices/com3"
```

Select COM3 in the Windows tool. Close the tool and press Ctrl+C in the bridge terminal before starting the flasher. See [Wine setup, FBUS, MBUS echo and troubleshooting](docs/wine.md).

## Install the ESP32 bridge

Use a classic ESP32 Dev Module with 4 MiB flash for the supplied images. Disconnect the phone and charger before programming the ESP32. The merged image replaces the entire contents of the ESP32 flash, including saved data.

Extract `dct3-esp32.zip` and follow [ESP32.txt](docs/ESP32.txt). Choose `family.bin` for read-only flash and EEPROM access or `station.bin` for programming as well. With [esptool 5](https://docs.espressif.com/projects/esptool/en/latest/esp32/esptool/basic-commands.html) on Linux, install the reader and check it with the host tool from the same release.

```sh
sha256sum -c SHA256SUMS
esptool --chip esp32 --port /dev/ttyUSB0 write-flash 0x0 family.bin
dct3 status --port /dev/ttyUSB0
```

In the desktop, select the USB port and click **Check**. Confirm the bridge role and RS01 before connecting the handset. To install the station instead, use `station.bin` in the command above.

## Build and check

If the ESP32 is already programmed, `make cli` builds the Linux USB and offline tool in `dist/cli/dct3`. It needs GNU Make and a C++20 toolchain with static libraries. `make windows-cli` uses MinGW-w64.

For a desktop build, install the Arm GNU Toolchain with binutils and either the X11 development libraries on Linux or MinGW-w64 for Windows. Bridge builds use Arduino CLI and [Espressif’s Arduino core](https://docs.espressif.com/projects/arduino-esp32/en/latest/installing.html). The release build uses version 3.3.8 of the core.

```sh
make check
make desktop
make station
```

The build leaves the USB port alone. To install the station you just built, disconnect the phone and charger and run

```sh
arduino-cli upload --port /dev/ttyUSB0 --fqbn esp32:esp32:esp32 --input-dir build/station firmware/dct3_service
./dist/linux/dct3 status --port /dev/ttyUSB0
```

For a read-only bridge, run `make family` and use `--input-dir build/family` in the upload command.

`make check` runs native tests and checks the generated tables in this README. `make check-desktop` checks text selection, the LCD defaults, external EEPROM menu, offline repair and restore confirmation. `make reader` builds the older DR32 reader. `make check-lcd check-bridges check-eeprom check-maps` exercises the ARM payloads, checks the ESP32 builds and runs EEPROM and NOR sessions over private pseudo-terminals. The [native guide](docs/native.md) lists the toolchain and optional emulator tests.

The native packer builds the built-in BT2 images from
[`firmware/handset/bt2.S`](firmware/handset/bt2.S). It pads each big-endian
ARM image to 956 bytes and adds a big-endian word-sum trailer.
The handset profile supplies the initial BusC byte (`0x61` or `0x65`) and
the full BusC word. The header shown by `id` is the actual flash content,
including `FFFF` when erased. BT2 follows the [MCU version pointer](docs/protocol.md#mcu-version-string)
at `0x20003C` and reads up to 64 bytes including the terminator. If the
field is missing or malformed, chip and COBBA identification can still run.
Physical hardware commands also accept `--bt2 FILE` to load a caller-supplied
956-byte loader into station RAM for that run. The file is not copied into the
repository or bundled in releases.

```sh
dct3 id --model 8210 --port /dev/ttyUSB0 --bt2 ./BT2.bin
```

To connect the desktop to a local development emulator, run the following commands.

```sh
make desktop
tools/start-emulator /path/to/full-flash-image.fls
```

Use `dist/linux/dct3 --help` for the CLI. The emulator runs separately. The flasher keeps loopback and USB sessions separate.

## ESP32 wiring

The diagram shows the bench cable on the left and a proposed level-shifted interface on the right. Flash mode uses open-drain GPIO18 with an internal 3.3 V pull-up during transfers. In FBUS service mode the UART actively drives GPIO18 high and low. The direct setup worked on the bench. Its signal level exceeds the 8210 service connector's published 2.85 V maximum. The phone's FBUS_TX high level is specified from 2.0 V, while a classic 3.3 V ESP32 guarantees a logic high only from 2.475 V. A working sample does not establish margin across phones, cables or temperature.

![Direct bench wiring and proposed level-shifted wiring](docs/images/service-wiring.svg)

The proposed cable has not been built or tested. For an open-drain flash-mode experiment on GPIO18, 2.7 kΩ from 3.3 V to the WHITE/FBUS_RX node and 10 kΩ from that node to ground gives about 2.60 V. The ESP32's nominal 45 kΩ internal pull-up raises this to about 2.63 V. These values apply only while GPIO18 is released. The pull-up network cannot limit the push-pull high level in FBUS mode. Use level translation for FBUS. The divider has not been tested with this timing, cable capacitance or phone input. It can also feed an unpowered phone, so it is not a complete permanent solution and must be switched off when the phone is off.

For a permanent cable, use level translation with a handset-side logic rail limited to the measured phone domain, 3.3 V on the ESP32 side, and power-off isolation. Use an open-drain-compatible path for MBUS and ESP-to-phone FBUS_RX. Use a buffer for phone-to-ESP FBUS_TX whose specified input-high threshold is no higher than 2.0 V. Keep the charger relay on the charger lead only. Never connect charger voltage to a service pin. Measure voltage and rise time at the phone connector before treating a new interface as qualified.

The Nokia NSM-3 service connector table is in the [8210 system module](https://electronicsandbooks.com/edt/manual/Hardware/N/Nokia/Phone/8210/03SYS%20%5B54%5D.pdf#page=10). The ESP32 input thresholds and typical internal pull-up value are in the [Espressif ESP32 datasheet](https://documentation.espressif.com/ESP32_datasheet_en.pdf#page=52).

## Write safeguards

Inspect the plan and keep the phone and cable powered until the operation finishes. The default path checks the live source and verifies the result. Fast write skips the pre-read. Add `--verify` for a complete readback in fast mode.

If a data bit rises late during a Fast write, the GUI and CLI can [retry the sector at a slower rate](docs/native.md#fast-write-path). Keep the same phone connected. Losing power during an erase or write can still leave it unable to boot.

On a physical phone the host writes program sectors from high to low, then settings, then the reset vectors at `0x200000`. Parked emulator writes run from low to high CPU addresses. Pages within each sector go from low to high. This [write order](docs/native.md#sector-order) keeps the old 8210 settings journal until its replacement is in place. The board's A21 wiring determines where erase boundaries fall. It does not change the byte order in the dump.

- A normal physical write requires a verified source pair and a live comparison before programming.
- The plan identifies changed bytes, erase blocks and target SHA-256. The writer binds requests to that plan.
- EEPROM changes require explicit approval because they can change identity and calibration data.
- The station firmware accepts only supported flash IDs and geometry. The reader build does not contain the normal write algorithms.
- Stop requests take effect after the active erase block has been rebuilt and checked. Do not unplug during an erase or write.
- After restoring a backup, `dct3 audit --base BACKUP_DIR READBACK.fls` checks all three images and their page records offline.
- Keep two matching reads, their acquisition logs and all handset images private. They may contain IMEI, contacts, messages, calibration and SIM-lock data.

See [native usage and recovery](docs/native.md), [the measured protocol](docs/protocol.md), [resident operation](docs/resident.md), and [the pin map](PINS.md) for details.

## Contributing

Contributions are welcome, especially **bench results for new handset and flash ID combinations**. A read-only report is useful. There is no need to write a phone to submit a result.

Open an issue or send a pull request with the following details.

- Handset model, product code, firmware version, ASIC and eight-digit flash ID from `dct3 id`.
- Tool revision, ESP32 firmware build, power mode and cable type.
- What you tried and what you saw. For example, did the two reads match, did the LCD and LEDs work, and did the phone boot after a restore? For a failure, include the step, address and exact error.
- For I²C tests, include the EEPROM size and the results of any checksum or readback checks.

Remove IMEI, COBBA ID, serial numbers and personal data. Keep dumps, raw logs and backups private. To add a verified result, update [the bench ledger](native/bench.hpp), run `make ledger` and include the README change in the same pull request.

## Changelog

### [0.2.7](https://github.com/djr-747/nokia-dct3-esp32-service-tool/releases/tag/v0.2.7) — 1 January 2027

- **Nokia 6090 (NME-3)** now uses the 2061 BT2 loader, a headless RS01 service and a separate [8 KiB D601 EEPROM service](docs/eeprom.md#nokia-6090). Progress stays on the computer. Manual start leaves the charger relay off.
- **6090 NOR writes** require a single matching 2 MiB device with a compiled writer. The [Sharp BG/BGH top-boot part](docs/flash-catalogue.md#nokia-6090-radio) uses ID `00B00068`. The 5110, 6090, 6110 and 6150 switch VPP through MCUGenOut1 and require RS01 for programming.
- **Test coverage** includes simulated ARM buses and a complete 6090 restore and readback through a simulated station. A physical GM8B radio has yet to be tested. See the [6090 station guide and test results](docs/release-0.2.7.md).

### [0.2.6](https://github.com/djr-747/nokia-dct3-esp32-service-tool/releases/tag/v0.2.6) — 1 January 2027

- **[Nokia 6090 EEPROM files](docs/eeprom.md#nokia-6090)** can be checked, compared and repaired on Linux and Windows. Repairs preserve the original and write a new file.
- **6090 desktop controls** give direct access to the file tools and disable unavailable station commands. The CLI also supports preparing a virtual NME-3 5.13 A radio for the [DCT3 emulator](https://github.com/djr-747/nokia-dct3-emulator/blob/16fdb80f4337c874c6e5e6b5d4e2bb09384f1275/docs/6090.md#start-the-radio).

See the [6090 walkthrough and test results](docs/release-0.2.6.md). This release does not add a physical 6090 loader.

### [0.2.5](https://github.com/djr-747/nokia-dct3-esp32-service-tool/releases/tag/v0.2.5) — 27 December 2026

- **Wake from charging.** Choose [Phone → Wake from charging (FBUS)](#waking-a-charging-phone) to start a charging phone without pressing the power button or patching its firmware.
- **Keep power on after a reset.** MBUS and FBUS now wait for the handset’s [UI settings reset reply](#after-a-ui-settings-reset). Flash writes can continue afterwards. Relay modes wait for you to release power. A timeout or disconnect leaves the result **Unconfirmed**.
- **Check what was saved.** Compare field `0701` against a known-good backup with **Compare snapshots** or `image diff`. The Library keeps interrupted captures for recovery and skips them when choosing a Base automatically.
- **Update the ESP32 firmware.** [retrohack.eu](https://retrohack.eu/gsm/nokia-5510-dsp-repair-tool/) contributed the 5510 music DSP timing fix. Both FBUS pin layouts now use the APB clock at 115200 baud. The station also releases the UART when the charger cutoff fires after a lost host connection.

See the [upgrade notes, verification results and remaining bench checks](docs/release-0.2.5.md).

### [0.2.4](https://github.com/djr-747/nokia-dct3-esp32-service-tool/releases/tag/v0.2.4) — 26 December 2026

- Select a handset in the [library](docs/store.md) with **Ctrl+L**. Its identity revisions, backups, snapshots and write history stay together. Compare revisions, delete a bad read or edit a copy of a snapshot alongside its decoded fields and hex data.
- Choose FIASCO components by role, version and PPM pack code. If an FLS or assembled package would replace EEPROM, [identity review](docs/store.md#reviewing-an-identity-before-writing) checks the saved identifiers and whether FAID matches the handset and firmware. On a mismatch, prepare a corrected copy or keep the image as-is for this review. Writing still needs final confirmation.
- [Cross-flashing](docs/native.md#cross-flashing-and-custom-layouts) uses the receiving board, fitted NOR capacity and selected MCU/PPM addresses. A product change warns about EEPROM compatibility. Normal program writes preserve live settings. EEPROM-only writes preserve the running program.
- **F8** opens [serial passthrough](docs/wine.md#desktop-controls) with Start and Stop controls for FBUS, MBUS and the 5510 music DSP. The DSP option swaps TX and RX on the ESP32 for an external service tool.
- Parked emulator writes now follow ascending CPU addresses. Physical recovery still writes the vector sector last.
- **Check power when upgrading.** The new default for flash and service is **Battery + relay**. Battery-out setups use **Relay only** or the existing `--power charger` spelling. **Dual relay** switches both supplies together. NOR reads, writes and verification now request LZ4 by default on supported hardware.

A physical 8210 ran v5.31 and returned to its original 8290 v5.22 image. A cold read matched all 2 MiB. See the [upgrade notes, test results and remaining physical checks](docs/release-0.2.4.md).

### [0.2.3](https://github.com/djr-747/nokia-dct3-esp32-service-tool/releases/tag/v0.2.3) — 23 December 2026

- MBUS service now sends `64/01` before `64/02` and accepts the security-record selector from either reply; selector `0x75` remains supported. `service --read` reports product code, order and serial numbers, basic product code, manufacture and purchase dates, ASIC, COBBA and DSP versions, language pack, security code and SIMlock state.
- Service writes after `64/01` use the ten-slot `BA` form for every advertised selector except `0x75`; selector `0x75` keeps its single `BA`/`FF` frame. All ROM6 paths carry the canonical SIMlock-2 record so 3310-class firmware registers. Selector `0x4F` falls back to the direct `67` IMEI command if `B6` is rejected or does not commit.
- Offline provisioning now matches the online MBUS write for the encrypted security-state field `0x0701` (ciphertext and identity checksum follow the IMEI and security code), writes the original-IMEI mirror at the model-specific `0x13C`/`0x15C` slot across the ROM6 families, refreshes checksum fields including `0x1E0` on 3390/3395/8290, and synchronizes Store-A journal checksum and FAID records. The catalogue now includes 3390 (NPB-1) and 3395 (NPB-1BB), covering all `./run` in-flash ROM6 profiles.
- Added offline external-EEPROM identity provisioning (`eeprom provision` in the CLI and **Provision identity offline...** in the External EEPROM menu). It writes per-model IMEI, FAID, canonical SIMlock, original-IMEI, security-state and FAID-derived records plus all known checksums from a binary image or paired backup without touching the input.
- Added offline in-flash image analysis and repair (`image check` / `image fix`) for recognisable MCU, PPM, PMM and EEPROM blocks, with targeted entry-sized checksum writes, security-IMEI mirror repair, PMM security-code sync and security-counter clear. NokiX `kill_faid_check` and `kill_mcu_check` patches are detected and preserved; `kill_faid_check` MCU code changes still have their header/footer checksum repaired while the `DEADFA1D` sentinel and erased PPM-end seed stay intact. Offline `provision` detects `kill_faid_check` and derives FAID/MSID from its `DEADFA1D` flash seed; external EEPROM `eeprom provision` accepts `--flash-crc deadfa1d` (or the handset `--msid`) for the same images.
- Standard `plan`, `simulate`, `write`, `emu-flash` and `verify --base` accept `--fix-checksums` to repair target checksums and `--allow-checksum-mismatch` to confirm continuing. The GUI prompts with **Fix checksums & review**, **Write anyway** or **Cancel** on a mismatch.
- Added source-built NOR writers and exact sector maps for AMD/Fujitsu 29LV, Atmel 49BV, ST M28W/M29W and older Intel 28F boot-block and uniform parts, including catalogue aliases and sub-1 MiB IDs. The station packs standalone and LCD writer images in a dictionary. Unicorn tests cover erase, program, mismatched-ID and wrong-sector-length rejection; no new physical handset writes are claimed.
- Added optional KNK container support: `knk info` validates the legacy 16-byte little-endian KNOK header and checksum, `knk import` produces a flat image and `knk export --start HEX [--full]` wraps one. Full exports require start `200000`.
- The desktop **Provision image** and **Provision external EEPROM** dialogs can read the handset identity over MBUS or FBUS and prepopulate their identity fields; the EEPROM dialog also has **Read COBBA** for the cold-start HPI path.
- The desktop file chooser has a **New folder** button that creates and enters a named folder from the Name field.

### [0.2.2](https://github.com/djr-747/nokia-dct3-esp32-service-tool/releases/tag/v0.2.2) — 22 December 2026

- Added EEPROM-only in-flash scope in the CLI (`--scope eeprom`) and desktop. It accepts a full image or the split settings partition and requires `--overwrite-eeprom` before writing.
- Added 8250 v6.04 service selector `0x75` support for IMEI, SIMlock and original-IMEI writes and verification over MBUS and FBUS.
- Added optional `65/08` settings reset with `--no-reset` in the CLI and a Reset settings checkbox in the desktop service dialog.
- Added explicit handset power-down after successful flash writes using the resident `POWE` command and CCONT. The desktop Phone menu and `dct3 service --power-off` can send the MBUS `CE/1D` power-down command, and charger-mode flash starts recover automatically when the phone is still powered.
- Preserved IMEI, COBBA, MSID and Flash CRC fields after desktop service reads and added Flash CRC to service output.
- Added `DCT3_BRIDGE_TRACE` logging for the Linux bridge.

### [0.2.1](https://github.com/djr-747/nokia-dct3-esp32-service-tool/releases/tag/v0.2.1) — 21 December 2026

- Fixed 4 MiB reads and writes with LCD progress on the D3FP emulator. Initialising the display could make the 3330 and 5510 read the lower 2 MiB twice and stop writes at `0x200000` with status `0x003`. **Repeat affected 0.2 emulator reads from the original image**, even if all page CRCs passed. [Test results and upgrade notes](docs/release-0.2.1.md).
- The GUI and CLI now [slow down Fast writes](docs/native.md#fast-write-path) if the ESP32 samples a zero while sending a one. Sector retries step from `8/1/2` to `13/6/3` to `16/8/6` µs. The host logs each change and keeps the slower timing for the rest of the write. This works with the 0.2 station. An explicit `--pup-timing` keeps the selected rate.
- The updated `station.bin` gives a late data bit another 8 µs to rise. If it rises, the ESP32 checks it again 2 µs later before clocking it into the handset. If it stays low, the transfer stops at that bit.

On an [8210 with Sharp `00B00048`](docs/resident.md#resident-payload-timing), all 39 batches passed the loader CRC checks with `--pup-timing 16,8,6` on 0.2. We skipped full readback. We tested automatic retries and the new station timing in simulation.

### [0.2](https://github.com/djr-747/nokia-dct3-esp32-service-tool/releases/tag/v0.2) — 20 December 2026

- First public release of the Linux and Windows GUI and CLI, with separate read-only and programming images for the ESP32.
- Added source-built BT2 and handset services for flash and COBBA identification, NOR backup and restore, and LCD progress.
- Added offline provisioning and external I²C EEPROM backup, restore and checksum repair.
- The Linux host can pass FBUS and MBUS traffic to [legacy tools under Wine](#legacy-service-tools-under-wine).

See the [0.2 release notes](docs/release-0.2.md) and [handset test results](#physical-handset-tests). Windows testing was limited to Wine on Ubuntu.

## Source and releases

Keep phone images, device identifiers, EEPROM backups and acquisition logs outside Git. The build writes generated files to `build/` and local packages to `dist/`. Run `make source` to archive the committed source at HEAD. From a clean checkout, `make release` builds and checks the source archive, both desktop packages, the ESP32 images and `dist/SHA256SUMS`. Use `make check-release` to verify the existing packages against that checkout. See the [release notes](docs/release-0.2.6.md) and [build guide](docs/native.md#release-files).

## Credits

**Dario Budimir** supplied the flash clips and JAF replicas used for bench testing.

**[retrohack.eu](https://retrohack.eu/)** identified a byte reception error while servicing the Nokia 5510 music DSP and contributed the ESP32 FBUS clock fix.

The following service tools helped establish how DCT3 phones behave on the cable.

- **Rolis** provided a reference for selecting a flash algorithm from the reported device ID and for the older MBUS service exchange.
- **EepromTool** provided a reference for the 8210 service sequence, record writes and readback after a restart.
- **kNok** provided a reference for the bootstrap acknowledgement, clock timing and variable-length ID reply.

The project also draws on the DCT3 community's technical work.

- **[Project Blacksphere](https://laforge.gnumonks.org/blog/20091203-rediscovering_blacksphere_mados_dct3/)** documented early DCT3 hardware, debug interfaces and communication between the ARM and DSP.
- **g3gg0** (Georg Hofstetter) and the **MADos** contributors documented handset hardware through their alternative firmware.
- **AlexD** contributed to the understanding of the 5110 DSP and the ROM4 generation.
- **[NokiX](https://sourceforge.net/projects/nokix/)**, started by Vitaly Nevzorov and continued by **[Yak]** and its script authors, helped document how DCT3 firmware varies across products and software releases.
- **gnokii** and **Gammu** contributors documented MBUS and FBUS. **nokia-dct3-emu** provides the virtual handset used for regression tests.

The flasher implements its own bootstrap, bus transactions and flash algorithms. The release contains no Nokia firmware or third-party loader code.

## Licence

The original source in this project is licensed under the [GNU General Public License, version 2 or any later version](LICENSE) (`GPL-2.0-or-later`). It comes without warranty. The licence does not cover handset firmware or other files you supply.

Nokia and the handset names identify compatible equipment. This is an independent project.
