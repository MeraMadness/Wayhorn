# Changelog

What changed from one release to the next, for people who use Wayhorn. The details (where in the code, how it was
measured in the Vista VM, what is still a guess) are in [docs/bugs-0.3.md](docs/bugs-0.3.md).

## 0.5.2 (2026-12-30)

### E-mail
- **Moving or deleting a message no longer loses it** when the server refuses the copy: the message stays where it was, and Mail says so.
- *Empty* on a folder no longer says that it is empty when the server refused.

## 0.5.1 (2026-12-30)

### Start menu and dark themes
- **User Account Control:** a held Backspace goes on deleting, Ctrl+U and Ctrl+Backspace clear the password, Ctrl+A selects it.
- **Media Center:** some downloaded game covers stayed empty; they show now.
- **Command Prompt:** a folder whose name holds `$(...)` or backquotes no longer runs that as a command when you enter it; the prompt shows the name as it is.
- **Logon screen:** the circle beside "Welcome" no longer stands still while the pointer moves.
- **Renaming on the desktop** shows the whole name, on as many lines as it needs: a long one was cut off.
- **Default Programs** in the Start menu opens its page: it opened nothing.
- **Control Panel has its own icon,** the blue panel, in the address bar, on the desktop, the taskbar and in the Start menu's search: it had that of System and Maintenance, or a cogwheel.
- With a dark theme the Snipping Tool's menu, the Recent Items list of the Start menu, the arrows beside Start menu items and Explorer's search box could hardly be read.

### Screen saver
- **The screen saver shows again when the computer locks too:** with the same number of minutes for both, as they come, the lock screen took its place. Now the saver runs, and the first key or
  movement brings the lock screen.

### Task Manager and windows
- **A window can no longer be dragged down to a strip:** the size a program asks for as its smallest is respected (and its largest), for Wayland and X11 programs.
- **End Task ends the task:** Task Manager guessed the process from the program's name, and often found none. Now the compositor says whose the window is. A program
  that closes its window but stays behind without any, in the tray for example, is told to quit; for one that does not answer, "is not responding" opens in front, and
  *Close the program* ends exactly that one.
- **Adjust font size (DPI) works:** it wrote a setting that only a few programs read, at their next start. Now it is the size of the whole desktop, at once: a slider from 100% up to what
  the monitor can hold (every 5%, or 1% with the arrow keys and the wheel), for all monitors or for one, with a sample of the text. "Do you want to keep these display settings?"
  puts the old size back after 15 seconds. Programs that can draw at 125% or 150% are told so and stay sharp; the others, Wayhorn's own among them, are enlarged.
- When a monitor changes size or resolution, maximized and full-screen windows fill it again, and the others stay on it.
- Rows below a line in Task Manager's menus answered a little lower than they were drawn. With nothing selected End Task and Switch To are greyed.

### Installation
- **`tools/wayhorn-doctor.sh` looks at whether things work, not only at whether they are there:** WirePlumber or PipeWire running twice, a sound server that does not answer or has
  no output, no 3D device, `nomodeset`, drawing by the processor, two login screens turned on, greetd on the console of a text login, two elogind, a runtime directory that is not
  yours, no D-Bus session, another notification service, installed programs that lost a library, a full disk. It lists each problem with how to put it right;
  `--repair` restarts the sound with one of each.
- **Sound on Void Linux (and wherever PipeWire starts WirePlumber by itself):** Wayhorn started a second WirePlumber, and programs could wait for the sound for ever
  (YouTube stuck in Firefox). Each part of the sound server is now started only if it is missing.
- **Void, Alpine and Gentoo: the services are turned on too.** `tools/wayhorn-doctor.sh --install` installed elogind, D-Bus and polkit but left them off, and then nothing
  could open the screen; now it asks and turns them on, and the plain report says when one is off. On Void `setup.sh` also skipped polkit, whose service is called
  `polkitd` there. By hand: `tools/wayhorn-services.sh --enable`, then restart.
- On Void with KDE, SDDM already wakes elogind by itself: its service is no longer turned on as well, because the two together lose the session.
- **Void: `tools/setup-greetd.sh` no longer ends the session you are in**, and turns on elogind, which greetd needs; `--undo` puts both back. Like elsewhere, it takes effect at
  the next start.

### Photo Booth
- **Wayhorn Photo Booth**, after Mac OS X's, in a window like Vista's Photo Gallery: the camera as a mirror, a 3-2-1 countdown with a flash, one
  picture or four on a sheet, and seventeen effects on two pages (Sepia, Comic Book, Thermal Camera, X-Ray, Pop Art, Bulge, Twirl, Light Tunnel...).
  Pictures go to `Pictures/Photo Booth` and to the strip below; one can become the account picture or the desktop background. No films yet.
- libjpeg (libjpeg-turbo) is needed to build.

### The Start menu by keyboard
- **Everything in it can be reached with the keys**, in Vista's menu and the Longhorn ones: the arrows walk the programs, the places on the right and the
  power buttons, Tab goes from one group to the next, Right or Enter opens a cascade and Left or Esc closes it, the Menu key or Shift+F10 is the right
  button. *Win, Right, Right, Right* opens the power menu, where a letter chooses (U shuts down). A key held down repeats; Ctrl+U clears the search.
- Fixed: without the vector skins (they are downloaded, so an installation without a network has none) the menu showed neither what was selected nor the
  power buttons.

### Logon screen (greetd)

- After ten minutes without input the logon screen locked itself, as its own service user `_greeter`, which has no password: nobody could log on until a restart. It no longer locks.

### Control Panel pages
- Wayhorn Update, System, Programs and Features and the others no longer pass the keys on to the folder behind them, which nobody sees: Enter could give the
  window that folder's name, and Delete or Ctrl+V could work on its files.

### Command Prompt
- **Larger text**: Ctrl and the wheel, or Ctrl++ and Ctrl+-; Ctrl+0 puts it back. Vista's own font grows through its real sizes and then by whole
  multiples, so it stays sharp. The window grows with it and stays on the monitor, and the next windows open with the same size.
  The GTK version, used where libvterm is missing, has the same keys and grows by whole multiples.

### Heroic Games Launcher
- **Wayhorn Aero and Wayhorn Aero Dark for Heroic** (*Install Themes > The Wayhorn look for other programs*, or `tools/app-themes.sh heroic [light|dark]`):
  Vista's glass, buttons and scroll bars, covers under glass; the dark one is black glass. Both are then in Heroic's Settings > General. Undo puts
  your own theme back.
