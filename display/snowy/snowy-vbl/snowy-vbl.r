/* ATI Snowy Display Driver with the VBL fix: ../snowy.r's package, around the PATCHED PEF (patch-snowy-vbl.py).
 *
 * build-extension.sh passes, with Rez -D:
 *   PEF_LENGTH      the patched PEF's length: the cfrg member spans the whole data fork, as ../snowy.r's does
 *
 * 'vers' is for people: Get Info, the Extensions Manager and Apple System Profiler. It says the number and nothing else,
 * so there is no 'vers' 2; the fix's version, build and stamp are in the PEF (vblk.c's record) and in
 * STAMP.txt. The Driver Loader picks a driver by the version in the PEF's own DriverDescription, which stays Apple's 1.0.0b188
 * in every build. So this file REPLACES the unpatched one of the same name (1.0d1) in the Extensions folder, and the two must
 * never be installed together. The member name, the file type and the icon are ../snowy.r's.
 */
#include "CodeFragments.r"
#include "MacTypes.r"
#include "Balloons.r"

resource 'cfrg' (0) {
    {
        kPowerPCCFragArch, kIsCompleteCFrag, kNoVersionNum, kNoVersionNum,
        kDefaultStackSize, kNoAppSubFolder,
        kImportLibraryCFrag, kDataForkCFragLocator, kZeroOffset, PEF_LENGTH,
        "ATY,Snowy"
    }
};

/* 1.0d1 is the unpatched package (iBook run 10); 1.0d2 was this one's first build, and 1.0 is that build with the release's number. */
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
            "ATI Snowy Display Driver\r\rRuns the built-in screen and a second display of the mid-2005 iBook G4 "
            "(PowerBook6,7), which has a Mobility Radeon 9550. It is Apple's own driver from Mac OS X 10.4.11, with a "
            "repair for a pointer that freezes."
        }
    }
};

#include "ati_extension_icon.r"
