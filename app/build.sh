#!/bin/bash
# Needs OO_PS4_TOOLCHAIN, GOLDHEN_SDK, clang, lld, python3-pil. Run from the repo root.
set -e
T=$OO_PS4_TOOLCHAIN; BIN=$T/bin/linux; O=$PWD/build/pkg
python3 tools/gen_assets.py
python3 tools/gen_certs.py
# The updater helper needs ps4-payload-dev/sdk (v0.9); without it the committed app/helper_elf.h is used.
if [ -n "$PS4_PAYLOAD_SDK" ]; then
  "$PS4_PAYLOAD_SDK/bin/orbis-clang" -O2 -Wall -o app/helper.elf helper/helper.c -lkernel_sys
  python3 -c 'd=open("app/helper.elf","rb").read(); open("app/helper_elf.h","w").write("/* built from helper/helper.c by app/build.sh */\nstatic const unsigned char helper_elf[] = {"+",".join(map(str,d))+"};\n")'
  rm app/helper.elf
fi
VER=${APP_VERSION:-0.0}
[[ $VER =~ ^([0-9]{1,2})\.([0-9]{1,2})(\.[0-9]{1,3})?$ ]] || { echo "Bad version '$VER': use a tag like v1.0"; exit 1; }
PSVER=$(printf '%02d.%02d' $((10#${BASH_REMATCH[1]})) $((10#${BASH_REMATCH[2]})))
[ "$PSVER" = 00.00 ] && PSVER=01.00
make LIBS="-lSceLibcInternal -lGoldHEN_Hook -lkernel -lSceSysmodule -lScePad -lSceGnmDriver -lSceVideoOut"
rm -rf $O; mkdir -p $O/sce_sys/about $O/sce_module out
CF="--target=x86_64-pc-freebsd12-elf -fPIC -funwind-tables -O2 -isysroot $T -isystem $T/include -I$GOLDHEN_SDK/include -Iinclude -Iapp"
J=$PWD/build/libjbc
[ -d $J ] || git clone --depth 1 https://github.com/sleirsgoevy/ps4-libjbc $J
for f in $J/*.c; do clang $CF -I$J -c $f -o $O/jbc_$(basename $f .c).o; done
clang $CF -I$J -DAPP_VERSION=\"$VER\" -c app/main.c -o $O/main.o
clang $CF -DAPP_VERSION=\"$VER\" -c app/update.c -o $O/update.o
clang $CF -c source/config.c -o $O/config.o
ld.lld -m elf_x86_64 -pie --script $T/link.x --eh-frame-hdr -o $O/app.elf -L$T/lib $T/lib/crt1.o $O/main.o $O/update.o $O/config.o $O/jbc_*.o \
  -lc -lkernel -lSceVideoOut -lScePad -lSceUserService -lSceSystemService \
  -lSceSysmodule -lSceNet -lSceSsl -lSceHttp
$BIN/create-fself -in=$O/app.elf -out=$O/app.oelf --eboot $O/eboot.bin --paid 0x3800000000000011
cp build/prx_final/gyro_aim.prx app/icon0.png $O/; mv $O/icon0.png $O/sce_sys/
S=$(dirname $(find $T/samples -name right.sprx | head -1))/../..
cp $S/sce_sys/about/right.sprx $O/sce_sys/about/
cp $S/sce_module/*.prx $O/sce_module/
cd $O
P=$BIN/PkgTool.Core
CID=IV0000-GYRO00001_00-GYROAIM000000000
$P sfo_new sce_sys/param.sfo
s() { $P sfo_setentry sce_sys/param.sfo "$1" --type "$2" --maxsize "$3" --value "$4"; }
s APP_TYPE Integer 4 1; s APP_VER Utf8 8 $PSVER; s ATTRIBUTE Integer 4 0; s CATEGORY Utf8 4 gd
s CONTENT_ID Utf8 48 $CID; s DOWNLOAD_DATA_SIZE Integer 4 0; s SYSTEM_VER Integer 4 0
s TITLE Utf8 128 "Gyro Aim"; s TITLE_ID Utf8 12 GYRO00001; s VERSION Utf8 8 $PSVER
$BIN/create-gp4 -out pkg.gp4 --content-id=$CID --files "eboot.bin gyro_aim.prx sce_sys/about/right.sprx sce_sys/param.sfo sce_sys/icon0.png $(echo sce_module/*.prx)"
$P pkg_build pkg.gp4 ../../out
mv ../../out/*.pkg ../../out/GyroAim.pkg
