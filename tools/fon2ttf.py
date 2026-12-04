#!/usr/bin/env python3
"""fon2ttf.py FILE.fon OUT.ttf [FAMILY] [CODEPAGE]: turn the first raster FNT of a Windows .fon (8x12 'Terminal' for cmd.exe, e.g.
vga850.fon from a Vista install) into a TrueType font whose every set pixel is a square, so the glyphs stay pixel-exact when a
terminal draws them at the font's native size (12 px = 9 pt at 96 dpi for the 8x12 font). Needs fontTools."""
import struct, sys
from fontTools.fontBuilder import FontBuilder
from fontTools.pens.ttGlyphPen import TTGlyphPen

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
glyphs, cmap, metrics = {}, {}, {}
notdef = TTGlyphPen(None); glyphs[".notdef"] = notdef.glyph(); metrics[".notdef"] = (cell * P, 0)
order = [".notdef"]
for code in range(first, last + 1):
    w, o = struct.unpack_from("<HH" if ver == 0x200 else "<HI", b, hdr + (4 if ver == 0x200 else 6) * (code - first))
    cols = (w + 7) // 8
    rows = []
    for y in range(ph):
        bits = "".join(format(b[o + c * ph + y], "08b") for c in range(cols))[:w]
        rows.append(bits)
    pen = TTGlyphPen(None)
    for y, bits in enumerate(rows):
        x = 0
        while x < len(bits):
            if bits[x] == "1":
                x2 = x
                while x2 < len(bits) and bits[x2] == "1": x2 += 1
                top = (ascent - y) * P; bot = top - P        # baseline sits `ascent` pixels below the top row
                pen.moveTo((x * P, bot)); pen.lineTo((x * P, top)); pen.lineTo((x2 * P, top)); pen.lineTo((x2 * P, bot)); pen.closePath()
                x = x2
            else:
                x += 1
    name = "g%02x" % code
    glyphs[name] = pen.glyph(); metrics[name] = (cell * P, 0); order.append(name)
    if code >= 32 and code != 127:
        try:
            cmap[ord(bytes([code]).decode(cp))] = name
        except UnicodeDecodeError:
            pass
cmap[0xa0] = "g20"
fb = FontBuilder(upm, isTTF=True)
fb.setupGlyphOrder(order)
fb.setupCharacterMap(cmap)
fb.setupGlyf(glyphs)
fb.setupHorizontalMetrics({n: (cell * P, 0) for n in order})
fb.setupHorizontalHeader(ascent=ascent * P, descent=-(ph - ascent) * P)
fb.setupNameTable({"familyName": family, "styleName": "Regular"})
fb.setupOS2(sTypoAscender=ascent * P, sTypoDescender=-(ph - ascent) * P, usWinAscent=ascent * P, usWinDescent=(ph - ascent) * P, sxHeight=6 * P, sCapHeight=9 * P)
fb.setupPost(isFixedPitch=1)
fb.save(out)
print(f"{out}: {ph}-pixel cell {cell}x{ph}, ascent {ascent}, {len(cmap)} characters")
