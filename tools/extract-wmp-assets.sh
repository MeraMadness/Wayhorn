#!/bin/sh
# Pull the Windows Media Player 11 artwork (transport orbs, sliders, disc and library icons, stars, nav button
# strips) out of your own Vista install.wim into local-assets/wayhorn/wmp. Private use only; local-assets/ is gitignored.
#   needs: wimlib-imagex, wrestool + icotool (icoutils), python3 with Pillow
#   usage: tools/extract-wmp-assets.sh [path/to/install.wim] [image index, default 4 = Ultimate]
set -e
# a relative path on the command line is relative to where you started the script: resolve it before moving to the project root
WIM=${1:-}; case $WIM in ""|/*) ;; *) WIM=$PWD/$WIM ;; esac
cd "$(dirname "$0")/.."
WIM=${WIM:-local-assets/.work/install.wim}
IDX=${2:-4}
SRC=local-assets/.work/wmp-src
RES=local-assets/.work/wmp-res
OUT=local-assets/wayhorn/wmp
mkdir -p "$SRC" "$RES"/bmp "$RES"/ico "$RES"/t257 "$OUT"/png "$OUT"/gif "$OUT"/bmp "$OUT"/ico
[ -f "$SRC/wmploc.DLL" ] || wimlib-imagex extract "$WIM" "$IDX" /Windows/System32/wmp.dll /Windows/System32/wmploc.DLL /Windows/System32/wmpshell.dll --dest-dir="$SRC" --nullglob >/dev/null
wrestool -x -t2 "$SRC/wmploc.DLL" -o "$RES/bmp" 2>/dev/null || true
wrestool -x -t14 "$SRC/wmploc.DLL" -o "$RES/ico" 2>/dev/null || true
wrestool -x -t14 "$SRC/wmp.dll" -o "$RES/ico" 2>/dev/null || true
wrestool --raw -x -t257 "$SRC/wmploc.DLL" -o "$RES/t257" 2>/dev/null || true   # resource type 257 holds the PNG/GIF art
for f in "$RES"/ico/*.ico; do icotool -x -o "$OUT/ico" "$f" 2>/dev/null || true; done
python3 -I - "$RES" "$OUT" <<'PY'
import glob, os, shutil, sys
from PIL import Image
R, O = sys.argv[1], sys.argv[2]
for f in sorted(glob.glob(R + '/t257/*')):
    n = f.split('_')[-1]; b = open(f, 'rb').read(4)
    if b == b'\x89PNG': shutil.copy(f, f'{O}/png/{n}.png')
    elif b[:3] == b'GIF': Image.open(f).convert('RGBA').save(f'{O}/gif/{n}.png')
for f in sorted(glob.glob(R + '/bmp/*.bmp')):
    n = os.path.basename(f).replace('wmploc.DLL_2_', '').rsplit('.bmp', 1)[0].replace('.BMP', '')
    try: Image.open(f).convert('RGBA').save(f'{O}/bmp/{n}.png')
    except Exception: pass
PY
echo "Wayhorn Media Player art in $OUT"
# the navigation-tree icons come from the 16 px sprite strip (bitmap 1010, magenta = transparent) and the calendar icon group 476
mkdir -p "$OUT/ui"
python3 -I - "$OUT" <<'PY'
import sys, glob, shutil
from PIL import Image
O = sys.argv[1]
im = Image.open(f'{O}/bmp/1010.png').convert('RGBA'); px = im.load()
for y in range(im.height):
    for x in range(im.width):
        if px[x, y][:3] == (255, 0, 255): px[x, y] = (0, 0, 0, 0)
for k, i in {'playlist': 0, 'songs': 3, 'note': 3, 'genre': 4, 'album': 6, 'video': 8, 'artist': 9}.items(): im.crop((i * 16, 0, i * 16 + 16, 16)).save(f'{O}/ui/{k}.png')
f = glob.glob(f'{O}/ico/*_14_476_*_16x16x32.png')
if f:
    for k in ('year', 'recent'): shutil.copy(f[0], f'{O}/ui/{k}.png')
PY
# the application icon (orange Media Player) for the window title bar and the taskbar button
for f in "$OUT"/ico/wmploc.DLL_14_102_*x32.png; do [ -f "$f" ] || continue; sz=$(echo "$f" | sed 's/.*_\([0-9]*\)x[0-9]*x32.png/\1/'); d="$HOME/.local/share/icons/hicolor/${sz}x${sz}/apps"; mkdir -p "$d"; cp "$f" "$d/wayhorn-wmp.png"; done
