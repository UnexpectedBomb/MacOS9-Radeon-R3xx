/* ATI Snowy Display Driver: Apple's ATY,Snowy display driver (ndrv) from Mac OS X 10.4.11, packaged as a
 * Mac OS 9 disk-based driver for the iBook G4 Mid 2005's Mobility Radeon 9550 (PowerBook6,7; heads
 * ATY,Snowy_A/_B in the driver's own strings).
 *
 * The data fork is the PEF carved byte for byte from 10.4.11's AppleNDRV/ATIDriver.bundle at 0x40ED50
 * (build-snowy.sh checks both md5s). Nothing in the driver is changed: this file only adds the code-fragment
 * resource that OS 9's Driver Loader reads from a file of type 'ndrv' in the Extensions folder, a version
 * resource, and the Finder icon.
 *
 * Everything follows ../jasper/jasper.r, the AlBook's ATY,Jasper package, which has run on hardware
 * since AlBook run 4: Jasper is the same ".Display_DualHead" driver family, five months later (1.0.0b226 of
 * 2005-11-14 against Snowy's 1.0.0b188 of 2005-06-07). The cfrg member's length is the fragment's own, and its
 * name is the driver's own driverType name.
 */
#include "CodeFragments.r"
#include "MacTypes.r"

resource 'cfrg' (0) {
    {
        kPowerPCCFragArch, kIsCompleteCFrag, kNoVersionNum, kNoVersionNum,
        kDefaultStackSize, kNoAppSubFolder,
        kImportLibraryCFrag, kDataForkCFragLocator, kZeroOffset, 136722,
        "ATY,Snowy"
    }
};

/* The package's number alone, in all three forms, and no 'vers' 2 (checked by
 * scripts/check-vers.py). The driver's own DriverDescription version stays Apple's 1.0.0b188: that is the
 * number OS 9's Driver Loader compares, and nothing here touches it. */
resource 'vers' (1) {
    0x01, 0x00, development, 0x01, 0,
    "1.0d1",
    "1.0d1"
};

/* The Finder icon: ATI MPP Manager's, as the AlBook's Jasper package wears it,
 * at -16455 (kCustomIconResource); build-snowy.sh sets the hasCustomIcon flag. */
#include "jasper_icon.r"
