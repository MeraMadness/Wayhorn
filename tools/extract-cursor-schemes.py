#!/usr/bin/env python3
"""Vista's pointer schemes as Xcursor themes, from YOUR OWN install image, into local-assets/wayhorn/cursors/<id>/.
   usage: tools/extract-cursor-schemes.py [install.wim] [image index, default 4]          needs: wimlib-imagex, icoutils, Pillow

The schemes and their files are the registry's (SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Control Panel\\Cursors\\Schemes),
their names main.cpl's; the .cur/.ani files are Windows\\Cursors (tools/extract-assets.sh puts them in local-assets/win/Cursors).
An empty slot of a scheme is Windows' built-in cursor (user32.dll), as in Windows. The Windows Inverted schemes are left out:
their cursors invert what is under them, which an Xcursor cannot do. local-assets/wayhorn/cursors/schemes.txt lists the themes
(id <TAB> name) for Personalization > Mouse Pointers, which links the one you pick into ~/.local/share/icons."""
import io, os, re, struct, subprocess, sys
from PIL import Image

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
WIM = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, 'local-assets/.work/install.wim')
IDX = sys.argv[2] if len(sys.argv) > 2 else '4'
CURS = os.path.join(ROOT, 'local-assets/win/Cursors')
OUT = os.path.join(ROOT, 'local-assets/wayhorn/cursors')
WORK = os.path.join(ROOT, 'local-assets/.work/cursor-src')
os.makedirs(WORK, exist_ok=True)

