/* rv.r -- R3xx RAVE: the engine file's resources. The data fork is the PEF (rv.pef); this is its 'cfrg' (a shared
 * library in the data fork, as NV34's engine and ATI's are) and its version.
 *
 * Version: RV_VER in rv.h, and here 'vers' 1 with that number in its numeric bytes and in both strings, and nothing else:
 * Get Info, Extensions Manager and Apple System Profiler show the number alone. No 'vers' 2: Get Info would show its string
 * too. scripts/check-vers.py refuses a package that says more; the log's first line has the rest.
 *
 * The name: "ATI R3xx 3D Accelerator" since 2026-12-27, for people who do not know the inner workings of RAVE and
 * QuickDraw; "ATI R3xx RAVE" from 2026-11-26 (our extensions carry the
 * prefix ATI, as the stock ATI video extensions do); "R3xx RAVE" before. The file name and the 'cfrg' member carry it
 * (build.sh's NAME, checked by check-package.py), and so do the log and the prefs, "ATI R3xx 3D Log" and "ATI R3xx 3D
 * Prefs" (rv.h). */
#include "Types.r"
#include "CodeFragments.r"
#include "Balloons.r"

/* The custom icon ("ATI 3D Accelerator (RAVE)", 2026-11-25; ../icons/README.md): the family at
 * -16455 here, the hasCustomIcon flag set on the built file by build.sh (scripts/set-custom-icon.py). */
#include "ati_3d_accelerator_rave_icon.r"

resource 'cfrg' (0) {
    {
        kPowerPCCFragArch, kIsCompleteCFrag, kNoVersionNum, kNoVersionNum,
        kDefaultStackSize, kNoAppSubFolder,
        kImportLibraryCFrag, kDataForkCFragLocator, kZeroOffset, kCFragGoesToEOF,
        "ATI R3xx 3D Accelerator"
    }
};

resource 'vers' (1, "ATI R3xx 3D Accelerator") {
    0x01,
    0x00,                   /* 1.0 */
    release,
    0x00,                   /* the three cards' 1.0 (2026-12-25): b4 without b3's window, the config read from the PCI function only, and no ring
                             * where Sleep Assistant turns fast writes off. b4: b3 plus the ring only when the GPU's AGP
                             * command reads fast writes on, every frame through the registers otherwise (iBook run 26),
                             * 2026-12-25. b3: b2 plus DIAG28's window at the boot's first bring-up and the first after
                             * each loss of the chip's power, each line on the disk as it is made (iBook run 23; a test
                             * build's, not 1.0's), 2026-12-25. b2: b1 plus BusLog, the bus, memory controller and clocks
                             * at the first bring-up and the first after each sleep (iBook run 19), 2026-12-24. b1: 1.0's
                             * source plus the 32 MB layout (the iBook), 2026-12-23 */
    verUS,
    "1.0",
    "1.0"
};

/* What Extensions Manager shows under "Show Item Information" (and Balloon Help over the file in the Finder): the
 * file's 'hfdr' -5696 (kHMHelpID), one string, as ATI's own ATI Graphics Accelerator carries it (Extensions Manager reads
 * it with GetResource('hfdr', -5696)) [read: its code in Mac OS 9.2.2]. At most 255 characters; no version in it. Lines
 * break with \r (Return, 0x0D, as ATI's string has them): Retro68's Rez makes \n a line feed. The cards are the ones the
 * engine draws on (rv_main.c SharedGet: devices 0x4150-0x4157 and 0x4E50-0x4E57); "9500 to 9800" until 2026-12-27 */
resource 'hfdr' (-5696, purgeable) {
    HelpMgrVersion, hmDefaultOptions, 0, 0,
    {
        HMStringItem {
            "ATI R3xx 3D Accelerator\r\rDraws 3D games with the graphics chip on ATI Radeon 9550 and 9600 cards and "
            "the Mobility Radeon 9550, 9600 and 9700: QuickDraw 3D RAVE games, and OpenGL games through ATI's own "
            "OpenGL renderer."
        }
    }
};
