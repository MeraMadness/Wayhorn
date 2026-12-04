#!/bin/sh
# Create .desktop launchers (and icons, taken from each exe) for the Vista apps and games that run under Wine.
#   usage: tools/vista-desktop-entries.sh [WINEPREFIX]
PFX="${1:-$HOME/Games/wine-prefixes/vista-game}"
APPS_DIR="$HOME/Vista Apps"
GAMES_DIR="$HOME/Games/Microsoft Games (Wine)"
OUT="$HOME/.local/share/applications"
ICONS="$HOME/.local/share/icons/hicolor"
mkdir -p "$OUT"
T=$(mktemp -d)

# id|Name|exe|category|comment
LIST="paint|Paint|$APPS_DIR/Paint/mspaint.exe|Graphics;|Create and edit drawings
wordpad|WordPad|$APPS_DIR/WordPad/wordpad.exe|Office;|Create and edit text documents
notepad|Notepad|$APPS_DIR/Notepad/notepad.exe|Utility;TextEditor;|Edit plain text files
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
inkball|InkBall|$GAMES_DIR/inkball/inkball.exe|Game;LogicGame;|Guide the ball into the holes with ink"

echo "$LIST" | while IFS='|' read -r id name exe cat comment; do
	[ -f "$exe" ] || { echo "skip $name (no $exe)"; continue; }
	# the icon: the largest image of the exe's first icon group
	grp=""; case "$exe" in */MineSweeper.exe) grp="--name=110";; esac       # the game's own icon (the first group is the flower field file icon)
	rm -f "$T"/*; wrestool -x --type=14 $grp "$exe" -o "$T/g.ico" 2>/dev/null
	[ -s "$T/g.ico" ] || wrestool -x --type=14 "$exe" 2>/dev/null | head -c 0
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
	icon="vista-$id"
	if [ -n "$best" ]; then
		sz=$(echo "$best" | sed -n 's/.*_\([0-9]*\)x[0-9]*x[0-9]*\.png/\1/p')
		mkdir -p "$ICONS/${sz}x${sz}/apps"; cp "$best" "$ICONS/${sz}x${sz}/apps/$icon.png"
	else icon="applications-other"; fi
	dir=$(dirname "$exe")
	cat > "$OUT/vista-$id.desktop" <<EOT
[Desktop Entry]
Type=Application
Name=$name
Comment=$comment
Exec=env WINEPREFIX=$PFX WINEDEBUG=-all wine "$exe"
Path=$dir
Icon=$icon
Categories=$cat
StartupWMClass=$(basename "$exe" | tr 'A-Z' 'a-z')
Terminal=false
EOT
	echo "$name"
done
# the Command Prompt look-alike terminal (vista-cmd, built from shell/cmd.c); its icon is cmd.exe's own
CMDBIN="$(cd "$(dirname "$0")/.." && pwd)/build/vista-cmd"
cat > "$OUT/vista-cmd.desktop" <<EOT
[Desktop Entry]
Type=Application
Name=Command Prompt
Comment=Perform text-based tasks
Exec=$CMDBIN
Icon=vista-cmd
Categories=System;TerminalEmulator;
StartupWMClass=vista-cmd
Terminal=false
EOT
echo "Command Prompt"
# Snipping Tool (vista-snip, built from shell/snip.c): the icon is SnippingTool.exe's own, in every size it has
SNIPBIN="$(cd "$(dirname "$0")/.." && pwd)/build/vista-snip"
SNIPICO="$(cd "$(dirname "$0")/.." && pwd)/local-assets/.work/snip-res/SnippingTool.exe_14_165.ico"
if [ -f "$SNIPICO" ]; then
	rm -rf "$T/snip"; mkdir -p "$T/snip"; icotool -x -o "$T/snip" "$SNIPICO" 2>/dev/null
	for f in "$T"/snip/*32x32x32.png "$T"/snip/*16x16x32.png "$T"/snip/*24x24x32.png "$T"/snip/*48x48x32.png "$T"/snip/*256x256x32.png; do
		[ -f "$f" ] || continue
		sz=$(echo "$f" | sed -E 's/.*_([0-9]+)x[0-9]+x32\.png/\1/')
		mkdir -p "$ICONS/${sz}x${sz}/apps"; cp "$f" "$ICONS/${sz}x${sz}/apps/vista-snip.png"
	done
fi
cat > "$OUT/vista-snip.desktop" <<EOT
[Desktop Entry]
Type=Application
Name=Snipping Tool
Comment=Capture a screenshot of any object on your screen
Exec=$SNIPBIN
Icon=vista-snip
Categories=Utility;Graphics;
StartupWMClass=vista-snip
Terminal=false
EOT
echo "Snipping Tool"
# Control Panel (vista-explorer --controlpanel)
CPBIN="$(cd "$(dirname "$0")/.." && pwd)/build/vista-explorer"
CPICO="$(cd "$(dirname "$0")/.." && pwd)/local-assets/vista/controlpanel/sys.png"
[ -f "$CPICO" ] && { mkdir -p "$ICONS/48x48/apps"; cp "$CPICO" "$ICONS/48x48/apps/vista-controlpanel.png"; }
cat > "$OUT/vista-controlpanel.desktop" <<EOT
[Desktop Entry]
Type=Application
Name=Control Panel
Comment=Change your computer's settings
Exec=$CPBIN --controlpanel
Icon=vista-controlpanel
Categories=Settings;
StartupWMClass=vista-controlpanel
Terminal=false
EOT
echo "Control Panel"
# Device Manager (vista-explorer --devices): replaces the old devmgmt launcher
DMBIN="$(cd "$(dirname "$0")/.." && pwd)/build/vista-explorer"
DMICO="$(cd "$(dirname "$0")/.." && pwd)/local-assets/vista/controlpanel/c_devmgr.png"
[ -f "$DMICO" ] && { mkdir -p "$ICONS/48x48/apps"; cp "$DMICO" "$ICONS/48x48/apps/vista-devmgr.png"; }
cat > "$OUT/vista-devmgr.desktop" <<EOT
[Desktop Entry]
Type=Application
Name=Device Manager
Comment=View and update your hardware settings
Exec=$DMBIN --devices
Icon=vista-devmgr
Categories=Settings;System;
StartupWMClass=vista-datetime
Terminal=false
EOT
echo "Device Manager"
# Welcome Center (vista-explorer --welcome): its icon is oobefldr.dll's own
WCBIN="$(cd "$(dirname "$0")/.." && pwd)/build/vista-explorer"
WCICO="$(cd "$(dirname "$0")/.." && pwd)/local-assets/vista/welcome/icon.png"
if [ -f "$WCICO" ]; then mkdir -p "$ICONS/48x48/apps"; cp "$WCICO" "$ICONS/48x48/apps/vista-welcome.png"; fi
cat > "$OUT/vista-welcome.desktop" <<EOT
[Desktop Entry]
Type=Application
Name=Welcome Center
Comment=Learn about Windows features and start using them
Exec=$WCBIN --welcome
Icon=vista-welcome
Categories=System;
StartupWMClass=vista-welcome
Terminal=false
EOT
echo "Welcome Center"
# Games Explorer (vista-explorer --games): the trophy from tools/extract-games-assets.sh. Not in the Game category, so it does not list itself.
GMBIN="$(cd "$(dirname "$0")/.." && pwd)/build/vista-explorer"
GMART="$(cd "$(dirname "$0")/.." && pwd)/local-assets/vista/explorer"
for sz in 16 48 256; do [ -f "$GMART/trophy_$sz.png" ] && { mkdir -p "$ICONS/${sz}x${sz}/apps"; cp "$GMART/trophy_$sz.png" "$ICONS/${sz}x${sz}/apps/vista-games.png"; }; done
cat > "$OUT/vista-games.desktop" <<EOT
[Desktop Entry]
Type=Application
Name=Games
Comment=Play and manage the games installed on this computer
Exec=$GMBIN --games
Icon=vista-games
Categories=System;
StartupWMClass=vista-games
Terminal=false
EOT
echo "Games"
# Windows Explorer look-alike file manager (vista-explorer, shell/explorer.c)
EXBIN="$(cd "$(dirname "$0")/.." && pwd)/build/vista-explorer"
cat > "$OUT/vista-explorer.desktop" <<EOT
[Desktop Entry]
Type=Application
Name=Windows Explorer
Comment=Browse files and folders
Exec=$EXBIN %f
Icon=vista-explorer
Categories=System;FileManager;
MimeType=inode/directory;
StartupWMClass=vista-explorer
Terminal=false
EOT
echo "Windows Explorer"
rm -rf "$T"
command -v update-desktop-database >/dev/null && update-desktop-database "$OUT" 2>/dev/null
command -v gtk-update-icon-cache >/dev/null && gtk-update-icon-cache -q "$ICONS" 2>/dev/null
exit 0
