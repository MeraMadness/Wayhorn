# Known bugs and loose ends for 0.3

What is known to be wrong or unverified, gathered for the 0.3 release (mid-January 2027). Each entry says where the problem is
and how it was seen. Fixed entries move to the bottom with the change that fixed them.

Before and after any change to how windows look (refactors above all), photograph every window and compare:

    tools/ui-snapshots.sh local-assets/.work/ui-ref          # once, before the change (42 windows, ~8 minutes, headless)
    tools/ui-snapshots.sh local-assets/.work/ui-new          # after it
    tools/ui-snapshots-compare.py local-assets/.work/ui-ref local-assets/.work/ui-new

The pictures hold Microsoft artwork: they stay in `local-assets/.work`, never in the repository.

## Before tagging v0.3.0

On the real session, after `sudo tools/install-system.sh` and a new login:

1. Log Off, then Restart (or Shut Down) from the Start menu: the shell goes, then "Logging off..." / "Shutting down..."
   with the busy circle, until the very end.
2. Aero Shake with the real mouse: shake a window, the others go; shake again, they come back. A normal drag must not
   trigger it.
3. Insert the SD card: the Device Connect sound, AutoPlay (its choices light up and fade), Computer shows "Removable
   Disk (sda1)"; Safely Remove Hardware's icon, its menu and the "Safe To Remove Hardware" balloon.
4. Memento from the Start menu (run `tools/wayhorn-desktop-entries.sh` once): the disk list, a game's Properties.
5. Alt+Tab, Win+Tab, the OSD keys, a window's corners (also maximized and snapped).
6. `meson.build` says 0.3.0, CHANGELOG.md's date is set, then `git tag v0.3.0`.

## Open

### Explorer
- The "files waiting to be burned" notification icon is imageres' disc drive (icon 30): Vista's own was not found in
  shell32, imageres, explorer, imapi or the other extracted files (an exact match was looked for pixel by pixel); Vista
  also moves it under the hidden-icons arrow after a while, Wayhorn keeps it shown.

## Fixed for 0.3
- Games: variable refresh (FreeSync / G-Sync) while a window fills the monitor, and tearing page flips for a fullscreen
  game that asks for them (tearing-control-v1, src/protocols.c + src/output.c, which now builds and commits the frame
  itself to carry both). `~/.config/wayhorn/compositor`: `vrr=fullscreen|on|off`, `tearing=on|off`. A monitor that
  refuses VRR is not asked again. Tested headless: the protocol is offered and every window renders as before (the 42
  snapshots compared with ui-ref-0.3); VRR and tearing themselves need a real monitor and game.
