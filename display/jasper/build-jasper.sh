#!/bin/bash
# build-jasper.sh <ATIDriver> -- package Apple's ATY,Jasper display driver for Mac OS 9.
#
# <ATIDriver> is /System/Library/Extensions/AppleNDRV/ATIDriver.bundle/Contents/MacOS/ATIDriver from Mac OS X 10.4.11.
# Output, in build/ (gitignored: the driver is Apple's, so it is not committed):
#   ATY,Jasper-1.0.0b226.pef      the driver, carved byte for byte at 0x2E8510 (150,434 bytes)
#   ATI Jasper Display Driver.bin MacBinary: type 'ndrv', data fork = that PEF, cfrg (0) + vers (1, 2),
#                                 and ATI MPP Manager's icon at -16455 with hasCustomIcon set (2026-12-20)
# Every step's result is checked; any mismatch stops the build with a non-zero status.
#
# Run 4's build was "Jasper Display Driver.bin" (196b895a): the same two forks under an older name.
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)
r3xx=$(cd "$here/../.." && pwd)
ati=${1:?usage: build-jasper.sh <path to Mac OS X 10.4.11 ATIDriver>}
out="$here/build"
rez="$HOME/Retro68-build/toolchain/bin/Rez"
rinc="$HOME/Retro68-build/toolchain/RIncludes"

want_ati=e5cf6d9af4e495a04a1b7ba60f39d6fa   # 10.4.11 ATIDriver
want_pef=9586b44f7aad5f935607529c217ce077   # ATY,Jasper 1.0.0b226, 2005-11-14

mkdir -p "$out"
got=$(md5 -q "$ati")
[ "$got" = "$want_ati" ] || { echo "ATIDriver md5 $got, expected $want_ati (not 10.4.11's?)" >&2; exit 1; }

tmp="$out/.jasper-carve.tmp"
rm -f "$tmp"
python3 -I "$r3xx/tools/ndrv_scan.py" carve "$ati" 0x2e8510 "$tmp"
got=$(md5 -q "$tmp")
[ "$got" = "$want_pef" ] || { rm -f "$tmp"; echo "carved PEF md5 $got, expected $want_pef" >&2; exit 1; }
mv -f "$tmp" "$out/ATY,Jasper-1.0.0b226.pef"

bin="$out/ATI Jasper Display Driver.bin"
rez_bin="$out/.jasper-rez.bin"
rm -f "$bin" "$rez_bin"
"$rez" -I "$rinc" -I "$here" "$here/jasper.r" -t ndrv -c '????' \
    --data "$out/ATY,Jasper-1.0.0b226.pef" -o "$rez_bin"

# The Finder icon, as the Keyboard Backlight Extension wears its own: Rez put the family at -16455 (jasper_icon.r);
# set-custom-icon.py sets hasCustomIcon, names the file and recomputes the MacBinary CRC, writing a new file.
scripts="$r3xx/scripts"
python3 -I "$scripts/set-custom-icon.py" "$rez_bin" "$bin" --name "ATI Jasper Display Driver"
rm -f "$rez_bin"
python3 -I "$scripts/check-icon.py" "$bin" "$here/jasper_icon.r"

python3 -I "$here/check-jasper.py" "$bin" "$out/ATY,Jasper-1.0.0b226.pef"
md5 "$bin"
