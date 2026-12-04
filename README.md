# Wayhorn

Wayhorn (Wayland + Longhorn, Vista's codename) is a Windows Vista (Aero) style desktop environment for Linux, built on Wayland: a wlroots 0.20 + scenefx compositor plus layer-shell clients for the shell. Built for a 1:1 nostalgia copy; textures and layout follow Vista and the VistaThemePlasma reference, with Vista's own art loaded at runtime from your own install media.

## Icon theme

The icon and cursor themes from VistaThemePlasma's separate icons repo work as they are (no KDE needed, they are plain freedesktop themes):

```sh
git clone https://gitgud.io/aeroshell/vtp/vistathemeplasma-icons
mkdir -p ~/.local/share/icons
cp -r vistathemeplasma-icons/"Windows Vista Aero" vistathemeplasma-icons/vista-aero-drop ~/.local/share/icons/
```

`Windows Vista Aero` is detected automatically; `tools/vista-session.sh` uses the `vista-aero-drop` cursors when present (or set `XCURSOR_THEME`). In general:

Install a Vista-style icon theme (any freedesktop icon theme) into `~/.local/share/icons`, `~/.icons` or `/usr/share/icons`. It is picked up automatically when its name contains `vista` or `aero`; otherwise name it explicitly with `VISTA_ICON_THEME=<name>` or a one-line file `~/.config/vista-shell/icon-theme`. The theme (and the themes it `Inherits`) outranks your GTK theme for the taskbar, Start menu, tray, title bars and desktop. The desktop's built-in icons (user folder, Computer, Network, Recycle Bin, Control Panel) use the theme's `user-home`, `computer`, `network-workgroup`, `user-trash`, `preferences-system`, and fall back to the icons extracted from `imageres.dll` for anything the theme lacks.

## Sounds

Install VistaThemePlasma's sound themes the same way as the icons (they are plain freedesktop sound themes):

```sh
git clone https://gitgud.io/aeroshell/vtp/vistathemeplasma-sounds
mkdir -p ~/.local/share/sounds
cp -r vistathemeplasma-sounds/"Windows Vista Default" ~/.local/share/sounds/
```

Any theme under `~/.local/share/sounds` or `/usr/share/sounds` with `vista` in its name is used (`Default` preferred; override with `VISTA_SOUND_THEME=<name>`). Played with `paplay`; `VISTA_NO_SOUND=1` mutes everything. Events: logon sound when the session starts, logoff sound when it ends, the ding when you let go of the volume slider, battery low (20 %) and critical (10 %).

## Build

Wayhorn requires **wlroots 0.20** and **scenefx** (`0.5+` / git, built against wlroots 0.20).

`scenefx` must come **before** `wlroots` in the link order (already so in `meson.build`):
both export `wlr_scene_*`, and the wrong order silently disables blur/shadows/rounding.

### Gentoo

```sh
emerge -av gui-libs/wlroots gui-libs/scenefx   # scenefx 9999 from ::guru (needed for wlroots 0.20)
meson setup build && ninja -C build
```

### Arch Linux

`wlroots0.20` is in `extra`, and `scenefx0.5` is in the AUR:

```sh
sudo pacman -S --needed base-devel git meson ninja wlroots0.20
yay -S scenefx0.5
meson setup build && ninja -C build
```

### Fedora

```sh
sudo dnf install gcc git meson ninja-build wlroots-devel scenefx-devel
meson setup build && ninja -C build
```

### Void Linux

```sh
sudo xbps-install -S base-devel git meson ninja wlroots0.20-devel scenefx-devel
meson setup build && ninja -C build
```

## Assets (private, never committed)

The sidebar's gadget artwork comes from your own install image: `tools/extract-sidebar-assets.sh` (needs `wimlib-imagex`, icoutils and Pillow).

The Games Explorer's art (trophy, command-bar icons, PEGI badges) likewise: `tools/extract-games-assets.sh`.

`local-assets/` is gitignored. Extract from your own Vista ISO:

```sh
tools/extract-assets.sh /path/to/vista.iso
```

then the orb, wallpapers, fonts and the quick-launch icons are copied under
`local-assets/vista/` (see the git history of this file's neighbours for the exact ids). Textures
taken from VistaThemePlasma live under `local-assets/vista/{start,clock,volume}`.

## Run

```sh
tools/dev-run.sh          # nested in your current Wayland session (Alt is the modifier)
tools/vista-session.sh    # a real session (the Windows key is the modifier)
```

## Login screen (greetd)

`tools/install-system.sh` (run as root, not run automatically) installs the binaries and the private
assets under `/usr/local`, writes `vista-session` and `vista-greeter-session`, and adds a
"Windows Vista Desktop" session entry. For the Vista logon screen install greetd
(`emerge gui-libs/greetd`), copy `tools/greetd/config.toml` to `/etc/greetd/`, and enable greetd instead of
your current display manager. The greeter lists the login-capable users, checks the password through greetd
(PAM) and starts the session. `VISTA_GREETER_PICK=1` always shows the user tiles.

## What's in it

| binary | role |
| --- | --- |
| `vista-compositor` | glass window frames (blur, shadow, rounded), title text + icon, caption buttons, move/resize/maximize/minimize, Flip 3D, layer-shell, foreign-toplevel |
| `vista-taskbar` | Start orb, quick launch, task buttons, system tray (StatusNotifier host/watcher + dbusmenu), volume/network indicators, clock, tooltips |
| `vista-startmenu` | Start menu (resident, toggled by signal): pinned/recent/all programs, search, links, power flyout |
| `vista-clock` | clock flyout: calendar + analog clock |
| `vista-volume`, `vista-network` | tray flyouts |
| `vista-desktop` | desktop icons: user folder, Computer, Network, Recycle Bin, Control Panel, then everything in `~/Desktop` (folders, files, `.desktop` launchers); click selects, double-click opens, drag to arrange (positions in `~/.config/vista-shell/desktop-layout`), right-click menus (Refresh, New Folder, New Text Document, Open Terminal Here, Personalize; Open/Delete on an icon) |
| `vista-explorer --games` | the Games Explorer, laid out from Vista's (the Start menu's Games button opens it): a big tile for every `.desktop` launcher in the Game category (Steam and other Network ones are left out), Tiles / Details views, sortable columns, search, the selected game's picture, ratings and publisher/developer/version, hover details, double-click or Enter to play, Play / Options / Tools menus. "Last played" is kept in `~/.config/vista-shell/games-played`; Options can switch the history off or show only the `vista-*` Windows games. The Vista games' details come from a table read off the real Games Explorer |
| `vista-sidebar` | docked sidebar, a copy of Vista's: no panel, Clock / Feed Headlines ("View headlines") / Slide Show from the original artwork, the + pill, a hover close button and slide-show controls; Calendar (day page), CPU Meter and Notes use Vista's artwork too, Weather is opt-in with `VISTA_WEATHER_LOCATION`; all are added from the gallery. Feed Headlines shows a real RSS/Atom feed when `VISTA_FEED_URL` (or the first line of `~/.config/vista-shell/feed`) is set, with Vista's four-per-page layout; drag a gadget to reorder (`~/.config/vista-shell/sidebar`). The slide show uses `~/Pictures` (or `VISTA_SLIDESHOW_DIR`, else Vista's sample picture) |
| `vista-gadgets` | the Gadget Gallery window (opened by the sidebar's +): select, double-click or Enter adds a gadget |
| `vista-lock` | screen locker (ext-session-lock-v1 + PAM): Vista logon screen with user tile and password field |
| `vista-greeter` | the login screen for greetd (user tiles, password, power menu), run via `vista-compositor --greeter` |
| `vista-wallpaper` | wallpaper layer, one instance per monitor |

Shortcuts (Mod = Alt nested, Windows key on a real session): tap Win = Start, Mod+Tab = Flip 3D
(release Mod to pick, Tab/Shift+Tab/arrows to cycle, Enter or click to pick, Esc to cancel; the cards update live),
Mod+D = show desktop, Mod+E = home folder, Mod+L = lock, Mod+Left/Right = snap to a half, Mod+Up = maximize, Mod+Down = restore/minimize, Mod+Return = terminal, Mod+Esc = quit.
Aero Snap: drag a window's title bar to the left/right edge (half screen), a corner (quarter) or the top edge (maximize); a glass preview shows the target, and dragging a snapped or maximized window away restores its size.
Aero Peek: hover the Show desktop icon to see through every window; rest on a window's taskbar preview to see only that window.
Windows animate: fade/grow in on open, fade out on close, and shrink to/from their taskbar button on minimize/restore
(`VISTA_NO_ANIM=1` turns it off, `VISTA_ANIM_SLOW=10` slows it for debugging).
`SIGUSR1` toggles Flip 3D, `SIGUSR2` cycles it (the taskbar's "Switch between windows" button sends SIGUSR1).

Multiple monitors: like Vista, the taskbar, sidebar and desktop icons live on the primary monitor and every monitor
gets its own wallpaper; windows open, maximize and snap on the monitor under the pointer, and the Start menu is dismissed by a
click on any monitor. Unplugging a monitor moves its windows to the primary one and the shell follows if the primary went away.
The primary is the top-left output unless `VISTA_PRIMARY_OUTPUT` or the first line of `~/.config/vista-shell/primary-output`
names one. Each output uses its native resolution at the highest refresh rate; to override that or the arrangement, add
`~/.config/vista-shell/monitors` with one line per output (both keys optional):

    DP-1 mode=3440x1440@180 pos=0,0
    DP-2 mode=1920x1080@165 pos=3440,0

The Start menu is a resident process (`vista-startmenu --daemon`, started with the session): running `vista-startmenu`
again just toggles it, so it opens instantly. `VISTA_SM_DEBUG=1` prints its paint timings. For development there is a
dev IPC on `$XDG_RUNTIME_DIR/vista-compositor.<WAYLAND_DISPLAY>.sock` (datagrams: `ptr <x> <y>`, `btn <0|1>`, `key <evdev code> <0|1>`
drive the compositor's own pointer and keyboard, so nested tests do not touch the host's input).
Nested with two monitors: `WLR_WL_OUTPUTS=2 build/vista-compositor`.

The Start menu's Recent Items flyout lists the newest files from `~/.local/share/recently-used.xbel`.

Bluetooth: the tray has a Bluetooth icon (through BlueZ on the system bus) whose menu turns the adapter on or off, connects and disconnects paired devices (a check marks the connected ones), pairs new ones ("Add a Bluetooth device...", via `bluetoothctl`) and opens blueman/blueberry if installed. Audio devices such as a soundbar then appear as PipeWire outputs.

Keyboard: Italian then US layout, switched with Alt+Shift. Change it in `~/.config/vista-shell/keyboard` (`layout=it,us`, `variant=`, `options=grp:alt_shift_toggle`; xkb names). It is read when the compositor starts. With two or more layouts the tray shows the active one ("IT"/"US", as in Vista); click it to switch. The compositor publishes the layout in `$XDG_RUNTIME_DIR/vista-layout.<display>` and accepts `layout next` on its dev socket.

More on multiple monitors: every extra monitor gets its own taskbar with the task buttons and a clock (the Start orb, quick launch and tray stay on the primary one; by default they list all windows, put `secondary=local` in `~/.config/vista-shell/taskbar` to list only the windows on that monitor); Win+Shift+Left/Right moves the focused window to the next monitor and re-fits it if it is maximized or snapped.

Desktop context menu (right-click the desktop): View (Large / Medium / Classic Icons, Auto Arrange, Align to Grid, Show Desktop Icons), Sort By (Name, Size, Type, Date modified), Refresh, Paste and Paste Shortcut (disabled), New (Folder, Text Document) and Personalize, in Vista's look. Icons are placed freely: drop one anywhere and it stays exactly there (positions in `~/.config/vista-shell/desktop-icons`); turn on Align to Grid to snap them to cells, Auto Arrange to flow them in order, and use Sort By to re-lay everything out from the top-left. Choices are kept in `~/.config/vista-shell/desktop-view`.

Quick launch: `~/.config/vista-shell/quicklaunch`, one entry per line: `@showdesktop`, `@switcher`,
or a desktop-file id (`firefox`).

## Roadmap
- [x] Compositor, Aero frames, title text/icon, caption buttons, maximize/minimize/restore, Flip 3D
- [x] Taskbar: orb, quick launch, task buttons with hover thumbnails, tooltips, clock
- [x] Tray: StatusNotifier host/watcher, dbusmenu menus, hidden-icons arrow, Vista network icon, battery, volume
- [x] Start menu, clock/volume/network flyouts, sidebar (clock, calendar, CPU/RAM, slide show)
- [x] Lock screen (Win+L, Start menu lock button)
- [x] Window animations (open, close, minimize, restore)
- [x] Login screen (greeter) for greetd, session entry, system install script
- [x] Sidebar gadgets: close/restore via the gallery, sticky Notes gadget
- [x] Gadget drag-to-reorder, opt-in weather gadget (VISTA_WEATHER_LOCATION)
- [x] Generic Vista application icon (from imageres.dll) as fallback for apps without an icon
- [x] Flip 3D rendered with real GL perspective (gl3d.c)
- [x] Snap/maximize also animate the frame's size, not just its position
- [ ] Mipmapped Flip 3D textures, card reflections
- [x] Window menu (right-click the title bar or Alt/Super+Space): Restore, Minimize, Maximize, Close
- [x] Snap / maximize / restore slide the window frame to its new place (170 ms ease-out; the client resizes on its own commit)
- [x] Aero Peek (Show desktop + per-window), Aero Snap (halves, quarters, maximize; edges + keys)
- [x] Live Flip 3D previews (cards refresh while open, max every 50 ms)
- [x] Flip 3D cards with real window frames (glass, icon, title, caption buttons), layout from the measured constants in hypr-flip3d

## Taskbar menus, Task Manager and the Vista-style extras

- Right-click a task button for the window menu (Restore, Minimize, Maximize, Close), the bar or clock for Show the Desktop / Task Manager, the Start orb for Open / Explore.
- `vista-taskmgr` (Ctrl+Shift+Esc, or Start Task Manager on the bar): Applications, Processes and Performance tabs, written in C.
- `tools/build-extras.sh` builds ExecBin (Win+R, the Run dialog), Linver (Computer > Properties) and linux-devmgmt (Computer > Manage) from `third_party-src/` into `build/`. They are separate AGPL-3 / GPL-3 programs and are not linked into the shell. Qt apps in the session get a light Fusion look (`VISTA_KEEP_QT_THEME=1` keeps your own Qt theme).

## Window-manager mode (optional)

Everything here is off by default and can be switched at runtime; the choices are saved in `~/.config/vista-shell/wm` (`tiling=0|1`, `follow=0|1`, `gap=<px>`).

| Keys (Mod = the Windows key) | |
|---|---|
| Mod+T | tiling on / off (Hyprland-style dwindle layout, floating dialogs and tool windows) |
| Mod+G | focus follows the mouse on / off |
| Mod+V | float / tile the focused window |
| Mod+arrows or H J K | move focus between windows (while tiling) |
| Mod+Shift+arrows or H J K | swap the focused window with its neighbour (while tiling) |
| Mod+Ctrl+Left / Right | send the window to the next monitor |
| Mod+left-drag / right-drag | move / resize any window (a tiled window floats when you do) |
| Mod+Q | close the focused window |
| Mod+S / Mod+Shift+S | show / hide the scratchpad / send the focused window there (or bring it back) |
| Mod+Alt+arrows, or Mod+right-drag on a tile | move the divider next to the focused tile |
| Mod+1 … 9 | switch the workspace of the monitor under the pointer (every monitor has its own) |
| Mod+Shift+1 … 9 | send the focused window to that workspace |
| drag a tiled window onto another tile | the two trade places (tiling mode) |
| Mod+F, Alt+Enter (X11) | fullscreen |

The same switches are in the taskbar's right-click menu, under **Window Manager** (Tiling Mode, Focus Follows Mouse, Workspace 1-9). A small tile with the workspace number appears in the tray once more than one workspace is in use; clicking it goes to the next one.

**Workspaces per monitor.** Each monitor shows one of the nine workspaces (monitor 1 starts on 1, monitor 2 on 2, ...). A window belongs to the monitor it is on: dragging it to another monitor makes it part of what that monitor shows, and Mod+Shift+number sends it to a workspace (to the monitor that shows it, if one does). The tray tile shows the workspace of that taskbar's monitor.

**Window rules** (`~/.config/vista-shell/wm-rules`, see `tools/wm-rules.example`): float / tile / center / scratch / fullscreen / maximize, `workspace N`, `size WxH`, `move X,Y` and `monitor NAME`, matched on the app class and/or the title by regular expressions.

## License

Wayhorn's main codebase is licensed under the **GNU General Public License v3.0 (GPL-3.0)** (see [`LICENSE`](LICENSE)).

Bundled third-party components in `third_party-src/` retain their original licenses and copyright notices in their respective directories:

- **`third_party-src/execbin`** — GNU Affero General Public License v3.0 ([`third_party-src/execbin/LICENSE`](third_party-src/execbin/LICENSE))
- **`third_party-src/libaero-qt`** — GNU Affero General Public License v3.0 ([`third_party-src/libaero-qt/LICENSE`](third_party-src/libaero-qt/LICENSE))
- **`third_party-src/linver`** — GNU Affero General Public License v3.0 ([`third_party-src/linver/LICENSE`](third_party-src/linver/LICENSE))
- **`third_party-src/SARibbon`** — MIT License, Copyright (c) 2020 czyt1988 ([`third_party-src/SARibbon/LICENSE`](third_party-src/SARibbon/LICENSE))

Extra utilities built via `tools/build-extras.sh` are separate standalone programs and are not linked into the core Wayland compositor or shell binaries.
