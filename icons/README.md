# The icons

ATI's own icons, so that the extensions look at home beside ATI's:

| file | used by |
|---|---|
| `ati_3d_accelerator_rave_icon.r` | ATI R3xx 3D Accelerator |
| `ati_extension_icon.r` | ATI R3xx 2D Accelerator, ATI Piton Display Driver, ATI Snowy Display Driver, ATI Apollo Display Driver |

ATI Jasper Display Driver wears the icon of ATI's MPP Manager (`../display/jasper/jasper_icon.r`). The icons are ATI's and are not
under this repository's license.

Each file holds a custom icon family at ID -16455, where the Finder looks for a file's own icon. The Finder also needs a flag in the
file's Finder info: the build scripts set it with `../scripts/set-custom-icon.py`, and `../scripts/check-icon.py` checks that both
are there. The files were made by scripts that are not in this repository; nothing here needs them again.
