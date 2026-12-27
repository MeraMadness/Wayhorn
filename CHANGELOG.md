# Changelog

What changed from one release to the next, for people who use Wayhorn. The details (where in the code, how it was
measured in the Vista VM, what is still a guess) are in [docs/bugs-0.3.md](docs/bugs-0.3.md).

## 0.4.2 (2026-12-27)

Installing Wayhorn, repaired: the scripts were tried from nothing on seven distributions. No new features.

### Installing
- **Vista discs in any language**: `setup-assets.sh` reads the disc's own language (French, Italian, German...) instead of looking only for the
  English folders; before, the Help pictures were missing and some other steps got incomplete data. Wayhorn's own texts stay in English.
- **A guided installation**: `./setup.sh` asks everything first (your Vista disc, the logon screen, keyboard, effects, Bluetooth), shows the
  plan, then does it, in English or Italian. A step that fails can be tried again or skipped. `--plan` changes nothing.
- **NixOS**: a package, a module and a flake (`docs/nixos.md`); `sudo wayhorn-assets vista.iso` takes the artwork from your disc.
- **`wayhorn-doctor.sh --install` installs everything**: one package name that a distribution did not know made its package manager
  refuse the whole list. The names are corrected for every distribution, each is checked before asking, and at the end it says what
  is still missing. New `--yes` for no questions.
- **`build-deps-from-source.sh` works**: it builds wlroots 0.20.3 and scenefx 0.5, and also the libraries they need when yours are too
  old (Debian 13: wayland, libdrm, xkbcommon, pixman), only what is missing; an error is shown with its reason. `install.sh` finds the
  result by itself and installs it with Wayhorn, so that the logon screen can use it too.
- **The logon screen with greetd**: new `sudo tools/setup-greetd.sh` (`--undo`, `--check`) sets it up on systemd, OpenRC and runit, with
  your distribution's own greetd user and a free console. The old example named a user that most distributions do not have.
- `install.sh` works with doas, and says at once when the artwork, meson or ninja are missing.

### Fixes
- **The logon screen was black**: it was there and took the password, but nothing was painted.
- When the graphics cannot start, the logon screen gives way to a text login instead of starting over for ever.
- **VirtualBox and VMware: the pointer is visible.** Without 3D acceleration Wayhorn now starts too, drawn by the processor.
- **Raspberry Pi, other ARM boards and virtual machines** get a light look: glass without blur and no window animations
  (`performance=auto|full|lite|basic` in `~/.config/wayhorn/compositor`). Not measured on a Raspberry Pi yet.
- The keyboard layout is the system's one; it was Italian for everybody.
- The Command Prompt opens without bash too (Alpine), and shows folder and user names that start with v, d, h, t... correctly.
- **Adding a Bluetooth device works.** Devices that ask for a code or a confirmation could never be added; the ones found vanished from the
  system's list after a few seconds; and the wrong one could be picked while the list was changing. The wizard now shows the code, lets you
  type one, and says why when it fails.
- **Bluetooth Devices** connects and disconnects, turns Bluetooth on and off, and lets other devices find the computer. The taskbar icon's
  "Bluetooth settings" and "Add a Bluetooth device" open Wayhorn's own windows; they needed Blueman.

## 0.4.1 (2026-12-23)

