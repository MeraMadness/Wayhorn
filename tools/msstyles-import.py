#!/usr/bin/env python3
# Import a Vista or Longhorn visual style (.msstyles, yours or a third-party one) for Wayhorn's window frames, shell and controls.
# The pictures are found through the style's own properties (class Window: CAPTION, FRAMELEFT, FRAMERIGHT, FRAMEBOTTOM and the
# caption buttons: IMAGEFILE, IMAGEFILE1 = the glyph at 96 dpi, IMAGECOUNT, SIZINGMARGINS), not through fixed resource numbers,
# so any style built for Vista works. Its frames are drawn opaque, like Windows Vista Basic.
#   tools/msstyles-import.py <file.msstyles> [name]        needs: icoutils (wrestool), python-pillow
#   writes ~/.local/share/wayhorn/styles/<name>/ : basic/*.png and style.ini (margins, state counts, caption text colours)
# Then pick it in Personalization > Window Color and Appearance > Open classic appearance properties > Color scheme.
import os, shutil, struct, subprocess, sys, tempfile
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
sprops = {}                                                      # (class, part, state, property) -> value, the rows of one state
for l in open(tsv):
    if l.startswith('#'): continue
    c = l.rstrip('\n').split('\t')
    if len(c) < 6: continue
    cls, part, state, prop, typ, val = c
    if cls == 'Window' and not state: props[(part, prop)] = val
    if not state: cprops[(cls, part, prop)] = val
    else: sprops[(cls, part, state, prop)] = val
    if cls == 'sysmetrics': sysm[prop] = val

