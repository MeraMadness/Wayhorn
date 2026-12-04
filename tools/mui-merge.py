#!/usr/bin/env python3
"""mui-merge.py EXE MUI OUT: copy the resources of a Vista .mui file (strings, menus, dialogs, accelerators, ...) into the
language-neutral EXE, so Wine, which does not load .mui files, finds its text. EXE is not changed; OUT is the merged copy.
Resources the EXE already has are kept. The merged resources go in a new last section; the old .rsrc stays unused."""
import struct
import sys


def u16(b, o): return struct.unpack_from("<H", b, o)[0]
def u32(b, o): return struct.unpack_from("<I", b, o)[0]
def align(v, a): return (v + a - 1) // a * a


class PE:
    def __init__(self, data):
        self.d = bytearray(data)
        self.pe = u32(self.d, 0x3c)
        assert self.d[self.pe:self.pe + 4] == b"PE\0\0", "not a PE file"
        self.nsec = u16(self.d, self.pe + 6)
        self.opt_size = u16(self.d, self.pe + 20)
        self.opt = self.pe + 24
        self.magic = u16(self.d, self.opt)
        self.dd = self.opt + (96 if self.magic == 0x10b else 112)     # the data directories
        self.sec0 = self.opt + self.opt_size
        self.sections = []
        for i in range(self.nsec):
            o = self.sec0 + 40 * i
            self.sections.append(dict(o=o, name=bytes(self.d[o:o + 8]).rstrip(b"\0"), vsize=u32(self.d, o + 8), va=u32(self.d, o + 12),
                                      rsize=u32(self.d, o + 16), raw=u32(self.d, o + 20)))

    def rva_to_off(self, rva):
        for s in self.sections:
            if s["va"] <= rva < s["va"] + max(s["vsize"], s["rsize"]):
                return rva - s["va"] + s["raw"]
        raise ValueError("rva outside sections")


def parse_tree(pe):
    """{type: {name: {lang: (bytes, codepage)}}} with int ids or str names"""
    rva, size = u32(pe.d, pe.dd + 16), u32(pe.d, pe.dd + 20)
    if not rva:
        return {}
    base = pe.rva_to_off(rva)
    d = pe.d

    def name_at(off):
        n = u16(d, base + off)
        return bytes(d[base + off + 2:base + off + 2 + 2 * n]).decode("utf-16le")

    def walk(off, depth):
        out = {}
        nn, ni = u16(d, base + off + 12), u16(d, base + off + 14)
        for i in range(nn + ni):
            e = base + off + 16 + 8 * i
            nm, ofs = u32(d, e), u32(d, e + 4)
            key = name_at(nm & 0x7fffffff) if nm & 0x80000000 else nm
            if ofs & 0x80000000:
                out[key] = walk(ofs & 0x7fffffff, depth + 1)
            else:
                de = base + ofs
                drva, dsize, cp = u32(d, de), u32(d, de + 4), u32(d, de + 8)
                o = pe.rva_to_off(drva)
                out[key] = (bytes(d[o:o + dsize]), cp)
        return out
    return walk(0, 0)