- Safely Remove Hardware's dialog (shell/saferemove.c, `wayhorn-explorer --safe-remove`, the notification icon's
  right-click as in Vista): measured in the VM (an empty list there), its devices from GIO, "Display device components"
  shows their volumes, Stop ejects with the same balloon, Properties opens the drive's Properties. The intro text wraps
  with pango at the VM's width (Segoe UI is set a little wider than GDI). Not made: Vista's "Stop a Hardware Device"
  confirmation (never seen: the VM had no device), the device icons are guessed (hotplug.dll's for the device,
  the removable drive's for a volume).
- IE9's add-on buttons could not be reached at all (the launcher reset the toolbars and the extensions button was hidden):
  they are on IE9's Command bar now, as in IE9 (measured in the VM: a grey and a dark line, the band (230,239,250) 29 px
  high, a grey line, 16 px icons 10 px from the edge and 7 px down). It is Firefox's bookmarks toolbar, holding Print
  (IE9's own icon, ieframe.dll bitmap 699) and every add-on's button, gathered by tools/wayhorn-ie9 from wherever Firefox
  last put them; off by default, kept from run to run, shown with a right-click on the tabs > Command bar > Show (or
  Ctrl+Shift+B). IE9's Home is in the row already and Firefox has no Page / Safety / Help menus: left out. Tested
  headless with a copy of the user's profile (13 add-ons): the bar matches the VM's measures, hidden it leaves the row
  as before. Not tested: the submenu opening (Firefox's menus would not take the stand-in pointer), the hover look
  (guessed: the VM takes no mouse).
- Restart and Shut Down flashed SDDM's greeter for an instant after "Shutting down..." (seen by the user on real
  hardware): systemd stops the session and the display manager at the same time, and when the compositor went first
  SDDM saw the session end and drew its greeter. On SIGTERM after "Shutting down..." the compositor now stays, screen
  up, until the display manager's daemon and the display servers / greeters it runs are gone (SDDM keeps an X server
  on vt2 showing the greeter: that is what flashed when the compositor's VT was released), 3 s at most
  (src/endsession.c; found in /proc, so OpenRC + elogind works as well as systemd; root's processes count as alive on
  EPERM). Tested headless with stand-ins (it waited for the "X" after the "sddm" went) and against the real SDDM and X
  (found both, waited the 3 s, left cleanly); the flash itself is to be seen on real hardware.
- Every exit of the compositor aborted (wlroots' assertion in xdg-activation's display_destroy: src/protocols.c did not
  remove its listeners), which the supervisor would have taken for a crash. Found before it was ever installed.
- `install-system.sh` asks ninja (`ninja -n`, as the build's owner) whether the build is up to date, instead of comparing
  file dates, which refused an up-to-date build after a meson.build-only change.
- Safely Remove Hardware follows GIO's drive events instead of looking every 2 s.
- Building needed GTK 4 and VTE for the Command Prompt alone (users without VTE complained): the `vte` meson feature is
  `auto` now; without VTE `wayhorn-cmd` is tools/wayhorn-cmd-fallback.sh, which opens the user's terminal with the same
  `--cwd` and command (tested with stand-in terminals: alacritty's `-e`, kitty's bare command, the folder). The native
  Command Prompt (libvterm) is on the 0.4 roadmap.
- Compositor protocols (src/protocols.c): xdg-activation (a program can bring its window forward, e.g. a link opened in
  a running Firefox: granted, the window is restored and focused, as X11 windows already were), presentation-time
  (frame timing for video players), gamma-control (night-light tools: gammastep, wlsunset) and
  keyboard-shortcuts-inhibit (a VM or remote desktop window that asks gets every key, the Windows key and Alt+Tab too).
  Tested headless: activation with a GTK4 window and a token from a real click, the inhibitor with the Print key.
  Not tested: gamma (a headless output has no gamma ramps), presentation feedback with a real player.
- Wayland windows could not minimize themselves (GTK's or Firefox's own minimize button did nothing): xdg-shell's
  minimize request is handled now.
- Ctrl+Alt+F1..F12 did nothing: they switch to a text console and back (also from a VM's window that holds the keys).
  Not testable headless.
- AutoPlay's choices lit up and went dark at once, and not at all when the pointer came in right over one: the glass now
  fades in (0.12 s) and out (0.35 s), with the group's band, as Vista's command links do (times by eye).
- Memento's Aero version had no Start menu entry: `tools/wayhorn-desktop-entries.sh` checked for its helper with one `ls`
  of three paths, which failed when any of them was missing.
- Aero Shake (src/input.c, Windows 7's): shaking a window by its title bar (3 turns within 0.7 s, legs of 20 px or more,
  chosen by eye) minimizes the other windows shown, with one Minimize sound; shaking it again brings them back. The
  shaken window's own dialogs stay. Needs a re-login (compositor).
- Removable storage as Vista shows it (shell/volumes.c, GIO's volume monitor): unmounted sticks and cards (mounted when
  opened), empty card-reader slots, external disks under Hard Disk Drives, encrypted (LUKS) volumes with an Unlock Drive
  password box and a padlock on the icon, phones and cameras under Portable Devices, Eject through GIO (unmount, lock,
  eject or power off); Computer refreshes by itself when a drive comes or goes; drives are named "Label (sda1)" or
  "Removable Disk (sda1)" in the list, the address bar and the title.
- Safely Remove Hardware in the notification area (shell/taskbar.c, hotplug.dll's icon, stobject.dll's and hotplug.dll's
  strings): shown while a hot-pluggable drive is connected, a click lists "Safely remove USB Mass Storage Device -
  Drive(sda1)", ejects it through GIO and shows the "Safe To Remove Hardware" balloon. Its right-click opens the same list
  (Vista's opens the Safely Remove Hardware dialog, not made).
- A blank disc's capacity was the nominal one of its kind (736,050,020 bytes for a CD-R): xorriso now reads the disc's
  writable blocks once per disc, in the background, and Computer, Properties and the wizard show the real size
  (736,966,656 bytes for the CD-R tried, the VM's figure exactly).
- Programs opened from IE inherited its transparent GTK theme: downloads, mailto: and other links are now opened by the
  desktop portal (`widget.use-xdg-desktop-portal.open-uri` / `.mime-handler`), outside Firefox's environment. To check in
  a real session (it needs xdg-desktop-portal): open a downloaded file from IE.
- IE9: when no file-chooser portal answers, Firefox's GTK file chooser had a black title bar and no Cancel / Open buttons
  (the transparent theme hid every header bar). The theme now leaves GTK's dialogs (.dialog) alone: the chooser has its
  title, its buttons and its background, and IE9's own row is unchanged (compared pixel by pixel, active and inactive).
- The README now says what `tools/msstyles-import.py` does and does not do (Vista/7 styles only, window frames only, drawn
  opaque like Vista Basic), next to the shell styles.
- A disc's waiting files: they open sorted by Location, as in the VM (the column can be clicked like the others), and the
  notification area keeps an icon while they wait ("You have files waiting to be burned to disc.", shell32's words); a
  click on it opens the disc's folder, and it goes once the files are burned or deleted (the taskbar looks every 2 s).
- Log Off, Restart and Shut Down ended the session with nothing on screen. They now go as in Vista (captured in the VM on
  2026-12-15): the taskbar, desktop icons and Sidebar go at once, the windows are asked to close and for about two seconds
  only the wallpaper is left, then the logon background shows "Logging off..." or "Shutting down..." (Restart says that
  too: "Restarting..." is Windows 7's) with authui's busy circle (imageres.dll PNG 5023, 18 frames, 45 ms each), Segoe UI
  18 pt, the logo and the layout button, while the Logoff or Exit Windows sound plays. The compositor draws it
  (src/endsession.c) above everything, the lock screen included, so it stays until logind powers off or restarts; if
  logind refuses, the desktop comes back after 20 s. The Start menu, the Classic menu, Shut Down Wayhorn and the lock
  screen's red button all go through `wayhorn-endsession logoff|restart|shutdown`, which does the old direct thing when
  the running compositor predates it. Not copied: Vista's "Please wait..." between the log off and the logon screen
  (the greeter's part), and its "programs still need to close" screen (a window that will not close is left behind
  after 5 s).
- Real hardware, checked by the user on 2026-12-14 after `install-system.sh`, desktop and laptop: the session runs in one D-Bus
  bus with the login keyring (`git push` works without help), Num Lock is on at start, the volume, mute and brightness keys
  work and show the OSD.
- The laptop's volume, mute and brightness keys showed nothing: an OSD now does (src/osd.c). Vista had none of its own, so it
  is drawn in its style: a window-glass panel at the bottom centre, a speaker (crossed out when muted) or a sun, a bar of 16
  glossy blue segments, gone 1.5 s after the last key. It shows the level the key's command prints, so a custom command in
  ~/.config/wayhorn/keys that prints nothing shows no OSD.
- Folder Options' "Hide extensions for known file types" (on by default, as in Vista) did nothing: Explorer's views, its
  details pane and the desktop's icons now show "notes" for notes.txt when the name gives a sure type (an unknown one like
  data.xyzq keeps its extension); renaming edits the name alone and keeps the hidden extension, as Vista does.
- Burning, compared with the VM (a blank CD-R through passthrough, 2026-12-14): the disc's waiting files show Vista's columns
  (Name, Size, Type, Date modified, Location); copying files there brings Vista's balloon "You have files waiting to be
  burned to disc." (a click opens the disc); the drive's Properties has Vista's General (used / free / capacity, the pie),
  Hardware (the disk drives, Device Properties) and Recording tabs (the default recorder and "Automatically eject the disc
  after a Mastered burn", kept in ~/.config/wayhorn/burn.conf and used by the Burn to Disc wizard).
- The notification balloons were XP's (pale yellow, a bold black title): they are Vista's now (a white to blue-grey
  gradient, a black border, the "i" icon, the title in 12 pt dark blue, as wide as the text).
- IE9's address drop-down is IE9's (measured in the VM): as wide as the box with a soft shadow, 22 px rows holding only the full
  address with the typed part in blue, the pale blue rounded selection, the bottom bar with the search provider and "Add"
  (Firefox's search settings). Firefox's own first row ("... — Search with Google"), icons and page titles are gone.
- About Internet Explorer: Firefox made the window 28 px taller and left them black (the compositor now shows only the
  368 x 296 box); the text was squeezed (the warning wrapped one word late) and lines 2 to 4 sat 1 px low. It now matches the
  VM to the pixel. Opening it still goes gear > About Internet Explorer > About Internet Explorer: the second step is
  Firefox's Help panel, cut down to that one item (it keeps the Tools menu's height; CSS cannot open the dialog directly).
- The Classic Start menu's **Customize...** did nothing: it opens Customize Classic Start Menu (measured in the VM), whose 13
  options the menu follows: Administrative Tools, Favorites (the file manager's bookmarks), Log Off, Run, the expanded Control
  Panel / Documents / Pictures / Network Connections / Printers, Programs in one scrolling column, and small icons (no banner,
  16 px icons). Clear empties the recent programs and files; Add..., Remove... and Advanced open your launchers' folder;
  "Enable context menus and dragging and dropping" and "Use personalized menus" are kept but change nothing (the classic menu
  has neither). The Start menu's own Customize... is disabled until it does something.
- Tiling left out every `wayhorn-*` window as a shell tool: Explorer, Control Panel, Personalization, Media Player, Photo
  Gallery, Mail, DVD Maker, Help and the command prompt now tile; the shell's dialogs (Run, Shut Down, properties) float.
- IE9's gear opened Firefox's menu: it is IE9's Tools menu now (measured in the VM: border, frame, gutter, 22 px rows,
  separators, selection, Segoe UI 9pt), with Firefox's items behind IE's words. Print, File and Safety are not real
  submenus (they open Firefox's print, Save Page and History); About goes through Help.
- The Media Player taskbar toolbar was drawn by hand: it is now Vista's own skin (wmploc.dll TASKBAR.WSZ), its background,
  transport buttons in their up / hover / down / disabled states (hit-tested by the skin's colour map), the pause button, the
  two small buttons on the right and the volume slider its arrow opens. Mute shows as the pressed speaker, as in Vista.
  (Where the slider sits is a guess: over the transport buttons, as the skin's layout could not be read.)
- The toolbar vanished now and then: a player answering the taskbar's poll later than 150 ms was dropped until the next poll.
  A player still on the bus keeps its last state.
- Flip 3D ignored the mouse wheel: a notch now turns the stack by one window (down: the next), as in Vista.
- Win+R's Run dialog: the Open box is an editable drop-down of the last 26 commands, as Vista's; folders, documents and
  web addresses open with their program (ExecBin).
- Programs started by name (about 70 places: `run("wayhorn-personalize --page ...")`, `"wayhorn-explorer ~ || xdg-open ~"`):
  every program linking `shell/ui.c` now puts its own folder (and the `tools/` beside it) first on PATH at start, as the
  compositor does, so it always reaches the programs of its own build.
- Win+R opened the Start menu on an installed system: `install-system.sh` copied only the `wayhorn-*` programs, not the
  extras of `tools/build-extras.sh` (execbin, linver, devmgmt). It installs them now, and says when they are not built.
- Alt+Tab's panel had a grey tint and a white sheen of its own: it now is the window frames' glass (their blur strength,
  the Window Color tint, the screen-fixed reflection streaks, the dark and light outline), and the title is black with
  the title glow, as Windows 7 draws it.
- Shut Down... of the Classic menu opens `wayhorn-shutdown`, Vista's "Shut Down Windows" dialog measured in the VM (banner,
  the choices with their descriptions, the last one remembered); Alt+F4 opens it on the desktop and closes the active window
  elsewhere (the compositor did not handle Alt+F4 at all). The Classic menu no longer leaves the Start menu's glass streaks
  in the top-left corner of the screen.
- The Classic Start menu existed only as a radio button that saved nothing: now it is the menu (shell/smclassic.c).
- Window corners (reported on Reddit): measured in the VM, Vista rounds the top corners with a 6 px radius and the bottom ones
  with 3 px, and its outline is a dark 1 px line with a light one inside, both following the arcs. Ours had 8 px on all four
  corners and only the light line, which stopped short of the corners (the curve was the glass's bare, stepped clip). Now the
  same radii, the two lines and anti-aliased corner arcs (`FRAME_RADIUS`, `FRAME_RADIUS_BOT`, `frame_corner_buffer()`).
  To check on a real session (and maximized / snapped windows).
- Alt+Tab was not bound: now the Windows 7 switcher (live thumbnails, Aero Peek), Win+Tab stays Flip 3D.
- Explorer's inline rename put the typed text after the extension (the file became hidden): real caret.
- Volume keys opened the volume flyout (name clash `wayhorn-volume`): the helper is `wayhorn-volumectl`.
- Keyboard Properties dropped the layout lines of `~/.config/wayhorn/keyboard`; a file without `layout=` lost the default
  Italian + US layouts.
- Logout crashed the compositor (output layout listener left behind).
- `install-system.sh` installed a stale build without saying so: it now refuses when a source is newer than the build.
- Internet Explorer: a closing tab stayed as an invisible gap (the New Tab square drifted away); Firefox 161's tracking shield
  showed in the address box; tooltips were Firefox's dark ones.
- Window Color and Appearance: Wayhorn's own sliders moved to a dialog of their own (Advanced Glass Settings); the taskbar
  opacity slider could not be dragged.
