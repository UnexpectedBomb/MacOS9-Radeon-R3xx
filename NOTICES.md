# Notices

This project's own code is under the MIT License, see [LICENSE](LICENSE). These parts are by others, or began with their work.

## macos9-nv34-driver, by Martin Stedron

The 2D extension (`qd-accel/r3qa.c`, `qd-accel/init68k.c`) and the 3D extension (`rave/rv_main.c`, `rave/rv_pure.c`) began from the structure of
[macos9-nv34-driver](https://github.com/matrasoriginal/macos9-nv34-driver) at commit 4f5866d. The files name what came from it.

```text
MIT License

Copyright (c) 2026 Martin Stedron

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## The R300 command processor's microcode, by AMD

`cp-test/r3xx_cp_ucode.h` holds it, and it is built into ATI R3xx 3D Accelerator.

```text
Copyright 2007 Advanced Micro Devices, Inc.
All Rights Reserved.

Permission is hereby granted, free of charge, to any person obtaining a
copy of this software and associated documentation files (the "Software"),
to deal in the Software without restriction, including without limitation
the rights to use, copy, modify, merge, publish, distribute, sublicense,
and/or sell copies of the Software, and to permit persons to whom the
Software is furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice (including the next
paragraph) shall be included in all copies or substantial portions of the
Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
IN NO EVENT SHALL THE COPYRIGHT OWNER(S) AND/OR ITS SUPPLIERS BE
LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION
OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION
WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
```

## The inverse transform of the DVD decoder, by the MPEG Software Simulation Group

`McIdct` in `dvd-decoder/mpeg_core.c` is the function in `idct.c` of the group's program mpeg2decode, written again with a different
scratch buffer. It is built into ATI DVD Decoder.

```text
Copyright (C) 1996, MPEG Software Simulation Group. All Rights Reserved.

Disclaimer of Warranty

These software programs are available to the user without any license fee or
royalty on an "as is" basis.  The MPEG Software Simulation Group disclaims
any and all warranties, whether express, implied, or statuary, including any
implied warranties or merchantability or of fitness for a particular
purpose.  In no event shall the copyright-holder be liable for any
incidental, punitive, or consequential damages of any kind whatsoever
arising from the use of these programs.

This disclaimer of warranty extends to the user of these programs and user's
customers, employees, agents, transferees, successors, and assigns.

The MPEG Software Simulation Group does not represent or warrant that the
programs furnished hereunder are free of infringement of any third-party
patents.

Commercial implementations of MPEG-1 and MPEG-2 video, including shareware,
are subject to royalty fees to patent holders.  Many of these patents are
general enough such that they are unavoidable regardless of implementation
design.
```

## cfmtool, by Elliot Nunn

`tools/cfmtool.py`, unchanged, from [tbxi-patches](https://github.com/elliotnunn/tbxi-patches). It is used when the display drivers
are built and is part of no release file.

```text
Copyright (c) 2019 Elliot Nunn

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## References

AMD's register documents, X.Org's xf86-video-ati, Mesa's r300 driver, and Linux's radeon and radeonfb drivers were read to learn what
the chip's registers mean and in which order to use them. Register names follow their headers, and comments name the place where
a fact comes from. The code here was written for this project.

What QuickDraw itself does was read in the System 7.1-era sources in Elliot Nunn's boot3; comments call them BOOT3. None of their code is
here.

## Not under this repository's license

- **The display drivers.** ATI Piton Display Driver, ATI Jasper Display Driver, ATI Snowy Display Driver and ATI Apollo Display Driver on
  the release page are drivers by ATI and Apple with small repairs of mine inside. The repairs (`vblk.c` and the patchers) are under the MIT
  License, and the drivers are not. They are not in this repository.
- **OpenGLRendererATI 1.3.5** on the release page is ATI's own file, unchanged: "©1999-2004 ATI Technologies Inc. All rights
  reserved." It came with ATI's last Mac OS 9 update, of January 2005, and is there because it is the only version I have tried
  OpenGL games with. It is not in this repository.
- **The icons,** in `icons/`, `display/jasper/jasper_icon.r` and `dvd-decoder/ati_dvd_decoder_icon.r`, are ATI's.
- **Short pieces of Apple's and ATI's machine code** stand in the sources as numbers. A patch compares them with what it finds before it
  changes anything, so that it never touches another version.
