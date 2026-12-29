# Building the extensions

Every release file is built from this source, except `OpenGLRendererATI_1.3.5.bin`, which is ATI's own. The drivers of ATI and Apple that the display drivers start from are not here; you need your
own copy of Mac OS X 10.4.11 for those.

## What you need

- A Mac running macOS, with [Retro68](https://github.com/autc04/Retro68) built for **both** targets, PowerPC and 68K. The scripts
  expect the source in `~/Retro68` and the build in `~/Retro68-build`, the PowerPC compiler in `toolchain/` and the 68K one in
  `toolchain-m68k/`. Retro68 puts both into `toolchain/`, so give that folder its second name once:
  `ln -s toolchain ~/Retro68-build/toolchain-m68k`. The release was built with GCC 12.2.0 from Retro68's commit 83b9c8d2c5.
  Retro68 of December 2026 has GCC 16.1, which I have not tried.
- With Homebrew's Boost 1.90 that commit stops at once, because Boost has no separate `system` library any more. Take the word
  `system` out of the line `find_package(Boost COMPONENTS ...)` in the `CMakeLists.txt` of Retro68's `ConvertObj`, `PEFTools`,
  `ResourceFiles` and `Rez`.
- Apple's Universal Interfaces 3.4, put into Retro68 before it is built (Retro68's README says how). The interfaces that come
  with Retro68 lack some of the headers used here, such as `RAVE.h`, `NameRegistry.h` and `DriverServices.h`.
