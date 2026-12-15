#!/bin/sh
# Pull Vista's logon/lock backgrounds out of your own install.wim (imageres.dll resources 5031-5041) into
# local-assets/wayhorn/logon, with the busy circle of "Logging off..." / "Shutting down..." (PNG 5023: 18 frames of 20x20).
# The "Windows Vista Ultimate" logo.png there was cut from a screenshot of a real Vista lock screen.
# Private use only; local-assets/ is gitignored.   needs: wimlib-imagex, wrestool (icoutils), python3 with PIL
set -e
# a relative path on the command line is relative to where you started the script: resolve it before moving to the project root
WIM=${1:-}; case $WIM in ""|/*) ;; *) WIM=$PWD/$WIM ;; esac
cd "$(dirname "$0")/.."
WIM=${WIM:-local-assets/.work/install.wim}; IDX=${2:-4}
SRC=local-assets/.work/uac-src; RES=local-assets/.work/uac-res/img; OUT=local-assets/wayhorn/logon
mkdir -p "$SRC" "$RES" "$OUT"
[ -f "$SRC/imageres.dll" ] || wimlib-imagex extract "$WIM" "$IDX" "/Windows/System32/imageres.dll" --dest-dir="$SRC" --nullglob >/dev/null
wrestool -x --raw "$SRC/imageres.dll" -o "$RES" 2>/dev/null || true
for n in 5031 5033 5034 5035 5036 5039 5041; do cp "$RES/imageres.dll_IMAGE_$n" "$OUT/bg_$n.jpg"; done
# libpng (cairo) refuses Microsoft's encoding of this one: Pillow reads it and writes a plain PNG
python3 -I -c 'import sys; from PIL import Image; Image.open(sys.argv[1]).convert("RGBA").save(sys.argv[2])' \
	"$RES/imageres.dll_PNG_5023" "$OUT/busy_20.png"
echo "logon backgrounds in $OUT"