### Portability
- **musl** (Alpine, Void musl, Gentoo musl): Wayhorn builds and runs on it - no glibc-only calls (crash backtraces
  where `execinfo.h` exists, `malloc_trim` and a static recursive mutex only with glibc), and glibc's 8 MiB thread stack
  asked for on musl (`-z stack-size`; musl's 128 KiB is too small for the scanners). Built on Alpine 3.25, where the
  compositor, the shell's programs and Media Center run. `wayhorn-doctor.sh` knows Alpine's packages (`apk add`).
- The session is called "Wayhorn Desktop" everywhere (the README and the install scripts still said "Windows Vista
  Desktop"); README.it.md and docs/mediacenter.it.md in Italian; meson's version follows the release again.

## 0.4.0 (2026-12-23)

### Wayhorn Settings
- **Wayhorn Settings**, a Control Panel item (Classic View, or `wayhorn-explorer --settings`) for what was only in files:
  variable refresh rate (off, for full-screen games, always), tearing for full-screen games, frame statistics in the
  session log (`~/.config/wayhorn/compositor`); tiling, the window under the pointer activated, the space between tiled
  windows (`~/.config/wayhorn/wm`). A change takes effect at once; lines of the files it does not know are kept. Links to
  restart the taskbar and desktop and to open the session log. Laid out as Vista's Power Options page, dark mode included.

### Gadget Maker
- **Gadget Maker** (`wayhorn-gadgetmaker`, in the Start menu after `tools/wayhorn-desktop-entries.sh`): make a Sidebar
  gadget without writing one. Its name, description, author, height, how often it updates and its background on the left
  with its elements (a text, which may hold commands such as `$(date +%H:%M)`; a bar whose value a command prints; a
  picture; a box), the chosen element's position, size, font and colour in the middle, a live preview on the right drawn
  by the Sidebar's own code (moved to `shell/gplugdraw.c`). Save writes the gadget folder (`gadget.ini`, `gadget.sh`,
  the pictures, `design.txt`) to `~/.local/share/wayhorn/gadgets/`, where the Sidebar's gallery finds it; Open edits it
  again.

### Visual styles
- An imported visual style (`tools/msstyles-import.py`, then Personalization > Appearance Settings) now dresses the
  **taskbar** (its TaskBar background and TaskBand buttons, in their states: normal, hot, pressed, active) and the
  **taskbar's menus** (Menu: background, borders, icon gutter, separators, the hot item), not only the window frames.
  The pictures are found through the style's own properties, so any style made for Vista works; nine-sliced with its
  sizing margins (`ui_vstyle_part()` / `ui_vstyle_draw()` in `shell/ui.c`). And the **Start menu**: its background
  (StartPanel's places list), the programs pane, the All Programs row and the power button's arrow; the search box keeps
  Wayhorn's own.

### Wayhorn Media Center
- **Wayhorn Media Center** (`wayhorn-mediacenter`, Windows Media Center as in Vista, in the Start menu after `tools/wayhorn-desktop-entries.sh`), first part:
  the Start page as in Vista, full screen. The launch (the Windows flag with "Wayhorn Media Center" - Media Center's own pictures redrawn with the new name in the same fonts - gleams, flare and
  reflection, and Media Center's intro sound), the animated background (its 18 s loop of light layers), "start", the
  logo with the name and then the clock, the categories that wrap round (Pictures + Videos, Music,
  TV + Movies, Tasks) and each one's strip of quick links under the fixed selector frame; arrows, Page Up/Down, the
  mouse wheel, hover and click; Media Center's own focus and select sounds. Laid out from Media Center's own markup and
  checked against the Vista VM to within a few pixels. Its pictures, sounds and Segoe Media Center fonts come from your
  install.wim (`tools/extract-mediacenter-assets.sh`, also run by `tools/setup-assets.sh`).
- **The pages behind the links**, laid out from Media Center's markup and the VM: the **picture library** (folders,
  tags - Photo Gallery's own - and date taken; folders open as a 3-row gallery by name or by date), the **video
  library** and **recorded tv** (Videos/Recorded TV, with its details page: Play, Delete), the **music library**
  (albums, artists, genres, songs, composers; album details with Play Album, Add to Queue, Shuffle), each with
  Media Center's pivots, gallery, focus frame, details and counter; **play all** for pictures (a slide show) and music
  (shuffled); the music **search** (type, the songs narrow down).
- **Playback** through libmpv: the picture viewer and **slide show** (cross-fade, or pan and zoom), **videos** full
  screen with the seek bar (skip back 7 s / forward 30 s as Media Center), **now playing** (the cover, the song,
  the elapsed time large and faint; View Queue, Visualize, Play Slide Show, Shuffle, Repeat), the **queue** and
  **edit queue** (move up, down, remove), the small cover at the bottom left of the other pages, and the
  **Now Playing + Queue** category on the Start page while music plays, as in Vista; **visualize** draws the music
  with FFmpeg's spectrum; **play dvd** plays the disc in the drive (or says there is none, in Media Center's dialog).
- **live tv**: the free-to-air channels of your country from the Free-TV/IPTV list (only channels their
  broadcasters stream for free; Italy by default, others or your own M3U list in Settings > TV), full screen with
  the channel info bar, channel up / down (Page Up / Down, the arrows, ch + / -), the channel list as the guide.
- **radio**: the stations of your country from radio-browser.info and the ones you played (recent).
- **settings**: General (start in full screen, the start animation, sounds, the animated background, Library Setup,
  About), TV, Pictures (slide show transition, time per picture, random order, captions), Music, and **Library
  Setup**: the folders watched for pictures, videos, music and recorded TV. **burn cd/dvd** asks for the kind of disc
  (Audio CD, Data CD/DVD, DVD Video) and opens Wayhorn's Media Player, Explorer's burn folder or DVD Maker;
  **media only** keeps it full screen without minimize and close.
- The **guide** of live TV has the programmes: the country's XMLTV guide that the Free-TV list names (fetched every
  12 hours), matched to the channels by name; a Media Center grid of channels and half hours with the focused
  programme's title, times and description above it and a line at the present time; the info bar shows what is on,
  its times, what comes next and how far it has gone.
- The **context menu** (right click, Ctrl+D or the Menu key, as Media Center's More Info): Picture Details, Play, Add to
  Queue, Album Details, Delete (asks first), Burn, Play Slide Show, then View Small / View Large, View List, Library
  Setup and Settings, the page behind pushed back as on the VM. **Picture details**: the picture large with its
  folder, date and tags; Play Slide Show, Rotate (lossless for JPEG), Touch Up (Photo Gallery), Delete, Next,
  Previous.
- Galleries wider than the screen **go round** as Media Center's (the last column 70 before the first; the last
  items show at the left).
- A crash leaves its backtrace in `~/.cache/wayhorn/mediacenter/crash-*.txt`.
- **Your own lists of channels** (Settings > TV > Channel Lists): add M3U / M3U8 lists from an address (fetched again
  once a day) or from a file, give each a name, remove them; their channels join the Free-TV ones (which can be turned
  off: "None") in the guide, numbered after them, with the list's name as their group, and each list's own programme
  guide (its x-tvg-url) when it names one.
- **Jellyfin** (Online Media > jellyfin, as Vista's Online Media held the partners' programs; Settings > Jellyfin to
  sign in or out): your server's libraries, what you were watching and the latest additions; films and shows as
  posters (a 2-row gallery), music as covers, folders, seasons and episodes; details with the overview, Play, Resume
  and Play from the Beginning; songs and albums into the queue and Now Playing. Sign in with the server's address
  (a LAN address gets port 8096), the user and the password; only the address, the user id and the access token are
  kept. Tried on the public demo server: libraries, a film streaming, an album playing.
- A page for typing a line (an address, a user, a password with dots) as Media Center's text entry.
- Jellyfin hears what you watch and listen to: started, where you are every 10 s, where you stopped (or that you
  finished); Resume and continue watching follow it, also on the other Jellyfin apps; back on a film's details the
  Resume / Restart buttons are up to date. Leaving before a stream has started keeps the old position.
- Gamepads, any kind (SDL2's controller database; pads can come and go): d-pad or left stick to move (held, it
  repeats), A OK, B Back, X More Info, Y Play/Pause, Start or Guide the Start page, Back/Select Stop, LB/RB Page Up/Down
  (channel), LT/RT Rewind/Fast Forward, right stick the volume. Only while Media Center has the focus. Your own mappings
  can go in ~/.config/wayhorn/gamecontrollerdb.txt.
- Remote controls: an IR receiver the kernel drives (the Media Center remote's eHome/MCE receivers and the others with
  an rc keymap) works with all its buttons - green button, Guide, Live TV, Recorded TV, My Music/Pictures/Videos, DVD
  Menu, Radio, More Info, Record, transport, channel, digits; remotes driven by lircd work through its socket. Media
  Center's keyboard shortcuts too (Ctrl+G guide, Ctrl+T live TV, Ctrl+O recorded TV, Ctrl+M music, Ctrl+I pictures,
  Ctrl+E videos, Ctrl+A radio, Ctrl+Shift+M DVD, Ctrl+R record, Ctrl+P pause, Ctrl+Shift+S stop, Ctrl+F/B skip,
  Ctrl+Shift+F/B fast forward/rewind). Back closes menus and dialogs as Esc does.
