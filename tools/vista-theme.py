#!/usr/bin/env python3
# A whole Windows Vista theme (the kind people shared on DeviantArt) from YOUR OWN download, for Personalization > Theme:
#
#   tools/vista-theme.py <theme.zip | .rar | .7z | its unpacked folder> [name]
#
# Themes made for the Longhorn builds (longhorn.ms: Protoplex...) work too: they keep their taskbar, Start button and Sidebar. A package
# inside the package is opened, a self-extracting .exe only as an archive.
# Beyond the .msstyles (tools/msstyles-import.py: controls, menus, opaque frames) it reads what else the package brings:
#   the .msstyles' own glass    the caption buttons over Aero's glass (class DWMWindow, by its ATLASRECT properties), the Start orb and Control Panel's pane
#   shellstyle.dll              Explorer's toolbar and details pane (with shell32.dll: whether the pane is on top), in other colours for
#                               documents, music and pictures when the theme has them
#   oobefldr.dll                the Welcome Center's header
#   *.wsstyles                  the Sidebar's background
#   *.theme, pictures           the glass colour and the wallpaper
# Everything goes to ~/.local/share/wayhorn/styles/<name> and stays there: it is its author's and Microsoft's artwork, never published.
# Nothing in the package is run, its files are only read. Not read: logon screens (.logonvista is scrambled), installers, icons.
# needs: icoutils (wrestool), python3 with Pillow, and 7z for an archive (for .rar also bsdtar, unrar or unar)
import colorsys, io, os, re, shutil, struct, subprocess, sys, tempfile
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
if len(sys.argv) < 2: sys.exit('usage: tools/vista-theme.py <theme.zip | folder> [name]')
src = os.path.abspath(sys.argv[1])
if not shutil.which('wrestool'): sys.exit('missing tool: wrestool (icoutils)')

