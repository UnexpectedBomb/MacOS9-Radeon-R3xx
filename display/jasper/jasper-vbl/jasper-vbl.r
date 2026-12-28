/* ATI Jasper Display Driver with the VBL fix: ../jasper.r's package, around the PATCHED PEF (patch-jasper-vbl.py).
 *
 * build-extension.sh passes, with Rez -D:
 *   PEF_LENGTH      the patched PEF's length: the cfrg member spans the whole data fork, as ../jasper.r's does
 * and, for a hardware run,
 *   VBL_LONG1       'vers' 1's long string (Get Info shows it): the fix's version, build and stamp
 *   VBL_LONG2       'vers' 2's long string
 * or, for a release,
 *   RELEASE_TEXT    what the file says its version is, "1.0", the number alone
 *   RELEASE_MAJOR, RELEASE_MINOR   the same number as 'vers' keeps it, in BCD: 0x01, 0x00
 *
 * 'vers' is for people: Get Info, the Extensions Manager and Apple System Profiler. The Driver Loader picks a driver
 * by the version in the PEF's own DriverDescription, which stays Apple's 1.0.0b226 in every build. So this file
 * REPLACES the unpatched one of the same name in the Extensions folder, and the two must never be installed
 * together. The member name, the file type and the icon are ../jasper.r's.
 */
#include "CodeFragments.r"
#include "MacTypes.r"
#include "Balloons.r"

resource 'cfrg' (0) {
    {
        kPowerPCCFragArch, kIsCompleteCFrag, kNoVersionNum, kNoVersionNum,
        kDefaultStackSize, kNoAppSubFolder,
        kImportLibraryCFrag, kDataForkCFragLocator, kZeroOffset, PEF_LENGTH,
        "ATY,Jasper"
    }
};

#ifdef RELEASE_TEXT

/* The version and nothing else, and no 'vers' 2 (the other 1.0 files of the set have none either). */
resource 'vers' (1) {
    RELEASE_MAJOR, RELEASE_MINOR, final, 0x00, 0,
    RELEASE_TEXT,
    RELEASE_TEXT
};

#else

resource 'vers' (1) {
    0x01, 0x00, beta, 0xE2, 0,
    "1.0.0b226",
    VBL_LONG1
};

resource 'vers' (2) {
    0x01, 0x00, beta, 0xE2, 0,
    "1.0.0b226",
    VBL_LONG2
};

#endif

/* The description, since 2026-12-26, in a hardware run's build and a release alike: what Extensions Manager shows under
 * "Show Item Information" and Balloon Help over the file. 'hfdr' -5696 (kHMHelpID), one string, laid out as ATI's own
 * extensions have it: at most 255 characters, the file's name first, no version of this file, and \r for a new line (Rez
 * makes \n a line feed). build-extension.sh checks it with check-desc.py. */
resource 'hfdr' (-5696, purgeable) {
    HelpMgrVersion, hmDefaultOptions, 0, 0,
    {
        HMStringItem {
            "ATI Jasper Display Driver\r\rRuns the built-in screen and a second display of the 15-inch PowerBook G4 "
            "(PowerBook5,4), which has a Mobility Radeon 9700. It is Apple's own driver from Mac OS X 10.4.11, with a "
            "repair for a pointer that freezes."
        }
    }
};

#include "jasper_icon.r"
