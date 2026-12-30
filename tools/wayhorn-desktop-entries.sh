#!/bin/sh
# Create .desktop launchers and icons: the Vista apps and games that run under Wine (icons taken from each exe), and the
# recreated ones (Media Player, Photo Gallery, DVD Maker, Mail, Command Prompt, Explorer, IE9, Control Panel, ...).
#   usage: tools/wayhorn-desktop-entries.sh [WINEPREFIX]
# the Wine prefix was called vista-game before the project was renamed: keep using it if that is the one you have
# Exec= quotes a path only when it has a space: xdg-open's generic mode (any desktop it does not know, Wayhorn included)
# cannot read a quoted command, so a folder opened through it (inode/directory -> Explorer) opened nothing
xq() { case "$1" in *[[:space:]]*) printf '"%s"' "$1" ;; *) printf '%s' "$1" ;; esac; }
GAME_PFX_NAME=wayhorn-game; [ -d "$HOME/Games/wine-prefixes/vista-game" ] && [ ! -d "$HOME/Games/wine-prefixes/wayhorn-game" ] && GAME_PFX_NAME=vista-game
PFX="${1:-$HOME/Games/wine-prefixes/$GAME_PFX_NAME}"
case $PFX in /*) ;; *) PFX=$PWD/$PFX ;; esac   # it is written into the .desktop files: must be absolute
APPS_DIR="$HOME/Vista Apps"
GAMES_DIR="$HOME/Games/Microsoft Games (Wine)"
OUT="$HOME/.local/share/applications"
ICONS="$HOME/.local/share/icons/hicolor"
mkdir -p "$OUT"
rm -f "$OUT"/vista-*.desktop                      # the launchers from before the rename (they point at binaries that no longer exist)
T=$(mktemp -d)

# id|Name|exe|category|comment
LIST="paint|Paint|$APPS_DIR/Paint/mspaint.exe|Graphics;|Create and edit drawings
wordpad|WordPad|$APPS_DIR/WordPad/wordpad.exe|Office;|Create and edit text documents
calculator|Calculator|$APPS_DIR/Calculator/calc.exe|Utility;Calculator;|Perform calculations
stickynotes|Sticky Notes|$APPS_DIR/Sticky Notes/StikyNot.exe|Utility;|Keep short notes on the desktop
soundrecorder|Sound Recorder|$APPS_DIR/Sound Recorder/SoundRecorder.exe|AudioVideo;|Record sound
remotedesktop|Remote Desktop Connection|$APPS_DIR/Remote Desktop/mstsc.exe|Network;RemoteAccess;|Connect to another computer
minesweeper|Minesweeper|$GAMES_DIR/Minesweeper/MineSweeper.exe|Game;LogicGame;|Find the mines
chess|Chess Titans|$GAMES_DIR/Chess/Chess.exe|Game;BoardGame;|Play chess against the computer
mahjong|Mahjong Titans|$GAMES_DIR/Mahjong/Mahjong.exe|Game;BoardGame;|Match the tiles
purbleplace|Purble Place|$GAMES_DIR/Purble Place/PurblePlace.exe|Game;LogicGame;|Three games for all ages
solitaire|Solitaire|$GAMES_DIR/Solitaire/Solitaire.exe|Game;CardGame;|Klondike solitaire
freecell|FreeCell|$GAMES_DIR/FreeCell/FreeCell.exe|Game;CardGame;|FreeCell solitaire
hearts|Hearts|$GAMES_DIR/Hearts/Hearts.exe|Game;CardGame;|Play Hearts
spidersolitaire|Spider Solitaire|$GAMES_DIR/SpiderSolitaire/SpiderSolitaire.exe|Game;CardGame;|Spider solitaire
inkball|InkBall|$GAMES_DIR/inkball/inkball.exe|Game;LogicGame;|Guide the ball into the holes with ink
tinker|Tinker|$PFX/drive_c/Program Files (x86)/Microsoft Games/Tinker/Tinker.exe|Game;LogicGame;|Build machines to solve puzzles (Ultimate Extra)
holdem|Texas Hold'em|$PFX/drive_c/Program Files/Microsoft Games/HoldEm/HoldEm.exe|Game;CardGame;|Play poker (Ultimate Extra)"

echo "$LIST" | while IFS='|' read -r id name exe cat comment; do
	[ -f "$exe" ] || { echo "skip $name (no $exe)"; continue; }
	# the icon: the largest image of the exe's first icon group
	grp=""; case "$exe" in */MineSweeper.exe) grp="--name=110";; esac       # the game's own icon (the first group is the flower field file icon)
	rm -f "$T"/*; wrestool -x --type=14 $grp "$exe" -o "$T/g.ico" 2>/dev/null
	best=""
	if [ -s "$T/g.ico" ]; then
		icotool -x -o "$T" "$T/g.ico" 2>/dev/null
		best=$(ls "$T"/*.png 2>/dev/null | python3 -c "
import sys,re
fs=[l.strip() for l in sys.stdin]
def key(f):
    m=re.search(r'_(\d+)x(\d+)x(\d+)',f); return (int(m.group(1)),int(m.group(3))) if m else (0,0)
print(max(fs,key=key) if fs else '')")
	fi
	icon="wayhorn-$id"
	if [ -n "$best" ]; then
		sz=$(echo "$best" | sed -n 's/.*_\([0-9]*\)x[0-9]*x[0-9]*\.png/\1/p')
		mkdir -p "$ICONS/${sz}x${sz}/apps"; cp "$best" "$ICONS/${sz}x${sz}/apps/$icon.png"
	else icon="applications-other"; fi
	dir=$(dirname "$exe")
	cat > "$OUT/wayhorn-$id.desktop" <<EOT
[Desktop Entry]
Type=Application
Name=$name
Comment=$comment
Exec=env "WINEPREFIX=$PFX" WINEDEBUG=-all wine "$exe"
Path=$dir
Icon=$icon
Categories=$cat
StartupWMClass=$(basename "$exe" | tr 'A-Z' 'a-z')
Terminal=false
EOT
	echo "$name"
done
# the icons of the recreated apps whose extract script does not install one (local-assets/wayhorn/appicons/<id>_<size>.png:
# cmd.exe's, DVDMaker.exe's, WinMail.exe's, and Media Player's and Photo Gallery's too), as wayhorn-<id> in the icon theme
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
for f in "$ROOT"/local-assets/wayhorn/appicons/*_*.png; do
	[ -f "$f" ] || continue
	b=$(basename "$f" .png); id=${b%_*}; sz=${b##*_}
	mkdir -p "$ICONS/${sz}x${sz}/apps"; cp "$f" "$ICONS/${sz}x${sz}/apps/wayhorn-$id.png"
done
# Media Player, Photo Gallery, DVD Maker, Mail, Media Center: their launchers are in tools/, pointed at this build
for id in wmp photos dvdmaker mail mediacenter; do
	[ -f "$ROOT/tools/wayhorn-$id.desktop" ] || continue
	sed "s|^Exec=wayhorn-$id|Exec=$(xq "$ROOT/build/wayhorn-$id")|" "$ROOT/tools/wayhorn-$id.desktop" > "$OUT/wayhorn-$id.desktop"
	echo "$(grep -m1 '^Name=' "$OUT/wayhorn-$id.desktop" | cut -d= -f2)"
done
# the Command Prompt look-alike terminal (wayhorn-cmd, built from shell/cmd.c); its icon is cmd.exe's own
CMDBIN="$(cd "$(dirname "$0")/.." && pwd)/build/wayhorn-cmd"
cat > "$OUT/wayhorn-cmd.desktop" <<EOT
[Desktop Entry]
Type=Application
Name=Command Prompt
Comment=Perform text-based tasks
Exec=$(xq "$CMDBIN")
Icon=wayhorn-cmd
Categories=System;TerminalEmulator;
StartupWMClass=wayhorn-cmd
Terminal=false
EOT
echo "Command Prompt"
# Notepad, native (wayhorn-notepad, built from shell/notepad.c; Vista's under Wine read Linux's LF files as one line);
# its icon is notepad.exe's own (local-assets/wayhorn/appicons/notepad_*.png, installed by the loop above)
NPBIN="$(cd "$(dirname "$0")/.." && pwd)/build/wayhorn-notepad"
cat > "$OUT/wayhorn-notepad.desktop" <<EOT
[Desktop Entry]
Type=Application
Name=Notepad
Comment=Creates and edits text files using basic text formatting.
Exec=$(xq "$NPBIN") %f
Icon=wayhorn-notepad
Categories=Utility;TextEditor;
MimeType=text/plain;
StartupWMClass=wayhorn-notepad
Terminal=false
EOT
echo "Notepad"
# About Wayhorn (winver) and System Properties (sysdm.cpl), built from shell/sysdlg.c
BDIR="$(cd "$(dirname "$0")/.." && pwd)/build"
mkdir -p "$ICONS/scalable/apps" "$ICONS/48x48/apps"
cp "$ROOT/shell/icons/wayhorn-winver.svg" "$ROOT/shell/icons/wayhorn-gadgetmaker.svg" "$ICONS/scalable/apps/"   # Wayhorn's own drawings
SDICO="$ROOT/local-assets/wayhorn/controlpanel/c_system.png"; SDI=computer
[ -f "$SDICO" ] && { cp "$SDICO" "$ICONS/48x48/apps/wayhorn-sysdm.png"; SDI=wayhorn-sysdm; }
for e in "winver|About Wayhorn|The version of Wayhorn and of this system" "sysdm|System Properties|The computer's name, hardware and advanced settings"; do
	id=${e%%|*}; r=${e#*|}
	[ "$id" = sysdm ] && ic=$SDI || ic=wayhorn-$id
	printf '[Desktop Entry]\nType=Application\nName=%s\nComment=%s\nExec=%s\nIcon=%s\nCategories=System;\nStartupWMClass=wayhorn-%s\n' \
		"${r%%|*}" "${r#*|}" "$(xq "$BDIR/wayhorn-$id")" "$ic" "$id" > "$OUT/wayhorn-$id.desktop"
	echo "${r%%|*}"
done

# Disk Cleanup, native (wayhorn-cleanmgr, built from shell/cleanmgr.c; Vista's under Wine could not clean Linux's caches);
# its icon is cleanmgr.exe's own (local-assets/wayhorn/appicons/cleanmgr_*.png, installed by the loop above)
CMBIN="$(cd "$(dirname "$0")/.." && pwd)/build/wayhorn-cleanmgr"
cat > "$OUT/wayhorn-cleanmgr.desktop" <<EOT
[Desktop Entry]
Type=Application
Name=Disk Cleanup
Comment=Enables you to clear your disk of unnecessary files.
Exec=$(xq "$CMBIN")
Icon=wayhorn-cleanmgr
Categories=System;Utility;
StartupWMClass=wayhorn-cleanmgr
Terminal=false
EOT
echo "Disk Cleanup"
# Services, native (wayhorn-services, built from shell/services.c): OpenRC's or systemd's services, as Vista's services.msc;
# its icon is filemgmt.dll's gear (local-assets/wayhorn/appicons/services_256.png, installed by the loop above)
SVBIN="$(cd "$(dirname "$0")/.." && pwd)/build/wayhorn-services"
cat > "$OUT/wayhorn-services.desktop" <<EOT
[Desktop Entry]
Type=Application
Name=Services
Comment=Starts, stops, and configures the services of the init system.
Exec=$(xq "$SVBIN")
Icon=wayhorn-services
Categories=System;
StartupWMClass=wayhorn-services
Terminal=false
EOT
echo "Services"
# Disk Management, native (wayhorn-diskmgmt, built from shell/diskmgmt.c): as Vista's diskmgmt.msc, with GParted's tools; its icon is
# dmdskres.dll's own (local-assets/wayhorn/appicons/diskmgmt_256.png, installed by the loop above)
DMBIN="$(cd "$(dirname "$0")/.." && pwd)/build/wayhorn-diskmgmt"
cat > "$OUT/wayhorn-diskmgmt.desktop" <<EOT
[Desktop Entry]
Type=Application
Name=Disk Management
Comment=Create, format, resize, move and delete the partitions of your disks.
Exec=$(xq "$DMBIN")
Icon=wayhorn-diskmgmt
Categories=System;
Keywords=diskmgmt.msc;partition;gparted;format;
StartupWMClass=wayhorn-diskmgmt
Terminal=false
EOT
echo "Disk Management"
# Event Viewer, native (wayhorn-eventvwr, built from shell/eventvwr.c): journald's or the syslog files' events, as Vista's
# eventvwr.msc; its icon is eventvwr.exe's own (local-assets/wayhorn/appicons/eventvwr_*.png, installed by the loop above)
EVBIN="$(cd "$(dirname "$0")/.." && pwd)/build/wayhorn-eventvwr"
cat > "$OUT/wayhorn-eventvwr.desktop" <<EOT
[Desktop Entry]
Type=Application
Name=Event Viewer
Comment=View monitoring and troubleshooting messages from the system and from programs.
Exec=$(xq "$EVBIN")
Icon=wayhorn-eventvwr
Categories=System;
StartupWMClass=wayhorn-eventvwr
Terminal=false
EOT
echo "Event Viewer"
# Windows Calendar, native (wayhorn-calendar, built from shell/calendar.c): .ics files and webcal: links open in it
CLBIN="$(cd "$(dirname "$0")/.." && pwd)/build/wayhorn-calendar"
cat > "$OUT/wayhorn-calendar.desktop" <<EOT
[Desktop Entry]
Type=Application
Name=Wayhorn Calendar
Comment=Manage appointments and tasks by creating personal calendars, publishing them, and subscribing to other users' calendars.
Exec=$(xq "$CLBIN") %u
Icon=wayhorn-calendar
Categories=Office;Calendar;
MimeType=text/calendar;x-scheme-handler/webcal;x-scheme-handler/webcals;
StartupWMClass=wayhorn-calendar
Terminal=false
EOT
echo "Calendar"
# Install Themes (wayhorn-themes, built from shell/themesetup.c); its icon is Wayhorn's own drawing
mkdir -p "$ICONS/scalable/apps"; cp "$ROOT/shell/icons/wayhorn-themes.svg" "$ICONS/scalable/apps/"
THBIN="$(cd "$(dirname "$0")/.." && pwd)/build/wayhorn-themes"
cat > "$OUT/wayhorn-themes.desktop" <<EOT
[Desktop Entry]
Type=Application
Name=Install Themes
Comment=Add the Longhorn, AeroVG and other themes from your own files.
Exec=$(xq "$THBIN")
Icon=wayhorn-themes
Categories=Settings;DesktopSettings;
Terminal=false
EOT
echo "Install Themes"
# Photo Booth (wayhorn-photobooth, built from shell/photobooth.c); its icon is Wayhorn's own drawing
cp "$ROOT/shell/icons/wayhorn-photobooth.svg" "$ICONS/scalable/apps/"
PBBIN="$(cd "$(dirname "$0")/.." && pwd)/build/wayhorn-photobooth"
cat > "$OUT/wayhorn-photobooth.desktop" <<EOT
[Desktop Entry]
Type=Application
Name=Wayhorn Photo Booth
Comment=Take pictures of yourself with the camera, with effects.
Exec=$(xq "$PBBIN")
Icon=wayhorn-photobooth
Categories=Graphics;Photography;
Keywords=camera;webcam;selfie;
StartupWMClass=wayhorn-photobooth
Terminal=false
EOT
echo "Photo Booth"
# Windows Mobility Center, native (wayhorn-mblctr, built from shell/mblctr.c); its icon is mblctr.exe's own
MBBIN="$(cd "$(dirname "$0")/.." && pwd)/build/wayhorn-mblctr"
cat > "$OUT/wayhorn-mblctr.desktop" <<EOT
[Desktop Entry]
Type=Application
Name=Windows Mobility Center
Comment=Adjust display brightness, volume, power options, and other commonly used mobile PC settings.
Exec=$(xq "$MBBIN")
Icon=wayhorn-mblctr
Categories=Utility;Accessories;
StartupWMClass=wayhorn-mblctr
Terminal=false
EOT
echo "Windows Mobility Center"
# Gadget Maker (wayhorn-gadgetmaker, built from shell/gadgetmaker.c): makes Sidebar gadgets
GMBIN="$(cd "$(dirname "$0")/.." && pwd)/build/wayhorn-gadgetmaker"
cat > "$OUT/wayhorn-gadgetmaker.desktop" <<EOT
[Desktop Entry]
Type=Application
Name=Gadget Maker
Comment=Makes a gadget for Wayhorn Sidebar, with a live preview.
Exec=$(xq "$GMBIN")
Icon=wayhorn-gadgetmaker
Categories=Utility;
StartupWMClass=wayhorn-gadgetmaker
Terminal=false
EOT
echo "Gadget Maker"
# Snipping Tool (wayhorn-snip, built from shell/snip.c): the icon is SnippingTool.exe's own, in every size it has
SNIPBIN="$(cd "$(dirname "$0")/.." && pwd)/build/wayhorn-snip"
SNIPICO="$(cd "$(dirname "$0")/.." && pwd)/local-assets/.work/snip-res/SnippingTool.exe_14_165.ico"
if [ -f "$SNIPICO" ]; then
	rm -rf "$T/snip"; mkdir -p "$T/snip"; icotool -x -o "$T/snip" "$SNIPICO" 2>/dev/null
	for f in "$T"/snip/*32x32x32.png "$T"/snip/*16x16x32.png "$T"/snip/*24x24x32.png "$T"/snip/*48x48x32.png "$T"/snip/*256x256x32.png; do
		[ -f "$f" ] || continue
		sz=$(echo "$f" | sed -E 's/.*_([0-9]+)x[0-9]+x32\.png/\1/')
		mkdir -p "$ICONS/${sz}x${sz}/apps"; cp "$f" "$ICONS/${sz}x${sz}/apps/wayhorn-snip.png"
	done
fi
cat > "$OUT/wayhorn-snip.desktop" <<EOT
[Desktop Entry]
Type=Application
Name=Snipping Tool
Comment=Capture a screenshot of any object on your screen
Exec=$(xq "$SNIPBIN")
Icon=wayhorn-snip
Categories=Utility;Graphics;
StartupWMClass=wayhorn-snip
Terminal=false
EOT
echo "Snipping Tool"
# Internet Explorer: Firefox in its own profile dressed as IE9 (tools/wayhorn-ie9); the icon is iexplore.exe's
IEBIN="$(cd "$(dirname "$0")/.." && pwd)/tools/wayhorn-ie9"
IEART="$(cd "$(dirname "$0")/.." && pwd)/local-assets/wayhorn/ie9"
for sz in 16 32 48 256; do
	[ -f "$IEART/ie_logo_$sz.png" ] && { mkdir -p "$ICONS/${sz}x${sz}/apps"; cp "$IEART/ie_logo_$sz.png" "$ICONS/${sz}x${sz}/apps/wayhorn-ie9.png"; }
done
if command -v firefox >/dev/null 2>&1 || command -v firefox-bin >/dev/null 2>&1 || [ -x /opt/firefox/firefox ]; then
cat > "$OUT/wayhorn-ie9.desktop" <<EOT
[Desktop Entry]
Type=Application
Name=Internet Explorer
Comment=Finds and displays information and Web sites on the Internet.
Exec=$(xq "$IEBIN") %u
Icon=wayhorn-ie9
Categories=Network;WebBrowser;
MimeType=text/html;application/xhtml+xml;x-scheme-handler/http;x-scheme-handler/https;
StartupWMClass=wayhorn-ie9
Terminal=false
EOT
echo "Internet Explorer"
fi
# Control Panel (wayhorn-explorer --controlpanel)
CPBIN="$(cd "$(dirname "$0")/.." && pwd)/build/wayhorn-explorer"
CPICO="$(cd "$(dirname "$0")/.." && pwd)/local-assets/wayhorn/start/frame_cpanel.png"   # the blue panel; until 0.5 it was the icon of System and Maintenance, at 48 px
[ -f "$CPICO" ] && { mkdir -p "$ICONS/256x256/apps"; rm -f "$ICONS/48x48/apps/wayhorn-controlpanel.png"; cp "$CPICO" "$ICONS/256x256/apps/wayhorn-controlpanel.png"; }
CPICO="${CPICO%start/*}explorer/controlpanel_16.png"
[ -f "$CPICO" ] && { mkdir -p "$ICONS/16x16/apps"; cp "$CPICO" "$ICONS/16x16/apps/wayhorn-controlpanel.png"; }   # Vista draws the small one apart
cat > "$OUT/wayhorn-controlpanel.desktop" <<EOT
[Desktop Entry]
Type=Application
Name=Control Panel
Comment=Change your computer's settings
Exec=$(xq "$CPBIN") --controlpanel
Icon=wayhorn-controlpanel
Categories=Settings;
StartupWMClass=wayhorn-controlpanel
Terminal=false
EOT
echo "Control Panel"
# Device Manager (wayhorn-explorer --devices): replaces the old devmgmt launcher
DMBIN="$(cd "$(dirname "$0")/.." && pwd)/build/wayhorn-explorer"
DMICO="$(cd "$(dirname "$0")/.." && pwd)/local-assets/wayhorn/controlpanel/c_devmgr.png"
[ -f "$DMICO" ] && { mkdir -p "$ICONS/48x48/apps"; cp "$DMICO" "$ICONS/48x48/apps/wayhorn-devmgr.png"; }
cat > "$OUT/wayhorn-devmgr.desktop" <<EOT
[Desktop Entry]
Type=Application
Name=Device Manager
Comment=View and update your hardware settings
Exec=$(xq "$DMBIN") --devices
Icon=wayhorn-devmgr
Categories=Settings;System;
StartupWMClass=wayhorn-datetime
Terminal=false
EOT
echo "Device Manager"
# Welcome Center (wayhorn-explorer --welcome): its icon is oobefldr.dll's own
WCBIN="$(cd "$(dirname "$0")/.." && pwd)/build/wayhorn-explorer"
WCICO="$(cd "$(dirname "$0")/.." && pwd)/local-assets/wayhorn/welcome/icon.png"
if [ -f "$WCICO" ]; then mkdir -p "$ICONS/48x48/apps"; cp "$WCICO" "$ICONS/48x48/apps/wayhorn-welcome.png"; fi
cat > "$OUT/wayhorn-welcome.desktop" <<EOT
[Desktop Entry]
Type=Application
Name=Welcome Center
Comment=Learn about Windows features and start using them
Exec=$(xq "$WCBIN") --welcome
Icon=wayhorn-welcome
Categories=System;
StartupWMClass=wayhorn-welcome
Terminal=false
EOT
echo "Welcome Center"
# Games Explorer (wayhorn-explorer --games): the trophy from tools/extract-games-assets.sh. Not in the Game category, so it does not list itself.
GMBIN="$(cd "$(dirname "$0")/.." && pwd)/build/wayhorn-explorer"
GMART="$(cd "$(dirname "$0")/.." && pwd)/local-assets/wayhorn/explorer"
for sz in 16 48 256; do [ -f "$GMART/trophy_$sz.png" ] && { mkdir -p "$ICONS/${sz}x${sz}/apps"; cp "$GMART/trophy_$sz.png" "$ICONS/${sz}x${sz}/apps/wayhorn-games.png"; }; done
cat > "$OUT/wayhorn-games.desktop" <<EOT
[Desktop Entry]
Type=Application
Name=Games
Comment=Play and manage the games installed on this computer
Exec=$(xq "$GMBIN") --games
Icon=wayhorn-games
Categories=System;
StartupWMClass=wayhorn-games
Terminal=false
EOT
echo "Games"
# Memento's Aero version (wayhorn-explorer --memento, shell/memento.c): only when Memento itself is installed (its disk helper
# is needed) and this Wayhorn was built with -Dmemento_src. Its name and icon are its own, beside the GTK Memento's. Utility, not Game: the Games page lists games.
MMHELPER=
for h in /usr/lib*/memento/ps2gm-helper /usr/local/lib*/memento/ps2gm-helper "$HOME/.local/lib/memento/ps2gm-helper"; do
	[ -x "$h" ] && { MMHELPER="$h"; break; }     # one is enough (ls on all three failed when any was missing)
