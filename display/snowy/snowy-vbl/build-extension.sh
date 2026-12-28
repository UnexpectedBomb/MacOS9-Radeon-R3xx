#!/bin/bash
# build-extension.sh <build number> -- the ATI Snowy Display Driver with the VBL fix (vblk.c), 1.0, for the iBook G4 Mid 2005.
# From the Jasper fix's script (../../jasper/jasper-vbl/build-extension.sh) and Piton's.
#
#   build-extension.sh 1                       output in build/ext/
#   STAMP=YYYYMMDDHHMMSS build-extension.sh 1  the same bytes again
#
# Input: ../build/ATY,Snowy-1.0.0b188.pef, carved by ../build-snowy.sh (md5 d9116278...; Apple's driver, so neither it nor
# anything built from it is committed). Output (gitignored):
#   snowy-vbl.pef, vblk_syms.h         patch-snowy-vbl.py's PEF and the fix's code offsets (keep them with the logs: the logger
#                                      names addresses as Snowy+offset, and vblk_syms.h names the fix's)
#   ATI Snowy Display Driver.bin       MacBinary: type 'ndrv', data fork = that PEF, cfrg (0) spanning it, 'vers' 1 = the number
#                                      alone, the description ('hfdr' -5696), ATI's icon at -16455 with hasCustomIcon
#   STAMP.txt                          the fix's version, build and stamp, which Get Info does not show
# Every step is checked (the patcher verifies its own output; ../check-snowy.py the package; scripts/check-vers.py and
# scripts/check-desc.py what Get Info, Extensions Manager and Apple System Profiler show).
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
snowy=$(cd "$here/.." && pwd)
r3xx=$(cd "$snowy/../.." && pwd)
build=${1:?usage: [STAMP=YYYYMMDDHHMMSS] build-extension.sh <build number>}
[[ "$build" =~ ^[0-9]+$ ]] || { echo "the build number must be a number" >&2; exit 1; }
num="1.0"
name="ATI Snowy Display Driver"
pef_in="$snowy/build/ATY,Snowy-1.0.0b188.pef"
out="$here/build/ext"
rez="$HOME/Retro68-build/toolchain/bin/Rez"
rinc="$HOME/Retro68-build/toolchain/RIncludes"
icon="$r3xx/icons/ati_extension_icon.r"
# the checks shared with other projects: beside this folder's own scripts, or where this repository keeps them
checks="$r3xx/scripts"; [ -f "$checks/check-vers.py" ] || checks="$r3xx/../scripts"
[ -f "$pef_in" ] || { echo "no $pef_in: run ../build-snowy.sh <10.4.11 ATIDriver> first" >&2; exit 1; }

stamp=${STAMP:-$(date +%Y%m%d%H%M%S)}
[[ "$stamp" =~ ^[0-9]{14}$ ]] || { echo "STAMP must be YYYYMMDDHHMMSS" >&2; exit 1; }
fixver=$(sed -n 's/^#define VK_FIX_VERSION *\([0-9]*\).*/\1/p' "$here/vblk_layout.h")
[ -n "$fixver" ] || { echo "no VK_FIX_VERSION in vblk_layout.h" >&2; exit 1; }
mkdir -p "$out"
python3 -I "$here/patch-snowy-vbl.py" "$pef_in" "$out/snowy-vbl.pef" --build "$build" --stamp "$stamp" \
    --work "$out/pw" --syms "$out/vblk_syms.h"
len=$(wc -c < "$out/snowy-vbl.pef" | tr -d ' ')
when="${stamp:0:4}-${stamp:4:2}-${stamp:6:2} ${stamp:8:2}:${stamp:10:2}"
tag="VBL fix $fixver build $build ($when)"

bin="$out/$name.bin"
rez_bin="$out/.snowy-rez.bin"
rm -f "$bin" "$rez_bin"
"$rez" -I "$rinc" -I "$r3xx/icons" -D "PEF_LENGTH=$len" "$here/snowy-vbl.r" -t ndrv -c '????' --data "$out/snowy-vbl.pef" -o "$rez_bin"
python3 -I "$r3xx/scripts/set-custom-icon.py" "$rez_bin" "$bin" --name "$name"
rm -f "$rez_bin"
python3 -I "$r3xx/scripts/check-icon.py" "$bin" "$icon"
python3 -I "$snowy/check-snowy.py" "$bin" "$out/snowy-vbl.pef" "$num"
python3 -I "$checks/check-vers.py" "$bin" "$num"
python3 -I "$checks/check-desc.py" "$bin"
macbinary probe "$bin" || { echo "FATAL: Apple's macbinary refuses the file" >&2; exit 1; }
{ echo "$name $num: $tag"; echo "BUILD=$build STAMP=$stamp"; } > "$out/STAMP.txt"
md5 "$bin" "$out/snowy-vbl.pef"
echo "QEMU on these bytes: BUILD=$build STAMP=$stamp qtest/build-qtest.sh, then qtest/qemu-vblk-test.py"
