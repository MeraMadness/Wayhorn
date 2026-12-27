#!/usr/bin/env python3
"""The shell's own artwork of a Longhorn build, for tools/setup-longhorn.sh: icons, branding and logon screen pictures.

    tools/longhorn-art.py DIR STYLE...

DIR holds the build's logonui.exe, authui.dll, shell32.dll, imageres.dll, basebrd.dll, shellbrd.dll, winbrand.dll, appwiz.cpl and nusrmgr.cpl (those it has); the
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

def straight(im):
    """the glass pictures are stored with their colours already multiplied by the alpha; a PNG wants them plain"""
    px = im.load()
    for y in range(im.height):
        for x in range(im.width):
            r, g, b, a = px[x, y]
            if 0 < a < 255: px[x, y] = tuple(min(255, (c * 255 + a // 2) // a) for c in (r, g, b)) + (a,)
    return im

def picture(path, n):
    """a style's 32-bit bitmap, with its alpha"""
    d = res(path, 2, n); w, h = struct.unpack('<ii', d[4:12]); off = 40 + (12 if struct.unpack('<I', d[16:20])[0] == 3 else 0)
    return Image.frombuffer('RGBA', (w, abs(h)), d[off:off + w * abs(h) * 4], 'raw', 'BGRA', 0, -1 if h > 0 else 1).copy()

def nine(im, w, h, l, r, t, b):
    out = Image.new('RGBA', (w, h)); sx, sy = (0, l, im.width - r, im.width), (0, t, im.height - b, im.height)
    dx, dy = (0, l, w - r, w), (0, t, h - b, h)
    for j in range(3):
        for i in range(3):
            if dx[i + 1] > dx[i] and dy[j + 1] > dy[j]:
                out.paste(im.crop((sx[i], sy[j], sx[i + 1], sy[j + 1])).resize((dx[i + 1] - dx[i], dy[j + 1] - dy[j]), Image.BILINEAR), (dx[i], dy[j]))
    return out

def glass5259(ms, d):
    """build 5259's Aero, the pictures it uses over glass: caption buttons, Start button, taskbar and Start menu"""
    a = os.path.join(d, 'assets'); c = os.path.join(a, 'caption'); os.makedirs(c, exist_ok=True)
    atlas = Image.open(io.BytesIO(subprocess.run(['wrestool', '-x', '--raw', '--type=STREAM', '--name=848', ms], capture_output=True).stdout)).convert('RGBA')
    # DWMWindow's ATLASRECTs: four states each, one under the other; the widths are those of Wayhorn's buttons
    for look, parts in (('focused', {'maximize': (14, 360, 42), 'minimize': (14, 520, 42), 'close': (60, 0, 106)}),
                        ('unfocused', {'maximize': (14, 280, 42), 'minimize': (14, 440, 42), 'close': (60, 80, 106)})):
        for n, (x, y, x2) in parts.items():
            for k, st in enumerate(('normal', 'hover', 'active')):
                m = 20 if n == 'close' else 12
                im = nine(atlas.crop((x, y + k * 20, x2, y + k * 20 + 20)), {'maximize': 27, 'minimize': 29, 'close': 49}[n], 20, m, m, 6, 8)
                straight(im).save('%s/%s_%s_%s.png' % (c, look, n, st))
    for n, (x, y, x2) in {'close': (0, 588, 13), 'minimize': (0, 700, 14), 'maximize': (14, 74, 30), 'restore': (0, 644, 14)}.items():
        for k, st in enumerate(('normal', 'hover', 'active', 'disabled')):
            straight(atlas.crop((x, y + k * 14, x2, y + k * 14 + 14))).save('%s/glyph_%s_%s.png' % (c, n, st))
    straight(picture(ms, 865)).save(a + '/orb.png')
    for p in ('start', 'taskbar'): os.makedirs(os.path.join(d, p), exist_ok=True)
    straight(picture(ms, 705)).save(d + '/taskbar/background.png')
    straight(picture(ms, 677)).save(d + '/start/background.png')
    top, bot = picture(ms, 679), picture(ms, 681); pane = Image.new('RGBA', (top.width, top.height + bot.height))
    pane.paste(top, (0, 0)); pane.paste(bot, (0, top.height)); straight(pane).save(d + '/start/pane.png')
    foot = Image.new('RGBA', (112, 96))                                   # lock and power, three states
    for k in range(3): foot.paste(picture(ms, 659 + k), (0, 32 * k))
    straight(foot).save(d + '/start/footer.png')
    straight(picture(ms, 674)).save(d + '/start/footerarrow.png'); straight(picture(ms, 675)).save(d + '/start/footerglyph.png')
    ini = os.path.join(d, 'style.ini'); new = ('taskbar/background.', 'start/background.', 'start/programs.', 'start/pane.', 'start/foot')
    keep = [l for l in open(ini) if not l.startswith(new)]
    open(ini, 'w').write(''.join(keep).rstrip('\n') + """
taskbar/background.count=1
taskbar/background.margins=0 0 2 1
start/background.count=1
start/background.margins=0 6 6 14
start/pane.count=1
start/pane.margins=10 10 12 35
start/footer.count=3
start/footerarrow.count=3
start/footerglyph.count=3
""")
    if os.path.exists(d + '/start/programs.png'): os.remove(d + '/start/programs.png')

