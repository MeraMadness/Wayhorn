#!/bin/sh
# Pull the Snipping Tool artwork (toolbar bitmaps, app icon, snip cursors) out of your own Vista install.wim into
# local-assets/wayhorn/snip. Private use only; local-assets/ is gitignored.
#   needs: wimlib-imagex, wrestool + icotool (icoutils), python3 with Pillow
#   usage: tools/extract-snip-assets.sh [path/to/install.wim] [image index, default 4 = Ultimate]
set -e
# a relative path on the command line is relative to where you started the script: resolve it before moving to the project root
WIM=${1:-}; case $WIM in ""|/*) ;; *) WIM=$PWD/$WIM ;; esac
cd "$(dirname "$0")/.."
WIM=${WIM:-local-assets/.work/install.wim}
IDX=${2:-4}
SRC=local-assets/.work/snip-src
RES=local-assets/.work/snip-res
OUT=local-assets/wayhorn/snip
mkdir -p "$SRC" "$RES" "$OUT"
[ -f "$SRC/SnippingTool.exe" ] || wimlib-imagex extract "$WIM" "$IDX" "/Windows/System32/SnippingTool.exe" --dest-dir="$SRC" --nullglob >/dev/null
for t in 2 12 14; do wrestool -x -t$t "$SRC/SnippingTool.exe" -o "$RES" 2>/dev/null || true; done
python3 -I - "$RES" "$OUT" <<'PY'
import sys, os, subprocess
from PIL import Image
res, out = sys.argv[1:3]
def keyed(src, dst):   # the bitmaps use black as the transparent colour
    im = Image.open(src).convert("RGBA")
    px = im.load()
    for y in range(im.height):
        for x in range(im.width):
            if px[x, y][:3] == (0, 0, 0): px[x, y] = (0, 0, 0, 0)
    im.save(dst)
keyed(f"{res}/SnippingTool.exe_2_130.bmp", f"{out}/main.png")        # New, Cancel, Options (24 px each)
keyed(f"{res}/SnippingTool.exe_2_131.bmp", f"{out}/main_dis.png")    # the same, disabled
keyed(f"{res}/SnippingTool.exe_2_134.bmp", f"{out}/edit.png")        # New, Save, Copy, Send, Pen, Highlighter, Eraser
for i, name in ((5, "app256"), (6, "app48"), (8, "app24")):
    subprocess.run(["icotool", "-x", "-i", str(i), "-o", f"{out}/{name}.png", f"{res}/SnippingTool.exe_14_165.ico"],
                   stderr=subprocess.DEVNULL)
for n in (217, 218):
    subprocess.run(["icotool", "-x", "-c", "-o", f"{out}/cursor{n}.png", f"{res}/SnippingTool.exe_12_{n}.cur"],
                   stderr=subprocess.DEVNULL)
print("snip assets in", out)
PY
