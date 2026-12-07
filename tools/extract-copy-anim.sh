#!/bin/sh
# The flying-papers animation of the Copy / Move box, from your own Vista install image: shell32.dll AVI 165,
# 31 frames, written as local-assets/wayhorn/anim/copy_00.png ... copy_30.png (magenta made transparent).
#   usage: tools/extract-copy-anim.sh [install.wim] [image-index]      needs: wimlib-imagex, icoutils (wrestool), ffmpeg, Pillow
set -e
# a relative path on the command line is relative to where you started the script: resolve it before moving to the project root
WIM=${1:-}; case $WIM in ""|/*) ;; *) WIM=$PWD/$WIM ;; esac
cd "$(dirname "$0")/.."
WIM=${WIM:-local-assets/.work/install.wim}; IDX=${2:-4}
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
wimlib-imagex extract "$WIM" "$IDX" /Windows/System32/shell32.dll --dest-dir="$T" >/dev/null
wrestool -x --raw --type=AVI --name=165 "$T/shell32.dll" -o "$T/a.avi"
mkdir "$T/f"; ffmpeg -v error -y -i "$T/a.avi" "$T/f/%02d.png"
mkdir -p local-assets/wayhorn/anim
python3 - "$T/f" <<'P'
import glob, sys
from PIL import Image
for i, f in enumerate(sorted(glob.glob(sys.argv[1] + '/*.png'))):
    im = Image.open(f).convert('RGBA'); px = im.load()
    for y in range(im.height):
        for x in range(im.width):
            r, g, b, a = px[x, y]
            if r > 240 and g < 20 and b > 240: px[x, y] = (0, 0, 0, 0)
    im.save('local-assets/wayhorn/anim/copy_%02d.png' % i)
P
echo "wrote local-assets/wayhorn/anim/"
