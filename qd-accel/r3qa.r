/* r3qa.r -- ATI R3xx 2D Accelerator: the extension's resources.
 *
 * 'INIT' 128 (sysheap, locked): the 68K loader, init68k.c. 'R3qa' 128: the PowerPC fragment (r3qa.c, MakePEF'd); the
 * loader COPIES it into NewPtrSys memory and prepares it from there, so this resource itself need not stay resident.
 *
 * Version: QA_VER in r3qa.c and init68k.c, and here 'vers' 1 with that number in its numeric bytes and in both strings, and
 * nothing else: Get Info, Extensions Manager and Apple System Profiler show the number alone. No
 * 'vers' 2: Get Info would show its string too. scripts/check-vers.py refuses a package that says more; the log's first line
 * has the rest.
 *
 * The name: "ATI R3xx 2D Accelerator" since 2026-12-26, for people who do not know the inner workings of RAVE and
 * QuickDraw; "ATI R3xx QD Accel" from 2026-11-26 (our extensions carry the
 * prefix ATI, as the stock ATI video extensions do); "R3xx QD Accel" before. The file name carries it (build.sh's NAME,
 * checked by check-package.py), and so does the log, "ATI R3xx 2D Log"; the QEMU tests' switches keep the oldest name. */
#include "Retro68.r"
#include "Types.r"
#include "Balloons.r"

/* The custom icon ("ATI Extension", for every R3xx extension that is not 3D, 2026-11-25;
 * ../icons/README.md): the family at -16455 here, the hasCustomIcon flag set on the built file by build.sh
 * (scripts/set-custom-icon.py). */
#include "ati_extension_icon.r"

type 'INIT' {
    RETRO68_CODE_TYPE
};

resource 'INIT' (128, "ATI R3xx 2D Accelerator", sysheap, locked) {
    dontBreakAtEntry, $$read("init68k.flt");
};

data 'R3qa' (128, "ATI R3xx 2D Accelerator PowerPC") {
    $$read("r3qa.pef")
};

resource 'vers' (1, "ATI R3xx 2D Accelerator") {
    0x01,
    0x00,                   /* 1.0 */
    release,
    0x00,                   /* 1.0b5's code, the three cards' 1.0 (2026-12-25). b5: 1.0b4 plus the two sleep fixes
                             * (2026-12-22) */
    verUS,
    "1.0",
    "1.0"
};

/* What Extensions Manager shows under "Show Item Information" (and Balloon Help over the file in the Finder): the
 * file's 'hfdr' -5696 (kHMHelpID), one string, as ATI's own ATI Graphics Accelerator carries it (Extensions Manager reads
 * it with GetResource('hfdr', -5696)) [read: its code in Mac OS 9.2.2]. At most 255 characters; no version in it. Lines
 * break with \r (Return, 0x0D, as ATI's string has them): Retro68's Rez makes \n a line feed */
resource 'hfdr' (-5696, purgeable) {
    HelpMgrVersion, hmDefaultOptions, 0, 0,
    {
        HMStringItem {
            "ATI R3xx 2D Accelerator\r\rMoves windows and scrolls with the graphics chip instead of the processor, on "
            "ATI Radeon 9500 to 9800 cards and the Mobility Radeon 9550, 9600 and 9700. It speeds up whatever copies one "
            "part of the screen to another."
        }
    }
};
