# Artwork (local-assets)

The shell draws with Microsoft's own Vista artwork, which this repository does not contain and cannot. You build it from YOUR OWN
install media (a Vista ISO or its `sources/install.wim`):

    tools/setup-assets.sh /path/to/vista.iso          # or install.wim; image index 4 (Ultimate) by default
    tools/check-assets.sh                             # what is present / missing, per folder

Needs: wimlib, icoutils (wrestool, icotool), python3 + Pillow, 7z for an ISO. `local-assets/` is git-ignored: never publish it.

What gets built, in order: raw system files (`extract-assets.sh`), then one script per program (`extract-*.sh`), then every icon and
bitmap listed in `tools/assets-map.txt` (`extract-mapped-assets.py`: one line per file, which binary and which resource it comes from).
About 91 % of the files are rebuilt that way, byte for byte.

The rest, marked `manual` in `tools/assets-manifest.txt` (about 270 files), was made by hand: sprites cut from screenshots of a real
Vista (Mail's toolbars, Media Player's navigation orbs, the logon and lock-screen logo, the screensaver logo and flare), frame sprites
sliced from the Aero theme, a few hand-written SVG skins (Start menu, clock, volume) and some composed icon sheets. A program that lacks
them still starts, but those parts look plainer. To carry them between your own machines: `tools/assets-private-pack.sh pack` here,
`unpack` there (the archive is Microsoft artwork too: keep it private).
