#!/bin/bash
# build-snowy.sh <ATIDriver> -- package Apple's ATY,Snowy display driver for Mac OS 9 on the iBook G4 Mid 2005.
#
# <ATIDriver> is /System/Library/Extensions/AppleNDRV/ATIDriver.bundle/Contents/MacOS/ATIDriver from Mac OS X 10.4.11.
# Output, in build/ (gitignored: the driver is Apple's, so it is not committed):
#   ATY,Snowy-1.0.0b188.pef        the driver, carved byte for byte at 0x40ED50 (136,722 bytes)
#   ATISnowyDriver_1.0d1.bin       MacBinary: "ATI Snowy Display Driver", type 'ndrv', data fork = that PEF,
#                                  cfrg (0) + vers (1) "1.0d1" alone, and ATI MPP Manager's icon at -16455
# Every step's result is checked; any mismatch stops the build with a non-zero status.
#
# The model is ../jasper/build-jasper.sh (the AlBook's Jasper package, on hardware since AlBook run 4).
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)
r3xx=$(cd "$here/../.." && pwd)
ati=${1:?usage: build-snowy.sh <path to Mac OS X 10.4.11 ATIDriver>}
out="$here/build"
rez="$HOME/Retro68-build/toolchain/bin/Rez"
rinc="$HOME/Retro68-build/toolchain/RIncludes"
num="1.0d1"
name="ATI Snowy Display Driver"

want_ati=e5cf6d9af4e495a04a1b7ba60f39d6fa   # 10.4.11 ATIDriver (the same file build-jasper.sh pins)
want_pef=d9116278cd915fba514fb3e9e8788614   # ATY,Snowy 1.0.0b188, 2005-06-07

mkdir -p "$out"
got=$(md5 -q "$ati")
[ "$got" = "$want_ati" ] || { echo "ATIDriver md5 $got, expected $want_ati (not 10.4.11's?)" >&2; exit 1; }

tmp="$out/.snowy-carve.tmp"
rm -f "$tmp"
python3 -I "$r3xx/tools/ndrv_scan.py" carve "$ati" 0x40ed50 "$tmp"
got=$(md5 -q "$tmp")
[ "$got" = "$want_pef" ] || { rm -f "$tmp"; echo "carved PEF md5 $got, expected $want_pef" >&2; exit 1; }
mv -f "$tmp" "$out/ATY,Snowy-1.0.0b188.pef"

bin="$out/ATISnowyDriver_$num.bin"
rez_bin="$out/.snowy-rez.bin"
rm -f "$bin" "$rez_bin"
"$rez" -I "$rinc" -I "$here" -I "$here/../jasper" "$here/snowy.r" -t ndrv -c '????' \
    --data "$out/ATY,Snowy-1.0.0b188.pef" -o "$rez_bin"

# The Finder icon, as the Jasper package wears it: Rez put the family at -16455 (jasper_icon.r); set-custom-icon.py
# sets hasCustomIcon, names the file and recomputes the MacBinary CRC, writing a new file.
scripts="$r3xx/scripts"
checks="$scripts"; [ -f "$checks/check-vers.py" ] || checks="$r3xx/../scripts"
python3 -I "$scripts/set-custom-icon.py" "$rez_bin" "$bin" --name "$name"
rm -f "$rez_bin"
python3 -I "$scripts/check-icon.py" "$bin" "$here/../jasper/jasper_icon.r"

python3 -I "$here/check-snowy.py" "$bin" "$out/ATY,Snowy-1.0.0b188.pef" "$num"
python3 -I "$checks/check-vers.py" "$bin" "$num" || { echo "FATAL: the 'vers' is not $num alone" >&2; exit 1; }
macbinary probe "$bin" || { echo "FATAL: Apple's macbinary refuses the file" >&2; exit 1; }
md5 "$bin"
