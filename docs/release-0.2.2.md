# Nokia DCT3 ESP32 service tool 0.2.2

## EEPROM-only writes

The CLI (`--scope eeprom`) and desktop **EEPROM only** scope replace just the
in-flash settings partition. The input can be a full flash image or the split
settings partition. The operation requires `--overwrite-eeprom` before it
writes, and it uses the normal planning and verification path.

## 8250 service support

The 8250 v6.04 service exchange uses selector `0x75` for MBUS and FBUS
provisioning. IMEI, SIMlock and original-IMEI writes are supported, including
`CD/01` original-IMEI write and `CC/01` readback verification. The final
`65/08` settings reset is optional with `--no-reset` or the desktop **Reset
settings** checkbox. Service output includes the original IMEI and flash CRC,
and desktop service reads preserve the IMEI, COBBA, MSID and Flash CRC fields.

## Handset power control

Successful flash writes send the resident `POWE` command after the reply and
clear CCONT register `05` so the handset switches off. The station releases
the charger relay and waits for charger voltage to decay before sending the
command. `dct3 service --power-off` and the desktop **Phone → Power off phone
(MBUS)** action send the MBUS `CE/1D` power-down command. Charger-mode flash
starts recover automatically when the handset is still powered.

## Installation

Download the archive for [Linux x86-64](https://github.com/djr-747/nokia-dct3-esp32-service-tool/releases/download/v0.2.2/dct3-flasher-linux-x86_64.tar.gz)
or [Windows x64](https://github.com/djr-747/nokia-dct3-esp32-service-tool/releases/download/v0.2.2/dct3-flasher-win64.zip).
Check the archive against `SHA256SUMS` and read `START-HERE.txt`.
Windows testing was limited to Wine 10.0 on Ubuntu 26.04.1 LTS.

For the classic 4 MiB ESP32, `dct3-esp32.zip` contains the read-only
`family.bin`, the programming station and `ESP32.txt`. Disconnect the
phone and charger before replacing the ESP32 firmware. The merged
image overwrites the entire ESP32 flash.

The [source archive](https://github.com/djr-747/nokia-dct3-esp32-service-tool/releases/download/v0.2.2/dct3-source.tar.gz)
includes the loader, both bridge builds, host programs and tests.
See the [build guide](https://github.com/djr-747/nokia-dct3-esp32-service-tool/blob/v0.2.2/docs/native.md#release-files)
and [handset test results](https://github.com/djr-747/nokia-dct3-esp32-service-tool/blob/v0.2.2/README.md#physical-handset-tests).
