#!/usr/bin/env python3
# The Copy / Move / Delete box's art, from shell32.dll and aero.msstyles of your own Vista: see tools/extract-copy-anim.sh
#   tools/extract-copy-anim.py shell32.dll aero.msstyles OUTDIR
import io, os, struct, subprocess, sys
from PIL import Image

dll, style, out = sys.argv[1:4]
os.makedirs(out, exist_ok=True)

def res(f, t, name):
    d = subprocess.run(['wrestool', '-x', '--raw', '--type=' + t, '--name=' + str(name), f], capture_output=True).stdout
    if not d: sys.exit('%s: no resource %s %s' % (f, t, name))
    return d

# the header's six vector films: 200 working, 201 copying, 202 moving, 203 applying properties, 204 recycling, 205 deleting
for n in range(200, 206): open(os.path.join(out, 'ftr%d.bin' % n), 'wb').write(res(dll, 'FTR', n))

# the window's icon: group 16752, its 32 px picture (Vista itself shrinks this one to 16)
grp = res(dll, '14', 16752); n, = struct.unpack_from('<H', grp, 4)
for i in range(n):
    w, h, _c, _r, _p, bits, size, rid = struct.unpack_from('<BBBBHHIH', grp, 6 + 14 * i)
    if w == 32 and bits == 32:
        ico = b'\0\0\1\0\1\0' + grp[6 + 14 * i:6 + 14 * i + 12] + struct.pack('<I', 22) + res(dll, '3', rid)
        im = Image.open(io.BytesIO(ico)).convert('RGBA')
        im.save(os.path.join(out, 'progress_32.png')); im.convert('RGBa').resize((16, 16), Image.BOX).convert('RGBA').save(os.path.join(out, 'progress_16.png'))

# the bar (its glass, the green, the light that runs along it) and the round arrow of "More information"
for n, name in ((618, 'bar'), (626, 'fill'), (634, 'light'), (576, 'more_0'), (578, 'more_1'), (580, 'more_2'), (582, 'less_0'), (584, 'less_1'), (586, 'less_2')):
    im = Image.open(io.BytesIO(res(style, 'IMAGE', n))).convert('RGBA'); px = list(zip(*[iter(im.tobytes())] * 4))
    if all(max(p[:3]) <= p[3] for p in px):                      # the style keeps its half-clear pictures premultiplied
        im = Image.frombytes('RGBA', im.size, b''.join(bytes([*(min(255, round(c * 255 / p[3])) for c in p[:3]), p[3]]) if p[3] else b'\0' * 4 for p in px))
    im.save(os.path.join(out, name + '.png'))
