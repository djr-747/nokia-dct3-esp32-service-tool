#!/bin/sh
# Verify existing release files without rebuilding them or opening a port.
set -eu
export LC_ALL=C TZ=UTC

fail() { echo "Release check failed: $*" >&2; exit 1; }
test "$(git rev-parse --show-toplevel)" = "$(pwd -P)" || fail "run in the source checkout"
changes=$(git status --porcelain --untracked-files=normal)
test -z "$changes" || fail "use a clean checkout so HEAD matches the build"
if [ "${1-}" = --tree ]; then exit 0; fi

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
trap 'exit 1' HUP INT TERM
linux=dct3-flasher-linux-x86_64.tar.gz
win=dct3-flasher-win64.zip
esp=dct3-esp32.zip
src=dct3-source.tar.gz

# Recreate the manifest from a fixed list. Reject missing, extra or renamed entries.
(cd dist && sha256sum "$src" "$esp" "$linux" "$win") > "$tmp/sums"
cmp "$tmp/sums" dist/SHA256SUMS || fail "check the four release hashes"

# Check the complete source tree, including file modes and the Git commit ID.
gzip -dc "dist/$src" > "$tmp/source.tar"
git archive --prefix=dct3-service/ HEAD > "$tmp/expected.tar"
cmp "$tmp/expected.tar" "$tmp/source.tar" || fail "source does not match HEAD"
tar -tf "$tmp/source.tar" > "$tmp/files"
if grep -Ev '^dct3-service/(([^/]+/)*|[.]gitattributes|[.]gitignore|Makefile|LICENSE|PINS.md|README.md|tools/start-emulator|(docs|firmware|native|tests|tools)/[[:alnum:]_./-]+[.](asm|S|c|cpp|h|hpp|html|inc|ino|ld|md|mk|png|sh|svg|txt))$' "$tmp/files"; then
  fail "review unexpected files in the source archive"
fi

# Check names before extraction. Duplicate and stale entries fail as well.
unpack() {
  archive=$1
  dir=$2
  shift 2
  case $archive in
    *.zip) unzip -Z1 "dist/$archive" > "$tmp/members";;
    *) tar -tzf "dist/$archive" > "$tmp/members";;
  esac
  sort "$tmp/members" > "$tmp/actual"
  printf '%s\n' "$@" PINS.md service-wiring.svg LICENSE THIRD-PARTY.txt | sort > "$tmp/expected"
  diff -u "$tmp/expected" "$tmp/actual" || fail "unexpected contents in $archive"
  mkdir "$dir"
  case $archive in
    *.zip) unzip -q "dist/$archive" -d "$dir";;
    *) tar -xzf "dist/$archive" -C "$dir";;
  esac
  for file in LICENSE PINS.md docs/images/service-wiring.svg; do
    cmp "$file" "$dir/${file##*/}"
  done
  test -s "$dir/THIRD-PARTY.txt" || fail "missing component notices in $archive"
}

unpack "$linux" "$tmp/linux" dct3 START-HERE.txt
unpack "$win" "$tmp/windows" dct3.exe dct3-gui.exe START-HERE.txt
unpack "$esp" "$tmp/esp" ESP32.txt family.bin station.bin SHA256SUMS
for os in linux windows; do
  cmp docs/START-HERE.txt "$tmp/$os/START-HERE.txt"
  cmp "dist/$os/THIRD-PARTY.txt" "$tmp/$os/THIRD-PARTY.txt"
done
for bin in linux/dct3 windows/dct3.exe windows/dct3-gui.exe; do
  cmp "dist/$bin" "$tmp/$bin"
done
cmp docs/ESP32.txt "$tmp/esp/ESP32.txt"
for role in family station; do
  cmp "build/$role/dct3_service.ino.merged.bin" "$tmp/esp/$role.bin"
done
(cd "$tmp/esp" && sha256sum family.bin station.bin) > "$tmp/sums"
cmp "$tmp/sums" "$tmp/esp/SHA256SUMS"
if grep -alE '(/home/[^/]+/|/Users/[^/]+/|[.]arduino15/|[A-Za-z]:\\Users\\)' \
    "$tmp/linux/dct3" "$tmp/windows/"*.exe "$tmp/esp/"*.bin; then
  fail "local build path found in an executable"
fi

version=$("$tmp/linux/dct3" --version)
grep -Fxq "Nokia DCT3 service tool ${version#DCT3 Flasher }" docs/START-HERE.txt ||
  fail "version mismatch in the quick start guide"
echo "$version: verified source, both hosts, both ESP32 images and SHA256SUMS"
