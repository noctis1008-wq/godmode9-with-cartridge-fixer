#!/usr/bin/env python3
"""asr7 stage 2: the REAL gamecart/save_ctr.c (built as savectr_host against ctrstub/) sets up the CARD2 save key from a
cart dump (.3ds header + ExHeader + ExeFS header, -priv.bin) exactly like for the live cart, and decrypts a raw .sav.
Synthetic data and a synthetic AES key model only (normal key = key Y XOR (slot*7+i)); no console keys, no real dumps.
usage: python3 test_savectr.py [path/to/savectr_host]"""
import os, sys, subprocess, tempfile, hashlib, random, shutil
from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes
from cryptography.hazmat.primitives import cmac

HOST = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(os.path.abspath(__file__)), "savectr_host")
FAILS = []; NPASS = 0
def check(name, cond, info=""):
    global NPASS
    if cond: NPASS += 1
    else: FAILS.append(name); print("[FAIL]", name, info)

SAVE60_KEYY = bytes.fromhex("C369BAA21E188A88A9AA94E5506A9F16")   # public constant in gamecart/save_ctr.c
def normal_key(slot, keyy): return bytes(keyy[i] ^ ((slot * 7 + i) & 0xFF) for i in range(16))
def aes_ctr(key, data):  # counter 0, as the model of ctr_decrypt_byte with offset 0
    e = Cipher(algorithms.AES(key), modes.CTR(bytes(16))).encryptor(); return e.update(data) + e.finalize()

def make_rom(rng, flags1=1, extra=0, trim=False, sig=None, part=0x20, exefs=0x10):
    rom = bytearray(b"\xFF" * 0x8000 if trim else rng.randbytes(0x20000))
    rom[0:0x100] = rng.randbytes(0x100); rom[0x100:0x104] = b"NCSD"
    rom[0x108:0x110] = (0x000400000011C500).to_bytes(8, "little")
    rom[0x120:0x124] = part.to_bytes(4, "little")
    for i in range(8): rom[0x188 + i] = 0
    rom[0x188 + 1] = flags1; rom[0x188 + 3] = 2; rom[0x1FF] = extra
    po = part * 0x200
    ncch = bytearray(0x200); ncch[0x100:0x104] = b"NCCH"; ncch[0x118:0x120] = (0x000400000011C500).to_bytes(8, "little")
    ncch[0x188 + 7] = 0x04; ncch[0x1A0:0x1A4] = exefs.to_bytes(4, "little")
    rom[po:po + 0x200] = ncch
    ex = bytearray(rng.randbytes(0x800)); ex[0x400:0x408] = sig if sig is not None else rng.randbytes(8)
    rom[po + 0x200:po + 0xA00] = ex
    eo = po + exefs * 0x200
    rom[eo:eo + 0x200] = rng.randbytes(0x200)
    return bytes(rom[:eo + 0x200] if trim else rom)

def make_priv(rng, card2=True):
    cid = 0x9802F8C2 if card2 else 0x9000FEC2       # bit 0x8000000 = CARD2
    return rng.randbytes(0x40) + cid.to_bytes(4, "little") + (0).to_bytes(4, "little") + b"\xFF" * 8

def expected_keyy(rom, priv):
    po = int.from_bytes(rom[0x120:0x124], "little") * 0x200
    keysel = rom[0x189] + rom[0x1FF] + 1
    sig = rom[po + 0x600:po + 0x608]
    if keysel in (1, 11): return keysel, hashlib.sha256(sig + priv[:0x40]).digest()[:16]
    if keysel == 2:
        eo = po + int.from_bytes(rom[po + 0x1A0:po + 0x1A4], "little") * 0x200 + 0x1E0
        h = hashlib.sha256(sig + priv[:0x40] + rom[po + 0x118:po + 0x120] + rom[eo:eo + 0x20]).digest()
        c = cmac.CMAC(algorithms.AES(normal_key(0x2F, SAVE60_KEYY))); c.update(h); return 2, c.finalize()
    return keysel, None

def plain_save(rng, size):
    p = bytearray(rng.randbytes(size)); p[0x100:0x104] = b"DISA"; return bytes(p)

