#!/usr/bin/env python3
"""longhorn-wallpapers.py ISO|install.wim|FOLDER ... [--label BUILD] [--larger] : the wallpapers of Longhorn's builds, for Personalization's "Longhorn" group.

Every wallpaper of each build goes to ~/.local/share/wayhorn/longhorn/wallpapers. A picture that is already there (most builds
ship Windows XP's too) is kept once, in its largest size. Reads both kinds of disc: install.wim, and I386 with a compressed file
each (build 4066, Server). Needs 7z and python3 with Pillow. Run it again with another disc to add its pictures.
--larger enlarges the ones below 1920 pixels with realesrgan-ncnn-vulkan (3840 wide at most); the originals stay in wallpapers/originals.
"""
import glob, os, re, shutil, subprocess, sys, tempfile
from PIL import Image

OUT = os.path.join(os.environ.get('XDG_DATA_HOME') or os.path.expanduser('~/.local/share'), 'wayhorn/longhorn/wallpapers')
# the names as people know them (8.3 names on the discs)
NAMES = {'purplef': 'Purple flower', 'redmoon': 'Red moon desert', 'stoneh': 'Stonehenge', 'moon': 'Moon flower', 'winxp': 'Windows', 'greenpla': 'Green plant', 'seasidev': 'Seaside view',
         'tigerlea': 'Tiger leaf', 'underwat': 'Underwater', 'windowsa': 'Windows Aurora', 'default': 'Default', 'lnghrnm5': 'Longhorn M5', 'lnghrnm6': 'Longhorn M6', 'lnghrnm4': 'Longhorn M4'}
WANT = re.compile(r'(web/wallpaper/.*|(^|/)lnghrn[^/]*)\.(jpe?g|bmp|png)$', re.I)
# a disc of the I386 kind has no folders: XP's wallpapers by name
FLAT = re.compile(r'(^|/)I386/(lnghrn\w*|ascent|autumn|azul|bliss|crystal|follow|friend|home|moon|peace|power|purplef|radiance|redmoon|ripple|stoneh|tulips|vortec|wind|winxp|longhorn)\.(jp|bm)_$', re.I)

def run(*a): return subprocess.run(a, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True, errors='replace').stdout
def names(arc): return [l[7:] for l in run('7z', 'l', '-ba', '-slt', arc).splitlines() if l.startswith('Path = ')]
def unpack(arc, want, to):
    lst = os.path.join(to, '.list'); open(lst, 'w').write('\n'.join(want) + '\n')
    run('7z', 'x', '-y', '-o' + to, arc, '-i@' + lst); os.remove(lst)
def pictures(src, work):
    if os.path.isdir(src): return [os.path.join(d, f) for d, _, fs in os.walk(src) for f in fs if re.search(r'\.(jpe?g|bmp|png)$', f, re.I)]
    have = names(src); wim = [n for n in have if re.fullmatch(r'sources/install\.wim', n, re.I)]
    if wim:
        run('7z', 'e', '-y', '-o' + work, src, wim[0]); src = glob.glob(os.path.join(work, '*.[wW][iI][mM]'))[0]; have = names(src)
    flat = [n for n in have if FLAT.search(n)]
    want = flat or sorted({re.sub(r'^\d+/', '', n).lower(): n for n in have if WANT.search(n)}.values())
    if not want: return []
    to = os.path.join(work, 'x'); os.makedirs(to); unpack(src, want, to)
    if flat:
        for f in glob.glob(to + '/**/*_', recursive=True): run('7z', 'e', '-y', '-o' + to, f); os.remove(f)
    return [os.path.join(d, f) for d, _, fs in os.walk(to) for f in fs if re.search(r'\.(jpe?g|bmp|png)$', f, re.I)]

def look(im): return im.convert('RGB').resize((16, 12), Image.BOX).tobytes()
def same(a, b): return sum(abs(x - y) for x, y in zip(a, b)) / len(a) < 5

def enlarge(have):
    if not shutil.which('realesrgan-ncnn-vulkan'): print('realesrgan-ncnn-vulkan is not installed: the pictures stay as they are', file=sys.stderr); return
    models = next(([ '-m', d] for d in ('/usr/share/realesrgan-ncnn-vulkan/models', '/usr/share/realesrgan-ncnn-vulkan') if os.path.exists(d + '/realesrgan-x4plus.param')), [])
    keep = os.path.join(OUT, 'originals'); os.makedirs(keep, exist_ok=True)
    for f, _, w in have:
        if w >= 1920: continue
        with tempfile.TemporaryDirectory(prefix='wayhorn-wallpapers.') as t:
            run('realesrgan-ncnn-vulkan', '-i', f, '-o', t + '/o.png', '-n', 'realesrgan-x4plus', '-s', '4', *models)
            if not os.path.exists(t + '/o.png'): print('not enlarged: ' + os.path.basename(f), file=sys.stderr); continue
            im = Image.open(t + '/o.png').convert('RGB'); im.thumbnail((3840, 3840), Image.LANCZOS); im.save(t + '/o.jpg', 'JPEG', quality=93)
            shutil.move(f, os.path.join(keep, os.path.basename(f))); shutil.copyfile(t + '/o.jpg', f); print('enlarged: %s, %d x %d' % (os.path.basename(f), im.width, im.height))

def main():
    if len(sys.argv) < 2 or sys.argv[1] in ('-h', '--help'): sys.exit(__doc__)
    args = sys.argv[1:]; label = None; larger = '--larger' in args
    if larger: args.remove('--larger')
    if '--label' in args: k = args.index('--label'); label = args[k + 1]; del args[k:k + 2]
    os.makedirs(OUT, exist_ok=True)
    have = []                                                # [path, look, width]
    for f in sorted(glob.glob(OUT + '/*.jpg')):
        with Image.open(f) as im: have.append([f, look(im), im.width])
    bad = False
    for src in args:
        found = re.findall(r'(?<!\d)(4\d{3}|5\d{3})(?!\d)', src); build = label or (found[-1] if found else '')
        if not os.path.exists(src): print('not found: ' + src, file=sys.stderr); bad = True; continue
        with tempfile.TemporaryDirectory(prefix='wayhorn-wallpapers.') as work:
            new = better = 0; got = pictures(src, work)
            if not got: print('no wallpapers in ' + os.path.basename(src), file=sys.stderr); bad = True; continue
            for f in sorted(got):
                try: im = Image.open(f); im.load()
                except Exception: continue
                if im.width < 640: continue
                l = look(im); old = next((h for h in have if same(h[1], l)), None)
                if old and old[2] >= im.width: continue
                stem = os.path.splitext(os.path.basename(f))[0]; name = NAMES.get(stem.lower(), stem[:1].upper() + stem[1:])
                if build and re.match(r'(longhorn|winxp|default|lnghrn)', stem, re.I): name += ' (%s)' % build      # another picture in each build
                to = os.path.join(OUT, name + '.jpg'); k = 2
                if old: to = old[0]; old[2] = im.width; better += 1
                else:
                    while os.path.exists(to): to = os.path.join(OUT, '%s %d.jpg' % (name, k)); k += 1
                    have.append([to, l, im.width]); new += 1
                if f.lower().endswith(('.jpg', '.jpeg')): shutil.copyfile(f, to)
                else: im.convert('RGB').save(to, 'JPEG', quality=95)
            print('%s: %d pictures, %d new, %d larger than before' % (os.path.basename(src), len(got), new, better))
    if larger: enlarge(have)
    print('%d wallpapers in %s' % (len(have), OUT)); sys.exit(bad)
main()
