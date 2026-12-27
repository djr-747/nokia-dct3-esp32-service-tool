#!/usr/bin/env bash
# Exercise our own MBUS and FBUS service code against the development
# emulator's PTY bridge. Uses only a generated provisioned image; never
# touches a physical handset.
set -euo pipefail
umask 077
root=$(cd "$(dirname "$0")/../.." && pwd)
emu=$(cd "${DCT3_EMU:-$root/../nokia-dct3-emu}" && pwd)
dct3="$root/dist/linux/dct3"
test_emu="$root/build/native/test-service-emu"
image="$emu/firmware/8210/NSM-3/v5.31/Nokia 8210 NSM-3 v5.31 A (EEPROM).fls"
virgin="$emu/firmware/8210/NSM-3/nvram/8210 virgin eeprom 003D0000.fls"
image3350="$emu/firmware/3350/NHM-9/v5.22/Nokia 3350 NHM-9 v5.22 A (virgin EEPROM).fls"
virgin3350="$emu/firmware/3350/NHM-9/nvram/3350 virgin eeprom 005F0000.fls"
image5210="$emu/firmware/5210/NSM-5/v5.40/Nokia 5210 NSM-5 v5.40 A (EEPROM).fls"
virgin5210="$emu/firmware/5210/NSM-5/nvram/factory-default.bin"
test -x "$dct3" && test -x "$test_emu" && test -r "$image" && test -r "$virgin" &&
  test -r "$image3350" && test -r "$virgin3350" && test -r "$image5210" &&
  test -r "$virgin5210" || {
  echo "Run 'make check-service' to build the required tools." >&2
  exit 2
}

d=$(mktemp -d "${TMPDIR:-/tmp}/dct3-service.XXXXXXXX")
cleanup() {
  if [ -n "${pid:-}" ] && kill -0 "$pid" 2>/dev/null; then
    kill "$pid" 2>/dev/null || true
    wait "$pid" 2>/dev/null || true
  fi
  if [ "${KEEP:-0}" = 1 ]; then echo "Kept $d"; else rm -rf "$d"; fi
}
trap cleanup EXIT
# A service test uses disposable handsets. Keep all SIM changes inside the
# test directory and never connect a virtual handset to an external link.
export GSM_LINK=0

"$dct3" split --model 8210 -o "$d/split" "$image" >/dev/null
"$dct3" provision --model 8210 \
  --mcu "$d/split/mcu-200000.bin" --ppm "$d/split/ppm-340000.bin" \
  --eeprom "$virgin" --imei 490154208210015 --cobba 00821042 \
  -o "$d/provisioned.fls" >/dev/null
"$dct3" split --model 3350 -o "$d/split3350" "$image3350" >/dev/null
"$dct3" provision --model 3350 \
  --mcu "$d/split3350/mcu-200000.bin" --ppm "$d/split3350/ppm-470000.bin" \
  --eeprom "$virgin3350" --imei 490154203350014 --cobba 00335042 \
  -o "$d/provisioned3350.fls" >/dev/null
"$dct3" split --model 5210 -o "$d/split5210" "$image5210" >/dev/null
"$dct3" provision --model 5210 \
  --mcu "$d/split5210/mcu-200000.bin" --ppm "$d/split5210/ppm-490000.bin" \
  --eeprom "$virgin5210" --imei 490154205210018 --cobba 00521042 \
  --serial MP5210A01 --seccode 12345 -o "$d/provisioned5210.fls" >/dev/null

wait_pty() {
  local log=$1 pattern=$2 pts=""
  for _ in $(seq 1 200); do
    pts=$(grep -o "$pattern" "$log" 2>/dev/null | head -1 || true)
    [ -n "$pts" ] && { echo "$pts"; return 0; }
    sleep 0.05
  done
  return 1
}

