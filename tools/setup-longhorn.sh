#!/bin/sh
# The Longhorn themes (Personalization > Theme) from YOUR OWN Windows Longhorn media, one build at a time:
#
#   tools/setup-longhorn.sh /path/to/longhorn.iso|install.wim [aero.msstyles]
#
#   build 4029          Longhorn Plex (4029)        "longhorn milestone five" wallpaper
#   build 4053          Longhorn Slate (4053)       the wheat field
#   build 4074          Longhorn Slate, Jade        the green leaves
#      aero.msstyles    Longhorn Aero               optional: the "patched Aero" style made for 4074 (it is not in the build)
#   build 5048          Longhorn (5048)             the grass, "Windows Code Name Longhorn" (5054 looks the same)
#   build 5112, Beta 1  Longhorn Aero (Beta 1)      the grass
#   build 5259          Windows Vista (5259)        the mountain lake and the fish
#
# It finds out which build it is by the styles inside, imports them with tools/msstyles-import.py into
# ~/.local/share/wayhorn/styles/longhorn-* (vista-5259) with the build's icons and branding, and puts the wallpaper in
# ~/.local/share/wayhorn/longhorn/. In build 4074 the
# taskbar and its Start button look the same whatever the style (checked in the VM: Slate's), so Jade and Aero get Slate's.
# Everything stays in your home: it is Microsoft's artwork, never published.
# optional: realesrgan-ncnn-vulkan, for a sharper copy of the wallpaper on large monitors
# needs: 7z (the install.wim of the 2003 and 2004 builds is older than what wimlib reads), icoutils (wrestool), python3 with Pillow
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
SRC=${1:?usage: $0 longhorn.iso|install.wim [aero.msstyles]}
AERO=${2:-}
case $SRC in /*) ;; *) SRC=$PWD/$SRC ;; esac
case $AERO in ''|/*) ;; *) AERO=$PWD/$AERO ;; esac
command -v 7z >/dev/null 2>&1 || { echo "missing tool: 7z (p7zip / 7zip)" >&2; exit 1; }
command -v wrestool >/dev/null 2>&1 || { echo "missing tool: wrestool (icoutils)" >&2; exit 1; }
python3 -c "import PIL" 2>/dev/null || { echo "missing: python3 Pillow" >&2; exit 1; }
[ -s "$SRC" ] || { echo "not found or empty: $SRC" >&2; exit 1; }
[ -z "$AERO" ] || [ -s "$AERO" ] || { echo "not found or empty: $AERO" >&2; exit 1; }

DATA=${XDG_DATA_HOME:-$HOME/.local/share}/wayhorn
WORK=$(mktemp -d "${TMPDIR:-/tmp}/wayhorn-longhorn.XXXXXX")
trap 'rm -rf "$WORK"' EXIT

WIM=$SRC SERVER="" BUILD=""
case $SRC in
	*.iso|*.ISO)
		echo "== the image out of the ISO"
		IN=$(7z l -ba -slt "$SRC" 2>/dev/null | sed -n 's/^Path = //p' | grep -i '^sources/install\.wim$' | head -1)
		if [ -z "$IN" ] && 7z l -ba -slt "$SRC" 2>/dev/null | grep -qi '^Path = I386/SLATE\.MS_$'; then SERVER=1; WIM=$SRC; fi
		[ -n "$IN" ] || [ -n "$SERVER" ] || { echo "no sources/install.wim in $SRC: is the ISO whole, and a Longhorn one?" >&2; exit 1; }
		if [ -z "$SERVER" ]; then
		7z e -y -o"$WORK" "$SRC" "$IN" >/dev/null 2>&1 || true        # 4029's ISO has headers 7z grumbles about; the file comes out whole
		WIM=$WORK/${IN##*/}; fi ;;
esac
[ -s "$WIM" ] || { echo "no install.wim in $SRC" >&2; exit 1; }

