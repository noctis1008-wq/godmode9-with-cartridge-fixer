#!/usr/bin/env python3
"""asr6 raw survey + salvage for NER Pokemon Recovery (asrcore.c asr_raw_survey / asr_salvage), synthetic data only.
usage: python3 test_salvage.py [path/to/salvage_host]
Builds an ORAS-sized main (block table, CRC16, encrypted PK6 entries) from scratch, places copies of it in a 1 MiB
"decrypted image", fakes the cart's raw read (ciphertext pages / fixed-pattern pages), and checks the rebuilt main.
Invariant everywhere: a byte of the rebuilt main is either the true byte of some readable copy, or 0x00 when no
copy was readable there; a block is only reported/taken as CRC-OK when its bytes come from readable pages."""
import os, random, struct, subprocess, sys, tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_salvage_lib import *

HOST = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(os.path.abspath(__file__)), "salvage_host")
FAILS = []; NPASS = 0
def check(name, cond, info=""):
    global NPASS
    if cond: NPASS += 1
    else: FAILS.append(name + " " + str(info)); print("[FAIL]", name, info)

def run(img, raw=None):
    d = tempfile.mkdtemp()
    open(d + "/img", "wb").write(img)
    args = [HOST, d + "/img", TID, d + "/main"]
    if raw is not None: open(d + "/raw", "wb").write(raw); args.append(d + "/raw")
    out = subprocess.run(args, capture_output=True, text=True, timeout=300, env=dict(os.environ, ASAN_OPTIONS="detect_leaks=1"))
    check("host exit 0", out.returncode == 0, out.stderr[-500:])
    kv = {}
    for line in out.stdout.splitlines():
        if line.startswith(("SALVAGE", "SURVEY")):
            for t in line.split()[1:]:
                k, v = t.split("="); kv[k] = int(v, 16) if v.startswith("0x") else int(v)
    main = open(d + "/main", "rb").read() if os.path.exists(d + "/main") else None
    return kv, main, out.stdout

