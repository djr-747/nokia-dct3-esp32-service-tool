# External I²C EEPROM

The boards in this table store settings on an external I²C EEPROM.
A NOR dump omits that chip. Back up both memories before replacing
a board or changing its settings.

Select the board fitted to the phone. The board supplies the capacity,
clock pin and record layout. A bus probe distinguishes banked addressing
from a two-byte address. It cannot distinguish all capacities that use the
same addressing scheme. The 5510 uses settings in NOR and has no external
EEPROM profile here.

| Phone | Bytes | Address | Record map |
| --- | ---: | --- | --- |
| 5110, 5130 | 2,048 | Bank and one byte | NSE-1 |
| 5110i | 4,096 | Two bytes | NSE-2 |
| 5190 | 4,096 | Two bytes | NSB |
| 6090 | 8,192 | Two bytes | NME-3, experimental |
| 6110, 6130 | 8,192 | Two bytes | NSE-3 |
| 6190 | 8,192 | Two bytes | NSB |
| 6150 | 16,384 | Two bytes | NSM-1 |
| 3210 | 16,384 | Two bytes | NSE-8 |
| 8810 | 32,768 | Two bytes | NSE-3 |

On the desktop, choose **Phone > External EEPROM**. Choose the model
before opening the menu. The first entry shows its expected capacity.
When the file picker opens, choose the backup folder or `pair.txt` to
retain the handset association. The menu uses the same engine as the
commands below.

## Nokia 6090

The GM8B radio stores its settings in an AT24C64N at D601. Use the
**8,192-byte EEPROM file**. The 2 MiB radio flash is separate. Both
SIM readers use the same radio settings. A 6110 file has the right
length but a different record layout.

Select **6090 (NME-3) → EEPROM** or **Phone → External EEPROM**.
**Check file checksums** checks both stored sums. **Repair a copy** saves a
separate file under the output folder. Check the saved copy before
using it. Both actions work without a serial port, ESP32 or phone.