- Python 3.
- For ATI DVD Decoder, CMake 3.13 or later, and [a repair of Retro68's
  MakePEF](https://github.com/UnexpectedBomb/MacOS9-Airport-Extreme/blob/main/tools/makepef-export-hash-fix.patch), applied before Retro68 is
  built. Without it Mac OS 9 does not find some functions of a library that has ten or more. This one has 41, and its script checks each
  of them.
- For the display drivers: the file `ATIDriver` from Mac OS X 10.4.11, md5 `e5cf6d9af4e495a04a1b7ba60f39d6fa`. It is
  `/System/Library/Extensions/AppleNDRV/ATIDriver.bundle/Contents/MacOS/ATIDriver`. The scripts check the md5 and stop at any
  other version.

## Build

The 3D and 2D extensions:

```bash
rave/build.sh
```

```bash
qd-accel/build.sh
```

ATI Piton Display Driver (the path is needed the first time only):

```bash
ATIDRIVER=/path/to/ATIDriver STAMP=20261226140341 display/piton/build-extension.sh 3
```

ATI Jasper Display Driver, in two steps:

```bash
display/jasper/build-jasper.sh /path/to/ATIDriver
```

```bash
RELEASE=1.0 STAMP=20261221222436 display/jasper/jasper-vbl/build-extension.sh 2
```

ATI Snowy Display Driver, in two steps:

```bash
display/snowy/build-snowy.sh /path/to/ATIDriver
```

```bash
STAMP=20261226160000 display/snowy/snowy-vbl/build-extension.sh 1
```

ATI Apollo Display Driver (the path is needed the first time only):

```bash
ATIDRIVER=/path/to/ATIDriver STAMP=20261229163125 display/apollo/build-extension.sh 1
```

ATI DVD Decoder:

```bash
dvd-decoder/build-ati-idct.sh
```

It first runs the decoder's tests on your Mac: the accuracy test of IEEE 1180-1990 for the inverse transform, and tests of the
motion compensation and of the drawing. It also builds a second variant, `ATI DVD Decoder DIAG`, that records every picture, for tests
of mine in the emulator QEMU. Never install that one on a Mac.

The finished files are MacBinary (`.bin`), to copy to the Mac and expand with StuffIt Expander. They are in `rave/build`,
`qd-accel/build`, `display/piton/build/ext`, `display/jasper/jasper-vbl/build/release`, `display/snowy/snowy-vbl/build/ext`,
`display/apollo/build/ext` and `dvd-decoder/build`. (`display/jasper/build` and `display/snowy/build` hold the drivers of the first
step, without the repair.)

Every script stops at a compiler warning, at the first failure, and when the finished file's name, type, version, description or icon
is not what it should be. (Apple's `macbinary` tool, which some scripts call, prints a warning about reader and writer versions. That
one is harmless.) `STAMP` is the date and time that the repair writes into its records; with the values above the drivers come out as
they were tested.

## Reproducing the release

| release file | bytes | md5 |
|---|---|---|
| `ATIR3xx3DAccelerator_1.0.bin` | 500,608 | `efbc0361d9c5818f2968a8d13f134a82` |
| `ATIR3xx2DAccelerator_1.0.bin` | 46,848 | `82d71425841962cf864717eec6487546` |
| `ATIPitonDisplayDriver_1.0.bin` | 118,144 | `e5cd0b86e9b173084a4cc3acd33f7d9b` |
| `ATISnowyDisplayDriver_1.0.bin` | 149,120 | `cf654685656cbe57fcd2d1bbf761f0e8` |
| `ATIJasperDisplayDriver_1.0.bin` | 166,016 | `8d2ec25cae70a933f51b5e19c1e543b5` |
| `ATIApolloDisplayDriver_1.0.bin` | 113,280 | `5347bf4af89fa383bdcce439a5d13857` |
| `ATIDVDDecoder_1.0.bin` | 84,480 | `4f1ed79e92e6b3f1d962848137beeb13` |

Your build has other md5s: MacBinary stores the file's dates, and the two accelerators and the DVD decoder carry the date and time of
their compilation. Nothing else differs. To compare two builds without those dates:

```bash
python3 -I tools/same_build.py ATIR3xx3DAccelerator_1.0.bin "rave/build/ATI R3xx 3D Accelerator.bin"
```

It says "the same build but for its date", or names every place that differs.

## Source

| folder | what it is |
|---|---|
| `rave/` | ATI R3xx 3D Accelerator, the RAVE drawing engine |
| `qd-accel/` | ATI R3xx 2D Accelerator: `init68k.c` is the 68K INIT that loads the PowerPC part, `r3qa.c` |
| `display/` | the four display drivers: the repairs, and the patchers that build them into ATI's drivers |
| `dvd-decoder/` | ATI DVD Decoder: `ati_idct.c` is the library, `mpeg_core.c` decodes, `draw_core.h` draws, `host/` has the tests |
| `cp-test/` | the microcode of the R300's command processor |
| `icons/` | the icons |
| `scripts/`, `tools/` | the build's helpers and checks |

In `rave/`:

| file | what it is |
|---|---|
| `rv_main.c` | the engine: what RAVE calls, the contexts, the textures, the log |
| `rv_gl.c` | what ATI's OpenGL renderer calls beyond RAVE, and the correction of Apple's OpenGL in memory |
| `rv_tcl.c`, `rv_tclapply.c` | OpenGL games' vertices sent to the chip's own transform unit |
| `rv_tclcap.c` | a recorder of OpenGL's state, for finding faults; off unless the settings file asks for it |
| `rv_hw.c`, `rv_ring.c`, `rv_seq.c` | the chip: registers, the command queue, the sequences that set up its state |
| `rv_pure.c`, `rv_fmt.c`, `rv_fogtab.h` | arithmetic without hardware: formats, the memory allocator, fog, text |
| `rv_cpu1.c` | an experiment that keeps a dual Mac's second processor busy; off unless the settings file asks for it |
| `rv.h`, `rv_regs.h` | the types and settings, and the registers |

## Reading the comments

The comments grew with the project, and they name things that are not in this repository:

- **Working notes and tests of mine:** `DESIGN.md`, `OPENGL.md`, `TCL.md`, `ATI-ENGINE.md`, `VBL-DEEP-DIVE.md`; the tests in
  `hosttest/` and `qtest/`, and `host/replay.c`; and the probes (R3xx Info, 3D Test, CP Test, GL Test, ATI IDCT Probe and others).
- **Numbered hardware runs,** such as "run 31" or "AlBook run 56". "The FW800" and "the MDD" are my Power Mac G4 MDD FireWire 800 with the
  Radeon 9600, "the AlBook" is the PowerBook5,4, and "the iBook" is the PowerBook6,7.
- **Older names:** "R3xx RAVE" is the 3D extension, "QD Accel" the 2D one, "ATI IDCT Stand-in" the DVD decoder, and "Gamma Fix" the
  repair of the gray screen, which is now a part of ATI Piton Display Driver. "The gadget" is Apple's DVD Navigation Manager ATI.
- **[measured]** means seen in a log, **[read]** seen in code, and **[inferred]** concluded from those.
