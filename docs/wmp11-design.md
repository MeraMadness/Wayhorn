# Wayhorn Media Player (WMP11 clone) - design (Wayhorn is the project codename)

Reference: Windows Media Player 11 from the user's Vista VM (local-assets/ref/wmp11-library.png, captured under Vista Basic).
Goal: look and behave like WMP11; the backend is YouTube Music (via yt-dlp) plus the local library, and it burns/rips discs.

## What the reference shows (Library > Songs, 900x733)
- Window: normal framed toplevel (the compositor draws the frame; Basic/Aero follow the scheme).
- Black glossy navigation bar, 42 px: back/forward orbs at left, tabs `Now Playing | Library | Rip | Burn | Sync | <logo> Bing`.
  Selected tab = blue glossy rounded button with a small down-arrow (drop-down menu). The Windows flag + "Bing" slot becomes our online slot.
- Address/breadcrumb row: note icon > `Music > Library > Songs`, view-options buttons, `Search` box with magnifier + drop-down, a blue "back to Now Playing" arrow at far right.
- Left navigation pane: tree. `Playlists` (Create Playlist), `Library` (Recently Added, Artist, Album, Songs, Genre, Year, Rating).
- Details pane: grouped list, group header in blue with a rule (artist), art tile with drop shadow, album block (title/artist/genre/year), track rows
  (track no., title, length, 5-star rating, contributing artist). Columns resizable with headers; flat-colour pale blue background.
- Bottom transport bar (pale blue): shuffle, repeat, stop, prev, big round blue Play, next, mute, volume slider; at far right "switch to Now Playing / skin" corner buttons.
- Other views seen by changing Library node: Artist/Album = tile grid with stars and counts.

## Architecture
- One binary, `wayhorn-wmp`, C + Cairo/Pango like the other shell clients (shell/ui.c toolkit, own widgets); xdg toplevel, app_id `wayhorn-wmp`.
- Playback: GStreamer `playbin` (1.26 installed). Local files, `cdda://` tracks and HTTP streams all go through it; spectrum/level
  elements feed the Now Playing visualisations later. Taskbar's existing MPRIS toolbar keeps working: we expose `org.mpris.MediaPlayer2.wmp`.
- Library: SQLite database (`~/.local/share/wayhorn/wmp/library.db`), scanner walks `~/Music` with TagLib (title, artist, album, year, genre,
  track, length, art); cover art cache of 200x200 PNGs. inotify for live updates. Ratings and play counts live in the DB.
- Online (YouTube Music): `yt-dlp` as a subprocess, never an in-process scraper.
  - Search: `yt-dlp "ytmsearch25:<query>" --flat-playlist -J` (songs); albums/artists via music.youtube.com browse URLs with `--flat-playlist`.
  - Play: `yt-dlp -f bestaudio -g <url>` returns a direct stream URL for playbin (cached for its lifetime); queue entries resolve lazily one track ahead.
  - "Add to library": `yt-dlp -x --audio-format opus|mp3 --embed-metadata --embed-thumbnail -o ~/Music/...` so downloads become ordinary local files.
  - Signed-in features (your playlists, likes) later through yt-dlp `--cookies-from-browser`; nothing stored by us except a cookie-file path in config.
- Burn: staged on disk, then
  - Audio CD: decode each track to 44.1 kHz 16-bit stereo WAV with ffmpeg (optionally normalise), `cdrecord -audio` (installed) in DAO mode, track gaps per WMP default.
  - Data CD/DVD and "Data DVD": `xorriso -as mkisofs`/native `xorriso -outdev` (installed), multi-session off, verify after burn.
  - Progress parsed from the tools' output into WMP's burn list progress bar; eject/blank via `xorriso -blank as_needed`.
  - Drive detection via `/sys/class/block/sr*`, media type via `cd-info`/udisks; capacity bar for 80-minute CD / 4.7 GB DVD.
  - No drive in the dev machine: tests burn to image files (`cdrecord dummy` is not possible, so xorriso/`cdrecord -dummy` against loop images) and mock the drive layer.
- Rip: `cdparanoia` (installed) + `ffmpeg` to FLAC/Opus/MP3, tags from MusicBrainz using a disc ID computed from the TOC (`cd-info`/libcdio 2.4);
  falls back to "Track 01..". Rip tab mirrors WMP11 (checkbox list, Rip CD button, format/quality in Options).
- Sync tab: lists removable players (MTP/USB mass storage via udisks); phase 4, low priority.

## Screens and phases
0. Assets (blocker for pixel-faithful art): extract the real WMP11 bitmaps (nav bar, tabs, transport, play orb, stars, tree icons) from `wmploc.dll`/`wmp.dll`
   of the user's Vista install.wim into local-assets/wayhorn/wmp (same policy as the other art; nothing hand-drawn if the original exists).
1. Shell + playback: window, black nav bar and tabs, transport bar, volume, seek, GStreamer, MPRIS; Library view with Songs/Album/Artist/Genre/Year/Rating and search.
2. Online: the Bing slot becomes "YouTube Music" - search box, results list/grid, play, add to library, queue ("Now Playing" list).
3. Burn and Rip: burn list pane (right side, as in WMP11), capacity meter, Start Burn, progress, eject; Rip tab with TOC list.
4. Now Playing view with visualisations (Bars, Scope), playlists (create/save as m3u), Sync, taskbar thumbnail toolbar, skin-mode mini player.

## Risks / decisions to confirm
- YouTube Music via yt-dlp breaks when YouTube changes; keep yt-dlp out of the repo and call the user's installed binary, show a clear error and a "update yt-dlp" hint.
- Streaming and downloading YouTube content may violate its terms of service in some uses; the app is a client for the user's own use and does not bundle content.
- The burn path cannot be tested with real media on this machine; every step is covered by an image-file mode, but a real disc test needs the user's drive.
- WMP11 uses proprietary art: stays in gitignored local-assets, extracted by the planned publish script from the user's own Vista media.
