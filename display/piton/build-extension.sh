#!/bin/bash
# build-extension.sh <build number> [--sleep-test] -- the ATI Piton Display Driver: ATI's Piton 1.0.1f88 with the VBL,
# plug-detect and grey-screen fixes (vblk.c). From the Jasper fix's script (../jasper/jasper-vbl/build-extension.sh).
#
#   ATIDRIVER=<path> build-extension.sh 1     the first time: carve ATI's driver out of Mac OS X 10.4.11's ATIDriver
#   build-extension.sh 1                      after that; output in build/ext/
#   build-extension.sh 1 --sleep-test         with the switch that can keep the screen lit in a sleep; in build/ext-sleep/
#   STAMP=YYYYMMDDHHMMSS build-extension.sh 1 the same bytes again
#
# Input: Mac OS X 10.4.11's /System/Library/Extensions/AppleNDRV/ATIDriver.bundle/Contents/MacOS/ATIDriver holds ATY,Piton
# 1.0.1f88 at 0x430370, byte for byte the driver in the Radeon 9600's own ROM. It is ATI's, so neither it nor
# anything built from it is committed. Output (gitignored):
#   piton-vbl.pef, vblk_syms.h           patch-piton-vbl.py's PEF and the fix's code offsets (keep them with the logs:
#                                        the logger names addresses as Piton+offset, and vblk_syms.h names the fix's)
#   ATI Piton Display Driver.bin         MacBinary: type 'ndrv', data fork = that PEF, cfrg (0) spanning it, 'vers' 1 =
#                                        1.0 (the PEF's own version stays 1.0.1f90), the ATI icon at -16455 with hasCustomIcon
#   STAMP.txt                            the fix's version, build and stamp, which Get Info does not show
# Every step is checked (the patcher verifies its own output; check-piton.py the package; scripts/check-vers.py that Get Info,
# Extensions Manager and Apple System Profiler show the number and nothing else).
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
r3xx=$(cd "$here/../.." && pwd)
build=${1:?usage: [ATIDRIVER=path] [STAMP=YYYYMMDDHHMMSS] build-extension.sh <build number> [--sleep-test]}
[[ "$build" =~ ^[0-9]+$ ]] || { echo "the build number must be a number" >&2; exit 1; }
opt=()
out="$here/build/ext"
what="fix"
case "${2:-}" in
    "") ;;
    --sleep-test) opt=(--sleep-test); out="$here/build/ext-sleep"; what="SLEEP TEST fix" ;;
    *) echo "unknown option $2" >&2; exit 1 ;;
esac
name="ATI Piton Display Driver"
want_ati=e5cf6d9af4e495a04a1b7ba60f39d6fa       # 10.4.11's ATIDriver
want_pef=264b5dd3e8e3e2309afe78b3025339f7       # ATY,Piton 1.0.1f88
pef_in="$here/build/in/ATY,Piton-1.0.1f88.pef"
rez="$HOME/Retro68-build/toolchain/bin/Rez"
rinc="$HOME/Retro68-build/toolchain/RIncludes"
icon="$r3xx/icons/ati_extension_icon.r"
# the checks shared with other projects: beside this folder's own scripts, or where this repository keeps them
checks="$r3xx/scripts"; [ -f "$checks/check-vers.py" ] || checks="$r3xx/../scripts"

if [ ! -f "$pef_in" ]; then
    ati=${ATIDRIVER:-}
    [ -n "$ati" ] || { echo "no $pef_in yet: set ATIDRIVER to the ATIDriver of Mac OS X 10.4.11" >&2; exit 1; }
    got=$(md5 -q "$ati")
    [ "$got" = "$want_ati" ] || { echo "ATIDriver md5 $got, expected $want_ati (not 10.4.11's?)" >&2; exit 1; }
    mkdir -p "$here/build/in"
    rm -f "$here/build/in/.carve.tmp"
    python3 -I "$r3xx/tools/ndrv_scan.py" carve "$ati" 0x430370 "$here/build/in/.carve.tmp"
    got=$(md5 -q "$here/build/in/.carve.tmp")
    [ "$got" = "$want_pef" ] || { echo "carved PEF md5 $got, expected $want_pef" >&2; exit 1; }
    mv -f "$here/build/in/.carve.tmp" "$pef_in"
fi

stamp=${STAMP:-$(date +%Y%m%d%H%M%S)}
fixver=$(sed -n 's/^#define VK_FIX_VERSION *\([0-9]*\).*/\1/p' "$here/vblk_layout.h")
[ -n "$fixver" ] || { echo "no VK_FIX_VERSION in vblk_layout.h" >&2; exit 1; }
mkdir -p "$out"
python3 -I "$here/patch-piton-vbl.py" "$pef_in" "$out/piton-vbl.pef" --build "$build" --stamp "$stamp" \
    --work "$out/pw" --syms "$out/vblk_syms.h" ${opt[@]+"${opt[@]}"}
len=$(wc -c < "$out/piton-vbl.pef" | tr -d ' ')
when="${stamp:0:4}-${stamp:4:2}-${stamp:6:2} ${stamp:8:2}:${stamp:10:2}"
tag="$what $fixver build $build ($when)"

bin="$out/$name.bin"
rez_bin="$out/.piton-rez.bin"
rm -f "$bin" "$rez_bin"
"$rez" -I "$rinc" -I "$r3xx/icons" -D "PEF_LENGTH=$len" "$here/piton-vbl.r" -t ndrv -c '????' --data "$out/piton-vbl.pef" -o "$rez_bin"
python3 -I "$r3xx/scripts/set-custom-icon.py" "$rez_bin" "$bin" --name "$name"
rm -f "$rez_bin"
python3 -I "$r3xx/scripts/check-icon.py" "$bin" "$icon"
python3 -I "$here/check-piton.py" "$bin" "$out/piton-vbl.pef" "$icon"
python3 -I "$checks/check-vers.py" "$bin" 1.0
python3 -I "$checks/check-desc.py" "$bin"
{ echo "$tag"; echo "BUILD=$build STAMP=$stamp"; } > "$out/STAMP.txt"
md5 "$bin" "$out/piton-vbl.pef"
echo "QEMU on these bytes: BUILD=$build STAMP=$stamp qtest/build-qtest.sh ${2:-}, then qtest/qemu-vblk-test.py"
