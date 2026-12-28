#!/bin/bash
# build.sh -- ATI R3xx 3D Accelerator, the RAVE engine library
#   0. rv.h, rv.r and rv_main.c agree on the name, the version and the log's cap
#   1. rv.pef        powerpc-apple-macos-gcc -nostdlib, two exports (exports.txt), MakePEF; any warning fails the build
#   2. init/term     tools/pef-setinit.py sets the PEF's CFM init (R3RaveInit) and termination (R3RaveTerm) routines
#                    (MakePEF does not; RAVE engines register from their init routine)
#   3. "ATI R3xx 3D Accelerator.bin"  Rez: the PEF as the data fork, 'cfrg' 0 (a shared library in the data fork),
#                    'vers' 1, the description and the icon; type 'shlb', creator 'tnsl'. Also a copy with its forks for
#                    an emulator's disk, and a .dsk
#   4. the checks    check-package.py: type, creator, data fork, 'cfrg' and init routine agree with the source;
#                    scripts/check-vers.py: Get Info, Extensions Manager and Apple System Profiler show the number and
#                    nothing else; scripts/check-desc.py: Extensions Manager's description; scripts/check-icon.py
# The output goes to build/, or to the folder BD names. The four RV_DIAG switches are builds for finding faults on a test
# machine; the release has all of them off, and one of them (RV_DIAG32) needs a table that is not in this repository.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
SCRIPTS="$HERE/../scripts"
RB="$HOME/Retro68-build"
PPCGCC="$RB/toolchain/bin/powerpc-apple-macos-gcc"
MAKEPEF="$RB/toolchain/bin/MakePEF"
REZ="$RB/toolchain/bin/Rez"
RINC="$RB/toolchain-m68k/m68k-apple-macos/RIncludes"
BD="${BD:-$HERE/build}"
NAME="ATI R3xx 3D Accelerator"

echo "=== 0. the sources agree ==="
[ "$(sed -n 's/^#define RV_NAME *"\([^"]*\)".*/\1/p' "$HERE/rv.h")" = "$NAME" ] || { echo "FATAL: rv.h's RV_NAME is not $NAME"; exit 1; }
VER="$(sed -n 's/^#define RV_VER *"\([^"]*\)".*/\1/p' "$HERE/rv.h")"
[ -n "$VER" ] || { echo "FATAL: no RV_VER in rv.h"; exit 1; }
for s in $(sed -n 's/^    "\([0-9][^"]*\)",$/\1/p' "$HERE/rv.r"); do
    [ "$s" = "$VER" ] || { echo "FATAL: rv.r's 'vers' short string $s is not rv.h's RV_VER $VER"; exit 1; }
done
CAP="$(sed -n 's/^#define kLogFileCap *\([0-9]*\)L.*/\1/p' "$HERE/rv_main.c")"
[ -n "$CAP" ] && [ "$CAP" -le 5242880 ] || { echo "FATAL: kLogFileCap '$CAP': the log and its (previous) must each stay within 5 MB"; exit 1; }
mkdir -p "$BD"

echo "=== 1. rv.pef ($VER) ==="
CFLAGS=(-O2 -Wall -Wextra -Wno-multichar -ffreestanding -fno-builtin -fno-tree-loop-distribute-patterns -I"$HERE"
        -DRV_DIAG28=0 -DRV_DIAG29=0 -DRV_DIAG32=0 -DRV_DIAG35=0)
OBJS=()
: > "$BD/ccppc.log"
for f in rv_fmt rv_pure rv_seq rv_ring rv_hw rv_main; do    # (rv_main.c includes the rest)
    if ! "$PPCGCC" "${CFLAGS[@]}" -c "$HERE/$f.c" -o "$BD/$f.o" 2>> "$BD/ccppc.log"; then
        cat "$BD/ccppc.log"; echo "FATAL: $f.c did not compile"; exit 1
    fi
    OBJS+=("$BD/$f.o")
done
if command grep -q 'warning' "$BD/ccppc.log"; then cat "$BD/ccppc.log"; echo "FATAL: warnings"; exit 1; fi
if ! "$PPCGCC" -nostartfiles -nostdlib -Wl,-bE:"$HERE/exports.txt" -Wl,-bnoentry "${OBJS[@]}" \
        -lQuickDraw3DRAVELib -lDriverServicesLib -lNameRegistryLib -lPCILib -lInterfaceLib -o "$BD/rv.xcoff" 2> "$BD/ld.log"; then
    cat "$BD/ld.log"; echo "FATAL: the library did not link"; exit 1
fi
"$MAKEPEF" "$BD/rv.xcoff" -o "$BD/rv.pef"
ls -l "$BD/rv.pef"

echo "=== 2. the init and termination routines ==="
python3 -I "$HERE/tools/pef-setinit.py" "$BD/rv.pef" R3RaveInit R3RaveTerm
python3 -I "$SCRIPTS/check-pef-exports.py" "$BD/rv.pef" || { echo "FATAL: check-pef-exports.py"; exit 1; }

echo "=== 3. Rez ==="
cp "$HERE/rv.r" "$BD/pack.r"
rm -f "$BD/$NAME.bin" "$BD/$NAME.dsk" "$BD/$NAME"
( cd "$BD" && "$REZ" -I"$RINC" -I"$HERE/../icons" pack.r --data rv.pef -o "$NAME.bin" --cc "$NAME.dsk" --cc "$NAME" \
    -t shlb -c tnsl )
ls -l "$BD/$NAME.bin"
# A custom icon needs the resources (from rv.r) and a Finder flag: set-custom-icon.py sets it in the MacBinary and mends its
# CRC (it writes a new file); the copy with its forks gets the flag in its FinderInfo (bytes 8-9 = fdFlags)
mv "$BD/$NAME.bin" "$BD/$NAME.rez.bin"
python3 -I "$SCRIPTS/set-custom-icon.py" "$BD/$NAME.rez.bin" "$BD/$NAME.bin" --name "$NAME"
rm -f "$BD/$NAME.rez.bin"
FI="$(xattr -px com.apple.FinderInfo "$BD/$NAME" | tr -d ' \n')"
FI="$(python3 -I -c 'import sys; h=bytearray.fromhex(sys.argv[1]); h[8]|=0x04; print(h.hex())' "$FI")"
xattr -wx com.apple.FinderInfo "$FI" "$BD/$NAME"

echo "=== 4. check ==="
python3 -I "$HERE/check-package.py" "$BD/$NAME.bin" "$BD/rv.pef" "$NAME"
python3 -I "$SCRIPTS/check-vers.py" "$BD/$NAME.bin" "$VER"
python3 -I "$SCRIPTS/check-desc.py" "$BD/$NAME.bin"
python3 -I "$SCRIPTS/check-icon.py" "$BD/$NAME.bin" "$HERE/../icons/ati_3d_accelerator_rave_icon.r"
[ "$(xattr -p com.apple.FinderInfo "$BD/$NAME" 2>/dev/null | head -c 8)" = "shlbtnsl" ] || \
    { echo "FATAL: the fork-ful copy's FinderInfo is not 'shlb'/'tnsl'"; exit 1; }

echo "=== done: $NAME.bin $VER, $(stat -f %z "$BD/$NAME.bin") bytes, md5 $(md5 -q "$BD/$NAME.bin") ==="
