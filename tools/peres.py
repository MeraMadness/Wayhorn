"""Pictures inside Windows programs, read without other tools: the resources of a PE file (icons, bitmaps, PNGs under any
type) and the .resources of a .NET one. Used by extract-mapped-assets.py. Needs Pillow."""
import io, struct
from PIL import Image

class PE:
    def __init__(self, path):
        d = self.d = open(path, 'rb').read(); self.tree = {}; self.nets = None
        if d[:2] != b'MZ': return
        pe = struct.unpack_from('<I', d, 60)[0]
        if d[pe:pe + 4] != b'PE\0\0': return
        ns, = struct.unpack_from('<H', d, pe + 6); osz, = struct.unpack_from('<H', d, pe + 20); o = pe + 24
        dd = o + (112 if struct.unpack_from('<H', d, o)[0] == 0x20b else 96)
        self.secs = [struct.unpack_from('<IIII', d, o + osz + 40 * i + 8) for i in range(ns)]
        rva = struct.unpack_from('<I', d, dd + 16)[0]
        if rva: self.base = self.off(rva); self.walk(self.base, [])
    def off(self, r):
        for vs, va, rs, ro in self.secs:
            if va <= r < va + max(vs, rs): return r - va + ro
        raise ValueError('address outside the file')
    def name(self, n):
        if not n & 0x80000000: return str(n)
        p = self.base + (n & 0x7fffffff); l, = struct.unpack_from('<H', self.d, p); return self.d[p + 2:p + 2 + 2 * l].decode('utf-16le', 'replace')
    def walk(self, p, ids):
        a, b = struct.unpack_from('<HH', self.d, p + 12)
        for i in range(a + b):
            n, q = struct.unpack_from('<II', self.d, p + 16 + 8 * i)
            if q & 0x80000000: self.walk(self.base + (q & 0x7fffffff), ids + [self.name(n)])
            else:
                r, s = struct.unpack_from('<II', self.d, self.base + q)
                try: f = self.off(r)
                except ValueError: continue
                self.tree.setdefault((ids[0], ids[1]), (f, s))          # the first language there is
    def res(self, t, n):
        at = self.tree.get((str(t), str(n))); return self.d[at[0]:at[0] + at[1]] if at else None
    def image(self, t, n, size=0):
        """'icon' (group n, that size; 0: the largest), 'bmp', or a picture stored under another resource type"""
        if t == 'icon':
            b = self.res(14, n)
            return b and best_icon([(w, bpp, lambda i=i: self.res(3, i)) for w, bpp, i in group(b, '<BBBBHHIH', 14)], size)
        b = self.res(2 if t == 'bmp' else t, n)
        if not b: return None
        return dib(b) if t == 'bmp' else Image.open(io.BytesIO(b)).convert('RGBA')
    def net(self, n, size=0):
        """an icon or picture of a .NET program, by its name in the program's .resources"""
        if self.nets is None: self.nets = net_items(self.d)
        b = self.nets.get(n)
        if not b: return None
        for k in range(min(len(b), 600)):
            if b[k:k + 4] == b'\0\0\1\0' and b[k + 5] == 0 and 0 < b[k + 4] < 32:
                return best_icon([(w, bpp, lambda o=o, s=s: b[k + o:k + o + s]) for w, bpp, (s, o) in group(b[k:], '<BBBBHHII', 16)], size)
            if b[k:k + 8] == b'\x89PNG\r\n\x1a\n' or b[k:k + 2] == b'BM' and b[k + 6:k + 10] == b'\0\0\0\0': return Image.open(io.BytesIO(b[k:])).convert('RGBA')
        return None

def group(b, fmt, step):
    for i in range(struct.unpack_from('<H', b, 4)[0]):
        e = struct.unpack_from(fmt, b, 6 + step * i); yield e[0] or 256, e[5], e[7] if step == 14 else (e[6], e[7])

def best_icon(items, size):
    items = [i for i in items if i[0] == size] if size else [i for i in items if i[0] == max(j[0] for j in items)]
    if not items: return None
    b = max(items, key=lambda i: i[1])[2]()
    return b and (Image.open(io.BytesIO(b)).convert('RGBA') if b[:4] == b'\x89PNG' else dib(b, True))

def dib(b, icon=False):
    """a bitmap without its file header; an icon's has a mask under it"""
    hs, w, h, _, bpp, comp, _, _, _, used, _ = struct.unpack_from('<IiiHHIIiiII', b, 0); ah = abs(h) // (2 if icon else 1)
    start = hs + 4 * (used or (1 << bpp if bpp <= 8 else 0)) + (12 if comp == 3 and hs == 40 else 0); mask = None
    if icon:
        q = start + (w * bpp + 31) // 32 * 4 * ah; st = (w + 31) // 32 * 4
        if len(b) >= q + st * ah: mask = Image.frombuffer('1', (w, ah), b[q:q + st * ah], 'raw', '1;I', st, -1).convert('L')
        b = b[:8] + struct.pack('<i', ah) + b[12:]
    if bpp == 32:
        im = Image.frombuffer('RGBA', (w, ah), b[start:start + w * ah * 4], 'raw', 'BGRA', 0, -1 if h > 0 else 1).copy()
        if im.getchannel('A').getextrema()[1]: return im
        im.putalpha(255)
    else: im = Image.open(io.BytesIO(b'BM' + struct.pack('<IHHI', 14 + len(b), 0, 0, 14 + start) + b)).convert('RGBA')
    if mask: im.putalpha(mask)
    return im

def net_items(d):
    """name -> data of every .resources (version 2) in a .NET file"""
    out = {}; at = d.find(b'\xce\xca\xef\xbe')
    def num(p):
        v = s = 0
        while True:
            c = d[p]; p += 1; v |= (c & 127) << s; s += 7
            if c < 128: return v, p
    while at >= 0:
        try:
            p = at + 12 + struct.unpack_from('<I', d, at + 8)[0]; ver, n, types = struct.unpack_from('<iii', d, p); p += 12
            if ver in (1, 2) and 0 < n < 5000 and 0 <= types < 500:
                for _ in range(types): l, p = num(p); p += l
                p += -(p - at) % 8 + 4 * n; pos = struct.unpack_from('<%di' % n, d, p); p += 4 * n; data, = struct.unpack_from('<i', d, p); p += 4; got = []
                for q in pos: l, q = num(p + q); got.append((d[q:q + l].decode('utf-16le'), struct.unpack_from('<i', d, q + l)[0]))
                ends = sorted(o for _, o in got) + [None]
                for name, o in got: e = ends[ends.index(o) + 1]; out[name] = d[at + data + o:at + data + e if e is not None else at + data + o + 400000]
        except (struct.error, UnicodeDecodeError, IndexError): pass
        at = d.find(b'\xce\xca\xef\xbe', at + 4)
    return out
