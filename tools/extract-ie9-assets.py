#!/usr/bin/env python3
"""Cut Internet Explorer 9's frame images out of its ieframe.dll for the IE9 look of Firefox (shell/ie9/).
   usage: tools/extract-ie9-assets.py <ieframe.dll> <iexplore.exe> [en-US/ieframe.dll.mui]     needs 7z, icoutils (wrestool, icotool), Pillow     (IE9 is not in the Vista image: take the DLL from an IE9 install,
          or out of IE9's installer with 7-Zip). Writes local-assets/wayhorn/ie9/*.png. Private use only: Microsoft artwork."""
import os, struct, subprocess, sys, tempfile
from PIL import Image
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, 'local-assets/wayhorn/ie9')
WANT = ['TRAVEL_ENABLED_MINIE', 'TRAVEL_HOT_MINIE', 'TRAVEL_PRESSED_MINIE', 'TRAVEL_DISABLED_MINIE', 'TRAVEL_BACKGROUND_MINIE',
        'TRAVEL_MINIE_MASK_BACK', 'TRAVEL_MINIE_MASK_FORWARD', 'ADDRESS_MINIE', 'ADDRESS_MINIE_HOT', 'ADDRESS_MINIE_PRESSED',
        'ADDRESS_MINIE_GLASS', 'ADDRESS_MINIE_HOT_GLASS', 'ADDRESS_MINIE_PRESSED_GLASS', 'ADDRESS_DROPDOWN_MINIE',
        'ADDRESS_DROPDOWN_MINIE_HOT', 'ADDRESS_DROPDOWN_MINIE_PRESSED', 'ADDRESS_GLASS', 'ADDRESS_HOT_GLASS', 'ADDRESS_PRESSED_GLASS',
        'HOME_UNDERLAY_ENABLED', 'HOME_UNDERLAY_HOT', 'HOME_UNDERLAY_PRESSED', 'SEARCH',
        'CONTROL_ENABLED', 'CONTROL_HOT', 'CONTROL_PRESSED', 'IDB_SEARCHBANDDEF', 'IDB_SEARCHBANDHOT']
def bmp32(path):                                   # a 32-bit BI_RGB bitmap with straight alpha (PIL drops the alpha)
    b = open(path, 'rb').read(); off = struct.unpack('<I', b[10:14])[0]; w, h = struct.unpack('<ii', b[18:26]); bpp = struct.unpack('<H', b[28:30])[0]
    if bpp != 32: return Image.open(path).convert('RGBA')
    im = Image.frombuffer('RGBA', (w, abs(h)), b[off:off + w * abs(h) * 4], 'raw', 'BGRA', 0, -1 if h > 0 else 1)
    return im.copy()