def run(mode, rom, priv, enc, env=None):
    d = tempfile.mkdtemp()
    for n, b in (("r.3ds", rom), ("p.bin", priv), ("e.sav", enc)): open(f"{d}/{n}", "wb").write(b)
    o = subprocess.run([HOST, mode, f"{d}/r.3ds", f"{d}/p.bin", f"{d}/e.sav", f"{d}/o"], capture_output=True, text=True, timeout=120,
                       env=dict(os.environ, ASAN_OPTIONS="detect_leaks=0", **(env or {})))
    check(f"{mode}: host ran", o.returncode == 0, o.stderr[-400:])
    out = open(f"{d}/o", "rb").read(); shutil.rmtree(d)
    f = o.stdout.split()
    return int(f[1]), int(f[3]), bytes.fromhex(f[5]), int(f[7]), out

rng = random.Random(7)
for name, flags1, extra, size, trim in (("V2 (ORAS-like keysel 2), 1 MiB", 1, 0, 0x100000, False),
                                        ("V2 via extra keysel, 512 KiB, .trim.3ds", 0, 1, 0x80000, True),
                                        ("V1 (keysel 1), 128 KiB", 0, 0, 0x20000, False)):
    rom = make_rom(rng, flags1, extra, trim); priv = make_priv(rng)
    ks, ky = expected_keyy(rom, priv)
    plain = plain_save(rng, size)
    enc = aes_ctr(normal_key(0x37, ky), plain)
    rc, cr, kyd, nd, dec = run("dump", rom, priv, enc)
    check(name + ": dump path key Y as the model", rc == 0 and kyd == ky, f"rc {rc}")
    check(name + ": dump path decrypts byte for byte", dec == plain)
    check(name + ": ExHeader went through DecryptNcch", nd >= 1)
    check(name + ": crypto type", cr == (3 if ks == 2 else 1), str(cr))
    rc2, cr2, kyc, _, decc = run("cart", rom, priv, enc)
    check(name + ": live-cart path gives the same key Y", rc2 == 0 and kyc == kyd)
    check(name + ": live-cart path (odd chunks) == dump path == plaintext", decc == dec == plain)

# keysel 11 (backup security version 10): invalid on O3DS, V1 with the N3DS keyslot 0x1A on N3DS
rom = make_rom(rng, 10, 0); priv = make_priv(rng); ks, ky = expected_keyy(rom, priv); plain = plain_save(rng, 0x20000)
rc, cr, _, _, dec = run("dump", rom, priv, aes_ctr(normal_key(0x1A, ky), plain))
check("keysel 11 on O3DS refused", rc == 1 and dec == b"")
rc, cr, _, _, dec = run("dump", rom, priv, aes_ctr(normal_key(0x1A, ky), plain), env={"HOST_N3DS": "1"})
check("keysel 11 on N3DS: keyslot 0x1A", rc == 0 and cr == 2 and dec == plain, f"rc {rc} cr {cr}")
rc2, _, _, _, decc = run("cart", rom, priv, aes_ctr(normal_key(0x1A, ky), plain), env={"HOST_N3DS": "1"})
check("keysel 11 on N3DS: live-cart path identical", rc2 == 0 and decc == plain)
# keysel 3: unknown
rom = make_rom(rng, 2, 0)
rc, _, _, _, _ = run("dump", rom, make_priv(rng), plain)
check("unknown keysel refused", rc == 1)
# not a CARD2 cart (SPI flash: wear leveling, not handled for SD copies)
rom = make_rom(rng); rc, _, _, _, _ = run("dump", rom, make_priv(rng, card2=False), plain)
check("non-CARD2 -priv.bin -> 2", rc == 2)
# wrong inputs give garbage (no DISA), never an error that hides it
rom = make_rom(rng); priv = make_priv(rng); ks, ky = expected_keyy(rom, priv); plain = plain_save(rng, 0x40000)
enc = aes_ctr(normal_key(0x37, ky), plain)
rc, _, _, _, dec = run("dump", rom, make_priv(rng), enc)
check("another cart's -priv.bin: no DISA", rc == 0 and dec[0x100:0x104] != b"DISA" and dec != plain)
rc, _, _, _, dec = run("dump", make_rom(rng), priv, enc)
check("another game version's .3ds: no DISA", rc == 0 and dec[0x100:0x104] != b"DISA")
# same game version from ANOTHER good cart (same ROM content, other filler) + this cart's -priv.bin: works
r2 = bytearray(rom); r2[0x8000:0x9000] = rng.randbytes(0x1000)
rc, _, _, _, dec = run("dump", bytes(r2), priv, enc)
check("same-version .3ds from another cart + own -priv.bin: decrypts", rc == 0 and dec == plain)

print("save_ctr tests: %d checks passed, %d failed" % (NPASS, len(FAILS)))
sys.exit(1 if FAILS else 0)
