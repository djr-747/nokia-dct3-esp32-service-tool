# Nokia DCT3 ESP32 service tool 0.2.6

1 January 2027 · Changes since [0.2.5](release-0.2.5.md)

This release adds offline support for the **Nokia 6090 (NME-3)**. Check the radio’s 8 KiB settings file, compare saves or repair checksums in a new copy. You can also prepare a new virtual radio using the [DCT3 emulator](https://github.com/djr-747/nokia-dct3-emulator/blob/16fdb80f4337c874c6e5e6b5d4e2bb09384f1275/docs/6090.md#start-the-radio).

## Downloads

Choose the [Windows x64 desktop and CLI](https://github.com/djr-747/nokia-dct3-esp32-service-tool/releases/download/v0.2.6/dct3-flasher-win64.zip) or [Linux x86-64 desktop and CLI](https://github.com/djr-747/nokia-dct3-esp32-service-tool/releases/download/v0.2.6/dct3-flasher-linux-x86_64.tar.gz). Verify the package against [SHA256SUMS](https://github.com/djr-747/nokia-dct3-esp32-service-tool/releases/download/v0.2.6/SHA256SUMS) and read `START-HERE.txt` after extracting it.

For 6090 files you only need the host program. The [ESP32 images](https://github.com/djr-747/nokia-dct3-esp32-service-tool/releases/download/v0.2.6/dct3-esp32.zip) remain available for supported physical handsets. The [source archive](https://github.com/djr-747/nokia-dct3-esp32-service-tool/releases/download/v0.2.6/dct3-source.tar.gz) includes the build instructions and tests.

## Check a 6090 file

1. Keep your original D601 file. It must be exactly 8,192 bytes. The 2 MiB radio flash and an 8 KiB 6110 backup both use different formats.
2. Open `dct3-gui.exe` on Windows or `./dct3` on Linux. Select **6090** and choose **Check file**.
3. If a checksum is wrong and you trust the data, choose **Repair a copy**. Check the saved file before using it. Recalculating a checksum cannot reconstruct lost settings.

[![6090 selected in the Windows desktop with Check file, Repair a copy and Provision file above the flash map. Live station controls are disabled.](images/6090-eeprom.png)](images/6090-eeprom.png)

*Windows desktop under Wine 11.0. No phone or ESP32 is connected.*

The same operations are available from the command line. Use an unused output name for the copy.

```sh
dct3 eeprom check --model 6090 radio.bin
dct3 eeprom repair --model 6090 radio.bin -o checked.bin
dct3 eeprom check --model 6090 checked.bin
```

See the [6090 EEPROM layout](eeprom.md#nokia-6090) for record details.

## Verification and limits

- The Linux and Win64 command lines checked five NME-3 5.13 A emulator saves, including a menu reset and saves from both SIM reader orders. They rejected blank and incorrectly sized files and refused to overwrite the input or an existing copy.
- On both desktops and both command lines, repairing two deliberately damaged checksums reproduced the original 8,192 bytes. The damaged input stayed unchanged.
- The 6090 profile has no verified physical loader. The desktop disables live operations. The CLI refuses EEPROM read, backup, verify, restore and refresh requests for this model.
- Tests ran on Ubuntu 26.04.1 LTS with Wine 11.0 for the Win64 programs. Native Windows, USB drivers and a physical 6090 remain untested.
