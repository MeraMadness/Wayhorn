#!/bin/sh
# Pull the Vista notification-area icons (volume speaker, network monitors, the disc of "files waiting to be burned")
# out of your own install.wim into local-assets/wayhorn/tray. Private use only; local-assets/ is gitignored.
#   needs: wimlib-imagex, wrestool + icotool (icoutils), python3 with PIL
#   usage: tools/extract-tray-assets.sh [path/to/install.wim] [image index, default 4 = Ultimate]
set -e
# a relative path on the command line is relative to where you started the script: resolve it before moving to the project root
WIM=${1:-}; case $WIM in ""|/*) ;; *) WIM=$PWD/$WIM ;; esac
cd "$(dirname "$0")/.."
WIM=${WIM:-local-assets/.work/install.wim}
IDX=${2:-4}
SRC=local-assets/.work/tray-src
RES=local-assets/.work/tray-res
OUT=local-assets/wayhorn/tray
mkdir -p "$SRC" "$RES" "$OUT"
[ -f "$SRC/pnidui.dll" ] || wimlib-imagex extract "$WIM" "$IDX" "/Windows/System32/pnidui.dll" "/Windows/System32/SndVolSSO.dll" --dest-dir="$SRC" --nullglob >/dev/null
wrestool -x -t14 "$SRC/SndVolSSO.dll" -o "$RES" 2>/dev/null || true
wrestool -x -t14 "$SRC/pnidui.dll" -o "$RES" 2>/dev/null || true
[ -f "$SRC/imageres.dll" ] || wimlib-imagex extract "$WIM" "$IDX" "/Windows/System32/imageres.dll" --dest-dir="$SRC" --nullglob >/dev/null
wrestool -x -t14 --name=30 "$SRC/imageres.dll" -o "$RES" 2>/dev/null || true
pick() { # <ico file> <output name>: the 16 px, 32-bit image
	f=$(ls "$RES"/*_14_$1.ico 2>/dev/null | head -1)
	[ -n "$f" ] || return 0
	i=$(icotool -l "$f" 2>/dev/null | grep -- "--width=16" | grep "bit-depth=32" | head -1 | sed 's/.*--index=\([0-9]*\).*/\1/')
	[ -n "$i" ] || i=$(icotool -l "$f" 2>/dev/null | grep -- "--width=16" | head -1 | sed 's/.*--index=\([0-9]*\).*/\1/')
	[ -n "$i" ] && icotool -x -i "$i" -o "$OUT/$2.png" "$f" 2>/dev/null || true
}
pick 120 vol_muted; pick 121 vol_0; pick 122 vol_1; pick 123 vol_2; pick 124 vol_3; pick 125 vol_error
# imageres' disc drive with a disc, the nearest to Vista's "files waiting to be burned" icon (whose own file was not found);
# icotool stops at its 256 px PNG image, Pillow reads it
python3 -I -c 'import sys; from PIL import IcoImagePlugin as I; I.IcoFile(open(sys.argv[1], "rb")).getimage((16, 16), 32).save(sys.argv[2])' \
	"$RES/imageres.dll_14_30.ico" "$OUT/burn.png" 2>/dev/null || true
pick 3048 net_online; pick 3051 net_connecting; pick 3020 net_offline; pick 3054 net_limited; pick 3066 net_wifi
echo "tray assets in $OUT"
