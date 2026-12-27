#!/bin/sh
# Windows Help and Support artwork, from your own Vista install image, into local-assets/wayhorn/help:
#   toolbar.png    HelpPane.exe bitmap 2: Home, Print, Browse Help, Ask (4 x 24 px, 32-bit alpha)
#   ask.png        HelpPane.exe bitmap 133: "Ask someone" (magenta made transparent)
#   offline.png    HelpPane.exe bitmap 177, third image: Offline Help
#   search.png     HelpPane.exe bitmap 407, first image: the search box's magnifier
#   basics.png toc.png security.png whatsnew.png troubleshoot.png online.png   the home page icons (PNGs inside artico.h1s)
#   icon_16.png icon_32.png icon_48.png   the program's icon (the blue question mark)
#   arrow.png      the green arrow of "Use -> Windows Remote Assistance" (a PNG inside resources.H1S)
#   usage: tools/extract-help-assets.sh [install.wim] [image-index]      needs: wimlib-imagex, icoutils (wrestool, icotool), Pillow
set -e
# a relative path on the command line is relative to where you started the script: resolve it before moving to the project root
WIM=${1:-}; case $WIM in ""|/*) ;; *) WIM=$PWD/$WIM ;; esac
cd "$(dirname "$0")/.."
WIM=${WIM:-local-assets/.work/install.wim}; IDX=${2:-4}
# the disc's language (en-US, fr-FR, it-IT...): its texts and a few pictures are in folders of that name
L=$(wimlib-imagex info "$WIM" "$IDX" 2>/dev/null | sed -n 's/^Default Language:[[:space:]]*//p' | tr -d ' '); L=${L:-en-US}
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
wimlib-imagex extract "$WIM" "$IDX" /Windows/HelpPane.exe "/Windows/Help/Windows/$L/artico.h1s" \
	"/Windows/Help/Help/$L/resources.H1S" --dest-dir="$T" >/dev/null
for n in 2 133 177 407; do wrestool -x -t 2 -n $n -o "$T/b$n.bmp" "$T/HelpPane.exe"; done
mkdir -p local-assets/wayhorn/help
wrestool -x --type=14 "$T/HelpPane.exe" -o "$T/g.ico" 2>/dev/null
for sz in 16 32 48; do icotool -x -w $sz -b 32 -o "local-assets/wayhorn/help/icon_$sz.png" "$T/g.ico" 2>/dev/null; done
python3 - "$T" local-assets/wayhorn/help <<'P'
import struct, sys
from PIL import Image
T, OUT = sys.argv[1], sys.argv[2]

def bmp(n):                                  # Pillow drops the alpha of 32-bit BI_RGB bitmaps: read those by hand
    d = open('%s/b%d.bmp' % (T, n), 'rb').read()
    off = struct.unpack_from('<I', d, 10)[0]; w, h, _, bpp = struct.unpack_from('<iiHH', d, 18)
    if bpp != 32: return Image.open('%s/b%d.bmp' % (T, n)).convert('RGBA')
    im = Image.new('RGBA', (w, abs(h))); px = im.load()
    for y in range(abs(h)):
        row = off + (abs(h) - 1 - y if h > 0 else y) * w * 4
        for x in range(w):
            b, g, r, a = d[row + x * 4: row + x * 4 + 4]; px[x, y] = (r, g, b, a)
    return im

def key(im, rgb):
    px = im.load()
    for y in range(im.height):
        for x in range(im.width):
            if px[x, y][:3] == rgb: px[x, y] = (0, 0, 0, 0)
    return im

bmp(2).save(OUT + '/toolbar.png')
key(bmp(133), (255, 0, 255)).save(OUT + '/ask.png')
bmp(177).crop((32, 0, 48, 16)).save(OUT + '/offline.png')
bmp(407).crop((0, 0, 16, 16)).save(OUT + '/search.png')

def pngs(path):                              # the help files keep their pictures as plain PNGs, one after the other
    d = open(path, 'rb').read(); i = 0; out = []
    while True:
        i = d.find(b'\x89PNG\r\n\x1a\n', i)
        if i < 0: return out
        p = i + 8
        while p + 8 <= len(d):
            n, t = struct.unpack('>I4s', d[p:p + 8]); p += 12 + n
            if t == b'IEND': break
        out.append(d[i:p]); i = p

import io
art = pngs(T + '/artico.h1s')
for k, name in zip(range(23, 29), ('basics', 'toc', 'security', 'whatsnew', 'troubleshoot', 'online')):
    Image.open(io.BytesIO(art[k])).convert('RGBA').save('%s/%s.png' % (OUT, name))
res = pngs(T + '/resources.H1S')
Image.open(io.BytesIO(res[9])).convert('RGBA').save(OUT + '/arrow.png')
P
echo "help artwork: local-assets/wayhorn/help"