- Install Themes: a long list of installed themes no longer runs under the buttons.

### Media Center on slower computers
- **Smooth menus**: on a Ryzen 5 3500U laptop a picture of the start page takes 10 ms instead of 21, so it reaches the screen's 60 a second (it was about
  40). The moving background is made by a thread of its own, and when nobody touches anything the drawing slows down by itself.
- **Films play at their full rate**: on the same laptop a 1080p film at 30 pictures a second showed only 19. They are converted in their own thread, with
  mpv's fast settings and no larger than the screen. A paused film uses 5% of a core instead of 78%.

### Run and About Windows
- **Run (Win+R) is Wayhorn's own now**, after Vista's: the last 26 commands in the list, suggestions while you type (old commands, files after
  a `/`, the commands of the PATH), Browse..., and "Windows cannot find..." when there is nothing by that name. It runs what the Start menu's
  search runs: `services.msc`, a folder, a web address, a command in a Command Prompt. Your ExecBin list is taken over.
- **About Wayhorn (`winver`) has Vista's box** under the banner of your own copy. Run `tools/setup-assets.sh` again for the two pictures.
- **Qt 6, KF6 and cmake are no longer needed.** ExecBin, Linver and two libraries that nothing used are gone from the repository, and with them
  `tools/build-extras.sh`; the Run box works on NixOS too.
- In the dark mode the text cursor of the small text boxes can be seen.

### Logon and lock screen
- **The logon screen (greetd) is Vista's**, measured on the real one: the picture in its glass frame, the password box with the blue arrow,
  "Welcome" with the turning circle, the message page, the red power button with its Restart / Shut Down menu, ease of access and the keyboard
  layout. With several users, the list of small pictures and "Switch User". Tab, the arrows and Enter work everywhere; Ctrl+A and Ctrl+U too.
- Each user's own picture is shown: a session leaves a copy in `/var/lib/wayhorn/faces`, because the logon screen may not read the homes.
- **The frame, the arrow and the buttons of the logon and lock screens, and the Recycle Bin, now come from your own Vista disc**: on a new installation they were
  missing. Run `tools/setup-assets.sh` again to get them.
- The background is chosen and stretched as Vista does, on each monitor by itself.
- **Other desktops can be started from it too** (dwm, Sway, Plasma...): with more than one installed, "Desktop: ..." at the bottom left opens the list, and
  each user's last choice is remembered. X11 desktops need `startx` (package xinit). With Wayhorn alone nothing is shown.
- `tools/setup-greetd.sh` on OpenRC ends a Plymouth boot splash before the logon screen starts; the two could fight over the screen.
- **Longhorn Aero (4074) looks as it did with its desktop compositor on**: a glass taskbar, Start button and Sidebar, white glass, and the build's own
  small caption buttons (they are in the theme file). Run `tools/setup-longhorn.sh` again with the 4074 image and choose the theme again.

- Fixed: in Firefox a button whose tooltip was showing took two clicks, its Close button above all: our compositor closed the tooltip and Firefox
  took that for the click. With Geckium and a maximized window the screen's corner is Close too, as with every other window.
- Explorer: **Open this folder as root**, with a right click on a folder or on the empty space inside one. It asks for your password and opens a window
  with a shield in the address bar and "Administrator:" in its title. Its settings and Recycle Bin are root's own, so nothing in your home changes owner.
- Fixed: on some systems (seen on Alpine) an administrator's password was only passed on long after it was typed.
- Fixed: the Welcome Center could take the name of a folder or a drive on the taskbar.
- Fixed on NixOS: nothing that asks for the administrator's password worked on 26.11 (it no longer sets `pkexec` up by itself), and the logon
  screen did not offer the system's other desktops.
- Fixed: where libvterm is missing (Alpine as `wayhorn-doctor` set it up), a command given to Run opened an empty Command Prompt and never ran. Both
  stand-ins for the native Command Prompt know `--run` now, and `wayhorn-doctor` asks for libvterm instead of GTK 4 and VTE.
- The Command Prompt's title is "Command Prompt", as when Vista opens it from the Start menu, no longer the path of `cmd.exe`.
- Fixed: with Plex and Beta 1's theme the Start button showed Windows XP's coloured flag instead of the build's own, unless you had our private
  pictures. `tools/setup-longhorn.sh` now takes both flags from your ISO: run it again to get them.
- **A fan-made logon screen for Longhorn Aero**: `tools/longhorn-logon.py` takes the background, glass window and flag from a logon screen made for
  Windows XP after build 4074's (such as RaulWindows' "Longhorn 4074 R3 Logon UI"), or puts another picture behind it. `--undo` brings back the
  build's own.
- **"Logging off..." and "Shutting down..." follow the Longhorn theme too**, instead of always showing Vista's screen.
- **With a Longhorn theme they are that build's**: the blue panel of 4029, the grey one of 4053 and 4074, the XP-style page of 5048, the blue page with
  the large flag of 5112 and 5259. The logon screen follows the theme of whoever logged on last. Import the build again (`tools/setup-longhorn.sh`) to get
  the pictures. The word `vista` in `~/.config/wayhorn/logon` keeps Vista's screens with every theme.

### Firefox with Geckium
- Firefox with **Geckium** or the AeroGlass theme draws its own Vista or XP title bar: it no longer gets a second frame around it, and keeps the glass
  blur and the shadow. Its other windows (Library, dialogs) have Wayhorn's frame. A `framed` rule in `wm-rules` puts the frame back.

### Icon set
- **The icons no longer have to be the theme's.** Personalization > Change desktop icons has an "Icon set" list: the theme's
  own, Windows Vista's, or those of any Longhorn build or pre-release Vista you have imported. The choice holds for every theme, dark
  mode included, on the desktop, in the Start menu, Explorer and Control Panel (`~/.config/wayhorn/icon-set`).
- Desktop Icon Settings shows the full Recycle Bin as full.