def wim(path):
    dest = os.path.join(WORK, os.path.basename(path))
    if not os.path.exists(dest):
        subprocess.run(['wimlib-imagex', 'extract', WIM, IDX, path, '--dest-dir=' + WORK, '--no-acls', '--nullglob'],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    return dest if os.path.exists(dest) else None

# ---- the registry (regf): just enough to read one key's values ----
class Hive:
    def __init__(self, path): self.d = open(path, 'rb').read()
    def cell(self, off): return 0x1000 + off + 4
    def nk(self, off):
        d, p = self.d, self.cell(off)
        nsub, sl = struct.unpack_from('<I', d, p + 0x14)[0], struct.unpack_from('<I', d, p + 0x1c)[0]
        nv, vl = struct.unpack_from('<I', d, p + 0x24)[0], struct.unpack_from('<I', d, p + 0x28)[0]
        nlen, flags = struct.unpack_from('<H', d, p + 0x48)[0], struct.unpack_from('<H', d, p + 2)[0]
        raw = d[p + 0x4c:p + 0x4c + nlen]
        return (raw.decode('latin-1') if flags & 0x20 else raw.decode('utf-16-le')), nsub, sl, nv, vl
    def subkeys(self, off):
        _, nsub, sl, _, _ = self.nk(off); out = []
        def walk(l):
            p = self.cell(l); sig = self.d[p:p + 2]; n = struct.unpack_from('<H', self.d, p + 2)[0]
            if sig in (b'lf', b'lh'): out.extend(struct.unpack_from('<I', self.d, p + 4 + i * 8)[0] for i in range(n))
            elif sig == b'li': out.extend(struct.unpack_from('<I', self.d, p + 4 + i * 4)[0] for i in range(n))
            elif sig == b'ri':
                for i in range(n): walk(struct.unpack_from('<I', self.d, p + 4 + i * 4)[0])
        if nsub: walk(sl)
        return out
    def values(self, off):
        _, _, _, nv, vl = self.nk(off); res = {}
        for i in range(nv):
            vo = struct.unpack_from('<I', self.d, self.cell(vl) + i * 4)[0]; p = self.cell(vo)
            nlen, dlen, doff, typ, flags = struct.unpack_from('<HIIIH', self.d, p + 2)
            name = self.d[p + 0x14:p + 0x14 + nlen].decode('latin-1' if flags & 1 else 'utf-16-le')
            data = struct.pack('<I', doff)[:dlen & 0x7fffffff] if dlen & 0x80000000 else self.d[self.cell(doff):self.cell(doff) + dlen]
            res[name] = data.decode('utf-16-le', 'replace').rstrip('\0') if typ in (1, 2) else data
        return res
    def find(self, path):
        off = struct.unpack_from('<I', self.d, 0x24)[0]
        for part in path.split('\\'):
            for s in self.subkeys(off):
                if self.nk(s)[0].lower() == part.lower(): off = s; break
            else: return None
        return off

def strings(mui):
    out = {}
    lst = subprocess.run(['wrestool', '-l', '--type=6', mui], capture_output=True, text=True).stdout
    for m in re.finditer(r"--name=(\d+)", lst):
        blk = int(m.group(1))
        d = subprocess.run(['wrestool', '-x', '--raw', '--type=6', '--name=%d' % blk, mui], capture_output=True).stdout; p = 0
        for i in range(16):
            if p + 2 > len(d): break
            n, = struct.unpack_from('<H', d, p); p += 2
            if n: out[(blk - 1) * 16 + i] = d[p:p + 2 * n].decode('utf-16le').strip()
            p += 2 * n
    return out

# ---- .cur / .ani ----
def dib(data, w, h):
    """a DIB cursor image (XOR bitmap + AND mask) as RGBA; pixels that invert the screen become black with a white rim"""
    hs, bw, bh2, planes, bpp = struct.unpack_from('<IiiHH', data, 0)
    ncol = struct.unpack_from('<I', data, 32)[0] or (1 << bpp if bpp <= 8 else 0)
    pal = [data[hs + i * 4:hs + i * 4 + 3][::-1] for i in range(ncol)]
    off = hs + ncol * 4
    rs = ((bw * bpp + 31) // 32) * 4; ms = ((bw + 31) // 32) * 4
    bh = abs(bh2) // 2
    xor, mask = data[off:off + rs * bh], data[off + rs * bh:off + rs * bh + ms * bh]
    im = Image.new('RGBA', (bw, bh)); px = im.load(); inv = []
    has_alpha = bpp == 32 and any(xor[i + 3] for i in range(0, len(xor), 4))
    for y in range(bh):
        row = bh - 1 - y
        for x in range(bw):
            if bpp == 32:
                b, g, r, a = xor[row * rs + x * 4:row * rs + x * 4 + 4]
            elif bpp == 24:
                b, g, r = xor[row * rs + x * 3:row * rs + x * 3 + 3]; a = 255
            else:
                bit = x * bpp; v = (xor[row * rs + bit // 8] >> (8 - bpp - bit % 8)) & ((1 << bpp) - 1)
                r, g, b = pal[v] if v < len(pal) else (0, 0, 0); a = 255
            m = (mask[row * ms + x // 8] >> (7 - x % 8)) & 1 if mask else 0
            if has_alpha: px[x, y] = (r, g, b, a)
            elif m == 0: px[x, y] = (r, g, b, 255)
            elif (r, g, b) != (0, 0, 0): px[x, y] = (0, 0, 0, 255); inv.append((x, y))
            else: px[x, y] = (0, 0, 0, 0)
    for x, y in inv:                                           # the white rim around inverting pixels
        for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1)):
            if 0 <= x + dx < bw and 0 <= y + dy < bh and px[x + dx, y + dy][3] == 0: px[x + dx, y + dy] = (255, 255, 255, 255)
    return im

def cur(data):
    """the largest image of a .cur/.ico: (RGBA image, hot x, hot y)"""
    _, typ, n = struct.unpack_from('<HHH', data, 0)
    best = None
    for i in range(n):
        w, h, _, _, hx, hy, size, off = struct.unpack_from('<BBBBHHII', data, 6 + i * 16)
        w, h = w or 256, h or 256
        if not best or w > best[0]: best = (w, h, hx if typ == 2 else 0, hy if typ == 2 else 0, data[off:off + size])
    w, h, hx, hy, img = best
    im = Image.open(io.BytesIO(img)).convert('RGBA') if img[:4] == b'\x89PNG' else dib(img, w, h)
    return im, hx, hy

def ani(data):
    """an animated cursor: [(image, hot x, hot y, delay ms)]"""
    frames, rate, seq, jif = [], None, None, 10
    def chunks(d, p, end):
        while p + 8 <= end:
            cid, size = d[p:p + 4], struct.unpack_from('<I', d, p + 4)[0]
            yield cid, p + 8, size
            p += 8 + size + (size & 1)
    for cid, p, size in chunks(data, 12, len(data)):
        if cid == b'anih': jif = struct.unpack_from('<I', data, p + 28)[0] or 10
        elif cid == b'rate': rate = list(struct.unpack_from('<%dI' % (size // 4), data, p))
        elif cid == b'seq ': seq = list(struct.unpack_from('<%dI' % (size // 4), data, p))
        elif cid == b'LIST' and data[p:p + 4] == b'fram':
            for c2, p2, s2 in chunks(data, p + 4, p + size):
                if c2 == b'icon': frames.append(cur(data[p2:p2 + s2]))
    order = seq or list(range(len(frames)))
    return [(frames[f][0], frames[f][1], frames[f][2], int((rate[i] if rate else jif) * 1000 / 60)) for i, f in enumerate(order) if f < len(frames)]

def load(path):
    d = open(path, 'rb').read()
    if d[:4] == b'RIFF': return ani(d)
    im, hx, hy = cur(d); return [(im, hx, hy, 0)]

def write_xcursor(path, frames):
    toc, chunks, pos = [], [], 16 + 12 * len(frames)
    for im, hx, hy, delay in frames:
        w, h = im.size; nominal = max(w, h)
        px = im.load(); pix = bytearray()
        for y in range(h):
            for x in range(w):
                r, g, b, a = px[x, y]
                pix += struct.pack('<I', (a << 24) | (r * a // 255 << 16) | (g * a // 255 << 8) | (b * a // 255))   # premultiplied ARGB
        chunk = struct.pack('<IIIIIIIII', 36, 0xfffd0002, nominal, 1, w, h, hx, hy, delay) + bytes(pix)
        toc.append(struct.pack('<III', 0xfffd0002, nominal, pos)); chunks.append(chunk); pos += len(chunk)
    with open(path, 'wb') as f:
        f.write(b'Xcur' + struct.pack('<III', 16, 0x10000, len(frames)) + b''.join(toc) + b''.join(chunks))

# the 15 slots of a scheme, in the registry's order, with the X cursor names each one answers to
ROLES = [
    ('left_ptr', 'default', 'arrow', 'top_left_arrow', 'left_arrow'),
    ('help', 'question_arrow', 'whats_this', 'left_ptr_help'),
    ('progress', 'left_ptr_watch', 'half-busy', 'wait-progress'),
    ('wait', 'watch', 'clock'),
    ('crosshair', 'cross', 'tcross', 'cell', 'color-picker'),
    ('text', 'xterm', 'ibeam', 'vertical-text'),
    ('pencil', 'draft'),
    ('not-allowed', 'no-drop', 'forbidden', 'circle', 'crossed_circle', 'dnd-no-drop'),
    ('ns-resize', 'sb_v_double_arrow', 'v_double_arrow', 'row-resize', 'n-resize', 's-resize', 'top_side', 'bottom_side', 'size_ver', 'split_v'),
    ('ew-resize', 'sb_h_double_arrow', 'h_double_arrow', 'col-resize', 'e-resize', 'w-resize', 'left_side', 'right_side', 'size_hor', 'split_h'),
    ('nwse-resize', 'size_fdiag', 'bd_double_arrow', 'nw-resize', 'se-resize', 'top_left_corner', 'bottom_right_corner'),
    ('nesw-resize', 'size_bdiag', 'fd_double_arrow', 'ne-resize', 'sw-resize', 'top_right_corner', 'bottom_left_corner'),
    ('move', 'fleur', 'all-scroll', 'size_all', 'grabbing', 'dnd-move', 'closedhand'),
    ('up_arrow', 'center_ptr', 'sb_up_arrow'),
    ('pointer', 'hand2', 'hand1', 'hand', 'grab', 'openhand', 'dnd-none'),
]
USER32 = [100, 112, 111, 102, 103, 101, 113, 110, 108, 107, 105, 106, 109, 104, 114]     # Windows' built-in cursor for each slot

def main():
    sw = wim('/Windows/System32/config/SOFTWARE') or os.path.join(ROOT, 'local-assets/.work/hive/SOFTWARE')
    hv = Hive(sw)
    key = hv.find('Microsoft\\Windows\\CurrentVersion\\Control Panel\\Cursors\\Schemes')
    schemes = hv.values(key)
    info = subprocess.run(['wimlib-imagex', 'info', WIM, IDX], capture_output=True, text=True).stdout
    lang = re.search(r'^Default Language:\s*(\S+)', info, re.M)      # the disc's: en-US, fr-FR, it-IT...
    mui = wim('/Windows/System32/%s/main.cpl.mui' % (lang.group(1) if lang else 'en-US'))
    names = strings(mui) if mui else {}
    u32 = wim('/Windows/System32/user32.dll')
    builtin = {}
    for n in USER32:
        f = os.path.join(WORK, 'u32_%d.cur' % n)
        subprocess.run(['wrestool', '-x', '--type=12', '--name=%d' % n, u32, '-o', f], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        if os.path.exists(f): builtin[n] = load(f)
    listed = []
    def make(tid, title, files):
        d = os.path.join(OUT, tid, 'cursors'); os.makedirs(d, exist_ok=True)
        for i, aliases in enumerate(ROLES):
            src = files[i] if i < len(files) else ''
            fr = None
            if src:
                p = os.path.join(CURS, os.path.basename(src.replace('\\', '/')))
                hit = [x for x in os.listdir(CURS) if x.lower() == os.path.basename(p).lower()]
                if hit: fr = load(os.path.join(CURS, hit[0]))
            if fr is None: fr = builtin.get(USER32[i])
            if not fr: continue
            write_xcursor(os.path.join(d, aliases[0]), fr)
            for a in aliases[1:]:
                l = os.path.join(d, a)
                if os.path.lexists(l): os.remove(l)
                os.symlink(aliases[0], l)
        with open(os.path.join(OUT, tid, 'index.theme'), 'w') as f:
            f.write('[Icon Theme]\nName=%s\nComment=A Windows Vista pointer scheme\n' % title)
        listed.append((tid, title.strip()))
    make('wayhorn-none', '(None)', [])                        # every slot Windows' own: Vista's "(None)"
    for key_name, v in schemes.items():
        parts = v.split(',')
        files, label = parts[:15], parts[-1]
        m = re.search(r'-(\d+)$', label)
        title = (names.get(int(m.group(1)), key_name) if m else key_name).strip()
        if 'Inverted' in title: continue
        tid = 'wayhorn-' + (re.sub(r'[^a-z0-9]+', '-', title.lower()).strip('-') or 'scheme-%d' % len(listed))      # (Russian, Japanese...)
        make(tid, title, files)
    with open(os.path.join(OUT, 'schemes.txt'), 'w') as f:
        for tid, title in sorted(listed, key=lambda t: t[1].lower()): f.write('%s\t%s\n' % (tid, title))
    print('pointer schemes: %d themes in %s' % (len(listed), OUT))

main()
