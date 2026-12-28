/* ATI Piton Display Driver: ATI's ATY,Piton 1.0.1f88 (the Radeon 9600's own driver) with the fixes for the lost VBL, the plug
 * loop and the grey screen, around the PATCHED PEF that patch-piton-vbl.py makes. From the Jasper fix's package
 * (../jasper/jasper-vbl). Until 2026-12-26 it was "ATI R3xx 9600 Display Driver" (1.0.1f89), and the grey screen had an
 * extension of its own, "ATI R3xx Gamma Fix". The Finder does not replace either: both must be taken out by hand.
 *
 * build-extension.sh passes, with Rez -D:
 *   PEF_LENGTH      the patched PEF's length: the cfrg member spans the whole data fork
 *
 * HOW MAC OS 9 USES IT. The System file's display expert looks in the Extensions folder for a file of type 'ndrv' whose
 * cfrg member has the device's name (ATY,Piton), and takes it over the copy in the card's ROM only if its version is HIGHER.
 * So the version in the PEF itself is 1.0.1f90, above the ROM's 1.0.1f88, and must stay above it. The file's name plays no
 * part. To go back to the ROM's driver, take this file out of the Extensions folder and restart.
 *
 * 'vers' is for people (Get Info, the Extensions Manager and Apple System Profiler) and Mac OS does not choose by it. It says
 * the number and nothing else, so there is no 'vers' 2. The fix's version, build and stamp are in the PEF (vblk.c's record) and in STAMP.txt.
 * The file's number is 1.0 since 2026-12-28, for the release; up to then it was the PEF's. The two are not the same thing, and only the PEF's counts.
 */
#include "CodeFragments.r"
#include "MacTypes.r"
#include "Balloons.r"

resource 'cfrg' (0) {
    {
        kPowerPCCFragArch, kIsCompleteCFrag, kNoVersionNum, kNoVersionNum,
        kDefaultStackSize, kNoAppSubFolder,
        kImportLibraryCFrag, kDataForkCFragLocator, kZeroOffset, PEF_LENGTH,
        "ATY,Piton"
    }
};

resource 'vers' (1) {
    0x01, 0x00, final, 0x00, 0,
    "1.0",
    "1.0"
};

/* The description: what Extensions Manager shows under "Show Item Information", and Balloon Help over the file.
 * 'hfdr' -5696 (kHMHelpID), one string as ATI's own extensions have it: at
 * most 254 characters, the file's name first, no version of this file, and \r for a new line (Rez makes \n a line feed).
 * build-extension.sh checks it with scripts/check-desc.py. */
resource 'hfdr' (-5696, purgeable) {
    HelpMgrVersion, hmDefaultOptions, 0, 0,
    {
        HMStringItem {
            "ATI Piton Display Driver\r\rRuns the displays on a Radeon 9600 card. It is the card's own driver from ATI, with "
            "repairs for a pointer that freezes, a start-up that takes minutes, and a screen that turns grey when its colors or "
            "resolution change."
        }
    }
};

#include "ati_extension_icon.r"
