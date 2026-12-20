#!/usr/bin/env bash
# Each test uses a throwaway flat fixture, an explicit hardware profile
# and a fresh, private emulator. No serial ports or handset data.
set -euo pipefail
umask 077
root=$(cd "$(dirname "$0")/../.." && pwd)
emu=$(cd "${DCT3_EMU:-$root/../nokia-dct3-emu}" && pwd)
cd "$emu"
if [[ ${1:-} != --bounded ]]; then
  mkdir -p "$emu/tmp"
  exec tools/safe_run.sh --kind run --runtime 15m -- env DCT3_EMU="$emu" TMPDIR="$emu/tmp" \
    bash "$root/tests/integration/panels.sh" --bounded "$@"
fi
shift
tool="$root/dist/linux/dct3"
mkdir -p "$root/build/emu"
work=$(mktemp -d "$root/build/emu/panels.XXXXXXXX")
echo "Display test in $work"
server=""
cleanup(){
  if [[ -n $server ]]; then kill "$server" 2>/dev/null || :; wait "$server" 2>/dev/null || :; fi
}
trap cleanup EXIT
port=$((21000+$$%30000))
"$tool" models | awk '$1!="6090"{print $1,$3}' >"$work/profiles"
passed=0
while read -r model size; do
  [[ $# -eq 0 || " $* " == *" $model "* ]] || continue
  port=$((port+1))
  endpoint=emu:$port
  d="$work/$model"
  mkdir "$d"
  fw="$d/test.fls"
  truncate -s "$((size*1048576))" "$fw"
  case $model in
    51*|61*|62*|8810) printf '\x20\x61' ;;
    *) printf '\x20\x65' ;;
  esac |dd of="$fw" conv=notrunc status=none
  printf '\xea\xff\xff\xfe'|dd of="$fw" bs=1 seek=64 conv=notrunc status=none
  dd if=/dev/urandom of="$fw" bs=4096 count=1 seek=1 conv=notrunc status=none
  chip=$(printf '008988C%X' "$((size==4?4:size==2?2:0))")
  (ulimit -f 4096
   exec ./run fubu boot "FW=$fw" "MODEL=$model" "FLASHPORT=$port" FLASHASIC=A1 \
     "FLASHCHIP=$chip" FLASHWAIT=1 "SIM_OUT=$d/sim.bin" "LCDOUT=$d/lcd.pgm" 100000
  ) >"$d/boot.log" 2>&1 &
  server=$!
  for ((i=0;i<240;++i)); do
    grep -qF "D3FP/1 $endpoint " "$d/boot.log" 2>/dev/null && break
    kill -0 "$server" 2>/dev/null || { tail -8 "$d/boot.log";exit 1; }
    sleep .04
  done
  grep -qF "D3FP/1 $endpoint " "$d/boot.log"
  "$tool" read --port "$endpoint" --model "$model" --no-lcd --start 200000 --end 201fff \
    -o "$d/dark.fls" >"$d/dark.log" 2>&1 || { tail -9 "$d/dark.log";tail -6 "$d/boot.log";exit 1; }
  cmp -n 8192 "$fw" "$d/dark.fls"
  if grep -F '[flasher] panel ' "$d/boot.log"; then echo "Unexpected LCD activity on $model" >&2; exit 1; fi
  "$tool" read --port "$endpoint" --model "$model" --lcd --start 201000 --end 201fff \
    -o "$d/page.fls" >"$d/read.log" 2>&1 || { tail -9 "$d/read.log";tail -6 "$d/boot.log";exit 1; }
  cmp -i 4096:0 "$d/dark.fls" "$d/page.fls"
  "$tool" emu-run --port "$endpoint" >"$d/release.log" 2>&1
  wait "$server" || { tail -6 "$d/boot.log";exit 1; }
  server=""
  line=$(grep -F "[flasher] panel $model " "$d/boot.log")
  echo "$line"
  [[ $line =~ bytes=[1-9][0-9]*\ nonzero=[1-9][0-9]*\ lights=([0-3])$ ]]
  lamps=${BASH_REMATCH[1]}
  case "$model" in
    3210|7110) (( lamps==0 ));;
    8810) (( lamps==1 ));;
    6210|6250|8250|8290|8850|8855|8890) (( lamps==2 ));;
    *) (( lamps==3 ));;
  esac
  ((++passed))
done <"$work/profiles"
((passed>0))
echo "PASS $passed emulator panels, GENSIO data, light outputs, dark controls and readbacks"