With the [GM8B station profile](flash-catalogue.md#nokia-6090-radio),
**Back up 8 KiB twice** reads D601 independently of the NOR. Restore
uses the separate EEPROM service and its usual approval and readback
checks. The ARM bus and host tests use simulated hardware. No physical
6090 EEPROM has been written in these tests.

```sh
dct3 eeprom check --model 6090 radio.bin
dct3 eeprom repair --model 6090 radio.bin -o checked.bin
dct3 eeprom check --model 6090 checked.bin
```

Use a new output name. Repair replaces incorrect checksums and leaves
the rest of the file intact. It cannot recover missing or damaged data.

For NME-3 5.13 A, the four-byte checksum starts at `0x003C` and the
two-byte checksum at `0x014A`. The latter covers `0x0040` through
`0x0149`, including the calibration bytes at `0x0074` and `0x0075`.

To prepare a new virtual radio, follow the [emulator setup guide](https://github.com/djr-747/nokia-dct3-emulator/blob/16fdb80f4337c874c6e5e6b5d4e2bb09384f1275/docs/6090.md#start-the-radio).
The stock firmware preset applies to NME-3 5.13 A. See the
[release notes](release-0.2.6.md) for the desktop screen and tests.

## Back up and check

Use a matching ESP32 family reader or station. Start with the handset off.
These examples use **Relay only**, with the battery removed. For a fixed
battery and switched charger use `--power battery-relay`. For both supplies
switched together use `--power dual-relay`. All three support I²C reads
and writes. For `--power button`, unplug the charger and leave the phone
off with a battery fitted. Press the phone's power key at `ARMED`.

```sh
dct3 eeprom backup --model 5110 --port /dev/ttyUSB0 --power relay-only -o dct3-output/5110-original
dct3 eeprom check --model 5110 dct3-output/5110-original
dct3 eeprom verify --model 5110 --port /dev/ttyUSB0 --power relay-only dct3-output/5110-original
```

`backup` reads the entire chip twice, saves `A.bin` and `B.bin`, compares
the reads and writes `pair.txt` only after a match. That manifest records
the model, byte count, image SHA-256 and a digest of the COBBA ID during
normal operation. Internal RAM backups use `unbound` in the last field. Keep
the directory together and private. A single `read -o FILE` produces an
unwrapped image without the second pass or handset binding.

`check` validates the known records offline. `verify` compares every byte
on the handset with the supplied file or matching pair. A successful
comparison can include a record whose checksum was already wrong.

## Repair a copy

```sh
dct3 eeprom repair --model 5110 dct3-output/5110-original -o dct3-output/5110-repaired.bin
dct3 eeprom check --model 5110 dct3-output/5110-repaired.bin
```

Repair only recalculates known checksum fields. If a calibration value
or identity record is damaged, recalculating its checksum will preserve
the bad value. Restore a known good backup when the data itself is wrong.
The tool rejects uniform images and checks the image size against the
board profile. It writes a separate, full-size file and checks it again.
This step runs offline.

## Provision identity offline

`eeprom provision` writes a complete handset identity into an existing
external EEPROM image without a phone or service bus. It accepts a binary
image or paired backup directory, requires a non-uniform image, leaves the
input untouched, and verifies all known record checksums in the new file.
Supply the target IMEI and COBBA serial. `--flash-crc` is optional and
defaults per board; `--msid` can instead supply the handset's complete
13-byte MSID and derive COBBA, flash CRC and hash together. The security
code defaults to `12345`.

```sh
dct3 eeprom provision --model 5110 --imei IMEI --cobba COBBA \
  -o dct3-output/5110-identity.bin dct3-output/5110-original
dct3 eeprom check --model 5110 dct3-output/5110-identity.bin
```

On the desktop, open **Phone > External EEPROM > Provision identity
offline...**. Choose the EEPROM image or backup folder, enter IMEI and
COBBA, optionally change the security code or flash CRC, then **Build
EEPROM file**. The new file is ready for the normal **Restore entire
EEPROM** workflow. The dialog reuses IMEI and COBBA already entered in
the in-flash provision or service dialogs when available. **Read identity**
uses MBUS or FBUS on the powered phone (enable **Use FBUS** for FBUS) and
fills IMEI, COBBA, security code and Flash CRC from the handset. **Read
COBBA** remains available for the cold-start HPI path.

For a paired flash image patched with NokiX `kill_faid_check`, pass
`--flash-crc deadfa1d` (the desktop **Flash CRC** field accepts the same
value) or the 13-byte `--msid` from that handset. `kill_faid_check`
erases the flash footer seed and makes the firmware use `DEADFA1D` as its
flash checksum, so the FLASH-ID/FAID record must be derived from that
value. Stock flash images use the board default or the value encoded in
their `--msid`.

The mapping follows each model's external-EEPROM record directory. All
of the low identity and security fields live inside record `0x0001`; the
security-state record is `0x0701` and its stored checksum is also exposed
as `0x070A`. Offsets are hexadecimal byte offsets:

| Model | `0x0001` FLID | SIMlock pairs (`0x0001`) | Original IMEI (`0x0001`) | Security state `0x0701` | Derived `0x0704`/`0x0706` |
| --- | ---: | --- | ---: | ---: | --- |
| 3210 | 0014 | 0020–010F, 10 verbatim | 013C | 06C8 | — |
| 5110 | 0014 | 0020, 1 masked | 005C | 02A0 | 0304/032C, markers 0334/0335 |
| 5110i | 0018 | 0044–0223, 20 verbatim | 025C | 04A0 | 0500/0528, markers 0530/0531 |
| 5130 | 0014 | 0020, 1 verbatim | 005C | 02A0 | — |
| 5190 | 0014 | 0020–010F, 10 verbatim | 013C | 04A8 | — |
| 6090 | 0014 | 0020, 1 verbatim | 005C | 0328 | — |
| 6110 | 0014 | 0020, 1 masked | 005C | 0380 | — |
| 6130 | 0014 | 0020, 1 masked | 005C | 03B0 | — |
| 6150 | 0014 | 0020, 1 masked | 005C | 03CC | — |
| 6190 | 0014 | 0020–010F, 10 verbatim | 013C | 04A8 | — |
| 8810 | 0014 | 0020, 1 verbatim | 005C | 17F4 | — |

Provisioning writes the encoded IMEI record at `0x0000` and the 7-byte
BCD identity at `0x000C` inside record `0x0001`, the FAID/FLASH-ID record
at the table's FLID offset, every SIMlock pair in the model's canonical
open form (masked models XOR the IMEI-derived pad; verbatim models store
the records directly), and the encoded original-IMEI mirror. It writes
the 8-byte security-state record as `[cipher:4][0000][identity checksum]`
using the per-model cipher variant and security level `0x11`, and updates
the 5110/5110i identity-derived FAID records and markers. Finally it
recalculates every known checksum field, including the NSB `0x011C` and
`0x01FE` checksums and the NSE-2 complemented sums.

The emulator's external-EEPROM provisioning path in `eeprom_provision.c`
was used as the layout reference. Its per-model FAID/SIMlock checksums
and the online MBUS `B6/B8/BA`, `CD/01` writes were compared against the
emulator exports after a reboot. Offline output matches the settled
identity, security, original-IMEI, SIMlock and FAID fields while also
making the security-state record coherent with the new IMEI. The offline
workflow writes the canonical open SIMlock-2 form directly; older online
firmware normalizes that field on the following boot.

## Restore the whole chip

Prefer the original paired directory. Check the digest printed when
loading the image. Substitute the full 64 hexadecimal characters for
`DIGEST` and choose a new directory for the phone's current contents.

```sh
dct3 eeprom restore --model 5110 --port /dev/ttyUSB0 --power relay-only \
  --overwrite-eeprom --confirm DIGEST -o dct3-output/5110-before-restore \
  dct3-output/5110-original
```

A directory restore checks the manifest, both images and the handset's
COBBA digest. A raw file has no handset binding. Check its origin before
selecting it. Restore accepts only an exact-size image and preserves its
contents byte for byte, including any existing checksum faults.

When restoring a repaired file, use the original paired directory as
`--base` and confirm the digest of the **repaired** file. The CLI checks
the handset against the original backup and compares both live reads
with the original bytes. A different phone or even one changed byte
stops the restore before programming. This option requires a backup
made with a COBBA read.

```sh
dct3 eeprom restore --model 5110 --port /dev/ttyUSB0 --power relay-only \
  --base dct3-output/5110-original --overwrite-eeprom --confirm DIGEST \
  -o dct3-output/5110-before-repair dct3-output/5110-repaired.bin
```

A complete 128-byte read with a failed transfer CRC can be read again
twice. The station requests the same offset and the host checks the
command count. A mismatch between live reads stops the operation.
The station never automatically repeats a page program on a link error.

The station requires two matching live reads before accepting an image.
The host saves that pair in the new directory. The station then checks
the length and SHA-256 of the whole replacement before the first write.
The handset skips equal 16-byte pages, polls for an acknowledgement after
each changed page and reads it back. The host reads the entire chip again,
saves `readback.bin` and checks it against the requested image. If the
whole image already matches, it skips programming and still verifies it.

Keep power connected until verification finishes. A power loss can leave
the chip partly updated. Use the saved pre-restore pair to recover.

### Rewrite identical bytes

`eeprom refresh` is a bench test. It consumes a write cycle on every page.
Use `restore` for routine work. A refresh requires the paired directory
from the same handset, the matching SHA-256 and two identical live reads.

```sh
dct3 eeprom refresh --model 5110 --port /dev/ttyUSB0 --power relay-only \
  --overwrite-eeprom --confirm DIGEST -o dct3-output/5110-before-refresh \
  dct3-output/5110-original
```

The station sends a CRC for each 128-byte chunk. The handset reads that
chunk, checks its CRC and compares each page again before writing back
the same bytes. It reports how many pages went busy during ACK polling.
The host saves and compares a full readback. A matching read alone cannot
prove that the chip entered a write cycle.

### Internal RAM refresh

If a handset fails the [external SRAM check](resident.md#internal-ram-recovery),
start with a paired `eeprom backup --internal-ram` and check it offline.
The CLI requires a matching product string. Without a COBBA ID the pair
cannot establish which handset produced it. Keep it with the original phone.
Restoring the pair or sending a different image is disabled in this mode.

A same-byte refresh is a programming test. It consumes EEPROM write
cycles and a power failure can damage a page. To run it on a 6150, set
`DIGEST` to the SHA-256 from the checked backup and use a new output
directory. Leave the handset connected until readback finishes.

```sh
dct3 eeprom refresh --model 6150 --port /dev/ttyUSB0 --internal-ram \
  --overwrite-eeprom --confirm "$DIGEST" -o dct3-output/6150-before-refresh \
  dct3-output/6150-ee
dct3 eeprom verify --model 6150 --port /dev/ttyUSB0 --internal-ram dct3-output/6150-ee
```

The station compares two fresh reads and checks the approved SHA-256.
The handset checks each 128-byte chunk and reads each 16-byte page
again immediately before sending those bytes back to the chip. The
internal RAM service has no command for accepting replacement data.
A failed check stops the operation. Verify the entire chip after a
power cycle.

## Record checks

Offsets are hexadecimal byte offsets. Ranges below include both ends.
The [native checker](../native/eeprom.cpp) adds bytes and stores the low
16 bits in big-endian order unless the table specifies a 32-bit field.
A complemented sum inverts all 32 bits. Fields that cover earlier
checksums use the corrected values during repair.

| Layout | Input bytes | Stored at | Rule |
| --- | --- | --- | --- |
| NSE-1, NSE-2, NSE-3, NSM-1 | 0000–003D | 003E | Sum |
| NSE-1, NSE-3 | 0040–011D | 011E | Omit 0074–0075 |
| NSM-1 | 0040–0163 | 0164 | Omit 0074–0075 |
| NSB, NSE-8 | 0000–011B | 011C | Low 16 bits in a 32-bit field |
| NSB | 0020–010F | — | Ten 24-byte SIMlock pair slots; no 003E field |
| NSB | 0120–01FD | 01FE | Omit 0154–0155 |
| NSE-8 | 0120–0243 | 0244 | Omit 0154–0155 |
| NSE-2 | 0000–0013, 0018–0023, 0028–003F, 0044–0223, 0228–023B | 0014, 0024, 0040, 0224, 023C | Separate 32-bit complemented sums |
| NSE-2 | 0240–031D | 031E | Omit 0274–0275 |

The 6110 v5.48, 6130 v5.61 and 8810 v6.02 sum 222 bytes from
`0040`. The 6150 v5.23 sums 292 bytes from the same address. In each
case the handset subtracts the two individual bytes at `0074` and
`0075`. Repair preserves both bytes, including nonzero values.

## Bus and test coverage

The [RAM driver](../firmware/handset/serial_eeprom.c) uses GENIO data
at `0x20020` and direction at `0x20024`. SDA is bit 0. SCL is bit 2
except on the 3210, where it is bit 3. On the 6110 and 6150, D230 pin 7
connects to MCUGenIO3. See [UP8T sheet 5](https://archive.org/download/nokia-b78577/sysa3.pdf#page=5),
[UG3 sheet 5](https://archive.org/download/nokia-1318af/ug3a3.pdf#page=5)
and [UG3MA sheet 5](https://archive.org/download/nokia-1318af/ug3maa3.pdf#page=5).
The driver checks the page first, drives pin 7 low through the write STOP
edge and restores the pin before polling for completion. Protection varies
by part. See [Atmel WP](https://ww1.microchip.com/downloads/en/DeviceDoc/AT24C64B-Data-Sheet-20006188A.pdf#page=6)
and [ST WC](https://datasheet.lcsc.com/lcsc/1809051918_STMicroelectronics-M24C32-WMN6TP_C7998.pdf#page=8).

The driver probes control bytes
`A0` and `A2` before sending an address. A second address byte sent to a
banked chip could be taken as the first byte of a write. See the
[24LC16B address format](https://ww1.microchip.com/downloads/aemDocuments/documents/OTH/ProductDocuments/DataSheets/20002213B.pdf#page=7)
and [24LC64 random read sequence](https://ww1.microchip.com/downloads/aemDocuments/documents/MPD/ProductDocuments/DataSheets/24AA64-24FC64-24LC64-64-Kbit-I2C-Serial-EEPROM-DS20001189.pdf#page=11).

`make check-lcd` exercises the compiled ARM code against a simulated I²C
bus for every profile. `make check-eeprom` exercises the host protocol
over a pseudo-terminal. The [physical results](../README.md#physical-handset-tests)
are listed by board and observed NOR ID.

The 5110 NSE-1 v5.04 returned eight distinct 256-byte banks. Both reads
in the backup and an independent read after cycling the charger matched
over all 2,048 bytes. A subsequent same-data refresh acknowledged 128
page writes and reported a busy cycle on every page. The immediate
readback and a fresh read after a power cycle matched the original.
Checks at `003E` and `011E` passed. This test did not change the stored
data or exercise a repair with different bytes.

On the 6110 NSE-3 v5.48, the two backups and an independent cold read
matched across 8,192 bytes. The original tuning checksum at `011E` was
`7F71`. The calculated value was `7F63`. The first restore stopped at a
read CRC error before programming. A fresh start checked the COBBA
binding and both original images. The driver programmed the one
16-byte page containing `011F`. Only that byte changed. The complete
readback and a second read after cycling the charger matched the repaired
file, and both record checks passed.

On a 6150 NSM-1 with faulty external SRAM, the internal service first
received an ACK for every page but saw no busy cycles. With write control
on GENIO3, all 1,024 transfers of 16 bytes produced a busy cycle. All
16,384 bytes matched both backups immediately and after a power cycle.
Checks at `003E` and `0164` passed. This test rewrote the original data.