- Live TV: type a channel's number (keyboard or remote digits); it shows top right and tunes when you stop.
- Media Center: **games** (Online Media) - the games of emulators in your Games folders (Library Setup > Games; by
  default ~/Games, ~/ROMs, ~/Emulation/roms, ~/ES-DE/ROMs, ~/RetroPie/roms...), all games / systems / recently played,
  started in the emulator for their system: standalone ones in PATH, as Flatpaks or as AppImages in ~/Apps,
  ~/Applications, ~/AppImages, ~/.local/bin, else RetroArch with a core. 25 systems from the NES to the PS4: by
  extension, by the folder for shared ones (.iso .chd .cue .zip), by what is inside an .iso (PS1/PS2 SYSTEM.CNF,
  PSP_GAME, GameCube/Wii/Xbox marks); .m3u for several discs, PS3/PS4 game folders by their PARAM.SFO. Covers from
  beside the game, PCSX2 / DuckStation / RPCS3, ES-DE or RetroArch's boxarts, a PS3 game's icon, or a drawn box.
  Links to folders are not followed (Wine's dosdevices), Markdown .md files and loose disc .bin files are not games.
- Games: covers found nowhere are downloaded from libretro-thumbnails (the system's list of boxarts from GitHub,
  kept a week, matched by name, the same region first; only the cover found is fetched; Settings > Games turns it
  off). More Info on a game: Play, Change Cover (SteamGridDB with your API key, or a picture of yours), Default Cover.
  The Start page's games link shows a fan of your covers, and a gamepad when it has not the focus.
- docs/mediacenter.md: Media Center for whoever wants to try it (what it does, the controls, what it needs).
- Games: your own launcher for a game - an executable .sh beside it (or in its folder) named as the game or naming
  its serial (BLUS31197, from the name or the PARAM.SFO) starts it instead of the emulator, e.g. one that sets
  vkBasalt / ReShade up for it; the details say "starts with <script>".
- Task Manager's "is not responding" question is Wayhorn's own task dialog (wayhorn-notresponding: the program's icon,
  the blue main instruction, Close the program / Wait for the program to respond as command links), not zenity's.
- Leaving the visualizer could freeze Media Center for good (the music went on, nothing else answered): the audio
  capture is now ended with SIGKILL and read to its end, so it can never be left waiting.
- Task Manager: End Task on a window that does not close within 5 seconds says "<program> is not responding" and
  offers Close the program (which ends its processes) or Wait for the program to respond, as Windows does.
- Visualize: a click on the toolbars (back, Start, the transport) does what it should again, instead of changing the
  visualization; the visualizer, videos and live TV are scaled to the screen by several threads (about three times
  faster at 3440x1440).
- Faster drawing on big screens (about twice as fast at 3440x1440, five times on Now Playing): pictures are scaled
  once and kept at their size instead of every frame, the background is drawn by several threads, the Start page's
  layers are only as big as what they hold.
- Color schemes for Media Center's background (Settings > General > Visual and Sound Effects): Media Center's blue,
  twelve colours (Silver, Gold, Lime, Pink, Green, Purple, Aqua, Azure, Violet, Orange, Brown, Red) or one that
  changes every month and is dimmer at night. The picture is recoloured keeping its light and shade; the animation
  stays.
- Visualize draws Wayhorn Media Player's own visualizations (Ambience, Bars, Waves, Ocean Mist, Battery, Tunnel,
  Particles, Spikes, Plenoptic) instead of FFmpeg's spectrum: only Media Center's sound is captured (its own stream, the
  whole output if that is not found); Left / Right change it and it is remembered; the song and cover at the bottom
  fade after a while. On live TV a click on the picture or a right click opens the guide; the guide's description
  keeps to two lines.