def readable(off, bad):
    return (off // PAGE) not in bad

def expect(copies, bad, true_mains):
    """python model of the rebuild: byte o comes from the first copy readable there, else 0"""
    m = bytearray(E)
    zero = 0
    for o in range(E):
        for c, tm in zip(copies, true_mains):
            if readable(c + o, bad): m[o] = tm[o]; break
        else: zero += 1
    return m, zero

def blocks_ok(m):
    base = E - 0x200
    n = 0
    for i, (o, l) in enumerate(zip(OFFS, LENS)):
        ck = struct.unpack("<H", m[base+0x14+8*i+6: base+0x14+8*i+8])[0]
        n += crc16(m[o:o+l]) == ck
    return n

def pkm_valid_count(buf):
    seen = set()
    for o in range(0, len(buf) - 231, 4):
        p = buf[o:o+232]
        if p[4] or p[5]: continue
        ec = struct.unpack("<I", p[0:4])[0]; x = ec; words = []
        for i in range(112):
            x = (x * 0x41C64E6D + 0x6073) & 0xFFFFFFFF
            words.append((p[8+2*i] | p[9+2*i] << 8) ^ (x >> 16))
        if not any(words) or sum(words) & 0xFFFF != struct.unpack("<H", p[6:8])[0]: continue
        sp = words[POS[((ec >> 13) & 31) % 24 * 4] * 28]
        if 1 <= sp <= 721: seen.add(bytes(p))
    return len(seen)

rng = random.Random(6)
SIZE = 0x100000
NP = SIZE // PAGE

# 1. one clean copy, everything readable: rebuilt main == the main, all blocks OK, all Pokemon found
m1 = make_main(rng)
img = bytearray(rng.randbytes(SIZE)); A = 0x3000; img[A:A+E] = m1
kv, got, out = run(bytes(img), survey_raw(set(), NP, rng))
check("1 survey: all ciphertext", kv.get("cipher") == NP and kv.get("pattern") == 0, kv)
check("1 one copy at its offset", kv.get("copies") == 1 and kv.get("copy0") == A, kv)
check("1 rebuilt main is the main", got == bytes(m1))
check("1 all blocks OK", kv.get("ok") == len(LENS) and kv.get("blocks") == len(LENS), kv)
check("1 Pokemon count", kv.get("pkm_main") == 40 and kv.get("pkm_image") >= 40, kv)

# 2. two identical copies, the user's damage pattern (0x0000-0x0FFF, 0x20000-0x5FFFF, 0x80000-0xDFFFF unreadable)
bad = set(range(0, 2)) | set(range(0x20000 // PAGE, 0x60000 // PAGE)) | set(range(0x80000 // PAGE, 0xE0000 // PAGE))
for A, B in [(0x1000, 0x89000), (0x10000, 0x86000), (0x5F000, 0xE0000 - 0x76000 + 0x20000)]:
    if B + E > SIZE: continue
    img = bytearray(rng.randbytes(SIZE)); img[A:A+E] = m1; img[B:B+E] = m1
    raw = survey_raw(bad, NP, rng)
    for p in bad: img[p*PAGE:(p+1)*PAGE] = rng.randbytes(PAGE)   # garbage after "decryption"
    kv, got, out = run(bytes(img), raw)
    nm = "2 A=%X B=%X" % (A, B)
    foot_ok = [c for c in (A, B) if readable(c + E - 0x200 + 0x10, bad)]
    if not foot_ok:
        check(nm + ": no copy without a readable footer", kv.get("copies") == 0 and got is None, kv)
        continue
    copies = sorted(foot_ok)   # identical copies -> same CRC count -> lowest offset first
    want, zero = expect(copies, bad, [m1] * len(copies))
    # blocks: page-wise merge first, then whole blocks from a copy where fully readable
    for i, (o, l) in enumerate(zip(OFFS, LENS)):
        if crc16(want[o:o+l]) == struct.unpack("<H", m1[E-0x200+0x14+8*i+6:E-0x200+0x14+8*i+8])[0]: continue
        for c in copies:
            if all(readable(c + x, bad) for x in range(o, o + l, 0x100)) and readable(c + o + l - 1, bad): want[o:o+l] = m1[o:o+l]; break
    zero = sum(1 for o in range(E) if not any(readable(c + o, bad) for c in copies))
    check(nm + ": survey 62% unreadable", kv.get("cipher") == NP - len(bad) and kv.get("pattern") == len(bad), kv)
    check(nm + ": copies found", kv.get("copies") == len(copies), kv)
    check(nm + ": rebuilt main = model", got == bytes(want), "diff bytes %d" % (sum(1 for x, y in zip(got or b"", want) if x != y)))
    check(nm + ": never a byte from an unreadable page", got is not None and all(got[o] in (0, m1[o]) for o in range(0, E, 7)))
    check(nm + ": zero bytes", kv.get("zero") == zero, (kv.get("zero"), zero))
    check(nm + ": CRC-OK blocks", kv.get("ok") == blocks_ok(got or bytes(E)), (kv.get("ok"), blocks_ok(got or bytes(E))))
    check(nm + ": Pokemon in main", kv.get("pkm_main") == pkm_valid_count(got or b""), (kv.get("pkm_main"), pkm_valid_count(got or b"")))

# 3. copies hold different states: copy B has an older (self-consistent) box block; A's box block is unreadable
m_new = bytearray(m1); m_old = bytearray(m1)
pc = OFFS[6]
m_old[pc + 100*232: pc + 100*232 + 232] = pk6(rng, 25); write_table(m_old)   # older state: one more Pokemon
A, B = 0x1000, 0x80000
img = bytearray(rng.randbytes(SIZE)); img[A:A+E] = m_new; img[B:B+E] = m_old
bad3 = {(A + pc + 100*232) // PAGE, (A + pc + 101*232 - 1) // PAGE}   # A's pages where the two states differ
kv, got, out = run(bytes(img), survey_raw(bad3, NP, rng))
check("3 two copies", kv.get("copies") == 2 and kv.get("copy0") == A, kv)
check("3 box block from the older copy", got is not None and got[pc:pc+LENS[6]] == m_old[pc:pc+LENS[6]], "")
check("3 other blocks from the newer copy", got is not None and all(got[o:o+l] == m_new[o:o+l] for i, (o, l) in enumerate(zip(OFFS, LENS)) if i != 6))
check("3 table CRC of the box block updated (main consistent)", got is not None and blocks_ok(got) == len(LENS) and kv.get("other") == 1 and kv.get("ok") == len(LENS), kv)

# 4. both copies' block tables unreadable: no main, Pokemon still counted in the readable image
bad4 = {(A + E - 0x200) // PAGE, (B + E - 0x200) // PAGE}
kv, got, out = run(bytes(img), survey_raw(bad4, NP, rng))
check("4 no copy found", kv.get("copies") == 0 and got is None, kv)
check("4 Pokemon counted in the readable image", kv.get("pkm_image") >= 40, kv)
check("4 report says positions unknown", "positions unknown" in out)

# 5. random image, no main: no false Pokemon, no copy
img = rng.randbytes(SIZE)
kv, got, out = run(img, None)
check("5 random image: nothing", kv.get("copies") == 0 and kv.get("pkm_image") == 0 and got is None, kv)

# 6. survey on special pages
raw = bytearray(survey_raw(set(), 16, rng)); raw[0:PAGE] = b"\xff" * PAGE; raw[PAGE:2*PAGE] = b"\0" * PAGE
kv, got, out = run(bytes(raw), bytes(raw))
check("6 survey FF/00 classes", kv.get("ff") == 1 and kv.get("allzero") == 1 and kv.get("cipher") == 14, kv)

print("salvage tests: %d checks passed, %d failed" % (NPASS, len(FAILS)))
sys.exit(1 if FAILS else 0)
