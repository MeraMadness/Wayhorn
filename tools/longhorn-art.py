#!/usr/bin/env python3
"""The shell's own artwork of a Longhorn build, for tools/setup-longhorn.sh: icons and branding pictures.

    tools/longhorn-art.py DIR STYLE...

DIR holds the build's shell32.dll, basebrd.dll, shellbrd.dll, winbrand.dll, appwiz.cpl and nusrmgr.cpl (those it has); the
pictures go into ~/.local/share/wayhorn/styles/STYLE/assets/, laid out as the shell's assets folder: a program looks there
first while that style is on (ui_asset in shell/ui.c). They come from your own media and stay in your home."""
import io, os, re, struct, subprocess, sys, warnings
from PIL import Image
warnings.filterwarnings('ignore', module='PIL')                           # an icon whose header lies about its size is still read

# the shell's name: shell32.dll's icon (the numbers are Windows XP's, in every Longhorn build)
EXPLORER = {
    'folder': 4, 'folder_open': 5, 'file': 1, 'drive': 9, 'drivesys': 9, 'drivecd': 12, 'drivenet': 10, 'driveusb': 8,
    'computer': 16, 'documents': 235, 'pictures': 236, 'music': 237, 'videos': 238, 'recycle': 32, 'recyclefull': 33,
    'network': 18, 'printer': 17, 'searches': 23, 'desktoproot': 35, 'desktop': 35, 'favorites': 44, 'exe': 3, 'text': 152,
    'font': 155, 'audio': 225, 'image': 226, 'video': 224, 'public': 267, 'downloads': 4, 'home': 235, 'lock': 48, 'discblank': 302 }
DESKTOP = { 'computer': 16, 'control-panel': 137, 'file': 1, 'folder': 4, 'network': 18, 'recycle-bin': 32, 'recycle-bin-full': 33, 'users': 269 }
CPANEL = { 'sys': 275, 'sec': 48, 'net': 273, 'hw': 272, 'prog': 271, 'user': 269, 'app': 270, 'clock': 276, 'ease': 268, 'more': 274,
    'sound': 277, 'classicview': 137, 'c_admin': 137, 'c_folderopts': 20, 'c_fonts': 38, 'c_printers': 138, 'c_sound': 277, 'c_ease': 268, 'c_system': 16,
    'c_personalize': 270, 'c_datetime': 276, 'c_user': 269, 'c_network': 273, 'c_prog': 271, 'c_taskbar': 40, 'c_perf': 275 }
SIZES = (16, 32, 48, 256)

def res(path, kind, name):
    return subprocess.run(['wrestool', '-x', '--raw', '--type=%d' % kind, '--name=%s' % name, path], capture_output=True).stdout

def icons(path, group):
    """every picture of an icon group, as {width: (bits, RGBA image)}: the deepest one of each size"""
    d = res(path, 14, group); out = {}
    if len(d) < 6: return out
    for i in range(struct.unpack('<H', d[4:6])[0]):
        w, h, _, _, _, bits, size, ident = struct.unpack('<BBBBHHIH', d[6 + i * 14:20 + i * 14])
        raw = res(path, 3, ident)
        if len(raw) < 40: continue
        if raw[:4] != b'\x89PNG': bits = struct.unpack('<H', raw[14:16])[0]
        w = w or 256
        if w in out and out[w][0] >= bits: continue
        ico = struct.pack('<HHH', 0, 1, 1) + struct.pack('<BBBBHHII', w & 255, h, 0, 0, 1, bits, len(raw), 22) + raw   # one-picture .ico: PIL applies the mask
        try: out[w] = (bits, Image.open(io.BytesIO(ico)).convert('RGBA'))
        except Exception: pass
    return out

def at(pics, size):
    """the picture at a size: its own, else a bigger one shrunk, else the biggest enlarged; the full-colour ones first"""
    deep = {w: p for w, (b, p) in pics.items() if b >= 24} or {w: p for w, (b, p) in pics.items()}
    if not deep: return None
    if size in deep: return deep[size]
    big = [w for w in deep if w > size]
    return deep[min(big) if big else max(deep)].resize((size, size), Image.LANCZOS)

def bitmap(path, name):
    d = res(path, 2, name)
    if len(d) < 40: return None
    hs, _, _, _, bpp, comp, _, _, _, used, _ = struct.unpack('<IiiHHIIiiII', d[:40])
    off = 14 + hs + (used or (1 << bpp if bpp <= 8 else 0)) * 4 + (12 if comp == 3 else 0)
    try: return Image.open(io.BytesIO(b'BM' + struct.pack('<IHHI', len(d) + 14, 0, 0, off) + d)).convert('RGB')
    except Exception: return None

def main():
    if len(sys.argv) < 3: sys.exit(__doc__)
    src, data = sys.argv[1], os.path.join(os.environ.get('XDG_DATA_HOME') or os.path.expanduser('~/.local/share'), 'wayhorn/styles')
    have = {f.lower(): os.path.join(src, f) for f in os.listdir(src)}
    out = {}                                                              # relative path: picture
    s32 = have.get('shell32.dll'); cache = {}; beta1 = 'longhorn-aero-beta1' in sys.argv
    def pics(path, g):
        if (path, g) not in cache: cache[path, g] = icons(path, g)
        return cache[path, g]
    if s32:
        for names, where, sizes in ((EXPLORER, 'explorer/%s_%d.png', SIZES), (DESKTOP, 'icons/%s.png', (48,)), (CPANEL, 'controlpanel/%s.png', (48,))):
            for n, g in names.items():
                for z in sizes:
                    im = at(pics(s32, g), z)
                    if im: out[where % ((n, z) if '%d' in where else n)] = im
        if beta1:                                                         # its Control Panel has a Security category, and the shield
            im = at(pics(s32, 278), 48)
            if im: out['controlpanel/sec.png'] = im
    for dll, names in (('appwiz.cpl', ('prog', 'c_prog')), ('nusrmgr.cpl', ('user', 'c_user'))):   # the Control Panel shows the applet's own icon
        p = have.get(dll)
        if not p or beta1: continue                                       # Beta 1's page uses shell32's
        l = subprocess.run(['wrestool', '-l', '--type=14', p], capture_output=True, text=True).stdout
        m = re.search(r'--name=(\d+)', l)
        im = at(pics(p, m.group(1)), 48) if m else None
        if im:
            for n in names: out['controlpanel/%s.png' % n] = im
    def first(*c):
        for dll, n in c:
            im = bitmap(have[dll], n) if dll in have else None
            if im: return im
    out['branding/banner.png'] = first(('basebrd.dll', 101))              # winver's banner and the strip under it
    out['branding/strip.png'] = first(('basebrd.dll', 111), ('winbrand.dll', 501))
    mon = first(('shellbrd.dll', 1050), ('winbrand.dll', 1109))           # System Properties' monitor, on magenta
    if mon:
        mon = mon.convert('RGBA'); px = mon.load()
        for y in range(mon.height):
            for x in range(mon.width):
                if px[x, y][0] > 230 and px[x, y][1] < 40 and px[x, y][2] > 230: px[x, y] = (0, 0, 0, 0)
        out['branding/monitor.png'] = mon
    n = 0
    for style in sys.argv[2:]:
        d = os.path.join(data, style)
        if not os.path.isdir(d): continue
        for rel, im in out.items():
            if im is None: continue
            p = os.path.join(d, 'assets', rel); os.makedirs(os.path.dirname(p), exist_ok=True); im.save(p); n += 1
    print('%d pictures of the build (icons, branding)' % n)
main()
