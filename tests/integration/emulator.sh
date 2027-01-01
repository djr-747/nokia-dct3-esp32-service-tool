#!/usr/bin/env bash
# Optional private bench checks. Start the development emulator under its
# resource limits. Every command targets only a freshly created loopback
# cable. No serial devices are opened and no installed firmware is edited.
set -euo pipefail
umask 077
root=$(cd "$(dirname "$0")/../.." && pwd)
emu=$(cd "${DCT3_EMU:-$root/../nokia-dct3-emu}" && pwd)
tool=$root/dist/linux/dct3
cd "$emu"
if [[ ${1:-} != --bounded ]]; then
  mkdir -p "$emu/tmp"
  export TMPDIR="$emu/tmp"
  runtime=20m
  for arg in "$@"; do
    if [[ $arg == --compressed ]]; then runtime=35m; fi
  done
  exec tools/safe_run.sh --kind run --runtime "$runtime" -- env DCT3_EMU="$emu" TMPDIR="$TMPDIR" \
    bash "$root/tests/integration/emulator.sh" --bounded "$@"
fi
shift
refresh=0
packages=0
compressed=0
if [[ ${1:-} == --refresh ]]; then
  refresh=1
  shift
elif [[ ${1:-} == --packages ]]; then
  packages=1
  shift
elif [[ ${1:-} == --compressed ]]; then
  compressed=1
  shift
fi
test -x "$tool" && test -x build/dct3_boot_trace || { echo "Build both tools first" >&2; exit 2; }
mkdir -p "$root/build/emu"
work=$(mktemp -d "$root/build/emu/test.XXXXXXXX")
echo "Logs in $work"
server=""
cleanup() {
  if [[ -n "$server" ]]; then
    kill "$server" 2>/dev/null || :
    wait "$server" 2>/dev/null || :
  fi
}
trap cleanup EXIT
port=$((21000+$$%30000))