7z l -ba -slt "$WIM" 2>/dev/null | sed -n 's/^Path = //p' > "$WORK/list"
# one file of the image, whatever the case of its path and the number of its image (7z lists them as 1/, 2/, 3/ ...)
find_in() { grep -iE "^([0-9]+/)?windows/$1\$" "$WORK/list" | head -1; }
take() { rm -f "$WORK/$2"; mkdir -p "$WORK/x"; 7z e -y -o"$WORK/x" "$WIM" "$1" >/dev/null 2>&1 || true; mv "$WORK/x/"* "$WORK/$2"; }
style() { take "$1" "$2.msstyles"; python3 "$HERE/msstyles-import.py" "$WORK/$2.msstyles" "$2" | tail -1; }
paper() { [ -n "$1" ] || return 0; mkdir -p "$DATA/longhorn"; take "$1" "$2"; cp "$WORK/$2" "$DATA/longhorn/$2"; hd "$2"; }
# the wallpapers are 1600x1200 or 800x600: with realesrgan-ncnn-vulkan (optional) a sharper large copy goes to longhorn/hd/, which the
# themes prefer. One that is already there stays (delete it to have it made again); without the tool the original is used.
hd() {
	o=$DATA/longhorn/hd/$1
	[ ! -s "$o" ] && command -v realesrgan-ncnn-vulkan >/dev/null 2>&1 || return 0
	echo "== a larger copy of the wallpaper (realesrgan)"
	set -- "$1" -i "$DATA/longhorn/$1" -o "$WORK/hd.png" -n realesrgan-x4plus -s 4
	n=$1; shift
	for m in /usr/share/realesrgan-ncnn-vulkan/models /usr/share/realesrgan-ncnn-vulkan; do [ ! -f "$m/realesrgan-x4plus.param" ] || { set -- "$@" -m "$m"; break; }; done
	mkdir -p "$DATA/longhorn/hd"
	if realesrgan-ncnn-vulkan "$@" >/dev/null 2>&1 && [ -s "$WORK/hd.png" ] &&
	   python3 -c 'import sys
from PIL import Image
i = Image.open(sys.argv[1]).convert("RGB"); i.thumbnail((3840, 3840), Image.LANCZOS); i.save(sys.argv[2], "JPEG", quality=93)' "$WORK/hd.png" "$WORK/hd.jpg"
	then cp "$WORK/hd.jpg" "$o"; else echo "   it did not work (no Vulkan?): the theme uses $n as it is"; fi
	rm -f "$WORK/hd.png" "$WORK/hd.jpg"
}

# the build's own icons, branding (winver's banner, System Properties' monitor) and logon screen, in the styles named
art() {
	mkdir -p "$WORK/art"
	for f in ${ART:-} system32/logonui.exe system32/authui.dll system32/shell32.dll system32/imageres.dll system32/appwiz.cpl system32/nusrmgr.cpl system32/winbrand.dll branding/basebrd/basebrd.dll branding/shellbrd/shellbrd.dll; do
		p=$(find_in "$(printf %s "$f" | sed 's/\./\\./g')"); [ -z "$p" ] || printf '%s\n' "$p"
	done > "$WORK/artlist"
	# build 5259 keeps the branding with its editions' packages only
	grep -q 'basebrd\.dll$' "$WORK/artlist" || grep -iE '(^|/)packages/[^/]*branding-(base-ultimate|shell-pro)_[^/]*/(base|shell)brd\.dll$' "$WORK/list" >> "$WORK/artlist" || true
	7z e -y -o"$WORK/art" "$WIM" -i@"$WORK/artlist" >/dev/null 2>&1 || true
	python3 "$HERE/longhorn-art.py" "$WORK/art" "$@"
}

# the wallpapers of the build, for the "Longhorn" group in Personalization
papers() { python3 "$HERE/longhorn-wallpapers.py" --label "$BUILD" "$WIM" || true; }

