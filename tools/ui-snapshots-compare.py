#!/usr/bin/env python3
"""Compare two sets of tools/ui-snapshots.sh pictures: which windows changed, and by how much.
   usage: tools/ui-snapshots-compare.py <before-dir> <after-dir> [--diff <dir>] [--threshold <percent>]
   A pixel counts as changed when a channel moved by more than 24 (of 255): antialiasing noise stays out. For every changed
   window a picture goes to the diff dir (default <after-dir>/diff): the new window, greyed, with the changed pixels in red.
   Exit status 1 when some window changed by more than the threshold (default 0.2 % of its pixels) or appeared / went away."""
import os, sys
from PIL import Image, ImageChops

args = sys.argv[1:]
if len(args) < 2: sys.exit(__doc__)
before, after = args[0], args[1]
diffdir = os.path.join(after, 'diff'); thr = 0.2
if '--diff' in args: diffdir = args[args.index('--diff') + 1]
if '--threshold' in args: thr = float(args[args.index('--threshold') + 1])

names = sorted(set(f for d in (before, after) for f in os.listdir(d) if f.endswith('.png')))
bad = 0
for n in names:
    a, b = os.path.join(before, n), os.path.join(after, n)
    if not os.path.exists(a): print('%-28s new' % n); bad += 1; continue
    if not os.path.exists(b): print('%-28s MISSING' % n); bad += 1; continue
    ia, ib = Image.open(a).convert('RGB'), Image.open(b).convert('RGB')
    if ia.size != ib.size:
        print('%-28s SIZE %dx%d -> %dx%d' % (n, ia.width, ia.height, ib.width, ib.height)); bad += 1; continue
    d = ImageChops.difference(ia, ib)
    # per channel test: max(r, g, b) > 24
    r, g, bl = d.split()
    m = ImageChops.lighter(ImageChops.lighter(r, g), bl).point(lambda v: 255 if v > 24 else 0)
    changed = sum(1 for v in m.get_flattened_data() if v) if hasattr(m, 'get_flattened_data') else sum(1 for v in m.getdata() if v)
    pct = 100.0 * changed / (ia.width * ia.height)
    if pct > thr:
        bad += 1
        os.makedirs(diffdir, exist_ok=True)
        base = ib.convert('L').convert('RGB').point(lambda v: 128 + v // 2)
        red = Image.new('RGB', ib.size, (230, 0, 0))
        Image.composite(red, base, m).save(os.path.join(diffdir, n))
        print('%-28s CHANGED %.2f %%' % (n, pct))
    else:
        print('%-28s same%s' % (n, '' if not changed else ' (%.3f %%)' % pct))
print('%d of %d windows differ' % (bad, len(names)) + ('' if not bad else ' - pictures in ' + diffdir))
sys.exit(1 if bad else 0)
