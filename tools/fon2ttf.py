#!/usr/bin/env python3
"""fon2ttf.py FILE.fon OUT.ttf [FAMILY] [CODEPAGE]: turn the first raster FNT of a Windows .fon (8x12 'Terminal' for cmd.exe, e.g.
vga850.fon from a Vista install) into a TrueType font whose every set pixel is a square, so the glyphs stay pixel-exact when a
terminal draws them at the font's native size (12 px = 9 pt at 96 dpi for the 8x12 font)."""
import struct, sys

src, out = sys.argv[1], sys.argv[2]
family = sys.argv[3] if len(sys.argv) > 3 else "Vista Raster"
cp = sys.argv[4] if len(sys.argv) > 4 else "cp850"
d = open(src, "rb").read()

def fnt_at_resource(d):
    # a NE .fon: the font resource starts with the FNT version 0x0200/0x0300; keep the candidate whose glyph table is consistent
    for off in range(0, len(d) - 0x80):
        if d[off:off + 2] not in (b"\x00\x02", b"\x00\x03"):
            continue
        size = struct.unpack_from("<I", d, off + 2)[0]
        if not 0x100 < size <= len(d) - off:
            continue
        v = struct.unpack_from("<H", d, off)[0]
        h, pxh = struct.unpack_from("<H", d, off + 0x58)[0], 0
        first, last = struct.unpack_from("<2B", d, off + 0x5f)
        if not (4 <= h <= 40 and first <= last):
            continue
        hdr = 118 if v == 0x200 else 148
        step = 4 if v == 0x200 else 6
        ok = True
        for code in range(first, last + 1):
            w, o = struct.unpack_from("<HH" if v == 0x200 else "<HI", d, off + hdr + step * (code - first))
            if w > 64 or o + ((w + 7) // 8) * h > size:
                ok = False; break
        if ok:
            return d[off:off + size]
    raise SystemExit("no FNT resource found")

b = fnt_at_resource(d)
ver = struct.unpack_from("<H", b, 0)[0]
ascent = struct.unpack_from("<H", b, 0x4a)[0]
pw, ph = struct.unpack_from("<2H", b, 0x56)
first, last = struct.unpack_from("<2B", b, 0x5f)
hdr = 118 if ver == 0x200 else 148
cell = pw
P = 100                                   # font units per pixel
upm = ph * P
glyphs, cmap, order = [[]], {}, [".notdef"]    # a glyph is a list of rectangles x0 y0 x1 y1
for code in range(first, last + 1):
    w, o = struct.unpack_from("<HH" if ver == 0x200 else "<HI", b, hdr + (4 if ver == 0x200 else 6) * (code - first))
    cols = (w + 7) // 8
    rows = []
    for y in range(ph):
        bits = "".join(format(b[o + c * ph + y], "08b") for c in range(cols))[:w]
        rows.append(bits)
    boxes = []
    for y, bits in enumerate(rows):
        x = 0
        while x < len(bits):
            if bits[x] == "1":
                x2 = x
                while x2 < len(bits) and bits[x2] == "1": x2 += 1
                top = (ascent - y) * P; bot = top - P        # baseline sits `ascent` pixels below the top row
                boxes.append((x * P, bot, x2 * P, top))
                x = x2
            else:
                x += 1
    name = "g%02x" % code
    order.append(name); glyphs.append(boxes)
    if code >= 32 and code != 127:
        try:
            cmap[ord(bytes([code]).decode(cp))] = len(order) - 1
        except UnicodeDecodeError:
            pass
cmap[0xa0] = order.index("g20")

# ---- the TrueType file, table by table (big-endian)
def glyf(boxes):
    if not boxes: return b""
    pts = [p for x0, y0, x1, y1 in boxes for p in ((x0, y0), (x0, y1), (x1, y1), (x1, y0))]
    out = struct.pack(">h4h", len(boxes), min(p[0] for p in pts), min(p[1] for p in pts), max(p[0] for p in pts), max(p[1] for p in pts))
    out += b"".join(struct.pack(">H", 4 * i + 3) for i in range(len(boxes))) + struct.pack(">H", 0) + b"\1" * len(pts)
    for k in (0, 1):
        at = 0
        for p in pts: out += struct.pack(">h", p[k] - at); at = p[k]
    return out + b"\0" * (-len(out) % 4)
data = [glyf(g) for g in glyphs]; n = len(data); at = 0; loca = [0]
for g in data: at += len(g); loca.append(at)
asc, desc, adv = ascent * P, (ph - ascent) * P, cell * P
rects = [r for g in glyphs for r in g]; box = (min(r[0] for r in rects), min(r[1] for r in rects), max(r[2] for r in rects), max(r[3] for r in rects))
runs = []                                 # cmap format 4: runs of codes whose glyph numbers are consecutive too
for c in sorted(cmap):
    if runs and c == runs[-1][1] + 1 and cmap[c] - c == runs[-1][2]: runs[-1][1] = c
    else: runs.append([c, c, cmap[c] - c])
runs.append([0xffff, 0xffff, 1]); m = len(runs); e = m.bit_length() - 1
sub = struct.pack(">4H", 2 * m, 2 << e, e, 2 * m - (2 << e)) + b"".join(struct.pack(">H", r[1]) for r in runs) + b"\0\0" + b"".join(struct.pack(">H", r[0]) for r in runs) \
    + b"".join(struct.pack(">H", r[2] & 0xffff) for r in runs) + b"\0\0" * m
sub = struct.pack(">3H", 4, len(sub) + 6, 0) + sub
names = [(1, family), (2, "Regular"), (3, family + " Regular"), (4, family + " Regular"), (5, "Version 1.0"), (6, family.replace(" ", "-"))]
recs, strs = b"", b""
for i, t in names: t = t.encode("utf-16-be"); recs += struct.pack(">6H", 3, 1, 0x409, i, len(t), len(strs)); strs += t
T = {
    b"OS/2": struct.pack(">HhHHH10hh10s4L4sHHH3hHHLLhhHHH", 4, adv, 400, 5, 0, 650, 600, 0, 75, 650, 600, 0, 350, 50, 300, 0, bytes((2, 0, 5, 9, 0, 0, 0, 0, 0, 0)), 1, 0, 0, 0, b"NONE", 0x40,
        min(cmap), max(cmap), asc, -desc, 0, asc, desc, 1, 0, 6 * P, 9 * P, 0, 32, 0),
    b"cmap": struct.pack(">HHHHL", 0, 1, 3, 1, 12) + sub, b"glyf": b"".join(data),
    b"head": struct.pack(">LLLLHHqqhhhhHHhhh", 0x10000, 0x10000, 0, 0x5f0f3cf5, 3, upm, 0, 0, *box, 0, 8, 2, 1, 0),
    b"hhea": struct.pack(">LhhhHhhhhhh4hhH", 0x10000, asc, -desc, 0, adv, 0, 0, box[2], 1, 0, 0, 0, 0, 0, 0, 0, n),
    b"hmtx": struct.pack(">Hh", adv, 0) * n, b"loca": struct.pack(">%dL" % (n + 1), *loca),
    b"maxp": struct.pack(">L14H", 0x10000, n, max(4 * len(g) for g in glyphs), max(len(g) for g in glyphs), 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0),
    b"name": struct.pack(">3H", 0, len(names), 6 + 12 * len(names)) + recs + strs,
    b"post": struct.pack(">LLhhLLLLL", 0x30000, 0, -100, 50, 1, 0, 0, 0, 0),
}
def total(b): b += b"\0" * (-len(b) % 4); return sum(struct.unpack(">%dL" % (len(b) // 4), b)) & 0xffffffff
def build():
    k = len(T); e = k.bit_length() - 1; pos = 12 + 16 * k; head = struct.pack(">L4H", 0x10000, k, 16 << e, e, 16 * k - (16 << e)); body = b""
    for tag in sorted(T): head += tag + struct.pack(">3L", total(T[tag]), pos + len(body), len(T[tag])); body += T[tag] + b"\0" * (-len(T[tag]) % 4)
    return head + body
fix = (0xb1b0afba - total(build())) & 0xffffffff; plain = T[b"head"]
f = bytearray(build()); i = bytes(f).index(plain); f[i + 8:i + 12] = struct.pack(">L", fix)
open(out, "wb").write(f)
print(f"{out}: {ph}-pixel cell {cell}x{ph}, ascent {ascent}, {len(cmap)} characters")