### Pictures from your disc
- **A new installation gets every picture now** (Internet Explorer 9's still need its installer): nothing has to be copied from another computer any more. The toolbars of Mail and Device Manager, Media
  Player's round buttons, the logos and the console font are put together from the pieces on your disc (`tools/compose-assets.py`); the vector skins of
  the Start menu, taskbar, clock and volume are downloaded from the free vistathemeplasma project, whose authors drew them.
- **About 150 more pictures are taken from your own Vista disc**: the caption buttons, the glass reflection, the Event Viewer's and DVD Maker's
  icons, the logon screen saver's flare, the stationery of Mail and others.
- Icons that had lost their white parts or were cut badly (Event Viewer, DVD Maker, Personalization, the large Command Prompt icon) are right.
  Run `tools/setup-assets.sh` again to get them.

### Old computers
- **Much less work for the graphics card, on every computer.** The compositor finds the solid parts of a window by itself and no longer draws
  and blurs what lies under them. Dragging one of three glass windows on a Core i3-330M (2010): from 61 ms a frame to 15. The picture is the same.
- **The graphics of the first Core i3 and i5 get the full Aero look**: blur, window animations and Flip 3D, which now draws with OpenGL ES 2 too.
- Flip 3D is lighter: no invisible blur behind it, and a window is only photographed again when something in it changed.
- Other **graphics cards without OpenGL ES 3** get the light look by themselves: glass without blur and no window animations.
  `performance=full` in `~/.config/wayhorn/compositor` turns them on.

### Sidebar
- **The Clock gadget has all eight of Vista's faces**, and its options are Vista's own page: the face with *1 of 8*, a name written on the
  dial, a time zone (type a city's first letters in the list) and the second hand. Run `tools/setup-assets.sh` again for the new pictures.
- **Less work for the graphics card**: the Sidebar, the Start menu and the flyouts tell the compositor only which pixels changed. With the
  second hand on, about 3,000 pixels a second are redrawn instead of 63,000.

### Touchpad
- **Three fingers move the window** under the pointer, anywhere on it, without pressing the touchpad. Snapping, shaking and pulling a maximized
  window down work as with the mouse. The swipes for workspaces, Flip 3D and the desktop now take **four fingers**; *Wayhorn Settings* gives
  them back to three.
- *Win+Enter* and programs that need a terminal open the Command Prompt when neither `$TERMINAL` nor kitty is installed.
- Tap-and-drag goes on when the finger leaves the touchpad for a moment, and the touchpad can have its own pointer speed.

### Media Player
- **YouTube Music** plays again on computers where your own yt-dlp configuration, or the browser's login, stops yt-dlp from finding the songs:
  it tries once more without them.

### Shut Down Windows
- **Alt+F4 on the desktop** opens "Shut Down Windows" under the banner of your own copy, or of the Longhorn build whose theme you use.

### Whole Windows Vista themes
- **Themes made for the Longhorn builds** work too, such as Protoplex from longhorn.ms: they bring their own taskbar, Start button, Sidebar, icons,
  banner and logon screen. A package inside a package is opened; a self-extracting `.exe` is only read as an archive.
  The taskbar, the Start button, the Sidebar and its clock come from the package's `imageres.dll`, as build 3718 did, so greenPlex is green all over.
- **Longhorn wallpapers:** Desktop Background has a "Longhorn" group with the wallpapers of the builds whose discs you have
  (`tools/longhorn-wallpapers.py`, also run by `tools/setup-longhorn.sh`; each picture once, `--larger` for big monitors). The list's scroll bar can be dragged and clicked, not only the wheel.
- **Build 4066 (Server):** `tools/setup-longhorn.sh` reads its disc too: its own Slate, banner ("Windows .NET Standard Server"), icons and wallpaper.
- **Plymouth at shut down:** `sudo tools/plymouth-exit.sh` makes a script theme such as PlymouthVista show the exit screen of your Longhorn
  theme instead of Vista's (`--undo` takes it out).
- **Photo Booth** tries again, smaller and in another format, when a webcam refuses the first command, and leaves out the pictures damaged on the way (a busy USB hub); `wayhorn-photobooth --check` tells what each camera does, in numbers.
- Geckium in a profile of its own (`--name geckium`) is recognized: no second window frame.
- *Install Themes* takes a downloaded **Windows Vista theme** (.zip, .rar, .7z or its folder), not only its `.msstyles`: the caption
  buttons over the glass, controls and menus, Explorer's toolbar, details pane and drives' bars, Control Panel's pane, the Welcome Center, a Sidebar
  Styler skin, the glass colour and the wallpaper, each if the package has it. A theme that keeps Vista's default glass colour gets one that
  matches its pictures. A package with variants gives one theme each. The theme then is in *Personalization > Theme* under its own name.
  Tried with eight packages. A `.rar` needs `bsdtar`, `unrar` or `unar` where 7-Zip comes without RAR. Also `tools/vista-theme.py`. Nothing in the package is run. Logon screens (`.logonvista`), icon packs and `.exe` installers are not read.
- They bring their **Start orb** too, and Explorer's toolbar and details pane change colour with the folder (documents, music, pictures) in the
  themes that were made so. Import a theme again to get both.
- A Start orb of your own (*Taskbar and Start Menu Properties*) now belongs to the theme: *Save theme* remembers it, the other themes show
  theirs, and the *Unsaved Theme* gives it back.

### A background for each monitor
- In Desktop Background, right-click a picture or video: "Set for monitor 1", "Set for monitor 2"... Each has its own position, and the
  numbers on the pictures say where they show. A plain click is still for every monitor. A slide show runs on the monitors without a
  picture of their own. Themes keep the choice, and a monitor that is plugged in again finds its own.

### Live wallpaper
- A video wallpaper stays on the graphics card from the decoder to the screen: a 4K AV1 clip on two monitors went from 60% of a processor
  core to 5%. Needs GStreamer's `va` plugin (Gentoo: `media-libs/gst-plugins-bad` with `USE=vaapi`) and *Fill* or *Stretch*; without them,
  or if the card refuses, it works as before.

### Disk Management
- **Disk Management** (`wayhorn-diskmgmt`; Start menu): Vista's console, with the volume list, the disks drawn as bars, the *New Simple
  Volume* wizard, Format, Shrink, Extend, volume labels, active partition and Initialize Disk, for ext2/3/4, XFS, Btrfs, NTFS, exFAT,
  FAT32 and swap, as far as their programs are installed.
- **GParted's way of working:** what you do is put in a queue and shown at once, and nothing is written until *Apply*. *Resize/Move* has a
  bar to drag, partitions can be moved with their files, checked for errors and given another type, and there is a log of every command.
- Looking needs no password; applying asks for it. A volume in use cannot be deleted, formatted, moved or shrunk. **Have a backup before you
  move or resize.** LVM, RAID and encrypted volumes are shown, but not resized.

### Build 5259, and a dark qBittorrent
- **Windows Vista (5259)** (*Personalization > Theme*, Aero Themes): the Aero of November 2005, from your own disc image with *Install
  Themes* or `tools/setup-longhorn.sh`. Its caption buttons, Start button, taskbar and Start menu as the build draws them over glass, with
  the black Lock and the red Shut Down, its icons, the 2005 banner in About, and the mountain lake and the fish taking turns.
- **Wayhorn Dark for qBittorrent 5** (*Install Themes > The Wayhorn look for other programs*, or `tools/app-themes.sh qbittorrent`):
  Vista's black glass; Undo brings back the theme you had.
- **Icons:** *Install Themes*, *Gadget Maker* and *About Wayhorn* have icons of their own, drawn for Wayhorn. Personalization, Task Manager,
  Device Manager, Volume Mixer, System Properties, Date and Time, Windows Firewall and the other Control Panel boxes show Vista's icon on the
  taskbar, in Alt+Tab and in their caption instead of a generic one; with a Longhorn theme, that build's icon where it has one.

### Install Themes, and boxes in Vista's look
- **Install Themes** (`wayhorn-themes`; Start menu, or *Personalization > Theme > Install themes...*): a wizard for the themes that
  come from your own files. Choose a Longhorn disc image (4029, 4053, 4074, 5048, 5112), the AeroVG folder or a `.msstyles` file; it
  says first which tools are missing, shows what it is doing, can be cancelled, and opens the Theme page at the end. It also puts the
  Wayhorn look on YouTube Music and GIMP, and takes it off. `tools/install.sh` installs the scripts it runs; the scripts still work alone.
- **`wayhorn-dialog`**: messages, questions, text boxes, the Color box and Open / Save As (Explorer's own) in the look of the theme
  in force, in every Wayhorn program that used zenity's GTK ones. It takes zenity's options, so scripts can use it too; what it does
  not know (`--list`, `--text-info`) it passes on to zenity.
- **About boxes** of Task Manager, Services and Device Manager after Vista's own; in a Longhorn theme with the banner of its build.

### AeroVG, build 5048 and themes for other programs
- **Explorer: one click on a file's name no longer starts renaming it**: only a click on the name of a file that was already selected
  does, as in Vista.
- **Longhorn (5048) now follows the real build**, compared with it in a virtual machine: Explorer has the silver header (Back and Forward
  in their pill, the address, "Type to Search"), the folder's name in the caption, the line of menus and the line of tasks in the
  colour of what the folder holds (steel for Computer, indigo for documents, blue for music, dark blue for pictures), the details in
  the same colour at the bottom, the Folders column beside them, green and red space bars. The Start menu has 32 px pictures, the All
  Programs arrow on the left, the plain search box, All Programs inside the menu, Log Off and Shut Down. That build has no Sidebar: Vista's is kept. Import the
  style again with `tools/setup-longhorn.sh` to get these pictures; without them the theme looks as before.
- **AeroVG**: with your own copy of Vishal Gupta's "AeroVG Theme for Windows Vista", `tools/setup-aerovg.sh <folder>` adds it to
  Personalization > Theme: glass that is clear instead of blurred, with thin dark and light lines, a black "Start" button, a clear
  taskbar and Start menu, and Explorer with a blue curtain that holds the command bar and the details of what is selected.
- **Longhorn (5048)**: `tools/setup-longhorn.sh` also reads build 5048 (April 2005): the silver taskbar and the navy "start" button,
  as in the screenshots of 5054, three days younger. With Beta 1 imported too, the theme uses its grass wallpaper, as 5054 did.
- A visual style with a light taskbar gets dark words on it.
- **YouTube Music and GIMP 3** in Vista's and Frutiger Aero's look: `tools/app-themes.sh ytmusic|gimp|all`, and `--undo` to go back.
  GIMP's panels stay where they are (PhotoGimp's layout too).

### Start menu search and account picture
- The search box also runs commands, as Vista's did: `linver`, `btop`, `ping -c 3 gentoo.org`, a path, a web address, or a Windows name
  (`services.msc`, `appwiz.cpl`, `cmd`...). Below the programs, "Commands" lists what in the PATH begins with the letters typed.
  A program without windows opens in a Command Prompt, which waits for Enter when it was over at once (`wayhorn-cmd --run "command"`).
- Enter pressed right after the last letter runs what is typed, never the row of the moment before.
- Another account picture in one click: on the picture of the Start menu, or Personalization > Change account picture
  (`wayhorn-explorer --userpicture`). The Start menu shows it the next time it opens. A photo that is not square keeps its middle instead of
  being squeezed.

### Performance Information and Tools
- **Performance Information and Tools** (`wayhorn-explorer --performance`; Control Panel, System and Games open it): Vista's
  page with the subscores of the processor, memory, graphics, gaming graphics and hard disk, and the base score, the lowest of them.
  "New hardware detected" when the processor, the memory or the graphics card changed since. *View and print details* has what was
  measured and the computer's parts; *Advanced tools* opens the Event Viewer, Task Manager, Device Manager and Disk Cleanup.
- **`wayhorn-winsat`** measures it, in about 15 seconds ("Rating this computer ..."; `--text` for the terminal). The scale is Vista's,
  1.0 to 5.9; Microsoft never published its tables, so the scores are an estimate. The disk is only read. The result is in
  `~/.local/share/wayhorn/winsat`.
- **System** and **Games** show the rating instead of "Unrated".
- **System**, *Windows activation*: a "Genuine Penguin" sticker in the Frutiger Aero manner, drawn for Wayhorn. Click it.

### Wayhorn Calendar
- **`wayhorn-calendar`**, after Windows Calendar: day, work week, week and month views, several coloured calendars, tasks with
  priority and due date, search, copy and paste, printing (to a printer or a PDF). Double-click an empty hour for a new
  appointment, drag it to move it, drag its edges to change its length.
- **Recurring appointments**: simple ones, or *Advanced* (every N, until, some days, "the second Tuesday"). A change asks whether
  it is for the series or for that occurrence. Time zones and daylight saving time are respected.
- **iCalendar files** (`.ics`): what it saves, in `~/.local/share/wayhorn/calendar`, and what it imports and exports. It opens
  `.ics` files and `webcal:` links.
- **Subscribe** to a calendar on the web (updated every 15 minutes to every week, read-only) and **publish** one to a WebDAV
  server or a file. The password in an address is never shown, nor put in the e-mail that announces the calendar.
- **Reminders** also when the calendar is closed: `wayhorn-notifyd` opens the Reminder window (Dismiss, Snooze, View Item).
- Not there: calendar groups, Windows Contacts, two-way CalDAV synchronization.

### Frutiger Aero
- **A theme of Wayhorn's own**, *Personalization > Theme > Frutiger Aero*: a meadow with wind turbines and bubbles, aqua glass. Nothing
  comes from Windows media: the pictures are drawn by the code (`shell/frutiger.h`) while Wayhorn is built.
- **Four wallpapers** at 3840x2160 in *Desktop Background*: meadow, lagoon, aurora, morning dew.
- **The Frutiger Aero screen saver**: the same four landscapes, moving.
- **System Properties** in the Longhorn themes has a "Genuine Longhorn" sticker in the colours of its build. Click it too.

### Theme page
- **Personalization > Theme is a page with every theme in it**, after Windows 7's idea in Vista's look: *My Themes*, *Aero Themes*,
  *Longhorn Themes*, *Basic and Classic*, each with its wallpaper and its glass colour. One click changes to it. Below are the
  background, window colour, sounds and screen saver in force, each a link to its page.
- **Unsaved Theme**: settings that are no saved theme are kept when you pick another one, so one click brings them back; *Save theme*
  gives them a name. Right-click one of your themes to delete it.
- A theme also keeps the *Advanced Glass Settings* now, and picking one of Wayhorn's leaves the screen saver's waiting time alone.
- **Windows Vista Basic** is in the list. The page is the same in every theme, Classic and
  Longhorn too: the old Theme Settings dialog is gone.

### Copy, move and delete
- **The progress box is Vista's own**, compared with the real one side by side: its measures, its texts ("*1,204* items (*96.3 MB*)", From, To, time remaining,
  speed, items remaining), *More/Less information*, the glowing green bar, and the animations of copying, moving, recycling,
  and deleting, played from the vector films in your Windows image. Run `tools/setup-assets.sh` again, or only
  `tools/extract-copy-anim.sh`, to get them; without them the box has a plain header.
- The box can be minimized, deleting counts what is left and can be cancelled, and it takes an imported style's progress bar.

### Slide shows
- **Several pictures as the desktop background**: in *Desktop Background* tick the corner of the pictures you want (or Ctrl+click), then
  choose how often they change, from 10 seconds to a day, and *Shuffle*. One picture fades into the next.
- **Your own folders**: *Location* > *Add a folder...* keeps a folder of yours in the list; the × beside it takes it out of the list (the
  folder is not touched). They are in `~/.config/wayhorn/wallpaper-folders`.
- **A whole folder as the slide show**: *Select all*. Pictures you add to the folder later join in by themselves, and those you delete leave.
  *Clear all* goes back to one picture.
- **Next Desktop Background** in the desktop's right-click menu.
- **Themes** keep the slide show, and show it as a fan of photographs. *Frutiger Aero* now goes through its four landscapes.

### Taskbar
- **Jump lists**, Windows 7's idea as one of Vista's menus: right-click a program's button or its Quick Launch icon for its pinned
  files, its recent files, its own tasks ("New Private Window") and a new instance. The pin at the right end of a file keeps it in
  the list. Restore, Minimize and Maximize are under *Window*. Pins are in `~/.config/wayhorn/jumplists`.
- **Progress on the buttons**: they fill with green while Explorer copies, extracts or burns, and for Media Player, DVD Maker and
  Disk Cleanup; also for other programs that send Unity's `LauncherEntry` signal.
- **Win+1 ... 9** open or bring back the programs of the bar: those of Quick Launch first, then the other running ones. Pressed
  again it minimizes the window, or goes to the program's next one. **The workspaces moved to Ctrl+Win+1 ... 9**; to have them on
  Win+1 ... 9 again, turn off *Window Manager > Win+1 to 9 Opens Programs* in the taskbar's menu.
- Files opened from Explorer are now in *Recent Items*. The two "Store and display a list of recently opened ..." boxes of the
  Taskbar and Start Menu Properties work: they did nothing before.

### Always on top, and the battery
- **Always on top:** a window's menu (right click on its title bar, or Mod+Space) has "Always on Top", also Mod+Ctrl+T: the
  window stays over the others, a fullscreen game or film included. Task Manager's own option works now, and is remembered.
- **Low battery warning:** at 20 % and again at 10 % a balloon says how much is left, for how long, and what to do, in Vista's words.
- **The battery's window:** a click on the battery in the notification area opens Vista's: what is left, the power plans and More
  power options. Two things of today are with them: "Manually block sleep and screen locking" (until it is taken off or the next log
  on) and which programs are blocking sleep now. A right click has Power Options and Windows Mobility Center.
- Power plans go through TLP's own daemon (`tlp-pd`) when it runs, without a password.

### Fixes
- **Icons on the desktop no longer lie on top of each other**: one dropped on another goes to the nearest free place. *Align to Grid* and *Auto Arrange* work: the first (now on for a new user, as in Vista) keeps icons on the grid wherever they come from, the second closes the gaps and dragging an icon changes the order. Another icon size keeps every icon's row and column
- Dark mode: the arrows and check marks in the menus of the desktop and of Media Player, and the arrows in Event Viewer, were black on black
- **Dark mode and dark themes:** the *File name* box of Open and Save, a name being changed and build 4074's *Filter by* box were white with white words in them.
- **A key held down repeats** in Explorer and its Open and Save windows (Backspace, the arrows and letters in *File name*, the search box, a rename, the list), and in the text boxes of
  Photo Gallery, DVD Maker, Help, Gadget Maker and Event Viewer. Before, it counted once.
- **Super+Enter:** only a terminal that ends with an error within 5 seconds (it was 10) counts as one that cannot start. Closing `foot` soon after a command that failed no longer replaces it with the Command Prompt until log off.
- **`bash setup.sh`** stopped at once with a syntax error; `./setup.sh` was not affected.
- **Windows+Enter** opens the Command Prompt when your terminal cannot start: kitty needs a newer OpenGL than old graphics have, and nothing opened.
- Explorer: *Send to > Compressed folder*, *Edit* on a picture and *Eject* failed on names with an apostrophe, and a name made on purpose could have
  run a command.
- **Windows with the plain icon**: many programs' windows are not called as their icon is (YouTube Music). The icon now comes from the program's
  launcher, on the title bar, the taskbar and Alt+Tab; a window without one (Wine, some games) shows the icon it brings itself.
- Memento in Aero is called Wayhorn Memento and has its own icon, so it is told from the GTK Memento.
- Wayhorn in a window of another session (`tools/dev-run.sh`) stayed black: that window cannot turn variable refresh off, and every picture was
  thrown away because of it.
- Notepad: opening *Print* wrote past the end of a small table in memory; it could have closed the program.
- Media Center: opening Live TV while the list of channels was still arriving used memory already given back; it could have closed the
  program.
- Photo Gallery no longer closes by itself. While it was busy (a big picture, for example) and the mouse kept moving, the compositor cut it
  off after half a second. This could happen to any program; all of them now get far more time. The gallery also draws no more often than
  the screen shows.
- Snipping Tool: the menus of *New* and *Pen* closed as soon as the mouse button was released, and a window under a pointer that had not
  moved could not be clicked.
- Alpine: `wayhorn-doctor` took BusyBox's small `lsblk`, `mkfs.vfat` and `lspci` for the real ones, so Disk Management stayed empty.
  It installs the real ones now.
- **Slow computers: the desktop icons were hidden behind the wallpaper** when it was the last to appear. Where the `Desktop` folder is missing
  (a bare Void or Alpine) it is made at log on.
- Void and other systems with runit: the logon screen no longer gives way to the text login when `elogind` starts a moment after `greetd`.
- `wayhorn-doctor` asks for the 3D driver of the graphics card too (`mesa-dri` on Void, `mesa-dri-gallium` on Alpine).
- Dark mode: the text of the balloons was dark on black.
- Dark mode: the volume window was still white.
- **A window's dialogs stay above it:** clicking the main window no longer hides its open box behind it.
- Services and Event Viewer: the entries after a separator were unevenly spaced in the menus.
- Help and Support in dark mode had dark text on black; build 5048's System Properties has the sticker as well.
- Dark mode: the taskbar menus' highlighted item was light text on pale glass, and their arrows were hard to see.
- Dark mode: the scroll bars were white in the programs that draw their own.
- Dark mode: the pictures of the Personalization page had white squares around them.
- A long scroll bar thumb had no bottom edge.
- An empty little window frame showed in the top left corner while a file was deleted from the desktop.
- Programs ended by the end of the session could stay behind and fill the memory: they all quit now.
- Longhorn themes: the taskbar's and tray's menus have their own frame, lines and highlight. Those builds number the menu's
  parts differently, so Beta 1's menus were drawn with a huge arrow; import the styles again (`tools/setup-longhorn.sh`)
  for the right look, until then the menus are Vista's
- The description under the choice in the Shut Down window (Alt+F4) can be read in the dark mode: it was black on black.
- Dark mode: the names under the desktop icons were black; they are white again.
- The desktop's *Sort By* left the first four or five files where they were unless all five system icons were shown, sorted launchers by a wrong type,
  and put names with a capital before all the others.

## 0.5.0 (2026-12-30)

What it brings: Windows Mobility Center, Event Viewer, Services and Disk Cleanup as native programs, the
rest of Wayhorn Settings, visual styles that dress every program's controls, and build 4074's Longhorn themes (Slate,
Jade and Aero) with their taskbar, Start menu, Sidebar and Explorer.

### Windows Mobility Center
- **Windows Mobility Center** (`wayhorn-mblctr`, Start menu: Accessories), native, as Vista's mblctr.exe: the tiles
  on the window's glass, four to a row (146 x 119 as in the VM), each with its icon (a button that opens the settings
  behind it), its state, its control and its name under a rule, and the help button below. Brightness (the backlight,
  when there is one), Volume (with Mute), Battery Status (batmeter.dll's levels and texts, the power plan from Power
  Options), Wireless Network (NetworkManager's radio or rfkill, the signal in the icon's bars), External Display
  (Connect display opens Display Settings) and Presentation Settings. A tile whose hardware is missing is left out, as
  in Vista; Sync Center and Screen Orientation are left out on Linux. Sliders by mouse, wheel or keys; Tab, Enter,
  Space and the tiles' Alt mnemonics.
