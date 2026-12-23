#!/usr/bin/env python3
"""Find, for the "manual" files of tools/assets-manifest.txt, the Vista resource they are identical to, so that
tools/extract-mapped-assets.py can rebuild them from anyone's own Vista image (a developer tool: it needs the binaries
already pulled out of the image into local-assets/.work/allbin/, and the image itself for their paths).

    tools/match-manual-assets.py [--write]      without --write: only report what it would add

It indexes every icon image, bitmap (also with magenta as transparency) and visual-style IMAGE of those binaries, of the
sizes the manual files have, compares each manual file pixel for pixel, and for the ones it finds (a mean difference
under 1 level) prints the assets-map.txt rows (and the BIN rows for binaries the map does not know yet). With --write
it appends them to the map and marks the files "extract-mapped-assets.py" in the manifest.
Needs icoutils (wrestool, icotool), wimlib-imagex and Pillow. Private use only: it reads Microsoft's binaries."""
import os, re, subprocess, sys, tempfile, collections
from PIL import Image, ImageChops, ImageStat

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LA = os.path.join(ROOT, 'local-assets')
BINS = os.path.join(LA, '.work', 'allbin')
WIM = os.path.join(LA, '.work', 'install.wim')
MAP = os.path.join(ROOT, 'tools', 'assets-map.txt')
MAN = os.path.join(ROOT, 'tools', 'assets-manifest.txt')
CACHE = os.path.join(LA, '.work', 'matchidx')

def run(*a): return subprocess.run(a, capture_output=True, text=False)

# found by this script once but not rebuilt identically by extract-mapped-assets.py (an icon with two 256 px images, a
# bitmap the extractor reads differently): left manual
EXCLUDE = {'appicons/cmd_256.png', 'orb.png'}

def manual_files():
    out = []
    for l in open(MAN):
        if l.startswith('#') or not l.strip(): continue
        f = l.rstrip('\n').split('\t')
        if len(f) > 1 and f[1] == 'manual' and f[0] not in EXCLUDE: out.append(f[0])
    return out

def resources(binpath):
    """(type, name) of the binary's resources, as wrestool lists them"""
    r = run('wrestool', '-l', binpath).stdout.decode('latin-1')
    res = []
    for line in r.splitlines():
        t = re.search(r'--type=(\S+)', line); n = re.search(r'--name=(\S+)', line)
        if t and n: res.append((t.group(1).strip("'"), n.group(1).strip("'")))
    return res

