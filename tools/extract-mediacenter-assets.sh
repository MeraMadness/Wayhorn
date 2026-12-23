#!/bin/sh
# Pull Windows Media Center's artwork, sounds and fonts out of your own Vista install.wim (Home Premium or Ultimate)
# into local-assets/wayhorn/mediacenter. Private use only; local-assets/ is gitignored.
#   needs: wimlib-imagex, wrestool + icotool (icoutils)
#   usage: tools/extract-mediacenter-assets.sh [path/to/install.wim] [image index, default 4 = Ultimate]
# The markup of Media Center's pages (MCML: positions, sizes, animations) also goes to local-assets/.work/mc-mcml, for
# reference while working on wayhorn-mediacenter; the program itself only needs the pictures, sounds and fonts.
set -e
WIM=${1:-}; case $WIM in ""|/*) ;; *) WIM=$PWD/$WIM ;; esac
cd "$(dirname "$0")/.."
WIM=${WIM:-local-assets/.work/install.wim}
IDX=${2:-4}
SRC=local-assets/.work/mc-src
RES=local-assets/.work/mc-res
OUT=local-assets/wayhorn/mediacenter
mkdir -p "$SRC" "$RES/rc" "$RES/t23" "$RES/shell" local-assets/.work/mc-mcml "$OUT/img" "$OUT/sound" "$OUT/fonts"
[ -f "$SRC/ehome/ehres.dll" ] || wimlib-imagex extract "$WIM" "$IDX" /Windows/ehome --dest-dir="$SRC" --no-acls >/dev/null
wrestool -x --raw --type=10 -o "$RES/rc" "$SRC/ehome/ehres.dll" 2>/dev/null || true
wrestool -x --raw --type=23 -o "$RES/t23" "$SRC/ehome/ehres.dll" 2>/dev/null || true
wrestool -x --raw -o "$RES/shell" "$SRC/ehome/Microsoft.MediaCenter.Shell.dll" 2>/dev/null || true
for f in "$RES"/rc/ehres.dll_10_*; do
	n=$(basename "$f"); n=${n#ehres.dll_10_}; l=$(printf '%s' "$n" | tr 'A-Z' 'a-z')
	case $l in
		*.png) cp "$f" "$OUT/img/$l" ;;
		*.wav) cp "$f" "$OUT/sound/$l" ;;
	esac
done
for f in "$RES"/shell/*.MCML; do n=$(basename "$f"); tr -d '\r' < "$f" > "local-assets/.work/mc-mcml/${n#*_10_}"; done
# the program's icon (ehshell.exe's IDI_APP) for the Start menu entry, as local-assets/wayhorn/appicons/mediacenter_<size>.png
mkdir -p "$RES/ico" local-assets/wayhorn/appicons
wrestool -x --type=14 --name=IDI_APP -o "$RES/ico/ehshell.ico" "$SRC/ehome/ehshell.exe" 2>/dev/null && \
	icotool -x -o "$RES/ico" "$RES/ico/ehshell.ico" 2>/dev/null && for sz in 16 32 48 256; do
		f=$(ls "$RES"/ico/ehshell_*_${sz}x${sz}x32.png 2>/dev/null | tail -1); [ -n "$f" ] && cp "$f" local-assets/wayhorn/appicons/mediacenter_$sz.png
	done || true
for f in segmcr.ttf segmcsb.ttf segoemcl.ttf; do cp "$SRC/ehome/$f" "$OUT/fonts/$f"; done
echo "Windows Media Center art in $OUT ($(ls "$OUT/img" | wc -l) pictures, $(ls "$OUT/sound" | wc -l) sounds)"
