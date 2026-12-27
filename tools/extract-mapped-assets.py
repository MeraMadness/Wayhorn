#!/usr/bin/env python3
"""Cut the files listed in tools/assets-map.txt out of your own Vista install image into local-assets/wayhorn.
   usage: tools/extract-mapped-assets.py [install.wim] [image index, default 4]
   needs: wimlib-imagex (wimextract), icoutils (wrestool, icotool), python3 with Pillow.  Private use only: local-assets/ is git-ignored."""
import os, shutil, subprocess, sys
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0, HERE); from peres import PE
ROOT = os.path.dirname(HERE)
WIM = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, 'local-assets/.work/install.wim')
IDX = sys.argv[2] if len(sys.argv) > 2 else '4'
OUT = os.environ.get('WAYHORN_MAPPED_OUT') or os.path.join(ROOT, 'local-assets/wayhorn'); WORK = os.path.join(ROOT, 'local-assets/.work/mapped')
os.makedirs(WORK, exist_ok=True)

bins, rows = {}, []
for ln in open(os.path.join(HERE, 'assets-map.txt'), encoding='utf-8'):
    ln = ln.rstrip('\n')
    if not ln or ln.startswith('#'): continue
    f = ln.split('\t')
    if f[0] == 'BIN': bins[f[1]] = f[2]
    else: rows.append(f)

