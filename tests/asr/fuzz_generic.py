#!/usr/bin/env python3
"""Mutation fuzzer for the generic ASR parser (asrcore.c asr_generic_run) through gen_host.
Build gen_host with sanitizers first:  make fuzz-host     (gcc -fsanitize=address,undefined)
usage: python3 fuzz_generic.py [iterations] [seed] [extra_seed_image ...]
Seeds are synthetic images from gensynth.py (plus optional extra files given by the caller, never committed).
A run fails on: sanitizer report, crash, abort or a timeout (30 s)."""
import os, random, subprocess, sys, tempfile, shutil
from concurrent.futures import ThreadPoolExecutor
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from gensynth import *

HOST = os.path.join(os.path.dirname(os.path.abspath(__file__)), "gen_host_asan")
N = int(sys.argv[1]) if len(sys.argv) > 1 else 2000
SEED = int(sys.argv[2]) if len(sys.argv) > 2 else 1
ENV = dict(os.environ, ASAN_OPTIONS="exitcode=99:detect_leaks=1:abort_on_error=0", UBSAN_OPTIONS="halt_on_error=1:exitcode=98:print_stacktrace=1")

def seeds():
    out = []
    def part(tree, prev=None, l4s=0x7E000, **kw):
        l4 = build_save_fs(tree, total=l4s)[0]
        o = build_save_fs(prev, total=l4s)[0] if prev is not None else None
        return Part(l4, o, **kw)
    t = std_tree(1)
    out.append(build_image([part(t)])[0])
    t2 = std_tree(1); t2["main"] = rnd(0x4000, 99)
    out.append(build_image([part(t2, prev=t)])[0])
    out.append(build_image([part(t, l4s=0x3C000), part({"saveB.dat": rnd(0x900, 55), "x": {"y.bin": rnd(77, 56)}}, l4s=0x20000)])[0])
    out.append(build_image([part(std_tree(3, big=0x2000), l4s=0x3E000)], size=0x80000)[0])
    for p in sys.argv[3:]: out.append(open(p, "rb").read())
    return out

def mutate(img, r):
    b = bytearray(img); n = len(b)
    for _ in range(r.randint(1, 4)):
        n = len(b)
        if n < 0x3000: break
        k = r.choice(["flip", "flip_hdr", "set_hdr", "zero", "ff", "swap", "trunc", "rand_blk", "dup"])
        if k == "flip":
            for _ in range(r.randint(1, 20)): b[r.randrange(n)] ^= 1 << r.randrange(8)
        elif k == "flip_hdr":
            for _ in range(r.randint(1, 8)): b[r.randrange(min(n, 0x3000))] ^= r.randint(1, 255)
        elif k == "set_hdr":
            o = r.randrange(0, min(n, 0x1800) - 8) & ~3
            v = r.choice([0, 1, 0xFFFFFFFF, 0x7FFFFFFF, 0x80000000, r.getrandbits(32), r.getrandbits(8), 0x1000, 0x200])
            b[o:o + 4] = struct.pack("<I", v)
            if r.random() < 0.4: b[o + 4:o + 8] = struct.pack("<I", r.choice([0, 0xFFFFFFFF, r.getrandbits(32)]))
        elif k == "zero":
            o = r.randrange(n); l = r.choice([16, 0x200, 0x1000]); b[o:o + l] = bytes(min(l, n - o))
        elif k == "ff":
            o = r.randrange(n); l = r.choice([16, 0x200, 0x1000]); b[o:o + l] = b"\xff" * min(l, n - o)
        elif k == "swap":
            l = r.choice([0x200, 0x1000]); a = r.randrange(0, n - l) & ~0x1ff; c = r.randrange(0, n - l) & ~0x1ff
            b[a:a + l], b[c:c + l] = bytes(b[c:c + l]), bytes(b[a:a + l])
        elif k == "trunc":
            b = b[:r.randrange(0x100, n)]; n = len(b)
            if n < 0x200: break
        elif k == "rand_blk":
            o = r.randrange(n) & ~0xfff; l = min(0x1000, n - o)
            b[o:o + l] = bytes(r.getrandbits(8) for _ in range(l))
        elif k == "dup":
            l = 0x1000; a = r.randrange(0, n - l) & ~0xfff; c = r.randrange(0, n - l) & ~0xfff; b[c:c + l] = b[a:a + l]
    return bytes(b)

def one(args):
    i, img = args
    d = tempfile.mkdtemp(prefix="asrfz_"); p = os.path.join(d, "in.sav"); open(p, "wb").write(img)
    try:
        for force in ([], ["--force-salvage"]) if i % 3 == 0 else ([],):
            out = subprocess.run([HOST, p, "0004000000FFE000", d] + force, capture_output=True, text=True, timeout=30, env=ENV)
            if out.returncode != 0 or "runtime error" in out.stderr or "Sanitizer" in out.stderr:
                keep = "/tmp/fuzz_fail_%d.sav" % i; shutil.copy(p, keep)
                return (i, "rc=%d %s (kept %s)" % (out.returncode, out.stderr[-600:], keep))
        return None
    except subprocess.TimeoutExpired:
        keep = "/tmp/fuzz_timeout_%d.sav" % i; shutil.copy(p, keep); return (i, "TIMEOUT (kept %s)" % keep)
    finally:
        shutil.rmtree(d, ignore_errors=True)

if not os.path.exists(HOST): sys.exit("build gen_host_asan first (make fuzz-host)")
r = random.Random(SEED); S = seeds()
jobs = [(i, mutate(r.choice(S), r)) for i in range(N)]
bad = [x for x in ThreadPoolExecutor(8).map(one, jobs) if x]
for i, m in bad[:5]: print("FAIL", i, m)
print("fuzz: %d mutated images, %d failures" % (N, len(bad)))
sys.exit(1 if bad else 0)
