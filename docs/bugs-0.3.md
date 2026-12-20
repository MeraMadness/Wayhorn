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
- The Start Menu tab's first Customize... was greyed ("not there yet"): it opens Customize Start Menu
  (`wayhorn-taskprops --customize-start`, 377x445 as in the VM, Vista's list order). The Start menu reads the `sm_*` keys
  of `~/.config/wayhorn/startmenu`; "Display as a menu" opens a cascade (the Recent Items flyout, generalised: folder
  contents with folders first, drives, Control Panel items, games). Printers and Run... (execbin) are new links. Left
  out: Favorites menu, Highlight newly installed programs, the Search options, Sort All Programs menu by name, System
  administrative tools. Taskbar Properties no longer drops the other keys of that file (power=...) when it saves.
  Tested headless: small icons, 5 recent programs, Connect To hidden, Run shown, the Documents and Control Panel
  cascades, a file opened from a cascade.
- Power Options' "Change advanced power settings" only reopened Power Options: it is Vista's Advanced settings dialog now
  (`wayhorn-explorer --power-advanced`, measured in the VM: 402x410, the plan list, the settings tree with boxed expanders,
  Restore plan defaults). It lists only what works here; "When sharing media" sets `sleep_net_kbps` (0 or 50). Vista sets
  times with a spin box in minutes, Wayhorn with the plan page's list. Tested headless: Apply wrote `sleep_net_kbps=0`.
- A drop-down list picked its old row when clicked before the pointer moved inside it (pointer enter did not set the
  hovered row): fixed in Explorer's list popups.
- Customize... in Taskbar Properties' Notification Area did nothing: it opens Customize Notification Icons
  (`wayhorn-taskprops --customize-tray`, 348x390 as in the VM). The taskbar writes the list (`~/.cache/wayhorn/tray-items`,
  `~/.config/wayhorn/tray-seen`, icons in `~/.cache/wayhorn/tray-icons`); "Hide" is new (`~/.config/wayhorn/tray-hidden`).
  As in Vista the button is enabled only with "Hide inactive icons". Tested headless with fake icons: Show stayed in the
  bar after going inactive, Hide went under the arrow at once.
- The machine went to sleep in the middle of a download (asked by the user): `src/power.c` now waits while the network
  moves more than `sleep_net_kbps` (50 KB/s over 2 minutes) or a logind block inhibitor for sleep/idle exists; it
  checks again every minute and logs "power: not sleeping yet, ...". Tested headless with fake `loginctl`: held with
  a real 7.9 MB/s download and with `elogind-inhibit --mode=block`, slept once either stopped.
- Core dumps of every program the session started (games included) piled up in `~/.local/state/wayhorn`: the session
  script deletes the ones not from `wayhorn-*`, keeps 5, and none older than 14 days.
- Explorer's Folders tree lacked Control Panel (Vista: user folder, Public, Computer, Network, Control Panel, Recycle
  Bin). Added; it opens the Control Panel window and the arrow keys step over it. Network is left out (no network
  browsing in Wayhorn).
- Welcome Center icons checked: all 12 are Vista's own (oobefldr, explorer.exe, inetcpl.cpl, migwiz.exe); they are
  in `tools/assets-map.txt` now.
- Double-clicking a picture, video or text file in Explorer opened nothing (seen by the user): Explorer used `xdg-open`,
  whose generic mode runs a quoted `Exec="/path/wayhorn-photos" %F` with the quotes still on. Explorer now opens files with
  GIO (`g_app_info_launch_default_for_uri`, which reads launchers as the spec says), `xdg-open` only as the fallback.
