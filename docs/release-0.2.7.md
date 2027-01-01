# DCT3 Flasher 0.2.7

**Nokia 6090 station support is experimental. No physical 6090 was used for this release.** The GM8B radio now has a 2061 BT2 loader, a 2 MiB NOR service and a separate 8 KiB EEPROM service. Bench wiring, start timing and the programming supply still need a hardware test.

## Using the radio profile

1. Download the [Windows x64 package](https://github.com/djr-747/nokia-dct3-esp32-service-tool/releases/download/v0.2.7/dct3-flasher-win64.zip) or [Linux x86-64 package](https://github.com/djr-747/nokia-dct3-esp32-service-tool/releases/download/v0.2.7/dct3-flasher-linux-x86_64.tar.gz) and the matching [ESP32 images](https://github.com/djr-747/nokia-dct3-esp32-service-tool/releases/download/v0.2.7/dct3-esp32.zip). Check the files against [SHA256SUMS](https://github.com/djr-747/nokia-dct3-esp32-service-tool/releases/download/v0.2.7/SHA256SUMS). See the [bridge installation guide](../README.md#install-the-esp32-bridge).
2. Select **6090 (NME-3)**. **Radio + button** leaves the charger relay off. Wait for **ARMED** before starting the radio. The RTE-2HJ handset controls its own LCD and lights, so watch progress on the computer.
3. Start with the read-only `family.bin` bridge. **Identify** reports the flash ID. **Backup** reads the NOR twice. **EEPROM → Back up 8 KiB twice** saves the radio settings separately. Keep both verified backups.
4. For a saved D601 file, use **EEPROM → Check file checksums** or **Repair a copy**. These [file operations](eeprom.md#nokia-6090) work without a connected station.

![6090 profile with separate EEPROM controls and manual start selected](images/6090-station.png)

## Which parts can be programmed?

A NOR write requires the `station.bin` bridge, a single 2 MiB device and an exact manufacturer and device ID with an [RS01 writer](../README.md#flash-catalogue). The station rejects unknown, read-only and wrong-size chips before it uploads a writer. The ARM writer checks the ID again before changing the array.

The [Sharp LH28F160BG/BGH top-boot writer](flash-catalogue.md#nokia-6090-radio) accepts `00B00068`. The bottom-boot ID `00B00069` remains unsupported. The 6090, 5110, 6110 and 6150 use MCUGenOut1 to control the programming supply. These boards now require RS01 for NOR writes. Update older stations before programming them.

## What passed

| Test | Result |
| --- | --- |
| ARM bus simulation | BT2 loaded the service. Sharp `00B00068` and Intel `00898890` erase and program tests passed. Wrong device, block size, protection and supply errors stopped the operation. The service left the display and lamps alone. |
| Simulated ESP32 station | Both hosts restored a 2 MiB test image and checked every page. The unknown, read-only and wrong-size tests loaded no writer. The D601 tests covered backup, comparison, restore and refresh. |
| [Nokia 6090 emulator](https://github.com/djr-747/nokia-dct3-emulator/blob/16fdb80f4337c874c6e5e6b5d4e2bb09384f1275/docs/6090.md) | NME-3 5.13 A, virtual ASIC 23. Intel `00898890` passed an edit across a sector boundary and a complete restore. Intel `008988C2` passed compressed backup, write and readback. |

The host checks ran on Linux and on the Win64 build under Wine 11.0. Native Windows USB drivers and the physical radio remain untested.
