#!/usr/bin/env python3
"""Test of the GodMode9 glue (asrecovery.c, generic path) against a fake cartridge folder, using glue_host.
Synthetic data only (gensynth.py).  usage: python3 test_glue.py [path/to/glue_host]"""
import os, subprocess, sys, tempfile, shutil, glob, random
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from gensynth import *

HOST = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(os.path.abspath(__file__)), "glue_host")
TID = "0004000000FFE000"
FAILS = []; NPASS = 0
def check(name, cond, info=""):
    global NPASS
    if cond: NPASS += 1
    else: FAILS.append(name + " " + info); print("[FAIL]", name, info)

def cart(d, dec, raw=None, tid=TID, nds=False, txt=True, name="TESTCART", priv=True):
    os.makedirs(d, exist_ok=True)
    open(f"{d}/{name}.dec.sav", "wb").write(dec)
    open(f"{d}/{name}.sav", "wb").write(raw if raw is not None else dec)
    if priv: open(f"{d}/{name}-priv.bin", "wb").write(b"\0" * 0x10)
    if not nds:
        h = bytearray(0x200); h[0x100:0x104] = b"NCSD"; h[0x108:0x110] = int(tid, 16).to_bytes(8, "little")
        open(f"{d}/{name}.3ds", "wb").write(h)
    else:
        open(f"{d}/{name}.nds", "wb").write(b"\0" * 0x200)
    if txt:
        open(f"{d}/{name}.txt", "w").write("Title ID     : %s\nSave Type    : SPI\nSave chip ID : 621100\n" % tid)

def run(c, sd, sel=0, diag=0):
    out = subprocess.run([HOST, c, sd, "C:/TESTCART.sav", str(sel), str(diag)], capture_output=True, text=True, timeout=120,
                         env=dict(os.environ, ASAN_OPTIONS="detect_leaks=0"))
    if out.returncode != 0: print(out.stdout, out.stderr[-800:])
    check("glue_host exit", out.returncode == 0, out.stderr[-300:])
    return out.stdout

def tree_files(root):
    r = {}
    for dp, dn, fn in os.walk(root):
        for f in fn: r[os.path.relpath(os.path.join(dp, f), root).replace(os.sep, "/")] = open(os.path.join(dp, f), "rb").read()
    return r

def mk(tree, l4=0x7E000, prev=None):
    n = build_save_fs(tree, total=l4)[0]; o = build_save_fs(prev, total=l4)[0] if prev is not None else None
    return Part(n, o)

T = std_tree(1)
img, info = build_image([mk(T)])
want = flat(T)
CK = "3ds/Checkpoint/saves"

# 1. clean save, generic: all files written with paths, report written
t = tempfile.mkdtemp(); c = t + "/cart"; sd = t + "/sd"; os.makedirs(sd)
cart(c, img, raw=img + b"\0" * 0x2000)
o = run(c, sd)
dirs = glob.glob(f"{sd}/{CK}/0x0FFE0 *")
check("checkpoint folder created with Checkpoint naming", len(dirs) == 1 and dirs[0].endswith("0x0FFE0 Host Test Game"), str(dirs))
got = tree_files(dirs[0] + "/advanced save recovery") if dirs else {}
check("every file written with its relative path", got == want, "%d vs %d files" % (len(got), len(want)))
reps = glob.glob(f"{sd}/gm9/out/ASR_{TID}_*.txt")
rep = open(reps[0], "rb").read().decode() if reps else ""
check("report written", len(reps) == 1 and "GENERIC mode" in rep and "FULLY VERIFIED" in rep and "VERIFIED" in rep, rep[:200])
check("report has chip facts", "save chip type (GM9): SPI" in rep and "621100" in rep and "wear leveling: not detected" in rep and "wear leveling resolved by GM9" in rep, rep[:600])
check("report CRLF", "\r\n" in rep and "\n" not in rep.replace("\r\n", ""))
check("prompt shows chip and result", "Save chip: SPI, ID 621100" in o and "Result: FULLY VERIFIED" in o, o[:400])
check("no main special-casing", "main" in got and "Unsupported" not in o)
check("no private-ish output of contents", not any(v[:16].hex() in o for v in want.values() if len(v) >= 16))

