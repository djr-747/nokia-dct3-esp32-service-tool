# Nokia DCT3 ESP32 service tool 0.2.4

26 December 2026 · Changes since [0.2.3](release-0.2.3.md)

Download the [Windows desktop and CLI](https://github.com/djr-747/nokia-dct3-esp32-service-tool/releases/download/v0.2.4/dct3-flasher-win64.zip),
[Linux desktop and CLI](https://github.com/djr-747/nokia-dct3-esp32-service-tool/releases/download/v0.2.4/dct3-flasher-linux-x86_64.tar.gz),
[ESP32 images](https://github.com/djr-747/nokia-dct3-esp32-service-tool/releases/download/v0.2.4/dct3-esp32.zip)
or [source](https://github.com/djr-747/nokia-dct3-esp32-service-tool/releases/download/v0.2.4/dct3-source.tar.gz).
Check the archive against [SHA256SUMS](https://github.com/djr-747/nokia-dct3-esp32-service-tool/releases/download/v0.2.4/SHA256SUMS)
and read `START-HERE.txt` in the desktop package.

## Before upgrading

- **Power.** Flash and service now default to **Battery + relay** with a
  fitted battery and a switched charger. With the battery removed, use
  `--power relay-only`. Existing `--power charger` commands keep that
  meaning. Choose `--power dual-relay` only when GPIO21 switches both
  supplies together. With a battery and no relay, use `--power button`.
  After a failed service read, the [battery retry](native.md#power-and-recovery)
  repeats only that read.
- **ESP32 firmware.** Use the matching station build for modified NOR maps.
  The reader remains read-only. The [5510 music DSP mode](wine.md#nokia-5510-music-dsp)
  requires updated firmware that confirms the TX/RX swap.
- **Transfer defaults.** The CLI and new desktop workspaces request LZ4 for
  NOR transfers in both directions, including verification. Unsupported
  profiles and failed SRAM probes use raw transfers. Saved desktop choices
  are retained. Use `--no-compress-read` or `--no-compress-write` for raw
  transfers. Fast writes still need `--verify` for wire readback.

## Handset library and desktop

Select the physical handset once. The [library](store.md) groups its
backups, identity revisions and history under its COBBA ID. Identify a
phone without a backup or import existing files. Captures without a
confirmed owner stay in **Recovery** until bound. A verified NOR backup
or full write readback can become the next **Base**.

- Import component folders in the background, transfer a profile in a
  `.dct3profile` bundle or export a redacted diagnostic summary. Keep full
  bundles private. The default store is `dct3-store` in the working directory.
  Use `--store DIR` to select another location.
- Inspect model layouts, flash chips and known EEPROM fields. Compare
  snapshots or identity revisions. Edit a copy alongside decoded fields
  and their bytes. The CLI adds `view`, `diff` and `edit` to both `image`
  and `eeprom`. Delete a bad identity revision without losing backups.
  An invalid IMEI from a service read no longer creates a revision.
- The library keeps primary actions visible and groups the rest in menus.
  Drop-down lists open beside their controls, submenus stay aligned and
  long values can be copied in full. [Desktop outputs](native.md#desktop-workspace)
  use dated, per-handset folders under `dct3-output` by default.
- Press **F8** to open the Start and Stop controls for FBUS, MBUS or 5510
  DSP passthrough. Linux can create a virtual serial port. Windows needs
  an existing virtual COM pair. The CLI bridge still defaults to manual
  power. Use `--bus 5510-dsp` for the swapped pins and run the DSP
  service utility separately.

## Preparing and verifying a write

Pick FIASCO components by MCU version, PPM pack and optional settings.
The library identifies MCU, PPM and PMM components alongside their filenames.
With a saved handset selected, [identity review](store.md#reviewing-an-identity-before-writing)
checks the assembled EEPROM against the recorded IMEI, original IMEI and
serial where available. It also checks FAID against the handset and
selected firmware. The prompt is skipped when the identity matches or
the write leaves EEPROM untouched.

On a mismatch, provision a copy, update FAID alone when appropriate, or
choose **Use image as-is** for this review. A verified handset backup
can supply missing settings. Use `--store DIR --cobba HEX` to check
against a saved handset in the CLI. The override `--allow-identity-change`
applies to one command. A NOR write that replaces EEPROM still needs
`--overwrite-eeprom` and the exact target digest for `--confirm`.

[Flash layout](native.md#cross-flashing-and-custom-layouts) supports fitted
NOR capacity, A21 wiring and custom MCU and PPM bounds. Full images must
match the installed capacity. A product change warns about settings
compatibility.

Normal writes compare live flash first. **MCU + PPM** preserves current
settings by default. **EEPROM only** keeps the current program. Recovery
mode skips the verified backup requirement and requires full readback.
After verification, a separate MBUS or FBUS check can confirm the phone
started with the expected identity.

## Verification

On a physical 8210 with both supplies switched together, v5.31 initially
rejected the retained 8290 settings despite a refreshed FAID and a
successful flash comparison. Restoring that handset’s v5.31 settings
fixed the identity. MBUS and FBUS confirmed the expected identity on
v5.31 and again after restoring 8290 v5.22 pack A. A separate cold read
matched all 2,097,152 original bytes. The bench used the previously
installed ESP32 firmware.

| Coverage | Result |
| --- | --- |
| Linux and native code | 4,041 native checks, 186 private serial-port cases and two UART simulations passed. Six Valgrind suites finished with zero errors and no allocated bytes left. |
| Windows under Wine | 192 checks passed, including desktop and CLI passthrough over virtual COM pairs. |
| Firmware and images | Both ESP32 builds passed locally. ARM tests covered 30 profiles, 376 writer probes and 10 external EEPROM profiles. All 120 MCU/PPM assemblies matched byte-for-byte. |
| Parked emulator | A 19-byte change across `0x400000` preserved adjacent bytes. Differential and Fast writes followed ascending CPU addresses and passed full 4 MiB readback. Physical recovery keeps the reset vectors last. |

## Remaining physical checks

- Exercise the USB driver, virtual COM pair, menus, clipboard and reconnect workflow on native Windows.
- Test the updated ESP32 build with a real 5510 and the separate DSP utility. Check swapped TX19/RX18 and confirm the charger relay stays off.
- Check a physically upgraded 4 MiB 8210 and a 3330 running relocated 3310 firmware. Both configurations have synthetic coverage.
