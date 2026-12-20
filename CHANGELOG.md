# Changelog

What changed from one release to the next, for people who use Wayhorn. The details (where in the code, how it was
measured in the Vista VM, what is still a guess) are in [docs/bugs-0.3.md](docs/bugs-0.3.md).

## 0.3.0 (unreleased)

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
- Window corners: 6 px at the top and 3 px at the bottom with Vista's double outline (they were 8 px all round).
- Folder Options' "Hide extensions for known file types" now hides them, in Explorer and on the desktop.
- AutoPlay's choices light up and fade as Vista's; Memento's Start menu entry was never written.
- Folders on the desktop open again (double-click); the Welcome Center's small icon is sharp.
- Restart and Shut Down no longer flash the login screen (SDDM) before the machine goes off, also when OpenRC stops
  seatd before SDDM.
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
- Wayland programs could not minimize themselves (their own minimize button did nothing).
- Logging out crashed the compositor; Alt+F4 did nothing; the volume keys opened the volume flyout; Explorer's inline
  rename typed after the extension; Keyboard Properties dropped the keyboard layouts.
- Notification balloons were XP's yellow ones: they are Vista's now.
- `install-system.sh` refuses a build older than the sources and installs the extras (Win+R needed them).
- VTE is no longer required: without it (or with `-Dvte=disabled`) `wayhorn-cmd` opens your own terminal.
- Core dumps no longer pile up: the session keeps only Wayhorn's own (the 5 newest, at most 14 days old) in
  `~/.local/state/wayhorn`; a crashing game or other program used to leave its dump there for good.
- The pictures in the Start menu's user frame were cut at the top.

### Upgrading
Rebuild, run `sudo tools/install-system.sh`, then log out and back in (the compositor changed). Run
`tools/wayhorn-desktop-entries.sh` again for the Memento entry. With OpenRC and seatd, `rc_use="seatd"` in
`/etc/conf.d/display-manager` makes seatd stop after the display manager at shutdown. To open a phone's files, GVfs needs FUSE (on Gentoo
`gnome-base/gvfs` with `USE="fuse"`, and `gphoto2` for cameras).

## 0.2.0 (2026-12-10)
See the `v0.2.0` tag.

## 0.1.0
See the `v0.1.0` tag.
