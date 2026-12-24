#!/bin/sh
# The Longhorn themes (Personalization > Theme: Longhorn Slate, Longhorn Jade, Longhorn Aero) from YOUR OWN Windows
# Longhorn build 4074 media.
#
#   tools/setup-longhorn.sh /path/to/longhorn_4074.iso|install.wim [aero.msstyles]
#       aero.msstyles: optional, the "patched Aero" style made for 4074 (it is not in the build); without it there is no
#       Longhorn Aero theme
#
# It takes from the image Slate and Jade (WINDOWS/Resources/Themes) and the build's wallpaper (WINDOWS/I386/lnghrnm6.jpg,
# the green leaves), imports the styles with tools/msstyles-import.py into ~/.local/share/wayhorn/styles/longhorn-*, and
# puts the wallpaper in ~/.local/share/wayhorn/longhorn/. In build 4074 the taskbar and its Start button look the same
# whatever the style (checked in the VM: Slate's), so Jade and Aero get Slate's taskbar too.
# Everything stays in your home: it is Microsoft's artwork, never published.
# needs: 7z (build 4074's install.wim is older than what wimlib reads), icoutils (wrestool), python3 with Pillow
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

WIM=$SRC
case $SRC in
	*.iso|*.ISO) echo "== the image out of the ISO"; 7z e -y -o"$WORK" "$SRC" sources/install.wim >/dev/null; WIM=$WORK/install.wim ;;
esac
[ -s "$WIM" ] || { echo "no sources/install.wim in $SRC" >&2; exit 1; }

# the image that has the themes: 7z lists the images of a WIM as 1/, 2/, 3/ ...
P=$(7z l "$WIM" 2>/dev/null | grep -o '[^ ]*WINDOWS/Resources/Themes/Slate/slate\.msstyles$' | head -1)
[ -n "$P" ] || { echo "no Slate theme in this image: is it Longhorn build 4074?" >&2; exit 1; }
ROOT=${P%WINDOWS/Resources/Themes/Slate/slate.msstyles}
echo "== Slate, Jade and the wallpaper"
7z e -y -o"$WORK" "$WIM" "${ROOT}WINDOWS/Resources/Themes/Slate/slate.msstyles" "${ROOT}WINDOWS/Resources/Themes/Jade/jade.msstyles" \
	"${ROOT}WINDOWS/I386/lnghrnm6.jpg" >/dev/null
mkdir -p "$DATA/longhorn"
[ -s "$WORK/lnghrnm6.jpg" ] && cp "$WORK/lnghrnm6.jpg" "$DATA/longhorn/lnghrnm6.jpg"

echo "== importing"
python3 "$HERE/msstyles-import.py" "$WORK/slate.msstyles" longhorn-slate | tail -1
python3 "$HERE/msstyles-import.py" "$WORK/jade.msstyles" longhorn-jade | tail -1
[ -z "$AERO" ] || python3 "$HERE/msstyles-import.py" "$AERO" longhorn-aero | tail -1

# Slate's taskbar for the others, as the build shows it
S=$DATA/styles/longhorn-slate
for o in longhorn-jade longhorn-aero; do
	D=$DATA/styles/$o
	[ -d "$D" ] || continue
	rm -rf "$D/taskbar"; cp -r "$S/taskbar" "$D/taskbar"
	grep -v '^taskbar/' "$D/style.ini" > "$WORK/ini"; grep '^taskbar/' "$S/style.ini" >> "$WORK/ini"; cp "$WORK/ini" "$D/style.ini"
done
echo "done: pick a Longhorn theme in Personalization > Theme"
