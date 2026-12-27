#!/usr/bin/env python3
# Dump every property of a Vista visual style (aero.msstyles) as a table: class, part, state, property, type, value.
# The numbers come from YOUR OWN install media (tools/setup-assets.sh puts the theme under local-assets/win/Themes/Aero).
#   tools/msstyles-dump.py [aero.msstyles] [aero.msstyles.mui] [out.tsv]
#   default out: local-assets/wayhorn/design/aero-properties.tsv          needs: icoutils (wrestool)
# Names of properties, parts and states come from tools/msstyles-schema.tsv; anything unknown is printed as its number.
import glob, os, re, struct, subprocess, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ms = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, 'local-assets/win/Themes/Aero/aero.msstyles')
mui = sys.argv[2] if len(sys.argv) > 2 else os.path.join(os.path.dirname(ms), 'en-US', os.path.basename(ms) + '.mui')
out = sys.argv[3] if len(sys.argv) > 3 else os.path.join(ROOT, 'local-assets/wayhorn/design/aero-properties.tsv')

def res(f, t, name=None):
    a = ['wrestool', '-x', '--raw', '--type=' + t] + (['--name=' + name] if name else [])
    return subprocess.run(a + [f], capture_output=True, check=True).stdout

TYPES = {200: 'ENUM', 201: 'STRING', 202: 'INT', 203: 'BOOL', 204: 'COLOR', 205: 'MARGINS', 206: 'FILENAME', 207: 'SIZE',
         208: 'POSITION', 209: 'RECT', 210: 'FONT', 211: 'INTLIST', 213: 'DISKSTREAM'}
props, parts, states, enums = {}, {}, {}, {}
for l in open(os.path.join(ROOT, 'tools/msstyles-schema.tsv')):
    if l.startswith('#') or not l.strip(): continue
    k, owner, n, name = l.rstrip('\n').split('\t')
    if k == 'prop': props[int(n)] = name
    elif k == 'part': parts.setdefault(owner, {})[int(n)] = name
    elif k == 'state': states.setdefault(owner, {})[int(n)] = name
    elif k == 'enum': enums.setdefault(owner, {})[int(n)] = name

classes = [c for c in res(ms, 'CMAP').decode('utf-16le').split('\0') if c]
if not os.path.exists(mui):                                       # a disc or theme in another language: fr-FR, it-IT...
    other = sorted(glob.glob(os.path.join(os.path.dirname(ms), '*-*', os.path.basename(ms) + '.mui'))); mui = other[0] if other else mui
strings = {}                                                     # string table of the .mui: fonts and some rects/margins
if os.path.exists(mui):
    for m in re.finditer(r"--name=(\d+)", subprocess.run(['wrestool', '-l', '--type=6', mui], capture_output=True, text=True).stdout):
        blk = int(m.group(1)); d = res(mui, '6', str(blk)); p = 0
        for i in range(16):
            if p + 2 > len(d): break
            n, = struct.unpack_from('<H', d, p); p += 2
            if n: strings[(blk - 1) * 16 + i] = d[p:p + 2 * n].decode('utf-16le')
            p += 2 * n

def part_name(cls, pid):
    b = cls.split('::')[-1].upper()
    for key in (b, b + 'STYLE', b[:-5] if b.endswith('STYLE') else b):
        if pid in parts.get(key, {}): return parts[key][pid]
    return str(pid)

def state_name(pn, sid):
    return states.get(pn, {}).get(sid, str(sid))

# Longhorn styles have one VARIANT per font size, named by VMAP (NormalDefault; NormalBlue in Plex): the normal one
normal = re.search(r'\bNormal[A-Za-z]\w*', res(ms, 'VMAP').decode('utf-16le', 'ignore').replace('\0', ' '))
v = (res(ms, 'VARIANT', normal.group(0).upper()) if normal else b'') or res(ms, 'VARIANT'); p = 0; rows = []
def fits(b, pad):                                                # does every record start with a known type, up to the end?
    q = n = 0
    while q + 32 <= len(b):
        t, short, size = struct.unpack_from('<i', b, q + 4)[0], *struct.unpack_from('<i4xi', b, q + 20)
        if not 200 <= t <= 220 or size < 0: return False
        q += 32 + (0 if short else (size + pad - 1) & -pad); n += 1
    return n > 0
pad = 8
if not fits(v, 8) and fits(v, 1):                                # the oldest Longhorn builds (3718) pack them, and all their VARIANTs have one name: the first is Normal
    pad = 1
    m = re.search(r"--type='VARIANT'.*?size=(\d+)", subprocess.run(['wrestool', '-l', ms], capture_output=True, text=True).stdout)
    if m: v = v[:int(m[1])]
while p + 32 <= len(v):
    nid, tid, cid, part, st, short, _res, size = struct.unpack_from('<8i', v, p); p += 32
    if short: size = 0                                           # value held in the header (an id or a small number)
    data = v[p:p + size]; p += (size + pad - 1) & -pad
    name = props.get(nid, str(nid)); val = short
    if size == 4 and tid in (200, 202, 203, 206, 207, 210, 213): val = struct.unpack('<i', data)[0]
    if tid == 204 and size >= 3: val = '#%02X%02X%02X' % tuple(data[:3])
    elif tid in (205, 209) and size >= 16: val = ' '.join(map(str, struct.unpack('<4i', data[:16])))
    elif tid in (207, 208) and size >= 8: val = ' '.join(map(str, struct.unpack('<2i', data[:8])))
    elif tid == 201 and size: val = data.decode('utf-16le').rstrip('\0')
    elif tid == 211 and size >= 4:
        n = min(struct.unpack_from('<i', data)[0], (len(data) - 4) // 4); val = ' '.join(map(str, struct.unpack_from('<%di' % n, data, 4)))
    elif tid == 210 or (short and tid in (201, 205, 209)): val = strings.get(val, val)
    elif tid == 200: val = enums.get(name, {}).get(val, val)
    elif tid == 206: val = 'IMAGE_%s' % val
    elif tid == 203: val = 'true' if val else 'false'
    cls = classes[cid] if 0 <= cid < len(classes) else str(cid)
    pn = part_name(cls, part) if part else ''
    rows.append((cls, pn, state_name(pn, st) if st else '', name, TYPES.get(tid, str(tid)), str(val)))

os.makedirs(os.path.dirname(out) or '.', exist_ok=True)
with open(out, 'w') as f:
    f.write('# class\tpart\tstate\tproperty\ttype\tvalue        (from %s; IMAGE_n = bitmap resource n of the same file)\n' % os.path.basename(ms))
    for r in rows: f.write('\t'.join(r) + '\n')
print('wrote %s (%d properties, %d classes)' % (out, len(rows), len(classes)))
