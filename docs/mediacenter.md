# Wayhorn Media Center

[![English](https://img.shields.io/badge/lang-English-blue.svg)](mediacenter.md) [![Italiano](https://img.shields.io/badge/lang-Italiano-green.svg)](mediacenter.it.md)

A native recreation of **Windows Vista's Media Center** for Wayhorn: the full-screen "10-foot" interface you drive
from the sofa with a keyboard, a mouse, a gamepad or a Media Center remote. Written in C (cairo, pango, libmpv); the
layout, fonts, colours and animation timings come from Media Center's own markup, and the artwork, sounds and fonts
from **your own** Vista install image (nothing of Microsoft's is in this repository).

It starts from the Start menu (**Windows Media Center**) or as `wayhorn-mediacenter` (`--window WxH` for a window).

## What it does

| Start menu | What is there |
|---|---|
| **Pictures + Videos** | picture library (folders, tags from Photo Gallery, date taken), slide show (fade, pan and zoom, animated), picture details with Rotate and Touch Up, video library |
| **Music** | music library (albums, artists, genres, songs, composers), now playing, queue, **Visualize** (the same visualizations as Wayhorn Media Player, from Media Center's own sound only), radio (radio-browser.info), search |
| **TV + Movies** | **live TV** from free, legal IPTV lists ([Free-TV/IPTV](https://github.com/Free-TV/IPTV), your country by default) and your own M3U lists; a **guide** with the programmes (XMLTV); **recording** to Recorded TV with ffmpeg; recorded TV; DVD |
| **Online Media** | **games** (below) and **Jellyfin** (your own server: libraries, continue watching, resume points kept in sync) |
| **Tasks** | settings, Library Setup, burn a CD/DVD, media only, shutdown |

Plus: colour schemes for the background (Media Center blue, twelve colours, or one a month, dimmer at night),
the transport bar, More Info menus (right click, Ctrl+D or the Menu key), and Media Center's keyboard shortcuts.

### Games (emulators only)

**Online Media > games** finds the games of emulators in your Games folders (Settings > Library Setup > Games; by
default `~/Games`, `~/ROMs`, `~/Emulation/roms`, `~/ES-DE/ROMs`, `~/RetroPie/roms`...) and starts them in the right
emulator. Not Steam, not PC games.

- **25 systems**, NES to PS4. A game is recognised by its extension; the shared ones (`.iso`, `.chd`, `.cue`, `.zip`)
  by the folder they are in (`PS2`, `snes`, `gamecube`...), and an `.iso` also by what is inside it (PS1/PS2, PSP,
  GameCube, Wii, Xbox). A `.m3u` makes one game of several discs; PS3/PS4 games are folders, named by their PARAM.SFO.
- **Emulators**: the standalone one for the system (in `PATH`, as a Flatpak, or an AppImage in `~/Apps`,
  `~/Applications`, `~/AppImages`, `~/.local/bin`), else **RetroArch** with a core for it.
- **Your own launcher**: an executable `.sh` beside a game, named as the game or containing its serial (e.g.
  `BLUS31197`), starts it instead - handy for vkBasalt/ReShade or special settings.
- **Covers**: a picture beside the game, the emulators' own covers (PCSX2, DuckStation, RPCS3), ES-DE's or RetroArch's,
  else **downloaded automatically** from [libretro-thumbnails](https://github.com/libretro-thumbnails) (no account).
  **More Info > Change Cover** picks one from **SteamGridDB** (needs your free API key: steamgriddb.com > Preferences >
  API, then Settings > Games) or any picture of yours; **Default Cover** goes back.

## Controls

| | Keyboard | Gamepad (any, via SDL2) | Media Center remote |
|---|---|---|---|
| move | arrows | d-pad / left stick | arrows |
| OK | Enter | A | OK |
| back | Esc / Backspace | B | Back |
| More Info | Menu / Ctrl+D / right click | X | More Info |
| play / pause | Space (in players), Ctrl+P | Y | Play / Pause |
| Start page | - | Start / Guide | green button |
| page / channel | Page Up / Down | LB / RB | Ch + / - |
| rewind / forward | Ctrl+Shift+B / F | LT / RT | Rew / Fwd |
| guide, live TV, recorded TV, music, pictures, videos | Ctrl+G, T, O, M, I, E | | their buttons |
| record (live TV) | R / Ctrl+R | | Record |
| channel number | digits | | digits |

Alt+Enter switches between window and full screen. A remote works through the kernel (eHome/MCE receivers and others
with an rc keymap) or through `lircd`.

## Trying it

1. **Build and install Wayhorn** as the [README](../README.md) says (`tools/install.sh`).
2. **The artwork**: Media Center's comes out of a Vista **Home Premium or Ultimate** image, together with the rest:
   `tools/setup-assets.sh /path/to/vista.iso` (it runs `tools/extract-mediacenter-assets.sh`; needs `wimlib-imagex`
   and `icoutils`). Without it Media Center starts but has no pictures.
3. **What it needs at run time**: libmpv, SDL2, sqlite, libexif, taglib, json-glib (to build), and the programs
   `ffmpeg`, `curl`, `parec` / `paplay` (PipeWire's or PulseAudio's), `zenity` (folder and picture choosers),
   `ffmpegthumbnailer` (video thumbnails); optionally `jpegtran` (lossless rotate) and emulators for the games.
   `tools/wayhorn-doctor.sh` checks them all.
4. Open **Windows Media Center** from the Start menu. TV needs nothing to set up (Settings > TV to change the
   country or add your own lists); Jellyfin asks for your server the first time; games look in `~/Games` and the
   other usual folders.

If something goes wrong, a crash leaves a backtrace in `~/.cache/wayhorn/mediacenter/crash-*.txt`.