- The File name box of the Save/Open dialog could not be edited (seen by the user: the name of a page to save): Explorer's
  text fields only appended and erased at the end, with no caret. They are real edit boxes now (File name, address bar,
  search, the dialogs' boxes): a caret placed by a click, the arrows (Ctrl by word), Shift to select, Home/End, Delete,
  Ctrl+A/C/X/V, typing replaces the selection, the text scrolls to keep the caret in view; Save opens with the name
  selected and not the extension, as in Vista. Not done: selecting by dragging, double-click to select a word.
- Renaming in the Save/Open dialog (seen by the user): F2, the context menu and New Folder worked, but Vista's usual way,
  clicking the name of the item that is already selected, did not exist anywhere in Explorer. Added: the rename starts
  once the double-click time has passed, a double-click still opens, a key or another click cancels it.
- Known extensions: `.png` stayed visible because GIO calls its type "uncertain" (png and apng share it); any registered
  extension now counts, as in Vista (Explorer and the desktop).
- A window that closes to the tray (Unity Hub; seen by the user) left its glass frame on screen: the compositor hid the
  content on unmap but never the frame. A window unmapped and not destroyed within 250 ms now hides its frame, and shows
  it again when it maps (a real close keeps the frame for the close animation). Tested with X11 and Wayland windows.
- Test tool: injected clicks and keys carried time 0, so two slow clicks looked like a double-click; they carry the real
  time now.
- Folders on the desktop did not open (seen by the user on the real session; programs did): the desktop opened them with
  `xdg-open`, whose generic mode (any desktop it does not know, Wayhorn included) cannot read the quoted command of
  wayhorn-explorer.desktop (`Exec="/path/wayhorn-explorer" %f` resolved to nothing, then it tried web browsers). The
  desktop now opens a folder with Explorer itself (`xdg-open` only if that fails), and tools/wayhorn-desktop-entries.sh
  quotes an Exec path only when it holds a space, so other programs opening folders through xdg-open work too.
- The Welcome Center's 16 px icon (address bar) was a blurry hand-made reduction: it is oobefldr.dll's own 16 px image
  (icon group 0, whose 48 px image is the one already used).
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
- The SDDM flash still came back sometimes (user, real hardware, OpenRC): the logs showed the session ending 5.6 s
  BEFORE SDDM got its SIGTERM, with "Failed to wait for libseat event / the session is gone": OpenRC stopped seatd
  first (nothing orders seatd and display-manager), the compositor lost its seat and left, SDDM started a new X and
  greeter. Now losing the seat after "Shutting down..." holds the compositor like SIGTERM does, up to 20 s, until the
  display manager is gone (main.c on_backend_gone -> endsession_hold_quit(true)). Belt and braces on the system:
  `rc_use="seatd"` in /etc/conf.d/display-manager. Built; the seat loss itself is not reproducible headless.
- The taskbar crashed once (core 2026-12-19 22:53, GLib "failed to allocate 140539979068243 bytes" in tray.c
  parse_node): a dbusmenu child of another type than (ia{sv}av) left props/kids unset after g_variant_get's warning, and
  the lookups read garbage. parse_node now checks the type first (the item is skipped). Which app sent it is unknown.
- Desktop check (headless, scratch HOME with folders, files, a link, a launcher, a long name):
  - the right-click menu opened UNDER the windows (the desktop is on the background layer). overlay.c gained a popup
    surface on the top layer, same size, same input callbacks: the menu and its submenus are drawn there. A keyboard
    leave from that popup no longer counts as the user leaving (it ended a rename at once);
  - every file showed the blank file icon: it now gets Explorer's type icons (text, image, audio, video, archive,
    font, exe) from the same imageres.dll set;
  - Open With was missing from a file's menu: the programs for its type with their icons, then Choose Default
    Program... (Explorer's --openwith dialog). Tested: ONLYOFFICE and Neovim for a .txt;
  - Paste Shortcut was always greyed: it makes "<name> - Shortcut" links to the copied files. Tested with wl-copy;
  - New > Folder (and the others) appeared in the next free spot and not in rename: now at the click spot, selected,
    its name ready to type (tested: typed "prova" + Enter renamed it);
  - a selected long name stopped at four lines: it shows whole, as in Vista.
- Explorer's address bar (user's request): typing `cmd` (or `cmd.exe`, `command`) opens wayhorn-cmd in the folder shown,
  `explorer [path]` a new window, any other word on the PATH runs there with its arguments; a name in the folder opens
  it (file) or goes there (folder); the old paths and pages still work, and anything else gets Vista's "Windows can't
  find" line. Right-click on the bar: Copy address (the folder, as files: pasting copies it), Copy address as text,
  Edit address (Vista's menu, without Delete history: there is no typed history). Two traps on the way: the bar's
  own click handler took the right button's release, and menu ids past M_GM_ORG go to the Games builder. Tested in a
  test session: the menu, both copies (wl-paste), and `cmd` + Enter starting `wayhorn-cmd --cwd <folder>`.
- Icon audit (user's request: "maybe some icons are wrong"). Every icon frame of ~560 Vista binaries was indexed
  (local-assets/.work/allbin, idx_<size>.npz) and each of Wayhorn's 442 icon-sized assets compared to it: 394 are
  pixel-exact Vista icons, the rest are mostly not icons (IE9 and gadget buttons, menu glyphs, pictures cut from the VM).
  Exact is not right, though: the VM's Control Panel in Classic View (the mouse reaches the VM now) showed most applet
  icons were the wrong Vista icon (Add Hardware a device, AutoPlay a DVD, Default Programs MSN's butterfly, Fonts "TT",
  Tablet PC a PDA, Administrative Tools imageres 68 from the map...). Each of the VM's icons was found in the index
  (mean difference under 2/255 for all but Backup, whose 48 px art differs slightly from sdclt 5501): 48 applets and
  the category page's 9 are now mapped in tools/assets-map.txt (34 binaries added) and regenerate identically;
  Additional Options is not an icon resource and was cut from the VM. Checked and right: Device Manager's class
  icons (XP-style in Vista too), the Personalization page (24 px art in a 32 px canvas, text 34 px from the ink, as
  the VM). Left: CardSpace (its icon is in a .NET program, no icon resource) and View 32-bit Control Panel Items; the
  Welcome Center's icons (the VM shows them at 32 px, ours are 48: not compared).
- Start menu frame (found during the icon audit): in Vista the user picture gives way to the pointed place's icon. Found
  with the VM (its Start menu was Classic: switched back to the Vista style in its Properties): imageres 112, 113,
  108, 117, 109, 152, 171, 27, 24, 99 and gameux 203, drawn from the 256 px image at 64 px, centred on the frame
  (all eleven matched under 4/255 at the same spot). startmenu.c link_frame_icon() + a 200 ms cross-fade (the fade
  length is a guess); assets start/frame_*.png, mapped. Tested headless: Computer, Documents, Control Panel.
  The user saw the pictures cut at the top: the 64 px picture reaches 5 px above the frame, 3 px above the surface
  (MY0 24). MY0 is 30 now; the menu stays where it was (anchored to the bottom), the picture is whole.
- Explorer tree vs the VM: the home folder icon was imageres 181, which is Contacts (Vista's user folder is 123), and
  the tree's root Desktop drew the Desktop folder (183) instead of the namespace Desktop (110, new desktoproot_*).
  Favorite Links, Public, Computer, drives and Recycle Bin were right. Not done: the tree's Network and Control
  Panel nodes, which Vista has.
- Explorer history (user's request): the address bar's right arrow lists the typed addresses (kept in
  ~/.config/wayhorn/explorer-typed, newest first, 25, a pick runs it again as if typed; the list is as wide as the bar),
  the small arrow beside Forward lists the window's Recent Pages (current one bold), Delete history in the bar's menu
  empties the typed list. Both arrows were drawn but did nothing. Tested in a test session.
- Notification area (user's request): Vista hides an icon "you have not clicked recently". Before, every app icon was
  hidden from the start unless pinned. Now an icon is active when it appears, when clicked (Activate, menu, secondary)
  or while it asks for attention; after TRAY_INACTIVE_S = 120 s (my choice: Vista's own delay is not measured) it goes
  under the arrow, the bar re-lays out on the clock tick. Pinned icons stay; "Hide inactive icons" in Taskbar
  Properties > Notification Area is now saved (hideinactive= in ~/.config/wayhorn/taskbar) and turns it off. Tested
  with a fake StatusNotifierItem and WAYHORN_TRAY_INACTIVE=15: shown, hidden after 15 s, a click from under the arrow
  brought one back, hidden again 15 s later. Not done: the tab's Customize... dialog (the arrow's right-click menu
  still chooses which icons always show); the burn and Safely Remove icons stay shown.
- Desktop icons vs the VM (the mouse now reaches the VM: a small C program on VirtualBox's C API calls
  IMouse::PutMouseEventAbsolute). Vista: a 76 x 100 grid from the screen's corner; the hot/selected box is the whole
  cell wide and hugs picture + name (55 + 15 px per name line), 2 px corners, a 1 px outer line, a 1 px inner line and
  a fill darkening downwards: hot 24% / 52% / 30%, selected 70% (hot and selected a bluer outer line), colours solved
  per row against the wallpaper. Ours was a guess (78 x 92 cells, 4 px corners, white). Now draw_item_box() with those
  numbers: over the VM's own wallpaper the hot box matches pixel for pixel (same bbox, mean difference 2/255), the
  selected one in size; name lines 15 px apart (pango line spacing from the font's own pitch), one pixel higher, and a
  darker shadow (the VM's is near black under the strokes). Not done: ClearType's coloured fringes; the focused but
  unselected item showing its whole name.
- Every desktop menu entry was clicked in a test session: View (sizes, Auto Arrange, Align to Grid, Show Desktop Icons,
  the six built-ins), Sort By (four), Refresh, Paste, Paste Shortcut, New (all nine; Shortcut opens the file chooser),
  Command Prompt Here, Personalize; a file's Open, Send To (zip, desktop shortcut, Documents, Mail), Copy, Create
  Shortcut, Rename, Delete (dialog, then the Recycle Bin), Properties; the Recycle Bin's Open, Empty (dialog) and
  Properties; Computer's Open, Manage, Properties. All did their job. Fixed on the way: Paste Shortcut read only
  text/uri-list, so it stayed empty after the desktop's own Copy (GNOME's list); the zip was "nota.txt.zip".
  Not clicked: Open With's programs (they would have started ONLYOFFICE / Neovim), Cut.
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
