#!/bin/bash
# build-extension.sh <build number> -- the ATI Jasper Display Driver with the VBL fix.
#
# Two packages around the same kind of PEF:
#   build-extension.sh <build>                                 for a hardware run; output in build/ext/
#   RELEASE=1.0 STAMP=20261221222436 build-extension.sh 2      a release; output in build/release/
# A release holds the very code a hardware run tested, so it is built from that run's build number and stamp, and the
# PEF must come out with that run's md5 (tested_pef below) or the script stops. Only the 'vers' resource differs.
#
# Input: ../build/ATY,Jasper-1.0.0b226.pef, carved by ../build-jasper.sh (md5 9586b44f...; Apple's driver,
# so it is not committed). Output (gitignored):
#   jasper-vbl.pef, vblk_syms.h        patch-jasper-vbl.py's PEF and the fix's code offsets (keep them with the logs:
#                                      the logger names addresses as Jasper+offset, and vblk_syms.h names the fix's)
#   ATI Jasper Display Driver.bin      MacBinary: type 'ndrv', data fork = that PEF, cfrg (0) spanning it, ATI MPP
#                                      Manager's icon at -16455 with hasCustomIcon (jasper-vbl.r), the description
#                                      Extensions Manager shows ('hfdr' -5696, since 2026-12-26), and
#                                      - for a hardware run: 'vers' 1/2 = 1.0.0b226, the fix's stamp in the long strings
#                                      - a release: 'vers' 1 = 1.0, the number alone, no 'vers' 2 (up to 2026-12-28 it said
#                                        "v1.0")
# Every step is checked (the patcher verifies its own output; check-jasper.py the package; check-desc.py the description).
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
display=$(cd "$here/.." && pwd)
r3xx=$(cd "$display/../.." && pwd)
build=${1:?usage: [RELEASE=1.0 STAMP=YYYYMMDDHHMMSS] build-extension.sh <build number>}
[[ "$build" =~ ^[0-9]+$ ]] || { echo "the build number must be a number" >&2; exit 1; }
release=${RELEASE:-}
tested_pef=fb1872e7248d4796a2dc252d18e2e4be     # build 2, STAMP=20261221222436: run 55, 2026-12-21, on the AlBook
pef_in="$display/build/ATY,Jasper-1.0.0b226.pef"
out="$here/build/ext"
if [ -n "$release" ]; then
    [[ "$release" =~ ^[0-9]\.[0-9](\.[0-9])?$ ]] || { echo "RELEASE must be like 1.0 or 1.0.1" >&2; exit 1; }
    [ -n "${STAMP:-}" ] || { echo "a release needs the tested build's STAMP" >&2; exit 1; }
    out="$here/build/release"
fi
rez="$HOME/Retro68-build/toolchain/bin/Rez"
rinc="$HOME/Retro68-build/toolchain/RIncludes"
scripts="$r3xx/scripts"
# the checks shared with other projects: beside this folder's own scripts, or where this repository keeps them
checks="$r3xx/scripts"; [ -f "$checks/check-vers.py" ] || checks="$r3xx/../scripts"
stamp=${STAMP:-$(date +%Y%m%d%H%M%S)}
fixver=$(sed -n 's/^#define VK_FIX_VERSION *\([0-9]*\).*/\1/p' "$here/vblk_layout.h")
[ -n "$fixver" ] || { echo "no VK_FIX_VERSION in vblk_layout.h" >&2; exit 1; }

mkdir -p "$out"
python3 -I "$here/patch-jasper-vbl.py" "$pef_in" "$out/jasper-vbl.pef" --build "$build" --stamp "$stamp" \
    --work "$out/pw" --syms "$out/vblk_syms.h"
len=$(wc -c < "$out/jasper-vbl.pef" | tr -d ' ')
when="${stamp:0:4}-${stamp:4:2}-${stamp:6:2} ${stamp:8:2}:${stamp:10:2}"
tag="VBL fix $fixver build $build ($when)"
if [ -n "$release" ]; then
    got=$(md5 -q "$out/jasper-vbl.pef")
    [ "$got" = "$tested_pef" ] || { echo "the PEF is $got, not the tested $tested_pef: not a release" >&2; exit 1; }
    minor=${release#*.}
    bug=0
    [[ "$minor" == *.* ]] && bug=${minor#*.}
    version=(-D "RELEASE_MAJOR=0x0${release%%.*}" -D "RELEASE_MINOR=0x${minor%%.*}$bug" -D "RELEASE_TEXT=\"$release\"")
    want=(--release "$release")
else
    long1="1.0.0b226 + $tag: Apple's ATY,Jasper driver from Mac OS X 10.4.11 with the VBL watchdog, for Mac OS 9 on the AlBook"
    long2="Mobility Radeon 9700 display modes; $tag"
    version=(-D "VBL_LONG1=\"$long1\"" -D "VBL_LONG2=\"$long2\"")
    want=("$tag")
fi

bin="$out/ATI Jasper Display Driver.bin"
rez_bin="$out/.jasper-rez.bin"
rm -f "$bin" "$rez_bin"
"$rez" -I "$rinc" -I "$display" -D "PEF_LENGTH=$len" "${version[@]}" \
    "$here/jasper-vbl.r" -t ndrv -c '????' --data "$out/jasper-vbl.pef" -o "$rez_bin"
python3 -I "$scripts/set-custom-icon.py" "$rez_bin" "$bin" --name "ATI Jasper Display Driver"
rm -f "$rez_bin"
python3 -I "$scripts/check-icon.py" "$bin" "$display/jasper_icon.r"
python3 -I "$display/check-jasper.py" "$bin" "$out/jasper-vbl.pef" "${want[@]}"
[ -z "$release" ] || python3 -I "$checks/check-vers.py" "$bin" "$release"
python3 -I "$checks/check-desc.py" "$bin"
{ echo "$tag"; echo "BUILD=$build STAMP=$stamp"; [ -z "$release" ] || echo "RELEASE=$release"; } > "$out/STAMP.txt"
md5 "$bin" "$out/jasper-vbl.pef"
[ -n "$release" ] || echo "QEMU on these bytes: BUILD=$build STAMP=$stamp qtest/build-qtest.sh, then qtest/qemu-vblk-test.py"
