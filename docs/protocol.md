# MAD2 programming on this NSM-3

These are observations from the connected 8210. Times are relative to the
ESP32 relay command, so they include relay travel and charger rise time.
The GPIO trace is digital and sampled in software. It cannot measure analogue
voltage or resolve every transition in the bulk transfer. Raw phone captures
and longer bench logs are kept outside the source repository.

## Distinguishing ROM responses from noise

The ESP32 starts with GPIO21 low, MBUS and data released and the GPIO18
bias disabled. It requires all three service nodes at digital zero for a
new transaction. The GPIO25 output and GPIO27 input share one red node.
Its readback only verifies the clock. GPIO19 is a separate input and the
handset sends its ACK there while both FBUS lines are released. A trace
line `T t p` gives microseconds and `p = 4 × clock + 2 × phone_TX + phone_RX`.
Open the [interactive timing view](handshake.html) to compare the two
length requests with a shared cursor.

| Test | Measured observation | Inference |
|---|---|---|
| Hold MBUS low | GPIO19 falls at 100,054 µs, then GPIO18 changes 18,600 µs later | Candidate ROM ACK followed by timeout |
| Send sync | The second interval falls to 1,276 µs | The ROM saw a clock sequence |
| Send length zero | No acceptance | Negative control |
| Send length 956 | ACK at 99,672 µs, acceptance at 100,202 µs | The ROM decoded the wire length |
| Adjusted BT2 | Dummy bytes 00 FF 00, checksummed ID frame | Secondary RAM execution |
| Independent map | Reversible word differences and Intel CFI | Physical flash mapping and capacity |

## Entry and RAM upload

1. Hold MBUS low for 2 ms before applying the charger. Watch for phone TX
   high for at least 1 ms, then falling between 25 and 205 ms. Trigger on
   that edge. Successful cold starts varied, including ACKs near 75 ms.
2. Sink GPIO18 and enable the weak bias. After 25 µs release MBUS for
   32 µs, hold it low for 32 µs, then release for 65 µs. Send byte length
   `03 BC`, high byte first and each byte **least significant bit first**.
   For each bit set the data, wait 13 µs, check data and released clock,
   pull clock low for 6 µs and release for 3 µs. These are software delays.
   The measured edge interval also includes loop overhead. Check GPIO19
   for length acceptance, allowing 100 µs after the sixteenth clock.
3. Wait 100 µs and send the 956-byte source-built BT2 stage from
   `firmware/handset/bt2.S`. `native/pack.cpp` pads the assembled Thumb
   image and adds the zero-sum big-endian word trailer. The family bridge
   selects the prebuilt `0x61` or `0x65` variant from the handset profile.
   BT2 clears `0x20072` and writes that profile byte to `0x40002` before
   reading flash. It samples the first two array bytes for the reply and
   reads the JEDEC ID in identifier mode. An erased or damaged header
   cannot select the bus configuration. Frame fields and uploaded words
   use big-endian byte order.
4. Wait for TX low, wait 2,900 µs and clock one byte. Wait for TX high
   and 500 µs before the second byte, TX low and 100 µs before the third.
   Expect `00 FF 00`. On TX high wait 100 µs and receive the information
   frame with a requested 15 µs half-period.
5. Read the marker `90`, ASIC byte and two raw flash-header bytes.
   The original Intel 8210 returned `90 A1 20 65`. The Sharp 8210 with an
   erased first sector returned `90 A1 FF FF`. The frame has a 36-byte
   fixed portion including that prefix, a NUL-terminated MCU version
   string, two four-byte chip IDs and one check byte. The sum of every
   byte after `90` modulo 256 must equal `FF`. The built-in BT2 sends
   46 to 109 bytes. The decoder accepts legacy frames up to 146 bytes.