- Presenting (`~/.config/wayhorn/presentation`): the compositor then runs no screen saver, lock, screen off or sleep.
- `wayhorn-volumectl get` / `set <0-100>` and `wayhorn-brightness get` / `set <1-100>`; `wayhorn-explorer --power-plan
  <id>` activates a Power Options plan without a window.

### Wayhorn Settings
- A **Touchpad and touchscreen** section: tap to click, tap and drag, scrolling that moves the content with the
  fingers, the touchpad ignored while typing, scrolling with two fingers or the touchpad's edge, the three- and
  four-finger swipes, the touchscreen as a mouse (`~/.config/wayhorn/input`, read again by the compositor at once;
  pointer speed and the rest stay in Mouse Properties). A **Keys** section opens the commands of the volume,
  brightness and player keys (`~/.config/wayhorn/keys`) in Notepad, written the first time with every key as a
  comment. The page scrolls when the window is shorter than it.

### Event Viewer
- **Event Viewer** (`wayhorn-eventvwr`, Start menu: System Tools), native, as Vista's eventvwr.msc: the MMC frame
  (menus, toolbar with Back / Forward / Up, the console tree, the Actions pane with its collapsible sections and View /
  Help / Copy submenus), the Overview and Summary page (the Summary of Administrative Events with Last hour / 24
  hours / 7 days / Total, each type expanding into its sources; Recently Viewed Nodes; Log Summary), Custom Views >
  Administrative Events, Windows Logs (Application, Security with Audit Success / Failure, Setup, System) and
  Applications and Services Logs (the kernel and every other text log in /var/log), a folder's list of logs, the
  events list (sortable) with the preview pane (General, Details in Friendly and XML View), Event Properties with its
  up / down arrows, Filter Current Log (time, levels, sources, user) with Vista's "Filtered:" bar, Find, the log's
  Properties, Save Events As (tab-delimited text or CSV), Save Selected Events, Copy, and Open Saved Log (a text log
  or a `journalctl -o json` export, under Saved Logs).
