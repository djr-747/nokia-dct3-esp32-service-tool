# One start per operation

`dct3 status --port PORT` reports the installed role and **RS01** if the
ESP32 can keep a RAM service running between commands. This applies to a
single Read, a two-pass Backup, Verify, Preflight, external EEPROM operation or a complete Write.
Each new command from the desktop or CLI starts a new operation. ID is
a short standalone bootloader query. No original firmware beacon is
required. See [the operating guide](native.md#real-esp32) to get started.

## Three separate decisions

1. Select the **physical board**. The [board catalogue](../firmware/dct3_service/boards.inc)
   maps the board to a BT2 startup configuration, flash address window,
   display driver, default protected area and any VPP or dual-bank
   restrictions. `dct3 models --detail` lists those profiles and some
   historical PPM addresses. A release label is insufficient to identify
   hardware. The loopback client can obtain the board from the emulator.
2. Read the **attached silicon**. The boot reply includes an ASIC byte,
   two NOR IDs and a checksum. A second nonzero ID needs separate bank
   mapping. An unknown chip or capacity mismatch stops the operation.
   `dct3 chips` reads the [part catalogue](../firmware/dct3_service/flash_chips.inc)
   and distinguishes known array readers, offline plans,
   emulator writers and station writers. A catalogue row on its own
   is no guarantee of electrical compatibility.
3. Construct the **desired bytes**. Flat images use a size and address.
   FIASCO records carry addresses and checksums. A different donor model
   produces a warning. A matching-capacity cross-flash keeps the receiver's
   hardware, including its display and flash algorithm. A file or marker
   cannot change the physical erase units. Default program mode protects
   the board's settings range. A change to protected bytes requires
   explicit approval. Save the complete starting contents first.

For this 8210 the receiving board selects configuration `2065`, the
84 × 48 Classic panel and a 2 MiB window at `200000–3FFFFF`. The real
chip reported `0089 88C2`, Intel 28F160C3-T, ASIC `A1`. It contains
31 main erase blocks of 64 KiB from `200000` through `3EFFFF` and
eight 8 KiB parameter blocks from `3F0000` through `3FFFFF`.
The profile's protected range starts at `3D0000`, two main blocks before
the parameter blocks. The original custom PPM starts at `34D358`.
Those three boundaries serve different purposes. Bottom-boot C3 parts
place the small sectors first. [Writer code](../firmware/handset/writer.c)
checks manufacturer and device ID. It also checks CFI geometry on C3 parts.
The [Sharp 8210](sharp-lh28f160bve.md) has the same erase sizes at the
same addresses. Its exact ID `00B00048` selects a separate writer that
omits C3-specific queries and lock operations.

The [4 MiB address map](flash-catalogue.md#four-mib-address-maps) depends
on the wiring of A21. A 5210 connects it directly. The 3410, 6210 and 6250 invert
it. The host and station use `Chip::sectorSize` with the board map. The
station sets the same map in the RAM writer's configuration word and
reports `a21inv` to the host. A mismatch stops the write before erase.
D3FP places the beginning of the chip at CPU address `200000` and gates
VPP on CTRL3 bit 0 for every panel. The build links dedicated D3FP
writers so those assumptions stay out of the station.

| Target | What the software can select |
|---|---|
| Physical station | Single supported chip with matching board capacity. See the [writer matrix](../README.md#flash-catalogue) and [physical tests](../README.md#physical-handset-tests). |
| Family reader | Profile and capacity-specific RAM readers. The ESP32 application excludes the write algorithms. |
| Native emulator | Single top-boot Intel B3 or C3. The guest runs its NOR driver on the emulated ARM. |
| 3210 | Externally supplied programming voltage required. No VPP hardware on this cable. |
| 7110 / second device | No physical writes on the dual-bank-risk profile. A second detected device also blocks the single-array reader. |
| 6090 | [GM8B radio](flash-catalogue.md#nokia-6090-radio), 2061 BT2, headless RS01, 2 MiB NOR and [8 KiB D601](eeprom.md#nokia-6090). Tested on simulated buses only. |

Serial EEPROM operations use their own [RAM service](eeprom.md). The
station selects it from the board profile after validating the boot
frame. The NOR capacity and NOR writer have no part in that operation.

## Power and timing

Choose the [power setup](native.md#power-and-recovery) that matches the
wiring. A relay start uses the same `charger` station command in all three
relay setups. GPIO21 high connects the charger and, on **Dual relay**, the
battery. With **Battery + relay**, MBUS can request shutdown if the phone
is already running. With **Relay only** or **Dual relay**, both service
lines must go idle while the relay output is low.

With **Battery + button**, GPIO21 stays low. The station allows 90 seconds
at `WAIT off`. Switch the phone off and leave the charger unplugged. At
`ARMED button` press and release power once. The ESP32 waits up to 60 seconds
for TX activity. This procedure has been tested in simulation.

An independent ESP timer releases GPIO21 and the white-line bias after
26 seconds without renewal. The bridge renews only during an active
operation. It enforces a two-hour session limit and 32768-command ceiling.
A failed exchange closes the current session. The host can start another
one to repeat a failed read segment or rebuild the interrupted sector of
a fast write.

With switched supplies the host sends `v3 close` so the loader can reply
before GPIO21 drops. With a permanently connected battery, a normal close
uses `v3 close powerdown`. The station releases the charger, waits one second
for the voltage to decay and sends the resident `POWE` command. After its
reply the loader writes zero to CCONT watchdog register 05. It leaves the
CTSI/ASIC watchdog I/O 03 alone because writing zero there resets the MAD.
The station checks for idle lines. A host disconnect may require a manual
switch-off when the battery stays connected.

The [SRAM service](../firmware/handset/resident.c) writes `31` hex to CTSI
and CCONT watchdog control during setup and before processing each checked
page or batch. It does not continuously feed them while waiting for the
next command. The code occupies at most 8 KiB from zero, the shared page
and batch workspace starts at `2000`, and the stack grows down from
`F000`. The linker rejects overlap with the workspace or implicit data
sections. The [ARM entry and PUP loops](../firmware/handset/resident_start.S)
and [ESP32 bridge](../firmware/dct3_service/resident_protocol.h) handle
timing. Linux and Windows send complete commands rather than clock edges.

### HPI setup

The early MAD2 profile maps DSP word `0x0800` to MCU byte address
`0x10000`. Later boards map it to `0x11000`. On the 5110 the DSP program
uses single transfers and releases COBBA reset through DSPGenOut5
(`0x20`). The later path uses multi-transfer mode and DSPGenOut4 (`0x10`).
The resident rejects incomplete mailboxes and an all-zero identity.
With the GNU C54x tools installed, `make check-dsp-source` assembles both
variants and compares every word with the linked big-endian RAM images.

### Internal RAM recovery

A valid BT2 frame followed by `RAM!` means the handset could receive
the service but failed to read back at least one word. Check power and
the SRAM connections. The loader cannot distinguish a failed memory
chip from a supply or chip-select fault.

The CLI can use the 4 KiB of shared RAM inside early MAD2 on the 5110,
5110i, 5130, 5190, 6110, 6130, 6150, 6190 and 8810. Select the actual
board. For example, to recover a 6150, run

```sh
dct3 id --model 6150 --port /dev/ttyUSB0 --internal-ram
dct3 backup --model 6150 --port /dev/ttyUSB0 --internal-ram -o dct3-output/6150-nor
dct3 audit --base dct3-output/6150-nor
dct3 eeprom backup --model 6150 --port /dev/ttyUSB0 --internal-ram -o dct3-output/6150-ee
dct3 eeprom check --model 6150 dct3-output/6150-ee
```

The ESP32 selects the built-in recovery BT2 for one start. During upload
BT2 uses the first 768 bytes and keeps the top 64 bytes free for its
stack. The [linker](../firmware/handset/api_reader.ld) places the service
at `0x10300` and limits it to 3,264 bytes. After handoff the stack grows
down from `0x10300`. EEPROM reads use the first 128 bytes at `0x10000`.
Byte stores repeat on both lanes of an API halfword, so the service
stores halfwords or whole words. The NOR reader computes a CRC over
flash directly, then reads the page again for transmission.

The DSP stays in reset because its program would use the same RAM.
The read services return `RS01 API1` in place of the COBBA response.
There is no handset binding, LCD, compression, custom BT2 or NOR writer.
The station also has a separate [EEPROM refresh](eeprom.md#internal-ram-refresh)
service that returns `RS01 APRF`. It can only rewrite matching bytes.

### Command timing and failed reads

The 5110, 6110, 6210 and 6250 use the slow link profile. The ESP32 sends a resident
command at 32/12/14 µs setup/low/high and allows 100 µs at turnaround.
The host selects 16/16/30 µs low/high/gap for reads and replies and
16/8/6 µs setup/low/high for write payloads. BT2 entry stays at 13/6/3 µs.
The 5110, 6110 and 6210 reported command bit errors at the shorter timing. The 6250 uses the same preset pending a bench test.

On a recoverable link error the host throws away the whole incomplete
segment, closes the resident and starts it again. It checks identity on
re-entry and allows two retries. The 5110, 6110, 6210 and 6250 use four pages per
segment on pass A and five on the reverse pass. Other physical profiles
use 24 and 25. A bad page never contributes to a completed capture.

### Resident payload timing

The ESP32 upload path (`v3 open`, BT2, loader images and the initial ROM
readback) stays at the fixed conservative `13/6/3` us setup/low/high timing.
Only after the `RESIDENT` handshake does the host send two station-local
settings: `pup timing <setup> <low> <high>` for write payloads and
`pup read <low> <high> <gap>` for resident replies. This keeps startup
negotiation independent of the bulk transfer rate.

For the resident write payload, data changes while the clock is low; the
low phase lasts `max(setup, low)` us, the rising edge latches the bit and the
clock stays high for `high` us. On the 5210 A1 / `008988C4` bench the
stable default is `setup=8, high=2` (`--pup-timing 8,1,2` in the CLI, so
the effective low phase is 8 us). `setup=5` produced many line-settling
errors; `6/1/2` completed the patterned 64 KiB scratch writes but failed
one bit on the real 550000-sector batch, and `7/1/2` failed the same bit.
`8/1/2` completed the same sector. `high=1` left the next command shifted,
so the default clock-high time is 2 µs.

A released RX line can take longer to rise than the selected setup time.
With FCLK sensed low, the station holds the same bit for another 8 µs and
samples again. If RX has risen it waits 2 µs and checks both lines once
more before raising FCLK. A persistent mismatch stops the transfer before
the next latch edge. The station reports `first_bit` from zero, including
the 24-byte command header. Earlier stations reported the same index but
continued to the next 2 KiB payload boundary before reporting `bits`.

On an 8210 with Sharp `00B00048`, the final batch of a 320 KiB custom
program failed repeatedly at bit 47,354. The station sensed RX low on bit
2 of byte `0x05` at `0x20C6B7`. The identical 39 batches passed in one
charger start with `--pup-timing 16,8,6` and LCD progress. This run used
the loader CRCs without a full readback. [Fast write recovery](native.md#fast-write-path)
can step down to this timing automatically.

Resident payload reads use separate low and high phases plus an inter-byte
gap (`v3 read`/`v3 readz` carry `L H G`). The 5210 accepted `4/4/4` for
compressed frames and `6/6/12` for raw pages (all-FF raw pages failed at
4 us and 5 us low phases but passed at 6 us), and `3/3/3` in
repeated 128 KiB compressed tests; `2/2/4`, `3/2/4` and `3/3/2` failed page
CRC. Reply words (`issue` echo, setup, address, frame
header and CRC) arrive through separate ARM `send_buffer` calls and need
more turnaround time: windows below 40 us produced word-boundary bit slips
in raw 64 KiB reads, so the 5210 host uses `6/6/40` (a 52 us high+gap+low
window) while unswept profiles keep the original `16/16/30`. The host keeps reply
timing separate from the page payload timing, so a fast page stream does
not force a marginal gap on command replies.

`--pup-timing S,L,H`, `--read-timing L,H,G` and `--reply-timing L,H,G`
override the model defaults for bench work. CPU-cycle inline waits in the ESP32 IRAM replace the
timer-based `delayMicroseconds()` hot path, removing several microseconds
of call overhead per bit.

### VPP and CCONT supply

Each station writer enables the board’s programming supply for each erase
or program command and releases it before readback. The switch must work
with the display disabled.

- On the 5110, both NSE-1 CPU schematics (UP8R and UP8S, sheet 5) route
  MAD2 pin 7 to N201 or N202. That pin is MCUGenOut1. The writer sets
  bit 1 in the GENOUT latch at `0x20022`, leaves the other outputs alone
  and waits for the regulator to settle. The station reports this wiring
  in the RS01 handshake. A mismatched host and station stop before writing.
- On the 6110, the same output controls the NOR programming regulator and
  the flash WP# pin. The separate EEPROM write protection uses MCUGenIO3.
  See the [UP8T CPU circuit, sheet 5](https://archive.org/download/nokia-b78577/sysa3.pdf#page=5).
- On the 6150, MCUGenOut1 controls the regulator and flash WP#.
  The programming supply passes through connector X300 on pins 12 and
  13. Fit the matching UI assembly before attempting a NOR write. The
  SRAM uses VBB separately. See the [NSM-1 system description, pp. 3-45–46](https://electronicsandbooks.com/edt/manual/Hardware/N/Nokia/Phone/6150/03sys%20%5B92%5D.pdf#page=46),
  [UG3 CPU and connector sheets 5 and 10](https://archive.org/download/nokia-1318af/ug3a3.pdf#page=10)
  and [UE4 UI circuit](https://archive.org/download/nokia-1318af/ue4uifa3.pdf#page=1).
  The 6150 NOR supply control still needs a physical write test.
- The 6210 and 6250 Business profiles use CTRL2 bits 0 and 5. The 6210
  has a physical write test. The 6250 setting still needs a bench check.
- The remaining station builds use CTRL3 bit 0. The 3210 needs an external
  programming supply. This cable has none. The 7110 and detected dual-flash
  configurations are also read-only.

The CCONT setup is separate from the VPP gate and now shares one loader
implementation. The 8210/8250 NSM-3 family uses `Ramp56` (register 6 =
`0x56`); the 5210/3610/2100 family uses `Ramp54` (register 6 = `0x54`,
with CCONT registers 0 and 1 initialized first). Both read the low nibble
of `20000`: values 1 and 3 select CCONT register 03 value `0A`; other
values select `0C`, `0D` and `0E` with watchdog-serviced waits. The two
values differ only in register 6 bit 1 (`0x56 = 0x54 | 0x02`). Both settle
the supply before NOR mutation and after each erase/program operation.
The station passes the selected ramp in the RS01 board-option word and
reads the returned CCONT report for both values. The 8210/8250 and 5210
paths are physically write-tested on their respective handsets. The 3310 Split panel uses CTRL3. The current
source-built station completed a paired full compressed backup and full fast
write-back on that handset: the two backup reads matched, all 88 write batches
passed loader CRCs, and a compressed full readback matched the backup. A
one-page compressed read with LCD progress enabled also completed; the host
does not record optical output from the LCD or lights.

On the 8210, a full restore passed loader CRCs and full readback. On the
5210, a provisioned v5.40 full image passed all 169 batch CRCs and the phone
booted. A raw full readback after boot completed all 1,024 pages and found
its first difference at `599BC1`, within the settings area. The phone had been
booted before this readback, so that difference is consistent with normal
startup changing settings. The bytes before that address matched the prepared
image, including the program region. The post-boot image was not byte-identical
to the prepared image.

Resident read commands now use wider header phases and an 8-second response
window. Timeout reports include the operation, address/value, wait limit,
pin state and send-error count. The host restarts a failed read segment and
retries it at most twice, discarding any partial segment evidence. In fast mode a missing or damaged reply can restart the current sector
from its first batch. A valid negative [loader status](../firmware/handset/nor_status.h)
stops the write. A stop request waits for the active sector to finish and
cannot start a retry. No analogue waveform was captured. Rail stability and
signal integrity remain separate measurements.

### Display coverage

The first successful page can illuminate the phone. RS01 releases the
lights after that initial transfer and leaves the LCD running. The RAM
code never needs a timer interrupt for display updates. A bounded
GENSIO wait prevents a missing panel from blocking the transfer.
`--no-lcd` disables both display and illumination.

| Observed output in the virtual cable | Profiles |
|---|---|
| LCD and keypad light signals | 2100, 3310, 3315, 3330, 3350, 3410, 3610, 5110, 5110i, 5130, 5190, 5210, 5510, 6110, 6130, 6150, 6190, 8210 |
| Keypad signal alone | 6210, 6250, 8250, 8290, 8850, 8855, 8890 |
| LCD light signal alone | 8810 |
| Panel pixels only, COBBA illumination unimplemented | 3210, 7110 |

`make check-panels` reads random bytes on every profile with the panel
enabled and disabled. The emulator counts driven lines that rise after the
initial frame. This excludes already asserted reset signals. The GUI
holds the first observed light pulse for 600 ms to make it visible.
On the bench the operator saw LCD progress and lights on the 3310, 5110,
6210 and 8210. The 6110 LEDs were visible during a diagnostic read. The
cracked panel prevented a visual check of its display. The [handset ledger](../README.md#physical-handset-tests)
identifies the boards and chips. On the 8210 CTRL3 bit 1 drives the shared
light net. Direction B
has to change from `7E` to `7C` before the pin follows the latch.

BT2 skips the handset firmware's power-up code. On the 3310 (NHM-5,
ST M28W160T), the Split panel needs these CTRL I/O and GENSIO settings
before the first frame.

```text
70=00  71=02  72=A0  73=63 | (old & 0C)
B0=FF  B1=FD  B2=5F  B3=00  AF=60  6F=04
EF=00  AD=CF  ED=20  AE=20  EE=80
```

Bits 2 and 3 of `0x20073` select the NOR address lines. Split panel
initialisation preserves both. In the D3FP emulator, the 4 MiB reader
and writer change `0x2F` to `0x23` before drawing. The LCD then writes
`0x63`. Writing the fixed 2 MiB value `0x6B` here would mirror the
lower 2 MiB at `0x400000`. The resident reader on a phone copies each
page to SRAM and restores the saved mux before updating the display.

The Split panel waits for GENSIO write-ready (status bit 0) and sets
`CFG` once per frame before the home command and pixel data. GENSIO
`CFG` is `0x25` for Split/Wide/Mirror96/Navi panels and `0x21` for
Classic/Gen84/Business/Rom4/Mirror84. Legacy uses `0x25` on its `0x28`
port. The other boards still need independent hardware checks.

## Compressed transfer extension

The ESP32 station advertises `xfer=1` in the `RESIDENT` greeting and keeps
the low 64 KiB alias for its code, stack and ordinary raw RS01 commands.
The host prefers compression in both directions for NOR transfers.
A healthy 6150 has a 128 KiB profile and can use the upper bank. When
the external SRAM is faulty, `--internal-ram` recovery uses raw reads.
For a normal loader the host sends
`v3 setup <busc> <ram-kib> <config>` before the first compressed transfer.
The station sends `SETUP` (`0x53555450`) to the handset.

1. Apply the board profile’s configuration byte (`61` or `65`) at `0x40002`.
2. Write the BusC word at `0x40000` and check the readback.
3. Write different words to `0x10A000`, `0x11A000` and `0x11FF00`. Read
   them back, invert the patterns and repeat.

The first two addresses differ only in A16. On a 64 KiB device they can
address the same word. Probing several offsets in the upper bank alone
cannot detect this. The [probe](../firmware/handset/xfer_ram.h) uses
scratch space clear of live code and the stack in either mapping.

A failed probe returns a status in the `SETUP` reply and leaves the
resident ready for raw commands. The host reopens the session if the
wire exchange failed. The 5110, 5110i and 6110 profiles select raw RS01
because they have 64 KiB of RAM. See the [6110 system module, page 43](https://archive.org/download/nokia-b78577/03sys.pdf#page=43).
`--busc` and `--ram-kib` override the profile for diagnostics. A larger
size override still has to pass the probe. On the bench 6110, a 128 KiB
override returned status 3. The same session fell back to raw reads and
all four requested pages matched the backup.

For each read the station waits up to eight seconds for the ARM reply.
The host allows twelve seconds for the page header because the station
must also clock out the data and check the CRC before sending the header.
An explicit failure ends the wait immediately.

The high-SRAM map is fixed and fits in the 64 KiB above the low alias:

| CPU address | Use |
| --- | --- |
| `0x110000`–`0x1167FF` | bounded decompressed packet / read frame |
| `0x116800`–`0x11CFFF` | bounded framed write input (max `28 + 24784` bytes) |
| `0x11D000`–`0x11EFFF` | 4096-entry LZ4 hash table for page compression |
| `0x11FF00` | BusC/SRAM probe scratch |

`READX` (`0x52445831`) reads and stages one 4 KiB page, builds the `C3B1` /
`C3Z1` frame, compresses with LZ4 when smaller and sends the frame. `BATCHX`
(`0x43334258`) receives a bounded frame into `0x116800`, checks prefix,
magic, codec, both lengths and both CRCs, decompresses raw when needed into
`0x110000`, and only then calls the existing writer's `execute_job`. The
writer's per-word checks and mandatory `after_crc` block verification remain
the flash safety boundary. Malformed frames are rejected before any NOR
operation; the bridge aborts the resident session and the host can retry
from the sector's first batch as for raw writes.

The frame format and shared C codec are in
[`xfer_codec.h`](../firmware/handset/xfer_codec.h). Raw `READ` and `BATCH`
remain unchanged, so older host/station combinations and 64 KiB models keep
working.

The CCONT helper and the non-Split LCD helpers follow the stock GENSIO phase
discipline: wait for transaction-ready (status bit 1) before changing `CFG`,
and wait for both write/transaction-ready before each byte phase. Under
stock BusC these waits are required; changing `CFG` while an LCD transaction
was still finishing or issuing the CCONT data byte before its command phase
completed could leave the 49-second CCONT watchdog load ineffective after
an LCD update. The Split (3310-class) display path instead matches its
stock firmware: one `CFG` write starts each frame and command/data bytes
poll only write-ready bit 0.
