<h1 align="center">Wayhorn</h1>

<p align="center"><b>The Windows Vista desktop, rebuilt for Linux.</b><br>
Aero glass, the Start orb, the Sidebar, Flip 3D, Explorer and Media Center: a real Wayland desktop, written in C.</p>

<p align="center"><a href="README.md"><img src="https://img.shields.io/badge/lang-English-blue.svg" alt="English"></a> <a href="README.it.md"><img src="https://img.shields.io/badge/lang-Italiano-green.svg" alt="Italiano"></a></p>

<p align="center"><a href="docs/screenshots/02-startmenu.jpg"><img src="docs/screenshots/02-startmenu.jpg" width="860" alt="The Wayhorn desktop with the Start menu open"></a></p>

<p align="center"><b><a href="#install">Install</a> · <a href="#what-you-get">What you get</a> · <a href="#new-in-05">New in 0.5</a> · <a href="#coming-soon">Coming soon</a> · <a href="#questions">Questions</a> · <a href="#shortcuts">Shortcuts</a> · <a href="#reference">Reference</a> · <a href="CHANGELOG.md">Changelog</a></b></p>

Wayhorn (Wayland + Longhorn, Vista's codename) is **not a theme** for another desktop. It has its own compositor, on wlroots and scenefx,
and its own taskbar, Start menu, Explorer and programs.

- **Nothing of Microsoft's is in this repository:** the artwork is taken from **your own Vista disc** when you install.
- **It runs on old computers:** full Aero, Flip 3D included, on a 2010 laptop with a Core i3.
- **It runs on many distributions:** Gentoo, Arch, Fedora, Void, Alpine and NixOS; OpenRC, runit or systemd; glibc or musl.

<table>
<tr>
<td align="center"><a href="docs/screenshots/03-explorer.jpg"><img src="docs/screenshots/03-explorer.jpg" width="280" alt="Explorer"></a><br><sub>Explorer</sub></td>
<td align="center"><a href="docs/screenshots/17-media-center.jpg"><img src="docs/screenshots/17-media-center.jpg" width="280" alt="Media Center"></a><br><sub>Media Center</sub></td>
<td align="center"><a href="docs/screenshots/04-wmp.jpg"><img src="docs/screenshots/04-wmp.jpg" width="280" alt="Media Player"></a><br><sub>Media Player</sub></td>
</tr>
<tr>
<td align="center"><a href="docs/screenshots/05-photos.jpg"><img src="docs/screenshots/05-photos.jpg" width="280" alt="Photo Gallery"></a><br><sub>Photo Gallery</sub></td>
<td align="center"><a href="docs/screenshots/10-flip3d.jpg"><img src="docs/screenshots/10-flip3d.jpg" width="280" alt="Flip 3D"></a><br><sub>Flip 3D</sub></td>
<td align="center"><a href="docs/screenshots/08-alt-tab.jpg"><img src="docs/screenshots/08-alt-tab.jpg" width="280" alt="Alt+Tab"></a><br><sub>Alt+Tab</sub></td>
</tr>
<tr>
<td align="center"><a href="docs/screenshots/11-frutiger-aero.jpg"><img src="docs/screenshots/11-frutiger-aero.jpg" width="280" alt="Frutiger Aero"></a><br><sub>Frutiger Aero</sub></td>
<td align="center"><a href="docs/screenshots/13-longhorn-slate.jpg"><img src="docs/screenshots/13-longhorn-slate.jpg" width="280" alt="Longhorn Slate (4074)"></a><br><sub>Longhorn Slate (4074)</sub></td>
<td align="center"><a href="docs/screenshots/20-dark-mode.jpg"><img src="docs/screenshots/20-dark-mode.jpg" width="280" alt="Dark mode"></a><br><sub>Dark mode</sub></td>
</tr>
</table>

More pictures: [desktop](docs/screenshots/01-desktop.jpg), [Personalization](docs/screenshots/06-personalize.jpg), [Aero Peek](docs/screenshots/09-alt-tab-peek.jpg), [Firefox dressed as Internet Explorer 9](docs/screenshots/07-internet-explorer.jpg).

## What you get

- **The desktop.** Blurred glass frames, taskbar with live previews, notification area, Start menu (also the classic one), Sidebar with
  gadgets, Vista's logon and lock screens, several monitors.
- **Moving between windows.** Flip 3D, Alt+Tab with live thumbnails, Aero Snap, Shake and Peek. Tiling and workspaces if you want them.
- **Explorer.** Archives open as folders, USB sticks and phones, disc burning, printers, and the Control Panel with its pages.
- **Programs.** Media Player 11, Photo Gallery, DVD Maker, Mail, Notepad, Command Prompt, Task Manager, Snipping Tool, Games.
- **Media Center.** Pictures, music, films, TV from free IPTV lists with guide and recording, Jellyfin, emulator games; keyboard,
  gamepad or remote ([how it works](docs/mediacenter.md)).
- **Personalization.** Glass colours, live wallpapers, sounds, screen savers, a dark mode, and whole looks for the shell.
- **On Linux's terms.** Screen sharing for OBS and browsers, VPN and Bluetooth menus, OpenRC, runit or systemd, glibc or musl.

## Install

You need **your own Windows Vista disc image**, an ISO or its `sources/install.wim`. Home Premium or Ultimate, if you want Media Center.

```sh
git clone https://github.com/MeraMadness/Wayhorn.git
cd Wayhorn
./setup.sh
```

For the work in progress, `git clone -b git https://github.com/MeraMadness/Wayhorn.git` instead. To update either one: `git pull`, then
`tools/install.sh`, then log out and in.

`setup.sh` is a guided installation, in English or Italian: it asks where your Vista disc image is, which logon screen, keyboard and level of effects you want, shows the plan, and does it (packages included). `./setup.sh --plan` only shows the plan.

Then log out and choose **Wayhorn Desktop** at the login screen.

- **NixOS** has a package and a module instead: see [docs/nixos.md](docs/nixos.md).
- **Step by step, without the guide:** `tools/wayhorn-doctor.sh --install` (what your distribution lacks), `tools/setup-assets.sh /path/to/vista.iso` (the artwork, from your disc), `tools/install.sh` (builds and installs).
- **The disc can be in any language**; it holds several editions, and `tools/setup-assets.sh vista.iso 3` takes the third.
- **To try it in a window first:** `tools/dev-run.sh`, in place of the last command, after building (see below).
- **No wlroots 0.20 or scenefx 0.5 in your distribution?** `tools/build-deps-from-source.sh` builds them.
- **To remove it:** `sudo tools/uninstall-system.sh`. Your settings stay.

All of the 3,200 pictures come from your disc, except the vector skins of the Start menu, taskbar, clock and volume: the script downloads those from the free [vistathemeplasma](https://github.com/aeroshell-desktop/vistathemeplasma) project, so it needs the network once.

<details>
<summary><b>Building by hand: Gentoo, Arch, Fedora, Void, Alpine</b></summary>

Wayhorn requires **wlroots 0.20** and **scenefx** (`0.5+` / git, built against wlroots 0.20).

Note for every distro: `scenefx` must come **before** `wlroots` in the link order (already so in `meson.build`): both export `wlr_scene_*`, and the wrong order silently disables blur/shadows/rounding.

#### Gentoo

```sh
emerge -av gui-libs/wlroots gui-libs/scenefx   # scenefx 9999 from ::guru (needed for wlroots 0.20)
meson setup build && ninja -C build
```

#### Arch Linux

`wlroots0.20` is in `extra`, and `scenefx0.5` is in the AUR:

```sh
sudo pacman -S --needed base-devel git meson ninja wlroots0.20
yay -S scenefx0.5
meson setup build && ninja -C build
```

#### Fedora

```sh
sudo dnf install gcc git meson ninja-build wlroots-devel scenefx-devel
meson setup build && ninja -C build
```

#### Void Linux

```sh
sudo xbps-install -S base-devel git meson ninja wlroots0.20-devel scenefx-devel
meson setup build && ninja -C build
```

#### Alpine Linux (and other musl systems)

Alpine 3.25 has everything as packages; `tools/wayhorn-doctor.sh --install` adds the rest. Void musl and Gentoo musl
build as their glibc versions do (see [Other distributions](docs/distros.md)).

```sh
doas apk add build-base meson samurai pkgconf wlroots0.20-dev scenefx-dev
meson setup build && ninja -C build
```

</details>

<details>
<summary><b>Optional: Command Prompt, screen sharing, dark mode, extra packages</b></summary>

#### Optional: the Command Prompt look-alike

`wayhorn-cmd` (the Command Prompt) is native when libvterm is there (`vterm.pc`: on Gentoo `dev-libs/libvterm`, which
Neovim already pulls in): Wayhorn's own drawing, no GTK or VTE. Without libvterm it is the older GTK 4 + VTE one
(`vte-2.91-gtk4`), and without either (or with `meson setup build -Dvte=disabled` and no libvterm) `wayhorn-cmd` opens
your own terminal instead, in the same folder and with the same command: `$WAYHORN_TERMINAL` if set, else `xdg-terminal-exec`, `$TERMINAL`, kitty, foot, alacritty, wezterm, konsole,
gnome-terminal, ptyxis, kgx, xfce4-terminal or xterm.

#### Screen sharing (OBS, browsers, video calls)

Screen sharing goes through `xdg-desktop-portal-wlr` (0.8 or newer). Run `tools/setup-portal.sh` once (no root): it
installs the portal settings, so that sharing opens Wayhorn's "Share your screen" dialog, which lists the screens and
the open windows. A single window is captured on its own, without its frame or what covers it.

#### Dark mode

Personalization > Window Color and Appearance > "Dark mode": Light, Dark, or Automatic (as the system says: GNOME's
`color-scheme` set to prefer-dark, or a `GTK_THEME` ending in `:dark`). It is saved as `dark=0|1|2` in
`~/.config/wayhorn/appearance`, and the programs follow it at once. The classic colour schemes stay light.

#### Runtime extras

Optional, each only for the feature named: `7zip` / `p7zip` (archives and disc images in Explorer, shell style import), `zenity` (only for the few kinds of box `wayhorn-dialog` does not draw), `bsdtar` or `zip` (exporting shell styles), `wine` (the Vista games and apps), `xdg-utils`.

</details>

<details>
<summary><b>Icons and sounds</b></summary>

The icon and cursor themes from VistaThemePlasma's separate icons repo work as they are (no KDE needed, they are plain freedesktop themes):

```sh
git clone https://gitgud.io/aeroshell/vtp/vistathemeplasma-icons
mkdir -p ~/.local/share/icons
cp -r vistathemeplasma-icons/"Windows Vista Aero" vistathemeplasma-icons/vista-aero-drop ~/.local/share/icons/
```

`Windows Vista Aero` is detected automatically; `tools/wayhorn-session.sh` uses the `vista-aero-drop` cursors when present (or set `XCURSOR_THEME`). In general:

Install a Vista-style icon theme (any freedesktop icon theme) into `~/.local/share/icons`, `~/.icons` or `/usr/share/icons`. It is picked up automatically when its name contains `vista` or `aero`; otherwise name it explicitly with `WAYHORN_ICON_THEME=<name>` or a one-line file `~/.config/wayhorn/icon-theme`. The theme (and the themes it `Inherits`) outranks your GTK theme for the taskbar, Start menu, tray, title bars and desktop. The desktop's built-in icons (user folder, Computer, Network, Recycle Bin, Control Panel) use the theme's `user-home`, `computer`, `network-workgroup`, `user-trash`, `preferences-system`, and fall back to the icons extracted from `imageres.dll` for anything the theme lacks.

Install VistaThemePlasma's sound themes the same way as the icons (they are plain freedesktop sound themes):

```sh
git clone https://gitgud.io/aeroshell/vtp/vistathemeplasma-sounds
mkdir -p ~/.local/share/sounds
cp -r vistathemeplasma-sounds/"Windows Vista Default" ~/.local/share/sounds/
```

Any theme under `~/.local/share/sounds` or `/usr/share/sounds` with `vista` in its name is used (`Default` preferred; override with `WAYHORN_SOUND_THEME=<name>`). Played with `paplay`; `WAYHORN_NO_SOUND=1` mutes everything. Events: logon sound when the session starts, logoff sound when it ends, the ding when you let go of the volume slider, battery low (20 %) and critical (10 %).

</details>

<details>
<summary><b>Where the artwork comes from</b></summary>

The sidebar's gadget artwork comes from your own install image: `tools/extract-sidebar-assets.sh` (needs `wimlib-imagex`, icoutils and Pillow).

The flying-papers animation of the Copy box: `tools/extract-copy-anim.sh` (needs `wimlib-imagex`, icoutils, `ffmpeg` and Pillow).

The Games Explorer's art (trophy, command-bar icons, PEGI badges) likewise: `tools/extract-games-assets.sh`.

`local-assets/` is gitignored: Microsoft's artwork can't be published, so each user builds it from their own Windows Vista
image, in one command:

    tools/setup-assets.sh /path/to/vista.iso [image-index] [IE9-WindowsVista-x86-enu.exe]

It pulls every file it can out of the image (themes, cursors, fonts, wallpapers, sounds, and the icons and bitmaps listed in
`tools/assets-map.txt`, one rule per file), and with IE9's installer for Vista also Internet Explorer's look. `tools/setup-assets.sh
--check` lists what is still missing. A few files are not plain resources of Vista:
`tools/compose-assets.py` puts them together from the pieces (see `docs/assets.md`).

</details>

<details>
<summary><b>Running it, and the Vista logon screen (greetd)</b></summary>

    tools/dev-run.sh          # nested in your current Wayland session (Alt is the modifier)
    tools/wayhorn-session.sh    # a real session (the Windows key is the modifier)

`tools/install.sh` (as yourself) does it all: it builds, installs system-wide (asking for sudo), sets up the screen sharing
portal and the Start menu entries, and restarts the shell if Wayhorn is running. `sudo tools/uninstall-system.sh` removes it
again (your settings stay).

`tools/install-system.sh` (run as root, not run automatically) installs the binaries and the private
assets under `/usr/local`, writes `wayhorn-session` and `wayhorn-greeter-session`, and adds a
"Wayhorn Desktop" session entry. For the Vista logon screen install the package `greetd`, then run `sudo tools/setup-greetd.sh`:
it writes greetd's configuration (keeping a copy of yours), and enables it instead of your current display manager on
systemd, OpenRC or runit; `--undo` puts everything back. If the graphics cannot start, a text login appears instead. The
greeter lists the login-capable users, checks the password through greetd
(PAM) and starts the session. `WAYHORN_GREETER_PICK=1` always shows the user tiles.

With other desktops installed, "Desktop: ..." at the bottom left chooses which one to start; it remembers each user's last choice. X11 desktops
(dwm, i3...) need `startx` (package xinit), and leave their messages in `~/.xsession-errors`.

</details>

## Which version

| Branch | For whom | What it is |
|---|---|---|
| `0.4` (what `git clone` gives you) | everyone | the latest stable release |
| `git` | who wants to try things early | the work in progress: new features first, and bugs with them |

If something breaks in the `git` branch, an [issue](https://github.com/MeraMadness/Wayhorn/issues) with your distribution, your graphics card and
`~/.local/state/wayhorn/compositor.log` helps a lot. Read the log before you post it: it can contain your user name and folders.

## New in 0.5

Versions 0.5 and 0.5.1 come out together; until they are among the [releases](https://github.com/MeraMadness/Wayhorn/releases) they are
still being tried. The whole list is in the [changelog](CHANGELOG.md).

<details>
<summary><b>Themes: Frutiger Aero, Longhorn builds, themes from the web</b></summary>

- **Frutiger Aero**, drawn for Wayhorn: four landscapes, a screen saver, aqua glass. It needs no disc.
- **Every theme on one page**, one click to change. **Install Themes** is a wizard that adds more from your own files, without a terminal.
- **Longhorn and Vista betas** from your own disc images: builds 4029 (Plex), 4053, 4066 (Server) and 4074 (Slate, Jade, Aero), 5048, 5112 (Beta 1) and 5259,
  each with its taskbar, Start menu, icons and logon screen.
- **Whole Windows Vista themes** as people shared them (`.zip`, `.rar`, `.7z`): buttons, controls, Explorer, Sidebar, glass colour and wallpaper,
  as far as the package has them. Not for XP or 7 themes.
- **Icons of your choice**: those of any imported build with any theme (Personalization > Change desktop icons > Icon set).
- **Matching looks** for YouTube Music, GIMP, qBittorrent and the Heroic Games Launcher (light and dark).

<table>
<tr>
<td align="center"><a href="docs/screenshots/11-frutiger-aero.jpg"><img src="docs/screenshots/11-frutiger-aero.jpg" width="420" alt="Frutiger Aero"></a><br><sub>Frutiger Aero</sub></td>
<td align="center"><a href="docs/screenshots/24-purple-dream.jpg"><img src="docs/screenshots/24-purple-dream.jpg" width="420" alt="A downloaded theme: Purple Dream, by sagorpirbd"></a><br><sub>A downloaded theme: Purple Dream, by sagorpirbd</sub></td>
</tr>
<tr>
<td align="center"><a href="docs/screenshots/25-vista-5259.jpg"><img src="docs/screenshots/25-vista-5259.jpg" width="420" alt="Windows Vista, build 5259"></a><br><sub>Windows Vista, build 5259</sub></td>
<td align="center"><a href="docs/screenshots/12-longhorn-plex.jpg"><img src="docs/screenshots/12-longhorn-plex.jpg" width="420" alt="Longhorn Plex (4029)"></a><br><sub>Longhorn Plex (4029)</sub></td>
</tr>
<tr>
<td align="center"><a href="docs/screenshots/13-longhorn-slate.jpg"><img src="docs/screenshots/13-longhorn-slate.jpg" width="420" alt="Longhorn Slate (4074)"></a><br><sub>Longhorn Slate (4074)</sub></td>
<td align="center"><a href="docs/screenshots/15-longhorn-beta1.jpg"><img src="docs/screenshots/15-longhorn-beta1.jpg" width="420" alt="Longhorn Aero, Beta 1 (5112)"></a><br><sub>Longhorn Aero, Beta 1 (5112)</sub></td>
</tr>
<tr>
<td align="center"><a href="docs/screenshots/28-longhorn-aero.jpg"><img src="docs/screenshots/28-longhorn-aero.jpg" width="420" alt="Longhorn Aero in glass (4074)"></a><br><sub>Longhorn Aero in glass (4074)</sub></td>
<td align="center"><a href="docs/screenshots/29-longhorn-lock.jpg"><img src="docs/screenshots/29-longhorn-lock.jpg" width="420" alt="Longhorn Plex's lock screen"></a><br><sub>Longhorn Plex's lock screen</sub></td>
</tr>
<tr>
<td align="center"><a href="docs/screenshots/32-protoplex-alpha.jpg"><img src="docs/screenshots/32-protoplex-alpha.jpg" width="420" alt="alphaPlex, one of the Protoplex themes from longhorn.ms"></a><br><sub>alphaPlex, one of the Protoplex themes from longhorn.ms</sub></td>
<td align="center"><a href="docs/screenshots/33-protoplex-green.jpg"><img src="docs/screenshots/33-protoplex-green.jpg" width="420" alt="greenPlex, one of the Protoplex themes from longhorn.ms"></a><br><sub>greenPlex, one of the Protoplex themes from longhorn.ms</sub></td>
</tr>
<tr>
<td align="center"><a href="docs/screenshots/22-install-themes.jpg"><img src="docs/screenshots/22-install-themes.jpg" width="420" alt="Install Themes"></a><br><sub>Install Themes</sub></td>
<td align="center"><a href="docs/screenshots/27-qbittorrent.jpg"><img src="docs/screenshots/27-qbittorrent.jpg" width="420" alt="qBittorrent in black glass"></a><br><sub>qBittorrent in black glass</sub></td>
</tr>
<tr>
<td align="center"><a href="docs/screenshots/36-heroic-light.jpg"><img src="docs/screenshots/36-heroic-light.jpg" width="420" alt="Heroic Games Launcher, light"></a><br><sub>Heroic Games Launcher, light</sub></td>
<td align="center"><a href="docs/screenshots/37-heroic-dark.jpg"><img src="docs/screenshots/37-heroic-dark.jpg" width="420" alt="Heroic Games Launcher, dark"></a><br><sub>Heroic Games Launcher, dark</sub></td>
</tr>
</table>

</details>

<details>
<summary><b>Programs: Disk Management, Photo Booth, Calendar and more</b></summary>

- **Disk Management**: Vista's window with GParted's tools. Changes wait in a queue, and nothing is written until you press Apply.
- **Wayhorn Photo Booth**: the camera with a countdown, four pictures on a sheet and seventeen effects, after Mac OS X's.
- **Wayhorn Calendar**: appointments, tasks, reminders, `.ics` files and subscriptions.
- **Disk Cleanup, Services, Event Viewer, Mobility Center** and the **Windows Experience Index**, written again to work on Linux.

<table>
<tr>
<td align="center"><a href="docs/screenshots/23-disk-management.jpg"><img src="docs/screenshots/23-disk-management.jpg" width="420" alt="Disk Management"></a><br><sub>Disk Management</sub></td>
<td align="center"><a href="docs/screenshots/16-calendar.jpg"><img src="docs/screenshots/16-calendar.jpg" width="420" alt="Wayhorn Calendar"></a><br><sub>Wayhorn Calendar</sub></td>
</tr>
<tr>
<td align="center"><a href="docs/screenshots/35-photo-booth.jpg"><img src="docs/screenshots/35-photo-booth.jpg" width="420" alt="Wayhorn Photo Booth"></a><br><sub>Wayhorn Photo Booth</sub></td>
<td align="center"><a href="docs/screenshots/18-games.jpg"><img src="docs/screenshots/18-games.jpg" width="420" alt="Games"></a><br><sub>Games</sub></td>
</tr>
</table>

</details>

<details>
<summary><b>Every day: wallpapers, gestures, jump lists, logon screen</b></summary>

- **A background for each monitor**, pictures or videos, and wallpapers in rotation: just pick a folder of yours.
- **Lighter live wallpapers**: the video stays on the graphics card (needs GStreamer's `va` plugin).
- **Touchpad gestures**: three fingers move a window, four change workspace. They are in **Wayhorn Settings**.
- **Jump lists**, progress on the taskbar buttons, and Win+1 … 9 for the taskbar's programs.
- **Vista's own copy box**, with its films, the time left and more information.
- **Vista's logon screen** for greetd, measured on the real one, with each user's picture. With a Longhorn theme the logon and lock screens are that build's.
- **Open this folder as root**, in Explorer's right-click menu: it asks for your password, and the window that opens is marked with a shield.
- **Run and About Windows** written again in C: Qt is no longer needed.
- **All eight faces of the Clock gadget**, with a name and a time zone.
- **Old graphics cards** without OpenGL ES 3 get a lighter look by themselves; the first Core i3/i5 (2010) runs full Aero, Flip 3D included.
- **Commands in the Start menu's search**, and message, file and About boxes in Vista's look instead of GTK's.

<table>
<tr>
<td align="center"><a href="docs/screenshots/26-two-monitors.jpg"><img src="docs/screenshots/26-two-monitors.jpg" width="420" alt="A background for each monitor"></a><br><sub>A background for each monitor</sub></td>
<td align="center"><a href="docs/screenshots/19-settings.jpg"><img src="docs/screenshots/19-settings.jpg" width="420" alt="Wayhorn Settings"></a><br><sub>Wayhorn Settings</sub></td>
</tr>
<tr>
<td align="center"><a href="docs/screenshots/30-logon-desktops.jpg"><img src="docs/screenshots/30-logon-desktops.jpg" width="420" alt="Choosing the desktop at the logon screen"></a><br><sub>Choosing the desktop at the logon screen</sub></td>
<td align="center"><a href="docs/screenshots/31-open-as-root.jpg"><img src="docs/screenshots/31-open-as-root.jpg" width="420" alt="Open this folder as root"></a><br><sub>Open this folder as root</sub></td>
</tr>
<tr>
<td align="center"><a href="docs/screenshots/38-core-i3-aero.jpg"><img src="docs/screenshots/38-core-i3-aero.jpg" width="420" alt="Full Aero on a 2010 laptop (Core i3-330M, Void Linux)"></a><br><sub>Full Aero on a 2010 laptop (Core i3-330M, Void Linux)</sub></td>
<td align="center"><a href="docs/screenshots/39-core-i3-flip3d.jpg"><img src="docs/screenshots/39-core-i3-flip3d.jpg" width="420" alt="Flip 3D on the same laptop"></a><br><sub>Flip 3D on the same laptop</sub></td>
</tr>
</table>

More pictures: [Longhorn Jade](docs/screenshots/14-longhorn-jade.jpg), [Longhorn Server (4066)](docs/screenshots/34-longhorn-server.jpg), [wallpapers in rotation](docs/screenshots/21-slide-show.jpg).

</details>

<details>
<summary><b>Before and after, in pictures</b></summary>

The older pictures come from that version's own code, built again with today's artwork.

**Copying files**

<table>
<tr>
<td align="center"><a href="docs/screenshots/compare/copy-0.1.png"><img src="docs/screenshots/compare/copy-0.1.png" width="280" alt="0.1"></a><br><sub>0.1</sub></td>
<td align="center"><a href="docs/screenshots/compare/copy-0.4.png"><img src="docs/screenshots/compare/copy-0.4.png" width="280" alt="0.4"></a><br><sub>0.4</sub></td>
<td align="center"><a href="docs/screenshots/compare/copy-0.5.1.png"><img src="docs/screenshots/compare/copy-0.5.1.png" width="280" alt="0.5.1"></a><br><sub>0.5.1</sub></td>
</tr>
</table>

**The themes**

<table>
<tr>
<td align="center"><a href="docs/screenshots/compare/theme-0.4.png"><img src="docs/screenshots/compare/theme-0.4.png" width="420" alt="0.4"></a><br><sub>0.4</sub></td>
<td align="center"><a href="docs/screenshots/compare/theme-0.5.1.png"><img src="docs/screenshots/compare/theme-0.5.1.png" width="420" alt="0.5.1"></a><br><sub>0.5.1</sub></td>
</tr>
</table>

**A right click on the taskbar**

<table>
<tr>
<td align="center"><a href="docs/screenshots/compare/jumplist-0.4.png"><img src="docs/screenshots/compare/jumplist-0.4.png" width="420" alt="0.4"></a><br><sub>0.4</sub></td>
<td align="center"><a href="docs/screenshots/compare/jumplist-0.5.1.png"><img src="docs/screenshots/compare/jumplist-0.5.1.png" width="420" alt="0.5.1"></a><br><sub>0.5.1</sub></td>
</tr>
</table>

**Dark mode**

<table>
<tr>
<td align="center"><a href="docs/screenshots/compare/dark-0.3.png"><img src="docs/screenshots/compare/dark-0.3.png" width="420" alt="0.3"></a><br><sub>0.3</sub></td>
<td align="center"><a href="docs/screenshots/compare/dark-0.4.png"><img src="docs/screenshots/compare/dark-0.4.png" width="420" alt="0.4"></a><br><sub>0.4</sub></td>
</tr>
</table>

</details>

## Coming soon

Dates are not fixed: each version comes out when it has been used for a while without surprises.

- **0.6**, in private testing now: Paint and Calculator without Wine, Mail with any IMAP provider, a richer Task Manager, dark themes in the
  Rosé Pine, Catppuccin, Nord and Gruvbox palettes, tiling in the manner of Hyprland, folder colours, updates with a click, and Italian.
  The versions out today are in English, whatever the language of your disc.
- **1.0**: an installer in the style of Vista's first-run setup.

<p align="center"><a href="docs/screenshots/60-peek-0.6.jpg"><img src="docs/screenshots/60-peek-0.6.jpg" width="760" alt="A peek at 0.6 😉"></a><br><sub>A peek at 0.6 😉</sub></p>

## Questions

**Is it a theme for KDE or GNOME?** No, it is a desktop of its own: you choose it at the login screen, next to those you have, and they stay as they are.

**Do I need a Vista disc?** Yes, an ISO of your own, once, for the artwork. Wayhorn does not include one and cannot give you one.

**Does it run Windows programs?** Not by itself: for those there is Wine, as on any Linux desktop. Wayhorn uses it only for optional things, such as Vista's games.

**Will it run on my old computer?** Probably. Where the graphics card is too old for blur, Wayhorn chooses a lighter look by itself.

**Can I help?** Yes. Say what goes wrong in an [issue](https://github.com/MeraMadness/Wayhorn/issues), or send a change: the code is under the GPL 3.

## Shortcuts

| Keys | |
|---|---|
| Win | Start menu; then type to search, or use the arrows, Tab and Enter |
| Win, →, →, → | its power menu: U shuts down, R restarts, S sleeps, L logs off, O locks |
| Menu key or Shift+F10 | in the Start menu: the right-click menu |
| Ctrl+wheel, Ctrl++ / Ctrl+-, Ctrl+0 | in the Command Prompt: larger, smaller, normal text |
| Win+Ctrl+T | keep the window always on top (also in its title bar menu) |
| Win+Tab | Flip 3D |
| Alt+Tab | the open windows, with live thumbnails |
| Win+D | show the desktop |
| Win+E | your home folder |
| Win+R | Run |
| Win+1 … 9 | the programs of the taskbar |
| Win+Enter | terminal |
| Win+Shift+S | Snipping Tool |
| Win+L | lock |
| Win+arrows | snap, maximize, restore |
| Win+Shift+Left / Right | send the window to the next monitor |
| Ctrl+Shift+Esc | Task Manager |
| three fingers / four fingers | move a window / change workspace, Flip 3D, desktop (touchpad) |

In a window (`tools/dev-run.sh`) Alt takes the place of the Windows key.

## Reference

The details, for when you need them. Click to open.

<details>
<summary><b>Every program and what it does</b></summary>

| binary | role |
| --- | --- |
| `wayhorn-compositor` | glass window frames (blur, shadow, rounded), title text + icon, caption buttons, move/resize/maximize/minimize, Flip 3D, layer-shell, foreign-toplevel |
| `wayhorn-taskbar` | Start orb, quick launch, task buttons, system tray (StatusNotifier host/watcher + dbusmenu), volume/network indicators, clock, tooltips |
| `wayhorn-startmenu` | Start menu (resident, toggled by signal): pinned/recent/all programs, search, links, power flyout |
| `wayhorn-clock` | clock flyout: calendar + analog clock |
| `wayhorn-volume`, `wayhorn-network` | tray flyouts |
| `wayhorn-desktop` | desktop icons: user folder, Computer, Network, Recycle Bin, Control Panel, then everything in `~/Desktop` (folders, files, `.desktop` launchers); click selects, double-click opens, drag to arrange (positions in `~/.config/wayhorn/desktop-icons`), right-click menus (Refresh, New Folder, New Text Document, Open Terminal Here, Personalize; Open/Delete on an icon) |
| `wayhorn-explorer --games` | the Games Explorer, laid out from Vista's (the Start menu's Games button opens it): a big tile for every `.desktop` launcher in the Game category (Steam and other Network ones are left out), Tiles / Details views, sortable columns, search, the selected game's picture, ratings and publisher/developer/version, hover details, double-click or Enter to play, Play / Options / Tools menus. "Last played" is kept in `~/.config/wayhorn/games-played`; Options can switch the history off or show only the `wayhorn-*` Windows games. The Vista games' details come from a table read off the real Games Explorer |
| `wayhorn-explorer` (archives and disc images) | zip, 7z, rar, tar.*, cab, iso, img/ima, dmg, wim, vhd... open like folders (double-click; read-only, nothing is mounted): browse, open a file (extracted to `~/.cache/wayhorn/arc`), Copy / drag out, **Extract all files** (command bar, right-click) with Vista's destination box, progress and password prompts. Needs 7-Zip (`7zz`, `7z` or `7za`; Gentoo `app-arch/p7zip`) |
| `wayhorn-sidebar` | docked sidebar, a copy of Vista's: no panel, Clock / Feed Headlines ("View headlines") / Slide Show from the original artwork, the + pill, a hover close button and slide-show controls; Calendar (day page), CPU Meter and Notes use Vista's artwork too, Weather (from wttr.in) asks the network only after you give it a city in its options; all are added from the gallery. Feed Headlines shows a real RSS/Atom feed when `WAYHORN_FEED_URL` (or the first line of `~/.config/wayhorn/feed`) is set, with Vista's four-per-page layout; drag a gadget to reorder (`~/.config/wayhorn/sidebar`). The slide show uses `~/Pictures` (or `WAYHORN_SLIDESHOW_DIR`, else Vista's sample picture) |
| `wayhorn-gadgets` | the Gadget Gallery window (opened by the sidebar's +): select, double-click or Enter adds a gadget |
| `wayhorn-wmp` | Windows Media Player 11: your library, playlists, visualizations, YouTube Music |
| `wayhorn-photos`, `wayhorn-dvdmaker`, `wayhorn-mail` | Photo Gallery, DVD Maker, Mail |
| `wayhorn-notepad`, `wayhorn-cmd`, `wayhorn-snip` | Notepad, the Command Prompt, the Snipping Tool |
| `wayhorn-personalize` | Personalization and its pages: themes, backgrounds, colours, screen savers, sounds, pointers, displays |
| `wayhorn-taskmgr`, `wayhorn-run`, `wayhorn-help` | Task Manager, Run, Help and Support |
| `wayhorn-lock` | screen locker (ext-session-lock-v1 + PAM): Vista logon screen with user tile and password field |
| `wayhorn-greeter` | the login screen for greetd (user tiles, password, power menu), run via `wayhorn-compositor --greeter` |
| `wayhorn-wallpaper` | the desktop background on every monitor: pictures, videos, slide shows, one for each monitor if you like |
| `wayhorn-cleanmgr` | Disk Cleanup, as Vista's: browsers' and package managers' caches, the Recycle Bin, old temporary files, thumbnails, error reports; with "Files from all users" (through the UAC) the system's package caches, memory dumps and old logs |
| `wayhorn-services` | Services, as Vista's services.msc: OpenRC's or systemd's services, started, stopped and set to Automatic, Manual or Disabled (through the UAC), with their descriptions and dependencies |
| `wayhorn-diskmgmt` | Disk Management, as Vista's diskmgmt.msc, with GParted's queue and tools: create, format, resize, move, check and delete volumes; nothing is written until Apply (through the UAC) |
| `wayhorn-photobooth` | Wayhorn Photo Booth: a mirror from the camera (V4L2), countdown and flash, one or four pictures, effects, a strip of the pictures taken |
| `wayhorn-calendar` | Wayhorn Calendar, after Windows Calendar: day, week and month views, recurring appointments, tasks, reminders, `.ics` files, subscriptions |
| `wayhorn-themes` | Install Themes: a wizard for themes from Longhorn disc images, downloaded Vista themes and `.msstyles` files, and for the Wayhorn look of other programs |
| `wayhorn-winsat` | rates the computer from 1.0 to 5.9 for Performance Information and Tools (an estimate: Microsoft never published its tables) |
| `wayhorn-eventvwr` | Event Viewer, as Vista's eventvwr.msc: journald's or the syslog files' events (Application, Security, Setup from the package manager, System, the kernel and the other logs in /var/log), the Overview and Summary, filters, Find, Event Properties, Save Events As |
| `wayhorn-mblctr` | Windows Mobility Center, as Vista's: brightness, volume, battery and power plan, wireless, external displays and presentations, a tile each |
| `wayhorn-mediacenter` | Wayhorn Media Center, Vista's Media Center: pictures, videos, music with visualizations, live TV from free IPTV lists with a guide and recording, Jellyfin, emulator games; keyboard, gamepads and Media Center remotes ([docs/mediacenter.md](docs/mediacenter.md)) |

</details>

<details>
<summary><b>Monitors, keyboard, desktop, Bluetooth and settings files</b></summary>

Shortcuts (Mod = Alt nested, Windows key on a real session): tap Win = Start, Mod+Tab = Flip 3D
(release Mod to pick, Tab/Shift+Tab/arrows to cycle, Enter or click to pick, Esc to cancel; the cards update live),
Mod+D = show desktop, Mod+E = home folder, Mod+L = lock, Mod+Left/Right = snap to a half, Mod+Up = maximize, Mod+Down = restore/minimize, Mod+1 … 9 = the taskbar's programs, Mod+Return = terminal, Mod+Esc = quit.
Aero Snap: drag a window's title bar to the left/right edge (half screen), a corner (quarter) or the top edge (maximize); a glass preview shows the target, and dragging a snapped or maximized window away restores its size.
Aero Shake: shake a window by its title bar to minimize every other window shown; shake it again to bring them back.
Aero Peek: hover the Show desktop icon to see through every window; rest on a window's taskbar preview to see only that window.
Windows animate: fade/grow in on open, fade out on close, and shrink to/from their taskbar button on minimize/restore
(`WAYHORN_NO_ANIM=1` turns it off, `WAYHORN_ANIM_SLOW=10` slows it for debugging).
`SIGUSR1` toggles Flip 3D, `SIGUSR2` cycles it (the taskbar's "Switch between windows" button sends SIGUSR1).

Multiple monitors: like Vista, the taskbar, sidebar and desktop icons live on the primary monitor and every monitor
gets its own wallpaper; windows open, maximize and snap on the monitor under the pointer, and the Start menu is dismissed by a
click on any monitor. Unplugging a monitor moves its windows to the primary one and the shell follows if the primary went away.
The primary is the top-left output unless `WAYHORN_PRIMARY_OUTPUT` or the first line of `~/.config/wayhorn/primary-output`
names one. Each output uses its native resolution at the highest refresh rate; to override that or the arrangement, use
Display Settings (Personalization > Display Settings: resolution, arrangement, main monitor, refresh rate under Advanced
Settings, with Vista's 15-second "keep these settings?" check) or any `wlr-output-management` client such as `wlr-randr` or
kanshi; `wlopm` can put monitors in standby. What they apply is saved in `~/.config/wayhorn/monitors`, one line per output
(every key optional), which you can also edit by hand:

    DP-1 mode=3440x1440@180 pos=0,0
    DP-2 mode=1920x1080@165 pos=3440,0 scale=1.25 transform=90
    HDMI-A-1 disabled

The Start menu is a resident process (`wayhorn-startmenu --daemon`, started with the session): running `wayhorn-startmenu`
again just toggles it, so it opens instantly. `WAYHORN_SM_DEBUG=1` prints its paint timings. For development there is a
dev IPC on `$XDG_RUNTIME_DIR/wayhorn-compositor.<WAYLAND_DISPLAY>.sock` (datagrams: `ptr <x> <y>`, `btn <0|1>`, `key <evdev code> <0|1>`
drive the compositor's own pointer and keyboard, so nested tests do not touch the host's input).
Nested with two monitors: `WLR_WL_OUTPUTS=2 build/wayhorn-compositor`.

The Start menu's Recent Items flyout lists the newest files from `~/.local/share/recently-used.xbel`.

Bluetooth: the tray has a Bluetooth icon (through BlueZ on the system bus) whose menu turns the adapter on or off, connects and disconnects paired devices (a check marks the connected ones), pairs new ones ("Add a Bluetooth device...", with the code to compare or type when the device asks for one) and opens blueman/blueberry if installed. Audio devices such as a soundbar then appear as PipeWire outputs.

Keyboard: your system's layout, then US, switched with Alt+Shift. Change it in `~/.config/wayhorn/keyboard` (`layout=it,us`, `variant=`, `options=grp:alt_shift_toggle`; xkb names). It is read when the compositor starts. Num Lock is on when the session starts (and when a keyboard is plugged in); put `numlock=0` in the same file to leave it off. With two or more layouts the tray shows the active one ("IT"/"US", as in Vista); click it to switch. The compositor publishes the layout in `$XDG_RUNTIME_DIR/wayhorn-layout.<display>` and accepts `layout next` on its dev socket.

More on multiple monitors: every extra monitor gets its own taskbar with the task buttons and a clock (the Start orb, quick launch and tray stay on the primary one; by default they list all windows, put `secondary=local` in `~/.config/wayhorn/taskbar` to list only the windows on that monitor); Win+Shift+Left/Right moves the focused window to the next monitor and re-fits it if it is maximized or snapped.

Desktop context menu (right-click the desktop): View (Large / Medium / Classic Icons, Auto Arrange, Align to Grid, Show Desktop Icons), Sort By (Name, Size, Type, Date modified), Refresh, Paste and Paste Shortcut (disabled), New (Folder, Text Document) and Personalize, in Vista's look. Icons are placed freely: drop one anywhere and it stays exactly there (positions in `~/.config/wayhorn/desktop-icons`); turn on Align to Grid to snap them to cells, Auto Arrange to flow them in order, and use Sort By to re-lay everything out from the top-left. Choices are kept in `~/.config/wayhorn/desktop-view`.

Quick launch: `~/.config/wayhorn/quicklaunch`, one entry per line: `@showdesktop`, `@switcher`,
or a desktop-file id (`firefox`).

</details>

<details>
<summary><b>Taskbar menus, Task Manager and extras</b></summary>

- Right-click a task button for the window menu (Restore, Minimize, Maximize, Close), the bar or clock for Show the Desktop / Task Manager, the Start orb for Open / Explore.
- `wayhorn-taskmgr` (Ctrl+Shift+Esc, or Start Task Manager on the bar): Applications, Processes and Performance tabs, written in C. When End Task does not close a window within 5 seconds, it asks as Windows does whether to close the program that is not responding.
- `wayhorn-run` (Win+R) is Vista's Run box: commands, Windows names such as `services.msc`, folders, documents and addresses, with the last 26 commands and suggestions while you type. `winver` opens About Wayhorn in Vista's look (or that of the theme's Longhorn build). Qt apps in the session get a light Fusion look (`WAYHORN_KEEP_QT_THEME=1` keeps your own Qt theme).

</details>

<details>
<summary><b>Classic Start menu</b></summary>

Taskbar and Start Menu Properties > Start Menu > **Classic Start menu** switches the Start menu to the one Vista keeps from
earlier Windows: a light menu with a blue banner (here "Wayhorn Shell"), Default Programs, Programs (the folders of All
Programs, cascading), Documents (your folders and recent files), Settings (Control Panel, Network Connections, Printers,
Taskbar and Start Menu), Search, Help and Support, Run... and Shut Down... (the "Shut Down Windows" dialog,
`wayhorn-shutdown`, also opened by Alt+F4 on the desktop; elsewhere Alt+F4 closes the active window). Measured on Vista's own; the choice is
`classic=1` in `~/.config/wayhorn/startmenu` and applies the next time the menu opens. Pointing at an item opens its submenu,
the arrows and Enter work as in Windows. Its icons come from your own `shell32.dll` / `imageres.dll` / `explorer.exe` (`startmenu/classic/`).
Its **Customize...** opens Customize Classic Start Menu (`wayhorn-taskprops --customize-classic`): Display administrative
tools / favorites / log off / Run, Expand Control Panel / Documents / Pictures / Network Connections / Printers, Scroll
programs and Show small icons change the menu the next time it opens (the `c_*` keys of `~/.config/wayhorn/startmenu`);
Clear empties the recent programs and files.

</details>

<details>
<summary><b>Themes, shell styles and visual styles</b></summary>

Personalization > Tasks > **Change shell style** (or `wayhorn-personalize --page style`) swaps pieces of the shell art in one click, and Theme Settings saves the chosen style with the theme. A style is a folder of replacement files laid over the stock art; at start the compositor builds one merged assets folder (`~/.cache/wayhorn/assets-merged`: stock < style < your own changes) and every program reads it through `WAYHORN_ASSETS`. Applying restarts the shell clients, so nothing needs a re-login.

- Single pieces (Browse... / Reset): Start orb `orb.png`, Taskbar `tasks.svg`, Start menu `start/`, Window buttons `caption/`, Logon and lock screen `logon/`, Tray icons `tray/`, Desktop and folder icons `icons/`. Any other file of `local-assets/wayhorn` can be replaced the same way from a style pack.
- A pack is a zip named `*.wayhorn-style` with `style.ini` (`name=`, `author=`, `description=`) and an `assets/` folder laid out like `local-assets/wayhorn`; only the files that change are needed. Import... / Export... / "Save this look as a style..." do the zip work (needs `bsdtar`, 7-Zip or `unzip`/`zip`); symlinks in an imported pack are dropped. Packs live in `~/.config/wayhorn/styles/<name>/`, the style in force in `~/.config/wayhorn/style`, your own single replacements in `~/.config/wayhorn/style-custom/`.
- The orb sheet can be three stacked frames (normal, hover, pressed: Open-Shell textures such as 60x120), three side by side, or a single picture. A frame much wider than tall (more than 1.8 times) is a wide XP-style "start" button: it sits at the left edge and the quick launch moves right to make room. `~/.config/wayhorn/orb-settings` with `size=<pixels>` sets the orb's size (the button's height for a wide one).
- Window Color and Appearance > **Advanced glass and taskbar settings** opens a dialog with Wayhorn's own sliders: window opacity, glass texture, window blur, sidebar opacity and blur, and **taskbar opacity** (`taskbar=` in `~/.config/wayhorn/appearance`: all the way right is Vista's glass, lower lets more of the desktop through). Every move shows at once; Restore Defaults goes back to Vista's look.
- A custom orb chosen in Taskbar and Start Menu Properties (`~/.config/wayhorn/orb.png`) still wins over a style's orb.
- Share only art you made or that is freely licensed; do not pack files extracted from Windows.
- Visual styles (`.msstyles`) are a separate thing: `tools/msstyles-import.py <file.msstyles> [name]` (needs icoutils and
  python-pillow) takes the window frames and caption buttons of a Windows Vista, 7 or Longhorn style, found through the style's own
  properties, and writes `~/.local/share/wayhorn/styles/<name>/`; pick it in Window Color and Appearance > Open classic
  appearance properties > Color scheme. The window frames (drawn opaque like Vista Basic), the taskbar, its menus, the
  Start menu and the controls of Wayhorn's programs follow it: push buttons, check boxes, radio buttons, drop-downs, list and
  edit frames, scroll bars, tabs, group boxes, command links, progress bars, column headers, the selection of lists, the
  Folders tree's arrows and trackbars. Dark mode keeps its own look, Media Player its own skin, and XP styles are not read
  (their files are laid out otherwise).
- **Longhorn themes.** `tools/setup-longhorn.sh /path/to/longhorn_4074.iso [aero.msstyles]` takes Slate, Jade and the
  build's leaves wallpaper from your own Longhorn build 4074 media (and imports the "patched Aero" style if you have it).
  Then Personalization > Theme lists **Longhorn Slate**, **Longhorn Jade** and **Longhorn Aero**: the build's frames and
  controls, its green Start button and taskbar, and its Start menu (user pane, programs, places, Log Off / Shut down, All
  Programs as a cascade). Aero keeps Wayhorn's glass on the windows, as 4074 had it from its compositor. Any other Longhorn
  style imported with `tools/msstyles-import.py` gets the same taskbar and Start menu. The same script takes **Longhorn Plex**
  from build 4029's media, the first **Slate** from 4053's and Beta 1's dark **Aero** from 5112's.
  The Sidebar becomes the build's slate pane with its Search box; your gadgets sit in its tiles.
  Explorer and Personalization get the build's header (round Back, the folder's name, the lens and the star), its band with
  File Edit View Tools Help and the item count, and Personalization the build's task pane.
  Each theme also has its build's icons, Control Panel, System Properties (`wayhorn-sysdm`) and About box (`wayhorn-winver`).

</details>

<details>
<summary><b>Copying files: name clashes</b></summary>

Copy and Move show Vista's progress box (the flying-papers animation comes from your own install image, see "Where the artwork comes from") and, on a name clash, the "Copy File" box with the two files side by side, Copy and Replace / Don't copy / Copy, but keep both files (the copy becomes `name (2).ext`), Cancel, and "Do this for all current items" when more than one item is being copied.

</details>

<details>
<summary><b>Tiling, workspaces and window rules</b></summary>

Everything here is off by default and can be switched at runtime; the choices are saved in `~/.config/wayhorn/wm` (`tiling=0|1`, `follow=0|1`, `gap=<px>`).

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
| Mod+Ctrl+1 … 9 | switch the workspace of the monitor under the pointer (every monitor has its own) |
| Mod+Shift+1 … 9 | send the focused window to that workspace |
| drag a tiled window onto another tile | the two trade places (tiling mode) |
| Mod+F, Alt+Enter (X11) | fullscreen |

Mod+1 … 9 open the taskbar's programs; turn off *Window Manager > Win+1 to 9 Opens Programs* to have the workspaces there instead.

The same switches are in the taskbar's right-click menu, under **Window Manager** (Tiling Mode, Focus Follows Mouse, Workspace 1-9). A small tile with the workspace number appears in the tray once more than one workspace is in use; clicking it goes to the next one.

**Workspaces per monitor.** Each monitor shows one of the nine workspaces (monitor 1 starts on 1, monitor 2 on 2, ...). A window belongs to the monitor it is on: dragging it to another monitor makes it part of what that monitor shows, and Mod+Shift+number sends it to a workspace (to the monitor that shows it, if one does). The tray tile shows the workspace of that taskbar's monitor.

**Window rules** (`~/.config/wayhorn/wm-rules`, see `tools/wm-rules.example`): float / tile / center / scratch / fullscreen / maximize, `workspace N`, `size WxH`, `move X,Y` and `monitor NAME`, matched on the app class and/or the title by regular expressions.

</details>

<details>
<summary><b>Optional apps: Internet Explorer, the Vista games, Memento</b></summary>

None of these is needed for the shell itself; each one adds a program, and each says what it needs.

| App | What it is | How to get it |
|---|---|---|
| Internet Explorer 9 | Firefox in its own profile, dressed as IE9: one row on the glass, IE9's Tools menu, About Internet Explorer. Your normal Firefox profile is not touched. | Firefox installed; `tools/extract-ie9-assets.py` for the art; run `wayhorn-ie9` (`wayhorn-ie9 --import` copies cookies and add-ons from your Firefox profile, both Firefoxes closed). |
| The Vista games | Chess Titans, FreeCell, Hearts, InkBall, Mahjong Titans, Minesweeper, Purble Place, Solitaire, Spider Solitaire under Wine, listed in Games. | `wine`; `tools/extract-games.sh` takes them out of your own install image and makes them run (`tools/wayhorn-games-setup.sh` alone if you copied them yourself). |
| Vista accessories (Paint and others) | The original programs under Wine, with their English texts merged in. | `wine`; `tools/wayhorn-apps-extract.sh` copies them into `~/Vista Apps/`. |
| Memento | The PS2 library manager (OPL games on a PS2 hard disk, SSD, SD card or USB drive) as Vista's Games Explorer, see below. | Memento installed, and Wayhorn built with `-Dmemento_src=/path/to/memento`. |

#### Memento in Aero

[Memento](https://github.com/MeraMadness/memento) manages the games of a PS2 hard disk, SSD, SD card or USB drive for OPL. Wayhorn can
show it as Vista's Games Explorer: `wayhorn-explorer --memento [device or folder]` (Start menu: Wayhorn Memento). It lists the disks
that can be opened, then the games of the one opened with their covers, platform, region, serial, disc and size, in Tiles or
Details, with search (name or serial) and sorting. It needs Memento installed (its disk helper; a PS2 disk not yours asks for
the administrator password through polkit) and Wayhorn built with Memento's sources:
`meson configure build -Dmemento_src=/path/to/memento` (without it Wayhorn builds as before, with no Memento).
**Add games** (in the command bar), or files dragged onto the window, takes PS2 `.iso` / `.zso` and PS1 `.cue` images,
several at once. The Add Games box lists them as games first: the discs of a PS1 game ("Final Fantasy VII (Disc 2).cue")
become one multi-disc game in disc order (2 to 4 discs, one shared memory card), and two tick boxes compress `.iso` images to
ZSO on the way (less space, for an OPL that reads ZSO) or unpack `.zso` images (for one that does not). Then they are
installed one after the other under Vista's copy box (the flying papers, Cancel), with the title Memento knows for the serial
and the pictures it downloads, and the disk is read again. Dropped `.psu` saves go onto the open memory card, dropped `.elf`
programs onto the APPS partition. **Delete** (the key, Organize or the game's menu) asks
as Vista does, with the cover; for a PS1 game a tick box also deletes its memory card, settings and fix files. A double click
(or Properties) opens the game's **Properties**, a Vista property sheet: General; Pictures (the seven pictures OPL shows:
replace one with your own file or download it again); Compatibility for PS2 games (OPL's six modes, the DMA mode, a forced
video mode, the alternative startup file, Reset to defaults); Cheats for PS2 games (the list as text: type, paste with Ctrl+V
or load a `.cht` / `.txt`, checked the way OPL reads it, with a switch to turn them on); Fixes for PS1 games (POPStarter's four
switches, other lines of CHEATS.TXT, and the TROJAN / PATCH fix files: Add..., Remove). Everything is written with OK or
Apply. **Tools** also switches to **Memory Cards** (OPL's virtual cards: open one to see its saves with their titles,
Import save (`.psu`), Export, Delete; a copy of the card goes to Memento's backups, the last five, before every change) and
**Programs** (the `.ELF` files of the APPS partition: Add program, Rename with F2, Delete), and has **Check a Disc Image...**
(an `.iso` or a PS1 `.bin` against Redump's list of good dumps, downloaded the first time). Backspace goes up one place.
Not yet here: the cover carousel before installing (choose a cover in Memento itself, or change it afterwards in the game's Properties).

</details>

### Guides

- [Artwork (local-assets)](docs/assets.md): how to build the Vista artwork from your own install media, which the repository does not contain.
- [Vista design system](docs/design-system.md): fonts, colours, metrics, layouts and motion of the Aero theme, read from your own `aero.msstyles` with `tools/msstyles-dump.py`.
- [Other distributions](docs/distros.md) and [NixOS](docs/nixos.md): `tools/wayhorn-doctor.sh`, what it checks and the install commands per distribution.
- [Laptops and touch](docs/laptops.md): volume, brightness and player keys, touchpad and touchscreen.
- [Sidebar gadgets](docs/gadgets.md): writing your own gadget (see `examples/gadgets/`).
- [Releasing](docs/releasing.md): the changelog sections, tags and GitHub releases, with `tools/release.sh`.
- [Media Center](docs/mediacenter.md) ([italiano](docs/mediacenter.it.md)): Wayhorn Media Center - what it does (TV, guide, recording, Jellyfin, emulator games), the controls (keyboard, gamepad, remote) and how to try it.
- [Windows Media Player 11 clone](docs/wmp11-design.md) and [its assets](docs/wmp11-assets.md).

## License

Wayhorn is free software under the [GPL 3.0](LICENSE). It is a fan project, not made or endorsed by Microsoft. Windows, Windows Vista and
Aero are Microsoft's names, and their artwork is never in this repository.

Thanks to the authors of [vistathemeplasma](https://github.com/aeroshell-desktop/vistathemeplasma) (catpswin56, WackyIdeas and others), whose vector skins the Start menu, taskbar, clock and volume are drawn with. Thanks to **catpswin56** for [ExecBin](https://gitgud.io/catpswin56/execbin) and **WackyIdeas** for [Linver](https://gitgud.io/wackyideas/linver), the Run and About boxes Wayhorn used up to 0.4. Today's are written from scratch in C, after Vista's own.