def serialize(tree, base_rva):
    """build a resource section image; data RVAs are relative to base_rva"""
    dirs, strings, leaves = [], {}, []

    def collect(node):
        dirs.append(node)
        for k, v in node.items():
            if isinstance(v, dict): collect(v)
            else: leaves.append(v)
            if isinstance(k, str) and k not in strings: strings[k] = None
    collect(tree)

    def order(node):
        named = sorted([k for k in node if isinstance(k, str)], key=lambda s: s.upper())
        ids = sorted(k for k in node if isinstance(k, int))
        return named + ids

    off = 0
    dir_off = {}
    for n in dirs:
        dir_off[id(n)] = off
        off += 16 + 8 * len(n)
    for s in strings:
        strings[s] = off
        off += 2 + 2 * len(s)
    off = align(off, 4)
    leaf_off = {}
    for lf in leaves:
        leaf_off[id(lf)] = off
        off += 16
    data_off = {}
    for lf in leaves:
        data_off[id(lf)] = off
        off += align(len(lf[0]), 4)
    out = bytearray(off)
    for n in dirs:
        o = dir_off[id(n)]
        nnamed = sum(1 for k in n if isinstance(k, str))
        struct.pack_into("<IIHHHH", out, o, 0, 0, 0, 0, nnamed, len(n) - nnamed)
        for i, k in enumerate(order(n)):
            e = o + 16 + 8 * i
            v = n[k]
            nm = (0x80000000 | strings[k]) if isinstance(k, str) else k
            tgt = (0x80000000 | dir_off[id(v)]) if isinstance(v, dict) else leaf_off[id(v)]
            struct.pack_into("<II", out, e, nm, tgt)
    for s, so in strings.items():
        struct.pack_into("<H", out, so, len(s))
        out[so + 2:so + 2 + 2 * len(s)] = s.encode("utf-16le")
    for lf in leaves:
        struct.pack_into("<IIII", out, leaf_off[id(lf)], base_rva + data_off[id(lf)], len(lf[0]), lf[1], 0)
        out[data_off[id(lf)]:data_off[id(lf)] + len(lf[0])] = lf[0]
    return bytes(out)


def merge(exe_path, mui_path, out_path):
    exe = PE(open(exe_path, "rb").read())
    mui = PE(open(mui_path, "rb").read())
    tree, extra = parse_tree(exe), parse_tree(mui)
    added = 0
    for t, names in extra.items():
        if t == "MUI" or t == 16:      # the MUI marker and the version stay as the exe has them
            continue
        for n, langs in names.items():
            for l, res in langs.items():
                dst = tree.setdefault(t, {}).setdefault(n, {})
                if l not in dst:
                    dst[l] = res
                    added += 1
    falign = u32(exe.d, exe.opt + 36)
    salign = u32(exe.d, exe.opt + 32)
    last = max(exe.sections, key=lambda x: x["va"])
    new_va = align(last["va"] + max(last["vsize"], last["rsize"]), salign)
    img = serialize(tree, new_va)
    new_raw = align(len(img), falign)
    end_raw = max(x["raw"] + x["rsize"] for x in exe.sections)       # anything after the last section (a signature) is dropped
    hdr_end = exe.sec0 + 40 * exe.nsec
    first_raw = min(x["raw"] for x in exe.sections if x["raw"])
    if hdr_end + 40 > first_raw:
        raise SystemExit("no room for another section header")
    out = bytearray(exe.d[:end_raw])
    out += b"\0" * (align(end_raw, falign) - end_raw)
    raw = len(out)
    out += img + b"\0" * (new_raw - len(img))
    sh = hdr_end                                                      # the new section header: .mrsrc, initialised data, readable
    out[sh:sh + 40] = struct.pack("<8sIIIIIIHHI", b".mrsrc", len(img), new_va, new_raw, raw, 0, 0, 0, 0, 0x40000040)
    struct.pack_into("<H", out, exe.pe + 6, exe.nsec + 1)
    struct.pack_into("<I", out, exe.dd + 16, new_va)                  # the resource directory now lives here
    struct.pack_into("<I", out, exe.dd + 20, len(img))
    struct.pack_into("<II", out, exe.dd + 4 * 8, 0, 0)                # no certificate table: the file changed
    struct.pack_into("<I", out, exe.opt + 56, align(new_va + len(img), salign))   # SizeOfImage
    struct.pack_into("<I", out, exe.opt + 64, 0)                      # the checksum
    open(out_path, "wb").write(out)
    return added


if __name__ == "__main__":
    if len(sys.argv) != 4:
        raise SystemExit(__doc__)
    print(f"{sys.argv[3]}: {merge(*sys.argv[1:])} resources merged")