def run(*a):
    return subprocess.run(a, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode

def wim_extract(path, dest_dir):
    os.makedirs(dest_dir, exist_ok=True)
    run('wimextract', WIM, IDX, path, '--dest-dir=' + dest_dir, '--nullglob', '--no-acls')
    p = os.path.join(dest_dir, os.path.basename(path))
    return p if os.path.exists(p) else None

have = {}
def binary(name):
    if name not in have: have[name] = wim_extract(bins[name] + '/' + name, os.path.join(WORK, 'bin'))
    return have[name]

pes = {}
def pe(name):
    b = binary(name)
    if b and name not in pes: pes[name] = PE(b)
    return pes.get(name)

def nine(im, w, h, l, r, t, b):         # corners as they are, sides and middle stretched
    out = Image.new('RGBA', (w, h)); sx, sy, dx, dy = (0, l, im.width - r, im.width), (0, t, im.height - b, im.height), (0, l, w - r, w), (0, t, h - b, h)
    for j in range(3):
        for i in range(3):
            if dx[i + 1] > dx[i] and dy[j + 1] > dy[j]: out.paste(im.crop((sx[i], sy[j], sx[i + 1], sy[j + 1])).resize((dx[i + 1] - dx[i], dy[j + 1] - dy[j]), Image.NEAREST), (dx[i], dy[j]))
    return out

def save_png(src, dest):
    os.makedirs(os.path.dirname(dest), exist_ok=True)
    Image.open(src).convert('RGBA').save(dest)

ok = bad = 0
for r in rows:
    kind, dest = r[0], os.path.join(OUT, r[1]); good = False
    try:
        if kind == 'wim':
            p = wim_extract(r[2], os.path.join(WORK, 'wim', os.path.dirname(r[2]).lstrip('/')))
            if p: os.makedirs(os.path.dirname(dest), exist_ok=True); shutil.copyfile(p, dest); good = True
        elif kind == 'wimpng':
            p = wim_extract(r[2], os.path.join(WORK, 'wim', os.path.dirname(r[2]).lstrip('/')))
            if p: save_png(p, dest); good = True
        elif kind in ('cell', 'nine', 'net', 'strip'):
            q = pe(r[2]); im = None
            if q and kind == 'net': im = q.net(r[3], int(r[4]))
            elif q and kind == 'strip':
                fr = [q.image(r[3], r[4] % k) for k in range(int(r[5]), int(r[6]) + 1)]
                if all(fr):
                    im = Image.new('RGBA', (sum(f.width for f in fr), fr[0].height)); x = 0
                    for f in fr: im.paste(f, (x, 0)); x += f.width
            elif q and kind == 'cell':
                src = q.image(r[3], r[4], int(r[5])); w, h, x, y = (int(v) for v in r[6:10])
                if src: im = Image.new('RGBA', (w or src.width, h or src.height)); im.paste(src, (-x, -y))
                if im and len(r) > 10:
                    key = tuple(bytes.fromhex(r[10])); px = im.load()
                    for y in range(im.height):
                        for x in range(im.width):
                            if px[x, y][:3] == key: px[x, y] = (0, 0, 0, 0)
            elif q:
                src = q.image(r[3], r[4]); x, y, w, h = (int(v) for v in r[5:9])
                if src: im = nine(src.crop((x, y, x + w, y + h)), *(int(v) for v in r[9:15]))
            if im: os.makedirs(os.path.dirname(dest), exist_ok=True); im.save(dest); good = True
        elif kind == 'theme':             # an IMAGE resource of a visual style: a PNG with premultiplied alpha, saved straight
            b = binary(r[2])
            if b:
                raw = os.path.join(WORK, 'res', '%s_i_%s.png' % (r[2], r[3])); os.makedirs(os.path.dirname(raw), exist_ok=True)
                run('wrestool', '-x', '--raw', '--type=IMAGE', '--name=' + r[3], '-o', raw, b)
                if os.path.exists(raw):
                    im = Image.open(raw).convert('RGBA'); px = im.load()
                    for y in range(im.height):
                        for x in range(im.width):
                            R, G, B, A = px[x, y]
                            if 0 < A < 255: px[x, y] = (min(255, R * 255 // A), min(255, G * 255 // A), min(255, B * 255 // A), A)
                    os.makedirs(os.path.dirname(dest), exist_ok=True); im.save(dest); good = True
        elif kind == 'bmp32':             # a 32-bit bitmap with its own alpha (straight BGRA, bottom-up), as toolbar strips are
            b = binary(r[2])
            if b:
                bmp = os.path.join(WORK, 'res', '%s_b32_%s.bmp' % (r[2], r[3])); os.makedirs(os.path.dirname(bmp), exist_ok=True)
                run('wrestool', '-x', '-t', '2', '-n', r[3], '-o', bmp, b)
                if os.path.exists(bmp):
                    import struct
                    d = open(bmp, 'rb').read(); off = struct.unpack_from('<I', d, 10)[0]; w, h = struct.unpack_from('<ii', d, 18); bpp = struct.unpack_from('<H', d, 28)[0]
                    if bpp == 32:
                        im = Image.new('RGBA', (w, abs(h))); px = im.load()
                        for y in range(abs(h)):
                            row = off + y * w * 4; yy = abs(h) - 1 - y if h > 0 else y
                            for x in range(w):
                                B, G, R, A = d[row + x * 4: row + x * 4 + 4]; px[x, yy] = (R, G, B, A)
                        os.makedirs(os.path.dirname(dest), exist_ok=True); im.save(dest); good = True
                    else: save_png(bmp, dest); good = True
        elif kind == 'bmpkey':            # a bitmap whose magenta is its transparency
            b = binary(r[2])
            if b:
                bmp = os.path.join(WORK, 'res', '%s_b_%s.bmp' % (r[2], r[3])); os.makedirs(os.path.dirname(bmp), exist_ok=True)
                run('wrestool', '-x', '-t', '2', '-n', r[3], '-o', bmp, b)
                if os.path.exists(bmp):
                    im = Image.open(bmp).convert('RGBA'); px = im.load()
                    for y in range(im.height):
                        for x in range(im.width):
                            if px[x, y][:3] == (255, 0, 255): px[x, y] = (0, 0, 0, 0)
                    os.makedirs(os.path.dirname(dest), exist_ok=True); im.save(dest); good = True
        elif kind in ('icon', 'bmp'):
            b = binary(r[2]); tag = '%s_%s_%s' % (r[2], 'g' if kind == 'icon' else 'b', r[3])
            if b:
                if kind == 'icon':
                    ico = os.path.join(WORK, 'res', tag + '.ico')
                    if not os.path.exists(ico):
                        os.makedirs(os.path.dirname(ico), exist_ok=True)
                        run('wrestool', '-x', '-t', '14', '-n', r[3], '-o', ico, b)
                    size = int(r[4]); d = os.path.join(WORK, 'res', tag + '_png'); shutil.rmtree(d, ignore_errors=True); os.makedirs(d)
                    run('icotool', '-x', '-o', d, ico)
                    pngs = sorted(os.listdir(d))
                    best = None
                    for p in pngs:        # the 32-bit image of the wanted size (the largest when size is 0)
                        try: w = Image.open(os.path.join(d, p)).size[0]
                        except Exception: continue
                        bpp = int(p.rsplit('x', 1)[1].split('.')[0]) if p.count('x') >= 2 else 0
                        if (size == 0 and (best is None or w > best[0])) or (size and w == size and bpp == 32): best = (w, p)
                    if best is None and size:
                        for p in pngs:
                            try: w = Image.open(os.path.join(d, p)).size[0]
                            except Exception: continue
                            if w == size: best = (w, p)
                    if best: save_png(os.path.join(d, best[1]), dest); good = True
                else:
                    bmp = os.path.join(WORK, 'res', tag + '.bmp')
                    os.makedirs(os.path.dirname(bmp), exist_ok=True)
                    run('wrestool', '-x', '-t', '2', '-n', r[3], '-o', bmp, b)
                    if os.path.exists(bmp): save_png(bmp, dest); good = True
    except Exception as e:
        print('  error', r[1], e)
    if good: ok += 1
    else: bad += 1; print('  not produced:', r[1])
print('mapped assets: %d made, %d not' % (ok, bad))
