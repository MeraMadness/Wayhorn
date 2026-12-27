#!/usr/bin/env python3
"""Make the pictures of local-assets/wayhorn that Vista does not hold as one file: Windows Mail's toolbars, Media Player's round
   buttons, the logos... each is put together from the pieces in your own Vista install image (icon strips, frames, the logo),
   and the few with no piece of their own are drawn here. The vector skins of the Start menu, taskbar, clock and volume come from the
   vistathemeplasma project (free software, see SKINS), at one fixed version and checked against its checksum.
   usage: tools/compose-assets.py [install.wim] [image index, default 4] [--force]
   A file that is already there is kept, unless --force.   needs: wimlib-imagex, python3 with Pillow."""
import hashlib, os, subprocess, sys, urllib.request
from PIL import Image, ImageDraw, ImageFont
HERE = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0, HERE); from peres import PE
ROOT = os.path.dirname(HERE)
args = [a for a in sys.argv[1:] if a != '--force']; FORCE = '--force' in sys.argv
WIM = args[0] if args else os.path.join(ROOT, 'local-assets/.work/install.wim')
IDX = args[1] if len(args) > 1 else '4'
OUT = os.environ.get('WAYHORN_MAPPED_OUT') or os.path.join(ROOT, 'local-assets/wayhorn'); WORK = os.path.join(ROOT, 'local-assets/.work/compose')
os.makedirs(WORK, exist_ok=True)
os.environ['WIMLIB_IMAGEX_IGNORE_CASE'] = '1'
S32 = '/Windows/System32/'; made, bad = [], []