# 2. second run: conflict prompt, new folder / overwrite / cancel
o = run(c, sd, sel=1)
check("conflict prompt shown", "already exists" in o)
fl = sorted(glob.glob(f"{sd}/{CK}/0x0FFE0 Host Test Game/*"))
check("save as new folder", len(fl) == 2 and any("advanced save recovery 20261214_123456" in x for x in fl), str(fl))
o = run(c, sd, sel=2); fl = sorted(glob.glob(f"{sd}/{CK}/0x0FFE0 Host Test Game/*"))
check("overwrite keeps 2 folders", len(fl) == 2, str(fl))
o = run(c, sd, sel=3)
check("cancel", "Cancelled" in o and len(glob.glob(f"{sd}/{CK}/0x0FFE0 Host Test Game/*")) == 2)
shutil.rmtree(t)

# 3. existing Checkpoint folder with another title string is reused (prefix match)
t = tempfile.mkdtemp(); c = t + "/cart"; sd = t + "/sd"; os.makedirs(f"{sd}/{CK}/0x0FFE0 Other Name")
cart(c, img); o = run(c, sd)
check("existing folder reused", os.path.isdir(f"{sd}/{CK}/0x0FFE0 Other Name/advanced save recovery") and len(glob.glob(f"{sd}/{CK}/*")) == 1)
shutil.rmtree(t)

# 4. damaged: both copies of a block bad -> UNVERIFIED in prompt + report with ranges, files still written
part = mk(T); img2, info = build_image([part]); b = bytearray(img2)
fi = None
for j in sorted(info["parts"][0]["diff"])[:1] or [5]:
    for cpy in (0, 1):
        o_ = l3_phys(info, 0, j, cpy)
        for k in range(0, 0x1000, 7): b[o_ + k] ^= 0x5A
t = tempfile.mkdtemp(); c = t + "/cart"; sd = t + "/sd"; os.makedirs(sd)
cart(c, bytes(b)); o = run(c, sd)
rep = open(glob.glob(f"{sd}/gm9/out/ASR_{TID}_*.txt")[0], "rb").read().decode()
check("damaged: unverified reported", "UNVERIFIED" in rep and "unverified range" in rep and "PARTIALLY" in o.upper() + rep.upper(), o[:500])
check("damaged: warning in prompt", "UNVERIFIED" in o)
check("damaged: files written", len(tree_files(glob.glob(f"{sd}/{CK}/0x0FFE0 *")[0] + "/advanced save recovery")) >= len(want) - 3)
shutil.rmtree(t)

# 5. blank flash / unformatted / DS / missing files: nothing written to Checkpoint
for nm, kw, expect in (("blank flash", dict(dec=b"\xff" * 0x20000, raw=b"\xff" * 0x22000), "blank"),
                       ("unformatted", dict(dec=rnd(0x20000, 5), raw=rnd(0x22000, 6)), "unformatted"),
                       ("DS cart", dict(dec=img, nds=True), "DS / DSi"),
                       ("no priv", dict(dec=img, priv=False), "not found")):
    t = tempfile.mkdtemp(); c = t + "/cart"; sd = t + "/sd"; os.makedirs(sd)
    cart(c, kw.pop("dec"), **kw); o = run(c, sd, diag=1)
    check(nm + ": message", expect in o, o[-400:])
    check(nm + ": nothing in Checkpoint", not os.path.exists(f"{sd}/{CK}"))
    if nm in ("blank flash", "unformatted"):
        r = glob.glob(f"{sd}/gm9/out/ASR_{TID}_*.txt"); check(nm + ": report", len(r) == 1 and "FAILED" in open(r[0]).read().upper() or "error" in open(r[0]).read())
        check(nm + ": diagnostic image on request", len(glob.glob(f"{sd}/gm9/out/ASR_{TID}_*.dec.sav")) == 1)
    shutil.rmtree(t)

# 6. both partitions: partB/ prefix
TB = {"saveB.dat": rnd(0x900, 55), "x": {"y.bin": rnd(77, 56)}}
pa = mk(T, l4=0x3C000); pb = mk(TB, l4=0x20000)
imgb, _ = build_image([pa, pb])
t = tempfile.mkdtemp(); c = t + "/cart"; sd = t + "/sd"; os.makedirs(sd)
cart(c, imgb); run(c, sd)
got = tree_files(glob.glob(f"{sd}/{CK}/0x0FFE0 *")[0] + "/advanced save recovery")
check("both partitions written", all(("partB/" + k) in got and got["partB/" + k] == v for k, v in flat(TB).items()) and all(k in got for k in want), str(sorted(got))[:300])
shutil.rmtree(t)

