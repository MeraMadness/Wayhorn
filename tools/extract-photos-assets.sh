#!/bin/sh
# Pull the Windows Photo Gallery artwork (toolbar glyphs, tree icons, tag/rating stars, viewer controls, film-strip frames)
# out of your own Vista install.wim into local-assets/wayhorn/photos. Private use only; local-assets/ is gitignored.
#   needs: wimlib-imagex, wrestool + icotool (icoutils), python3 with Pillow
#   usage: tools/extract-photos-assets.sh [path/to/install.wim] [image index, default 4 = Ultimate]
set -e
# a relative path on the command line is relative to where you started the script: resolve it before moving to the project root
WIM=${1:-}; case $WIM in ""|/*) ;; *) WIM=$PWD/$WIM ;; esac
cd "$(dirname "$0")/.."
WIM=${WIM:-local-assets/.work/install.wim}
IDX=${2:-4}
SRC=local-assets/.work/pg-src
RES=local-assets/.work/pg-res
OUT=local-assets/wayhorn/photos
P="/Program Files/Windows Photo Gallery"
# the disc's language (en-US, fr-FR, it-IT...): its texts and a few pictures are in folders of that name
L=$(wimlib-imagex info "$WIM" "$IDX" 2>/dev/null | sed -n 's/^Default Language:[[:space:]]*//p' | tr -d ' '); L=${L:-en-US}
mkdir -p "$SRC" "$RES"/bmp "$RES"/ico "$RES"/png "$OUT"/png "$OUT"/bmp "$OUT"/ico
[ -f "$SRC/PhotoViewer.dll" ] || wimlib-imagex extract "$WIM" "$IDX" "$P/PhotoLibraryResources.dll" "$P/PhotoViewer.dll" "$P/WindowsPhotoGallery.exe" "$P/$L/PhotoLibraryResources.dll.mui" "$P/$L/PhotoViewer.dll.mui" "$P/$L/WindowsPhotoGallery.exe.mui" --dest-dir="$SRC" --nullglob >/dev/null
for d in PhotoLibraryResources PhotoViewer; do
  mkdir -p "$RES/png/$d"
  wrestool --raw -x -t PNG "$SRC/$d.dll" -o "$RES/png/$d" 2>/dev/null || true
  wrestool -x -t2 "$SRC/$d.dll" -o "$RES/bmp" 2>/dev/null || true
  wrestool -x -t14 "$SRC/$d.dll" -o "$RES/ico" 2>/dev/null || true
done
wrestool -x -t14 "$SRC/WindowsPhotoGallery.exe" -o "$RES/ico" 2>/dev/null || true
for f in "$RES"/ico/*.ico; do icotool -x -o "$OUT/ico" "$f" 2>/dev/null || true; done
python3 -I - "$RES" "$OUT" <<'PY'
import glob, os, sys
from PIL import Image
R, O = sys.argv[1], sys.argv[2]
for f in sorted(glob.glob(R + '/png/*/*')):
    d = f.split('/')[-2]; n = f.split('_')[-1].split('.')[0]
    try:
        im = Image.open(f).convert('RGBA'); im.save(f'{O}/png/{'lib' if d.startswith('PhotoLib') else 'view'}_{n}.png')
    except Exception: pass
for f in sorted(glob.glob(R + '/bmp/*.bmp')):
    n = os.path.basename(f).replace('.bmp', '').replace('.dll_2_', '_')
    try: Image.open(f).convert('RGBA').save(f'{O}/bmp/{n}.png')
    except Exception: pass
PY
echo "Wayhorn Photo Gallery art in $OUT"
# the navigation-tree icons: 24 sprites of 16 px in bitmap 205 (magenta = transparent); 0 all, 1 tags, 2 folder+media, 3 date taken,
# 4 camera, 5 star, 6 pictures, 7 videos, 8 new tag, 9 untagged, 10 tag, 12 folder, 13 pictures folder, 14 videos folder, 19 year, 20 month, 21 day, 22 star, 23 grey star
mkdir -p "$OUT/ui"
python3 -I - "$OUT" <<'PY'
import sys
from PIL import Image
O = sys.argv[1]
im = Image.open(f'{O}/bmp/PhotoLibraryResources_205.png').convert('RGBA'); px = im.load()
for y in range(im.height):
    for x in range(im.width):
        if px[x, y][:3] == (255, 0, 255): px[x, y] = (0, 0, 0, 0)
for i in range(im.width // 16): im.crop((i * 16, 0, i * 16 + 16, 16)).save(f'{O}/ui/t{i}.png')
PY
# the application icon (the flower picture frame) for the title bar and the taskbar button
for f in "$OUT"/ico/WindowsPhotoGallery.exe_14_102_*x32.png; do [ -f "$f" ] || continue; sz=$(echo "$f" | sed 's/.*_\([0-9]*\)x[0-9]*x32.png/\1/'); d="$HOME/.local/share/icons/hicolor/${sz}x${sz}/apps"; mkdir -p "$d"; cp "$f" "$d/wayhorn-photos.png"; done
