#!/usr/bin/env python3
# Import a Vista visual style (.msstyles, yours or a third-party one) for Wayhorn's window frames.
# The pictures are found through the style's own properties (class Window: CAPTION, FRAMELEFT, FRAMERIGHT, FRAMEBOTTOM and the
# caption buttons: IMAGEFILE, IMAGEFILE1 = the glyph at 96 dpi, IMAGECOUNT, SIZINGMARGINS), not through fixed resource numbers,
# so any style built for Vista works. Its frames are drawn opaque, like Windows Vista Basic.
#   tools/msstyles-import.py <file.msstyles> [name]        needs: icoutils (wrestool), python-pillow
#   writes ~/.local/share/wayhorn/styles/<name>/ : basic/*.png and style.ini (margins, state counts, caption text colours)
# Then pick it in Personalization > Window Color and Appearance > Open classic appearance properties > Color scheme.
import os, shutil, subprocess, sys, tempfile
from PIL import Image

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
if len(sys.argv) < 2: sys.exit('usage: tools/msstyles-import.py <file.msstyles> [name]')
ms = os.path.abspath(sys.argv[1])
name = sys.argv[2] if len(sys.argv) > 2 else os.path.splitext(os.path.basename(ms))[0]
dest = os.path.join(os.environ.get('XDG_DATA_HOME') or os.path.expanduser('~/.local/share'), 'wayhorn', 'styles', name)

tmp = tempfile.mkdtemp(prefix='wayhorn-msstyles-')
tsv = os.path.join(tmp, 'props.tsv')
mui = os.path.join(os.path.dirname(ms), 'en-US', os.path.basename(ms) + '.mui')
subprocess.run([sys.executable, os.path.join(ROOT, 'tools/msstyles-dump.py'), ms, mui, tsv], check=True, stdout=subprocess.DEVNULL)

props = {}                                                       # (part, property) -> value, for the plain Window class only
cprops = {}                                                      # (class, part, property) -> value, every class, the stateless rows
sysm = {}
for l in open(tsv):
    if l.startswith('#'): continue
    c = l.rstrip('\n').split('\t')
    if len(c) < 6: continue
    cls, part, state, prop, typ, val = c
    if cls == 'Window' and not state: props[(part, prop)] = val
    if not state: cprops[(cls, part, prop)] = val
    if cls == 'sysmetrics': sysm[prop] = val

def image(resname, out):
    n = resname.split('_')[-1]
    raw = os.path.join(tmp, 'i_%s.png' % n)
    subprocess.run(['wrestool', '-x', '--raw', '--type=IMAGE', '--name=' + n, '-o', raw, ms], check=True)
    im = Image.open(raw).convert('RGBA'); px = im.load()       # stored with premultiplied alpha: save it straight
    for y in range(im.height):
        for x in range(im.width):
            R, G, B, A = px[x, y]
            if 0 < A < 255: px[x, y] = (min(255, R * 255 // A), min(255, G * 255 // A), min(255, B * 255 // A), A)
    os.makedirs(os.path.dirname(out), exist_ok=True); im.save(out)

parts = { 'caption': 'CAPTION', 'frame_left': 'FRAMELEFT', 'frame_right': 'FRAMERIGHT', 'frame_bottom': 'FRAMEBOTTOM',
          'btn_min': 'MINBUTTON', 'btn_max': 'MAXBUTTON', 'btn_close': 'CLOSEBUTTON' }
glyphs = { 'glyph_min': 'MINBUTTON', 'glyph_max': 'MAXBUTTON', 'glyph_close': 'CLOSEBUTTON', 'glyph_restore': 'RESTOREBUTTON' }
ini = ['# imported from %s by tools/msstyles-import.py' % os.path.basename(ms), 'name=%s' % name]
missing = []
for f, p in parts.items():
    r = props.get((p, 'IMAGEFILE'))
    if not r: missing.append(p); continue
    image(r, os.path.join(dest, 'basic', f + '.png'))
    ini.append('%s.count=%s' % (f, props.get((p, 'IMAGECOUNT'), '1')))
    ini.append('%s.margins=%s' % (f, props.get((p, 'SIZINGMARGINS'), '0 0 0 0')))
for f, p in glyphs.items():
    r = props.get((p, 'IMAGEFILE1'))
    if r: image(r, os.path.join(dest, 'basic', f + '.png')); ini.append('%s.count=%s' % (f, props.get((p, 'IMAGECOUNT'), '8')))
# the shell's parts (Wayhorn's taskbar and menus draw them when this style is chosen): the first class that has the part
shell = { 'taskbar/background': (('TaskBar', 'BACKGROUNDBOTTOM'), ('TaskBarComposited::TaskBar', 'BACKGROUNDBOTTOM')),
          'taskbar/button': (('TaskBand::Toolbar', 'BUTTON'), ('TaskBand2::Toolbar', 'BUTTON')),
          'menu/background': (('Menu', 'POPUPBACKGROUND'),), 'menu/borders': (('Menu', 'POPUPBORDERS'),),
          'menu/gutter': (('Menu', 'POPUPGUTTER'),), 'menu/item': (('Menu', 'POPUPITEM'),),
          'menu/separator': (('Menu', 'POPUPSEPARATOR'),), 'menu/check': (('Menu', 'POPUPCHECKBACKGROUND'),),
          # the Start menu (StartPanel's parts by Vista's numbers: 12 the All Programs row, 13 the programs pane, 19 the power
          # button's arrow; PLACESLIST the right column; the search box keeps Wayhorn's own)
          'start/background': (('StartPanel', 'PLACESLIST'),), 'start/programs': (('StartPanel', '13'), ('StartPanel', 'PROGLIST')),
          'start/allprograms': (('StartPanel', '12'),), 'start/powerarrow': (('StartPanel', '19'),) }
for f, cands in shell.items():
    for cls, p in cands:
        r = cprops.get((cls, p, 'IMAGEFILE'))
        if not r: continue
        image(r, os.path.join(dest, f + '.png'))
        ini.append('%s.count=%s' % (f, cprops.get((cls, p, 'IMAGECOUNT'), '1')))
        ini.append('%s.margins=%s' % (f, cprops.get((cls, p, 'SIZINGMARGINS'), '0 0 0 0')))
        break
for k in ('CAPTIONTEXT', 'INACTIVECAPTIONTEXT', 'ACTIVECAPTION', 'INACTIVECAPTION'):
    if k in sysm: ini.append('%s=%s' % (k.lower(), sysm[k]))
os.makedirs(dest, exist_ok=True)
open(os.path.join(dest, 'style.ini'), 'w').write('\n'.join(ini) + '\n')
shutil.rmtree(tmp, ignore_errors=True)
if missing: print('warning: no picture for', ', '.join(missing), '(those parts fall back to the built-in Basic art)')
print('imported "%s" into %s' % (name, dest))