# A valid page CRC cannot distinguish the requested bank from a mirror.
# Compare every byte with the fixture, then change seven bytes below the
# A21 boundary and twelve above it. Keep the guest parked until restored.
lcd_banks() {
  local model=$1 chip=$2 fw=$3 endpoint=$4 d=$5
  local -a lcd=(--port "$endpoint" --model "$model" --lcd)
  local start=3ffff9 byte
  local offset=$((16#$start - 0x200000))
  "$tool" read "${lcd[@]}" -o "$d/lcd-read.fls" >"$d/lcd-read.log" 2>&1 ||
    { tail -n 8 "$d/lcd-read.log"; return 1; }
  cmp "$fw" "$d/lcd-read.fls"

  # Invert each byte so both sectors must change even on blank flash.
  for byte in $(od -An -v -tu1 -j "$offset" -N 19 "$fw"); do
    printf '%b' "$(printf '\\%03o' "$((byte ^ 255))")"
  done >"$d/lcd-patch.fls"
  test "$(stat -c %s "$d/lcd-patch.fls")" = 19
  cp "$fw" "$d/lcd-expected.fls"
  chmod u+w "$d/lcd-expected.fls"
  dd if="$d/lcd-patch.fls" of="$d/lcd-expected.fls" bs=1 seek="$offset" conv=notrunc status=none

  "$tool" emu-flash "${lcd[@]}" --stay --verify --scope raw --start "$start" \
    -o "$d/lcd-write.fls" "$d/lcd-patch.fls" >"$d/lcd-write.log" 2>&1 ||
    { tail -n 8 "$d/lcd-write.log"; return 1; }
  cmp "$fw" "$d/lcd-write.fls.before"
  cmp "$d/lcd-expected.fls" "$d/lcd-write.fls"
  "$tool" verify "${lcd[@]}" --custom "$d/lcd-expected.fls" >"$d/lcd-verify.log" 2>&1 ||
    { tail -n 8 "$d/lcd-verify.log"; return 1; }

  "$tool" emu-flash "${lcd[@]}" --stay --verify --scope full --custom \
    -o "$d/lcd-restore.fls" "$fw" >"$d/lcd-restore.log" 2>&1 ||
    { tail -n 8 "$d/lcd-restore.log"; return 1; }
  cmp "$d/lcd-expected.fls" "$d/lcd-restore.fls.before"
  cmp "$fw" "$d/lcd-restore.fls"
  "$tool" verify "${lcd[@]}" --custom "$fw" >"$d/lcd-verify-restore.log" 2>&1 ||
    { tail -n 8 "$d/lcd-verify-restore.log"; return 1; }
  echo "PASS $model $chip LCD read, write across 0x400000, verify and restore (4194304 bytes)"
  rm -f "$d"/lcd-{read,patch,expected}.fls "$d"/lcd-{write,restore}.fls{,.before}
}

one() {
  local model=$1 chip=$2 fw=$3 rev=$4
  shift 4
  local d=$work/$model-$chip
  mkdir "$d"
  test -f "$fw" || { echo "Missing local fixture $fw" >&2; exit 2; }
  port=$((port+1))
  local endpoint=emu:$port
  local size
  size=$(stat -c %s "$fw")
  # Limit the emulator's trace to 2 MiB. Never run against an existing
  # instance, even if this transient port was already in use.
  (ulimit -f 2048
   exec ./run fubu boot "FW=$fw" "MODEL=$model" "FLASHPORT=$port" "FLASHASIC=$rev" \
     "FLASHCHIP=$chip" FLASHWAIT=1 "SIM_OUT=$d/sim.bin" "$@" 100000
  ) >"$d/boot.log" 2>&1 &
  server=$!
  for ((i=0;i<300;++i)); do
    if grep -q "D3FP/1 $endpoint " "$d/boot.log"; then break; fi
    kill -0 "$server" 2>/dev/null || { tail -6 "$d/boot.log"; return 1; }
    sleep .05
  done
  grep -F "D3FP/1 $endpoint " "$d/boot.log"
  "$tool" id --port "$endpoint" >"$d/id.log" 2>&1
  grep -F "D3FP/1 $model $rev $chip $size parked" "$d/id.log"
  grep -F "ID $chip" "$d/id.log"
  if ((compressed)); then
    local t="$d/compressed-target.fls"
    cp "$fw" "$t"
    chmod u+w "$t"
    local size off1 off2
    size=$(stat -c %s "$fw")
    case $size in
      1048576) off1=0x080000; off2=0x0d0000 ;;
      2097152) off1=0x180000; off2=0x1d0000 ;;
      4194304) off1=0x350000; off2=0x380000 ;;
      *) echo "Unexpected firmware size $size for $model" >&2; return 1 ;;
    esac
    printf '\x5a' | dd of="$t" bs=1 seek=$((off1)) conv=notrunc status=none
    printf '\x03' | dd of="$t" bs=1 seek=$((off2)) conv=notrunc status=none
    "$tool" backup --port "$endpoint" --model "$model" --compress-read --no-lcd \
      -o "$d/pairz" >"$d/backup-z.log" 2>&1 || { tail -n 10 "$d/backup-z.log"; return 1; }
    "$tool" audit --base "$d/pairz" >"$d/audit-z.log" 2>&1
    cmp "$fw" "$d/pairz/A.fls"
    cmp "$fw" "$d/pairz/B.fls"
    if [[ $model == 5110 || $model == 5110i || $model == 6110 ]]; then
      grep -q 'raw RS01 fallback' "$d/backup-z.log"
      grep -q '^DCT3-EMU-READ/2 ' "$d/pairz/A.audit"
      "$tool" emu-flash --port "$endpoint" --model "$model" --fast --custom \
        --overwrite-eeprom --scope full --compress-write --compress-read --verify --stay \
        -o "$d/compressed-readback.fls" "$t" >"$d/compressed.log" 2>&1 ||
        { tail -n 12 "$d/compressed.log"; return 1; }
      grep -q 'raw RS01 fallback' "$d/compressed.log"
      cmp "$t" "$d/compressed-readback.fls"
      test -e "$d/compressed-readback.fls.audit"
      grep -q 'Fast write complete' "$d/compressed.log"
      "$tool" emu-run --port "$endpoint"
      wait "$server"
      server=""
      rm -f "$d"/pairz/{A,B}.fls "$d"/{compressed-target,compressed-readback}.fls
      echo "PASS $model $chip compressed flags fell back to raw RS01 (64 KiB SRAM)"
      return
    fi
    grep -q '^DCT3-EMU-READ/3 ' "$d/pairz/A.audit"
    if [[ $model == 3210 ]]; then
      if "$tool" emu-flash --port "$endpoint" --model "$model" --fast --custom \
        --overwrite-eeprom --scope full --compress-write --compress-read --verify --stay \
        -o "$d/compressed-readback.fls" "$t" >"$d/compressed.log" 2>&1; then
        echo "Unexpected 3210 write: external VPP required" >&2
        return 1
      fi
      grep -q 'requires external VPP' "$d/compressed.log"
      ! grep -q 'Emulator batch' "$d/compressed.log"
      "$tool" emu-run --port "$endpoint"
      wait "$server"
      server=""
      rm -f "$d"/pairz/{A,B}.fls "$d"/{compressed-target,compressed-readback}.fls
      echo "PASS $model $chip compressed read; write refused (external VPP required)"
      return
    fi
    "$tool" emu-flash --port "$endpoint" --model "$model" --fast --custom \
      --overwrite-eeprom --scope full --compress-write --compress-read --verify --stay \
      -o "$d/compressed-readback.fls" "$t" >"$d/compressed.log" 2>&1 ||
      { tail -n 12 "$d/compressed.log"; return 1; }
    cmp "$t" "$d/compressed-readback.fls"
    test -e "$d/compressed-readback.fls.audit"
    grep -q 'Fast write complete' "$d/compressed.log"
    "$tool" emu-run --port "$endpoint"
    wait "$server"
    server=""
    rm -f "$d"/pairz/{A,B}.fls "$d"/{compressed-target,compressed-readback}.fls
    echo "PASS $model $chip compressed backup and full framed write/readback"
    return
  fi
  if ((packages)); then
    [[ $model == 8210 && $chip == 008988C2 && $rev == A1 ]]
    local pack path product before="$fw"
    # First a split release folder, then an MCU with nineteen embedded PPMs.
    # Compare the returned NOR bytes, the saved original, the protected
    # tail and a fresh sparse read, each against an independent input.
    for product in NSM-3D NHM-5; do
      case "$product" in
        NSM-3D) pack=J; path="$emu/firmware/8250/NSM-3D/v6.04" ;;
        NHM-5) pack=A; path="$emu/firmware/3310/NHM-5/v5.79/NHM-5__mcu__v5.79__f8fa4ef7.fiasco" ;;
      esac
      "$tool" assemble --model 8210 --pack "$pack" -o "$d/$product.bin" "$path" \
        >"$d/$product-assemble.log" 2>&1
      "$tool" emu-flash --port "$endpoint" --model 8210 --pack "$pack" --lcd --stay \
        -o "$d/$product.fls" "$path" >"$d/$product.log" 2>&1 || { tail -9 "$d/$product.log"; return 1; }
      grep "WARNING.*$product.*8210" "$d/$product.log"
      grep -F 'EEPROM preserved' "$d/$product.log"
      cmp "$before" "$d/$product.fls.before"
      cmp -n 1900544 "$d/$product.bin" "$d/$product.fls"
      cmp -i 1900544 "$fw" "$d/$product.fls"
      "$tool" verify --port "$endpoint" --model 8210 --pack "$pack" "$path" \
        >"$d/$product-verify.log" 2>&1 || { tail -9 "$d/$product-verify.log"; return 1; }
      grep -F 'Phone matches all addressed FIASCO data' "$d/$product-verify.log"
      before="$d/$product.fls"
      echo "PASS $product pack $pack cross-flashed to 8210 with original settings"
    done
    "$tool" emu-run --port "$endpoint"
    wait "$server"
    server=""
    rm -f "$d"/{NSM-3D,NHM-5}.{bin,fls,fls.before}
    return
  fi
  if ((refresh)); then
    # This private test always connects to the just-created emulator.
    [[ $model == 8210 && $chip == 008988C2 && $rev == A1 ]]
    "$tool" backup --port "$endpoint" --lcd -o "$d/review" >"$d/review.log" 2>&1
    cmp "$d/review/A.fls" "$fw"
    cmp "$d/review/B.fls" "$fw"
    local digest
    digest=$(sha256sum "$fw" | cut -d' ' -f1)
    "$root/build/native/test-refresh" --rebuild-340000 "$endpoint" "$d/review" \
      "$digest" "$d/restored.fls" >"$d/exercise.log" 2>&1 || { tail -10 "$d/exercise.log"; return 1; }
    grep -F 'Emulator batch' "$d/exercise.log"
    grep -qF "complete $digest" "$d/restored.fls.write.log"
    grep -qF 'verified 340000 ' "$d/restored.fls.write.log"
    cmp "$d/restored.fls" "$fw"
    "$tool" emu-run --port "$endpoint"
    wait "$server"
    server=""
    rm -f "$d"/review/{A,B}.fls "$d/restored.fls"
    echo "PASS 8210 sector 340000 refresh, full SHA-256 $digest"
    return
  fi
  # Cross an erase boundary and compare every byte in both directions.
  # On 4 MiB the D3FP bus always places its first parameter block at
  # 5F0000. Exercise both the panel and the headless writer at this seam.
  local start=20fff9
  local -a permission=()
  if ((size == 4194304)); then
    lcd_banks "$model" "$chip" "$fw" "$endpoint" "$d"
    start=5efff9
    permission=(--overwrite-eeprom)
  fi
  printf '\xff\xff\xff\xffRAW\x00\x01\xff\x00\x55\xaa\xf0\x0f\xff\xff\xff\xff' >"$d/raw.fls"
  cp "$fw" "$d/expected.fls"
  dd if="$d/raw.fls" of="$d/expected.fls" bs=1 seek="$((16#$start - 0x200000))" conv=notrunc status=none
  local -a change=(--scope raw --start "$start" "${permission[@]}")
  local input="$d/raw.fls" expected="$d/expected.fls"
  if [[ $model == 6090 ]]; then
    # The radio checks this MCU range. Fix only the private test copy.
    "$tool" image fix --model "$model" "$expected" -o "$d/checked.fls" --fix-checksums \
        >"$d/checksums.log" 2>&1 || { tail -8 "$d/checksums.log"; return 1; }
    input="$d/checked.fls"
    expected=$input
    change=(--scope full)
  fi
  "$tool" emu-flash --port "$endpoint" --stay "${change[@]}" \
      -o "$d/readback.fls" "$input" >"$d/flash.log" 2>&1 || { tail -8 "$d/flash.log"; return 1; }
  cmp "$fw" "$d/readback.fls.before"
  cmp "$expected" "$d/readback.fls"
  "$tool" verify --model "$model" --port "$endpoint" --start "$start" \
      "$d/raw.fls" >"$d/verify.log" 2>&1
  "$tool" emu-flash --port "$endpoint" --stay --scope full --no-lcd "${permission[@]}" \
      -o "$d/reverse.fls" "$fw" >"$d/reverse.log" 2>&1 || { tail -8 "$d/reverse.log"; return 1; }
  cmp "$d/readback.fls" "$d/reverse.fls.before"
  cmp "$fw" "$d/reverse.fls"
  if [[ $model == 8210 && $chip == 008988C2 ]]; then
     # A custom image with an ambiguous 0B prefix and a changed byte in
     # the last 8 KiB parameter block. The emulator is still parked.
     cp "$fw" "$d/program.fls"
     printf '\x0b\x00TEST' | dd of="$d/program.fls" bs=1 conv=notrunc status=none
     cp "$d/program.fls" "$d/mixed.fls"
     local current
     current=$(od -An -tu1 -j "$((size-1))" -N 1 "$fw")
     printf '%b' "$(printf '\\%03o' "$((current^255))")" |
       dd of="$d/mixed.fls" bs=1 seek="$((size-1))" conv=notrunc status=none
     "$tool" emu-flash --port "$endpoint" --stay --custom -o "$d/protected.fls" \
       "$d/mixed.fls" >"$d/program.log" 2>&1
     cmp "$fw" "$d/protected.fls.before"
     cmp "$d/program.fls" "$d/protected.fls"
     if "$tool" emu-flash --port "$endpoint" --stay --scope full -o "$d/denied.fls" \
         "$d/mixed.fls" >"$d/denied.log" 2>&1; then
       echo "Unexpected EEPROM approval" >&2
       return 1
     fi
     grep -qF 'Use --overwrite-eeprom' "$d/denied.log"
     test ! -e "$d/denied.fls.write.log"
     "$tool" emu-flash --port "$endpoint" --stay --scope full --overwrite-eeprom \
       -o "$d/whole.fls" "$d/mixed.fls" >"$d/whole.log" 2>&1
     cmp "$d/program.fls" "$d/whole.fls.before"
     cmp "$d/mixed.fls" "$d/whole.fls"
     "$tool" emu-flash --port "$endpoint" --stay --scope full --overwrite-eeprom \
       -o "$d/clean.fls" "$fw" >"$d/clean.log" 2>&1
     cmp "$d/whole.fls" "$d/clean.fls.before"
     cmp "$fw" "$d/clean.fls"
     echo 'PASS custom overlay, default preservation, explicit full image and parameter block'
     rm -f "$d"/{mixed,program}.fls "$d"/{protected,whole,clean}.fls{,.before}
  fi
  if [[ $model == 8210 ]]; then
     "$tool" backup --port "$endpoint" -o "$d/pair" >"$d/pair.log" 2>&1
     "$tool" audit --base "$d/pair"
     cmp "$fw" "$d/pair/A.fls"; cmp "$fw" "$d/pair/B.fls"
     # Fast path: no pre-read/backup, loader block CRC verification, then
     # optional full readback. This exercises the linked ARM writer opcode.
     cp "$fw" "$d/fast-target.fls"
     printf '\x5a' | dd of="$d/fast-target.fls" bs=1 seek=$((0x180000)) conv=notrunc status=none
     printf '\x03' | dd of="$d/fast-target.fls" bs=1 seek=$((0x1d0000)) conv=notrunc status=none
     "$tool" emu-flash --port "$endpoint" --model 8210 --fast --custom --overwrite-eeprom \
       --stay --scope full -o "$d/fast.fls" "$d/fast-target.fls" >"$d/fast.log" 2>&1 ||
       { tail -12 "$d/fast.log"; return 1; }
     test ! -e "$d/fast.fls" && test ! -e "$d/fast.fls.before"
     grep -F 'mode fast' "$d/fast.fls.write.log"
     grep -F 'backup none' "$d/fast.fls.write.log"
     grep -F "complete $(sha256sum "$d/fast-target.fls" | cut -d' ' -f1)" \
       "$d/fast.fls.write.log"
     "$tool" verify --port "$endpoint" --model 8210 "$d/fast-target.fls" \
       >"$d/fast-verify-current.log" 2>&1
     grep -F 'Phone matches' "$d/fast-verify-current.log"
     "$tool" emu-flash --port "$endpoint" --model 8210 --fast --verify --custom \
       --overwrite-eeprom --stay --scope full -o "$d/fast-verify.fls" "$fw" \
       >"$d/fast-verify.log" 2>&1 || { tail -12 "$d/fast-verify.log"; return 1; }
     cmp "$fw" "$d/fast-verify.fls"
     test -e "$d/fast-verify.fls.audit"
     grep -F 'verified ' "$d/fast-verify.fls.write.log"
     echo 'PASS fast write load, no-backup journal and optional full verify'
     rm -f "$d"/fast.fls.write.log "$d"/fast-verify.fls "$d"/fast-verify.fls.audit \
       "$d"/fast-verify.fls.write.log "$d/fast-target.fls"
  fi
  "$tool" emu-run --port "$endpoint"
  wait "$server"
  server=""
  printf 'PASS %s %s %d bytes, both directions\n' "$model" "$chip" "$size"
  # Keep evidence, discard only the successful run's firmware copies.
  rm -f "$d"/{checked,expected,readback,reverse}.fls "$d"/{readback,reverse}.fls.before
  if [[ -d "$d/pair" ]]; then rm -f "$d/pair/A.fls" "$d/pair/B.fls"; fi
}
nsm3="$emu/firmware/8210/NSM-3/v5.31/Nokia 8210 NSM-3 v5.31 A (EEPROM).fls"
nhm6="$emu/firmware/3330/NHM-6/v4.16/Nokia 3330 NHM-6 v4.16 A (EEPROM).fls"
npm5="$emu/firmware/5510/NPM-5/v3.50/Nokia 5510 NPM-5 v3.50 A.fls"
if ((refresh || packages)); then
  one 8210 008988C2 "$nsm3" A1