- It reads journald (`journalctl -o json`) where it runs, otherwise the syslog files (sysklogd, rsyslog,
  syslog-ng, metalog, busybox, socklog) with their rotated and compressed copies, the newest 150,000 events a log;
  Setup is the package manager's log (Portage's emerge.log, pacman, dpkg, dnf). Syslog files carry no level: it is
  read from the message's words, and a Security line is an Audit Failure when it says so. As Vista asks to elevate
  before Event Viewer opens, the UAC comes first, for the logs only root may read; without it Event Viewer shows what
  the user may read. Its pictures come from eventvwr.exe and user32.dll (the error and warning levels) and from the
  VM's screenshots (the tree's and the Actions' icons, cut on white).
- Closing a dialog with the keyboard on it gives the keyboard back to the window under it (its owner), as Windows
  does: before, no window had it until a click.

### Services
- **Services** (`wayhorn-services`, Start menu: System Tools), native, as Vista's services.msc: the MMC frame (menus,
  toolbar, the "Services (Local)" tree and blue band, the Extended view's Start/Stop/Restart links and description,
  the Extended and Standard tabs, a status bar), the list (Name, Description, Status, Startup Type, Log On As,
  sortable), the right-click and Action menus, and each service's Properties (General with the startup type and
  Start/Stop, Log On, Dependencies both ways) and the "Service Control" progress box. It reads OpenRC (the init
  scripts, the runlevels, the dependency tree; on Gentoo the packages' descriptions) or systemd; starting, stopping
  and changing the startup type go through `rc-service`/`rc-update` or `systemctl`, as root after the UAC, which
  Vista also asks for to open Services. Its pictures come from filemgmt.dll and mmc.exe (the new `bmp32` kind of
  `tools/assets-map.txt` keeps their alpha).

### Disk Cleanup
- **Disk Cleanup** (`wayhorn-cleanmgr`, Start menu: System Tools), native, as Vista's cleanmgr.exe: its options box (My
  files only / Files from all users on this computer, which asks through Wayhorn's UAC with pkexec as Vista elevates),
  the drive selection when the categories lie on more than one file system, Calculating..., the Disk Cleanup page with
  the categories, their sizes and descriptions, View Files, and (all users) More Options with Programs and Features;
  then "Are you sure you want to permanently delete these files?" and the cleaning box. Laid out from cleanmgr.exe's own
  dialog templates and checked against the real one. What it cleans, under Vista's names: Downloaded Program Files
  (pip, npm, Cargo, Go, the AUR helpers; with all users also Portage, pacman, APT, DNF, XBPS, zypper and apk's caches),
  Temporary Internet Files (the browsers' caches), Recycle Bin, Temporary files (/tmp and /var/tmp, untouched for a week;
  never the services' private folders or the display's sockets), Thumbnails, error reports, and with all users the
  system's memory dumps (systemd-coredump, /var/crash) and rotated logs (the live ones are never touched). Only the
  chosen drive: it does not cross into other file systems. Its icons come from your cleanmgr.exe
  (tools/assets-map.txt); the categories' icons are manual.

### Visual styles
- An imported visual style (`tools/msstyles-import.py`) now dresses the controls of every Wayhorn program, not only the
  window frames, the taskbar and the menus: push buttons, check boxes, radio buttons, drop-downs, list and edit frames,
  scroll bars, tabs and their pages, group boxes, command links (Default Programs, the "not responding" dialog), progress
  bars (copying, burning), column headers (Explorer, Task Manager) with the style's sort arrow, the selection of lists and of
  the Folders tree, the tree's arrows and trackbars. The importer takes 32 control parts from the style's own properties
  (the 96 dpi picture, its symbol, margins and states). Dark mode keeps its own look; Media Player keeps its own skin.
  Re-import a style you imported before (`tools/msstyles-import.py <file.msstyles> <name>`) to get its controls.
- The importer also reads Longhorn styles, which keep their pictures as bitmaps rather than PNGs, and only the normal-size
  variant of a style (Longhorn's carry three, for large and extra-large fonts); `tools/msstyles-dump.py` no longer stops
  on their lists of numbers.
- It reads the styles of other Longhorn builds too (Plex of 4029, Slate of 4053, Aero of 5112): pictures of 2, 16 and 256
  colours, magenta as transparent in 32-bit pictures, and the normal variant whatever its name.

### Longhorn themes
Measured against builds 4029, 4074 and 5112 in VMs.
- **The builds' own icons:** `tools/setup-longhorn.sh` now also takes each build's shell icons (XP's in Plex, the newer ones
  in 4074 and Beta 1), and Explorer, the desktop, the Start menu's places and the Control Panel show them in that theme. What
  a build has no icon for keeps Vista's. Run the script again for themes you already have.
- **Control Panel:** "Pick a category" with its ten categories in Plex, Slate, Jade and Aero, and "Switch to Classic View";
  Beta 1 keeps the two-column page with its navy pane. The other pages have the build's light task pane with its blue links
  instead of Vista's green one.
- **System Properties** (`wayhorn-sysdm`, new): General with the build's monitor, Computer Name, Hardware and Advanced. The
  Longhorn themes open it for System, as those builds had no System page; in Vista's look, "Advanced system settings" and
  "Change settings" open it on their page.
- **About** (`wayhorn-winver`, new, Start menu: About Wayhorn): the banner of the theme's build over what this computer runs.
  With Vista's look it opens Linver when that is installed. The commands `linver` and `winver` are this program once
  installed, so Win+R shows the right one too; Linver itself is in `lib/wayhorn`, and starts with Vista's banner, not Windows 7's,
  if you never chose one.
- **Sharper wallpapers:** the builds' are 1600 x 1200 (Beta 1's 800 x 600). When `realesrgan-ncnn-vulkan` is installed the
  script also makes a copy up to 3840 pixels wide in `~/.local/share/wayhorn/longhorn/hd/`, and the themes use it.
- Beta 1's Start menu: the frame of the user picture sits around the picture again.
- **Three more builds**, each from your own media with `tools/setup-longhorn.sh`, which finds out which one it is given:
  Longhorn Plex (4029, the blue one, with the "longhorn milestone five" wallpaper), Longhorn Slate (4053, the first Slate,
  with the wheat field) and Longhorn Aero (Beta 1, build 5112: the dark taskbar and Start menu on Wayhorn's glass, with the
  grass).
- **Plex** has its own taskbar, Start button (the pale flag and the word "start"), window buttons and blue Sidebar with the
  big silver clock, and its Explorer: the blue header with Back and Forward (grey, blue, green under the mouse), the folder's
  name and path and the star, then the menus, a toolbar (Search, Folders, Up, Views, Details) and the slate band with the
  number of items. Personalization has the same header.
- **Beta 1** has its black Start button with the white flag and the word, green while the menu is open, and in the Start menu
  the search box, Lock and Shut Down along the bottom. It keeps Vista's Sidebar, as that build had none.
- The Longhorn bands count the items shown, so a search counts what it found.
- **Changing theme with windows open**: every open Wayhorn window now redraws in the new style at once; it used to keep the
  previous theme's header until the pointer moved over it. Theme Settings' preview stays inside its page, with the "Applied"
  message beside "Sample:". Appearance Settings' list of
  colour schemes scrolls, and shows every imported style instead of three.
- **Personalization > Theme** lists Longhorn Slate, Longhorn Jade and Longhorn Aero, with the build's leaves wallpaper,
  once `tools/setup-longhorn.sh <longhorn_4074.iso> [aero.msstyles]` has taken Slate, Jade and the wallpaper from your own
  media (and imported the "patched Aero" style if you have it) into your home. Slate and Jade have their opaque frames;
  Aero keeps Wayhorn's glass on the windows (its style has Jade's frames: in 4074 the glass came from the compositor).
  The theme preview shows the theme's own frame, and changing a theme's visual style restarts the shell so the taskbar
  and the Start menu follow. Any other Longhorn style imported with `tools/msstyles-import.py` gets the same shell.
- **Taskbar:** the green Start button with the Windows flag (80 x 30 at the bar's left edge; normal, hot, pressed, and
  pressed while the menu is open), unless you chose an orb of your own. Jade and Aero get Slate's taskbar and button, as
  the build shows them whatever the style. The flag is build 4074's own, cut from the VM with its shadow and drawn at its
  own size so it stays sharp; it is a hand-made asset (local-assets, manual), so `tools/setup-longhorn.sh` cannot make it
  and without it the button shows Wayhorn's Classic flag. Style pictures that have to shrink are now averaged rather than
  losing rows.
- **Start menu:** 380 x 545 right on the taskbar: the user pane with your picture and name on top, the pinned and recent
  programs on the left, All Programs with the style's arrow, the places on the right (bold for your folders and Computer,
  with their icons), the Log Off and Shut down buttons with an arrow for the other choices. The highlight and the text
  colours are the style's (orange in Slate, light blue in Jade, black text on the highlight); a style without a user
  pane (Jade) gets the build's 566 px menu with no header and 36 px places. All Programs opens as the build's cascade
  beside the menu (white, a grey rim, 22 px rows, your folders first, each opening its own cascade), on pointing as
  Customize Start Menu says, or on a click. Typing still searches.
