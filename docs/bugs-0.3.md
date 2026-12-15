# Known bugs and loose ends for 0.3

What is known to be wrong or unverified, gathered for the 0.3 release (mid-January 2027). Each entry says where the problem is
and how it was seen. Fixed entries move to the bottom with the change that fixed them.

Before and after any change to how windows look (refactors above all), photograph every window and compare:

    tools/ui-snapshots.sh local-assets/.work/ui-ref          # once, before the change (42 windows, ~8 minutes, headless)
    tools/ui-snapshots.sh local-assets/.work/ui-new          # after it
    tools/ui-snapshots-compare.py local-assets/.work/ui-ref local-assets/.work/ui-new

The pictures hold Microsoft artwork: they stay in `local-assets/.work`, never in the repository.

## Open

### Internet Explorer (Firefox dressed as IE9)
- Add-on buttons have no place in the single row (reach them through the gear > Add-ons).

### Explorer
- The "files waiting to be burned" notification icon is imageres' disc drive (icon 30): Vista's own was not found in
  shell32, imageres, explorer, imapi or the other extracted files (an exact match was looked for pixel by pixel); Vista
  also moves it under the hidden-icons arrow after a while, Wayhorn keeps it shown.
- Removable storage as Vista shows it (roadmap): unmounted sticks and cards, card-reader slots, MTP/PTP devices, LUKS volumes.

## Fixed for 0.3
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
