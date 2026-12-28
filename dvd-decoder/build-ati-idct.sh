#!/bin/bash
# build-ati-idct.sh -- ATI DVD Decoder (named ATI IDCT Stand-in through 0.2d2), packed by Rez. Written 2026-12-18
# (Apple DVD Player on the AlBook). Through 0.2d2 the file names carried the version; from 1.0 Get Info does.
#
#   ./build-ati-idct.sh   -> build/ATI DVD Decoder        the decoder (fork-ful) and its .bin
#                            build/ATI DVD Decoder DIAG   the capture twin: QEMU ONLY, never shipped
#   ./build-ati-idct.sh --pack <validated ATI DVD Decoder .bin>
#                         -> build/ATI DVD Decoder        that build's PEF, its data fork byte for byte, packed again
#                                                         with this ati_idct.r: no compile, no twin. For a change to
#                                                         the resource fork alone, so that the code stays the code
#                                                         that was tested (2026-12-20: the icon, added to the 1.0
#                                                         that shipped; 2026-12-26: Get Info's text, the number
#                                                         alone, and Extensions Manager's description).
#
#   1. host tests        host/test_idct (IEEE 1180-1990), test_mc (mpeg_core's macroblock cases), test_draw
#                        (draw_core.h against 0.2d1's draw, bit for bit, and against ATI's subpicture mapping):
#                        nothing builds if they fail
#   2. PowerPC fragments ati_idct.pef, ati_idct_diag.pef (cmake: MakePEF, then init -> LIBRARY_Init, term ->
#                        LIBRARY_Close)
#   3. the export check  check-pef-exports.py on both: every one of the 41 exports must be findable by CFM (the
#                        MakePEF export-hash bug strands symbols at ten or more exports; this checks the invariant)
#   4. Rez               cfrg "ATI IDCT" + vers (+ the decoder's icon family at -16455), the PEF as the data fork,
#                        type shlb / creator IDCs
#   5. the custom icon   ATI Resource Manager's (since 2026-12-20): hasCustomIcon set on the .bin (with
#                        its name and CRC) and on the fork-ful copy, then check-icon.py; the twin keeps the plain icon
#   6. what OS 9 shows   check-vers.py: the number alone in Get Info, Extensions Manager and Apple System Profiler;
#                        check-desc.py: the description under Extensions Manager's "Show Item Information"
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$HERE"                                    # the repository's top: the folder whose scripts/ has the tools
while [ ! -f "$ROOT/scripts/check-pef-exports.py" ] && [ "$ROOT" != "/" ]; do ROOT="$(dirname "$ROOT")"; done
SCRIPTS="$ROOT/scripts"                         # check-pef-exports.py, set-custom-icon.py, check-icon.py, check-vers.py ...
RB="$HOME/Retro68-build"
REZ="$RB/toolchain/bin/Rez"
RINC="$RB/toolchain/powerpc-apple-macos/RIncludes"
TC="$RB/toolchain/powerpc-apple-macos/cmake/retroppc.toolchain.cmake"
BD="$HERE/build"
VERS="1.0"                       # must match kVers in ati_idct.c and both vers in ati_idct.r (checked below)
NAME="ATI DVD Decoder"           # since 2026-12-20; through 0.2d2 "ATI IDCT Stand-in $VERS"
DIAG="$NAME DIAG"
command grep -q "#define kVers       \"$VERS\"" "$HERE/ati_idct.c" || { echo "!! ati_idct.c is not $VERS"; exit 1; }
[ "$(command grep -c "\"$VERS" "$HERE/ati_idct.r")" -eq 4 ] || { echo "!! ati_idct.r is not $VERS throughout"; exit 1; }

PACK=""
if [ "${1:-}" = "--pack" ]; then
    PACK="${2:?usage: build-ati-idct.sh [--pack <validated ATI DVD Decoder .bin>]}"
    [ -f "$PACK" ] || { echo "!! no such file: $PACK"; exit 1; }
fi

mkdir -p "$BD"
if [ -n "$PACK" ]; then
    # The PEF comes out first: the .bin given may be build/'s own, which the rm below removes.
    python3 -I -c 'import struct, sys
b = open(sys.argv[1], "rb").read()
if len(b) < 128 or b[0] != 0 or b[65:73] != b"shlbIDCs":
    sys.exit("!! %s is not a MacBinary shlb/IDCs file" % sys.argv[1])
n = struct.unpack(">I", b[83:87])[0]
open(sys.argv[2], "wb").write(b[128:128 + n])' "$PACK" "$BD/.pack.pef"
    rm -f "$BD/ati_idct.pef" "$BD/$NAME" "$BD/$NAME.bin" "$BD/$NAME.dsk"
    mv "$BD/.pack.pef" "$BD/ati_idct.pef"
    echo "=== 1, 2. skipped: the PEF is the data fork of $PACK (md5 $(md5 -q "$BD/ati_idct.pef"))"
    echo "=== 3. export check ==="
    python3 -I "$SCRIPTS/check-pef-exports.py" "$BD/ati_idct.pef"
