# The display drivers

A display driver sets the resolution and the colors, draws the pointer and finds the displays. The 3D and 2D extensions run on
top of it. The two extensions are one file for all cards; a display driver belongs to one kind of card.

| File on the Mac | The card's name | Tested | What it is |
|---|---|---|---|
| **ATI Piton Display Driver** (`piton/`) | `ATY,Piton`: a Radeon 9600 from a Power Mac G5 | in a Power Mac G4 MDD FireWire 800 | the driver from the card's own ROM, ATY,Piton 1.0.1f88 (Mac OS X 10.4.11 has the same copy), with three repairs |
| **ATI Jasper Display Driver** (`jasper/`) | `ATY,Jasper`: the Mobility Radeon 9600 and 9700 | PowerBook G4 15-inch 1.5 GHz (PowerBook5,4) | Apple's copy from Mac OS X 10.4.11, ATY,Jasper 1.0.0b226, with one repair |
| **ATI Snowy Display Driver** (`snowy/`) | `ATY,Snowy`: the Mobility Radeon 9550 | iBook G4 Mid 2005 (PowerBook6,7), the 14-inch | Apple's copy from Mac OS X 10.4.11, ATY,Snowy 1.0.0b188, with one repair |
| **ATI Apollo Display Driver** (`apollo/`) | `ATY,Apollo`: the Radeon 9600 built into the eMac 1.42 GHz of 2005 | **requires testing:** I have only run it in an emulator, with a simulated graphics card | Apple's copy from Mac OS X 10.4.11, ATY,Apollo 1.0.1f87, with three repairs |

Piton, Jasper, Snowy and Apollo are ATI's own code names. Mac OS 9 does not look at the file's name: it takes an 'ndrv' file whose driver
has the card's name and a higher version than the driver the card brought along. So on a card with any other name these files do
nothing. The [first page](../README.md#which-extensions-go-with-which-mac) has all the Macs where each one is expected to work.
Owners' reports show the name `ATY,Jasper` in the PowerBook5,2, 5,6 and 5,7. For the 5,3 and the 5,5 it follows from their chip,
because Mac OS X 10.4.11 has no other driver for it. The eMac's `ATY,Apollo` is from [65a's
topic](https://forums.macos9lives.com/index.php?topic=7683.0) on macos9lives.

## The repairs

| | Piton | Jasper | Snowy | Apollo |
|---|---|---|---|---|
| **The frozen pointer.** The card's vertical blank interrupt gets switched off, often at startup, and the pointer stands still | repaired | repaired | has the same fault in its code, so it has the same repair; the iBook itself was never seen to freeze | has the same fault in its code, so it has the same repair |
| **Startups that take minutes.** The driver finds a change of displays that was none, checks again, and finds another | repaired; plugging displays in and out still works | not seen | not seen | has the same fault in its code, for the socket of the external display, so it has the same repair |
| **The gray screen.** After a change of colors or resolution the whole screen has one gray tint | repaired | never had it | never had it | has the same fault in its code, so it has the same repair |

Where the frozen pointer comes from, in short: these drivers turn the interrupt on once, at the start. Several things can turn it off
after that, among them a call that the drivers misread and the way the two halves of a dual-head driver write the same register.
Nothing turns it on again. The repaired drivers read that call correctly, turn the interrupt on again wherever the old code
could leave it off, and look after it a few times a second.

The long version is at the top of each `vblk.c`, with the addresses in ATI's code. That file is the repair: the patcher beside it
compiles it, puts it behind ATI's code in the driver, and points ATI's own calls to it.

## If the screen stays dark

Holding Shift at startup most likely does not stop these drivers: the part of Mac OS 9 that loads an 'ndrv' file from the Extensions
folder never looks at the keyboard. I read that in its code, and have not tried it. Start
the Mac from another disk, such as Mac OS X or the CD you installed Mac OS 9 from, and take the file out of the Extensions folder. The Mac then uses the
driver it had before. On an eMac, and on a PowerBook that is marked Expected, make sure beforehand that you have such a disk: the [first
page](../README.md#which-extensions-go-with-which-mac) says why.

## The Radeon 9600 with two displays

- Only the first port's picture is stretched to the whole display. At a size below the display's own, the second port shows the
  picture as it is, with a black border. The chip has one scaler, and ATI's driver gives it to the first port. The PowerBook's
  external display behaves the same way.
- ATI's driver spends about three seconds on an empty port at each startup and each wake.

## A log, if you need one

The repaired drivers write down what they repair, in memory: a property on the card's entry in the Name Registry. They write no file.

## Building

No driver is in this repository, because they are ATI's and Apple's. Each build script takes its driver out of `ATIDriver` from
Mac OS X 10.4.11 and checks it. See [BUILD.md](../BUILD.md).
