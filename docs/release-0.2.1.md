# Nokia DCT3 ESP32 service tool 0.2.1

**Repeat any 4 MiB D3FP reads made with 0.2 on a 3330 or 5510 with LCD
progress enabled.** Start from the original image and compare all
4,194,304 bytes before relying on the backup. Affected dumps contain
the lower 2 MiB twice. Page CRCs can pass because the handset code
calculated them from the bytes it read.

## LCD progress and flash addressing

LCD initialisation now preserves both NOR address bits at `0x20073`.
This fixes mirrored reads and the write preflight failure at `0x200000`
with status `0x003`. The emulator mapping and the writer's address
check are unchanged. Updating the desktop or CLI is enough for D3FP.

| Emulated phone | Firmware | Flash ID | LCD read, write, verify and restore |
| --- | --- | --- | --- |
| 3330 | NHM-6 v4.16 | `008988C4` | Pass |
| 3330 | NHM-6 v4.16 | `00898896` | Pass |
| 5510 | NPM-5 v3.50 | `008988C4` | Pass |

Each test compared the full image before the write, after changing
19 bytes across `0x400000` and after restoring the original contents.
The physical resident reader copies each page to SRAM before updating
the LCD. We have not tested this change on physical phones.

## Fast write recovery

If the station samples a zero while sending a one, the GUI and CLI
retry from the first batch of the affected sector. They increase PUP
timing from `8/1/2` to `13/6/3` and then `16/8/6` µs where applicable.
The log records each change. An explicit `--pup-timing` stays fixed.

The host can adjust timing with the 0.2 station. The new `station.bin`
also allows a late data bit another 8 µs to rise and checks it again
2 µs later before clocking it in. We tested automatic recovery and the
station timing in simulation.

## Installation

Download the archive for [Linux x86-64](https://github.com/djr-747/nokia-dct3-esp32-service-tool/releases/download/v0.2.1/dct3-flasher-linux-x86_64.tar.gz)
or [Windows x64](https://github.com/djr-747/nokia-dct3-esp32-service-tool/releases/download/v0.2.1/dct3-flasher-win64.zip).
Check the archive against `SHA256SUMS` and read `START-HERE.txt`.
Windows testing was limited to Wine 10.0 on Ubuntu 26.04.1 LTS.

For the classic 4 MiB ESP32, `dct3-esp32.zip` contains the read-only
`family.bin`, the programming station and `ESP32.txt`. Disconnect the
phone and charger before replacing the ESP32 firmware. The merged
image overwrites the entire ESP32 flash.

The [source archive](https://github.com/djr-747/nokia-dct3-esp32-service-tool/releases/download/v0.2.1/dct3-source.tar.gz)
includes the loader, both bridge builds, host programs and tests.
See the [build guide](https://github.com/djr-747/nokia-dct3-esp32-service-tool/blob/v0.2.1/docs/native.md#release-files)
and [handset test results](https://github.com/djr-747/nokia-dct3-esp32-service-tool/blob/v0.2.1/README.md#physical-handset-tests).
