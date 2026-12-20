#!/bin/sh
# Package named outputs only. A working directory can contain handset data.
set -eu
export LC_ALL=C TZ=UTC
mkdir -p dist
out=$PWD/dist
stage=$(mktemp -d "$out/package.XXXXXXXX")
trap 'rm -rf "$stage"' EXIT
trap 'exit 1' HUP INT TERM
# git archive sets source mtimes to the commit date, even without a .git directory.
epoch=${SOURCE_DATE_EPOCH:-$( (test -e .git && git log -1 --format=%ct) 2>/dev/null || stat -c %Y LICENSE)}
case $epoch in ''|*[!0-9]*) echo 'Invalid build timestamp' >&2; exit 1;; esac

stage_files() {
  for file do
    name=${file##*/}
    cp "$file" "$stage/$name"
    chmod 644 "$stage/$name"
    touch -d "@$epoch" "$stage/$name"
  done
}

notices() {
  {
    cat docs/licences/GCC.txt
    for file do
      printf '\n'
      cat "docs/licences/$file.txt"
    done
  } > "$stage/THIRD-PARTY.txt"
  chmod 644 "$stage/THIRD-PARTY.txt"
  touch -d "@$epoch" "$stage/THIRD-PARTY.txt"
}

case ${1-} in
  hosts)
    stage_files LICENSE docs/START-HERE.txt PINS.md docs/images/service-wiring.svg
    docs="START-HERE.txt PINS.md service-wiring.svg LICENSE THIRD-PARTY.txt"
    stage_files dist/linux/dct3 dist/windows/dct3.exe dist/windows/dct3-gui.exe
    chmod 755 "$stage/dct3" "$stage/dct3.exe" "$stage/dct3-gui.exe"
    linux=dct3-flasher-linux-x86_64.tar.gz
    win=dct3-flasher-win64.zip
    notices linux LGPL-2.1
    for name in $docs; do cp "$stage/$name" "$out/linux/"; done
    (cd "$stage" && tar --owner=0 --group=0 --numeric-owner -czf "$linux" dct3 $docs)
    notices win64
    for name in $docs; do cp "$stage/$name" "$out/windows/"; done
    (cd "$stage" && zip -q -X "$win" dct3.exe dct3-gui.exe $docs)
    mv "$stage/$linux" "$stage/$win" "$out/"
    (cd "$out" && sha256sum linux/dct3 windows/dct3.exe windows/dct3-gui.exe \
        "$linux" "$win" > HOST-SHA256SUMS)
    ;;
  esp32)
    stage_files LICENSE docs/ESP32.txt PINS.md docs/images/service-wiring.svg
    notices LGPL-2.1 Apache-2.0
    for role in family station; do
      file=build/$role/dct3_service.ino.merged.bin
      test "$(stat -c %s "$file")" = 4194304 || {
        echo "Expected a 4 MiB classic ESP32 image in $file" >&2
        exit 1
      }
      if LC_ALL=C grep -aqE '(/home/[^/]+/|/Users/[^/]+/|[.]arduino15/|[A-Za-z]:\\Users\\)' "$file"; then
        echo "Local build path in $file" >&2
        exit 1
      fi
      stage_files "$file"
      mv "$stage/dct3_service.ino.merged.bin" "$stage/$role.bin"
    done
    (
      cd "$stage"
      sha256sum family.bin station.bin > SHA256SUMS
      chmod 644 SHA256SUMS
      touch -d "@$epoch" SHA256SUMS
      zip -q -X dct3-esp32.zip ESP32.txt PINS.md service-wiring.svg LICENSE \
        family.bin station.bin SHA256SUMS THIRD-PARTY.txt
    )
    mv "$stage/dct3-esp32.zip" "$out/"
    ;;
  *) echo 'Usage: sh tools/package.sh hosts|esp32' >&2; exit 2;;
esac
