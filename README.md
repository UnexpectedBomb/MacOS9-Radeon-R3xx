# MacOS9-Radeon-R3xx

**Mac OS 9 extensions that let ATI's Radeon 9550 and 9600 and their mobile versions draw 3D games and move windows themselves.**
ATI's last Mac OS 9 software, of January 2005, ends with the Radeon 9200. With an unsupported card, Mac OS 9 draws graphics, but it's all from the CPU instead of the GPU: scrolling and window dragging are sluggish, and 3D games fall back to Apple's software renderer and run poorly (if
they run at all). With these extensions, 3D accelerated games are driven by the actual GPU. Radeon 9500, 9700 or 9800 (desktop, not mobile) should get faster windows, but no 3D; support for them may be added later. (R3xx is ATI's name for the whole family of chips.)

> **Status: 1.0, the first release.** It works on real hardware, on three Macs running Mac OS 9.2.2: a Power Mac G4 MDD
> FireWire 800 with a Radeon 9600, a 15-inch PowerBook G4 1.5 GHz (PowerBook5,4) and a 14-inch iBook G4 Mid 2005
> (PowerBook6,7). I haven't gotten any reports from other cards or Macs yet. It is a hobby project, offered as-is.
> **One file requires testing:** ATI Apollo Display Driver, for the eMac 1.42 GHz.

## Which extensions go with which Mac

**Find your graphics card in the third column, and install every extension that lists it.** For example, a PowerBook5,4 has a Mobility
Radeon 9700 and gets five: ATI R3xx 3D Accelerator, OpenGLRendererATI, ATI R3xx 2D Accelerator, ATI Jasper Display Driver and ATI DVD Decoder.

| Extension name | Function | Graphics card | Compatible Mac Models |
|---|---|---|---|
| **ATI R3xx 3D Accelerator** | 3D games run on the graphics chip: QuickDraw 3D RAVE games such as Unreal Tournament, and OpenGL games such as Quake III Arena | Radeon 9550 and 9600 (also Pro and XT)<br>Mobility Radeon 9550, 9600 and 9700 | **Tested:** Power Mac G4 MDD FireWire 800, PowerBook5,4 (1.5 GHz), PowerBook6,7 (14-inch)<br>**Expected:** all other G4 AGP Power Macs, PowerBook5,2, PowerBook5,3, PowerBook5,4 (1.33 GHz), PowerBook5,5, PowerBook5,6, PowerBook5,7, PowerBook6,7 (12-inch), eMac 1.42 GHz |
| **OpenGLRendererATI** | OpenGL games such as Quake III Arena reach the 3D extension through it. It is ATI's own file, version 1.3.5, unchanged | Radeon 9550 and 9600 (also Pro and XT)<br>Mobility Radeon 9550, 9600 and 9700 | **Tested:** Power Mac G4 MDD FireWire 800, PowerBook5,4 (1.5 GHz), PowerBook6,7 (14-inch)<br>**Expected:** all other G4 AGP Power Macs, PowerBook5,2, PowerBook5,3, PowerBook5,4 (1.33 GHz), PowerBook5,5, PowerBook5,6, PowerBook5,7, PowerBook6,7 (12-inch), eMac 1.42 GHz |
| **ATI R3xx 2D Accelerator** | Windows move and scroll with the graphics chip, without steps you can see | Radeon 9500, 9550, 9600, 9700 and 9800 (also Pro and XT)<br>Mobility Radeon 9550, 9600 and 9700 | **Tested:** Power Mac G4 MDD FireWire 800, PowerBook5,4 (1.5 GHz), PowerBook6,7 (14-inch)<br>**Expected:** all other G4 AGP Power Macs, PowerBook5,2, PowerBook5,3, PowerBook5,4 (1.33 GHz), PowerBook5,5, PowerBook5,6, PowerBook5,7, PowerBook6,7 (12-inch), eMac 1.42 GHz |
| **ATI Piton Display Driver** | Display driver: the card's own, repaired. The pointer no longer freezes at startup, startups no longer take minutes, and the screen no longer turns gray when its colors or resolution change | Radeon 9600 from a Power Mac G5 | **Tested:** Power Mac G4 MDD FireWire 800<br>**Expected:** all other G4 AGP Power Macs |
| **ATI Jasper Display Driver** | Display driver: Mac OS 9 has none for this chip. This is Apple's own from Mac OS X 10.4.11, with the repair for the pointer | Mobility Radeon 9600 and 9700 | **Tested:** PowerBook5,4 (1.5 GHz)<br>**Expected:** PowerBook5,2, PowerBook5,3, PowerBook5,4 (1.33 GHz), PowerBook5,5, PowerBook5,6, PowerBook5,7 |
| **ATI Snowy Display Driver** | Display driver: the same for the iBook's chip | Mobility Radeon 9550 | **Tested:** PowerBook6,7 (14-inch)<br>**Expected:** PowerBook6,7 (12-inch) |
| **ATI Apollo Display Driver** | Display driver: Apple's own from Mac OS X 10.4.11, repaired. The pointer should not freeze, startups should not take minutes, and the screen should not stay gray when its colors or resolution change | Radeon 9600 built into an eMac | **Requires testing:** eMac 1.42 GHz |
| **ATI DVD Decoder** | Apple DVD Player shows its picture: the processor decodes it, because ATI's own DVD library does not know these chips. It needs [a few steps more](#dvds) | Mobility Radeon 9550, 9600 and 9700 | **Tested:** PowerBook5,4 (1.5 GHz)<br>**Expected:** PowerBook5,2, PowerBook5,3, PowerBook5,4 (1.33 GHz), PowerBook5,5, PowerBook5,6, PowerBook5,7, PowerBook6,7 |

**Tested** means that I ran it on that Mac. **Expected** means I haven't gotten any confirmed reports of it working
there, but its chip is the same or of the same family, so it should work. **Requires testing** means that I don't have that Mac, and
have only run the driver in an emulator, with a simulated graphics card. In a Power Mac G4, the card itself has to work in that Mac first: see [What you
need](#what-you-need). If you try one of them, please [tell me](../../issues).

- **Which PowerBook is which:** 5,2 and 5,3 are the 15- and 17-inch PowerBook G4 of late 2003, 5,4 and 5,5 those of 2004, and 5,6
  and 5,7 those of early 2005. PowerBook6,7 is the iBook G4 of mid 2005. The PowerBook5,8 and 5,9 of late 2005 have the same chip
  as the ones before them, but an owner of a 5,8 [could not start Mac OS 9 on
  it](https://forums.macos9lives.com/index.php?topic=4781.0).
- **On an untested PowerBook the screen may stay dark.** It did on two PowerBook5,6, with other versions of this display driver
  (topics [4278](https://forums.macos9lives.com/index.php?topic=4278.0) and
  [4781](https://forums.macos9lives.com/index.php?topic=4781.0) on macos9lives). In the second one the picture was there, and only the
  light was off: the owner found the Monitors control panel with a flashlight, set the brightness to zero, and got about half the
  light back. Before you install the driver, make sure that your Mac can start from another disk, so that you can take it out again.
  On my two laptops the brightness keys did nothing until I had repaired that in their Mac OS ROM files.
- **Radeon 9600 cards differ.** ATI Piton Display Driver is for the kind from a Power Mac G5 that calls itself `ATY,Piton`, like
  mine with its 128 MB. If you are not sure, install it: with any other card it does nothing, and the card goes on with the driver
  it has.
- **Radeon 9500, 9700 and 9800:** install the 2D extension only. I have no reports from one yet. The 3D one is written for the
  smaller chips of the family: with one of these cards it turns itself off and says so in its log.
- **eMac 1.42 GHz (2005): ATI Apollo Display Driver requires testing.** It passed every check in the emulator, but only a real eMac can
  show that the picture is right. If you have one, I would appreciate a [report](../../issues), good or bad. Before you install the
  driver, make sure that the eMac can start from another disk, so that you can take it out again. The Mac OS ROM file that the eMac
  needs is in [65a's topic on macos9lives](https://forums.macos9lives.com/index.php?topic=7683.0), and you only see it when you are
  logged in there. The Open Firmware lines in that topic cure a gray screen. The driver has its own repair against a gray screen, but keep
  the lines for a first test.
- **Other graphics cards:** these extensions do nothing for them. ATI's own go up to the Radeon 9200. For the GeForce FX Go5200 of
  the 12-inch PowerBooks there is Martin Stedron's [macos9-nv34-driver](https://github.com/matrasoriginal/macos9-nv34-driver).

[display/README.md](display/README.md) says more about the display drivers.

## What you need

- **A Mac that already runs Mac OS 9.2.2.** These extensions do not make Mac OS 9 start on a Mac. The MDD FireWire 800, the eMac
  and every PowerBook and iBook in the table were made for Mac OS X only, and need a patched Mac OS ROM file to start Mac OS 9.
  For the laptops, [MacOS9-G4-Laptop-ROMs](https://github.com/UnexpectedBomb/MacOS9-G4-Laptop-ROMs) says which file to use.
  The one for the MDD FireWire 800 is on macos9lives' [disc for unsupported G4s](https://macos9lives.com/downloads-macos9), and one for
  the eMac is in [65a's topic](https://forums.macos9lives.com/index.php?topic=7683.0) there.
- **In a Power Mac G4, a card that fits.** ATI's own Mac cards for the G4 do, as they were sold. A card from a Power Mac G5 does
  not. The hook at the end of its connector has to come off, and contacts 3 and 11 on its back have to be covered, because every
  G4 since the Gigabit Ethernet one uses them for something else and does not even power on. That is how my own card was
  modified. A PC's AGP 8x card has the same two contacts and needs a Mac ROM as well. The Mac Elite's
  [Pins 3 and 11](http://themacelite.wikidot.com/pins-3-and-11) and a
  [guide to the 9600 in an MDD](https://web.archive.org/web/20150224000847/http://ppcarchive.dyniform.net/r9600-in-mdd.html) show
  how it is done.
- **For a Radeon 9600, an AGP slot that is fast enough.** The card is made for AGP 4x and 8x.
  [Low End Mac](https://lowendmac.com/video/agp/radeon-9600.html) lists it for the MDD, says that some work in a Digital Audio or a
  Quicksilver and some do not, and does not list the older G4s, whose slot is 2x.
- **Thousands or Millions of colors.** In 256 colors neither extension helps.
- **1.5 GB of memory at most.** With more, two bugs in Mac OS 9 itself can make it write into memory that is in use, with or
  without these extensions. (My MDD has 2 GB and a Mac OS ROM repaired for that, which is not published yet.)
- **Virtual memory off,** in the Memory control panel. All three Macs were tested that way, and OpenGL games need it: Apple's
  OpenGL has a bug that writes past the end of a block of memory, and the 3D extension can correct it only with virtual memory
  off. Without the correction, a test program of mine froze one laptop and crashed the other as it quit.
- **For OpenGL games, ATI's OpenGL renderer 1.3.5**: the file `OpenGLRendererATI`, which is on the release page too. Get Info shows which
  one you have. Both laptops had 1.3.4 before, and I haven't tried any game with that one or an older one. It is ATI's own, from its last
  Mac OS 9 update, [of January 2005](https://gona.mactar.hu/ATI_Mac/#0501). You do not need the rest of that update.

## Install

1. Download the files for your graphics card from [Releases](../../releases), and expand each with StuffIt Expander. The [table
   above](#which-extensions-go-with-which-mac) says which ones.
2. **First turn off nine of ATI's own extensions** in Extensions Manager. [They are listed below](#atis-own-extensions). With one
   of them on, my PowerBook froze at startup.
3. Turn virtual memory off in the Memory control panel.
4. Drop the new extensions into the **Extensions** folder in the System Folder, and restart. `OpenGLRendererATI` takes the place of
   the one that is there: let the Finder replace it, or move the old one to another folder first if you want to keep it.

If you have already installed another display driver for your PowerBook, such as one of those from macos9lives, take it out of the
Extensions folder first. Mac OS 9 uses only one of the two, and it may be the old one.

To remove an extension, drag it out of the Extensions folder and restart.

### ATI's own extensions

Most of them are not needed for these graphics cards, and some do harm. **On every Mac, turn these nine off,** as far as you have
them: ATI 3D Accelerator, ATI 8500 3D Accelerator, ATI Driver Update, ATI Graphics Accelerator, ATI MPP Manager, ATI Radeon 3D
Accelerator, ATI Rage 128 3D Accelerator, ATI Resource Manager and ATI Video Accelerator.

**Leave two on:** `OpenGLRendererATI` for OpenGL games, and DVD Navigation Manager ATI for [DVDs](#dvds).

- **My PowerBook5,4** froze at startup with ATI Video Accelerator on, and with ATI Resource Manager on Unreal Tournament hung. The
  other seven did no harm there.
- **My iBook** had all nine off in every test.
- **On a laptop with ATI's update of January 2005,** also turn off the four that it adds: ATI Extension, ATI Monitor, ATI ROM Xtender and
  ATI Video Digitizer. My MDD has them on, but neither of my laptops has them.
- **My MDD** ran with ATI's versions of January 2005 on. I have not tried it with all nine off, but both laptops have run that way,
  and owners of a Radeon 9800 in a Power Mac G4 report [hangs](https://forums.macos9lives.com/index.php?topic=3849.0) and
  [crashes](https://forums.macos9lives.com/index.php?topic=2438.0) with them on.
- **The PowerBook5,6** of topic 4781 did not start Mac OS 9 until all of ATI's extensions, HID Library and the Multiprocessing folder
  had been taken out. `OpenGLRendererATI` has no code that runs at startup, so it should do no harm there.

If your Mac freezes at startup, restart and hold the space bar. Extensions Manager opens, and you can turn the nine off there before
they load. Do the same if a game hangs when it starts.

## Sleep

Mac OS 9 leaves the graphics card's fast AGP link off after a sleep, and 3D should be much slower without it.

- **On the MDD FireWire 800,** install [Sleep Assistant](https://github.com/UnexpectedBomb/MacOS9-Sleep-Assistant) 2.0 or later. It
  turns the link on again at every wake. Older versions do not do that there.
- **On the PowerBook5,4 and the iBook G4 Mid 2005 (PowerBook6,7)** it does the same, but it needs a Mac OS ROM file and a CPU plugin
  patched for their sleep. [MacOS9-G4-Laptop-ROMs](https://github.com/UnexpectedBomb/MacOS9-G4-Laptop-ROMs) has both for the
  PowerBook5,4 and the 14-inch iBook, and a page for each laptop with the steps. For the 12-inch iBook, see [Sleep Assistant's
  page](https://github.com/UnexpectedBomb/MacOS9-Sleep-Assistant#compatible-g4-macs).
- **On every other PowerBook, iBook or eMac from the table above, leave Sleep Assistant out:** Mac OS 9 cannot put these to sleep by
  itself, and with Sleep Assistant such a Mac can crash.
- **On any other Power Mac G4,** such as a Quicksilver or the FireWire 400 MDD, Sleep Assistant does nothing without an NEC USB 2.0
  card in a slot. After a sleep 3D should still work there, but slowly until you restart. With such a card Sleep Assistant installs
  itself, and should turn the link on too. I haven't gotten any reports of either yet, so leave it out if your Mac sleeps without it.

## Games and speeds

| | Power Mac G4 MDD, dual 1.25 GHz, Radeon 9600 | PowerBook G4 1.5 GHz, Mobility Radeon 9700 | iBook G4 1.42 GHz, Mobility Radeon 9550 |
|---|---|---|---|
| Unreal Tournament | 59 to 87 (1024 x 768, Millions) | 71 to 91 (1024 x 768, Millions) | 62 to 84 (640 x 480, Millions) |
| Quake III Arena | 79 (640 x 480, Thousands) | 82 (640 x 480, Thousands) | 74 to 85 (640 x 480, Thousands) |
| Return to Castle Wolfenstein, single player | 38 to 47 (960 x 720, Millions) | 64 to 67 (960 x 720, Millions) | 35 to 47 (640 x 480, Thousands) |

Frames per second, averaged over whole plays of more than a minute, menus included, as the 3D extension logged them. What was on
the screen differs from play to play, so these are not benchmarks, and heavy scenes run slower.

On a PowerBook5,2 or 5,3 games should run slower than on my PowerBook5,4: their older processor starts at a lower speed (a 1.25 GHz
one at 768 MHz, as a startup log shows), and my control panel [CPU Speed](https://github.com/UnexpectedBomb/MacOS9-CPU-Speed) cannot
switch it.

Nanosaur and Bugdom run on all three Macs too. The original Unreal ran on the MDD, and Wolfenstein's multiplayer part on the MDD and
the iBook, all with earlier test builds. I haven't tried any other game: reports are welcome.

The release's exact 3D extension played Unreal Tournament and Return to Castle Wolfenstein on all three Macs, and Quake III on
the PowerBook. The other games were last played with test builds from the days and weeks before it.

In OpenGL games, points, lines and wireframe are not drawn yet. The three games above do without them.

## DVDs

Apple DVD Player leaves the decoding to a library of ATI's that does not know these chips. ATI DVD Decoder takes that library's place: it
decodes on the processor and draws the picture itself. On my PowerBook5,4 two films played at full speed, in windows up to the size Fill
Screen, and the discs' menus worked. It needs this set-up:

1. **The modified Apple DVD Player by knobsnswitches,** from reply #8 (October 28, 2026) in [this topic on
   macos9lives](https://forums.macos9lives.com/index.php?topic=7904.0). You only see the file when you are logged in there.
   Apple's own stops with error 301 on my laptops. If you want to keep it, make a StuffIt archive of it. Then put it in the Trash and
   empty the Trash: when you insert a disc, Mac OS 9 opens the first Apple DVD Player it finds.
2. In Extensions Manager, **DVD Navigation Manager ATI** on and **ATI Resource Manager** off. Then restart. The first one comes with Apple DVD
   Player 2.7: if it is not in the list, that has to be installed again.

- **In full screen** (Present Video on Screen) the film runs too, but I have not measured its speed there. It can briefly cover the controller.
- **While you drag the controller,** the picture is dark.
- **On the iBook** the player opens with it, but I could not play a disc, because my iBook's drive is broken.
- **With a Radeon 9600 in a Power Mac G4** I haven't tried it.
- **At the size Fill Screen, the picture alone takes about three quarters of a 1.5 GHz processor's time.** A slower processor may drop
  pictures. A smaller window takes less.
- **With my control panel [CPU Speed](https://github.com/UnexpectedBomb/MacOS9-CPU-Speed), choose Full speed for a film.** At half speed my PowerBook showed about 18 pictures a second, at full
  speed about 26.
- **Interlaced video** is shown as it is, so fast movement in TV recordings may show fine lines. A disc that stores each half picture by itself
  (as "field pictures") would show a wrong picture. None of the discs I tried does.

## With two displays

- Connect the second display before you start a game. If one is connected during a game and the picture stands still, quit every
  3D program and start the game again.
- A game picks its display itself. Unreal Tournament takes the one with the menu bar, Return to Castle Wolfenstein always takes
  the first one. The other display is black until you quit.
- A game at a smaller size than the display's own fills the whole display on the card's first port only. On a Radeon 9600's second
  port, and on a laptop's external display, it is shown at its own size with a black border: ATI's driver can enlarge the
  picture of the first port only.
- Windows on the display without the menu bar, or across both, move as slowly as without the 2D extension.
- With mirrored displays, a game that changes the resolution takes about 10 seconds longer to start and to quit. It then runs as
  fast as without them.
- With two ATI cards in one Mac, both extensions use only the first one that Mac OS 9 lists. I haven't tried them beside an older ATI
  card that needs ATI's own extensions.

## Not tested yet

- The Macs and cards that the table calls Expected.
- ATI Apollo Display Driver on an eMac: it requires testing.
- The iBook with an external display.
- Any system but Mac OS 9.2.2, any OpenGL renderer but 1.3.5, and an `OpenGLLibrary` (Apple's) older than 1.2.5. Get Info
  shows which version yours is.
- A Mac that sleeps without Sleep Assistant.

## If something goes wrong

- **Start without the 2D extension:** hold Control during startup until the desktop appears.
- **Start with extensions off:** hold Shift during startup, as always. **A display driver most likely loads all the same.** To get rid of one,
  start the Mac from another disk, such as Mac OS X or the CD you installed Mac OS 9 from, and take it out of the Extensions folder.
- **Turn off OpenGL only:** make a text file called `ATI R3xx 3D Prefs` in the Preferences folder, with the one line
  `features 0x18FF`. No such file is needed otherwise.
- **Report it:** open an [issue](../../issues) with your Mac, your card and these files from the System Folder: `ATI R3xx 3D Log`,
  `ATI R3xx 2D Log`, and the ones of the same names ending in `(previous)`, which hold older startups. For a fault you can
  repeat, the line `log 1` in the Prefs file above makes the 3D log much more detailed. These logs stop at 5 MB each. For a DVD, send
  `ATI DVD Decoder Log`, which stops at 10 MB.

## How it works

- **3D:** Mac OS 9 has one door to 3D hardware, QuickDraw 3D RAVE. A game asks RAVE for a drawing engine, and this extension is
  one. ATI's OpenGL renderer uses the same door, with a private set of calls to ATI's own engines. This engine answers them as well,
  so OpenGL games run without a new OpenGL. The engine programs the chip through a command queue in video memory, with
  AMD's published microcode.
- **2D:** the extension patches QuickDraw's `CopyBits`. A plain copy from one part of the main screen to another goes to the
  chip, every other call goes to QuickDraw as before. One step of a large window took the MDD's card about 3 ms, and the processor
  145 to 280 ms. The extension checks some of its own copies, and if one is ever wrong, it says so in its log and turns itself off
  until the next restart.
- **Both** look at the card first and do nothing if it is not one they know.
- **DVDs:** Apple DVD Player's extension hands its pictures to a library called `ATI IDCT`, which ATI keeps inside ATI Resource Manager. ATI DVD
  Decoder is a library of the same name. It does the inverse transform and the motion compensation on the processor, and writes the
  picture, with the menu's highlights, straight to the screen.

## Building

See [BUILD.md](BUILD.md). The release files are built from this source, except `OpenGLRendererATI`, which is ATI's own.

## Credits and license

Developed by UnexpectedBomb, with engineering assistance from Claude (Anthropic). Released under the **MIT License**; see
[LICENSE](LICENSE). [NOTICES.md](NOTICES.md) has the notices of the parts by others:

- **Martin Stedron's** [macos9-nv34-driver](https://github.com/matrasoriginal/macos9-nv34-driver), which does the same for the
  12-inch PowerBook's GeForce FX Go5200, showed how such extensions can be built today. Both accelerators began from its
  structure.
- **darthnVader** (macos9lives) packed Apple's display driver for these PowerBooks for Mac OS 9 [in
  2018](https://forums.macos9lives.com/index.php?topic=4593.0), years before this project.
- **AMD** published the R300's microcode and register documents, and the **X.Org**, **Mesa** and **Linux** developers wrote the
  drivers that show how to use them.
- **Elliot Nunn's** cfmtool takes the display drivers apart and puts them together again.
- **knobsnswitches** (macos9lives) made the Apple DVD Player that starts on these laptops.
- The **MPEG Software Simulation Group** wrote the inverse transform in the DVD decoder.
- **[Retro68](https://github.com/autc04/Retro68)** is the compiler and toolchain.

The display drivers in the release are ATI's and Apple's own with small repairs, `OpenGLRendererATI` is ATI's own without any change,
and the icons are ATI's. They are not under this license, and the drivers and the renderer themselves are not in this repository. ATI and Radeon are trademarks of AMD, Mac OS is a trademark of Apple
Inc. This is an independent, unofficial project, not affiliated with or endorsed by either.

## Related

- [MacOS9-G4-Laptop-ROMs](https://github.com/UnexpectedBomb/MacOS9-G4-Laptop-ROMs): two Mac OS ROM files, one for the
  aluminum PowerBook G4 and one for the iBook G4 of mid 2005, and what else these laptops need
- [MacOS9-CPU-Speed](https://github.com/UnexpectedBomb/MacOS9-CPU-Speed): full, half or automatic processor speed
- [MacOS9-Sleep-Assistant](https://github.com/UnexpectedBomb/MacOS9-Sleep-Assistant): sleep and wake for G4 Macs with an NEC USB chip
- [MacOS9-USB2-EHCI](https://github.com/UnexpectedBomb/MacOS9-USB2-EHCI): USB 2.0 for Mac OS 9
- [MacOS9-FW800-FireWire](https://github.com/UnexpectedBomb/MacOS9-FW800-FireWire): the FireWire 800 fix for the MDD
- [MacOS9-Airport-Extreme](https://github.com/UnexpectedBomb/MacOS9-Airport-Extreme): AirPort Extreme for Mac OS 9