elif ((compressed)); then
  if (($#)); then
    one "$@"
  else
    nam2="$emu/firmware/2100/NAM-2/v5.84/Nokia 2100 NAM-2 v5.84 A (registered EEPROM).fls"
    nse8="$emu/firmware/3210/NSE-8/v6.00/Nokia 3210 NSE-8 v6.00 A.fls"
    nsm5_3310="$emu/firmware/3310/NHM-5/v5.79/Factory Reset 3310 NR1 v5.79.fls"
    nam1="$emu/firmware/3610/NAM-1/v5.11/Nokia 3610 NAM-1 v5.11 A (provisioned identity, TEXT fixed).fls"
    nse1="$emu/firmware/5110/NSE-1/v5.30/Nokia 5110 NSE-1 v5.30 A.fls"
    nse2="$emu/firmware/5110i/NSE-2/v5.53/Nokia 5110i NSE-2 v5.53 A.fls"
    nsm5_5130="$emu/firmware/5130/NSK-1/v5.30/Nokia 5130 NSK-1 v5.30 A.fls"
    nsb1="$emu/firmware/5190/NSB-1/v6.71/Nokia 5190 NSB-1 v6.71 A.fls"
    nsm5="$emu/firmware/5210/NSM-5/v5.40/Nokia 5210 NSM-5 v5.40 A (EEPROM).fls"
    nse3="$emu/firmware/6110/NSE-3/v5.48/Nokia 6110 NSE-3 v5.48 A.fls"
    nsk3="$emu/firmware/6130/NSK-3/v5.61/Nokia 6130 NSK-3 v5.61 A.fls"
    nsm1="$emu/firmware/6150/NSM-1/v5.23/Nokia 6150 NSM-1 v5.23 A.fls"
    nsb3="$emu/firmware/6190/NSB-3/v6.13/Nokia 6190 NSB-3 v6.13 A.fls"
    nsm6="$emu/firmware/3330/NHM-6/v4.50/Nokia 3330 NHM-6 v4.50 A (EEPROM).fls"
    nhm9="$emu/firmware/3350/NHM-9/v5.22/Nokia 3350 NHM-9 v5.22 A (virgin EEPROM).fls"
    nhm2="$emu/firmware/3410/NHM-2/v5.46/Nokia 3410 NHM-2 v5.46 (assembled).fls"
    npe3="$emu/firmware/6210/NPE-3/v5.56/Nokia 6210 NPE-3 v5.56 A.fls"
    nhm3="$emu/firmware/6250/NHM-3/v5.00/Nokia 6250 NHM-3 v5.00 A.fls"
    nse5="$emu/firmware/7110/NSE-5/v5.01/Nokia 7110 NSE-5 v5.01 A.fls"
    nsm3d="$emu/firmware/8250/NSM-3D/v6.02/Nokia 8250 NSM-3D v6.02 J.fls"
    nsb7="$emu/firmware/8290/NSB-7/v5.22/Nokia 8290 NSB-7 v5.22 A.fls"
    nse6="$emu/firmware/8810/NSE-6/v6.02/Nokia 8810 NSE-6 v6.02 A.fls"
    nsm2="$emu/firmware/8850/NSM-2/v5.31/Nokia 8850 NSM-2 v5.31 A (EEPROM).fls"
    nsm4="$emu/firmware/8855/NSM-4/v5.13/Nokia 8855 NSM-4 v5.13 P (EEPROM).fls"
    nsb6="$emu/firmware/8890/NSB-6/v12.16/Nokia 8890 NSB-6 v12.16 A.fls"
    one 2100 008988C2 "$nam2" A1
    one 3210 008988C2 "$nse8" A1
    one 8210 008988C2 "$nsm3" A1
    one 8210 00898890 "$nsm3" A2
    one 3310 008988C2 "$nsm5_3310" A1
    one 3315 008988C2 "$nsm5_3310" A1
    one 5110 008988C0 "$nse1" A1
    one 5110i 008988C2 "$nse2" A1
    one 5130 008988C0 "$nsm5_5130" A1
    one 5130 00898892 "$nsm5_5130" A1
    one 5190 008988C0 "$nsb1" A1
    one 5210 008988C4 "$nsm5" A1
    one 5510 008988C4 "$npm5" A1
    one 6090 008988C2 "$emu/firmware/6090/NME-3/v5.13/Nokia 6090 NME-3 v5.13 A.fls" 23
    one 6110 008988C0 "$nse3" A1
    one 6130 008988C0 "$nsk3" A1
    one 6150 008988C2 "$nsm1" A1
    one 6190 008988C0 "$nsb3" A1
    one 3330 008988C4 "$nsm6" A1
    one 3330 00898896 "$nhm6" A1
    one 3350 008988C4 "$nhm9" A1
    one 3410 008988C4 "$nhm2" A1
    one 3610 008988C4 "$nam1" A1
    one 6210 008988C4 "$npe3" A1
    one 6250 008988C4 "$nhm3" A1
    one 7110 008988C4 "$nse5" A1
    one 8250 008988C2 "$nsm3d" A1
    one 8290 008988C2 "$nsb7" A1
    one 8810 008988C2 "$nse6" A1
    one 8850 008988C2 "$nsm2" A1
    one 8855 008988C4 "$nsm4" A1
    one 8890 008988C2 "$nsb6" A1
  fi
elif (($#)); then
  one "$@"
else
  nse1="$emu/firmware/5110/NSE-1/v5.29/Nokia 5110 NSE-1 v5.29 A.fls"
  one 8210 008988C2 "$nsm3" A1
  one 8210 00898890 "$nsm3" A2
  one 6090 00898890 "$emu/firmware/6090/NME-3/v5.13/Nokia 6090 NME-3 v5.13 A.fls" 23
  one 5110 00898892 "$nse1" A1
  one 5110 008988C0 "$nse1" A1
  one 3330 008988C4 "$nhm6" A1
  one 3330 00898896 "$nhm6" A1
  one 5510 008988C4 "$npm5" A1
fi
