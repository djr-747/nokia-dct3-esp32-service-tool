#!/usr/bin/env bash
# Isolated bench replay. Boots the programmed bytes as an 8210 even after
# the software identifies itself as NHM-5. Never opens a physical port.
set -euo pipefail
umask 077
root=$(cd "$(dirname "$0")/../.." && pwd)
emu=$(cd "${DCT3_EMU:-$root/../nokia-dct3-emu}" && pwd)
cd "$emu"
if [[ ${1:-} != --bounded ]]; then
  mkdir -p "$emu/tmp"
  exec tools/safe_run.sh --kind run --runtime 20m -- env DCT3_EMU="$emu" TMPDIR="$emu/tmp" \
    bash "$root/tests/integration/cross-flash.sh" --bounded "$@"
fi
shift
write_flags=()
scenario=boot
for option; do
  case "$option" in
    --whole) write_flags=(--scope full --overwrite-eeprom) ;;
    --warm)
      scenario=gui
      export SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy
      unset WAYLAND_DISPLAY DISPLAY
      test -x build/dct3_boot_trace_gui ;;
    *) echo 'Expected --whole and/or --warm' >&2; exit 2 ;;
  esac
done
tool="$root/dist/linux/dct3"
phone="$emu/firmware/8210/NSM-3/v5.31/Nokia 8210 NSM-3 v5.31 A (EEPROM).fls"
donor="$emu/firmware/3310/NHM-5/v5.79/Factory Reset 3310 NR1 v5.79.fls"
test -x "$tool" && test -x build/dct3_boot_trace
test "$(stat -c %s "$phone")" = 2097152
test "$(stat -c %s "$donor")" = 2097152
mkdir -p "$root/build/emu"
d=$(mktemp -d "$root/build/emu/nr1.XXXXXXXX")
echo "NR1 evidence in $d"
port=$((21000+$$%30000))
endpoint="emu:$port"
sha256sum "$phone" "$donor" >"$d/inputs.sha256"
cp "$phone" "$d/expected.fls"
# Independent construction of a program-only target including the receiver's settings.
if ((${#write_flags[@]})); then
  cp "$donor" "$d/expected.fls"
else
  dd if="$donor" of="$d/expected.fls" bs=65536 count=29 conv=notrunc status=none
fi
tools/cap.sh -m 8 "$d/boot.log" -- ./run fubu "$scenario" "FW=$phone" MODEL=8210 \
  "FLASHPORT=$port" FLASHASIC=A1 FLASHCHIP=008988C2 FLASHWAIT=1 \
  "LCDOUT=$d/boot.pgm" "SIM_OUT=$d/sim.bin" 130000000 &
server=$!
cleanup() {
  if [[ -n "$server" ]]; then
    kill "$server" 2>/dev/null || :
    wait "$server" 2>/dev/null || :
  fi
}
trap cleanup EXIT
for ((i=0;i<300;++i)); do
  grep -qF "D3FP/1 $endpoint " "$d/boot.log" 2>/dev/null && break
  kill -0 "$server" 2>/dev/null || { tail -8 "$d/boot.log";exit 1; }
  sleep .05
done
grep -F "D3FP/1 $endpoint " "$d/boot.log"
"$tool" id --port "$endpoint" --model 8210 >"$d/original.log" 2>&1
grep -F "D3FP/1 8210 A1 008988C2 2097152 parked" "$d/original.log"
grep -F 'NSM-3 v5.31' "$d/original.log"
"$tool" emu-flash --port "$endpoint" --model 8210 --stay "${write_flags[@]}" -o "$d/nr1.fls" "$donor" \
  >"$d/program.log" 2>&1 || { tail -10 "$d/program.log";exit 1; }
grep 'WARNING.*NHM-5.*8210' "$d/program.log"
grep -E 'EEPROM preserved|changed bytes|Full emulator' "$d/program.log"
cmp "$d/nr1.fls.before" "$phone"
cmp "$d/expected.fls" "$d/nr1.fls"
if ((${#write_flags[@]})); then
  grep -F 'WARNING: Replacing EEPROM' "$d/program.log"
  cmp "$donor" "$d/nr1.fls"
else
  cmp -i 1900544 "$phone" "$d/nr1.fls"
fi
cmp -n 1900544 "$donor" "$d/nr1.fls"
"$tool" id --port "$endpoint" --model 8210 >"$d/after.log" 2>&1
grep -F "D3FP/1 8210 A1 008988C2 2097152 parked" "$d/after.log"
grep -F 'NHM-5 v05.79' "$d/after.log"
"$tool" verify --port "$endpoint" --model 8210 "$d/expected.fls" >"$d/verify.log" 2>&1
grep 'Phone matches' "$d/verify.log"
"$tool" emu-run --port "$endpoint"
if [[ $scenario == gui ]]; then
  # The live GUI can park forever after a halt. Do not leave a worker
  # running in that case, or rely on a real display to supply input.
  for ((i=0;i<900;++i)); do
    kill -0 "$server" 2>/dev/null || break
    sleep .1
  done
  if kill -0 "$server" 2>/dev/null; then
    echo 'GUI did not finish within 90 s after release' >&2
    exit 1
  fi
fi
wait "$server" || { tail -8 "$d/boot.log";exit 1; }
server=""
if [[ $scenario == gui ]]; then
  grep -F '[flasher] reboot from programmed NOR' "$d/boot.log"
  initial=$(sed -n 's/^\[flasher\] initial machine //p' "$d/boot.log")
  reboot=$(sed -n 's/^\[flasher\] reboot machine //p' "$d/boot.log")
  [[ $initial == '8210 keypad=1 lcd=84x48 io=6E/2E bsi=2F9 asic=A1 chip=008988C2' ]]
  [[ $initial == "$reboot" ]]
  grep -F '[flasher] panel 8210 84x48' "$d/boot.log" |head -3
  echo "PASS unchanged board on GUI reboot, $reboot"
fi
sha256sum -c "$d/inputs.sha256"
grep -E 'model  : |^REG-RESULT final |^  steps=|^  CCONT:' "$d/boot.log" |tail -5
rm -f "$d/expected.fls" "$d/nr1.fls.before"
echo 'PASS NR1 software on 8210 hardware. Inspect boot.log for firmware behaviour.'