6. For RS01, BT2 writes `0x60` to `0x40002` for the low-RAM alias. The
   station sends the profile's full 32-bit BusC word, most significant
   byte first. BT2 writes it to `0x40000` and verifies the readback before
   loading the resident. For example, the 8210 uses `59 0F 65 20`.
   Send the 16-bit byte length (RAM body size plus four), the word-aligned
   body, its two's-complement BE16 word sum and one zero dummy word. BT2
   checks each word immediately after storing it. If RAM readback fails,
   it drains the upload, checks the wire sum and trailer, then sends
   `52 41 4D 21` (`RAM!`) and parks. An invalid sum or trailer parks
   without a reply. The normal service loads at zero and enters ARM at
   `0x20`. The [internal RAM service](resident.md#internal-ram-recovery)
   loads at `0x10300` and enters ARM at `0x10320`.
   The [ARM transmit routine](../firmware/handset/pup_tx.inc) watches bit 6
   at `0x20019`, writes data in bit 7 and drains `0x2001a` after each byte.

### MCU version string

After leaving JEDEC ID mode, BT2 reads a big-endian 32-bit address from
`0x20003C`. That address points to an aligned word containing the address
of the MCU text. On the restored 8210 #1 the chain is
`0x20003C → 0x20021C → 0x2001FC`. Earlier releases can store both words
much farther into flash. The host extracts the product and version from
the text. It keeps the selected hardware profile even on a cross-flash.

BT2 checks both addresses before use. The slot and the entire 64-byte
text window must fit between `0x200040` and the end of the common flash
range for the selected BusC byte. The exclusive limit is `0x300000` for
`0x61` and `0x400000` for `0x65`. On `0x65` boards BT2 temporarily maps
A20 for slots above the first MiB and restores the mux before sync.
The string must start with `V` and contain only printable ASCII or CR/LF.
The NUL must occur within 64 bytes, leaving at most 63 text bytes.
An invalid pointer, erased content or missing terminator produces an empty
field. Flash identification and the resident HPI read continue in that case.

### Emulator cable

The D3FP/1 virtual cable has a different ROM handoff. Its build of the
same assembly includes the required `DCT3` tag at offset two, receives
the three dummy bytes through PUP DATA and signals end of frame with
`0xC7`. D3FP LOAD starts at the length and can carry a writer batch
alongside the algorithm. Compressed algorithms receive BusC in their
parameter area. Only the desktop emulator client includes these variants.
Hardware uses the timed sync and RS01 upload described above.

## 3310 source-built bootstrap and write qualification

On the bench 3310 NHM-5, the source-built image completed the ROM upload,
reported `ASIC A1`, header `2065` and JEDEC ID `00200090` (ST M28W160T),
then loaded the resident HPI routine and reported a COBBA ID (value withheld).
The read-only `dct3 id --model 3310 --power charger` operation completed
without a flash erase or program request. The resident entry word was
received and read back as `e321f0d3`, in big-endian order. This qualified the
identify path; other DCT3 profiles still need physical validation.

The current source-built station later completed a paired full compressed
backup on the same 3310. Both 512-page reads matched. A full fast write-back
used compressed writes with LCD progress enabled; all 88 loader batch CRCs
passed, and the compressed full readback matched the backup. A subsequent
one-page compressed read also completed with LCD progress enabled. The bridge
ended with charger and lines idle. No OS boot followed the write, and the host
does not capture the handset's optical LCD or keypad-light output.

A second run on the same bench unit using the 5210 profile reported ASIC A1,
header `2065`, flash ID `008988c4` (Intel 28F320C3-T), and a COBBA ID (value
withheld). Selecting the 2100 profile produced the same flash ID, then the
host stopped before resident startup because the 2100 catalogue row expects
2 MiB and this ID identifies a 4 MiB part. The selected profile does not
independently establish the handset model. This identify run was read-only;
later 5210 write and readback results are recorded in the validation status.

### Compatibility with kNok timing

kNok waits for the handset to signal readiness with the clock low.
It sends three zero bytes, waits for the acknowledgement transitions and
then clocks in the variable-length ID. The last byte checks the frame sum.
Reading at the wrong phase can lose the first byte even when the ROM has
accepted the upload.

On 8210 #2 the compatible read sequence returned a 77-byte frame with
ASIC `A1`, header `2065` and flash ID `008988C2`. The project BT2 returned
the same values. The [Sharp 8210](sharp-lh28f160bve.md) also responded
with its first flash sector erased. The project BT2 uses board settings
at startup so corrupt vectors cannot change its initial bus configuration.
The station selects its built-in BT2 again on `off`.

## Geometry and the misleading first dumps

The x16 chip returns `QRY`, command set 3, capacity exponent 21,
interface 1 and two CFI regions. The Intel [C3 flash datasheet](https://media.digikey.com/pdf/Data%20Sheets/Intel%20PDFs/28F160C3%2C320C3%2C640C3%2C800C3%20%28x16%29.pdf)
describes the corresponding block regions. All public addresses in this project are **CPU byte addresses**.

| Inclusive CPU range | Raw file offsets | Organisation |
|---|---|---|
| `200000–3EFFFF` | `000000–1EFFFF` | 31 × 64 KiB main blocks |
| `3F0000–3FFFFF` | `1F0000–1FFFFF` | 8 × 8 KiB parameter blocks |

On this image the MCU starts at `200000`, the PPM at `340000` and the
EEPROM area at `3D0000`. The last 192 KiB therefore include two main blocks
and eight small top blocks. A 4 KiB transfer page is never an erase block.

On the tested 8210, MCUAd20 maps to flash word-address A19. After BT2,
`0x20073` read `2F`.
All three upper-bank test words mirrored the lower bank. Clearing only
bit 2 to give `2B` exposed independent data. Two toggles reproduced the
effect, with the lower words constant. The [MAP1 program](../firmware/handset/map.S)
restores the register and reads CFI with `98` then `FF` for array mode.
DR32 and the writer clear the bit, check it and restore the original byte.
An earlier hypothesis about bit 5 of `0x20072` failed on the real unit.

## MBUS service handshake

The service command path uses MBUS framing on the same pins as the legacy
tools. A normal MBUS prologue sends `64/01` (enable extended commands)
before `64/02` (enable service mode); either reply advertises the
security-record selector at payload offset 5 (`0x4F`, `0x57`, `0x7E` or
`0x75`). The FBUS path negotiates the same selector in its enable reply.
Security-record writes carry that selector and the reply-status check;
selectors `0x4F`, `0x57` and `0x7E` use the ten-slot `BA` pair suffix
with the canonical ROM6 SIMlock-2 record, while `0x75` uses the single
`BA` frame with trailing `FF` and a trailing `FF` on `B6`. Older `0x4F` firmware can use direct command `67` for the
IMEI if `B6` is rejected or does not commit. Expanded `service --read`
queries are best-effort optional commands after the normal identity
exchange. The [native guide](native.md#service-command-behavior) lists the
decoded fields and selector-specific order.

## Reader and USB protocol

[DR32](../firmware/handset/reader.S) accepts page-aligned start and exclusive
end words at offsets 4 and 8. It returns `DR32` and repeated BE32 address,
4,096 bytes, BE32 CRC-32 (reflected `EDB88320`, zlib convention).
[Tests at 3–6 µs] produced bad signatures or CRC. Passing settings were
10/20 µs and 9/18 µs for read half-period and
extra per-byte delay. A 26 s ESP timer bounds each acquisition.

The USB console is 921600 8N1. Send ASCII lines with LF. The `caps`
reply includes a protocol revision for compatibility with existing hosts.
Both bridge roles support DCT3 handsets only. Each successful
service command ends with `DONE gpio21=0 rest=0`. Read the exact binary
length after a `PAGE` line before searching for another LF.

RS01 adds `v3` one-start commands for the resident service: `v3 setup`,
`v3 read`/`v3 readz`, `v3 bind`, `v3 job`/`v3 jobz`, `v3 cobba`, and
`v3 close` / `v3 close powerdown`. The `powerdown` close sends the resident
`POWE` opcode (`0x504f5745`), which replies and writes CCONT register 5 as
0 for a clean power-off (the CTSI/ASIC watchdog is not written with zero,
which resets the MAD). `setup` passes the profile's BusC word, SRAM capacity and
boot configuration byte; `readz`/`jobz` use the `C3Z1` framed LZ4/raw
transfer format described in [resident.md](resident.md) and
[`xfer_codec.h`](../firmware/handset/xfer_codec.h). Raw `PAGE` and `C3B1`
operations remain the fallback and the safety contract. The packet checks
are implemented in [restore.cpp](../native/restore.cpp) and the handset
writer.

The station reports `a21inv=1` in the `RESIDENT` line when the board
inverts flash address line A21. It also sets bit 31 in the NOR resident
configuration word at offset 4. Before a NOR write the host compares this
flag with its own board profile. An older station that omits the field
can only write a direct-mapped board. See the [sector maps](flash-catalogue.md#four-mib-address-maps).

A completed physical RS01 read uses the `DCT3-READ/4` audit format. Its
header includes the number of pages per segment. A `REOPEN` row records
the new ROM ACK time, loader ready time and sequence number after a
failed segment. Audit rejects a gap or duplicate page and verifies the
CRC and SHA-256 of each page as well as the digest of the whole capture.
Older `/2` and `/3` captures remain readable.

For an external EEPROM, `v3 open MODEL POWER eeread` selects the serial
reader. A station also accepts `eerestore`. Each `v3 eeget OFFSET` requests
the next 128 bytes. `EEPAGE` carries the offset and CRC before the data.
For restore, `v3 eestore BYTES SHA256` requires two matching complete
passes. The host waits for `EESEND`, sends the whole image and checks the
offset and CRC in each `EEOK` reply. A final read verifies the entire chip.
See [external EEPROM](eeprom.md) for the backup format and record layouts.

| Request | Response |
|---|---|
| `status`, `off` | `STATE` with time, GPIO21 and line levels |
| `pulse 4000` | `STATE on` then `STATE timeout`, 100–10,000 ms allowed |
| `pup timing S L H` | Set resident payload write timing after the loader is entered |
| `pup read L H G` | Set resident reply/read timing after the loader is entered |
| `probe 7 956 13 6 3 [response-ms]` | Source-built handshake trace; response wait defaults to 5 ms and accepts 1..100 ms |
| `probe 9 956 13 6 3 [response-ms]` | TX-low ready edge then raw info-frame trace for a caller-supplied legacy loader; defaults to 1,500 ms and samples at 30 µs with the clock high |
| `probe 10 956 13 6 3 [response-ms]` | Clock `00 FF`, then read the remaining raw reply without waiting for a TX-low edge |
| `probe 11 956 13 6 3 [response-ms]` | kNok legacy sequence: wait for TX high with FCLK low, then immediately read 155 bytes sampling while FCLK is high |
| `probe 12 956 13 6 3 [response-ms [legacy-read-half-us]]` | Send the three kNok startup zero bytes with alternating low-clock ACK waits, then read the variable-length identity frame; read half-period defaults to 30 µs and the final checksum bit is sampled at 2 µs |
| `probe 13 956 13 6 3 [response-ms]` | Wait 2.9 ms, send three startup zero bytes without ACK waits, then read the identity stream |
| `map` | `BOOT` then `MAP` with CRC32 and 232 bytes encoded in hex |
| `read 200000 24 10 20` | `BOOT`, `ALGO`, then `PAGE address crc us` and raw data per page |

Probe modes are 0 free start, 1 hold, 2 sync, 3 clock length with no
data bias, 4 drive length, 5 upload the source-built body only, 6 normal
source-built BT2 and dummy cycles, 7 legacy trace timing, and 8 with a
4 ms post-upload wait. Modes 11 and 12 use the kNok ready level and reply-read
phase for a caller-supplied legacy BT2 image; mode 12 sends the three startup
bytes with ACK waits. Its final optional argument sets the read clock
half-period from 2 to 100 µs. The final checksum bit is sampled at 2 µs.
Mode 13 omits the ACK waits for comparison.
The trace captures the initial transitions. Bulk transfer uses counters
and checksums to avoid perturbing the clock. Scripts require matching
signatures, IDs, addresses, lengths and checksums, and verify the relay
and bus return to rest. The handset writer validates each C3B1 packet before execution.
