"""Synthetic ORAS-sized main + fake raw cart read for the asr6 tests (no private data)."""
import os, random, struct, subprocess, sys, tempfile

TID = "000400000011C500"   # Alpha Sapphire: main 0x76000
E = 0x76000
PAGE = 0x800
def crc16(b):
    c = 0xFFFF
    for x in b:
        c ^= x << 8
        for _ in range(8): c = ((c << 1) ^ 0x1021) & 0xFFFF if c & 0x8000 else (c << 1) & 0xFFFF
    return c

POS = [0,1,2,3,0,1,3,2,0,2,1,3,0,3,1,2,0,2,3,1,0,3,2,1,1,0,2,3,1,0,3,2,2,0,1,3,3,0,1,2,2,0,3,1,3,0,2,1,
       1,2,0,3,1,3,0,2,2,1,0,3,3,1,0,2,2,3,0,1,3,2,0,1,1,2,3,0,1,3,2,0,2,1,3,0,3,1,2,0,2,3,1,0,3,2,1,0]
def pk6(rng, species):
    d = bytearray(232); ec = rng.getrandbits(32) | 1
    d[0:4] = struct.pack("<I", ec)
    blk = bytearray(224); blk[0:2] = struct.pack("<H", species)
    for i in range(2, 224): blk[i] = rng.getrandbits(8)
    d[6:8] = struct.pack("<H", sum(struct.unpack("<112H", bytes(blk))) & 0xFFFF)
    sv = ((ec >> 13) & 31) % 24; order = POS[sv*4:sv*4+4]; sh = bytearray(224)
    for i in range(4): sh[order[i]*56:order[i]*56+56] = blk[i*56:i*56+56]
    x = ec
    for i in range(112):
        x = (x * 0x41C64E6D + 0x6073) & 0xFFFFFFFF
        v = (sh[2*i] | sh[2*i+1] << 8) ^ (x >> 16); sh[2*i] = v & 255; sh[2*i+1] = v >> 8
    d[8:232] = sh
    return bytes(d)

# block lengths: the PC box (0x34AD0) must start at 0x33000 like ORAS; the footer ends at 0x76000
LENS = [0x400, 0x1000, 0x5000, 0x8000, 0x10000, 0x14C00, 0x34AD0, 0xE058]
def offsets(lens):
    o, out = 0, []
    for l in lens: out.append(o); o += (l + 0x1FF) & ~0x1FF
    return out, o
OFFS, END = offsets(LENS)
assert OFFS[6] == 0x33000 and END <= E - 0x200

def make_main(rng, n_pkm=40, seed_blocks=None):
    m = bytearray(rng.randbytes(E)) if hasattr(rng, "randbytes") else bytearray(rng.getrandbits(8) for _ in range(E))
    pc = OFFS[6]
    for k in range(n_pkm):   # spread over all 31 boxes
        slot = (k * 23) % 930
        m[pc + slot*232: pc + slot*232 + 232] = pk6(rng, 1 + (k * 37) % 721)
    write_table(m)
    return m

def write_table(m):
    base = E - 0x200
    m[base:E] = b"\0" * 0x200
    m[base+0x10:base+0x14] = b"BEEF"
    for i, (o, l) in enumerate(zip(OFFS, LENS)):
        m[base+0x14+8*i: base+0x14+8*i+8] = struct.pack("<IHH", l, i, crc16(m[o:o+l]))

def survey_raw(bad_pages, n_pages, rng):
    raw = bytearray()
    pattern = bytes([0, 0x11, 0, 0x11]) + b"\0" * (PAGE - 4)
    for p in range(n_pages):
        raw += pattern if p in bad_pages else rng.randbytes(PAGE)
    return bytes(raw)