def bitmap(n):
    """A BITMAP resource (a DIB without its file header) as RGBA. 32-bit ones carry alpha; a 32-bit one whose alpha is
    all zero, and every 24-bit one, is opaque, with magenta (the styles' TRANSPARENTCOLOR) keyed out."""
    d = subprocess.run(['wrestool', '-x', '--raw', '--type=2', '--name=' + n, ms], capture_output=True, check=True).stdout
    hs, w, h, _planes, bpp, comp = struct.unpack_from('<IiiHHI', d, 0)
    top = h < 0; h = abs(h)
    ncol = struct.unpack_from('<I', d, 32)[0] if hs >= 36 else 0
    if not ncol and bpp <= 8: ncol = 1 << bpp
    off = hs + (12 if comp == 3 and hs == 40 else 0) + 4 * ncol
    stride = ((w * bpp + 31) // 32) * 4
    if bpp not in (1, 4, 8, 24, 32) or (bpp <= 8 and comp): sys.exit('bitmap %s: %d-bit pictures (compression %d) are not supported' % (n, bpp, comp))
    rows = [d[off + y * stride: off + y * stride + (w * bpp + 7) // 8] for y in range(h)]
    if not top: rows.reverse()
    if bpp <= 8:                                                 # Plex has pictures of 2, 16 and 256 colours: through their palette
        pal = [d[off - 4 * ncol + 4 * i: off - 4 * ncol + 4 * i + 3] for i in range(ncol)] + [b'\0\0\0'] * ((1 << bpp) - ncol)
        rows = [b''.join(pal[r[x * bpp // 8] >> (8 - bpp - x * bpp % 8) & (1 << bpp) - 1] for x in range(w)) for r in rows]
    raw = b''.join(rows)
    if bpp == 32:
        im = Image.frombytes('RGBA', (w, h), raw, 'raw', 'BGRA')
        if im.getextrema()[3][1] > 0:
            if any(c[1] == (255, 0, 255, 255) for c in im.getcolors(1 << 24)):
                px = im.load()                                   # opaque magenta is transparent in these too (Plex's caption buttons)
                for y in range(h):
                    for x in range(w):
                        if px[x, y] == (255, 0, 255, 255): px[x, y] = (0, 0, 0, 0)
            return im
        im = im.convert('RGB')
    else: im = Image.frombytes('RGB', (w, h), raw, 'raw', 'BGR')
    im = im.convert('RGBA'); px = im.load()
    for y in range(h):
        for x in range(w):
            if px[x, y][:3] == (255, 0, 255): px[x, y] = (0, 0, 0, 0)
    return im

def image(resname, out):
    n = resname.split('_')[-1]
    raw = os.path.join(tmp, 'i_%s.png' % n)
    r = subprocess.run(['wrestool', '-x', '--raw', '--type=IMAGE', '--name=' + n, '-o', raw, ms], capture_output=True)
    if r.returncode == 0 and os.path.exists(raw) and os.path.getsize(raw): im = Image.open(raw).convert('RGBA')
    else: im = bitmap(n)                                         # Longhorn and XP styles keep BITMAP resources, not PNGs
    px = im.load()                                               # stored with premultiplied alpha: save it straight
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
# Longhorn's builds number the Menu class differently from the final Vista (their "POPUPBORDERS" is the submenu's arrow), and
# differently from each other: without Vista's own set, the parts are told by their pictures, which kept their sizes.
menu_ = {}
shutil.rmtree(os.path.join(dest, 'menu'), ignore_errors=True)
if not cprops.get(('Menu', 'POPUPSUBMENU', 'IMAGEFILE')):
    for f in [k for k in shell if k.startswith('menu/')]: del shell[f]
    for (cls, p, prop), r in list(cprops.items()):
        if cls != 'Menu' or prop != 'IMAGEFILE': continue
        out = os.path.join(tmp, 'menu.png'); image(r, out); size = Image.open(out).size; n = cprops.get((cls, p, 'IMAGECOUNT'), '1')
        f = {(158, 102): 'menu/borders', (144, 2): 'menu/separator', (29, 27): 'menu/gutter'}.get(size)
        if not f and n == '4' and size[1] == 84 and size[0] in (20, 21): f = 'menu/item'
        if f: menu_.setdefault(f, p)
    if 'menu/borders' in menu_: menu_['menu/background'] = menu_['menu/borders']      # one picture: the frame and what it holds
    else: menu_ = {}
    for f, p in menu_.items(): shell[f] = (('Menu', p),)
for f, cands in shell.items():
    for cls, p in cands:
        r = cprops.get((cls, p, 'IMAGEFILE'))
        if not r: continue
        image(r, os.path.join(dest, f + '.png'))
        ini.append('%s.count=%s' % (f, cprops.get((cls, p, 'IMAGECOUNT'), '1')))
        ini.append('%s.margins=%s' % (f, cprops.get((cls, p, 'SIZINGMARGINS'), '0 0 0 0')))
        break
# A Longhorn (or XP) style: its green Start button and the Start menu of those builds (a user pane on top, the programs and
# the places side by side, a Log Off / Shut down bar at the bottom). Vista's own styles keep these parts too but have no
# Start::Button, so the layout is only chosen for the older ones.
if cprops.get(('Start::Button', '', 'IMAGEFILE')):
    def put(f, cls, p, state_pics=None):
        """one part; state_pics: the states (normal, then HOT ...) stacked top to bottom into one picture"""
        if state_pics:
            ims = []
            for k, r in enumerate(state_pics):
                if not r: break
                out = os.path.join(tmp, 'st_%s_%d.png' % (f.replace('/', '_'), k)); image(r, out); ims.append(Image.open(out))
            if not ims: return False
            w = max(im.width for im in ims); h = max(im.height for im in ims)
            sheet = Image.new('RGBA', (w, h * len(ims)))
            for k, im in enumerate(ims): sheet.paste(im, (0, k * h))
            os.makedirs(os.path.dirname(os.path.join(dest, f)), exist_ok=True); sheet.save(os.path.join(dest, f + '.png'))
            ini.append('%s.count=%d' % (f, len(ims)))
        else:
            r = cprops.get((cls, p, 'IMAGEFILE'))
            if not r: return False
            image(r, os.path.join(dest, f + '.png'))
            ini.append('%s.count=%s' % (f, cprops.get((cls, p, 'IMAGECOUNT'), '1')))
        ini.append('%s.margins=%s' % (f, cprops.get((cls, p, 'SIZINGMARGINS'), '0 0 0 0')))
        tc = cprops.get((cls, p, 'TEXTCOLOR'))
        if tc: ini.append('%s.text=%s' % (f, tc))
        cc = cprops.get((cls, p, 'CAPTIONTEXT'))               # the second line of a pinned program
        if cc: ini.append('%s.caption=%s' % (f, cc))
        return True
    put('taskbar/startbutton', 'Start::Button', '')
    for f, p in (('start/userpane', 'USERPANE'), ('start/logoff', 'LOGOFF'), ('start/progsep', 'PROGLISTSEPARATOR'),
                 ('start/placessep', 'PLACESLISTSEPARATOR'), ('start/userpicture', 'USERPICTURE'), ('start/moreprograms', 'MOREPROGRAMS'),
                 ('start/proglist', 'PROGLIST'), ('start/placeslist', 'PLACESLIST')):
        put(f, 'StartPanel', p)
    for f, p in (('start/moreprogramsarrow', 'MOREPROGRAMSARROW'), ('start/logoffbuttons', 'LOGOFFBUTTONS')):
        put(f, 'StartPanel', p, [cprops.get(('StartPanel', p, 'IMAGEFILE')), sprops.get(('StartPanel', p, 'HOT', 'IMAGEFILE'))])
    # Explorer's round Back / Forward and the Favorites star (states 1..5: disabled, normal, hot, pressed, ...)
    for f, cls, n in (('explorer/back', 'TravelBack::AnimationButton', 5), ('explorer/forward', 'TravelFwd::AnimationButton', 5),
                      ('explorer/favorites', 'Favorites::AnimationButton', 4)):
        put(f, cls, '1', [sprops.get((cls, '1', str(k), 'IMAGEFILE')) for k in range(1, n + 1)])
    # build 5048's Explorer: the pill with Back and Forward (normal, hot, disabled, pressed), the bands by what a folder holds
    if cprops.get(('TravelBand', '1', 'IMAGEFILE')) and cprops.get(('Document::Rebar', 'BACKGROUND', 'IMAGEFILE')):
        for f, p in (('explorer/travel', '1'), ('explorer/travel_glyph', '2')):
            put(f, 'TravelBand', p, [cprops.get(('TravelBand', p, 'IMAGEFILE'))] + [sprops.get(('TravelBand', p, str(k), 'IMAGEFILE')) for k in (2, 3, 4)])
        for k in ('Default', 'Document', 'Music', 'Picture', 'Video', 'Contact', 'Game'):
            put('explorer/band_' + k.lower(), k + '::Rebar', 'BACKGROUND')
        put('explorer/menubutton', 'ExplorerMenu::Toolbar', 'BUTTON')
        ini.append('frame.titles=1')                     # its Explorer shows the folder's name in the caption
    # the task pane of Explorer and the Control Panel (XP's ExplorerBar): a group's head and its collapse button, the colours
    put('explorer/taskpane_head', 'ExplorerBar', 'NORMALGROUPHEAD')
    put('explorer/taskpane_collapse', 'ExplorerBar', 'NORMALGROUPCOLLAPSE')
    for k, cls, p, prop in (('taskpane.grad1', 'ExplorerBar', '', 'GRADIENTCOLOR1'), ('taskpane.grad2', 'ExplorerBar', '', 'GRADIENTCOLOR2'),
                            ('taskpane.fill', 'ExplorerBar', 'NORMALGROUPBACKGROUND', 'FILLCOLOR'), ('taskpane.border', 'ExplorerBar', 'NORMALGROUPBACKGROUND', 'BORDERCOLOR'),
                            ('taskpane.text', 'ExplorerBar', 'NORMALGROUPBACKGROUND', 'TEXTCOLOR'), ('taskpane.head', 'ExplorerBar', 'NORMALGROUPHEAD', 'TEXTCOLOR')):
        v = cprops.get((cls, p, prop))
        if v: ini.append('%s=%s' % (k, v))
    # Build 4029's taskbar and Sidebar are drawn by its Sidebar program, not by the style: the colours below were measured in
    # the VM (the Sidebar is the bar turned upright). The Start button is a flag and the word on a flat light blue when hot.
    if 'plex' in os.path.basename(ms).lower():
        edge = [(72, 116, 176), (104, 148, 200), (120, 156, 208), (112, 148, 184), (104, 140, 184), (84, 120, 176), (68, 114, 176)]
        run = [(0, (64, 112, 176)), (0.18, (48, 104, 176)), (0.45, (48, 100, 170)), (1, (48, 88, 144))]
        def ramp(n):
            px = edge[:]
            for i in range(n - len(edge)):
                t = i / max(1, n - len(edge) - 1); k = max(j for j in range(len(run) - 1) if run[j][0] <= t)
                (a, ca), (b, cb) = run[k], run[k + 1]; u = (t - a) / (b - a); px.append(tuple(round(p + (q - p) * u) for p, q in zip(ca, cb)))
            return px
        def made(f, im, count, margins):
            ini[:] = [l for l in ini if not l.startswith(f + '.')] + ['%s.count=%d' % (f, count), '%s.margins=%s' % (f, margins)]
            os.makedirs(os.path.dirname(os.path.join(dest, f)), exist_ok=True); im.save(os.path.join(dest, f + '.png'))
        bar = Image.new('RGBA', (4, 30)); side = Image.new('RGBA', (150, 4))
        for i, c in enumerate(ramp(30)): bar.paste(c + (255,), (0, i, 4, i + 1))
        for i, c in enumerate(ramp(150)): side.paste(c + (255,), (i, 0, i + 1, 4))
        made('taskbar/background', bar, 1, '0 0 7 0'); made('sidebar/background', side, 1, '7 0 0 0')
        # a window's button: nothing at rest, a pale wash when hot, the lit sky-blue tile for the active window (states 3, 5, 6)
        tb = Image.new('RGBA', (26, 180))
        lit = [(248, 252, 248), (152, 236, 248), (136, 212, 248), (120, 196, 240)] + [(112 + i * 8 // 21, 188 + i * 12 // 21, 232 + i * 8 // 21) for i in range(22)] + [(136, 208, 240), (160, 228, 248), (200, 252, 248), (168, 252, 248)]
        side3 = [(168, 252, 248), (128, 220, 248), (112, 196, 248)]
        for k, al in ((1, 110), (2, 255), (4, 255), (5, 255)):
            for y, c in enumerate(lit):
                for x in range(26):
                    e = min(x, 25 - x); tb.putpixel((x, k * 30 + y), ((side3[e] if e < 3 and 0 < y < 29 else c) + (al,)))
        made('taskbar/button', tb, 6, '3 3 4 4')
        st = Image.new('RGBA', (8, 90)); st.paste((88, 172, 248, 255), (0, 30, 8, 60)); st.paste((96, 156, 216, 255), (0, 60, 8, 90))
        made('taskbar/startbutton', st, 3, '0 0 0 0'); ini.append('taskbar/startbutton.label=#FFFFFF')
    elif not cprops.get(('TravelBack::AnimationButton', '1', 'IMAGEFILE')) and not sprops.get(('TravelBack::AnimationButton', '1', '1', 'IMAGEFILE')):
        ini.append('taskbar/startbutton.label=' + (cprops.get(('Start::Button', '', 'TEXTCOLOR')) or '#FFFFFF'))   # Beta 1: a white flag and the word on the button
    ini.append('start.layout=longhorn')
    print('Longhorn Start menu: yes')

# the controls the programs draw (shell/ui.c: push buttons, check boxes, radio buttons, drop-downs, edit and list frames, scroll
# bars, tabs, group boxes, command links, progress bars, list headers, selection, tooltips, trackbars, tree glyphs, toolbar
# buttons): the picture at 96 dpi (IMAGEFILE, else IMAGEFILE1) and, for the parts that lay a symbol over it, the symbol
# (GLYPHIMAGEFILE; for the scroll bar's arrow buttons the arrows are IMAGEFILE1 over IMAGEFILE). The first class that has it.
controls = {
    'controls/button': (('Button', 'PUSHBUTTON'),), 'controls/check': (('Button', 'CHECKBOX'),),
    'controls/radio': (('Button', 'RADIOBUTTON'),), 'controls/groupbox': (('Button', 'GROUPBOX'),),
    'controls/commandlink': (('Button', 'COMMANDLINK'),), 'controls/commandlink_glyph': (('Button', 'COMMANDLINKGLYPH'),),
    'controls/combo': (('Combobox', 'READONLY'),), 'controls/combo_border': (('Combobox', 'BORDER'),),
    'controls/combo_button': (('Combobox', 'DROPDOWNBUTTONRIGHT'), ('Combobox', 'DROPDOWNBUTTON')),
    'controls/edit': (('Edit', 'EDITBORDER_NOSCROLL'),), 'controls/listbox': (('Listbox', 'BORDER_NOSCROLL'),),
    'controls/scroll_arrow': (('ScrollBar', 'ARROWBTN'),),
    'controls/scroll_thumb_v': (('ScrollBar', 'THUMBBTNVERT'),), 'controls/scroll_track_v': (('ScrollBar', 'LOWERTRACKVERT'),),
    'controls/scroll_gripper_v': (('ScrollBar', 'GRIPPERVERT'),),
    'controls/scroll_thumb_h': (('ScrollBar', 'THUMBBTNHORZ'),), 'controls/scroll_track_h': (('ScrollBar', 'LOWERTRACKHORZ'),),
    'controls/scroll_gripper_h': (('ScrollBar', 'GRIPPERHORZ'),),
    'controls/tab': (('Tab', 'TABITEM'),), 'controls/tab_left': (('Tab', 'TABITEMLEFTEDGE'),),
    'controls/tab_selected': (('Tab', 'TOPTABITEM'),), 'controls/tab_pane': (('Tab', 'PANE'),),
    'controls/progress_bar': (('Progress', 'BAR'),), 'controls/progress_fill': (('Progress', 'FILL'), ('Progress', 'CHUNK')),
    'controls/header': (('Header', 'HEADERITEM'),), 'controls/header_sort': (('Header', 'HEADERSORTARROW'),),
    'controls/listitem': (('Explorer::ListView', 'LISTITEM'), ('ListView', 'LISTITEM')),
    'controls/tooltip': (('ToolTip', 'STANDARD'),),
    'controls/trackbar_track': (('TrackBar', 'TRACK'),), 'controls/trackbar_thumb': (('TrackBar', 'THUMBBOTTOM'), ('TrackBar', 'THUMB')),
    'controls/tree_glyph': (('Explorer::TreeView', 'GLYPH'), ('TreeView', 'GLYPH')),
    'controls/toolbar_button': (('Toolbar', 'BUTTON'),),
}
def first(cls, p, *keys):
    for k in keys:
        v = cprops.get((cls, p, k))
        if v: return v
    return None
found = []
for f, cands in controls.items():
    for cls, p in cands:
        pic = first(cls, p, 'IMAGEFILE', 'IMAGEFILE1')
        if not pic: continue
        image(pic, os.path.join(dest, f + '.png'))
        count = cprops.get((cls, p, 'IMAGECOUNT'), '1')
        ini.append('%s.count=%s' % (f, count))
        ini.append('%s.margins=%s' % (f, cprops.get((cls, p, 'SIZINGMARGINS'), '0 0 0 0')))
        glyph = cprops.get((cls, p, 'GLYPHIMAGEFILE')) or (cprops.get((cls, p, 'IMAGEFILE1')) if cprops.get((cls, p, 'IMAGEFILE')) and p == 'ARROWBTN' else None)
        if glyph:
            image(glyph, os.path.join(dest, f + '_glyph.png'))
            ini.append('%s_glyph.count=%s' % (f, count)); ini.append('%s_glyph.margins=0 0 0 0' % f)
        found.append(f.split('/')[1]); break
# the selection of lists (Explorer's glass): one picture per state, stacked here as hot, selected, selected without focus,
# hot and selected, so it draws as the other parts do
for cls in ('Explorer::ListView', 'ListView'):
    states = ('HOT', 'SELECTED', 'SELECTEDNOTFOCUS', 'HOTSELECTED')
    pics = [sprops.get((cls, 'LISTITEM', st, 'IMAGEFILE')) for st in states]
    if not all(pics): continue
    parts_ = []
    for i, r in enumerate(pics):
        out = os.path.join(tmp, 'li%d.png' % i); image(r, out); parts_.append(Image.open(out))
    w = max(im.width for im in parts_); h = max(im.height for im in parts_)
    sheet = Image.new('RGBA', (w, h * 4))
    for i, im in enumerate(parts_): sheet.paste(im.resize((w, h)), (0, i * h))
    os.makedirs(os.path.join(dest, 'controls'), exist_ok=True); sheet.save(os.path.join(dest, 'controls', 'listitem.png'))
    ini.append('controls/listitem.count=4')
    ini.append('controls/listitem.margins=%s' % (sprops.get((cls, 'LISTITEM', 'SELECTED', 'SIZINGMARGINS')) or cprops.get((cls, 'LISTITEM', 'SIZINGMARGINS'), '2 2 2 2')))
    found.append('listitem'); break
print('controls:', ' '.join(found))
for k in ('CAPTIONTEXT', 'INACTIVECAPTIONTEXT', 'ACTIVECAPTION', 'INACTIVECAPTION', 'MENUHILIGHT', 'HIGHLIGHT', 'HIGHLIGHTTEXT', 'MENU', 'MENUTEXT'):
    if k in sysm: ini.append('%s=%s' % (k.lower(), sysm[k]))
# build 4074's Aero has the pictures its desktop compositor drew with (class CompositedWindow, PNGs under type STREAM). Its frame,
# taskbar and Sidebar were glass then: lhglass.on tells Wayhorn to draw them so
def stream(part, out):
    n = next((v for (c, p, k), v in cprops.items() if c == 'CompositedWindow' and p == part and k == 'BITMAPREF'), None)
    if not n: return False
    r = subprocess.run(['wrestool', '-x', '--raw', '--type=STREAM', '--name=' + n, ms], capture_output=True)
    if r.returncode or r.stdout[:4] != b'\x89PNG': return False
    os.makedirs(os.path.dirname(out), exist_ok=True); open(out, 'wb').write(r.stdout); return True
if name == 'longhorn-aero' and all([stream(p, os.path.join(dest, 'lhglass', n + '.png')) for p, n in (('10', 'btn_min'), ('9', 'btn_max'), ('7', 'btn_close'), ('11', 'btn_restore'), ('27', 'flag'))]):
    ini.append('lhglass.on=#FFFFFF')
os.makedirs(dest, exist_ok=True)
open(os.path.join(dest, 'style.ini'), 'w').write('\n'.join(ini) + '\n')
shutil.rmtree(tmp, ignore_errors=True)
if missing: print('warning: no picture for', ', '.join(missing), '(those parts fall back to the built-in Basic art)')
print('imported "%s" into %s' % (name, dest))
