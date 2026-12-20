#!/usr/bin/env bash
# Standalone, private ROM6 integration test. Only opens newly allocated PTYs.
# The ARM diagnostic boots from a disposable FUBU. Never send it to hardware.
set -euo pipefail
umask 077
root=$(cd "$(dirname "$0")/../.." && pwd)
emu=$(cd "${DCT3_EMU:-$root/../nokia-dct3-emu}" && pwd)
cd "$emu"
if [[ ${1:-} != --bounded ]]; then
  mkdir -p "$emu/tmp"
  exec tools/safe_run.sh --kind run --runtime 10m -- env DCT3_EMU="$emu" TMPDIR="$emu/tmp" \
    bash "$root/tests/integration/dsp.sh" --bounded "$@"
fi
shift
[[ $# == 0 ]] || exit 2
# The outer make in the service-tool checkout is expected. Exclude
# competing builders and traces in the emulator checkout itself.
for pid in $(pgrep -x 'dct3_boot_trace|make|gmake' || :); do
  case $(readlink "/proc/$pid/cwd" || :) in
    "$emu"|"$emu"/*) echo 'Run this test in an idle emulator checkout' >&2; exit 2 ;;
  esac
done
src="$root/tests/integration/dsp"
bin="$emu/build/dct3_boot_trace"
rom="$emu/build/rom6_full_stitched.bin"
stock="$emu/firmware/8210/NSM-3/v5.31/Nokia 8210 NSM-3 v5.31 A.fls"
test -x "$bin" && test -r "$rom" && test -r "$stock" || exit 2
d=$(mktemp -d "$emu/tmp/dct3-accif.XXXXXXXX")
echo "Private AccIF test in $d"
export TMPDIR="$d"
ulimit -c 0
g++ -std=c++20 -Wall -Wextra -Werror -O2 "$src/peer.cpp" -lutil -o "$d/peer"
tic54x-as "$src/accif.asm" -o "$d/accif.o"
tic54x-objcopy -O binary -j .text "$d/accif.o" "$d/accif.le16"
dd if="$d/accif.le16" of="$d/accif.be16" conv=swab status=none
size=$(stat -c %s "$d/accif.be16")
(( size > 0 && size <= 512 && size%2 == 0 ))
dd if=/dev/urandom of="$d/fixture.bin" bs=4096 count=1 status=none
for image in bare worker upload; do
  defs=()
  if [[ $image != bare ]]; then defs=(--defsym LOAD_ACCIF=1 --defsym TEST_PAGE=1); fi
  if [[ $image == upload ]]; then defs+=(--defsym TEST_UPLOAD=1); fi
  arm-none-eabi-as -I"$d" -EB -mcpu=arm7tdmi "${defs[@]}" "$src/bare.S" -o "$d/$image.o"
  arm-none-eabi-objcopy -j .text -O binary "$d/$image.o" "$d/$image.fls"
  test "$(stat -c %s "$d/$image.fls")" = 2097152
done
{
  git rev-parse HEAD
  git status --short | head -c 50000
  sha256sum "$bin" "$rom" "$stock" "$src/"{peer.cpp,accif.asm,bare.S} \
            "$d/"{fixture.bin,bare.fls,worker.fls,upload.fls,accif.be16,peer}
} > "$d/provenance"
run_case() {
  local name=$1 fw=$2 limit=$3
  shift 3
  local args=(env -i "PATH=$PATH" "TMPDIR=$d" "HOME=$HOME" LC_ALL=C FUBU=1 MODEL=8210
    FLASHASIC=A1 FLASHCHIP=008988C2 SPINLIMIT=27000000 "SIM_OUT=$d/$name.sim" "LCDOUT=$d/$name.pgm"
    DSP54_PRIVATE_OBS=1 DSP54_COSIM=1 DSP54_LOG=1 "DSP54_IMAGE=$rom"
    DSP54_RATIO_NUM=7 DSP54_RATIO_DEN=2 MDILOG=1 DSP54_PORTLEDGER_HOST=0,150000000
    DSP54_PORTLEDGER_PORTS=34,35 RAMWATCH=0x100000 RAMWATCHLEN=48 RAMWATCHCAP=160
    "$@" "$d/peer" "$bin" "$fw" "$limit")
  printf '%q ' "${args[@]}" >>"$d/provenance"
  echo >>"$d/provenance"
  "${args[@]}" 2>&1 | LC_ALL=C grep -aE '\[(wire|ramw|fubu|dspb|fbus-bridge)\]|\[dsp54\] ([@]|DSP[Rr]|loader|HINT|PORTLEDGER dir=[RW] pa=3[45] |RELEASE|.*pa=0x3[45])|\[mdi\].*op=(8E|05) |^  (steps|resets)|error' \
    | tools/cap.sh -m 8 "$d/$name.log" -- cat
  grep -qF '[fubu] 8210  2097152 bytes  ASIC A1 (selected)  NOR 008988C2 (selected)' "$d/$name.log"
  grep -qF 'DSP backend = C54x' "$d/$name.log"
  grep -qF '115200 8N1' "$d/$name.log"
  printf '%-9s ' "$name"
  grep -F '[wire] done' "$d/$name.log"
}
count() { grep -cF "$2" "$d/$1.log" || :; }
run_case stock "$stock" 25000000
grep -qF 'rcv op=8E len=13' "$d/stock.log"
grep -qF 'frame dest=0c src=00 type=d2' "$d/stock.log"
run_case bare "$d/bare.fls" 25000000
grep -qF 'done sent=10 bytes=0 good=0' "$d/bare.log"
test "$(count bare 'PORTR pa=0x35')" = 0
test "$(count bare 'rcv op=8E ')" = 0
run_case mailbox "$d/worker.fls" 16000000 BREAK_SECOND_XOR=1
test "$(count mailbox 'HINT->IRQ4 #')" = 10
test "$(count mailbox 'PORTR pa=0x35')" = 80
test "$(count mailbox 'PORTW pa=0x34')" = 45
grep -qF '[0010001B] 00 -> 01' "$d/mailbox.log"
run_case page "$d/worker.fls" 8000000 PAGE_XFER=1
run_case upload "$d/upload.fls" 8000000 PAGE_UPLOAD=1
# Model RTC is 13 MHz. PORTR observes completion of the first word and
# PORTW starts the final word. Add one shift interval for each boundary.
for side in page upload; do
  test "$(count "$side" 'HINT->IRQ4 #')" = 16
  grep -F '[wire] PASS' "$d/$side.log"
  awk -v side="$side" '
  /PORTLEDGER dir=[RW] pa=3[45] / && match($0,/rtc=[0-9]+/) {
    ticks=substr($0,RSTART+4,RLENGTH-4)+0
    if ($0 ~ /dir=R pa=35/) { if (!rx++) first=ticks } else { tx++; last=ticks }
  }
  END {
    if (rx!=(side=="page"?128:2128) || tx!=(side=="page"?2128:80) || last<=first) exit 1
    seconds=(last-first+2*2257)/13000000
    printf "Emulated, from first request to final response, excluding sync: %.6f s, %.3f KiB/s\n", seconds, 4/seconds
  }' "$d/$side.log"
done
echo "PASS $size-byte DSP worker, stock and reset controls, corrupt frame, 16 independent chunks"
