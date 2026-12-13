# Known bugs and loose ends for 0.3

What is known to be wrong or unverified, gathered for the 0.3 release (mid-January 2027). Each entry says where the problem is
and how it was seen. Fixed entries move to the bottom with the change that fixed them.

Before and after any change to how windows look (refactors above all), photograph every window and compare:

    tools/ui-snapshots.sh local-assets/.work/ui-ref          # once, before the change (42 windows, ~8 minutes, headless)
    tools/ui-snapshots.sh local-assets/.work/ui-new          # after it
    tools/ui-snapshots-compare.py local-assets/.work/ui-ref local-assets/.work/ui-new

The pictures hold Microsoft artwork: they stay in `local-assets/.work`, never in the repository.

## Open

### Window frames
- **Black lines, "a cut in the Aero frame"**, on Internet Explorer tiled beside another window, on a real GPU session.
  Not reproducible headless. (`src/view.c` client edge lines, `cy += 35` glass row for `wayhorn-ie9`.)

### Session
- The installed `wayhorn-session` now runs the session inside one D-Bus bus and starts the login keyring on it
  (`tools/install-system.sh`). Before, every program started a bus of its own (more than ten were seen), so `gh`/git hung on
  push and portals could not find each other. **Verify after a real login**: `echo $DBUS_SESSION_BUS_ADDRESS` in a terminal,
  `git push` without help, the portal file chooser.
- Num Lock on at start (`numlock=0` turns it off): untested with a real keyboard.
- Volume and brightness keys (`wayhorn-volumectl`, `wayhorn-brightness`): verify on the laptop after `install-system.sh`.

### Window manager

### Internet Explorer (Firefox dressed as IE9)
- The address bar's drop-down is flat and plain but not yet IE9's (to be compared with the VM).
- The Tools (gear) menu is Firefox's own menu, restyled light; IE9's Tools menu is not there.
- Add-on buttons have no place in the single row (reach them through the gear > Add-ons).
- If no file-chooser portal answers, Firefox falls back to GTK's dialog, which the transparent theme leaves without a
  background; apps opened from IE inherit the theme.

### Classic Start menu
- The Classic menu's **Customize...** button stays disabled (Vista's lets you pick its items).

### Burning
- Disc folder (files waiting to be burned): Explorer's columns; the "files ready to be written" balloon; the disc's
  Properties.

### Explorer
- Removable storage as Vista shows it (roadmap): unmounted sticks and cards, card-reader slots, MTP/PTP devices, LUKS volumes.

### Visual styles
- `tools/msstyles-import.py` reads Vista/7 `.msstyles` only (XP styles have another layout) and changes the window frames only,
  drawn opaque like Vista Basic. Worth saying in the README section next to the shell styles.

## Fixed for 0.3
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
