/*
 * ati_idct.r -- the resource fork of "ATI DVD Decoder" 1.0 (and, built with -D DIAG, of its QEMU-only capture twin):
 * a 'cfrg' naming the fragment "ATI IDCT", so the Code Fragment Manager hands it to Apple's ATI DVD gadget in place of
 * ATI's own, and a 'vers'. Through 0.2d2 the file was "ATI IDCT Stand-in <version>"; from 1.0 it is "ATI DVD Decoder"
 * (since 2026-12-20) and Get Info carries the version. The fragment's name must stay "ATI IDCT".
 * From 2026-12-20 the decoder (not its twin) also carries a Finder icon: see the end of this file.
 *
 * The cfrg is the probe's (idct_probe.r), which copies ATI's member 2 of ATI Resource Manager 3.0.2: architecture
 * 'pwpc', current and old-definition versions 0 (kNoVersionNum), usage import library, data-fork locator. The
 * gadget's import of "ATI IDCT" carries versions 0/0 and is not weak, so these must match for it to load at all.
 */
#include "MacTypes.r"
#include "CodeFragments.r"
#include "Balloons.r"

resource 'cfrg' (0) {
    {
        kPowerPCCFragArch, kIsCompleteCFrag, kNoVersionNum, kNoVersionNum,
        kDefaultStackSize, kNoAppSubFolder,
        kImportLibraryCFrag, kDataForkCFragLocator, kZeroOffset, kCFragGoesToEOF,
        "ATI IDCT"
    }
};

type 'vers' {
    hex byte;                        /* major (BCD)            */
    hex byte;                        /* minor + bugfix (BCD)   */
    hex byte;                        /* release stage          */
    hex byte;                        /* non-release revision   */
    integer;                         /* region code            */
    pstring;                         /* short version          */
    pstring;                         /* long (Get Info) string */
};

#ifdef DIAG
resource 'vers' (1) {
    0x01, 0x00, 0x80, 0x00, 0,
    "1.0 DIAG",
    "1.0 DIAG: ATI DVD Decoder, recording every picture into ATI IDCT Capture (QEMU only, never shipped)"
};
#else
/* Get Info, Extensions Manager and Apple System Profiler show the number alone (since 2026-12-26; before, a
 * description followed it in Get Info). build-ati-idct.sh checks it. */
resource 'vers' (1) {
    0x01, 0x00, 0x80, 0x00, 0,
    "1.0",
    "1.0"
};

/* The description, since 2026-12-26: what Extensions Manager shows under "Show Item Information" and Balloon Help over
 * the file. 'hfdr' -5696 (kHMHelpID), one string, laid out as ATI's own extensions have it: at most 255 characters, the
 * file's name first, no version, and \r for a new line (Rez makes \n a line feed). build-ati-idct.sh checks it with
 * check-desc.py. */
resource 'hfdr' (-5696, purgeable) {
    HelpMgrVersion, hmDefaultOptions, 0, 0,
    {
        HMStringItem {
            "ATI DVD Decoder\r\rLets the modified Apple DVD Player show DVDs on the 15-inch PowerBook G4 (PowerBook5,4): "
            "the processor decodes the pictures. It needs DVD Navigation Manager ATI turned on and ATI Resource Manager "
            "turned off."
        }
    }
};

/* The Finder icon: ATI Resource Manager's, moved to -16455 (kCustomIconResource) by scripts/bundle-icon-to-r.py.
 * build-ati-idct.sh sets the hasCustomIcon flag that makes the Finder use it. The capture twin keeps the plain icon,
 * so the two cannot be mistaken for each other in a folder. */
#include "ati_dvd_decoder_icon.r"
#endif
