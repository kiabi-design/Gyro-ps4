#!/bin/bash
# Needs OO_PS4_TOOLCHAIN, GOLDHEN_SDK, clang, lld, python3-pil. Run from the repo root.
set -euo pipefail

T="$OO_PS4_TOOLCHAIN"
BIN="$T/bin/linux"
ROOT="$PWD"
O="$ROOT/build/pkg"
OUT="$ROOT/out"

python3 tools/gen_assets.py
make

rm -rf "$O"
mkdir -p "$O/sce_sys/about" "$O/sce_module" "$OUT"

CF="--target=x86_64-pc-freebsd12-elf -fPIC -funwind-tables -O2 -isysroot $T -isystem $T/include -I$GOLDHEN_SDK/include -Iinclude -Iapp"
clang $CF -c app/main.c -o "$O/main.o"
clang $CF -c source/config.c -o "$O/config.o"

ld.lld -m elf_x86_64 -pie --script "$T/link.x" --eh-frame-hdr \
  -o "$O/app.elf" \
  -L"$T/lib" -L"$GOLDHEN_SDK" \
  "$T/lib/crt1.o" "$O/main.o" "$O/config.o" \
  -lGoldHEN_Hook -lc -lkernel -lSceVideoOut -lScePad -lSceUserService -lSceSystemService

"$BIN/create-fself" -in="$O/app.elf" -out="$O/app.oelf" --eboot "$O/eboot.bin" --paid 0x3800000000000011

cp build/prx_final/gyro_aim.prx "$O/"
cp app/icon0.png "$O/sce_sys/icon0.png"

SAMPLE_SPRX="$(find "$T/samples" -name right.sprx | head -n 1 || true)"
if [ -n "$SAMPLE_SPRX" ]; then
  S="$(cd "$(dirname "$SAMPLE_SPRX")/../.." && pwd)"
  cp "$S/sce_sys/about/right.sprx" "$O/sce_sys/about/"
  cp -n "$S/sce_module/"*.prx "$O/sce_module/" 2>/dev/null || true
fi

P="$BIN/PkgTool.Core"
CID="IV0000-GYRO00001_00-GYROAIM000000000"

(
  cd "$O"
  "$P" sfo_new sce_sys/param.sfo
  s() { "$P" sfo_setentry sce_sys/param.sfo "$1" --type "$2" --maxsize "$3" --value "$4"; }
  s APP_TYPE Integer 4 1
  s APP_VER Utf8 8 01.00
  s ATTRIBUTE Integer 4 0
  s CATEGORY Utf8 4 gd
  s CONTENT_ID Utf8 48 "$CID"
  s DOWNLOAD_DATA_SIZE Integer 4 0
  s SYSTEM_VER Integer 4 0
  s TITLE Utf8 128 "Gyro Aim"
  s TITLE_ID Utf8 12 GYRO00001
  s VERSION Utf8 8 01.00

  FILES="eboot.bin gyro_aim.prx sce_sys/param.sfo sce_sys/icon0.png"
  [ -f sce_sys/about/right.sprx ] && FILES="$FILES sce_sys/about/right.sprx"
  for prx in sce_module/*.prx; do
    [ -e "$prx" ] && FILES="$FILES $prx"
  done

  "$BIN/create-gp4" -out pkg.gp4 --content-id="$CID" --files "$FILES"
  "$P" pkg_build pkg.gp4 "$OUT"
)