tmp = tempfile.mkdtemp(prefix='wayhorn-vtheme-')
try:
    if os.path.isdir(src) and not any(n.lower().endswith('.msstyles') for _, _, ns in os.walk(src) for n in ns):   # a folder that only holds the package
        inside = [os.path.join(d, n) for d, _, ns in os.walk(src) for n in ns if n.lower().endswith(('.zip', '.rar', '.7z', '.exe'))]
        if len(inside) == 1: src = inside[0]
    if os.path.isfile(src):                                  # an .exe that unpacks itself is opened as the archive it holds, never run
        print('== unpacking the theme', flush=True)
        def unpack():                                        # 7z first; it often comes without RAR's method, for its licence: then the others
            z = shutil.which('7z') or shutil.which('7zz') or shutil.which('7za'); x = tmp + '/x'; tried = False
            for c in ([z, 'x', '-y', '-p', '-o' + x, src], ['bsdtar', '-xf', src, '-C', x], ['unrar', 'x', '-y', '-p-', '-idq', src, x + '/'], ['unar', '-q', '-f', '-o', x, src]):
                if not c[0] or not shutil.which(c[0]): continue
                shutil.rmtree(x, ignore_errors=True); os.makedirs(x); tried = True
                if subprocess.run(c, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, stdin=subprocess.DEVNULL).returncode == 0: return
            if not tried: sys.exit('missing tool: 7z (p7zip or 7zip)')
            sys.exit('the archive could not be opened: damaged, with a password' + (', or a .rar that needs the "unrar" program' if src.lower().endswith('.rar') and not shutil.which('unrar') else ''))
        unpack()
        root = tmp + '/x'
    else: root = src
    files = []
    for d, sub, names in os.walk(root):                      # links are not followed: an archive could point outside itself
        sub[:] = [s for s in sub if not os.path.islink(os.path.join(d, s))]
        files += [os.path.join(d, n) for n in names if not os.path.islink(os.path.join(d, n)) and os.path.isfile(os.path.join(d, n))]
    def ending(*e): return sorted((f for f in files if f.lower().endswith(e)), key=files_first)
    files_first = lambda f: (f.count('/'), f)
    styles = ending('.msstyles')
    if not styles: sys.exit('there is no .msstyles file in it: not a Windows Vista theme')
    only = os.environ.get('WAYHORN_ONE_STYLE')
    if len(styles) > 1 and not only and len(sys.argv) < 3:   # variants (with and without glass, colours): each one is a theme of its own
        ok = 0
        for m in styles[:12]: ok += subprocess.run([sys.executable, os.path.abspath(__file__), root], env=dict(os.environ, WAYHORN_ONE_STYLE=m, WAYHORN_PACKAGE=re.sub(r'[\x00-\x1f=]', ' ', os.path.splitext(os.path.basename(src.rstrip('/')))[0])[:60])).returncode == 0
        if not ok: sys.exit('none of its visual styles could be read')
        sys.exit(0)
    ms = only if only in styles else styles[0]
    mine, stem = os.path.dirname(ms) + '/', os.path.splitext(os.path.basename(ms))[0].lower()
    others = [os.path.dirname(m) + '/' for m in styles if os.path.dirname(m) + '/' != mine and not mine.startswith(os.path.dirname(m) + '/')]
    files = [f for f in files if not f.startswith(tuple(others))]        # the other variants' files are not this one's
    files_first = lambda f: (os.path.splitext(os.path.basename(f))[0].lower() != stem, not f.startswith(mine), f.count('/'), f)
    title = os.path.splitext(os.path.basename(ms))[0]
    ident = sys.argv[2] if len(sys.argv) > 2 else re.sub('[^a-z0-9]+', '-', title.lower()).strip('-')
    if not re.fullmatch('[a-z0-9][a-z0-9-]*', ident): sys.exit('no usable name: give one, in small letters')
    if ident in ('aero', 'aerovg') or ident.startswith(('longhorn', 'vista-5259')): ident += '-theme'      # never over a theme with its own script
    package = os.environ.get('WAYHORN_PACKAGE') or re.sub(r'[\x00-\x1f=]', ' ', os.path.splitext(os.path.basename(src.rstrip('/')))[0])[:60]
    def older(i):                                            # the package that a theme of this name came from, '' when it has none noted
        try: return next((l.split('=', 1)[1].strip() for l in open(os.path.join(os.environ.get('XDG_DATA_HOME') or os.path.expanduser('~/.local/share'), 'wayhorn', 'styles', i, 'style.ini')) if l.startswith('vista.package=')), '')
        except OSError: return ''
    if len(sys.argv) < 3 and older(ident) not in ('', package):   # two packages with a style of the same name: both stay
        ident += '-' + re.sub('[^a-z0-9]+', '-', package.lower()).strip('-'); title += ' (%s)' % package
    out = os.path.join(os.environ.get('XDG_DATA_HOME') or os.path.expanduser('~/.local/share'), 'wayhorn', 'styles', ident)

    print('== the visual style', flush=True)
    r = subprocess.run([sys.executable, os.path.join(HERE, 'msstyles-import.py'), ms, ident], capture_output=True, text=True)
    if r.returncode: sys.exit('the visual style could not be read: it may be for Windows XP or 7\n' + (r.stderr.strip().split('\n') or [''])[-1])
    longhorn = any(l.startswith('sidebar/background.') for l in open(os.path.join(out, 'style.ini')))
    for sub in ('glass', 'assets') + (() if longhorn else ('start', 'taskbar')): shutil.rmtree(os.path.join(out, sub), ignore_errors=True)   # start, taskbar: the pictures for windows without glass
    tsv = tmp + '/props.tsv'
    subprocess.run([sys.executable, os.path.join(HERE, 'msstyles-dump.py'), ms, os.path.join(os.path.dirname(ms), 'en-US', os.path.basename(ms) + '.mui'), tsv], check=True, stdout=subprocess.DEVNULL)
    prop, sprop = {}, {}
    for l in open(tsv):
        c = l.rstrip('\n').split('\t')
        if len(c) >= 6 and not l.startswith('#'): prop.setdefault((c[0], c[1], c[3]), c[5]); sprop[c[0], c[1], c[2], c[3]] = c[5]

    def res(f, t, n): return subprocess.run(['wrestool', '-x', '--raw', '--type=' + t, '--name=' + n, f], capture_output=True).stdout
    def dib(b):                                              # a bitmap resource has no file header
        if len(b) < 40: return None
        if b[:2] != b'BM':
            h, bpp, cu = struct.unpack('<I', b[:4])[0], struct.unpack('<H', b[14:16])[0], struct.unpack('<I', b[32:36])[0]
            n = (cu or 1 << bpp) if bpp <= 8 else cu
            b = b'BM' + struct.pack('<IHHI', 14 + len(b), 0, 0, 14 + h + 4 * n) + b
        try: im = Image.open(io.BytesIO(b)); im.load(); return im
        except Exception: return None
    def png(b):
        try: im = Image.open(io.BytesIO(b)); im.load(); return im.convert('RGBA')
        except Exception: return None
    def save(im, rel):
        p = os.path.join(out, rel); os.makedirs(os.path.dirname(p), exist_ok=True); im.save(p)
    got, ini = [], ['vista.name=' + re.sub(r'[\x00-\x1f=]', ' ', title)[:60], 'vista.package=' + package]

    if longhorn:                                             # made for a Longhorn build (Protoplex, for 3718): opaque frames, that build's taskbar and Start menu, and the package's own icons, banner and logon screen
        art = tmp + '/art'; os.makedirs(art)
        for n, names in {'shell32.dll': ('shell32.dll',), 'imageres.dll': ('imageres.dll', 'imageres.wsb.dll', 'imageres.nsb.dll'), 'winbrand.dll': ('winbrand.dll',), 'shellbrd.dll': ('shellbrd.dll',), 'basebrd.dll': ('basebrd.dll',), 'logonui.exe': ('logonui.exe',)}.items():
            f = next((f for k in names for f in ending('/' + k)), None)
            if f: shutil.copyfile(f, os.path.join(art, n)); got += {'shell32.dll': ['icons'], 'winbrand.dll': ['banner'], 'logonui.exe': ['logon screen']}.get(n, [])
        if os.listdir(art): subprocess.run([sys.executable, os.path.join(HERE, 'longhorn-art.py'), art, ident], check=False, stdout=subprocess.DEVNULL)
        # Build 3718 draws its taskbar and Sidebar with the pictures of imageres.dll, not with the visual style's: 1001 the Sidebar (the bar is
        # the same turned on its side), 1012 the Start button, 1014 / 1015 a window's button under the pointer / of the window in use,
        # 1028 the rule between two tiles, 1044 and 1045 the clock's face and its glass
        have = os.path.join(art, 'imageres.dll'); pic = lambda n: png(res(have, 'PNGFILE', str(n))) if os.path.exists(have) else None
        lines = open(os.path.join(out, 'style.ini')).read().split('\n')
        def part(name, im, count=1, margins='0 0 0 0'):
            save(im, name + '.png'); lines[:] = [l for l in lines if not re.match(re.escape(name) + r'\.(count|margins)=', l)] + ['%s.count=%d' % (name, count), '%s.margins=%s' % (name, margins)]
        side = pic(1001)
        if side and side.width >= 60:
            part('sidebar/background', side, 1, '8 0 0 0'); part('taskbar/background', side.resize((side.width, 64), Image.LANCZOS).transpose(Image.ROTATE_270).resize((64, 30), Image.LANCZOS))
            hot, lit = pic(1014), pic(1015)
            if hot and lit and hot.size == lit.size:
                sheet = Image.new('RGBA', (hot.width, hot.height * 6))      # normal (nothing), hot, pressed, disabled, in use, in use and hot
                for k, im in ((1, hot), (2, lit), (4, lit), (5, lit)): sheet.paste(im, (0, k * hot.height))
                part('taskbar/button', sheet, 6, '6 6 5 5')
            st = Image.new('RGBA', (8, 90)); st.paste((255, 255, 255, 46), (0, 30, 8, 60)); st.paste((255, 255, 255, 70), (0, 60, 8, 90)); part('taskbar/startbutton', st, 3)
            for n, name in ((1028, 'plex/rule'), (1044, 'plex/clock'), (1045, 'plex/clockglass')):
                im = pic(n)
                if im and im.getbbox(): part(name, im)
            got.append('taskbar and Sidebar')
        m = re.fullmatch(r'IMAGE_(\d+)', prop.get(('Rebar', '', 'IMAGEFILE'), '')); im = dib(res(ms, '2', m[1])) if m else None
        if im: im = im.convert('RGB'); part('plex/header', im.crop((0, im.height - 5, im.width, im.height - 2)).resize((im.width, 1), Image.BOX))      # the last rows: the colours from side to side of Explorer's bands
        up = os.path.join(out, 'start/userpane.png')          # an empty user pane: the author's menu has none
        if os.path.exists(up):
            a = Image.open(up).convert('RGBA').getchannel('A'); n = a.histogram()
            if sum(n[:16]) > 0.9 * a.width * a.height: os.remove(up)
        open(os.path.join(out, 'style.ini'), 'w').write('\n'.join(lines))
        open(os.path.join(out, 'style.ini'), 'a').write('\n' + '\n'.join(ini + ['vista.scheme=basic']) + '\n')
        print('imported "%s", a Longhorn theme' % ident); print('with: ' + (', '.join(got) or 'the visual style only')); sys.exit(0)

    f = os.path.join(out, 'controls/listitem.png')           # the selected row, under text that Wayhorn keeps black: a dark one is let through more
    if os.path.exists(f):
        im = Image.open(f).convert('RGBA'); w = Image.new('RGBA', im.size, 'white'); w.alpha_composite(im); g = w.convert('L')
        n = next((int(l.split('=')[1]) for l in open(os.path.join(out, 'style.ini')) if re.match(r'controls/listitem\.count=\d+$', l)), 1); h = im.height // max(1, n)
        for k in range(max(1, n)):
            b = (0, k * h, im.width, (k + 1) * h); px = g.crop(b).tobytes(); m = sum(px) / max(1, len(px))
            if m < 200: c = im.crop(b); c.putalpha(c.getchannel('A').point(lambda v, q=(255 - 212) / (255 - m): round(v * q))); im.paste(c, b[:2])
        im.save(f)

    atlas = png(res(ms, 'STREAM', '850'))
    want = {'btn_min': '5', 'btn_max': '3', 'btn_close': '7', 'glyph_min': '26', 'glyph_max': '22', 'glyph_close': '13', 'glyph_restore': '30'}
    boxes = {k: tuple(int(x) for x in prop.get(('DWMWindow', p, 'ATLASRECT'), '').split()) for k, p in want.items()}
    if atlas and all(len(b) == 4 and 0 <= b[0] < b[2] <= atlas.width and 0 <= b[1] < b[3] <= atlas.height and (b[3] - b[1]) % 4 == 0 for b in boxes.values()):
        for k, b in boxes.items(): save(atlas.crop(b), 'glass/%s.png' % k)
        ini.append('glass.buttons=1'); got.append('window buttons')
    m = re.fullmatch(r'IMAGE_(\d+)', prop.get(('StartMiddle::Button', '', 'IMAGEFILE1'), ''))      # normal, hover and pressed, one under the other; 1 is the size for 96 dpi
    im = png(res(ms, 'IMAGE', m[1])) if m else None
    if im and 24 <= im.width <= 200 and 48 <= im.height <= 400 and im.getbbox(): save(im, 'assets/orb.png'); got.append('Start orb')
    m = re.fullmatch(r'IMAGE_(\d+)', prop.get(('ControlPanel', 'NAVIGATIONPANE', 'IMAGEFILE'), ''))
    im = png(res(ms, 'IMAGE', m[1])) if m else None
    ends = [prop.get(('ControlPanel', 'NAVIGATIONPANE', 'GRADIENTCOLOR%d' % k), '') for k in (1, 2)]
    if prop.get(('ControlPanel', 'NAVIGATIONPANE', 'BGTYPE')) == 'BORDERFILL' and (not im or im.getchannel('A').getextrema()[0] < 255):
        im = None                                            # filled with two colours, from top to bottom; Vista's own two are what Wayhorn draws
        if all(re.fullmatch('#[0-9A-F]{6}', e) for e in ends) and ends != ['#416FA6', '#6CB96E']:
            a, b = (tuple(bytes.fromhex(e[1:])) for e in ends); im = Image.new('RGB', (8, 256))
            for y in range(256): im.paste(tuple(round(p + (q - p) * y / 255) for p, q in zip(a, b)), (0, y, 8, y + 1))
    if im: save(im, 'glass/navpane.png'); got.append("Control Panel's pane")

    m = re.fullmatch(r'IMAGE_(\d+)', sprop.get(('Progress', 'FILL', 'PARTIAL', 'IMAGEFILE'), ''))       # the drives' bars in Computer
    im = png(res(ms, 'IMAGE', m[1])) if m else None
    if im:
        save(im, 'glass/drivebar.png'); mg = sprop.get(('Progress', 'FILL', 'PARTIAL', 'SIZINGMARGINS'), '')
        ini += ['glass/drivebar.count=1', 'glass/drivebar.margins=' + (mg if re.fullmatch(r'\d+ \d+ \d+ \d+', mg) else '0 0 0 0')]

    # Explorer's toolbar and details pane: shellstyle.dll's rules say which picture is whose, and the text's colour
    def ui(f, n):                                            # DirectUI markup, without its comments
        b = res(f, 'UIFILE', n).replace(b'\0', b'').decode('latin-1'); return re.sub(r'(?s)<!--.*?-->', '', b)
    def rule(t, n):
        m = re.search(r'(?s)resid="%s".*?</style>' % n, t); return m[0] if m else ''
    def picture(t, f):                                       # its first picture: a bitmap of the file, or a part of the visual style
        m = re.search(r'<TemplateBackground\s+background="(?:themeable\()?(?:resbmp\((\d+)|dtb\((\w+PreviewPaneControl::Edit), *([23]),)', t)
        if not m: return None
        if m[1]: return dib(res(f, '2', m[1]))
        n = re.fullmatch(r'IMAGE_(\d+)', prop.get((m[2], {'2': 'CARET', '3': 'BACKGROUND'}[m[3]], 'IMAGEFILE'), ''))
        return png(res(ms, 'IMAGE', n[1])) if n else None
    def colour(t, im):
        m = re.search(r'(?i)foreground\s*=\s*"(?:themeable\()?(?:argb\( *\d+, *(\d+), *(\d+), *(\d+)\)|(window)\b|gtc\((\w+(?:::Edit)?),)', t)
        if m and m[1]: return '#%02X%02X%02X' % tuple(min(255, int(x)) for x in m.groups()[:3])
        if m and m[4]: return '#FFFFFF'
        if m and re.fullmatch('#[0-9A-F]{6}', prop.get((m[5], 'EDITTEXT', 'TEXTCOLOR'), '')): return prop[m[5], 'EDITTEXT', 'TEXTCOLOR']
        px = im.convert('L').resize((16, 4)).tobytes(); return '#000000' if sum(px) / len(px) > 140 else '#FFFFFF'
    for sh in ending('shellstyle.dll'):
        t = ui(sh, '1'); bt, pt = rule(t, 'FolderBandStyle'), rule(t, 'genericlayoutstyle'); bar, pane = picture(bt, sh), picture(pt, sh)
        if bar: save(bar.convert('RGB'), 'glass/curtain_bar.png'); ini.append('glass.bar_text=' + colour(bt, bar)); got.append("Explorer's toolbar")
        if not bar or not pane: break
        # on top of the window or below, as Vista: a changed shell32.dll moves it; some packages forgot to say it came from another one
        top = title.lower().startswith('purple dream')
        for d in ending('shell32.dll'): top = top or bool(re.search(r'atom\(PreviewContainer\)"[^>]*layoutpos="top"', ui(d, '3')))
        save(pane.convert('RGB'), 'glass/curtain.png' if top else 'glass/details.png')
        if top: ini.append('glass.band=1')
        m = re.search(r'<MetadataDisplayElement\s[^>]*>', pt); ini.append('glass.details_text=' + colour(m[0] if m else '', pane)); got.append('details pane')
        kinds = 0                                            # a colour for each kind of folder: the rules name them by the folder's template
        for kind, guid, layout in (('document', 'F8626A0D-5629-4B40-8AA3-542448407BC7', 'documentslayoutstyle'), ('music', 'CBD3DD0F-C054-4278-BCD5-B7DCEE60BDA4', 'musiclayoutstyle'), ('picture', 'B55E5953-42AE-4A0E-AD8E-AAEAD90ACDB2', 'photolayoutstyle')):
            m = re.search(r'(?is)<if\s+TemplateID="\{%s\}"\s*>(.*?)</if>' % guid, bt.split('atom(ReadingPane)')[0]); kb, r = picture(m[1], sh) if m else None, rule(t, layout); kp = picture(r, sh)
            kb, kp = kb or bar, kp or pane
            if all(a.size == b.size and a.convert('RGB').tobytes() == b.convert('RGB').tobytes() for a, b in ((kb, bar), (kp, pane))): continue
            save(kb.convert('RGB'), 'glass/curtain_bar_%s.png' % kind); save(kp.convert('RGB'), 'glass/%s_%s.png' % ('curtain' if top else 'details', kind)); kinds += 1
            m = re.search(r'<MetadataDisplayElement\s[^>]*>', r); ini.append('glass.details_text_%s=%s' % (kind, colour(m[0] if m else '', kp)))
        if kinds: got.append('its colours by kind of folder')
        break
    for f in ending('oobefldr.dll'):
        im = dib(res(f, '2', '102'))
        if im: save(im.convert('RGB'), 'assets/welcome/header.png'); got.append('Welcome Center'); break
        im = None
    for f in ending('.wsstyles'):                            # Windows Sidebar Styler: a few pictures one after the other; the background is the tall one
        b = open(f, 'rb').read(8 << 20); best = None
        for at in re.finditer(re.escape(b'\x89PNG\r\n\x1a\n'), b):
            e = b.find(b'IEND', at.start()); im = png(b[at.start():e + 8]) if e > 0 else None
            if im and 100 <= im.width <= 400 and im.height > im.width and (not best or im.height > best.height): best = im
        if best: save(best, 'glass/sidebar.png'); got.append('Sidebar'); break

    pics = []
    for f in ending('.jpg', '.jpeg', '.png', '.bmp'):
        try: w, h = Image.open(f).size
        except Exception: continue
        name = f.lower()
        if w >= 1024 and h >= 600 and not re.search('preview|screenshot|thumb', name): pics.append((w * h, f))
    if pics:
        f = max(pics)[1]; Image.open(f).convert('RGB').save(os.path.join(out, 'wallpaper.jpg'), quality=95); got.append('wallpaper')
    glass = ''
    for f in ending('.theme'):
        raw = open(f, 'rb').read(1 << 20); t = raw.decode('utf-16', 'ignore') if raw[:2] in (b'\xff\xfe', b'\xfe\xff') else raw.decode('latin-1')
        m = re.search(r'(?im)^\s*ColorizationColor\s*=\s*0x([0-9a-f]{8})\s*$', t)
        if m: glass = m[1].upper(); break
    if glass in ('', '45409EFE'):                            # Vista's own blue: many authors left it there, and people chose the colour by hand. Take it from the theme's pictures
        n = [0.0] * 36; sat = [0.0] * 36; val = [0.0] * 36; every = 0
        for f in ('glass/navpane.png', 'glass/curtain.png', 'glass/curtain_bar.png'):
            f = os.path.join(out, f)
            if not os.path.exists(f): continue
            px = Image.open(f).convert('RGB').resize((48, 48)).tobytes()
            for i in range(0, len(px), 3):
                h, l, d = colorsys.rgb_to_hsv(*(c / 255 for c in px[i:i + 3])); w = l * d; every += 1
                k = int(h * 36) % 36; n[k] += w; sat[k] += w * l; val[k] += w * d
            break                                            # Control Panel's pane says it best
        k = max(range(36), key=lambda i: n[i] + n[i - 1] + n[(i + 1) % 36])
        near = [k - 1, k, (k + 1) % 36]; w = sum(n[i] for i in near)
        if every and w / every > 0.15 and w > 0.5 * sum(n):  # one clear colour, not a grey theme and not a rainbow
            h = (k + 0.5 + (n[(k + 1) % 36] - n[k - 1]) / w) / 36
            r, g, b = colorsys.hsv_to_rgb(h % 1, min(0.85, sum(sat[i] for i in near) / w), max(0.8, sum(val[i] for i in near) / w))
            glass = '70%02X%02X%02X' % (round(r * 255), round(g * 255), round(b * 255)); got.append('a matching window colour')
    elif glass: got.append('window colour')
    if glass: ini.append('vista.glass=#' + glass)

    p = os.path.join(out, 'style.ini')
    keep = [l for l in open(p) if not l.startswith(('start/', 'taskbar/', 'start.', 'taskbar.', 'glass.', 'glass/', 'vista.'))]
    open(p, 'w').write(''.join(keep).rstrip('\n') + '\n' + '\n'.join(ini) + '\n')
    print('imported "%s"' % ident)
    print('with: ' + (', '.join(got) or 'the visual style only'))
finally:
    shutil.rmtree(tmp, ignore_errors=True)
