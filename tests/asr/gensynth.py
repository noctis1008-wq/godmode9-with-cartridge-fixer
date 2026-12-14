#!/usr/bin/env python3
"""Synthetic 3DS cartridge save images (DISA -> DIFI -> IVFC/DPFS -> SAVE FS), built from scratch.

No private data is used: every byte is generated here (deterministic, seeded). The layout follows
3dbrew "Savegames" / the structures GodMode9's save code reads. Images are *decrypted* (what C:/<name>.dec.sav shows).

  img, info = build_image(trees, size=0x100000, ...)

trees   : list of one or two SAVE FS trees for partition A (and B). A tree is {name: bytes | {subdir...}}.
          A partition entry may also be ('raw', bytes) for a payload without SAVE file system.
versions: build_image(..., prev=<trees of the older state>) builds a double buffered image whose previous
          state sits in the other DPFS copy / other DISA table (like a real cartridge after a write).
info    : physical positions needed by the damage helpers.
"""
import hashlib, random, struct

def sha(b): return hashlib.sha256(b).digest()
def align(x, a): return (x + a - 1) // a * a
def u32(x): return struct.pack("<I", x)
def u64(x): return struct.pack("<Q", x)

# --------------------------------------------------------------------------- SAVE file system
def _flatten(tree):
    """-> dirs [(idx, parent, name, [subdir idx], [file idx])], files [(idx, parent, name, bytes)]; root = dir 1"""
    dirs, files = [], []
    def add_dir(name, parent, t):
        di = len(dirs) + 1
        dirs.append([di, parent, name, [], []])
        for n, v in t.items():
            assert len(n.encode()) <= 16, n
            if isinstance(v, dict):
                dirs[di - 1][3].append(add_dir(n, di, v))
            else:
                fi = len(files) + 1
                files.append((fi, di, n, v))
                dirs[di - 1][4].append(fi)
        return di
    add_dir("", 0, tree)
    return dirs, files