- **Sidebar:** an opaque slate pane, always shown, running the whole height of the screen (the taskbar stops at its
  edge: the compositor gives the Sidebar its space first), with its lit left edge, the Search box at the top (it opens the
  Start menu, where typing searches), a small arrow at the top right for the gadget gallery, the build's rules between the
  tiles where your gadgets sit, and at the bottom the build's clock tile (a silver analog clock and "3:54 AM, Dec 24");
  while the Sidebar runs the taskbar shows no clock of its own. With Vista's look, or without the Sidebar, nothing changes.
- **Explorer:** a 52 px header (the style's round Back and Forward, the name of what is shown in bold with the path under
  it, each part a link, the search lens that opens the search box, the Favorites star that shows or hides the Favorite
  Links pane) and an 84 px blue-grey band with the File, Edit, View, Tools and Help menus, the buttons for what is selected
  and "N items in this folder" in big type. The header's text and lens take the style's caption colour (white on Slate,
  navy on Jade and on Aero's glass). Personalization gets the same header and the build's task pane (XP's: the style's
  gradient, the Tasks and See also groups with their heads and collapse buttons).
- **Explorer's Folders pane** in the Longhorn themes is the builds': a column of its own from the header down, beside the band,
  with its title and a close button; Plex's Folders button shows and hides it. In Slate, Jade and Aero the second column has
  the build's **Filter by** box over the Favorite Links: what you type there stays in the list, and the header's lens goes to it.

### Fixed, from opening every program in every theme
- **Dark mode:** Games, Memento and the network flyout were unreadable; Disk Cleanup, Services, Event Viewer, Mobility Center,
  System Properties and "not responding" are dark too; the Ease of Access pane is dimmed as the others.
- **Classic schemes:** some links of the Control Panel's left pane were white on white; Personalization and Ease of Access have
  the white pane of the other pages.
- **Longhorn themes:** Games and Memento had an empty strip under their bar, which now has the theme's colours; Ease of Access
  (and Beta 1's Personalization) had Vista's green pane.
- **Bluetooth Devices:** its buttons are inside the page.

### Faster
Measured with the programs of before and after in a headless compositor; what they draw is the same.
- **Live wallpapers:** the video is scaled to the monitors' size by the video hardware as it decodes (VA-API), not by the
  CPU for each frame, and drawn from the decoder's own frame without a copy. A 4K, 30 fps clip on a 3440x1440 and a
  1920x1080 monitor: 137 ms of CPU a second instead of 305. Without a hardware decoder it plays as before.
- **Explorer, Personalization and the Start menu** redraw for the pointer in much less time (Explorer's Computer 1.2 ms
  instead of 4.0, Personalization 2.4 instead of 7.9, the Start menu 1.3 instead of 2.0, Longhorn's 0.7 instead of 1.5):
  a large icon drawn small is scaled once and kept, the texts of a window are laid out once, a style's colours are read
  once, and Explorer's and Personalization's windows use their buffers again instead of making new ones. The kept
  texts and pictures serve every program that draws with `shell/ui.c`.

### Windows and the compositor
- The glass at the top of Explorer's and Personalization's windows is the caption where it holds no control, as in
  Windows: dragging the empty part of build 4074's header (the title, around it) moves the window, a double click
  maximizes or restores it. In Vista's layout the same goes for the few pixels between its glass controls.
- A small Wayland protocol of Wayhorn's, `wayhorn-glass-v1` (protocols/wayhorn-glass-v1.xml), lets a program tell the
  compositor how many pixels at the top of its window are glass, as Vista's DwmExtendFrameIntoClientArea, so the line
  around the client area runs under them. Explorer says it whenever it draws its glass row (32 px, or build 4074's 52 px
  header), 0 when a window has none; Personalization says it for its address row and 0 for its dialogs. Programs that
  do not use it keep the compositor's own rules (which also know the Longhorn header): on Aero with a Longhorn style the
  line no longer runs across the header.
- Opaque frames (Vista Basic, an imported style) fill what a program leaves transparent for Vista's glass, such as
  Explorer's address row, with the caption's own colour: it no longer shows the wallpaper through.
- Personalization's window resizes and maximizes, and so has its minimize and maximize buttons, as Vista's; its dialogs
  opened alone (`--page`) keep their size.
- The compositor no longer crashes when it quits (logging off, restarting): the window-capture protocol's listener is now
  removed before the display goes (wlroots asserted on it).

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
