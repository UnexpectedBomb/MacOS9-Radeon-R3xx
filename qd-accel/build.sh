#!/bin/bash
# build.sh -- ATI R3xx 2D Accelerator: a 68K loader INIT + a PowerPC fragment in one extension file (DESIGN.md).
#   0. the sources agree: init68k.c and r3qa.c carry the same name, version, log name and log cap, and the name is NAME's
#   1. init68k.flt   m68k-apple-macos-gcc -Wl,--mac-flat (the Gamma Fix's 68K recipe); any warning fails the build
#   2. r3qa.pef      powerpc-apple-macos-gcc -nostdlib, one export (exports.txt), MakePEF (NV34 QD Accel's recipe);
#                    any warning fails the build; check-pef-exports.py confirms the export resolves
#   3. "ATI R3xx 2D Accelerator.bin"  Rez: 'INIT' 128 (sysheap, locked) + 'R3qa' 128 + 'vers' 1 + 'hfdr' -5696, type INIT,
#                    creator RSED; also a fork-ful "ATI R3xx 2D Accelerator" for the QEMU script and a .dsk. "ATI R3xx QD
#                    Accel" until 2026-12-26, "R3xx QD Accel" until 2026-11-26: a copy under either name must be taken out
#                    of Extensions by hand. The custom icon ("ATI Extension", ../icons/README.md): the family from r3qa.r,
#                    hasCustomIcon from scripts/set-custom-icon.py, checked by scripts/check-icon.py
#   4. check-package.py  refuses the package unless name, type, both code resources' bytes and the INIT attributes
#                    agree with the source; scripts/check-vers.py unless Get Info, Extensions Manager and Apple System
#                    Profiler show QA_VER and nothing else; scripts/check-desc.py unless Extensions Manager's description
#                    is well made. That .bin is the file to stage and to ship
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
RB="$HOME/Retro68-build"
M68KGCC="$RB/toolchain-m68k/bin/m68k-apple-macos-gcc"
PPCGCC="$RB/toolchain/bin/powerpc-apple-macos-gcc"
MAKEPEF="$RB/toolchain/bin/MakePEF"
REZ="$RB/toolchain/bin/Rez"
RINC="$RB/toolchain-m68k/m68k-apple-macos/RIncludes"
LIBRETRO_R="$HOME/Retro68/libretro"
# the checks shared with other projects: beside this folder's own scripts, or where this repository keeps them
CHECKS="$HERE/../scripts"; [ -f "$CHECKS/check-vers.py" ] || CHECKS="$HERE/../../scripts"
PEFCHECK="$HERE/../scripts/check-pef-exports.py"
BD="${BD:-$HERE/build}"
NAME="ATI R3xx 2D Accelerator"

defstr() { sed -n "s/^#define $1 *\"\([^\"]*\)\".*/\1/p" "$HERE/$2"; }    # defstr MACRO FILE: a string #define's value
VER="$(defstr QA_VER r3qa.c)"
VER68="$(defstr QA_VER init68k.c)"
[ -n "$VER" ] || { echo "FATAL: no QA_VER in r3qa.c"; exit 1; }
[ "$VER" = "$VER68" ] || { echo "FATAL: QA_VER differs: r3qa.c $VER, init68k.c $VER68"; exit 1; }
# the extension's name, and the log both write. The loader's own copies matter only when the extension could not start,
# so a stale one would show up only when somebody needs that line
for f in r3qa.c init68k.c; do
    [ "$(defstr QA_NAME $f)" = "$NAME" ] || { echo "FATAL: QA_NAME in $f is '$(defstr QA_NAME $f)', not '$NAME'"; exit 1; }
done
LOG="$(defstr QA_LOG r3qa.c)"
[ -n "$LOG" ] && [ "$LOG" = "$(defstr QA_LOG init68k.c)" ] || \
    { echo "FATAL: QA_LOG differs: r3qa.c '$LOG', init68k.c '$(defstr QA_LOG init68k.c)'"; exit 1; }
