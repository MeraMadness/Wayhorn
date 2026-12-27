#!/usr/bin/env python3
"""longhorn-logon.py LOGONUI.EXE|PACKAGE_FOLDER [BACKGROUND] [STYLE] : a fan-made logon screen for a Longhorn theme
longhorn-logon.py --undo [STYLE] : the build's own again

For the logon screens fans made for Windows XP after build 4074's (RaulWindows' "Longhorn 4074 R3 Logon UI", its "Reloaded" version):
the background, the glass window and the flag are read out of the file (nothing in it is run) and used at logon, on the lock screen
and when you log off or shut down. BACKGROUND: another picture (.jpg or .png) behind the window. STYLE: longhorn-aero unless given.
The pictures are their author's: they stay in your home."""
import os, shutil, subprocess, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from peres import PE
from PIL import Image, ImageDraw

def find(path):
    if os.path.isfile(path): return [path]
    return sorted(os.path.join(d, f) for d, _, fs in os.walk(path) for f in fs if f.lower() == 'logonui.exe')

def straight(im):
    """XP draws these with the colours already multiplied by the alpha; PNG wants them plain"""
    im = im.convert('RGBA'); px = list(im.getdata())
    if any(max(p[:3]) > p[3] for p in px): return im
    im.putdata([(0, 0, 0, 0) if not a else (min(255, r * 255 // a), min(255, g * 255 // a), min(255, b * 255 // a), a) for r, g, b, a in px]); return im

def main():
    a = sys.argv[1:]; undo = '--undo' in a; a = [x for x in a if x != '--undo']
    if not undo and not a or '-h' in a or '--help' in a: sys.exit(__doc__)
    pic = next((x for x in a[0 if undo else 1:] if x.lower().endswith(('.jpg', '.jpeg', '.png'))), None)
    style = next((x for x in a[0 if undo else 1:] if x != pic), 'longhorn-aero')
    d = os.path.join(os.environ.get('XDG_DATA_HOME') or os.path.expanduser('~/.local/share'), 'wayhorn/styles', style, 'assets')
    now, orig = os.path.join(d, 'logonui'), os.path.join(d, 'logonui.orig')
    if not os.path.isfile(os.path.join(now, 'look')): sys.exit('%s has no logon screen: run tools/setup-longhorn.sh with its build first' % style)
    if undo:
        if not os.path.isdir(orig): sys.exit('%s already has its own logon screen' % style)
        shutil.rmtree(now); os.rename(orig, now)
    else:
        got = None
        for f in find(a[0]):
            try: pe = PE(f); p = {n: pe.image('bmp', str(i)) for n, i in (('bg', 100), ('panel', 2005), ('flag', 2003))}
            except Exception: continue
            if all(p.values()) and p['panel'].width >= 533 and p['panel'].height >= 302 and p['bg'].width >= 640: got = p; break
        if not got: sys.exit('no logon screen of this kind in %s' % a[0])
        if pic: got['bg'] = Image.open(pic)
        base = orig if os.path.isdir(orig) else now                       # the user picture, the box and the button stay the build's
        new = now + '.new'; shutil.rmtree(new, ignore_errors=True); shutil.copytree(base, new)
        got['bg'].convert('RGB').save(os.path.join(new, 'bg.png')); straight(got['panel']).save(os.path.join(new, 'panel.png')); straight(got['flag']).save(os.path.join(new, 'flag.png'))
        ground = got['panel'].convert('RGBA').getpixel((got['panel'].width // 2, got['panel'].height // 2))
        go = Image.open(os.path.join(base, 'go.png')).convert('RGBA')        # the build's button sits on white: the corners get this window's colour
        for c in ((go.width - 1, 0), (go.width - 1, go.height - 1), (0, 0), (0, go.height - 1)):
            if go.getpixel(c) == (255, 255, 255, 255): ImageDraw.floodfill(go, c, ground)
        go.save(os.path.join(new, 'go.png'))
        open(os.path.join(new, 'look'), 'w').write('panel-glass\n')
        if base is now: os.rename(now, orig)
        else: shutil.rmtree(now)
        os.rename(new, now)
    look = shutil.which('wayhorn-logon-look')                                # the logon screen's copy, if this theme is the one in use
    if look: subprocess.run([look], check=False)
    print('%s: %s' % (style, "the build's own logon screen" if undo else 'the logon screen from ' + f))
main()
