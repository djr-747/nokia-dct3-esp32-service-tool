# Nokia DCT3 ESP32 service tool 0.2.3

## Image check and repair

`dct3 image check` and `dct3 image fix` replace the old `legacy` commands for
offline analysis and repair of recognisable MCU, PPM, PMM and EEPROM blocks.
The checker reports targeted entry-sized checksum writes, security-IMEI mirror
repair, PMM security-code synchronisation and security-counter clear.

NokiX `kill_faid_check` and `kill_mcu_check` patches are detected and preserved.
For `kill_faid_check`, `image fix` repairs the MCU header/footer checksum while
keeping the `DEADFA1D` sentinel and erased PPM-end seed intact. Offline
`provision` detects `kill_faid_check` and derives the FAID/MSID from its
`DEADFA1D` flash seed. External EEPROM `eeprom provision` accepts
`--flash-crc deadfa1d` or the handset `--msid` for the same images.

## Service and provisioning

MBUS service now sends `64/01` before `64/02` and accepts the security-record
selector from either reply. Selector `0x75` remains supported. `service --read`
reports product code, order and serial numbers, basic product code,
manufacture and purchase dates, ASIC, COBBA and DSP versions, language pack,
security code and SIMlock state.

Service writes use the ten-slot `BA` form for every advertised selector except
`0x75`, which keeps its single `BA`/`FF` frame. All ROM6 paths carry the
canonical SIMlock-2 record. Selector `0x4F` falls back to the direct `67` IMEI
command when `B6` is rejected or does not commit.

Offline in-flash provisioning now writes the encrypted security-state field
`0x0701`, the model-specific original-IMEI mirror at `0x13C`/`0x15C`, the
`0x1E0` checksum field on 3390/3395/8290, and synchronised Store-A journal
checksum and FAID records. The catalogue adds 3390 (NPB-1) and 3395
(NPB-1BB), covering all 30 in-flash ROM6 profiles.

External EEPROM identity provisioning is available offline as
`dct3 eeprom provision` and as **External EEPROM > Provision identity
offline...** in the desktop. It writes per-model IMEI, FAID, canonical
SIMlock, original-IMEI, security-state and FAID-derived records plus all known
checksums from an image or paired backup without modifying the input. Both the
in-flash and external EEPROM dialogs can read the handset identity over MBUS
or FBUS and prepopulate their fields; the EEPROM dialog also supports **Read
COBBA** for the cold-start HPI path.

## Writers, containers and desktop

Standard `plan`, `simulate`, `write`, `emu-flash` and `verify --base` accept
`--fix-checksums` to repair target checksums and `--allow-checksum-mismatch`
to confirm continuing. The desktop prompts with **Fix checksums & review**,
**Write anyway** or **Cancel** on a mismatch.

Source-built NOR writers and exact sector maps now cover AMD/Fujitsu 29LV,
Atmel 49BV, ST M28W/M29W and older Intel 28F boot-block and uniform parts,
including catalogue aliases and sub-1 MiB IDs. The station packs standalone and
LCD writer images in a dictionary. Unicorn tests cover erase, program,
mismatched-ID and wrong-sector-length rejection; no new physical handset writes
are claimed.

Optional KNK containers are supported with `knk info`, `knk import` and
`knk export --start HEX [--full]`. The desktop file chooser also gains a
**New folder** button that creates and enters a named folder from the Name
field.

## Installation

Download the archive for [Linux x86-64](https://github.com/djr-747/nokia-dct3-esp32-service-tool/releases/download/v0.2.3/dct3-flasher-linux-x86_64.tar.gz)
or [Windows x64](https://github.com/djr-747/nokia-dct3-esp32-service-tool/releases/download/v0.2.3/dct3-flasher-win64.zip).
Check the archive against `SHA256SUMS` and read `START-HERE.txt`.
Windows testing was limited to Wine 10.0 on Ubuntu 26.04.1 LTS.

For the classic 4 MiB ESP32, `dct3-esp32.zip` contains the read-only
`family.bin`, the programming station and `ESP32.txt`. Disconnect the
phone and charger before replacing the ESP32 firmware. The merged
image overwrites the entire ESP32 flash.

The [source archive](https://github.com/djr-747/nokia-dct3-esp32-service-tool/releases/download/v0.2.3/dct3-source.tar.gz)
includes the loader, both bridge builds, host programs and tests.
See the [build guide](https://github.com/djr-747/nokia-dct3-esp32-service-tool/blob/v0.2.3/docs/native.md#release-files)
and [handset test results](https://github.com/djr-747/nokia-dct3-esp32-service-tool/blob/v0.2.3/README.md#physical-handset-tests).
