/* ATI Apollo Display Driver: ATI's ATY,Apollo 1.0.1f87 (the driver of the 1.42 GHz eMac of 2005, whose Radeon 9600 is built in), as
 * Mac OS X 10.4.11 has it, with the Piton fix's three repairs: the lost VBL, the plug loop and the gray screen. It goes around
 * the PATCHED PEF that patch-apollo-vbl.py makes. From the Piton fix's package (../piton).
 *
 * build-extension.sh passes, with Rez -D:
 *   PEF_LENGTH      the patched PEF's length: the cfrg member spans the whole data fork
 *
 * HOW MAC OS 9 USES IT. The System file's display expert looks in the Extensions folder for a file of type 'ndrv' whose
 * cfrg member has the device's name (ATY,Apollo), and takes it over the copy in the ROM only if its version is HIGHER.
 * An eMac that runs Mac OS 9 has a copy in its Mac OS ROM file (65a's holds the one from Mac OS X 10.3.8), whose version we do not
 * know. The version in the PEF itself is 1.0.1f90, above the 1.0.1f87 of the last Mac OS X that has this driver. The file's name plays
 * no part. To go back to the ROM's driver, take this file out of the Extensions folder and restart.
 *
 * 'vers' is for people (Get Info, the Extensions Manager and Apple System Profiler) and Mac OS does not choose by it. It says
 * the number and nothing else, so there is no 'vers' 2. The fix's version, build and stamp are in the PEF (vblk.c's record) and in
 * STAMP.txt. The file's number is 1.0 as for the other display drivers, and it is not the PEF's: only the PEF's counts for Mac OS.
 * It does not mean that the driver was tested on an eMac. Up to 2026-12-29 it had only run in QEMU, against a simulated card.
 */
#include "CodeFragments.r"
#include "MacTypes.r"
#include "Balloons.r"

resource 'cfrg' (0) {
    {
        kPowerPCCFragArch, kIsCompleteCFrag, kNoVersionNum, kNoVersionNum,
        kDefaultStackSize, kNoAppSubFolder,
        kImportLibraryCFrag, kDataForkCFragLocator, kZeroOffset, PEF_LENGTH,
        "ATY,Apollo"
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
            "ATI Apollo Display Driver\r\rRuns the display of the 1.42 GHz eMac with a Radeon 9600. It is ATI's own driver from "
            "Mac OS X, with repairs for a pointer that freezes, a slow start-up, and a screen that turns gray when its colors or "
            "resolution change."
        }
    }
};

#include "ati_extension_icon.r"
