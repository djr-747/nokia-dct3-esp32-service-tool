# NOR identification and writer selection

BT2 reports two 16-bit words in bus order. For example, `00898896` means
manufacturer `0089` and device `8896`. Keep all eight digits. The station
looks up the pair in [flash_chips.inc](../firmware/dct3_service/flash_chips.inc).
A family name alone cannot establish the sector map or programming sequence.

## Board and part selection

The operator selects the receiving board. [boards.inc](../firmware/dct3_service/boards.inc)
sets the flash window, BusC and SRAM parameters, power control, transfer
timing, LCD, settings boundary and optional serial EEPROM. The bootstrap
uses the board's BusC value even when the vector sector is erased.

The native packer builds a manifest of ARM programs from both catalogues.
It links each supported NOR algorithm with the board hardware it needs.
The station selects a program after identification. The host, station and
ARM writer all check the address range. The writer also checks the live
chip ID before accepting erase or program commands.

The build can supply a writer for a part that has never been fitted to a
particular model on this bench. The [physical test ledger](../README.md#physical-handset-tests)
records only operations that ran on real phones. Neither an entry in a
firmware table nor a passing emulator test adds a handset to that ledger.

A bare 6150 can identify a Sharp `00B00048` and return the entire
2 MiB array without the UI assembly. The [6150 programming circuit](resident.md#vpp-and-ccont-supply)
runs through the UI connector. A working read establishes neither the
programming supply nor the condition of external SRAM.

## Four MiB address maps

To show one line per run of identical erase units, use
`dct3 layout --model 6210 --chip 00898896`. With a two-read backup, use
`dct3 layout --base BACKUP_DIR`. Add `--detail` for one line per sector.
Neither command opens the serial port.

Ranges are inclusive. CPU addresses, dump offsets and chip offsets are
in bytes. BT2 reads the manufacturer and device words from a 16-bit bus. Intel
`00898896` is a top-boot 28F320B3-T with 63 main sectors and eight
parameter sectors. The board's address wiring determines their order
in a flat dump.

| A21 wiring | CPU range | Dump offsets | Erase units |
| --- | --- | --- | --- |
| Inverted (3410, 6210, 6250) | `200000–5EFFFF` | `000000–3EFFFF` | 63 × 64 KiB |
| Inverted (3410, 6210, 6250) | `5F0000–5FFFFF` | `3F0000–3FFFFF` | 8 × 8 KiB |
| Direct (3330, 3350, 5210) | `200000–3EFFFF` | `000000–1EFFFF` | 31 × 64 KiB |
| Direct (3330, 3350, 5210) | `3F0000–3FFFFF` | `1F0000–1FFFFF` | 8 × 8 KiB |
| Direct (3330, 3350, 5210) | `400000–5FFFFF` | `200000–3FFFFF` | 32 × 64 KiB |

For these 4 MiB boards the offset within the silicon is `address - 0x200000`
when A21 is inverted and `address & 0x3FFFFF` when it is direct. The
D3FP emulator uses the first mapping. For a bottom-boot part the eight
small sectors start at chip offset zero. The board's settings boundary
is a separate input. On the 6210 it starts at CPU address `5A0000`.

On the [6210 NPE-3 schematic, sheet 4](https://altehandys.de/downloads/ser-no-6210-schematics.pdf#page=4),
D302 inverts CPU A21 before it reaches A20 on flash D311. The R307
bypass is unpopulated. The [6250 NHM-3 schematic, sheet A-3](https://altehandys.de/downloads/ser-no-6250-schematics.pdf#page=3)
shows D302 with an unpopulated R302 bypass. Inspect these links when
bringing up another board revision. Only the 6210 has had a physical
test of this mapping here.

The [board configuration table](https://emoc.org/materiel/telephone_mobile_nokia_3310/3310_sm_level_34/2-NHM-2.PDF#page=7)
identifies the 3410 module as UW5 (0201852). The [UB4v12 CPU schematic](https://emoc.org/materiel/telephone_mobile_nokia_3310/3310_sm_level_34/15-NHM-2.PDF#page=4)
shows D305 fitted and R300 absent for UW5. The 3330 and 3350 use the
direct link on that revision. The D305 and R300 assembly options apply
from PWB version 12.

The CPU window starts at `200000`, where A21 is already high. A
16-bit part numbers its address lines in words, so CPU A21 selects
flash A20. The other address lines keep their order.

```text
CPU byte range   CPU A21     Inverter to flash A20     Link to flash A20
200000–3FFFFF       1           0  lower 2 MiB            1  upper 2 MiB
400000–5FFFFF       0           1  upper 2 MiB            0  lower 2 MiB
```

Both boards store the byte at CPU address `200000` at file offset zero.
The wiring affects erase boundaries. The host chooses the
[order of writes](native.md#sector-order) separately.

CCONT supplies SRAM from the rechargeable backup cell when the main
battery is removed. Nokia specifies at least ten minutes of retention for the
[6210, page 7](https://archive.org/download/nokia-6f1816/sysmod.pdf#page=7)
and [6250, page 5](https://archive.org/download/nokia-14ca3f/System%20ModuleOriginal.pdf#page=5).
An aged or discharged cell can give less. Disconnecting the main battery
does not guarantee that SRAM has cleared. The flasher reloads the RAM
service on a new bootstrap and makes no assumption about retention.

D3FP uses a linear address map and CTRL3 bit 0 as the VPP gate on all
boards. Its writers have a separate build and selector. The emulator
test patches bytes on either side of `5F0000` with the LCD enabled,
restores the original with the LCD disabled and compares both complete
images. This exercises the virtual flash bus. It cannot verify the
physical gate on a Business panel.

## Programming supplies

### Nokia 6090 radio

Select **6090 (NME-3)** for the GM8B radio. NME-3 5.13 A starts with
`20 61 0F 6A`. The station selects the 2061 BT2 build, BusC
`6A0F6120`, the early HPI map and 128 KiB of SRAM. Only the 2 MiB
NOR window at `200000–3FFFFF` is available. Settings live in
[the separate D601 EEPROM](eeprom.md#nokia-6090).

The GM8B_06 CPU drawing (A-2) and GM8B_07 drawing (A-30) route MAD2
MCUGenOut1 to D602 WP# and the VPP regulator control. The RS01 writer
changes only bit 1 of GENOUT. It waits for the regulator before a
mutation and drops the output after success or error. The older writer
uses a different supply switch, so the station refuses that path.
The radio service omits the display driver. The RTE-2HJ handset has its
own controller.

BT2 must report a single known part of the right size. A write also
requires a matching RS01 writer. The ARM code checks both ID words again
before changing the array. The Sharp LH28F160BG/BGH-TL top-boot part
reports `00B00068`. Its [data sheet](https://datasheet4u.com/pdf/62800/LH28F160BGH-TL.pdf#page=12)
gives the ID in table 3, the command set in table 2 and the block map in
figure 1. It has 31 main blocks of 64 KiB and eight 8 KiB blocks from
`3F0000` upwards. The bottom-boot ID `00B00069` has no writer.

**Experimental.** ARM bus tests exercise erase and program on Sharp
`00B00068` and Intel `00898890`, check the VPP transitions and reject
wrong IDs, bad erase sizes and status errors. A simulated station also
restored a 2 MiB test image and verified all 512 pages.

The D3FP emulator ran NME-3 5.13 A with virtual ASIC `23`. On Intel
`00898890`, a test edit and the subsequent restore both matched full
readback. On Intel `008988C2`, the two compressed backups matched the
original and a full compressed write passed readback. D3FP has its own
virtual supply gate. The physical GM8B cable, start sequence and supply
timing still need a hardware check.

### 5110 and 6110 write supply

The NSE-1 UP8R and UP8S CPU schematics show MCUGenOut1 controlling the
programming supply through N201 and N202. The 5110 board profile enables
that output for an erase or program operation and releases it afterwards.
The setting belongs to the board. Selecting an Intel B3 chip on another
board does not enable it.

The 6110 [UP8T CPU circuit](https://archive.org/download/nokia-b78577/sysa3.pdf#page=5)
routes MCUGenOut1 to the regulator control and flash write protection.
The 6110 profile enables this output independently of the chip ID.

On an NSE-1 with Intel `00898892`, the writer erased 15 main sectors
and eight parameter sectors, then programmed 246 nonblank pages across
52 batches. All 256 readback pages matched both backups. The separate
[serial EEPROM test](eeprom.md#bus-and-test-coverage) used the phone’s
own 2 KiB image.

The 6110 NSE-3 v5.48 with Intel `00898892` passed the live comparison
and both RAM probes. Its 23 sectors took 52 batches with 251 nonblank
pages. The final readback matched the two 1 MiB backups. A separate
[EEPROM repair](eeprom.md#bus-and-test-coverage) corrected a pre-existing
checksum mismatch.

### 6210 write supply

An early erase returned status `A8` (erase error and low VPP). A fresh
read showed that the entire 64 KiB sector at `3F0000` still matched the
backup. Tracing the handset firmware in the emulator showed an output
enable step missing from the RAM service. The Business panel path now
sets mask `0x21` in register `0x20072`, clears the same mask in `0x200B2` and
switches the output through `0x20032`. The board profile also allows the
supply to settle before the first command. With both changes, erase,
program and independent readback of that sector passed on charger
power. The individual changes have not been tested separately and no
voltage measurement was taken.

A reported low VPP or write-protection failure stops the transaction.
A missing reply can leave the result unknown. Use the write journal
and a readback to establish which bytes changed before resuming.

## Evidence from firmware

Run `make -s survey FIRMWARE_DIR=/path/to/firmware` to repeat the scan.
Each model has a directory under the supplied root, such as
`firmware/3310/`. The [scanner](../native/survey.hpp) reads flat FLS
files in those directories and their subdirectories. It prints counts
and a Markdown table. It does not modify the files or register new
parts in the flasher.

A scan of 235 local flat firmware images found seven distinct table
layouts in 113 images covering 14 models. The search accepted runs of
at least two distinct known IDs. The records have a one- or two-byte
driver selector in the range 1–5, two big-endian 16-bit ID words and a trailing `FFFF`.
Rows with a device word of `FFFF` are wildcards and are excluded below.

| ID | Selector | Models with a matching table entry |
| --- | --- | --- |
| `00200090` | 1, 2 | 2100, 3310, 3330, 3350, 3410, 3610, 5210, 5510, 8210, 8250, 8290, 8850, 8855, 8890 |
| `002088BA` | 3 | 3410 |
| `002088CE` | 3 | 3310 |
| `00898890` | 1 | 2100, 3310, 3330, 3350, 3410, 3610, 5210, 5510, 8210, 8250, 8290, 8850, 8855, 8890 |
| `008988C2` | 3 | 2100, 3310, 3410, 3610, 5210, 8210, 8250, 8290, 8850, 8855, 8890 |
| `008988C4` | 3 | 2100, 3310, 3410, 3610, 5210, 8855 |
| `00B00048` | 1 | 2100, 3310, 3410, 3610, 5210, 8210, 8250, 8290, 8850, 8855, 8890 |
| `00B000E8` | 1 | 2100, 3310, 3410, 3610, 5210, 8210, 8250, 8290, 8850, 8855, 8890 |
| `00B000EA` | 4 | 2100 |

Some tables contain `00200090` twice with different selectors. Treat the
numbers as local indices. They do not specify the unlock sequence, status
bits, programming voltage or block size. The 6210 on the bench returned
`00898896` even though the scan did not find a matching table. A missing
row is weak evidence because the search omits isolated IDs, unrecognised
record formats and firmware variants outside the sample.

## Sector maps

`Chip::shape` records the actual erase layout rather than assuming every
part uses 64 KiB and 8 KiB sectors:

| Shape | Sectors in ascending chip offset | Parts |
| --- | --- | --- |
| `Param` | boot/parameter 8 × 8 KiB at the boot end plus 64 KiB main sectors | Intel B3/C3, ST M28W, Sharp, Atmel 16X4/32X4 |
| `AmdBoot` | 16 KiB + 2 × 8 KiB + 32 KiB boot blocks plus 64 KiB main sectors | AMD/Fujitsu 29LV800/29LV160, M29W800 |
| `IntelBoot` | 16 KiB boot + 2 × 8 KiB + 96 KiB + 128 KiB main blocks | Intel 28F004/28F008B/28F800B and 28F002 |
| `IntelBoot128` | 8 KiB boot + 2 × 4 KiB + 112 KiB main block | Intel 28F001 |
| `IntelUniform` | 64 KiB uniform blocks | Intel 28F008SA/SC |
| `Atmel8192` | 16 KiB boot + 2 × 16 KiB parameter + 976 KiB main | Atmel 49BV8192 |

The boot orientation (`bottom`) mirrors the layout for top-boot parts.
The catalogue also records the exact 128, 256 and 512 KiB capacities for
the older Intel IDs. `dct3 layout --model M --chip ID --detail` prints
every CPU, dump and chip range. `SectorMap` is shared by the host planner,
the ESP32 station packet gate and the ARM writer's block-size checks.

## Command families

The [ARM writer](../firmware/handset/writer.c) operates on the x16 bus.
Intel C3 uses word program (`40`, data), block erase (`20`, `D0`), status
polling, status clear (`50`), return to array mode (`FF`), software lock
bits and a CFI geometry check. Intel B3 uses the same program/erase/status
commands with hardware protection and no C3 lock sequence or CFI probe.
Older Intel 28F boot-block and uniform parts use the Intel command set
without the C3 CFI/lock probe. The newer writers were implemented from the
device command tables, not copied from vendor loaders.

AMD/Fujitsu 29LV and Atmel 49BV parts use the JEDEC unlock sequence:
manufacturer/device ID `AA,55,90` and exit `F0`; word program `AA,55,A0`
then data; sector erase `AA,55,80`, `AA,55,30`. Atmel 49BV8192 uses word
addresses `0x5555`/`0x2AAA` for the unlock cycles; the AMD/Atmel 16X4 and
32X4 use `0x555`/`0x2AA`. Completion is polled through data bit DQ7 (with
DQ5 error detection) rather than the Intel status register. ST M28W/M29W
parts use the existing Intel-style `40`/`20-D0`/`70`/`50` command set with
CFI geometry checks; M29W800 aliases use the AMD boot-sector map.

The [ST M28W160C data sheet](https://www.mouser.com/datasheet/2/671/M28W160C-1283370.pdf#page=1)
covers `002088CE`, now included in the ST family writer. The Sharp
`00B000EA` description is provisional. [Field reports](https://forum.gsmhosting.com/vbb/f148/2100-contact-service-121183/)
place it in a 2100, but [reported boot layouts differ](https://forum.gsmhosting.com/vbb/f18/nokia-2100-loader-dejan-flasher-88753/).
Sharp writers cover [`00B00048` on the bench](sharp-lh28f160bve.md)
and [`00B00068` in bus tests](#nokia-6090-radio).
New-family writers reject a wrong live manufacturer/device ID and a job
whose length is not the chip's sector size; Unicorn tests exercise erase,
program, wrong-ID and wrong-length rejection for every catalogue ID in the
AMD, Atmel, ST and older Intel families. These are source-built emulator
checks, not new physical handset results.

## Adding a part

1. Add the complete ID and capacity to the part catalogue. Use `Family::Array`
   until the command sequence, bus width, supply and boot-block orientation
   have been established.
2. Check the board address map against the chip's physical block addresses.
   In particular, a 4 MiB window starting at CPU address `200000` can place
   the highest physical sector in the middle of the dump.
3. Implement any new algorithm from device documentation and measurements.
   Keep phone numbers out of the chip driver. Do not import executable
   code, byte strings or lookup tables from vendor loaders or legacy flashers.
4. Run `make check check-lcd check-bridges check-maps`. Verify on a matching device
   with two independent reads, a restore and complete readback. Report the
   actual scope of the test and whether the phone booted.
5. Edit [bench.hpp](../native/bench.hpp) and run `make ledger check-ledger`.
   Keep dumps, handset identifiers and private logs out of the repository.
