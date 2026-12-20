# Nokia DCT3 ESP32 service tool 0.2

An ESP32 on USB provides FBUS, MBUS and flash access to Nokia DCT3 phones.
The Linux and Windows desktop programs share the command-line tool's
backup, repair, programming and verification routines.

## Files

| Download | Use |
| --- | --- |
| `dct3-flasher-linux-x86_64.tar.gz` | Run `./dct3` for the desktop or `./dct3 --help` in a terminal. |
| `dct3-flasher-win64.zip` | Open `dct3-gui.exe` or run `dct3.exe --help` in a console. |
| `dct3-esp32.zip` | Install one merged image on a classic 4 MiB ESP32. Start with the read-only `family.bin`. Use `station.bin` to program a handset. |
| `dct3-source.tar.gz` | Build the host, ESP32 firmware, BT2 and handset services from source. |
| `SHA256SUMS` | Check each downloaded archive before extracting it. |

The Windows programs were tested **only under Wine 10.0 on Ubuntu 26.04.1
LTS**. The desktop identified a physical 6110 and completed a fast NOR
write. The loader confirmed all 53 batches by CRC. That run omitted
full NOR readback. The subsequent 8 KiB I²C read matched the
repaired EEPROM file. We tested the console with simulated serial devices.
Native Windows and its USB serial drivers remain untested.

## First use

Read `START-HERE.txt` in the host archive and `ESP32.txt` in the bridge
archive. The merged images replace the entire ESP32 flash. Disconnect
the phone and charger before installation.

Use level translation. Direct 3.3 V wiring can damage the handset.
Charger mode requires a relay board and supports automatic power cycling.
A charged battery and the power button work without a relay. Select the
physical handset model before **ID**. Back up NOR and any separate
I²C EEPROM before writing. A wrong image or interrupted write can erase
calibration, settings and personal data.

## Handset results

- Full NOR restores and byte-for-byte readbacks passed on the 3310, 5110,
  6110, 6210 and two 8210s. The 8210s used Sharp and Intel flash.
- The 5110's 2 KiB EEPROM matched its original after a complete rewrite.
  The 6110's 8 KiB EEPROM matched the repaired file after a one-byte
  checksum correction. We checked both chips after power cycling.
- The 5210 booted the provisioned image. Its first readback followed that
  boot and differed in the settings area.
- The 6150 with faulty SRAM passed two NOR reads and a same-byte 16 KiB
  EEPROM refresh. NOR programming and COBBA identification remain
  unverified on that board.
- The 6110 LEDs worked. A cracked LCD prevented visual confirmation.
  The 3210 needs external VPP for NOR programming. This tool has no
  external VPP support.

See the [physical test ledger](../README.md#physical-handset-tests) for
chip IDs and individual results. Reports from other boards are welcome.
Keep phone images, identity values and raw logs private.