# 7. dual output: newest state (UNVERIFIED parts) in the main folder, verified older state in "(prev state)"
T1_, T2_ = std_tree(1), std_tree(1); T2_["main"] = rnd(0x4000, 99); T2_["big.bin"] = rnd(0x20000, 98); T2_["dir2"]["new.bin"] = rnd(333, 97)
l4n, _, meta2 = build_save_fs(T2_, total=0x7E000)
imgd, infod = build_image([Part(l4n, build_save_fs(T1_, total=0x7E000)[0])])
def blocks_of(path):
    fi = meta2["fidx"][path]; out = set()
    for b in meta2["alloc"].get(("f", fi), []):
        out.update(l4_dpfs_blocks(infod, 0, meta2["data_off"] + b * meta2["data_bs"], meta2["data_bs"]))
    return sorted(out)
dm = bytearray(imgd)
for j in [j for j in blocks_of("big.bin") if j in infod["parts"][0]["diff"]][:3]:
    o_ = l3_phys(infod, 0, j, 1)      # the current copy of a block that changed since the previous state
    for k in range(0, 0x1000, 11): dm[o_ + k] ^= 0x33
t = tempfile.mkdtemp(); c = t + "/cart"; sd = t + "/sd"; os.makedirs(sd)
cart(c, bytes(dm)); o = run(c, sd)
base = glob.glob(f"{sd}/{CK}/0x0FFE0 *")[0]
newest = tree_files(base + "/advanced save recovery"); older = tree_files(base + "/advanced save recovery (prev state)")
check("dual: both folders written", len(newest) > 0 and len(older) > 0, str(sorted(os.listdir(base))))
check("dual: older folder is the complete older state", older == flat(T1_), "%d vs %d files" % (len(older), len(flat(T1_))))
check("dual: main folder lists the newest-state files", set(newest) == set(flat(T2_)), str(sorted(set(newest) ^ set(flat(T2_)))))
rep = open(glob.glob(f"{sd}/gm9/out/ASR_{TID}_*.txt")[0], "rb").read().decode()
check("dual: report names both folders and states", "previous state folder (older save state, complete copy):" in rep and "advanced save recovery (prev state)" in rep and "NEWEST save state" in rep and "PREVIOUS save state" in rep and "DIFFERS from the other state" in rep, rep[:900])
check("dual: prompt names both folders", "Main folder = NEWEST state" in o and "(prev state)" in o and "UNVERIFIED" in o, o[-700:])
# conflict handling covers both folders: new folder gets a timestamp on both
o = run(c, sd, sel=1)
fl = sorted(os.listdir(base))
check("dual: new folder pair with timestamp", len(fl) == 4 and "advanced save recovery 20261214_123456" in fl and "advanced save recovery (prev state) 20261214_123456" in fl, str(fl))
o = run(c, sd, sel=2); check("dual: overwrite keeps the 4 folders", len(os.listdir(base)) == 4)
o = run(c, sd, sel=3); check("dual: cancel", "Cancelled" in o and len(os.listdir(base)) == 4)
shutil.rmtree(t)
# only the older folder exists already -> still a clash
t = tempfile.mkdtemp(); c = t + "/cart"; sd = t + "/sd"; os.makedirs(sd + f"/{CK}/0x0FFE0 Host Test Game/advanced save recovery (prev state)")
cart(c, bytes(dm)); o = run(c, sd, sel=1)
check("dual: older folder alone triggers the clash prompt", "already exists" in o and len(os.listdir(sd + f"/{CK}/0x0FFE0 Host Test Game")) == 3)
shutil.rmtree(t)
# identical states: a single folder, no (prev state) folder
img1, _ = build_image([mk(T)]); b1 = bytearray(img1); b1[0x100 + 0x6C] ^= 0xFF
t = tempfile.mkdtemp(); c = t + "/cart"; sd = t + "/sd"; os.makedirs(sd)
cart(c, bytes(b1)); o = run(c, sd)
base = glob.glob(f"{sd}/{CK}/0x0FFE0 *")[0]
check("identical states: only one folder", os.listdir(base) == ["advanced save recovery"] and tree_files(base + "/advanced save recovery") == flat(T), str(os.listdir(base)))
shutil.rmtree(t)

print("glue tests: %d checks passed, %d failed" % (NPASS, len(FAILS)))
sys.exit(1 if FAILS else 0)