# build 4066, Server: a disc as Windows XP's, each file compressed by itself in I386
if [ -n "$SERVER" ]; then
	echo "== build 4066's Slate (Server)"
	mkdir -p "$WORK/cab" "$WORK/art"
	for f in SLATE.MS_ LOGONUI.EX_ SHELL32.DL_ IMAGERES.DL_ APPWIZ.CP_ NUSRMGR.CP_ WINBRAND.DL_ SHELLBRD.DL_ BASEBRD.DL_ WINXP.JP_; do echo "I386/$f"; done > "$WORK/want"
	7z e -y -o"$WORK/cab" "$SRC" -i@"$WORK/want" >/dev/null 2>&1 || true
	for f in "$WORK"/cab/*; do 7z e -y -o"$WORK/art" "$f" >/dev/null 2>&1 || true; done
	[ -s "$WORK/art/slate.mst" ] && [ -s "$WORK/art/winxp.jpg" ] || { echo "its files did not come out of $SRC" >&2; exit 1; }
	mv "$WORK/art/slate.mst" "$WORK/slate.msstyles"
	python3 "$HERE/msstyles-import.py" "$WORK/slate.msstyles" longhorn-slate-4066 | tail -1
	mkdir -p "$DATA/longhorn"; cp "$WORK/art/winxp.jpg" "$DATA/longhorn/server-4066.jpg"; hd server-4066.jpg
	python3 "$HERE/longhorn-art.py" "$WORK/art" longhorn-slate-4066
	BUILD=4066; papers
	echo "done: pick a Longhorn theme in Personalization > Theme"; exit 0
fi

T='resources/themes'
PLEX=$(find_in "$T/plex/plex\.msstyles"); SLATE=$(find_in "$T/slate/slate\.msstyles"); JADE=$(find_in "$T/jade/jade\.msstyles")
LUNA=$(find_in "$T/luna/luna\.msstyles"); BETA=$(find_in "$T/aero/aero\.msstyles"); GRASS=$(find_in 'web/wallpaper/longhorn\.jpg'); FISH=$(find_in 'web/wallpaper/underwat\.jpg')
if [ -n "$PLEX" ]; then
	echo "== build 4029's Plex"; BUILD=4029
	style "$PLEX" longhorn-plex; paper "$(find_in 'i386/lnghrnm5\.jpg')" plex.jpg
	art longhorn-plex
elif [ -n "$SLATE" ] && [ -z "$JADE" ]; then
	echo "== build 4053's Slate"; BUILD=4053
	style "$SLATE" longhorn-slate-4053; paper "$(find_in 'i386/lnghrnm6\.jpg')" slate-4053.jpg
	art longhorn-slate-4053
elif [ -n "$BETA" ] && [ -n "$GRASS" ] && [ -n "$FISH" ]; then    # nearly Vista: longhorn.jpg is a mountain lake by now
	echo "== build 5259's Aero"; BUILD=5259
	style "$BETA" vista-5259; paper "$GRASS" 5259.jpg; paper "$FISH" 5259-fish.jpg
	ART=resources/themes/aero/aero.msstyles art vista-5259
elif [ -n "$BETA" ] && [ -n "$GRASS" ] && [ -n "$LUNA" ]; then    # Beta 1 no longer has XP's Luna beside it
	echo "== build 5048's style"; BUILD=5048
	style "$BETA" longhorn-5048; paper "$GRASS" 5048.jpg
	art longhorn-5048
elif [ -n "$BETA" ] && [ -n "$GRASS" ]; then                     # Vista's own media has an Aero too, but not this wallpaper
	echo "== Beta 1's Aero"; BUILD=5112
	style "$BETA" longhorn-aero-beta1; paper "$GRASS" aero-beta1.jpg
	art longhorn-aero-beta1
elif [ -n "$SLATE" ]; then
	echo "== build 4074's Slate and Jade"; BUILD=4074
	style "$SLATE" longhorn-slate; style "$JADE" longhorn-jade; paper "$(find_in 'i386/lnghrnm6\.jpg')" lnghrnm6.jpg
	[ -z "$AERO" ] || python3 "$HERE/msstyles-import.py" "$AERO" longhorn-aero | tail -1
	art longhorn-slate longhorn-jade longhorn-aero
else
	echo "no style this script knows in this image (builds 4029, 4053, 4066, 4074, 5048, 5112 and 5259)" >&2; exit 1
fi

if [ -n "$JADE" ]; then
# Slate's taskbar for the others, as the build shows it
S=$DATA/styles/longhorn-slate
for o in longhorn-jade longhorn-aero; do
	D=$DATA/styles/$o
	[ -d "$D" ] || continue
	rm -rf "$D/taskbar"; cp -r "$S/taskbar" "$D/taskbar"
	grep -v '^taskbar/' "$D/style.ini" > "$WORK/ini"; grep '^taskbar/' "$S/style.ini" >> "$WORK/ini"; cp "$WORK/ini" "$D/style.ini"
done
fi
papers
echo "done: pick a Longhorn theme in Personalization > Theme"
