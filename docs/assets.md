# Artwork (local-assets)

The shell draws with Microsoft's own Vista artwork, which this repository does not contain and cannot. You build it from YOUR OWN
install media (a Vista ISO or its `sources/install.wim`):

    tools/setup-assets.sh /path/to/vista.iso          # or install.wim; image index 4 (Ultimate) by default
    tools/check-assets.sh                             # what is present / missing, per folder

Needs: wimlib, icoutils (wrestool, icotool), python3 + Pillow, 7z for an ISO. `local-assets/` is git-ignored: never publish it.

What gets built, in order: raw system files (`extract-assets.sh`), then one script per program (`extract-*.sh`), then every icon and
bitmap listed in `tools/assets-map.txt` (`extract-mapped-assets.py`: one line per file, which binary and which resource it comes from).
`tools/peres.py` reads the resources of Windows and .NET programs for it.

What Vista does not hold as one file is made last, by `tools/compose-assets.py`: Mail's toolbars and Media Player's round buttons are put
together from the icon strips and frames in the programs, the logos from the About box's banner, the console font from `vga850.fon`; a few small
glyphs are drawn by the script itself. The vector skins (`start/*.svg`, `tasks.svg`, `clock/*.svg`, `volume/*.svg`) are the work of the
[vistathemeplasma](https://github.com/aeroshell-desktop/vistathemeplasma) project (GPL, LGPL and AGPL): the script downloads them from there, at
one fixed version and checked against its checksum. This is the only step that needs the network. It never replaces a file that is there (`--force` does).

The themes below can also be installed without a terminal: *Personalization > Theme > Install themes...*

## Other Windows Vista themes

    tools/vista-theme.py theme.zip        # or .rar, .7z, or the unpacked folder

reads YOUR OWN download (nothing in it is run) into `~/.local/share/wayhorn/styles/<name>`. *Install Themes* does the same. The artwork is its
author's: do not publish it.

## AeroVG

    tools/setup-aerovg.sh "/path/to/AeroVG Theme for Windows Vista"

reads YOUR OWN copy of Vishal Gupta's theme (nothing in it is run) into `~/.local/share/wayhorn/styles/aerovg`: the controls through
`tools/msstyles-import.py`, the Start button and the caption buttons from `AeroVG.msstyles`, Explorer's curtain from `shellstyle.dll`.
The clear taskbar, Start menu and window frame are drawn by Wayhorn.

## Longhorn themes

    tools/setup-longhorn.sh /path/to/longhorn_4074.iso [aero.msstyles]

takes from YOUR OWN build 4074 media its Slate and Jade styles and its wallpaper (`WINDOWS/I386/lnghrnm6.jpg`), imports them
(and the "patched Aero" style, if you give it) with `tools/msstyles-import.py` into `~/.local/share/wayhorn/styles/longhorn-*`,
and the wallpaper into `~/.local/share/wayhorn/longhorn/`; Personalization > Theme then lists the Longhorn themes. Build
4074's `install.wim` is older than what wimlib reads, so this uses 7z. The build's logon screen comes along
(`logonui.exe`, or `authui.dll` from 5112 on) into the style's `assets/logonui/`; `tools/wayhorn-logon-look.sh` hands it to the logon screen.
The script also takes Plex from build 4029, the first Slate from 4053, the silver style from 5048 and
Beta 1's Aero from 5112, each with its wallpaper. From 5259 it takes Aero as drawn over glass: the caption buttons out of the
style's atlas (stream 848), the Start button, taskbar and Start menu pictures (their colours are stored multiplied by the alpha).
`tools/longhorn-art.py` (run by the script) puts the build's shell icons (shell32.dll, appwiz.cpl, nusrmgr.cpl) and branding
(basebrd.dll, shellbrd.dll, winbrand.dll) into the style's `assets/` folder, laid out as the shell's own: programs look there first.
With `realesrgan-ncnn-vulkan` installed (optional) each wallpaper also gets an enlarged copy in `longhorn/hd/`, which the themes prefer.

## Ultimate Extras sound schemes

The two sound schemes of the Windows Ultimate Extras, Glass and Pearl, come from your own copy of the Ultimate Extras (its ISO, or
`windowssoundschemes-amd64-intl-setup.exe` from it):

    tools/extract-ultimate-sounds.sh "/path/to/Windows Vista Ultimate Extras.iso"

They land in `local-assets/win/Media/Schemes/Glass` and `.../Pearl`, named as Windows names them, and Personalization > Sounds lists
them as "Ultimate Extras Glass" and "Ultimate Extras Pearl". Needs 7z.

## Pointer schemes

`tools/extract-cursor-schemes.py` (run by `setup-assets.sh`) turns Vista's pointer schemes into Xcursor themes in
`local-assets/wayhorn/cursors/` (Windows Aero, its large and extra large sizes, Windows Black, Windows Standard, 3D-Bronze,
Dinosaur and the others), with the scheme list and the .cur/.ani files from your install image. Mouse Properties > Pointers lists
them as Vista does and links the one you pick into `~/.local/share/icons`. The Windows Inverted schemes are left out: their cursors
invert the screen under them, which an Xcursor cannot do.