done
if [ -n "$MMHELPER" ] && grep -q -- --memento "$GMBIN" 2>/dev/null; then
mkdir -p "$ICONS/scalable/apps"; cp "$ROOT/shell/icons/wayhorn-memento.svg" "$ICONS/scalable/apps/"
cat > "$OUT/wayhorn-memento.desktop" <<EOT
[Desktop Entry]
Type=Application
Name=Wayhorn Memento
GenericName=PS2 Library Manager
Comment=The games on your PS2 hard disk, SD card or USB drive, as Vista's Games Explorer shows them
Exec=$(xq "$GMBIN") --memento
Icon=wayhorn-memento
Categories=Utility;
StartupWMClass=wayhorn-memento
Terminal=false
EOT
echo "Wayhorn Memento"
fi
# Windows Help and Support (wayhorn-help, shell/help.c): HelpPane.exe's question mark, from tools/extract-help-assets.sh
HPBIN="$(cd "$(dirname "$0")/.." && pwd)/build/wayhorn-help"
HPART="$(cd "$(dirname "$0")/.." && pwd)/local-assets/wayhorn/help"
for sz in 16 32 48; do [ -f "$HPART/icon_$sz.png" ] && { mkdir -p "$ICONS/${sz}x${sz}/apps"; cp "$HPART/icon_$sz.png" "$ICONS/${sz}x${sz}/apps/wayhorn-help.png"; }; done
cat > "$OUT/wayhorn-help.desktop" <<EOT
[Desktop Entry]
Type=Application
Name=Help and Support
Comment=Find answers about Wayhorn
Exec=$(xq "$HPBIN")
Icon=wayhorn-help
Categories=System;Documentation;
StartupWMClass=wayhorn-help
Terminal=false
EOT
echo "Help and Support"
# Windows Explorer look-alike file manager (wayhorn-explorer, shell/explorer.c)
EXBIN="$(cd "$(dirname "$0")/.." && pwd)/build/wayhorn-explorer"
EXART="$(cd "$(dirname "$0")/.." && pwd)/local-assets/wayhorn/explorer"   # explorer.exe's icon is the yellow folder
for sz in 16 32 48 256; do [ -f "$EXART/folder_$sz.png" ] && { mkdir -p "$ICONS/${sz}x${sz}/apps"; cp "$EXART/folder_$sz.png" "$ICONS/${sz}x${sz}/apps/wayhorn-explorer.png"; }; done
cat > "$OUT/wayhorn-explorer.desktop" <<EOT
[Desktop Entry]
Type=Application
Name=Wayhorn Explorer
Comment=Browse files and folders
Exec=$(xq "$EXBIN") %f
Icon=wayhorn-explorer
Categories=System;FileManager;
MimeType=inode/directory;
StartupWMClass=wayhorn-explorer
Terminal=false
EOT
echo "Wayhorn Explorer"
rm -rf "$T"
command -v update-desktop-database >/dev/null && update-desktop-database "$OUT" 2>/dev/null
command -v gtk-update-icon-cache >/dev/null && gtk-update-icon-cache -q "$ICONS" 2>/dev/null
exit 0
