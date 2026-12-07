#!/bin/sh
# Art for the Games Explorer (wayhorn-explorer --games), taken from your own Vista install.wim:
#   gameux.dll   command-bar icons (Play, Tools, Parental Controls, Community and Support, Options)
#   imageres.dll the Games trophy (icon group 14) at 16/48/256 px
#   pegi.rs      the PEGI age-rating badges
# into local-assets/wayhorn/explorer/.  Private use only; local-assets/ is gitignored.   needs: wimlib-imagex, icoutils, python3
set -e
# a relative path on the command line is relative to where you started the script: resolve it before moving to the project root
WIM=${1:-}; case $WIM in ""|/*) ;; *) WIM=$PWD/$WIM ;; esac
cd "$(dirname "$0")/.."
WIM=${WIM:-local-assets/.work/install.wim}; IDX=${2:-4}
W=local-assets/.work/games-art; OUT=local-assets/wayhorn/explorer
mkdir -p "$W/px" "$W/pegi" "$OUT"
wimlib-imagex extract "$WIM" "$IDX" /Windows/System32/gameux.dll /Windows/System32/imageres.dll /Windows/System32/pegi.rs --dest-dir="$W" --no-acls >/dev/null 2>&1
# icon group -> the PNG of a given size
pick() {   # file group size outname
	rm -f "$W/px"/*; wrestool -x --type=14 --name="$2" -o "$W/px/g.ico" "$1" 2>/dev/null
	icotool -x -o "$W/px" "$W/px/g.ico" 2>/dev/null || true
	f=$(ls "$W/px"/*"_$3x$3x32.png" 2>/dev/null | head -1); [ -n "$f" ] && cp "$f" "$OUT/$4.png"
}
pick "$W/gameux.dll" 207 16 gm_play_16
pick "$W/gameux.dll" 209 16 gm_tools_16
pick "$W/gameux.dll" 212 16 gm_parental_16
pick "$W/gameux.dll" 217 16 gm_community_16
pick "$W/gameux.dll" 219 16 gm_options_16
for s in 16 48 256; do pick "$W/imageres.dll" 14 $s trophy_$s; done
wrestool -x --raw --type=PNGFILE -o "$W/pegi" "$W/pegi.rs" 2>/dev/null
for n in 3 7 12 16 18; do cp "$W/pegi/pegi.rs_PNGFILE_PEGI_$n.PNG" "$OUT/pegi${n}_0.png"; done
echo "games art in $OUT"