else
    rm -f "$BD"/ati_idct*.pef "$BD/$NAME" "$BD/$NAME.bin" "$BD/$NAME.dsk" "$BD/$DIAG" "$BD/$DIAG.bin" "$BD/$DIAG.dsk"

    echo "=== 1. host tests ==="
    for t in test_idct test_mc test_draw; do
        cc -O2 -Wall -Wextra -o "$BD/$t" "$HERE/host/$t.c" -lm
        "$BD/$t" > "$BD/$t.log" 2>&1 || { cat "$BD/$t.log"; echo "!! the host test $t failed"; exit 1; }
        tail -1 "$BD/$t.log"
    done

    echo "=== 2. PowerPC fragments ==="
    cmake -S "$HERE" -B "$BD" -DCMAKE_TOOLCHAIN_FILE="$TC" >/dev/null
    if ! cmake --build "$BD" --target ati_idct_pefs > "$BD/pef-build.log" 2>&1; then
        cat "$BD/pef-build.log"; echo "!! the fragments did not build"; exit 1
    fi
    command grep -E "warning|patch-pef" "$BD/pef-build.log" || true
    if command grep -q "warning:" "$BD/pef-build.log"; then echo "!! the compiler warns: see above"; exit 1; fi
    ls -l "$BD/ati_idct.pef" "$BD/ati_idct_diag.pef"

    echo "=== 3. export check ==="
    python3 -I "$SCRIPTS/check-pef-exports.py" "$BD/ati_idct.pef"
    python3 -I "$SCRIPTS/check-pef-exports.py" "$BD/ati_idct_diag.pef"
    n=$(tr -d '\r' < "$HERE/ati_idct.exp" | command grep -c .)
    echo "the .exp lists $n names"
fi

echo "=== 4. Rez ==="
( cd "$BD" && "$REZ" -I"$RINC" -I"$HERE" "$HERE/ati_idct.r" -o "$NAME.bin" --cc "$NAME.dsk" --cc "$NAME" \
    -t shlb -c IDCs --data ati_idct.pef )
if [ -z "$PACK" ]; then
    ( cd "$BD" && "$REZ" -I"$RINC" -D DIAG "$HERE/ati_idct.r" -o "$DIAG.bin" --cc "$DIAG.dsk" --cc "$DIAG" \
        -t shlb -c IDCs --data ati_idct_diag.pef )
fi

# As the Keyboard Backlight Extension wears its icon: Rez put the family at -16455 (ati_dvd_decoder_icon.r);
# set-custom-icon.py sets hasCustomIcon and recomputes the MacBinary CRC, writing a new file, and the fork-ful copy
# (QEMU's) gets the flag in its FinderInfo (bytes 8-9 = fdFlags). The .dsk keeps Rez's.
echo "=== 5. the custom icon ==="
mv "$BD/$NAME.bin" "$BD/$NAME.rez.bin"
python3 -I "$SCRIPTS/set-custom-icon.py" "$BD/$NAME.rez.bin" "$BD/$NAME.bin" --name "$NAME"
rm -f "$BD/$NAME.rez.bin"
FI="$(xattr -px com.apple.FinderInfo "$BD/$NAME" | tr -d ' \n')"
FI="$(python3 -I -c 'import sys; h=bytearray.fromhex(sys.argv[1]); h[8]|=0x04; print(h.hex())' "$FI")"
xattr -wx com.apple.FinderInfo "$FI" "$BD/$NAME"
python3 -I "$SCRIPTS/check-icon.py" "$BD/$NAME.bin" "$HERE/ati_dvd_decoder_icon.r"
[ "$(xattr -p com.apple.FinderInfo "$BD/$NAME" 2>/dev/null | head -c 8)" = "shlbIDCs" ] || \
    { echo "!! the fork-ful copy is not shlb/IDCs"; exit 1; }
[ $(( 0x$(xattr -px com.apple.FinderInfo "$BD/$NAME" | tr -d ' \n' | cut -c17-18) & 4 )) = 4 ] || \
    { echo "!! the fork-ful copy lacks hasCustomIcon"; exit 1; }

echo "=== 6. the version: the number alone in Get Info, Extensions Manager and ASP (the rule of 2026-12-22) ==="
python3 -I "$SCRIPTS/check-vers.py" "$BD/$NAME.bin" "$VERS" || { echo "!! the 'vers' is not $VERS alone"; exit 1; }
python3 -I "$SCRIPTS/check-desc.py" "$BD/$NAME.bin" || { echo "!! no good description for Extensions Manager"; exit 1; }
if [ -n "$PACK" ]; then
    python3 -I -c 'import hashlib, struct, sys
d = [open(p, "rb").read() for p in sys.argv[1:3]]
f = [b[128:128 + struct.unpack(">I", b[83:87])[0]] for b in d]
if f[0] != f[1]:
    sys.exit("!! the data fork changed in packing")
print("the data fork is the given file'"'"'s, byte for byte (md5 %s)" % hashlib.md5(f[1]).hexdigest())' \
        "$PACK" "$BD/$NAME.bin"
    ls -l "$BD/$NAME.bin" "$BD/$NAME"
    echo "=== done (packed): $NAME: .bin $(md5 -q "$BD/$NAME.bin"), pef $(md5 -q "$BD/ati_idct.pef") ==="
else
    ls -l "$BD/$NAME.bin" "$BD/$NAME" "$BD/$DIAG.bin" "$BD/$DIAG"
    echo "=== done: $NAME: .bin $(md5 -q "$BD/$NAME.bin"), pef $(md5 -q "$BD/ati_idct.pef")"
    echo "          $DIAG: .bin $(md5 -q "$BD/$DIAG.bin"), pef $(md5 -q "$BD/ati_idct_diag.pef") ==="
fi