def logonui(src, have):
    """the logon screen's pictures and which of the looks in shell/logonlh.c it is"""
    exe = have.get('logonui.exe'); au = have.get('authui.dll')
    from peres import PE
    def grab(pe, names, kind, key=False):
        out = {}
        for n, i in names.items():
            try: im = pe.image(kind, str(i)).convert('RGBA')
            except Exception: continue
            if key:                                                       # XP's bitmaps: magenta is see-through
                px = im.load()
                for y in range(im.height):
                    for x in range(im.width):
                        r, g, b, a = px[x, y]; px[x, y] = (0, 0, 0, 0) if r > 240 and g < 16 and b > 240 else (r, g, b, a)
            out[n] = im
        return out
    if au:
        o = grab(PE(au), dict(flag=11200, frame=11201, go=11203, go_h=11203, go_p=11204, switch_n=11206, switch_h=11207, power_n=11209, power_h=11210, user=11100), 'IMAGE')
        if 'frame' in o: return 'flag', o
    if exe:
        pe = PE(exe); o = grab(pe, dict(bg=1, flag=2, panel=3, frame=4, user=5, edit=6, go=8), 'IMAGE')
        if 'panel' in o: return 'panel-blue' if 'bg' in o else 'panel', o
        o = grab(pe, dict(bg=100, user=114, logo=123, line_mid=124, line_top=125, line_bottom=126), 'bmp')
        o.update(grab(pe, dict(edit=102, go=103, go_h=104, power=107, switch=108, bar=112, frame=113, frame_h=119), 'bmp', True))
        if 'bar' in o: return 'xp', o
    return None, {}

def flag(path, kind, name, dx=0, dy=0):
    from peres import PE
    try: im = PE(path).image(kind, name).convert('RGBA')
    except Exception: return None
    im = im.crop(im.getbbox()); out = Image.new('RGBA', (im.width + dx, im.height + dy)); out.paste(im, (dx, dy))      # (where the build draws it)
    return out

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
    out['branding/banner.png'] = first(('basebrd.dll', 101), ('winbrand.dll', 1013))              # winver's banner and the strip under it
    out['branding/strip.png'] = first(('basebrd.dll', 111), ('winbrand.dll', 501))
    mon = first(('shellbrd.dll', 1050), ('winbrand.dll', 1109))           # System Properties' monitor, on magenta
    if mon and 'shellbrd.dll' not in have:                                # (a fan's, with an alpha channel)
        d = res(have['winbrand.dll'], 2, 1109)
        if struct.unpack('<H', d[14:16])[0] == 32:
            im = picture(have['winbrand.dll'], 1109)
            if im.getchannel('A').getextrema()[1]: out['branding/monitor.png'] = im; mon = None
    if mon:
        mon = mon.convert('RGBA'); px = mon.load()
        for y in range(mon.height):
            for x in range(mon.width):
                if px[x, y][0] > 230 and px[x, y][1] < 40 and px[x, y][2] > 230: px[x, y] = (0, 0, 0, 0)
        out['branding/monitor.png'] = mon
    # the Start button's flag (shell/taskbar.c): Plex's in imageres.dll, Beta 1's in shellbrd.dll
    if any('plex' in a for a in sys.argv[2:]) and 'imageres.dll' in have: out['longhorn/plex_flag.png'] = flag(have['imageres.dll'], 'PNGFILE', '1012')
    if beta1 and 'shellbrd.dll' in have: out['longhorn/beta1_flag.png'] = flag(have['shellbrd.dll'], 'bmp', '1040', 2, 3)
    look, pics_ = logonui(src, have)
    for k, im in pics_.items(): out['logonui/%s.png' % k] = im
    n = 0
    for style in sys.argv[2:]:
        d = os.path.join(data, style)
        if not os.path.isdir(d): continue
        if style == 'vista-5259' and 'aero.msstyles' in have: glass5259(have['aero.msstyles'], d)
        for rel, im in out.items():
            if im is None: continue
            if rel.startswith('logonui/') and os.path.isdir(os.path.join(d, 'assets/logonui.orig')): rel = 'logonui.orig/' + rel[8:]   # a fan-made one is in its place
            p = os.path.join(d, 'assets', rel); os.makedirs(os.path.dirname(p), exist_ok=True); im.save(p); n += 1
        if look: open(os.path.join(d, 'assets/logonui.orig/look' if os.path.isdir(os.path.join(d, 'assets/logonui.orig')) else 'assets/logonui/look'), 'w').write(look + '\n')
    print('%d pictures of the build (icons, branding)' % n)
main()
