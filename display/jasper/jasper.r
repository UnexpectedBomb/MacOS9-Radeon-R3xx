/* ATI Jasper Display Driver: Apple's ATY,Jasper display driver (ndrv) from Mac OS X 10.4.11, packaged as a
 * Mac OS 9 disk-based driver for the PowerBook5,4's Mobility Radeon 9700 (1002:4E50, heads ATY,Jasper_A/_B).
 *
 * The data fork is the PEF carved byte for byte from 10.4.11's AppleNDRV/ATIDriver.bundle (build-jasper.sh
 * checks both md5s). Nothing in the driver is changed: this file only adds the code-fragment resource that
 * OS 9's Driver Loader reads from a file of type 'ndrv' in the Extensions folder, a version resource, and
 * (from 2026-12-20) a Finder icon.
 *
 * The cfrg member follows that of my SiI3512 driver (a disk ndrv that works on hardware),
 * with the fragment's explicit length instead of "to end of fork", as ATI's own multi-driver files and
 * darthnVader's 2018 Jasper packages give it. The member name is the driver's own driverType name.
 */
#include "CodeFragments.r"
#include "MacTypes.r"

resource 'cfrg' (0) {
    {
        kPowerPCCFragArch, kIsCompleteCFrag, kNoVersionNum, kNoVersionNum,
        kDefaultStackSize, kNoAppSubFolder,
        kImportLibraryCFrag, kDataForkCFragLocator, kZeroOffset, 150434,
        "ATY,Jasper"
    }
};

/* The driver's own DriverDescription version is 1.0.0b226 (0x010060E2). Get Info shows the long string. */
resource 'vers' (1) {
    0x01, 0x00, beta, 0xE2, 0,
    "1.0.0b226",
    "1.0.0b226, Apple's ATY,Jasper driver from Mac OS X 10.4.11, for Mac OS 9 on the AlBook"
};

resource 'vers' (2) {
    0x01, 0x00, beta, 0xE2, 0,
    "1.0.0b226",
    "Mobility Radeon 9700 display modes (no acceleration)"
};

/* The Finder icon: ATI MPP Manager's, moved to -16455 (kCustomIconResource).
 * build-jasper.sh sets the hasCustomIcon flag that makes the Finder use it. */
#include "jasper_icon.r"
