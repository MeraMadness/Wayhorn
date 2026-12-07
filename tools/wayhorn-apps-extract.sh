#!/bin/sh
# Copy iconic Vista programs out of the install.wim (image 4) into ~/Vista Apps/<Name>/, with their en-US language file
# merged into the exe (Wine does not load .mui files; see tools/mui-merge.py).
#   usage: tools/wayhorn-apps-extract.sh [DEST] [IMAGE-INDEX]      then run:  WINEPREFIX=... wine "DEST/Paint/mspaint.exe"
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"
WIM="$HERE/../local-assets/.work/install.wim"
DEST="${1:-$HOME/Vista Apps}"
IDX="${2:-4}"
[ -s "$WIM" ] || { echo "no install image at $WIM - run tools/setup-assets.sh first" >&2; exit 1; }
T=$(mktemp -d)
mkdir -p "$DEST"
# Name|path inside the image (the exe)
APPS='Paint|/Windows/System32/mspaint.exe
WordPad|/Program Files/Windows NT/Accessories/wordpad.exe
Notepad|/Windows/System32/notepad.exe
Calculator|/Windows/System32/calc.exe
Character Map|/Windows/System32/charmap.exe
Sticky Notes|/Windows/System32/StikyNot.exe
Sound Recorder|/Windows/System32/SoundRecorder.exe
Magnifier|/Windows/System32/Magnify.exe
On-Screen Keyboard|/Windows/System32/osk.exe
Snipping Tool|/Windows/System32/SnippingTool.exe
Windows Calendar|/Program Files/Windows Calendar/WinCal.exe
Windows Contacts|/Program Files/Windows Mail/wab.exe
Windows Media Player|/Program Files/Windows Media Player/wmplayer.exe
Remote Desktop|/Windows/System32/mstsc.exe
Disk Cleanup|/Windows/System32/cleanmgr.exe
System Information|/Windows/System32/msinfo32.exe
DirectX Diagnostic|/Windows/System32/dxdiag.exe
Narrator|/Windows/System32/Narrator.exe
System Restore|/Windows/System32/rstrui.exe'
echo "$APPS" | while IFS='|' read -r name path; do
	dir=$(dirname "$path"); exe=$(basename "$path")
	out="$DEST/$name"; mkdir -p "$out/en-US"
	wimlib-imagex extract "$WIM" "$IDX" "$path" --dest-dir="$out" >/dev/null 2>&1 || { echo "skip $name (not in the image)"; continue; }
	wimlib-imagex extract "$WIM" "$IDX" "$dir/en-US/$exe.mui" --dest-dir="$out/en-US" >/dev/null 2>&1 || true
	if [ -f "$out/en-US/$exe.mui" ]; then
		cp "$out/$exe" "$T/orig.exe"
		python3 "$HERE/mui-merge.py" "$T/orig.exe" "$out/en-US/$exe.mui" "$out/$exe" >/dev/null
	fi
	echo "$name -> $out/$exe"
done
rm -rf "$T"