def straight(im):
    px = im.load()
    for y in range(im.height):
        for x in range(im.width):
            R, G, B, A = px[x, y]
            if 0 < A < 255: px[x, y] = (min(255, R * 255 // A), min(255, G * 255 // A), min(255, B * 255 // A), A)
    return im

def index(sizes):
    """every candidate image of a wanted size: (kind, binary, name, size, Image)"""
    cands = []
    os.makedirs(CACHE, exist_ok=True)
    names = sorted(os.listdir(BINS))
    for k, bn in enumerate(names):
        b = os.path.join(BINS, bn)
        if not os.path.isfile(b): continue
        sys.stderr.write('\r  indexing %d/%d %-40s' % (k + 1, len(names), bn[:40])); sys.stderr.flush()
        for t, n in resources(b):
            try:
                if t == '14':
                    d = os.path.join(CACHE, '%s_g_%s' % (bn, n))
                    if not os.path.isdir(d):
                        os.makedirs(d)
                        ico = d + '.ico'
                        open(ico, 'wb').write(run('wrestool', '-x', '-t', '14', '-n', n, b).stdout)
                        run('icotool', '-x', '-o', d, ico); os.remove(ico)
                    best = {}
                    for p in os.listdir(d):
                        m = re.search(r'_(\d+)x(\d+)x(\d+)\.png$', p)
                        if not m: continue
                        w, bpp = int(m.group(1)), int(m.group(3))
                        if (w, int(m.group(2))) not in sizes: continue
                        if w not in best or bpp > best[w][0]: best[w] = (bpp, p)
                    for w, (bpp, p) in best.items():
                        cands.append(('icon', bn, n, w, Image.open(os.path.join(d, p)).convert('RGBA')))
                elif t == '2':
                    f = os.path.join(CACHE, '%s_b_%s.bmp' % (bn, n))
                    if not os.path.exists(f): open(f, 'wb').write(run('wrestool', '-x', '-t', '2', '-n', n, b).stdout)
                    try: im = Image.open(f)
                    except Exception: continue
                    if im.size not in sizes: continue
                    im = im.convert('RGBA'); cands.append(('bmp', bn, n, 0, im))
                    k2 = im.copy(); px = k2.load()
                    for y in range(k2.height):
                        for x in range(k2.width):
                            if px[x, y][:3] == (255, 0, 255): px[x, y] = (0, 0, 0, 0)
                    cands.append(('bmpkey', bn, n, 0, k2))
                elif t == 'IMAGE':
                    f = os.path.join(CACHE, '%s_i_%s.png' % (bn, n))
                    if not os.path.exists(f): run('wrestool', '-x', '--raw', '--type=IMAGE', '--name=' + n, '-o', f, b)
                    try: im = Image.open(f)
                    except Exception: continue
                    if im.size not in sizes: continue
                    cands.append(('theme', bn, n, 0, straight(im.convert('RGBA'))))
            except Exception:
                continue
    sys.stderr.write('\n')
    return cands

def diff(a, b):
    """mean difference of two RGBA images, the colour of see-through pixels ignored"""
    a2 = Image.new('RGBA', a.size); a2.alpha_composite(a); b2 = Image.new('RGBA', b.size); b2.alpha_composite(b)
    over_a = Image.new('RGB', a.size, (255, 0, 255)); over_a.paste(a2, mask=a2.split()[3])
    over_b = Image.new('RGB', b.size, (255, 0, 255)); over_b.paste(b2, mask=b2.split()[3])
    d1 = sum(ImageStat.Stat(ImageChops.difference(over_a, over_b)).mean) / 3
    d2 = ImageStat.Stat(ImageChops.difference(a.split()[3], b.split()[3])).mean[0]
    return d1 + d2

def wim_paths(bins):
    out = {}
    lst = run('wimlib-imagex', 'dir', WIM, '4').stdout.decode('utf-8', 'replace').splitlines()
    for p in lst:
        base = p.rsplit('/', 1)[-1]
        if base in bins:
            folder = p.rsplit('/', 1)[0] or '/'
            if base not in out or '/System32' in folder and '/System32' not in out[base]: out[base] = folder
    return out

def main():
    write = '--write' in sys.argv
    man = manual_files()
    imgs = {}
    for m in man:
        p = os.path.join(LA, 'wayhorn', m)
        if p.endswith('.png') and os.path.exists(p):
            try: imgs[m] = Image.open(p).convert('RGBA')
            except Exception: pass
    sizes = {im.size for im in imgs.values()}
    cands = index(sizes)
    by_size = collections.defaultdict(list)
    for c in cands: by_size[c[4].size].append(c)
    found = {}
    for m, im in imgs.items():
        best = None
        for c in by_size.get(im.size, []):
            d = diff(im, c[4])
            if best is None or d < best[0]: best = (d, c)
        if best and best[0] < 1.0: found[m] = best
    known_bins = {l.split('\t')[1].strip() for l in open(MAP) if l.startswith('BIN\t')}
    used = {c[1] for d, c in found.values()}
    paths = wim_paths(used - known_bins) if used - known_bins else {}
    rows, bins_rows = [], []
    for b in sorted(used - known_bins):
        if b in paths: bins_rows.append('BIN\t%s\t%s' % (b, paths[b]))
    for m, (d, c) in sorted(found.items()):
        kind, bn, n, w = c[0], c[1], c[2], c[3]
        if bn not in known_bins and bn not in paths: continue
        rows.append('%s\t%s\t%s\t%s%s' % (kind, m, bn, n, '\t%d' % w if kind == 'icon' else ''))
    print('manual files: %d, compared: %d, found in a Vista binary: %d' % (len(man), len(imgs), len(rows)))
    for r in bins_rows + rows: print(r)
    if write and rows:
        with open(MAP, 'a') as f:
            f.write('# found by tools/match-manual-assets.py (identical to these resources)\n')
            for r in bins_rows + rows: f.write(r + '\n')
        done = {r.split('\t')[1] for r in rows}
        lines = open(MAN).read().split('\n')
        lines = ['%s\textract-mapped-assets.py' % l.split('\t')[0] if l and not l.startswith('#') and l.split('\t')[0] in done else l for l in lines]
        open(MAN, 'w').write('\n'.join(lines))
        print('written: %d rows to the map, %d files marked in the manifest' % (len(rows), len(done)))

if __name__ == '__main__':
    main()