- The Start menu no longer leaves finished programs behind as zombies (it hands them to init).
- **Record** live TV (the transport bar's record button, or R): ffmpeg copies the channel's stream as it is (no
  re-encoding) into Recorded TV as "<programme> - <channel> - <date>.ts", until the programme ends by the guide (two
  minutes more), an hour without a guide, six at most; record again stops it. It goes on when you change channel or
  leave live TV; the info bar shows "Recording" with the red mark; the recording appears in recorded tv.
- Moving the mouse shows Media Center's toolbars as in Vista (back and home at the top left; minimize, window /
  full screen and close at the top right; the transport bar with the system volume at the bottom right) and the
  strip's scroll chevrons; 5.5 s without moving hides them again, as on the VM. Alt+Enter switches window and full
  screen, Esc / Backspace / the mouse's back button go back.
- **shutdown** opens Media Center's power menu: Close, Log Off, Shut Down, Restart, Sleep (Wayhorn's own end-session
  screens), the page behind pushed back and dimmed, the buttons in their colours.
- Fixed: a session started before Media Center was installed did not find its pictures (the session's merged art
  folder is made at log on); `tools/install.sh` now links new art into the running session.

### Themes
- **Telegram Desktop** in the colours of Windows Live Messenger 2009, as Vesktop's theme: `shell/telegram/make-theme.py`
  writes `build/wayhorn-messenger.tdesktop-theme` (sky-blue title and pale-sky chat background with soft bubbles, white
  panes with blue-grey lines, Explorer's selection in the chat list, your messages in pale Messenger blue, Messenger's
  status colours, the folder bar in Messenger's navy). Open the file from Telegram (or send it to Saved Messages and
  click it) and choose Apply. `wayhorn-messenger-dark.tdesktop-theme` is the same in Windows 7 Media Center's black
  (Wayhorn's dark mode), the selection and your messages in its blue; Telegram does not switch by itself.

- Internet Explorer 9 (Firefox): the Back and Forward buttons are blue again under their glass, as in IE9 (the
  circle masks of ieframe.dll filled with its blue; grey when there is nowhere to go).
- The ZapZap and Vesktop themes follow the app's own Light / Dark setting: with Dark, the same look in Windows 7
  Media Center's black, the selection in its blue (the status colours stay). One file each, as before.

### Network
- The network flyout lists **Dial-up and VPN** under the Wi-Fi networks, as Vista's "Connect to a network": NetworkManager's
  VPN and WireGuard connections, and Tailscale when it is installed, each Connected or Disconnected; a click connects or
  disconnects it (`nmcli connection up/down`, `tailscale up/down`; Tailscale needs `sudo tailscale set --operator=$USER`
  once for that).

### Dark mode (first part)
- **Dark mode**, after Windows 7 Media Center's black: Personalization > Window Color and Appearance >
  "Dark mode: Light / Dark / Automatic (as the system)". Automatic follows GNOME's color-scheme (prefer-dark) or a
  `GTK_THEME` ending in `:dark`. Dark so far: the folder view and Computer (the list, column headers, navigation pane and
  Folders tree, details pane, command bar in black glass, address and search boxes, a blue glow for the selection),
  Explorer's menus (Organize, Views, the right-click menus, the address bar's arrows) and its dialogs (Properties, delete
  confirmations, copy progress, rename and password boxes): a charcoal face, dark glass buttons, light text. And every
  Control Panel page (home and Classic View, System, Welcome Center, Power Options, Programs and Features, Date and Time,
  Device Manager, Windows Update, Folder Options, Printers, User Accounts, the applets): their pages, bars, boxes and
  banners turn into dark colours of the same tint, the blue-green task pane is dimmed. **Notepad** (black menu bar,
  dark page, light text, its menus and dialogs) and **Task Manager** (every tab; the graphs keep their green) too. The
  Command Prompt's window is black already. **Personalization** (every page and
  dialog; the colour swatches and the previews of a scheme or a theme keep their own colours, so they still show what
  you will get) and the **taskbar's menus** too. And the recreated programs: Photo Gallery, Media Player, DVD Maker
  (the menus it draws for the disc, and their preview, stay as they are), Help and Support, Mail, the Snipping Tool,
  the Volume Mixer, Taskbar and Start Menu Properties, Shut Down Wayhorn, the Sidebar's Properties and gadget options,
  and the Command Prompt's Properties and Find (the 16 console colours and the samples keep their real colours).
  The shell too: the Start menu (its white programs panel becomes Media Center's charcoal), the desktop's menus, the
  clock and calendar flyout, the volume and network flyouts and the notifications. UAC and the logon and lock screens
  stay as Vista draws them. `shell/darken.h`: the pale colours of a page drawn for white become dark
  ones of the same tint (`darken_pale_on.h` / `darken_pale_off.h` around the code that draws them).
  The classic colour schemes stay as they were.
- `ui.c`: `ui_dark()`, and `ui_dark_text()` for a program drawing a dark page: the dark text colours it asks for are
  drawn light, so pages written for white stay readable; on such a page the buttons, list boxes, tab pages and the
  dialog face are drawn dark too. The dark colours are in `shell/explorer/palette.h`.

### Install and assets
- `tools/install.sh`: build, system install (sudo only for that), the screen sharing portal, the Start menu entries and a
  shell restart, in one command. `tools/uninstall-system.sh` removes what was installed.
- `tools/install-system.sh` replaces the assets folder at once instead of copying over it (a file removed or renamed no
  longer stays behind) and removes the programs an earlier version installed that this one no longer has.
- 68 of the 294 asset files that had to be copied by hand are now rebuilt from your own Vista image (rules in
  `tools/assets-map.txt`, each checked to come out identical): `tools/match-manual-assets.py` finds them in Vista's
  binaries. `tools/setup-assets.sh` also takes IE9's installer for Internet Explorer's look.

### Notepad
- **Drag a file onto Notepad** to open it, as in Vista (from Explorer, the desktop or another file manager); with
  changes not saved it asks first, as Open does.
- Fixed: Notepad never learned the types of what was offered to it (the listener reset the offer's data), so a file
  list could not be recognised.

### Code
- Explorer (7,900 lines) and Personalization (3,800) split into parts by subject, in `shell/explorer/` (folder, navigation,
  drawing, views, Computer, Control Panel, Windows Update, file operations, Properties, archives, menus, drag and drop,
  Games Explorer, input) and `shell/personalize/` (wallpapers, drawing, window colour, themes, appearance, Shell Style,
  Sound, Mouse, Display, Ease of Access, actions). The main files include the parts in order, as Explorer already did
  with its applets: the preprocessed code is the same line for line and the programs' code and data byte for byte.
- Explorer's colours that follow the colour scheme (task pane, links, headings) are in `shell/explorer/palette.h`.

### Games
- Screen capture: the newer ext-image-copy-capture protocol, which xdg-desktop-portal-wlr 0.8 prefers for OBS and browsers (it sends frames only when the screen changes). The old wlr-screencopy stays for older tools.
- **Capturing a single window** (OBS "Screen Capture (PipeWire)", browsers, video calls), as on Hyprland: the windows are
  offered through ext-foreign-toplevel-list and captured on their own, without the frame and without what covers them.
  The whole window is followed, its subsurfaces too: a browser's video or a game's view (drawn in a subsurface) no
  longer freezes the capture on its first frame.
- **"Share your screen"**: the portal's chooser is now a Vista-style dialog listing the screens and the open windows, with
  their icons (`wayhorn-sharepick`; `tools/setup-portal.sh` installs the portal config that uses it). Double click or Share.
- **Explicit sync** (linux-drm-syncobj-v1) when the GPU and driver support it: a game's frame is taken only once its
  GPU work is done, so the desktop never waits behind it and misses a refresh.
- A game that locks the pointer gets only the relative motion: no scene hit-test and no repeated position on every
  event of a 1000+ Hz mouse; idle bookkeeping is done a few times a second instead of on every event.
- Tearing is tested with the driver once per game window instead of on every frame; the glass of the windows behind a
  fullscreen game is no longer updated every frame.
- `frame_stats=on` in `~/.config/wayhorn/compositor` (read again when it changes) writes once a second, in the log, the
  frames shown, the longest gap between frames, direct scan-out, VRR and tearing; changes of these are always logged.

### New
- **Notepad, native** (`wayhorn-notepad`, Start menu: Notepad; replaces Vista's own under Wine, which showed Linux's
  LF-only files on one line and guessed UTF-8 badly). Measured on Vista: the menu bar and menus, Lucida Console 10 pt,
  Find, Replace, Go To and the "save the changes?" box, the status bar (Ln, Col), Word Wrap. Files keep their line
  endings (LF, CRLF or CR) and encoding (UTF-8 with or without BOM, UTF-16, else ANSI); undo as Notepad's (Undo undoes
  itself), the clipboard, Time/Date (F5) and .LOG files. Format > Font, Page Setup (paper, margins, header and
  footer) and Print: the printers CUPS knows plus "Print to PDF", Print to file, page range, copies and collate; the
  text is laid out as Notepad prints it (header, footer, the page's margins) and sent to `lp`.
  Run `tools/wayhorn-desktop-entries.sh` again for the Start menu entry; to open text files with it,
  `xdg-mime default wayhorn-notepad.desktop text/plain`.
- **Command Prompt, native** (`wayhorn-cmd` on libvterm: no GTK 4 or VTE any more). As the VM draws it: 80 x 25 cells
  of the 8 x 12 Terminal raster font, the 16 console colours, the small underline cursor, the scroll bar; a selection is
  a rectangle in inverted colours with "Select" in the title, Enter copies it; right-click opens the Edit menu (Mark,
  Copy, Paste, Select All, Scroll). Colours (256 and true colour), full-screen programs (vim, htop) and their mouse
  work; the window can be resized; Alt+Enter goes full screen. **Find** (Up/Down, Match case) and **Properties**
  with Vista's four tabs (Options, Font, Layout, Colors), measured against the VM: the up-down buttons, group boxes, tabs,
  window preview and colour wells pixel for pixel, the font sample drawn with the raster font itself. The settings are
  kept in `~/.config/wayhorn/cmd`. Number of Buffers, Insert Mode and the window position stay greyed (bash has no use
  for them, and a Wayland window cannot place itself).
- Notepad's Find: the buttons, the Direction box, Match case and the radio buttons moved by 1–6 px to where Vista has them.

### Upgrading
Rebuild (Wayhorn Media Center needs libmpv, SDL2, json-glib, taglib, libexif and sqlite: `tools/wayhorn-doctor.sh`
lists what is missing), then `tools/install.sh` and log out and back in. Run `tools/setup-assets.sh` again with a Vista
Home Premium or Ultimate image for Media Center's artwork (`tools/extract-mediacenter-assets.sh` alone does only that).

## 0.3.1 (2026-12-20)

The changes made after 0.3.0 was tagged, as a point release.

### New
- Explorer's address bar runs programs as Vista's does: type `cmd` and the Command Prompt opens in the folder shown
  (any program on the PATH starts there too; a file's name opens it, a folder's name goes there). Right-click the bar
  for Copy address, Copy address as text, Edit address and Delete history. The arrow at the bar's right end lists what
  you typed before (25 entries); the arrow beside Forward lists the window's Recent Pages.
- The notification area hides inactive icons as Vista does: an app's icon shows in the bar when it appears and goes
  under the "Show hidden icons" arrow when you have not clicked it for two minutes; clicking it brings it back. Icons
  you chose to always show stay, and "Hide inactive icons" in Taskbar Properties (Notification Area) turns it off.
  (Before, every app icon went under the arrow at once.)
- **No sleep during downloads**: the machine does not go to sleep while the network moves more than 50 KB/s (in and
  out, over the last two minutes: a browser or Steam download, a torrent), nor while a program holds a logind "block"
  inhibitor for sleep (qBittorrent's "inhibit sleep while downloading"; by hand: `elogind-inhibit --what=sleep
  --why=Download sleep 3h`). The screen still locks and switches off. `sleep_net_kbps=` in `~/.config/wayhorn/power`
  changes the limit, 0 turns it off. Sleep comes about two minutes after the download ends. Power Options has it too:
  **Change advanced power settings** opens Vista's Advanced settings dialog (it only reopened Power Options before),
  with Multimedia settings > When sharing media (Allow the computer to sleep / Prevent idling to sleep), Sleep after,
  Turn off display after and Require a password on wakeup, for each plan.
- **Customize Start Menu**: the Start Menu tab's Customize... (greyed before) opens Vista's dialog. Computer, Control
  Panel, Documents, Games, Music, Personal folder and Pictures as a link, as a menu (a cascade of what they hold, with
  icons; long ones scroll) or hidden; Connect To, Default Programs, Help, Network, Printers and Run command on or off;
  context menus, opening submenus on pause, large or small icons, the number of recent programs (0-30), and the
  Internet and E-mail links with the program each one opens. Options with nothing to act on here are left out.
- **Customize Notification Icons**: Customize... in Taskbar Properties (Notification Area) opens Vista's dialog with the
  Current Items and Past Items and each icon's behaviour: Hide when inactive, Hide or Show (it did nothing before).
- Explorer's Folders tree has Control Panel under Desktop, as in Vista (it opens the Control Panel window).
- **ZapZap** (WhatsApp) in Vista's colours: `shell/zapzap/wayhorn-vista.css`, Segoe UI, Aero toolbars, Explorer's
  selection, Vista scroll bars. Copy it to `~/.var/app/com.rtosta.zapzap/data/ZapZap/customizations/global/css/`
  and turn custom CSS on in ZapZap's settings (Customizations), with ZapZap's light theme.
- **Vesktop** (Discord) in the colours of Windows Live Messenger 2009: `shell/vesktop/wayhorn-messenger.theme.css`, a
  sky-blue window, white panes with blue edges, Aero headers, Explorer's selection, Messenger's blue buttons and
  status colours, Vista scroll bars. Copy it to `~/.config/vesktop/themes/` and turn it on in Vencord's Themes page
  (Discord's Light theme looks best).

### Fixed
- Folders on the desktop open again (double-click); the Welcome Center's small icon is sharp.
- Restart and Shut Down no longer flash the login screen also when OpenRC stops seatd before SDDM.
- The desktop's right-click menu opened under the windows; it is above them now. Files on the desktop show their type's
  icon (text, picture, archive...), the right-click menu has Open With, Paste Shortcut works, New puts the item where
  you clicked with its name ready to type, and a selected long name shows in full. The icons' grid (76 x 100), their
  hover and selection boxes and the names' shadow are measured on Vista; Send To > Compressed Folder names the archive
  without the file's extension.
- Control Panel: most applet icons were real Vista icons but the wrong ones (Add Hardware, AutoPlay, Default Programs,
  Device Manager, Fonts, Tablet PC Settings and many more); every one is now the icon Vista's own Control Panel shows,
  in Classic View and on the category page, and Parental Controls and User Accounts got theirs.
- Start menu: pointing at Documents, Computer, Control Panel... on the right shows that place's picture in the user
  frame, cross-fading, as Vista does (it was missing).
- Explorer: your home folder had the Contacts icon, and the Desktop at the top of the Folders tree had the Desktop
  folder's; both are Vista's own now.
- The taskbar could crash on an app's tray menu with an item of an unexpected shape.
- Core dumps no longer pile up: the session keeps only Wayhorn's own (the 5 newest, at most 14 days old) in
  `~/.local/state/wayhorn`; a crashing game or other program used to leave its dump there for good.
- The pictures in the Start menu's user frame were cut at the top.

### Upgrading
Rebuild, run `sudo tools/install-system.sh`, then log out and back in (the compositor changed). Run
`tools/wayhorn-desktop-entries.sh` again for the Memento entry. With OpenRC and seatd, `rc_use="seatd"` in
`/etc/conf.d/display-manager` makes seatd stop after the display manager at shutdown. To open a phone's files, GVfs needs FUSE (on Gentoo
`gnome-base/gvfs` with `USE="fuse"`, and `gphoto2` for cameras).

## 0.3.0 (2026-12-16)

### New
- **Memento in Aero**: the PS2 library manager as Vista's Games Explorer (`wayhorn-explorer --memento`, Start menu:
  Memento): the games of a PS2 hard disk, SSD, SD card or USB drive with their covers, Add games (ZSO packing,
  multi-disc PS1 games, drag and drop), Delete, the game's Properties (Pictures, Compatibility, Cheats, PS1 Fixes),
  memory cards and their saves, programs, the Redump check. Needs Memento installed and `-Dmemento_src`.
- **Removable storage as Vista shows it**: USB sticks and SD cards appear in Computer even when nothing mounted them
  (opening one mounts it), empty card-reader slots, external disks under Hard Disk Drives, encrypted (LUKS) drives with
  a padlock and an Unlock Drive password box, phones and cameras under Portable Devices; Computer updates by itself when
  a drive comes or goes, and drives are called "Removable Disk (sda1)" or by their label.
- **Safely Remove Hardware** in the notification area, with Vista's icon, menu, dialog (right-click) and "Safe To Remove
  Hardware" balloon.
- **Log Off, Restart and Shut Down** as Vista shows them: the shell goes, the windows close, then "Logging off..." or
  "Shutting down..." with the busy circle on the logon background.
- **Aero Shake** (Windows 7): shake a window by its title bar to minimize the others, shake it again to bring them back.
- **Alt+Tab** as Windows 7 draws it: live thumbnails on window glass, Aero Peek on the selection (Win+Tab stays Flip 3D).
- **Classic Start menu** with Customize Classic Start Menu, and the "Shut Down Wayhorn" dialog (Alt+F4 on the desktop).
- **An OSD** for the volume, mute and brightness keys, in Vista's glass.
- **Burning to disc** closer to the VM: the waiting files with Vista's columns, sorted by Location, the "files waiting to
  be burned" balloon and notification icon, the drive's Properties (General, Hardware, Recording), the real capacity of
  a blank disc.
- **Internet Explorer 9** (Firefox dressed as IE9): IE9's Tools menu, its address drop-down, About Internet Explorer to
  the pixel, links and downloads opened outside Firefox, and IE9's Command bar with Print and the add-ons' buttons
  (right-click the tabs > Command bar).
- **Compositor**: programs can bring their window forward (xdg-activation), VMs and remote desktops get every key when
  they ask (the Windows key too), night-light tools work (gamma-control), video players get frame timing
  (presentation-time), Ctrl+Alt+F1..F12 switch to a text console; games get variable refresh (FreeSync / G-Sync) while
  fullscreen and may tear when they ask (`vrr=` and `tearing=` in `~/.config/wayhorn/compositor`).
- The Media Player taskbar toolbar is drawn with Vista's own skin; the mouse wheel turns Flip 3D; Win+R remembers the
  last 26 commands; Wayhorn's own windows tile.

### Fixed
- Window corners: 6 px at the top and 3 px at the bottom with Vista's double outline (they were 8 px all round).
- Folder Options' "Hide extensions for known file types" now hides them, in Explorer and on the desktop.
- AutoPlay's choices light up and fade as Vista's; Memento's Start menu entry was never written.
- Restart and Shut Down no longer flash the login screen (SDDM) for an instant before the machine goes off.
- Wayland programs could not minimize themselves (their own minimize button did nothing).
- Logging out crashed the compositor; Alt+F4 did nothing; the volume keys opened the volume flyout; Explorer's inline
  rename typed after the extension; Keyboard Properties dropped the keyboard layouts.
- Notification balloons were XP's yellow ones: they are Vista's now.
- `install-system.sh` refuses a build older than the sources and installs the extras (Win+R needed them).
- VTE is no longer required: without it (or with `-Dvte=disabled`) `wayhorn-cmd` opens your own terminal.

## 0.2.0 (2026-12-10)
See the `v0.2.0` tag.

## 0.1.0
See the `v0.1.0` tag.