# These identity checks terminate each disposable VM as soon as the client
# exits. A UI reset would still be saving then. The separate station test
# holds the connection through the delayed save and both backup passes.
echo "MBUS service sequence"
(
  cd "$emu"
  exec env SIM_OUT="$d/8210-mbus.swiccfs" ROM6_IDENTITY=0 \
    ./run fubu boot "FW=$d/provisioned.fls" MODEL=8210 MBUSPTY=1 \
    4000000000 >"$d/mbus.log" 2>&1
) &
pid=$!
pts=$(wait_pty "$d/mbus.log" 'Slave = /dev/pts/[0-9]*' | awk '{print $3}')
[ -n "$pts" ] || { cat "$d/mbus.log"; exit 1; }
sleep 5
out=$("$test_emu" "$pts" 8210 490154203310018 - simlock no-reset 2>&1)
echo "$out"
grep -q 'SERVICE OK  IMEI 490154203310018' <<<"$out"
kill "$pid" 2>/dev/null || true
wait "$pid" 2>/dev/null || true
unset pid

echo "FBUS service sequence"
(
  cd "$emu"
  exec env SIM_OUT="$d/8210-fbus.swiccfs" SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy GUIREALTIME=0 \
    ./run fubu gui "FW=$d/provisioned.fls" MODEL=8210 10000000000 \
      cosim=1 FBUSPTY=1 DSP54_COBBA_REG5=0x821 DSP54_COBBA_REG6=0x042 \
      >"$d/fbus.log" 2>&1
) &
pid=$!
pts=$(wait_pty "$d/fbus.log" 'peer=/dev/[^ ]*' | cut -d= -f2)
[ -n "$pts" ] || { cat "$d/fbus.log"; exit 1; }
sleep 10
out=$("$test_emu" --fbus "$pts" 8210 490154203310018 - simlock no-reset 2>&1)
echo "$out"
grep -q 'SERVICE OK  IMEI 490154203310018' <<<"$out"
kill "$pid" 2>/dev/null || true
wait "$pid" 2>/dev/null || true
unset pid

echo "3350 MBUS service write/verify"
(
  cd "$emu"
  exec env SIM_OUT="$d/3350.swiccfs" ROM6_IDENTITY=0 \
    ./run fubu boot "FW=$d/provisioned3350.fls" MODEL=3350 \
    MBUSPTY=1 DSP54_COSIM=1 DSP54_COBBA_REG5=0x335 DSP54_COBBA_REG6=0x042 200000000 \
    >"$d/3350.log" 2>&1
) &
pid=$!
pts=$(wait_pty "$d/3350.log" 'Slave = /dev/pts/[0-9]*' | awk '{print $3}')
[ -n "$pts" ] || { cat "$d/3350.log"; exit 1; }
sleep 10
out=$("$test_emu" "$pts" 3350 490154203310018 - simlock no-reset 2>&1)
echo "$out"
grep -q 'SERVICE OK  IMEI 490154203310018' <<<"$out"
kill "$pid" 2>/dev/null || true
wait "$pid" 2>/dev/null || true
unset pid

echo "5210 MBUS service write/verify"
(
  cd "$emu"
  exec env SIM_OUT="$d/5210.swiccfs" ROM6_IDENTITY=0 DSP54_COSIM=1 \
    DSP54_COBBA_REG5=0x521 DSP54_COBBA_REG6=0x042 \
    ./run fubu boot "FW=$d/provisioned5210.fls" MODEL=5210 MBUSPTY=1 300000000 \
    >"$d/5210.log" 2>&1
) &
pid=$!
pts=$(wait_pty "$d/5210.log" 'Slave = /dev/pts/[0-9]*' | awk '{print $3}')
[ -n "$pts" ] || { cat "$d/5210.log"; exit 1; }
sleep 10
out=$("$test_emu" "$pts" 5210 490154205210026 - simlock no-reset 2>&1)
echo "$out"
grep -q 'SERVICE OK  IMEI 490154205210026' <<<"$out"
kill "$pid" 2>/dev/null || true
wait "$pid" 2>/dev/null || true
unset pid

echo "PASS MBUS/FBUS service on 8210 and 3350/5210 service write/verify"
