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

### Upgrading
Rebuild, run `sudo tools/install-system.sh`, then log out and back in (the compositor changed). Run
`tools/wayhorn-desktop-entries.sh` again for the Memento entry. To open a phone's files, GVfs needs FUSE (on Gentoo
`gnome-base/gvfs` with `USE="fuse"`, and `gphoto2` for cameras).

## 0.2.0 (2026-12-10)
See the `v0.2.0` tag.

## 0.1.0
See the `v0.1.0` tag.