def build_save_fs(tree, data_bs=0x200, total=0x7E000, shuffle=None, runs=True, buckets=3, spare=0):
    """returns (L4 bytes of length total, {path: bytes})"""
    dirs, files = _flatten(tree)
    dir_max, file_max = len(dirs), max(len(files), 1)
    hdr_end = 0x20 + 0x68
    dirh_off = hdr_end; filh_off = dirh_off + 4 * buckets; fat_off = filh_off + 4 * buckets
    # layout: header, hash tables, FAT, pad, data region
    nblocks_total = None
    # iterate: fat_n depends on data_off, data_off depends on fat_n
    fat_n = (total - align(fat_off + 8, data_bs)) // (data_bs + 8)
    while True:
        data_off = align(fat_off + (fat_n + 1) * 8, data_bs)
        n = (total - data_off) // data_bs
        if n >= fat_n: break
        fat_n -= 1
    data_n = fat_n
    blocks_needed = {}
    dt_size = (dir_max + 2) * 0x28
    ft_size = (file_max + 2) * 0x30
    nb = lambda sz: (sz + data_bs - 1) // data_bs
    need = [("dirtab", nb(dt_size)), ("filetab", nb(ft_size))] + [(("f", f[0]), nb(len(f[3]))) for f in files if len(f[3])]
    free = list(range(data_n))
    if shuffle is not None:
        random.Random(shuffle).shuffle(free)
    alloc = {}
    pos = 0
    for key, k in need:
        if pos + k > len(free): raise ValueError("synthetic save too large for the image")
        alloc[key] = free[pos:pos + k]; pos += k
    fat = bytearray((fat_n + 1) * 8)
    def write_chain(blks):
        # runs of consecutive block numbers -> multi-block nodes (node = block + 1)
        runs_ = []
        for b in blks:
            if runs and runs_ and runs_[-1][-1] + 1 == b: runs_[-1].append(b)
            else: runs_.append([b])
        for i, run in enumerate(runs_):
            n = run[0] + 1
            nxt = runs_[i + 1][0] + 1 if i + 1 < len(runs_) else 0
            prev = runs_[i - 1][-1] + 1 if i else 0
            if len(run) == 1:
                struct.pack_into("<II", fat, n * 8, (prev | (0x80000000 if i else 0)), nxt)
            else:
                struct.pack_into("<II", fat, n * 8, (prev | (0x80000000 if i else 0)), nxt | 0x80000000)
                struct.pack_into("<II", fat, (n + 1) * 8, 0x80000000 | n, run[-1] + 1)
    data = bytearray(data_n * data_bs)
    def put(blks, payload):
        for i, b in enumerate(blks):
            chunk = payload[i * data_bs:(i + 1) * data_bs]
            data[b * data_bs:b * data_bs + len(chunk)] = chunk
    # tables
    dtab = bytearray(dt_size); ftab = bytearray(ft_size)
    for di, parent, name, subs, fl in dirs:
        e = bytearray(0x28)
        struct.pack_into("<I16s", e, 0, parent, name.encode())
        nxt = 0
        if parent:
            sib = dirs[parent - 1][3]; k = sib.index(di)
            nxt = sib[k + 1] if k + 1 < len(sib) else 0
        struct.pack_into("<III", e, 0x14, nxt, subs[0] if subs else 0, fl[0] if fl else 0)
        dtab[di * 0x28:(di + 1) * 0x28] = e
    paths = {}
    fidx = {}
    def dpath(di):
        p = []
        while di > 1:
            p.append(dirs[di - 1][2]); di = dirs[di - 1][1]
        return "/".join(reversed(p))
    for fi, parent, name, content in files:
        e = bytearray(0x30)
        sib = dirs[parent - 1][4]; k = sib.index(fi)
        nxt = sib[k + 1] if k + 1 < len(sib) else 0
        first = (alloc[("f", fi)][0] if len(content) else 0x80000000)
        struct.pack_into("<I16sIIIQ", e, 0, parent, name.encode(), nxt, 0, first, len(content))
        ftab[fi * 0x30:(fi + 1) * 0x30] = e
        d = dpath(parent)
        paths[(d + "/" if d else "") + name] = content
        fidx[(d + "/" if d else "") + name] = fi
        if len(content):
            write_chain(alloc[("f", fi)]); put(alloc[("f", fi)], content)
    write_chain(alloc["dirtab"]); put(alloc["dirtab"], bytes(dtab))
    write_chain(alloc["filetab"]); put(alloc["filetab"], bytes(ftab))
    img = bytearray(total)
    struct.pack_into("<4sIQQI", img, 0, b"SAVE", 0x40000, 0x20, total // data_bs, data_bs)
    struct.pack_into("<II QII QII QII QII IIII IIII", img, 0x20, 0, data_bs,
                     dirh_off, buckets, 0, filh_off, buckets, 0, fat_off, fat_n, 0, data_off, data_n, 0,
                     alloc["dirtab"][0], len(dirs), dir_max, 0, alloc["filetab"][0], len(files), file_max, 0)
    img[fat_off:fat_off + len(fat)] = fat
    img[data_off:data_off + len(data)] = data
    empty_dirs = [dirs[i][2] for i in range(len(dirs))]
    return bytes(img), paths, dict(data_off=data_off, data_bs=data_bs, alloc=alloc, fat_off=fat_off, fat_n=fat_n, fidx=fidx)

# --------------------------------------------------------------------------- IVFC / DPFS / DISA
def ivfc_levels(l4, bs=(9, 9, 12, 12)):
    """returns (D = IVFC data region bytes, level table [(o, s, g)] x4, master hash)"""
    g1, g2, g3, g4 = bs
    s4 = align(len(l4), 1 << g4)
    l4p = l4 + bytes(s4 - len(l4))
    def hashes(data, g):
        b = 1 << g; n = (len(data) + b - 1) // b
        d = data + bytes(n * b - len(data))
        return b"".join(sha(d[i * b:(i + 1) * b]) for i in range(n))
    l3 = hashes(l4p, g4)
    l2 = hashes(l3, g3)
    l1 = hashes(l2, g2)
    master = hashes(l1, g1)
    o1 = 0; o2 = o1 + len(l1); o3 = o2 + len(l2); o4 = align(o3 + len(l3), 1 << g4)
    D = bytearray(o4 + s4)
    D[o1:o1 + len(l1)] = l1; D[o2:o2 + len(l2)] = l2; D[o3:o3 + len(l3)] = l3; D[o4:o4 + s4] = l4p
    return bytes(D), [(o1, len(l1), g1), (o2, len(l2), g2), (o3, len(l3), g3), (o4, s4, g4)], master

def _bits(nbits, ones, nbytes):
    b = bytearray(nbytes)
    for i in ones:
        w = (i // 32) * 4
        v = struct.unpack_from("<I", b, w)[0] | (1 << (31 - i % 32))
        struct.pack_into("<I", b, w, v)
    return bytes(b)

class Part:
    """one DISA partition (double buffered). new/old = L4 images of the latest / previous state."""
    def __init__(self, new_l4, old_l4=None, g3=12, ivfc_g=(9, 9, 12, 12), l2_g=7, l1sel=1, min_l2=128):
        self.D_new, self.lv_new, self.master_new = ivfc_levels(new_l4, ivfc_g)
        if old_l4 is not None and len(old_l4) == len(new_l4):
            self.D_old, self.lv_old, self.master_old = ivfc_levels(old_l4, ivfc_g)
        else:
            self.D_old, self.lv_old, self.master_old = self.D_new, self.lv_new, self.master_new
        assert self.lv_old == self.lv_new
        self.lv = self.lv_new
        self.bs3 = 1 << g3; self.g3 = g3; self.g2 = l2_g; self.l1sel = l1sel
        self.s3 = align(len(self.D_new), self.bs3)
        self.D_new += bytes(self.s3 - len(self.D_new)); self.D_old += bytes(self.s3 - len(self.D_old))
        nb3 = self.s3 // self.bs3
        diff = [j for j in range(nb3) if self.D_new[j * self.bs3:(j + 1) * self.bs3] != self.D_old[j * self.bs3:(j + 1) * self.bs3]]
        self.s2 = max(align((nb3 + 31) // 32 * 4, 1 << l2_g), min_l2)
        self.l2_new = _bits(nb3, diff, self.s2)             # latest state selects the new data where it differs
        self.l2_old = bytes(self.s2)                        # previous state: copy 0 everywhere
        nb2 = self.s2 >> l2_g
        self.s1 = (nb2 + 31) // 32 * 4
        self.l1_new = _bits(nb2, [0], self.s1) if nb2 else bytes(self.s1)   # L2 block 0.. -> copy 1 (all L2 blocks)
        self.l1_new = _bits(nb2, list(range(nb2)), self.s1)
        self.l1_old = bytes(self.s1)
        self.o1, self.o2, self.o3 = 0, align(2 * self.s1, 8), align(align(2 * self.s1, 8) + 2 * self.s2, 0x1000)
        self.size = self.o3 + 2 * self.s3
        self.diff = diff
    def dpfs_levels(self):
        return [(self.o1, self.s1, 0), (self.o2, self.s2, self.g2), (self.o3, self.s3, self.g3)]
    def blob(self):
        b = bytearray(self.size)
        ls = self.l1sel
        b[self.o1 + ls * self.s1:self.o1 + (ls + 1) * self.s1] = self.l1_new
        b[self.o1 + (1 - ls) * self.s1:self.o1 + (2 - ls) * self.s1] = self.l1_old
        b[self.o2:self.o2 + self.s2] = self.l2_old               # copy 0: old bitmap
        b[self.o2 + self.s2:self.o2 + 2 * self.s2] = self.l2_new  # copy 1: new bitmap
        b[self.o3:self.o3 + self.s3] = self.D_old
        b[self.o3 + self.s3:self.o3 + 2 * self.s3] = self.D_new
        # blocks that did not change are identical in both copies; changed blocks: old in copy 0, new in copy 1
        # (bitmap bit 1 selects copy 1 for changed blocks, unchanged blocks keep bit 0 -> copy 0 == copy 1)
        return bytes(b)
    def difi(self, new_state=True):
        """DIFI descriptor (0x12C bytes for the standard 4-level layout)"""
        lv = self.lv
        ivfc = bytearray(0x78); ivfc[0:8] = b"IVFC" + u32(0x20000); struct.pack_into("<Q", ivfc, 8, 32 * ((lv[0][1] + (1 << lv[0][2]) - 1) >> lv[0][2]))
        for i, (o, s, g) in enumerate(lv): struct.pack_into("<QQII", ivfc, 0x10 + 0x18 * i, o, s, g, 0)
        struct.pack_into("<Q", ivfc, 0x70, 0x78)
        dpfs = bytearray(0x50); dpfs[0:8] = b"DPFS" + u32(0x10000)
        for i, (o, s, g) in enumerate(self.dpfs_levels()): struct.pack_into("<QQII", dpfs, 8 + 0x18 * i, o, s, g, 0)
        master = self.master_new if new_state else self.master_old
        ls = self.l1sel if new_state else 1 - self.l1sel
        d = bytearray(0x44)
        d[0:8] = b"DIFI" + u32(0x10000)
        struct.pack_into("<QQQQQQBB", d, 8, 0x44, len(ivfc), 0x44 + len(ivfc), len(dpfs), 0x44 + len(ivfc) + len(dpfs), len(master), 0, ls)
        return bytes(d) + bytes(ivfc) + bytes(dpfs) + master

def build_image(parts, size=0x100000, a_off=0x1000, active=1, pcount=None, tail_fill=0x00, sec_off=0x200, pri_off=0x330):
    """parts: list of Part (1 or 2). returns (image bytes, info dict)"""
    pcount = pcount or len(parts)
    descs_new = [p.difi(True) for p in parts]
    descs_old = [p.difi(False) for p in parts]
    doffs = []; o = 0
    for d in descs_new:
        doffs.append(o); o += align(len(d), 4)
    tsz = o
    tab_new = b"".join(d + bytes(align(len(d), 4) - len(d)) for d in descs_new)
    tab_old = b"".join(d + bytes(align(len(d), 4) - len(d)) for d in descs_old)
    pri_off = max(pri_off, align(sec_off + tsz, 0x10)) if pri_off == 0x330 and tsz > 0x12C else pri_off
    img = bytearray([tail_fill]) * size
    offs = []; cur = a_off
    for p in parts:
        offs.append((cur, p.size)); cur = align(cur + p.size, 0x1000)
    if cur > size: raise ValueError("image too small: need 0x%X" % cur)
    hdr = bytearray(0x100)
    struct.pack_into("<4sIII QQQ", hdr, 0, b"DISA", 0x40000, pcount, 0, sec_off, pri_off, tsz)
    struct.pack_into("<QQ", hdr, 0x28, doffs[0], len(descs_new[0]))
    if len(parts) > 1: struct.pack_into("<QQ", hdr, 0x38, doffs[1], len(descs_new[1]))
    struct.pack_into("<QQ", hdr, 0x48, *offs[0])
    if len(parts) > 1: struct.pack_into("<QQ", hdr, 0x58, *offs[1])
    hdr[0x68] = active
    active_tab = tab_new
    # active = 1 -> secondary table (sec_off) is the latest; the primary one holds the previous state
    t_sec, t_pri = (tab_new, tab_old) if active == 1 else (tab_old, tab_new)
    hdr[0x6C:0x8C] = sha(tab_new)
    img[0x100:0x200] = hdr
    img[sec_off:sec_off + tsz] = t_sec
    img[pri_off:pri_off + tsz] = t_pri
    for p, (o, sz) in zip(parts, offs):
        img[o:o + sz] = p.blob()
    info = dict(sec_off=sec_off, pri_off=pri_off, tsz=tsz, parts=[], size=size, active=active)
    for p, (o, sz) in zip(parts, offs):
        info["parts"].append(dict(off=o, size=sz, o1=p.o1, o2=p.o2, o3=p.o3, s1=p.s1, s2=p.s2, s3=p.s3, bs3=p.bs3, g2=p.g2,
                                  l1sel=p.l1sel, lv=p.lv, diff=p.diff))
    return bytes(img), info

# --------------------------------------------------------------------------- helpers for tests
def rnd(n, seed):
    r = random.Random(seed)
    return bytes(r.getrandbits(8) for _ in range(n))

def std_tree(seed=1, big=0x20000):
    """multiple files, nested dirs, odd sizes, an empty file, an empty dir and a file using many blocks"""
    return {
        "main": rnd(0x4321, seed),
        "empty.bin": b"",
        "odd1": rnd(1, seed + 1),
        "odd511": rnd(511, seed + 2),
        "odd513": rnd(513, seed + 3),
        "big.bin": rnd(big, seed + 4),
        "dir1": {"a.txt": rnd(1000, seed + 5), "sub": {"deep.bin": rnd(0x1800, seed + 6), "zero": b""}, "emptydir": {}},
        "dir2": {"b.bin": rnd(0x700, seed + 7)},
    }

def flat(tree, prefix=""):
    out = {}
    for n, v in tree.items():
        if isinstance(v, dict):
            out.update(flat(v, prefix + n + "/"))
        else:
            out[prefix + n] = v
    return out

def dirs_of(tree, prefix=""):
    out = []
    for n, v in tree.items():
        if isinstance(v, dict):
            out.append(prefix + n); out += dirs_of(v, prefix + n + "/")
    return out

def l3_phys(info, part, j, copy):
    P = info["parts"][part]
    return P["off"] + P["o3"] + copy * P["s3"] + j * P["bs3"]

def l4_dpfs_blocks(info, part, off, length):
    """DPFS L3 block indexes that hold L4 bytes [off, off+length)"""
    P = info["parts"][part]
    o4 = P["lv"][3][0]
    return list(range((o4 + off) // P["bs3"], (o4 + off + length - 1) // P["bs3"] + 1))
