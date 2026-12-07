#!/bin/sh
# The 16 px icons of the "New" menu (Folder, Shortcut, Bitmap Image, Contact, Journal Document, Rich Text Document, Text Document,
# Compressed (zipped) Folder, Briefcase) from your own Vista install.wim, into local-assets/wayhorn/icons/new_*.png (desktop menu)
# and local-assets/wayhorn/explorer/new_*_16.png (Explorer menu).
# Private use only; local-assets/ is gitignored.   needs: wimlib-imagex, icoutils
set -e
# a relative path on the command line is relative to where you started the script: resolve it before moving to the project root
WIM=${1:-}; case $WIM in ""|/*) ;; *) WIM=$PWD/$WIM ;; esac
cd "$(dirname "$0")/.."
WIM=${WIM:-local-assets/.work/install.wim}; IDX=${2:-4}
W=local-assets/.work/newic; OUT=local-assets/wayhorn/icons
mkdir -p "$W/px" "$OUT"
for f in /Windows/System32/shell32.dll /Windows/System32/zipfldr.dll /Windows/System32/syncui.dll "/Program Files/Windows Mail/wab.exe" "/Program Files/Windows Journal/Journal.exe" "/Program Files/Windows NT/Accessories/wordpad.exe"; do
	[ -f "$W/$(basename "$f")" ] || wimlib-imagex extract "$WIM" "$IDX" "$f" --dest-dir="$W" --no-acls >/dev/null 2>&1
done
pick() {   # file group outname
	rm -f "$W/px"/*; wrestool -x --type=14 --name="$2" -o "$W/px/g.ico" "$W/$1" 2>/dev/null
	icotool -x -o "$W/px" "$W/px/g.ico" 2>/dev/null || true
	f=$(ls "$W/px"/*_16x16x32.png | head -1); cp "$f" "$OUT/$3.png"
}
pick shell32.dll 4 new_folder;       pick shell32.dll 16769 new_shortcut;  pick Journal.exe 129 new_bitmap
pick wab.exe 1 new_contact;          pick Journal.exe 105 new_journal;      pick wordpad.exe 154 new_rtf
pick shell32.dll 152 new_text;       pick zipfldr.dll 101 new_zip;          pick syncui.dll 120 new_briefcase
mkdir -p local-assets/wayhorn/explorer
for n in folder shortcut bitmap contact journal rtf text zip briefcase; do cp "$OUT/new_$n.png" "local-assets/wayhorn/explorer/new_${n}_16.png"; done      # the Explorer's New menu uses these names
echo "New-menu icons in $OUT and local-assets/wayhorn/explorer"