files = {}
def wim(path):
    if path not in files:
        subprocess.run(['wimextract', WIM, IDX, path, '--dest-dir=' + WORK, '--nullglob', '--no-acls'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        n = os.path.basename(path).lower(); files[path] = next((os.path.join(WORK, f) for f in os.listdir(WORK) if f.lower() == n), None)
    if not files[path]: raise FileNotFoundError(path)
    return files[path]
pes = {}
def res(path, kind, name, size=0):
    if path not in pes: pes[path] = PE(wim(path))
    im = pes[path].image(kind, name, size) if size else pes[path].image(kind, name)
    if im is None: raise KeyError('%s %s %s' % (path, kind, name))
    im = im.convert('RGBA'); px = im.load()
    for y in range(im.height):                       # magenta is the old bitmaps' transparency
        for x in range(im.width):
            if px[x, y][:3] == (255, 0, 255): px[x, y] = (0, 0, 0, 0)
    return im
def cell(im, i, w=16): return im.crop((i * w, 0, (i + 1) * w, im.height))
def grey(im, lift=0):                                # a disabled button's icon
    out = im.copy(); px = out.load()
    for y in range(im.height):
        for x in range(im.width):
            r, g, b, a = px[x, y]; v = min(255, int(.3 * r + .59 * g + .11 * b) + lift); px[x, y] = (v, v, v, a)
    return out
def fit(im, w, h):                                   # shrink with the alpha weighed in
    return im.convert('RGBa').resize((w, h), Image.LANCZOS).convert('RGBA')
def trim(im): return im.crop(im.getchannel('A').getbbox())
def rgb(s): return tuple(int(s[i:i + 2], 16) for i in (0, 2, 4)) + (255,)
def rows(colours, w):                                # one colour for each line of pixels
    c = colours.split(); im = Image.new('RGBA', (w, len(c)))
    for y, s in enumerate(c): im.paste(rgb(s), (0, y, w, y + 1))
    return im
def font(px, name='segoeui.ttf'):
    for p in (os.path.join(OUT, name), os.path.join(ROOT, 'local-assets/wayhorn', name)):
        if os.path.exists(p): return ImageFont.truetype(p, px)
    try: return ImageFont.truetype(wim('/Windows/Fonts/' + name), px)
    except Exception: return ImageFont.load_default(px)
def text(im, x, base, s, colour, px=12, name='segoeui.ttf'): ImageDraw.Draw(im).text((x, base), s, font=font(px, name), fill=colour, anchor='ls')
def smooth(w, h, paint, k=8):                        # draw k times larger, then shrink: smooth edges
    im = Image.new('RGBA', (w * k, h * k)); paint(ImageDraw.Draw(im), k); return fit(im, w, h)
def poly(d, k, pts, colour): d.polygon([(x * k, y * k) for x, y in pts], fill=colour)

RECIPES = {}
def makes(*names):
    def deco(f):
        for n in names: RECIPES[n] = (f, n)
        return f
    return deco

# ---- Windows Mail: the two toolbars, the compose window's labels, the list's header
MAIL = '/Program Files/Windows Mail/msoeres.dll'
BLUE = ('8fbbed 4b90df 498cda 4688d4 4482cd 417dc5 3d77be 3a72b6 376cb0 3568aa 3264a4 30609e 2e5b99 2b5895 295591 183d76 183d77 193e79 1a3f7b '
        '1a407e 1d4181 1f4485 214589 23498c 264c90 2a5295 2e5999 325f9e 819ec4')
def blue_bar(im, y0, seps):
    for x in seps:                                   # a dark and a light line, stronger at the top
        for y in range(y0, y0 + 27):
            r, g, b, _ = im.getpixel((x + 3, y)); im.putpixel((x, y), (int(r * .6), int(g * .6), int(b * .6), 255)); im.putpixel((x + 1, y), tuple(min(255, int(v + (255 - v) * .28)) for v in (r, g, b)) + (255,))
def drop(im, x, y, colour): 
    for i in range(4): ImageDraw.Draw(im).line((x + i, y + i, x + 6 - i, y + i), fill=colour)
@makes('mail/m_tb.png')
def m_tb(_):
    im = rows(BLUE + ' 484848', 668); st = res(MAIL, 'bmp', '41'); W = (255, 255, 255, 255); G = (142, 160, 189, 255)
    blue_bar(im, 1, (327, 383, 514))
    d = ImageDraw.Draw(im); d.rounded_rectangle((613, 1, 636, 28), 3, outline=rgb('1e3b5b'), fill=rgb('2f5a92'))
    for x, y, c in ((9, 7, 22), (117, 7, 32), (177, 7, 33), (254, 7, 9), (337, 7, 29), (361, 7, 5), (524, 7, 0), (548, 7, 63), (576, 7, 7), (618, 8, 8)): im.alpha_composite(cell(st, c), (x, y))
    im.alpha_composite(grey(cell(st, 36)), (396, 7))
    for x, s, c in ((29, 'Create Mail', W), (137, 'Reply', W), (197, 'Reply All', W), (274, 'Forward', W), (416, 'Send/Receive', G)): text(im, x, 19, s, c)
    drop(im, 103, 13, W); drop(im, 501, 13, G); drop(im, 602, 13, W); return im
@makes('mail/c_tb.png')
def c_tb(_):
    im = rows('b6bccc ' + BLUE, 420); st = res(MAIL, 'bmp', '41'); W = (255, 255, 255, 255)
    blue_bar(im, 2, (61, 165, 221, 298))
    for x, c in ((5, 47), (175, 48), (199, 59), (231, 49), (259, 56), (308, 60), (332, 55), (356, 41)): im.alpha_composite(cell(st, c), (x, 8))
    for x, c in ((71, 43), (95, 44), (119, 45), (143, 46)): im.alpha_composite(grey(cell(st, c)), (x, 8))
    text(im, 25, 20, 'Send', W); drop(im, 285, 14, W); return im
@makes('mail/c_lbl.png')
def c_lbl(_):
    im = Image.new('RGBA', (62, 88), rgb('f0f0f0')); card = cell(res(MAIL, 'bmp', '73'), 58)
    im.alpha_composite(card, (11, 9)); im.alpha_composite(card, (11, 37))
    for y, s, x in ((21, 'To:', 31), (49, 'Cc:', 31), (77, 'Subject:', 11)): text(im, x, y, s, (0, 0, 0, 255))
    return im
@makes('mail/m_hdr.png')
def m_hdr(_):
    im = rows('ffffff ' * 9 + 'f7f8fa f7f8fa f6f7f9 f6f7f9 f6f7f9 f5f6f8 f5f6f8 f4f5f7 f3f4f6 f3f4f6 f2f3f5 f1f2f4 f1f2f4', 70); st = res(MAIL, 'bmp', '2'); d = ImageDraw.Draw(im)
    for x in (20, 42, 67): d.line((x, 0, x, 21), fill=rgb('e6e7ea'))
    for x, c in ((5, 4), (27, 5), (49, 33)): im.alpha_composite(cell(st, c), (x, 4))
    return im
@makes('mail/c_fmt.png')
def c_fmt(_):                                        # the formatting bar, every button off: simple grey shapes, drawn here
    im = rows('fefeff fcfdfe f9fafd f6f8fc f2f5fa eff2f9 ebeff8 e8ecf6 e5eaf5 d3daed d3daed d4dbed d4dbee d5dcee d6ddef d7def0 d9dff0 dae0f1 dbe1f2 dce2f3 dee3f3 dfe4f4 e0e5f5 e1e6f5 e1e6f6 b6bccc', 700)
    d = ImageDraw.Draw(im); K = rgb('707278'); L = rgb('9ea2ae')
    d.rectangle((0, 0, 6, 25), fill=rgb('f0f0f0')); d.line((1, 0, 1, 25), fill=rgb('a0a0a0')); d.line((2, 0, 2, 25), fill=rgb('696969'))
    d.rounded_rectangle((9, 1, 178, 23), 2, outline=rgb('afafaf'), fill=(255, 255, 255, 255)); d.rectangle((12, 4, 158, 20), fill=rgb('f0f0f0')); d.rounded_rectangle((187, 1, 228, 23), 2, outline=rgb('adb2b5'), fill=rgb('f4f4f4'))
    for x in (167, 217): drop(im, x, 11, rgb('afafaf'))
    for x in (263, 371, 465, 562): d.line((x, 3, x, 19), fill=L)
    def lines(x, spec, c=K):
        for i, (a, b) in enumerate(spec): d.line((x + a, 5 + 3 * i, x + b, 5 + 3 * i), fill=c)
    lines(240, ((0, 9), (4, 11), (4, 11), (4, 11), (0, 9))); drop(im, 251, 16, K)
    for x, s, f in ((274, 'B', 'segoeuib.ttf'), (299, 'I', 'segoeuii.ttf'), (320, 'U', 'segoeui.ttf'), (341, 'A', 'segoeuib.ttf')): text(im, x, 16, s, K, 14, f)
    d.line((320, 18, 329, 18), fill=K); d.line((340, 18, 350, 18), fill=rgb('404040')); drop(im, 351, 16, K)
    for x, dot in ((371 + 1, 1), (395, 2)):
        for i in range(3):
            y = 6 + 5 * i; d.line((x + 6, y, x + 13, y), fill=K)
            if dot == 1: d.line((x + 1, y - 1, x + 1, y + 1), fill=K)
            else: d.rectangle((x, y - 1, x + 2, y + 1), fill=K)
    for x, s in ((417, -1), (440, 1)):
        lines(x, ((0, 15), (7, 15), (7, 15), (7, 15), (0, 15))); m = x + 2
        d.polygon([(m - 1, 11), (m + 2, 8), (m + 2, 14)] if s < 0 else [(m + 2, 11), (m - 1, 8), (m - 1, 14)], fill=K)
    lines(473, ((0, 11), (0, 7), (0, 11), (0, 7), (0, 11))); lines(496, ((0, 11), (2, 9), (0, 11), (2, 9), (0, 11))); lines(519, ((0, 11), (4, 11), (0, 11), (4, 11), (0, 11))); lines(541, ((0, 13),) * 5)
    d.rectangle((573, 10, 584, 11), fill=K)
    globe = grey(cell(res(MAIL, 'bmp', '53'), 0)); im.alpha_composite(globe, (593, 3)); d.rounded_rectangle((601, 13, 608, 17), 2, outline=K)
    d.rectangle((617, 4, 632, 18), outline=K, fill=rgb('b9bdc6')); d.polygon(((619, 16), (624, 9), (627, 12), (629, 10), (631, 16)), fill=K); return im

# ---- the round Back and Forward of Media Player: the button of its own play bar, with an arrow
WMP = S32 + 'wmploc.dll'
@makes(*['wmp/vm/nav_%s.png' % n for n in ('back', 'back_h', 'back_d', 'fwd', 'fwd_on', 'fwd_h', 'fwd_d')])
def nav(n):
    n = n.split('nav_')[1][:-4]; st = n.split('_')[1] if '_' in n else ('n' if n == 'back' else 'off')
    bar = res(WMP, '257', {'h': '4155', 'd': '4154'}.get(st, '4156'))
    al = bar.getchannel('A'); h = [al.crop((x, 0, x + 1, bar.height)).getbbox() for x in range(bar.width)]; h = [b[3] - b[1] if b else 0 for b in h]
    top = max(h); mid = [x for x, v in enumerate(h) if v == top]; c = (mid[0] + mid[-1] + 1) // 2; ball = bar.crop((c - top // 2, 0, c - top // 2 + top, bar.height)); ball = ball.crop((0, ball.getbbox()[1], top, ball.getbbox()[1] + top))
    mask = smooth(ball.width, ball.height, lambda d, k: d.ellipse((0, 0, ball.width * k - 1, ball.height * k - 1), fill=(255, 255, 255, 255)), 4).getchannel('A')
    b = Image.new('RGBA', ball.size); b.paste(ball, (0, 0), mask); b = fit(b, 28, 28)
    if st == 'off': b = grey(b, -30)
    a = smooth(28, 28, lambda d, k: poly(d, k, ((6.5, 14), (13, 7.5), (15.4, 9.8), (12.8, 12.3), (21, 12.3), (21, 15.7), (12.8, 15.7), (15.4, 18.2), (13, 20.5)), (130, 130, 130, 255) if st == 'off' else (255, 255, 255, 255)))
    b.alpha_composite(a if n.startswith('back') else a.transpose(Image.FLIP_LEFT_RIGHT)); return b
def small_back(d, k, x, y): poly(d, k, ((x, y + 5), (x + 5.5, y), (x + 5.5, y + 2.7), (x + 12, y + 2.7), (x + 12, y + 7.3), (x + 5.5, y + 7.3), (x + 5.5, y + 10)), (52, 164, 226, 255))
@makes('wmp/vm/back_arrow.png', 'wmp/vm/back_hover.png', 'wmp/vm/back_down.png')
def back(n):
    w = 30 if 'down' in n else 31; im = Image.new('RGBA', (w, 24)); d = ImageDraw.Draw(im)
    if 'arrow' not in n:
        down = 'down' in n; d.rounded_rectangle((1, 1, 28, 21), 3, outline=rgb('5a9cc4' if down else 'a5cfe6'), fill=rgb('a9d8f0' if down else 'def1fb')); d.rectangle((3, 11, 26, 19), fill=rgb('86c5e6' if down else 'c8e8f8'))
    im.alpha_composite(smooth(w, 24, lambda d, k: small_back(d, k, 7, 7))); return im
@makes('wmp/vm/knob.png')
def knob(_): im = Image.new('RGBA', (18, 18)); k = trim(res(WMP, '257', '2102')); im.alpha_composite(k, ((17 - k.width) // 2, 1)); return im
@makes('wmp/vm/speaker.png')
def speaker(_): im = Image.new('RGBA', (16, 15)); k = trim(res(WMP, '257', '5246')); im.alpha_composite(k, (0, max(0, (15 - k.height) // 2))); return im
@makes('wmp/vm/viewbtn1.png', 'wmp/vm/viewbtn2.png')
def view(n):
    one = '1' in n; im = Image.new('RGBA', (20 if one else 21, 19)); d = ImageDraw.Draw(im); K = (122, 150, 172, 255); F = (176, 200, 216, 255)
    if one: d.rectangle((2, 4, 16, 17), outline=K, fill=F); d.line((2, 6, 16, 6), fill=K); d.line((8, 6, 8, 17), fill=K); d.line((9, 14, 16, 14), fill=K)
    else:
        d.rectangle((2, 3, 9, 10), outline=K, fill=F); d.rectangle((4, 5, 6, 7), fill=K)
        for y in (4, 7, 10, 13, 16): d.line((12, y, 18, y), fill=K)
    return im
@makes('wmp/ui/disc.png')
def disc(_):
    return res(S32 + 'oobe/W32UIImg.dll', 'bmp', '268')

# ---- Windows' own logo, in the shapes the screen saver and the Gadget Gallery want
BASE = '/Windows/Branding/Basebrd/basebrd.dll'
def words(dark):                                     # the flag, "Windows" and "Vista" out of the About box's banner
    b = res(BASE, 'bmp', '120'); flag = trim(b.crop((0, 0, 81, 50))); w = trim(b.crop((82, 0, 164, 50))); v = trim(b.crop((165, 0, 214, 50)))
    if dark:
        for im in (w, v):
            a = im.getchannel('A'); im.paste((45, 45, 45, 255), (0, 0) + im.size); im.putalpha(a)
    return flag, w, v
@makes('saver/logo.png')
def saver(_):
    b = res(BASE, 'bmp', '120'); im = Image.new('RGBA', (186, 127)); flag = trim(b.crop((0, 0, 81, 50))); t = trim(b.crop((82, 0, 215, 50)))
    f = fit(flag, int(flag.width * 95 / flag.height), 95); im.alpha_composite(f, (36, 0)); t = fit(t, 186, int(t.height * 186 / t.width)); im.alpha_composite(t, (0, 127 - t.height)); return im
@makes('sidebar/gal_logo_windows.png', 'sidebar/gal_logo_live.png')
def gal(n):
    live = 'live' in n; flag, _, _ = words(True); im = Image.new('RGBA', (46, 36) if live else (47, 37)); f = fit(flag, int(flag.width * 26 / flag.height), 26); im.alpha_composite(f, ((im.width - f.width) // 2 + 1, 0))
    ImageDraw.Draw(im).text((im.width / 2, im.height - 2), 'Windows Live' if live else 'Windows', font=font(8 if live else 11), fill=(60, 60, 60, 255), anchor='ms'); return im
@makes('longhorn/start_flag.png')
def sflag(_): flag = words(True)[0]; return fit(flag, 17, 19)

# ---- Device Manager's toolbar, DVD Maker, Disk Cleanup, small ones
@makes('controlpanel/dm_toolbar.png')
def dm(_):
    im = rows('d3daed ' * 5 + 'd4dbed d4dbee d5dcee d6ddef d7def0 d9dff0 dae0f1 dbe1f2 dce2f3 dee3f3 dfe4f4 e0e5f5 e1e6f5 e1e6f6 b6bccc', 130); st = res(S32 + 'mmc.exe', 'bmp', '202'); d = ImageDraw.Draw(im)
    for x in (47, 78): d.line((x, 0, x, 17), fill=rgb('747882')); d.line((x + 1, 0, x + 1, 17), fill=rgb('e0e5f2'))
    for x, c in ((2, 0), (25, 1)): im.alpha_composite(grey(cell(st, c)), (x, 1))
    for x, c in ((56, 10), (87, 15), (110, 17)): im.alpha_composite(cell(st, c), (x, 1))
    return im
DVD = '/Program Files/Movie Maker/DVDMaker.exe'
@makes('dvd/ic_down_grey.png')
def dvd1(_): return grey(cell(res(DVD, 'bmp', '2271'), 4), 40)
@makes('dvd/ic_move.png')
def dvd2(_): return grey(cell(res(DVD, 'bmp', '2271'), 13), 40)
@makes('cleanmgr/cat_logs.png', 'cleanmgr/cat_temp.png', 'cleanmgr/cat_thumbs.png')
def cat(_): return res(S32 + 'cleanmgr.exe', 'icon', '111', 16)
@makes('cleanmgr/cat_internet.png')
def cat_i(_): return res(S32 + 'inetcpl.cpl', 'icon', '4441', 16)
@makes('sidebar/icons/drivemeter.png')
def drive(_): return fit(res(S32 + 'imageres.dll', 'icon', '32', 0), 64, 64)
@makes('explorer/weibadge_0.png')
def wei(_): im = Image.new('RGBA', (34, 26)); im.alpha_composite(res(S32 + 'WinSATAPI.dll', 'bmp', '222'), (1, 1)); return im
@makes('explorer/printer_256.png')
def printer(_): return res(S32 + 'imageres.dll', 'icon', '53', 256)
@makes('explorer/swoosh_0.png')
def swoosh(_):                                       # the details pane's fan of light lines, drawn here
    im = Image.new('RGBA', (173 * 4, 70 * 4)); d = ImageDraw.Draw(im)
    for x0, y0, bend, a in [(48 + 5 * i, 59 + 1.6 * i, 16 - 1.5 * i, 150 - 10 * i) for i in range(6)] + [(114 + 4 * i, 62 + i, 5, 120) for i in range(4)]:
        pts = []
        for t in range(41):                          # a curve from the left end up to the corner at 164,8
            t /= 40; mx, my = (x0 + 164) / 2 + bend, (y0 + 8) / 2 + bend; pts.append((((1 - t) ** 2 * x0 + 2 * t * (1 - t) * mx + t * t * 164) * 4, ((1 - t) ** 2 * y0 + 2 * t * (1 - t) * my + t * t * 8) * 4))
        d.line(pts, fill=(255, 255, 255, a), width=4)
    return fit(im, 173, 70)
@makes('explorer/refresh_glyph_0.png')
def refresh(_):                                      # two arrows, one down and one up
    B = (36, 130, 200, 255); W = (255, 255, 255, 210)
    def one(d, k, c, g):
        for sx, sy, f in ((5.5, 10.5, 1), (12.5, 4.5, -1)):
            poly(d, k, ((sx - 3.5 - g, sy - 2 * f - g * f), (sx + 3.5 + g, sy - 2 * f - g * f), (sx, sy + 2 * f + 1.4 * g * f)), c); d.line([((sx) * k, (sy - 2 * f) * k), (sx * k, (sy - 5 * f) * k), ((sx + 3 * f) * k, (sy - 6.3 * f) * k)], fill=c, width=int((1.8 + 1.6 * g) * k), joint='curve')
    im = smooth(18, 16, lambda d, k: one(d, k, W, .8)); im.alpha_composite(smooth(18, 16, lambda d, k: one(d, k, B, 0))); return im
@makes('icons/dream.png')
def dream(_):                                        # DreamHorn's: a small wide screen
    def p(d, k):
        d.rounded_rectangle((0, 1 * k, 16 * k - 1, 14 * k), 1.5 * k, fill=(28, 52, 84, 255)); d.rectangle((1 * k, 3 * k, 15 * k, 12 * k), fill=(48, 118, 190, 255)); d.polygon([(1 * k, 12 * k), (1 * k, 9 * k), (6 * k, 7 * k), (11 * k, 9 * k), (15 * k, 6.5 * k), (15 * k, 12 * k)], fill=(30, 84, 150, 255)); d.polygon([(6.5 * k, 5 * k), (10.5 * k, 7.5 * k), (6.5 * k, 10 * k)], fill=(255, 255, 255, 230))
    return smooth(16, 16, p)

# ---- vector skins drawn by the vistathemeplasma project (GPL, LGPL and AGPL): downloaded from it, not part of Wayhorn
COMMIT = '3d0f52a022ca94eae166ea24896758bdceeee326'
BASEURL = 'https://raw.githubusercontent.com/aeroshell-desktop/vistathemeplasma/%s/plasma/' % COMMIT
_P = 'plasmoids/io.gitgud.catpswin56.'; _U = '/contents/ui/svgs/'
SKINS = {
    'clock/clock.svg': (_P + 'digitalclocklite' + _U + 'clock.svg', 'ea6e26c24e9b646dbd1bc355db33180fb76615cffc9af348ce307c7ce1735fe7'),
    'clock/dialog.svg': (_P + 'digitalclocklite' + _U + 'background.svg', '425076d814a77ba494bc2aee31a9b05ef17ba1d6e48c059912a157b2cf2cae02'),
    'start/buttons.svg': (_P + 'vistastart' + _U + 'startmenu-buttons.svg', 'fd53f1582d79f37a938ee082130f5902283effe0ef0c71b6ed9bab7b8090a639'),
    'start/dialog.svg': ('desktoptheme/Vista-Black/translucent/dialogs/background.svg', '39d21f273caa0c6b5d399411238e4cba87996ae5ade8f885ac38e6ea5c00f284'),
    'start/lineedit.svg': (_P + 'vistastart' + _U + 'lineedit.svg', '908785006d6422ebb4a5018397f896e845aed96df3f89913ffcc6b3681a42594'),
    'start/menuitem.svg': (_P + 'vistastart' + _U + 'menuitem.svg', '4f0660a468a29ae6378ab577b5f770f4b697fdf8a9419d45b9972578f3403da6'),
    'start/panel.svg': (_P + 'vistastart' + _U + 'background.svg', '8581f355888dcf63afaebf409269f855ad66707966730326e89750fea29589cd'),
    'start/sidebaritem.svg': (_P + 'vistastart' + _U + 'sidebaritem.svg', '6827f25a9c7af69d43c0611c0ba5c741693c33f37b030e5d8235eac5d56e73c8'),
    'tasks.svg': (_P + 'vistatasks' + _U + 'tasks.svg', 'af8275d6279f0bde7685145aec1b699595419980fcf946aae494ad7b7616ae3f'),
    'volume/control.svg': (_P + 'volume' + _U + 'control.svg', 'd97ef5afa982c2803f93fe236e1b67c595a3383af4185865e6d92579cde4654a'),
    'volume/slider.svg': ('desktoptheme/Vista-Black/widgets/slider.svg', '0ce535b8a06ce48adbf9bf429d0942415a73988b971e583e85dab0f3609f2e94'),
}

def main():
    for name, (f, n) in RECIPES.items():
        dest = os.path.join(OUT, name)
        if os.path.exists(dest) and not FORCE: continue
        try: im = f(n); os.makedirs(os.path.dirname(dest), exist_ok=True); im.save(dest); made.append(name)
        except Exception as e: bad.append('%s (%s: %s)' % (name, type(e).__name__, e))
    dest = os.path.join(OUT, 'fonts/wayhorn-raster-8x12.ttf')
    if FORCE or not os.path.exists(dest):
        os.makedirs(os.path.dirname(dest), exist_ok=True)
        try:
            r = subprocess.run([sys.executable, os.path.join(HERE, 'fon2ttf.py'), wim('/Windows/Fonts/vga850.fon'), dest], capture_output=True, text=True)
            (made if r.returncode == 0 else bad).append('fonts/wayhorn-raster-8x12.ttf' + ('' if r.returncode == 0 else ' (%s)' % r.stderr.strip()[-120:]))
        except Exception as e: bad.append('fonts/wayhorn-raster-8x12.ttf (%s)' % e)
    for name, (path, digest) in SKINS.items():
        dest = os.path.join(OUT, name)
        if os.path.exists(dest) and not FORCE: continue
        try:
            with urllib.request.urlopen(BASEURL + path, timeout=30) as u: data = u.read()
            if hashlib.sha256(data).hexdigest() != digest: raise ValueError('not the expected file')
            os.makedirs(os.path.dirname(dest), exist_ok=True); open(dest, 'wb').write(data); made.append(name)
        except Exception as e: bad.append('%s (download: %s)' % (name, e))
    for b in bad: print('failed:', b)
    print('ok (%d made%s)' % (len(made), ', %d failed' % len(bad) if bad else ''))
main()
