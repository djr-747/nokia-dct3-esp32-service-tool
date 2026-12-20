# DSP/FBUS transfer evaluation

The resident uses PUP for flash transfers. The DSP experiment measures
FBUS throughput separately. Flash operations use per-block CRC checks
and can read back the complete image.

## Emulator AccIF measurement

`tests/integration/dsp.sh` (private emulator fixtures) runs a C54x worker
uploaded through the HPI window. The worker exchanges a 4096-byte page as
16 stop-and-wait FBUS frames of 256 payload bytes through DSP serial ports
`0x34`/`0x35` and the shared HPI mailbox. The test verifies every frame's
paired XOR checksums and compares the reconstructed page with the
independent fixture.

Recorded modeled results (13 MHz RTC domain, excluding initial sync and
host USB):

| Direction | Payload | Time | Rate |
| --- | --- | --- | --- |
| DSP -> host | 4096 bytes | 402.987 ms | 9.926 KiB/s |
| Host -> DSP | 4096 bytes | 407.515 ms | 9.816 KiB/s |

## Comparison with PUP/RS01 on the physical 8210

The verified two-read physical backup of 2 MiB completed at roughly
9.7 KiB/s per pass (512 pages in about 210 s, including PUP framing and
ESP32 USB round trips). Full programming is dominated by flash erase,
program and readback times rather than the wire.

The modeled DSP/FBUS AccIF throughput is therefore essentially equal to
the current PUP read rate at 115200 baud. It does not yet demonstrate a
reliable speedup for bulk transfers, and physical pad routing, timing and
DSP serial baud limits still need hardware verification. FBUS at 115200
8N1 remains useful for low-latency service/identity commands, while the
HPI DSP program is used for COBBA identity reads.

## HPI DSP COBBA reader

`firmware/handset/cobba_identity.asm` is embedded in the resident loader.
It performs the loader COBBA setup (port 0, port `0x0C`, the reg13
multi-transfer handshake, reg15 chip-ID read and firmware COBBA init),
selects the identity bank and reads regs 5/6 into DSP `0xFE0..0xFED`.
On the physical 8210 A1 this returned the same COBBA value on repeated reads
with idle lines afterwards. On the physical 5210 A1 (`008988C4`, v5.40)
the same HPI DSP reader returned its COBBA value in charger mode with
charger, MBUS, FCLK and service lines returning idle after one start.

## Early MAD2

The 5110 NSE-1 v5.04 returned ASIC `23` and flash ID `00898892`. The
DSP upload runs in the lower HPI window. DSP word `0800` maps to MCU
address `10000`, so the branch at DSP `0F00` goes to MCU `10E00`.

With single transfers and the later reset mask the DSP wrote both
completion markers but COBBA registers read zero. Driving DSPGenOut5
(port `0C`, mask `20`) released COBBA reset. Three charger starts gave
the same nonzero identity. The station allows the early service up to
1.8 seconds after upload. A shorter deadline can expire during startup.

The 3210 uses the later HPI window. The DSP ROM family alone does not
select the handset's reset pin or RAM mapping.