def main():
    if len(sys.argv) < 2: print(__doc__); sys.exit(1)
    os.makedirs(OUT, exist_ok=True)
    with tempfile.TemporaryDirectory() as t:
        subprocess.run(['7z', 'x', '-y', '-o' + t, sys.argv[1], '.rsrc/BITMAP/*'], stdout=subprocess.DEVNULL, check=True)
        d = os.path.join(t, '.rsrc', 'BITMAP'); n = 0
        for name in WANT:
            p = os.path.join(d, name + '.BMP.bmp')
            if not os.path.exists(p): p = os.path.join(d, name + '.bmp')
            if not os.path.exists(p): print('missing:', name); continue
            bmp32(p).save(os.path.join(OUT, name.lower() + '.png')); n += 1
        # the back and forward buttons' blue: IE9 fills the two circle masks under the glass (colours from a screenshot)
        mb, mf = (os.path.join(d, n + '.BMP.bmp') for n in ('TRAVEL_MINIE_MASK_BACK', 'TRAVEL_MINIE_MASK_FORWARD'))
        if os.path.exists(mb) and os.path.exists(mf):
            fill = Image.new('RGBA', (76, 35), (0, 0, 0, 0)); top, bot = (70, 170, 230), (20, 120, 195)
            for k, mp in enumerate((mb, mf)):
                a = bmp32(mp).split()[3]; g = Image.new('RGBA', a.size)
                for y in range(a.height):
                    t = y / (a.height - 1); c = tuple(round(top[i] * (1 - t) + bot[i] * t) for i in range(3))
                    for x in range(a.width): g.putpixel((x, y), c + (a.getpixel((x, y)),))
                fill.alpha_composite(g, (k * 38, 0))
            fill.save(os.path.join(OUT, 'travel_fill_minie.png')); n += 1
        p = os.path.join(d, '699.bmp')                 # the Command bar's 16 px buttons (measured in the VM): Print is the 6th
        if os.path.exists(p): bmp32(p).crop((80, 0, 96, 16)).save(os.path.join(OUT, 'cmd_print.png')); n += 1
        exe = sys.argv[2] if len(sys.argv) > 2 else None
        for gid, sizes in ((32528, (16, 32, 48, 256)),) if exe else ():   # iexplore.exe's "e": the address box, the tabs, the Start menu
            ico = os.path.join(t, 'g%d.ico' % gid)
            open(ico, 'wb').write(subprocess.run(['wrestool', '-x', '-t', '14', '-n', str(gid), exe], capture_output=True).stdout)
            d = os.path.join(t, 'g%d' % gid); os.makedirs(d)
            subprocess.run(['icotool', '-x', '-o', d, ico], capture_output=True)   # all of it: a size filter stops at its PNG entry
            for sz in sizes:
                pick = [f for f in os.listdir(d) if f.endswith('_%dx%dx32.png' % (sz, sz))]
                if pick: Image.open(os.path.join(d, pick[0])).save(os.path.join(OUT, 'ie_logo_%d.png' % sz)); n += 1
    # the address box's grey glyphs: Refresh/Stop are cut from the ADDRESS strip; the magnifier is not a bitmap of
    # ieframe (IE draws the search provider's glyph), so it is drawn here, 4x supersampled: a 2 px ring and a handle
    from PIL import ImageDraw
    strip = Image.open(os.path.join(OUT, 'address_minie.png'))
    strip.crop((32, 0, 48, 16)).save(os.path.join(OUT, 'addr_refresh.png')); n += 1
    strip.crop((16, 0, 32, 16)).save(os.path.join(OUT, 'addr_stop.png')); n += 1
    big = Image.new('RGBA', (64, 64)); d = ImageDraw.Draw(big)
    d.ellipse((22, 6, 58, 42), outline=(127, 127, 127, 255), width=8)
    d.line((28, 38, 8, 58), fill=(127, 127, 127, 255), width=9)
    big.resize((16, 16), Image.LANCZOS).save(os.path.join(OUT, 'addr_search.png')); n += 1
    # Home, Favorites, Tools: CONTROL_* is one 51 px strip of three 17 px cells; cut apart, so no button shows a sliver of its neighbour
    for state in ('enabled', 'hot', 'pressed'):
        p = os.path.join(OUT, 'control_%s.png' % state)
        if not os.path.exists(p): continue
        strip = Image.open(p)
        for i, name in enumerate(('home', 'favorites', 'tools')):
            strip.crop((17 * i, 0, 17 * i + 17, 16)).save(os.path.join(OUT, 'ctl_%s_%s.png' % (name, state))); n += 1
    mui = sys.argv[3] if len(sys.argv) > 3 else None        # the About dialog's banner lives in the language file
    if mui:
        with tempfile.TemporaryDirectory() as t:
            subprocess.run(['7z', 'x', '-y', '-o' + t, mui, '.rsrc/2110/IELOGO.PNG'], stdout=subprocess.DEVNULL)
            p = os.path.join(t, '.rsrc', '2110', 'IELOGO.PNG')
            if os.path.exists(p): Image.open(p).save(os.path.join(OUT, 'ielogo.png')); n += 1
    print('ie9 assets: %d written to %s' % (n, OUT))
main()
