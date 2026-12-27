#!/bin/sh
# The AeroVG theme (Personalization > Theme) from YOUR OWN copy of "AeroVG Theme for Windows Vista" by Vishal Gupta (askvg.com):
#
#   tools/setup-aerovg.sh "/path/to/AeroVG Theme for Windows Vista"
#
# It has the theme's own pictures: the black Start button, Explorer's blue curtain, the caption buttons, the
# Start menu and the controls. They go to ~/.local/share/wayhorn/styles/aerovg and stay there: the artwork is its author's and
# Microsoft's, never published. Nothing of the theme is run, its files are only read.
# needs: icoutils (wrestool), python3 with Pillow
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
SRC=${1:?usage: $0 "/path/to/AeroVG Theme for Windows Vista"}
command -v wrestool >/dev/null 2>&1 || { echo "missing tool: wrestool (icoutils)" >&2; exit 1; }
python3 -c "import PIL" 2>/dev/null || { echo "missing: python3 Pillow" >&2; exit 1; }
MS=$(find "$SRC" -type f -iname 'aerovg.msstyles' | head -1); SH=$(find "$SRC" -type f -iname 'shellstyle.dll' | head -1)
[ -n "$MS" ] && [ -n "$SH" ] || { echo "no AeroVG.msstyles and shellstyle.dll under $SRC" >&2; exit 1; }
DIR=${XDG_DATA_HOME:-$HOME/.local/share}/wayhorn/styles/aerovg
python3 "$HERE/msstyles-import.py" "$MS" aerovg | tail -1
python3 - "$MS" "$SH" "$DIR" <<'PY'
import io, os, subprocess, sys
from PIL import Image
ms, sh, out = sys.argv[1:4]
def res(f, t, n): return subprocess.run(['wrestool', '-x', '--raw', '--type=' + t, '--name=' + n, f], capture_output=True, check=True).stdout
def dib(b):                                  # a bitmap resource has no file header
    if b[:2] == b'BM': return Image.open(io.BytesIO(b))
    import struct
    h, bpp, cu = struct.unpack('<I', b[:4])[0], struct.unpack('<H', b[14:16])[0], struct.unpack('<I', b[32:36])[0]
    n = (cu or 1 << bpp) if bpp <= 8 else cu
    return Image.open(io.BytesIO(b'BM' + struct.pack('<IHHI', 14 + len(b), 0, 0, 14 + h + 4 * n) + b))
d = os.path.join(out, 'crystal'); os.makedirs(d, exist_ok=True)
start = Image.open(io.BytesIO(res(ms, 'IMAGE', '872'))).convert('RGBA')          # StartBottom::Button: normal, hot, pressed
start.save(d + '/startbutton.png')
dib(res(sh, '2', '300')).convert('RGB').save(d + '/curtain.png')                  # the command bar with the details under it
dib(res(sh, '2', '200')).convert('RGB').save(d + '/curtain_bar.png')              # the command bar alone
atlas = Image.open(io.BytesIO(res(ms, 'STREAM', '850'))).convert('RGBA')          # DWMWindow's atlas (ATLASRECT)
for name, box in { 'btn_min': (61, 416, 89, 496), 'btn_max': (61, 336, 89, 416), 'btn_close': (61, 614, 107, 694),
                   'glyph_min': (15, 386, 32, 454), 'glyph_max': (15, 454, 32, 522), 'glyph_close': (15, 250, 32, 318), 'glyph_restore': (15, 318, 32, 386) }.items():
    atlas.crop(box).save(d + '/%s.png' % name)
# the importer takes the pictures for windows without glass (a solid blue bar and Start menu): Wayhorn draws the clear ones
for sub in ('start', 'taskbar'):
    for f in os.listdir(os.path.join(out, sub)) if os.path.isdir(os.path.join(out, sub)) else []: os.remove(os.path.join(out, sub, f))
ini = out + '/style.ini'
keep = [l for l in open(ini) if not l.startswith(('crystal', 'start/', 'taskbar/', 'start.', 'taskbar.'))]
open(ini, 'w').write(''.join(keep).rstrip('\n') + '\ncrystal.band=#3C82D8\ncrystal/startbutton.count=3\n')
PY
echo "done: pick AeroVG in Personalization > Theme"