PREV="$(defstr QA_LOG_PREV r3qa.c)"
[ "$PREV" = "$LOG (previous)" ] && [ ${#PREV} -le 31 ] || { echo "FATAL: QA_LOG_PREV '$PREV' (${#PREV} characters; 31 at most)"; exit 1; }
# the log's hard cap (10 MB at most for any log): the loader and the fragment write the same file
CAP="$(sed -n 's/^#define kLogFileCap *\([0-9]*\)L.*/\1/p' "$HERE/r3qa.c")"
CAP68="$(sed -n 's/^#define kLogFileCap *\([0-9]*\)L.*/\1/p' "$HERE/init68k.c")"
[ -n "$CAP" ] && [ "$CAP" = "$CAP68" ] || { echo "FATAL: kLogFileCap differs: r3qa.c '$CAP', init68k.c '$CAP68'"; exit 1; }
[ "$CAP" -le 5242880 ] || { echo "FATAL: kLogFileCap $CAP: the log and its (previous) must stay within 10 MB together"; exit 1; }
[ -f "$LIBRETRO_R/Retro68.r" ] || { echo "FATAL: Retro68.r not in $LIBRETRO_R"; exit 1; }
mkdir -p "$BD"

echo "=== 1. init68k.flt ($VER) ==="
if ! "$M68KGCC" -Wall -Wextra -Wno-multichar -O2 -ffunction-sections -fdata-sections -Wl,--mac-flat -Wl,-gc-sections \
        "$HERE/init68k.c" -o "$BD/init68k.flt" 2> "$BD/cc68k.log"; then
    cat "$BD/cc68k.log"; echo "FATAL: the loader did not compile"; exit 1
fi
if command grep -q 'warning' "$BD/cc68k.log"; then cat "$BD/cc68k.log"; echo "FATAL: warnings in init68k.c"; exit 1; fi
ls -l "$BD/init68k.flt"

echo "=== 2. r3qa.pef ==="
CFLAGS=(-O2 -Wall -Wextra -Wno-multichar -ffreestanding -fno-builtin -fno-tree-loop-distribute-patterns)
if ! "$PPCGCC" "${CFLAGS[@]}" -c "$HERE/r3qa.c" -o "$BD/r3qa.o" 2> "$BD/ccppc.log"; then
    cat "$BD/ccppc.log"; echo "FATAL: the fragment did not compile"; exit 1
fi
if command grep -q 'warning' "$BD/ccppc.log"; then cat "$BD/ccppc.log"; echo "FATAL: warnings in r3qa.c"; exit 1; fi
if ! "$PPCGCC" -nostartfiles -nostdlib -Wl,-bE:"$HERE/exports.txt" -Wl,-bnoentry "$BD/r3qa.o" \
        -lDriverServicesLib -lNameRegistryLib -lInterfaceLib -o "$BD/r3qa.xcoff" 2> "$BD/ld.log"; then
    cat "$BD/ld.log"; echo "FATAL: the fragment did not link"; exit 1
fi
"$MAKEPEF" "$BD/r3qa.xcoff" -o "$BD/r3qa.pef"
ls -l "$BD/r3qa.pef"
if [ -f "$PEFCHECK" ]; then
    python3 -I "$PEFCHECK" "$BD/r3qa.pef" || { echo "FATAL: check-pef-exports.py"; exit 1; }
else
    echo "(check-pef-exports.py not found at $PEFCHECK; one export cannot hit the hash bug, which needs ten)"
fi

echo "=== 3. Rez ==="
cp "$HERE/r3qa.r" "$BD/pack.r"
rm -f "$BD/$NAME.bin" "$BD/$NAME.dsk" "$BD/$NAME"
( cd "$BD" && "$REZ" -I"$LIBRETRO_R" -I"$RINC" -I"$HERE/../icons" pack.r -o "$NAME.bin" --cc "$NAME.dsk" --cc "$NAME" \
    -t INIT -c RSED )
ls -l "$BD/$NAME.bin"
# The custom icon (../icons/README.md): Rez put the family at -16455; set-custom-icon.py sets hasCustomIcon and
# recomputes the MacBinary CRC (on a renamed copy: it writes a new file), and the fork-ful copy for QEMU gets the flag
# in its FinderInfo (bytes 8-9 = fdFlags). The .dsk is not staged and keeps Rez's flags.
mv "$BD/$NAME.bin" "$BD/$NAME.rez.bin"
python3 -I "$HERE/../scripts/set-custom-icon.py" "$BD/$NAME.rez.bin" "$BD/$NAME.bin" --name "$NAME"
rm -f "$BD/$NAME.rez.bin"
FI="$(xattr -px com.apple.FinderInfo "$BD/$NAME" | tr -d ' \n')"
FI="$(python3 -I -c 'import sys; h=bytearray.fromhex(sys.argv[1]); h[8]|=0x04; print(h.hex())' "$FI")"
xattr -wx com.apple.FinderInfo "$FI" "$BD/$NAME"

echo "=== 4. check ==="
python3 -I "$HERE/check-package.py" "$BD/$NAME.bin" "$BD/init68k.flt" "$BD/r3qa.pef" "$NAME"
python3 -I "$CHECKS/check-vers.py" "$BD/$NAME.bin" "$VER"
python3 -I "$CHECKS/check-desc.py" "$BD/$NAME.bin"
python3 -I "$HERE/../scripts/check-icon.py" "$BD/$NAME.bin" "$HERE/../icons/ati_extension_icon.r"
[ "$(xattr -p com.apple.FinderInfo "$BD/$NAME" 2>/dev/null | head -c 4)" = "INIT" ] || \
    { echo "FATAL: the fork-ful copy has no INIT FinderInfo"; exit 1; }
[ $(( 0x$(xattr -px com.apple.FinderInfo "$BD/$NAME" | tr -d ' \n' | cut -c17-18) & 4 )) = 4 ] || \
    { echo "FATAL: the fork-ful copy lacks hasCustomIcon"; exit 1; }

echo "=== done: $NAME.bin ($VER, $(wc -c < "$BD/$NAME.bin" | tr -d ' ') bytes) md5 $(md5 -q "$BD/$NAME.bin") ==="
