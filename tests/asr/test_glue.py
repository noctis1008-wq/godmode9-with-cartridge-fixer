#!/usr/bin/env python3
"""Test of the GodMode9 glue (asrecovery.c, generic path) against a fake cartridge folder, using glue_host.
Synthetic data only (gensynth.py).  usage: python3 test_glue.py [path/to/glue_host]"""
import os, subprocess, sys, tempfile, shutil, glob, random, hashlib
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from gensynth import *

HOST = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(os.path.abspath(__file__)), "glue_host")
TID = "0004000000FFE000"
FAILS = []; NPASS = 0
def check(name, cond, info=""):
    global NPASS
    if cond: NPASS += 1
    else: FAILS.append(name + " " + info); print("[FAIL]", name, info)

def RUN(sd, tid=TID):
    r = sorted(glob.glob(f"{sd}/gm9/out/ASR_{tid}_*"))
    return r[-1] if r else "/nonexistent"
def REP(sd, tid=TID):
    p = RUN(sd, tid) + "/report.txt"
    return open(p, "rb").read().decode() if os.path.exists(p) else ""
def NPROMPTS(o): return sum(1 for l in o.splitlines() if l.startswith(("[ASK]", "[MSG]", "[SELECT]")))
SECTIONS = ["=== 1. input ===", "=== 2. preflight: raw read check ===", "=== 3. decrypt / key source ===", "=== 4. recovery result", "=== 5. outputs written ==="]
def SECTIONS_OK(rep):
    i = [rep.find(x) for x in SECTIONS]
    return all(k >= 0 for k in i) and i == sorted(i) and all(rep.count(x) == 1 for x in SECTIONS)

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
reps = glob.glob(f"{sd}/gm9/out/ASR_{TID}_*/report.txt")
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
rep = open(glob.glob(f"{sd}/gm9/out/ASR_{TID}_*/report.txt")[0], "rb").read().decode()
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
        r = glob.glob(f"{sd}/gm9/out/ASR_{TID}_*/report.txt"); check(nm + ": report", len(r) == 1 and "FAILED" in open(r[0]).read().upper() or "error" in open(r[0]).read())
        check(nm + ": diagnostic image on request", len(glob.glob(f"{sd}/gm9/out/ASR_{TID}_*/TESTCART.dec.sav")) == 1)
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
rep = open(glob.glob(f"{sd}/gm9/out/ASR_{TID}_*/report.txt")[0], "rb").read().decode()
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


# 8. CARD2 cart: .sav and .dec.sav have the same size, GM9 .txt says CARD2 -> wording says CARD2 (no "chip")
t = tempfile.mkdtemp(); c = t + "/cart"; sd = t + "/sd"; os.makedirs(sd)
cart(c, img); open(c + "/TESTCART.txt", "w").write("Title ID     : %s\nSave Type    : CARD2\n" % TID)
o = run(c, sd)
rep = open(glob.glob(f"{sd}/gm9/out/ASR_{TID}_*/report.txt")[0], "rb").read().decode()
check("CARD2: prompt names CARD2, no chip", "Save type: CARD2 (no flash chip)" in o and "Save chip:" not in o, o[:400])
check("CARD2: report", "save chip type (GM9): CARD2 (CARD2:" in rep and "same size: no wear leveling" in rep and "wear leveling: not detected" in rep, rep[:700])
check("CARD2: result as usual", "Result: FULLY VERIFIED" in o and len(tree_files(glob.glob(f"{sd}/{CK}/0x0FFE0 *")[0] + "/advanced save recovery")) == len(want))
shutil.rmtree(t)

# 9. digital (eShop) title saves on the SD card: A:/B:/title/00040000/<8 hex>/data/00000001.sav (GM9 decrypts on A:/B:; plain DISA)
def run_sd(sd, path, a=None, b=None, sel=0, diag=0):
    env = dict(os.environ, ASAN_OPTIONS="detect_leaks=0")
    if a: env["ASR_A"] = a
    if b: env["ASR_B"] = b
    out = subprocess.run([HOST, "/nonexistent-cart", sd, path, str(sel), str(diag)], capture_output=True, text=True, timeout=120, env=env)
    if out.returncode != 0: print(out.stdout, out.stderr[-800:])
    check("glue_host exit (sd)", out.returncode == 0, out.stderr[-300:])
    return out.stdout
def cand(path):
    out = subprocess.run([HOST, "--cand", path], capture_output=True, text=True, timeout=30)
    return out.stdout.strip() == "1"
def mkdrive(root, lo, image, tmd=True, upper=False, name="00000001.sav"):
    h = "%08X" % lo if upper else "%08x" % lo
    d = f"{root}/title/00040000/{h}"
    os.makedirs(d + "/data", exist_ok=True); open(f"{d}/data/{name}", "wb").write(image)
    if tmd:
        os.makedirs(d + "/content", exist_ok=True); open(f"{d}/content/00000000.tmd", "wb").write(b"\0" * 0x100); open(f"{d}/content/00000001.tmd", "wb").write(b"\0" * 0x100)
    return f"{d}/data/{name}"
def snap(root): return {k: v for k, v in tree_files(root).items()}
LO = 0x00ABCD00
cmac = rnd(0x10, 404)                       # digital saves start with a 0x10 CMAC; the DISA magic is at +0x100
dimg = bytearray(img); dimg[0:0x10] = cmac; dimg = bytes(dimg)
t = tempfile.mkdtemp(); A = t + "/A"; Bd = t + "/B"; sd = t + "/sd"; os.makedirs(sd); os.makedirs(Bd)
p = mkdrive(A, LO, dimg); before = snap(A)
o = run_sd(sd, "A:/title/00040000/00abcd00/data/00000001.sav", a=A, b=Bd, diag=1)
dirs = glob.glob(f"{sd}/{CK}/0x0ABCD *")
check("sd generic: Checkpoint folder named from the TMD's SMDH", len(dirs) == 1 and dirs[0].endswith("0x0ABCD Host Test Game"), str(dirs))
got = tree_files(dirs[0] + "/advanced save recovery") if dirs else {}
check("sd generic: all files written (CMAC prefix ignored)", got == want, "%d vs %d" % (len(got), len(want)))
reps = glob.glob(f"{sd}/gm9/out/ASR_00040000%08X_*/report.txt" % LO)
rep = open(reps[0], "rb").read().decode() if reps else ""
check("sd generic: prompt says SD title save, drive, no wear leveling", "SD title save (digital), drive A:" in o and "No wear leveling" in o and "Read the SD title save" in o and "Title ID: 00040000%08X" % LO in o, o[:500])
check("sd generic: no cart wording", "Save chip" not in o and "cart save" not in o and "CARD2" not in o)
check("sd generic: report", len(reps) == 1 and "SD title save of a digital title" in rep and "drive: A: (SysNAND SD)" in rep and "no wear leveling" in rep and "GENERIC mode" in rep, rep[:600])
check("sd generic: diagnostic copy is the decrypted image", len(glob.glob(f"{sd}/gm9/out/ASR_00040000%08X_*/decrypted_save.bin" % LO)) == 1 and open(glob.glob(f"{sd}/gm9/out/ASR_00040000%08X_*/decrypted_save.bin" % LO)[0], "rb").read() == dimg)
check("sd generic: SD drive untouched (read-only)", snap(A) == before and "WRITE-VIOLATION" not in o)
shutil.rmtree(t)

# EmuNAND (B:) + uppercase hex path + title folder with differently-cased components
t = tempfile.mkdtemp(); Bd = t + "/B"; sd = t + "/sd"; os.makedirs(sd)
mkdrive(Bd, LO, dimg, upper=True); before = snap(Bd)
o = run_sd(sd, "B:/title/00040000/00ABCD00/data/00000001.sav", b=Bd)
rep = open(glob.glob(f"{sd}/gm9/out/ASR_00040000%08X_*/report.txt" % LO)[0], "rb").read().decode()
check("sd B: drive B reported", "drive B:" in o and "drive: B: (EmuNAND SD)" in rep, o[:300])
check("sd B: files written", tree_files(glob.glob(f"{sd}/{CK}/0x0ABCD *")[0] + "/advanced save recovery") == want)
check("sd B: read-only", snap(Bd) == before and "WRITE-VIOLATION" not in o)
shutil.rmtree(t)

# no TMD at all -> fallback name "Unknown"; second run hits the conflict prompt like a cart
t = tempfile.mkdtemp(); A = t + "/A"; sd = t + "/sd"; os.makedirs(sd)
mkdrive(A, LO, dimg, tmd=False)
o = run_sd(sd, "A:/title/00040000/00abcd00/data/00000001.sav", a=A)
check("sd no TMD: fallback title name", os.path.isdir(f"{sd}/{CK}/0x0ABCD Unknown/advanced save recovery"), str(glob.glob(f"{sd}/{CK}/*")))
o = run_sd(sd, "A:/title/00040000/00abcd00/data/00000001.sav", a=A, sel=1)
check("sd: conflict prompt + new folder", "already exists" in o and len(os.listdir(f"{sd}/{CK}/0x0ABCD Unknown")) == 2)
shutil.rmtree(t)

# missing file behind a valid path shape: clean message, nothing written
t = tempfile.mkdtemp(); A = t + "/A"; sd = t + "/sd"; os.makedirs(sd); os.makedirs(A)
o = run_sd(sd, "A:/title/00040000/00abcd00/data/00000001.sav", a=A)
check("sd missing save: message", "SD title save not found" in o and not os.path.exists(f"{sd}/{CK}"))
# not a save (random bytes, wrong size): FAILED without the cart default layout
mkdrive(A, LO, rnd(0x23000, 7)); o = run_sd(sd, "A:/title/00040000/00abcd00/data/00000001.sav", a=A)
check("sd garbage: failed, nothing in Checkpoint", "Result: FAILED" in o and not os.path.exists(f"{sd}/{CK}"), o[-400:])
rep = open(glob.glob(f"{sd}/gm9/out/ASR_00040000%08X_*/report.txt" % LO)[0], "rb").read().decode()
check("sd garbage: no default CARD2 layout guess for a non-1 MiB save", "default 1 MiB layout" not in rep and "default ORAS" not in rep, rep[:300])
shutil.rmtree(t)

# digital Pokemon title (Omega Ruby 0011C400): routed to the Pokemon path, which accepts a digital image of any size
# (a synthetic non-Pokemon image fails there; verifies routing + SD wording + no cart assumptions; real images: private local tests)
t = tempfile.mkdtemp(); A = t + "/A"; sd = t + "/sd"; os.makedirs(sd)
mkdrive(A, 0x0011C400, dimg); before = snap(A)
o = run_sd(sd, "A:/title/00040000/0011C400/data/00000001.sav", a=A)
rep = open(glob.glob(f"{sd}/gm9/out/ASR_000400000011C400_*/report.txt")[0], "rb").read().decode()
check("sd pokemon: routed to the Pokemon path", "Game: Pok" in o and "Read the SD title save (read-only)" in o and "generic mode" not in o, o[:400])
check("sd pokemon: report mentions SD title save, not cart", "SD title save of a digital title" in rep and "cartridge:" not in rep and "-priv.bin" not in rep, rep[:500])
check("sd pokemon: read-only, checkpoint output only, no crash on a non-Pokemon image", snap(A) == before and "WRITE-VIOLATION" not in o and "Folder: " in o and "RESULT" in o)
shutil.rmtree(t)

# the menu entry: path shapes
good = ["A:/title/00040000/00abcd00/data/00000001.sav", "B:/title/00040000/0011C400/data/00000001.sav",
        "a:/TITLE/00040000/0011c400/DATA/00000001.SAV", "b:/Title/00040000/0011C400/data/00000001.sav",
        "C:/TESTCART.sav", "C:/TESTCART-priv.bin", "C:/TESTCART.dec.sav"]
bad = ["A:/title/00040000/00abcd00/data/00000002.sav", "A:/title/00040010/00abcd00/data/00000001.sav",
       "A:/title/00040000/00abcd0/data/00000001.sav", "A:/title/00040000/00abcd000/data/00000001.sav",
       "A:/title/00040000/00abcdzz/data/00000001.sav", "A:/title/00040000/00abcd00/content/00000001.sav",
       "A:/title/00040000/00abcd00/data/00000001.sav.bak", "A:/title/00040000/00abcd00/data/00000001.sav/x",
       "A:/title/00040000/00abcd00/data/", "A:/title/00040000/00abcd00/00000001.sav", "A:/x/title/00040000/00abcd00/data/00000001.sav",
       "1:/title/00040000/00abcd00/data/00000001.sav", "0:/title/00040000/00abcd00/data/00000001.sav", "A:title/00040000/00abcd00/data/00000001.sav",
       "A:/title/00040000/00abcd00/data/00000001.txt", "0:/TESTCART.sav", "A:/", "A:", ""]
check("menu entry shown on valid shapes", all(cand(x) for x in good), str([x for x in good if not cand(x)]))
check("menu entry hidden on other shapes", not any(cand(x) for x in bad), str([x for x in bad if cand(x)]))

# 10. asr6: Pokemon cart whose save area came back mostly as a fixed pattern (no DISA): raw survey in the report,
#     a partial main for NER Pokemon Recovery in 0:/gm9/out/ASR_<tid>_<ts> for NER/main, nothing in Checkpoint
import importlib.util
spec = importlib.util.spec_from_file_location("ts", os.path.join(os.path.dirname(os.path.abspath(__file__)), "test_salvage_lib.py"))
SL = importlib.util.module_from_spec(spec); spec.loader.exec_module(SL)
rng = random.Random(10)
PTID = "000400000011C500"
mm = SL.make_main(rng)
size = 0x100000
dec = bytearray(rng.randbytes(size)); dec[0x1000:0x1000+SL.E] = mm; dec[0x80000:0x80000+SL.E] = mm
badp = set(range(0x20000 // 0x800, 0x60000 // 0x800)) | {0, 1}
raw = SL.survey_raw(badp, size // 0x800, rng)
for p in badp: dec[p*0x800:(p+1)*0x800] = rng.randbytes(0x800)
t = tempfile.mkdtemp(); c = t + "/cart"; sd = t + "/sd"; os.makedirs(sd)
cart(c, bytes(dec), raw=raw, tid=PTID); open(c + "/TESTCART.txt", "w").write("Title ID     : %s\nSave Type    : CARD2\n" % PTID)
o = run(c, sd)
outs = glob.glob(f"{sd}/gm9/out/ASR_{PTID}_*/NER/main")
rep = open(glob.glob(f"{sd}/gm9/out/ASR_{PTID}_*/report.txt")[0], "rb").read().decode()
check("asr6: failure prompt explains the raw check", "Result: FAILED" in o and "is not save data" in o and "Not a software error" in o, o[-900:])
check("asr6: prompt points to the NER output", "Partial data for NER Pokemon" in o and "NER/main" in o, o[-900:])
check("asr6: partial main written outside Checkpoint", len(outs) == 1 and len(open(outs[0], "rb").read()) == SL.E and not glob.glob(f"{sd}/{CK}/*/*/main"))
got = open(outs[0], "rb").read() if outs else b""
check("asr6: partial main is right where readable", got[:0x200] == bytes(mm[:0x200]) and all(got[o] in (0, mm[o]) for o in range(0, SL.E, 13)))
check("asr6: report has survey and salvage", "--- raw survey ---" in rep and "fixed pattern" in rep and "--- salvage for NER Pokemon Recovery ---" in rep and "UNVERIFIED" in rep, rep[-1500:])
check("asr6: report CRLF", "\r\n" in rep and "\n" not in rep.replace("\r\n", ""))
shutil.rmtree(t)

# 11. asr6: a broken save with nothing usable: no NER folder, the prompt says so
t = tempfile.mkdtemp(); c = t + "/cart"; sd = t + "/sd"; os.makedirs(sd)
junk = rng.randbytes(size)
cart(c, junk, raw=junk, tid=PTID); open(c + "/TESTCART.txt", "w").write("Title ID     : %s\nSave Type    : CARD2\n" % PTID)
o = run(c, sd)
check("asr6: nothing usable -> said, nothing written", "No usable parts found" in o and not glob.glob(f"{sd}/gm9/out/*/NER"), o[-600:])
check("asr6: all-ciphertext raw -> no medium warning", "is not save data" not in o)
shutil.rmtree(t)

# ---------------------------------------------------------------------------------------------
# asr7: no .dec.sav on the cart -> raw diagnosis; SD copies of cart dumps (.dec.sav, or .sav + .3ds + -priv.bin)
# ---------------------------------------------------------------------------------------------
def run_path(c, sd, path, env=None, sel=0):
    out = subprocess.run([HOST, c, sd, path, str(sel), "0"], capture_output=True, text=True, timeout=120,
                         env=dict(os.environ, ASAN_OPTIONS="detect_leaks=0", **(env or {})))
    check("glue_host exit", out.returncode == 0, out.stderr[-300:])
    return out.stdout

def og9_raw(rng, size=0x100000, regs=(0, 3, 7)):
    pat = bytearray(0x800); pat[1] = pat[3] = 0x11
    return b"".join(rng.randbytes(0x20000) if r in regs else bytes(pat) * 64 for r in range(size // 0x20000))

CARD2_TXT = "Title ID     : %s\nProduct Code : CTR-P-ECLA\nCart ID      : 9802F8C2\nSave Type    : CARD2\n"
rng = random.Random(12)

# 12. cart without .dec.sav (GodMode9 could not set up the save crypto): report, nothing else written, no bundle by default
t = tempfile.mkdtemp(); c = t + "/cart"; sd = t + "/sd"; os.makedirs(sd)
raw = og9_raw(rng)
cart(c, b"", raw=raw, tid=PTID); os.remove(c + "/TESTCART.dec.sav"); open(c + "/TESTCART.txt", "w").write(CARD2_TXT % PTID)
before = tree_files(c)
o = run(c, sd)
reps = glob.glob(f"{sd}/gm9/out/ASR_{PTID}_*/report.txt")
rep = open(reps[0], "rb").read().decode() if reps else ""
check("nodec: asks to diagnose instead of giving up", "No decrypted save (.dec.sav)" in o and "could not set up" in o and "Only the raw save is checked" in o, o[:600])
check("nodec: report.txt in the run folder", len(reps) == 1 and reps[0].endswith("/report.txt"), str(reps))
check("nodec: report has ratios and regions", "ciphertext 37%, fixed pattern 62%" in rep and "128 KiB regions with ciphertext (of 8): 0 3 7" in rep, rep[:1500])
check("nodec: two identical reads -> chip damage explained", "two reads of the raw save: IDENTICAL" in rep and "chip damage" in rep, rep[:1500])
check("nodec: cart info copied", "Product Code : CTR-P-ECLA" in rep and "Save Type    : CARD2" in rep, rep[-2500:])
check("nodec: NCSD fields", "NCSD header (C:/TESTCART.3ds): magic ok, save crypto flags [1]=00 [3]=00 [7]=00, extra keysel 00" in rep, rep[:900])
check("nodec: raw survey and hashes", "--- raw survey ---" in rep and "fixed pattern page x320" in rep and "read 1 sha256: " + hashlib.sha256(raw).hexdigest() in rep, rep[:900])
check("nodec: prompt summary", "Ciphertext 37%, pattern 62%" in o and "128K regions with data: 0 3 7" in o and "2 reads identical: chip damage?" in o, o)
check("nodec: raw files copied automatically, no extra prompt", "rescuer?" not in o and sorted(tree_files(RUN(sd, PTID) + "/raw")) == ["TESTCART-priv.bin", "TESTCART.sav", "TESTCART.txt"] and "copied automatically" in rep, o[-600:])
check("nodec: report CRLF", "\r\n" in rep and "\n" not in rep.replace("\r\n", ""))
check("nodec: nothing written to the cart, Checkpoint or NER folders", tree_files(c) == before and not os.path.exists(f"{sd}/{CK}") and not glob.glob(f"{sd}/gm9/out/*/NER"))
check("nodec: no save content in the prompts", raw[0x800:0x810].hex() not in o)
shutil.rmtree(t)

# 13. same, flaky contacts (reads differ) and bundle requested
t = tempfile.mkdtemp(); c = t + "/cart"; sd = t + "/sd"; os.makedirs(sd)
raw = og9_raw(rng, regs=range(8))
cart(c, b"", raw=raw, tid=PTID); os.remove(c + "/TESTCART.dec.sav"); open(c + "/TESTCART.txt", "w").write(CARD2_TXT % PTID)
o = run_path(c, sd, "C:/TESTCART-priv.bin", env={"ASR_FLAKY": "1", "ASR_BUNDLE": "1"})
rep = open(glob.glob(f"{sd}/gm9/out/ASR_{PTID}_*/report.txt")[0], "rb").read().decode()
bd = glob.glob(f"{sd}/gm9/out/ASR_{PTID}_*/raw")
bf = tree_files(bd[0]) if bd else {}
check("nodec flaky: reads differ -> contact problem", "DIFFERENT (1 of 512 pages differ, first at 0x1800)" in rep and "CONTACT / COMMUNICATION" in rep and "contact problem?" in o, rep[:1500])
check("nodec bundle: .sav, -priv.bin, .txt and the 2nd read", sorted(bf) == ["TESTCART-priv.bin", "TESTCART.sav", "TESTCART.txt", "read2_TESTCART.sav"], str(sorted(bf)))
check("nodec bundle: first read stored as read", bf.get("TESTCART.sav") == raw and bf.get("read2_TESTCART.sav") != raw and len(bf.get("read2_TESTCART.sav", b"")) == len(raw))
check("nodec bundle: in the report and prompt", "raw/: " + "0:/gm9/out/ASR_" in rep and "(4 files" in rep and "Raw files copied to raw/" in o, rep[-600:])
shutil.rmtree(t)

# 14. DS cart without .dec.sav keeps the DS message; 3DS cart with unreadable header (no title ID) is diagnosed
t = tempfile.mkdtemp(); c = t + "/cart"; sd = t + "/sd"; os.makedirs(sd)
cart(c, b"", raw=b"\xFF" * 0x80000, nds=True); os.remove(c + "/TESTCART.dec.sav")
o = run(c, sd)
check("nodec: DS cart -> DS message", "DS / DSi cartridges are not covered" in o and not glob.glob(f"{sd}/gm9/out/*"), o)
shutil.rmtree(t)
t = tempfile.mkdtemp(); c = t + "/cart"; sd = t + "/sd"; os.makedirs(sd)
cart(c, b"", raw=b"\xFF" * 0x80000); os.remove(c + "/TESTCART.dec.sav"); open(c + "/TESTCART.3ds", "wb").write(b"\0" * 0x200)
o = run(c, sd)
rep = open(glob.glob(f"{sd}/gm9/out/ASR_0000000000000000_*/report.txt")[0], "rb").read().decode()
check("nodec: unreadable header -> diagnosed, header flagged", "magic MISSING" in rep and "BLANK" in rep, rep[:900])
shutil.rmtree(t)

# SD copies: synthetic "encryption" of the glue stub (key byte = priv[0] ^ 0xA5, the real crypto is tested by test_savectr.py)
def stub_enc(dec, priv): k = priv[0] ^ 0xA5; return bytes(b ^ ((k + (i >> 9)) & 0xFF) for i, b in enumerate(dec))
def dump_set(d, base, dec=None, raw=None, rom=True, priv=None, trim=False, txt=True, tid=TID):
    os.makedirs(d, exist_ok=True)
    if dec is not None: open(f"{d}/{base}.dec.sav", "wb").write(dec)
    if raw is not None: open(f"{d}/{base}.sav", "wb").write(raw)
    if priv is not None: open(f"{d}/{base}-priv.bin", "wb").write(priv)
    if rom:
        h = bytearray(0x200); h[0x100:0x104] = b"NCSD"; h[0x108:0x110] = int(tid, 16).to_bytes(8, "little")
        open(f"{d}/{base}{'.trim.3ds' if trim else '.3ds'}", "wb").write(bytes(h) + b"\0" * 0x1000)
    if txt: open(f"{d}/{base}.txt", "w").write(CARD2_TXT % tid)
PRIV2 = bytes([0x37]) + rng.randbytes(0x3F) + (0x9802F8C2).to_bytes(4, "little") + bytes(4) + b"\xFF" * 8
BASE = TID + "_v00"

# 15. stage 1: a decrypted copy on SD -> normal generic pipeline, output to Checkpoint, report says it is a copy
t = tempfile.mkdtemp(); c = t + "/nocart"; sd = t + "/sd"; os.makedirs(sd)
dump_set(f"{sd}/dumps", BASE, dec=img, txt=False)
o = run_path(c, sd, f"0:/dumps/{BASE}.dec.sav")
dirs = glob.glob(f"{sd}/{CK}/0x0FFE0 *")
got = tree_files(dirs[0] + "/advanced save recovery") if dirs else {}
rep = open(glob.glob(f"{sd}/gm9/out/ASR_{TID}_*/report.txt")[0], "rb").read().decode()
check("sd dec copy: generic pipeline, every file", got == want and "Copy of a cart save (not the cart)" in o and "Read the save copy (read-only)" in o, o[:500])
check("sd dec copy: report", "copy of a cartridge save on the SD card" in rep and "used as-is" in rep and "(from the file name)" in rep, rep[:900])
check("sd dec copy: no key setup, nothing else written next to it", "KEYSETUP" not in o and sorted(os.listdir(f"{sd}/dumps")) == sorted([BASE + ".dec.sav", BASE + ".3ds"]))
shutil.rmtree(t)

# 16. stage 2: encrypted .sav + .trim.3ds + -priv.bin on SD -> decrypted next to it, generic pipeline, cart keys restored
t = tempfile.mkdtemp(); c = t + "/nocart"; sd = t + "/sd"; os.makedirs(sd)
dump_set(f"{sd}/dumps", BASE, raw=stub_enc(img, PRIV2), priv=PRIV2, trim=True)
o = run_path(c, sd, f"0:/dumps/{BASE}.sav")
dirs = glob.glob(f"{sd}/{CK}/0x0FFE0 *")
got = tree_files(dirs[0] + "/advanced save recovery") if dirs else {}
rep = open(glob.glob(f"{sd}/gm9/out/ASR_{TID}_*/report.txt")[0], "rb").read().decode()
check("sd enc copy: the one confirmation says it decrypts, and where the output goes", "Encrypted copy: decrypt it with the" in o and f"0:/gm9/out/ASR_{TID}_" in o and NPROMPTS(o) == 2, o[:600])
check("sd enc copy: key from the dump, then cart keys restored", "KEYSETUP-FROM-DUMP" in o and o.index("KEYSETUP-FROM-DUMP") < o.index("REFRESH-CART-CRYPTO"))
check("sd enc copy: decrypted image written into the run folder, not next to the .sav", open(RUN(sd) + f"/{BASE}.dec.sav", "rb").read() == img and not os.path.exists(f"{sd}/dumps/{BASE}.dec.sav"))
check("sd enc copy: generic pipeline, every file", got == want, "%d vs %d" % (len(got), len(want)))
check("sd enc copy: report says the key came from the file header", "save key: built from the FILE header of 0:/dumps/" + BASE + ".trim.3ds" in rep and "not from a cart" in rep, rep[:1200])
shutil.rmtree(t)

# 17. stage 2 without .3ds: says what is needed, raw diagnosis of the copy, nothing decrypted
t = tempfile.mkdtemp(); c = t + "/nocart"; sd = t + "/sd"; os.makedirs(sd)
raw = og9_raw(rng)
dump_set(f"{sd}/dumps", BASE, raw=raw, priv=PRIV2, rom=False)
o = run_path(c, sd, f"0:/dumps/{BASE}.sav")
reps = glob.glob(f"{sd}/gm9/out/ASR_{TID}_*/report.txt")
rep = open(reps[0], "rb").read().decode() if reps else ""
check("sd enc copy w/o .3ds: explains what is needed", "SAME game version" in o and "-priv.bin of THIS cart" in o and ".trim.3ds" in o, o[:700])
check("sd enc copy w/o .3ds: one-read diagnosis report", len(reps) == 1 and "not done (file copy)" in rep and "NCSD header: not available (no .3ds)" in rep and "(of 8): 0 3 7" in rep, rep[:1200])
check("sd enc copy w/o .3ds: no bundle offer, nothing decrypted, no Checkpoint", "rescuer?" not in o and "KEYSETUP" not in o and not os.path.exists(f"{sd}/dumps/{BASE}.dec.sav") and not os.path.exists(f"{sd}/{CK}"))
shutil.rmtree(t)

# 18. stage 2 with a wrong key (another cart's -priv.bin) / a non-CARD2 cart / a broken header: no .dec.sav, diagnosis
for nm, pv, hdr_bad, want_msg in (("other cart's -priv.bin", bytes([0x99]) + PRIV2[1:], False, "no DISA"),
                                  ("non-CARD2", PRIV2[:0x40] + (0x9000FEC2).to_bytes(4, "little") + PRIV2[0x44:], False, "not a CARD2 cart"),
                                  ("key setup fails", PRIV2, True, "could not be set up")):
    t = tempfile.mkdtemp(); c = t + "/nocart"; sd = t + "/sd"; os.makedirs(sd)
    dump_set(f"{sd}/dumps", BASE, raw=stub_enc(img, PRIV2), priv=pv)
    if hdr_bad:
        h = bytearray(open(f"{sd}/dumps/{BASE}.3ds", "rb").read()); h[0x1FF] = 0xEE; open(f"{sd}/dumps/{BASE}.3ds", "wb").write(h)
    o = run_path(c, sd, f"0:/dumps/{BASE}.sav")
    reps = glob.glob(f"{sd}/gm9/out/ASR_{TID}_*/report.txt")
    check("sd enc copy, %s: diagnosis with the reason" % nm, want_msg in o and len(reps) == 1 and want_msg in open(reps[0], "rb").read().decode(), o[:700])
    check("sd enc copy, %s: no .dec.sav, no Checkpoint, cart keys restored" % nm, not os.path.exists(f"{sd}/dumps/{BASE}.dec.sav") and not os.path.exists(f"{sd}/{CK}") and "REFRESH-CART-CRYPTO" in o)
    shutil.rmtree(t)

# 19. stage 1 on the Pokemon path: broken save -> salvage uses the sibling raw .sav for the raw survey
t = tempfile.mkdtemp(); c = t + "/nocart"; sd = t + "/sd"; os.makedirs(sd)
mm = SL.make_main(rng); dec = bytearray(rng.randbytes(size)); dec[0x1000:0x1000+SL.E] = mm
badp = set(range(0x20000 // 0x800, 0x60000 // 0x800)) | {0, 1}
raw = SL.survey_raw(badp, size // 0x800, rng)
PB = PTID + "_v02"
dump_set(f"{sd}/x", PB, dec=bytes(dec), raw=raw, tid=PTID)
o = run_path(c, sd, f"0:/x/{PB}.sav")
rep = open(glob.glob(f"{sd}/gm9/out/ASR_{PTID}_*/report.txt")[0], "rb").read().decode()
check("sd dec copy, Pokemon: dedicated path, .dec.sav next to the .sav used", "Game: Pok" in o and "Read the save copy (read-only)" in o and "KEYSETUP" not in o, o[:500])
check("sd dec copy, Pokemon: raw survey from the sibling .sav, NER output", "--- raw survey ---" in rep and "fixed pattern" in rep and glob.glob(f"{sd}/gm9/out/ASR_{PTID}_*/NER/main"), rep[-1500:])
shutil.rmtree(t)


# ---------------------------------------------------------------------------------------------
# asr8: one confirmation + one result screen, one run folder per run (report.txt with 5 sections in order),
#       preflight on every input with raw data, nothing written next to the sources or to the cart
# ---------------------------------------------------------------------------------------------
def layout(sd, tid=TID):
    d = RUN(sd, tid)
    return sorted(tree_files(d)) if os.path.isdir(d) else []
def case_ok(nm, o, sd, tid, want_layout, ck, src_before=None, src_dir=None, prompts=2):
    r = REP(sd, tid)
    check(nm + ": run folder layout", layout(sd, tid) == sorted(want_layout), str(layout(sd, tid)))
    check(nm + ": report sections 1-5 in order, CRLF", SECTIONS_OK(r) and "\r\n" in r and "\n" not in r.replace("\r\n", ""), r[:300])
    check(nm + ": prompt count %d" % prompts, NPROMPTS(o) == prompts, str(NPROMPTS(o)) + o[:1500])
    check(nm + ": Checkpoint %s" % ("written" if ck else "untouched"), os.path.exists(f"{sd}/{CK}") == ck)
    check(nm + ": nothing written to the cart / A: / B:", "WRITE-VIOLATION" not in o)
    if src_dir is not None: check(nm + ": nothing written next to the source files", tree_files(src_dir) == src_before, str(sorted(set(tree_files(src_dir)) ^ set(src_before))))
    gm = sorted(os.listdir(f"{sd}/gm9/out")) if os.path.isdir(f"{sd}/gm9/out") else []
    check(nm + ": only the run folder in 0:/gm9/out", len(gm) == 1 and gm[0].startswith("ASR_" + tid + "_"), str(gm))
    return r

# cart success (generic), diag image default No
t = tempfile.mkdtemp(); c = t + "/cart"; sd = t + "/sd"; os.makedirs(sd)
cart(c, img, raw=rnd(len(img), 71)); open(c + "/TESTCART.txt", "w").write(CARD2_TXT % TID); bc = tree_files(c)
o = run(c, sd)
r = case_ok("asr8 cart success", o, sd, TID, ["report.txt"], True, bc, c)
check("asr8 cart success: preflight with two reads, raw read OK", "cartridge: always read twice" in r and "two reads of the raw save: IDENTICAL" in r and "raw read looks intact" in r and "Raw read check: OK" in o, r[:2500])
check("asr8 cart success: key source is GodMode9's cart crypto", "key source: GodMode9's own cart save crypto" in r and "KEYSETUP" not in o and "REFRESH" not in o)
check("asr8 cart success: confirmation names folder + Checkpoint", "Output folder:" in o and "Verified result: Checkpoint folder." in o)
check("asr8 cart success: outputs section lists Checkpoint and default-No image", "Checkpoint output folder" in r and "decrypted image (diagnostics): not saved (default)" in r)
# real CARD2 cart (build 36, Alpha Sapphire): never-written areas read back as all 0xFF and the end of a written area as
# ciphertext followed by 0xFF; this is normal and must not be reported as chip damage
t2 = tempfile.mkdtemp(); c2 = t2 + "/cart"; sd2 = t2 + "/sd"; os.makedirs(sd2)
rw = bytearray(rnd(len(img), 72))
for a, b in ((0x800, 0x1000), (0x1800, 0x2000), (0x7C000, 0x81000), (0xFB000, 0x100000)): rw[a:b] = b"\xff" * (b - a)
rw[0x1000 + 0x100:0x1800] = b"\xff" * (0x700)   # partly written page: 0x100 bytes of ciphertext, then 0xFF
cart(c2, img, raw=bytes(rw)); open(c2 + "/TESTCART.txt", "w").write(CARD2_TXT % TID)
o2 = run(c2, sd2); r2 = REP(sd2)
check("asr8 cart with never-written 0xFF areas: raw read OK, no chip damage", "raw read looks intact" in r2 and "(chip damage)" not in r2 and "Raw read check: OK" in o2 and "chip damage?" not in o2, r2[:2500])
check("asr8 cart with never-written 0xFF areas: survey names them", "all 0xFF (never written: normal)" in r2 and "ciphertext, then 0xFF (end of written data: normal)" in r2 and "suspect 0 (0%)" in r2, r2[:3000])
shutil.rmtree(t2)
o = run(c, sd, sel=3)
check("asr8 cancel at the Checkpoint clash: report still written, cancel noted", "Cancelled: nothing was written" in o and "Checkpoint: cancelled" in REP(sd) and NPROMPTS(o) == 3, o[-500:])
shutil.rmtree(t)
# cart success with the diagnostic image chosen on the result screen
t = tempfile.mkdtemp(); c = t + "/cart"; sd = t + "/sd"; os.makedirs(sd)
cart(c, img, raw=img); open(c + "/TESTCART.txt", "w").write(CARD2_TXT % TID); bc = tree_files(c)
o = run(c, sd, diag=1)
case_ok("asr8 cart success + diag", o, sd, TID, ["report.txt", "TESTCART.dec.sav"], True, bc, c)
check("asr8 diag image = the decrypted image", open(RUN(sd) + "/TESTCART.dec.sav", "rb").read() == img)
shutil.rmtree(t)
# cancel at the confirmation: nothing at all
t = tempfile.mkdtemp(); c = t + "/cart"; sd = t + "/sd"; os.makedirs(sd)
cart(c, img, raw=img)
out = subprocess.run([HOST, c, sd, "C:/TESTCART.sav", "0", "0"], capture_output=True, text=True, timeout=120, env=dict(os.environ, ASAN_OPTIONS="detect_leaks=0", ASR_NO="Continue?"))
check("asr8 cancel at the confirmation: nothing written", out.returncode == 0 and not os.listdir(sd) and NPROMPTS(out.stdout) == 1, out.stdout[-300:])
shutil.rmtree(t)

# cart without .dec.sav: preflight only, raw/ copied automatically
t = tempfile.mkdtemp(); c = t + "/cart"; sd = t + "/sd"; os.makedirs(sd)
cart(c, b"", raw=og9_raw(rng), tid=PTID); os.remove(c + "/TESTCART.dec.sav"); open(c + "/TESTCART.txt", "w").write(CARD2_TXT % PTID); bc = tree_files(c)
o = run(c, sd)
r = case_ok("asr8 cart no .dec.sav", o, sd, PTID, ["report.txt", "raw/TESTCART.sav", "raw/TESTCART-priv.bin", "raw/TESTCART.txt"], False, bc, c)
check("asr8 cart no .dec.sav: decrypt stage says why, no recovery", "NOT DECRYPTED: GodMode9 could not set up the cart save crypto" in r and "not attempted: no decrypted save image" in r)
check("asr8 cart no .dec.sav: raw copy equals the cart read", open(RUN(sd, PTID) + "/raw/TESTCART.sav", "rb").read() == open(c + "/TESTCART.sav", "rb").read())
shutil.rmtree(t)

# SD decrypted copy (no sibling .sav): preflight not applicable
t = tempfile.mkdtemp(); c = t + "/nocart"; sd = t + "/sd"; os.makedirs(sd)
dump_set(f"{sd}/dumps", BASE, dec=img, txt=False); bs = tree_files(f"{sd}/dumps")
o = run_path(c, sd, f"0:/dumps/{BASE}.dec.sav")
r = case_ok("asr8 SD dec copy", o, sd, TID, ["report.txt"], True, bs, f"{sd}/dumps")
check("asr8 SD dec copy: preflight not applicable", "preflight: not applicable (already decrypted" in r and "Raw read check" not in o)
shutil.rmtree(t)

# SD title save: preflight not applicable
t = tempfile.mkdtemp(); A = t + "/A"; sd = t + "/sd"; os.makedirs(sd)
mkdrive(A, LO, dimg); ba = snap(A)
o = run_sd(sd, "A:/title/00040000/00abcd00/data/00000001.sav", a=A)
r = case_ok("asr8 SD title save", o, sd, "00040000%08X" % LO, ["report.txt"], True, ba, A)
check("asr8 SD title save: preflight not applicable", "preflight: not applicable (already decrypted" in r)
shutil.rmtree(t)

# SD encrypted copy, success: .dec.sav into the run folder, and it can be fed back in
t = tempfile.mkdtemp(); c = t + "/nocart"; sd = t + "/sd"; os.makedirs(sd)
dump_set(f"{sd}/dumps", BASE, raw=stub_enc(img, PRIV2), priv=PRIV2); bs = tree_files(f"{sd}/dumps")
o = run_path(c, sd, f"0:/dumps/{BASE}.sav")
r = case_ok("asr8 SD enc copy", o, sd, TID, ["report.txt", BASE + ".dec.sav"], True, bs, f"{sd}/dumps")
check("asr8 SD enc copy: one-read preflight, report notes the rerun", "file copy: one read" in r and "select it in GodMode9 to rerun" in r and "Raw read check: " in o, r[-1200:])
rd = RUN(sd); rel = "0:/" + os.path.relpath(rd, sd) + "/" + BASE + ".dec.sav"
check("asr8 SD enc copy: the .dec.sav in the run folder is a menu candidate", cand(rel), rel)
shutil.rmtree(f"{sd}/{CK}")
o = run_path(c, sd, rel)
check("asr8 rerun from the run folder's .dec.sav", "used as-is: " + rel in REP(sd) and "KEYSETUP" not in o and os.path.isdir(glob.glob(f"{sd}/{CK}/0x0FFE0 *")[0] + "/advanced save recovery"), o[-600:])
shutil.rmtree(t)

# SD encrypted copy, files missing (no .3ds): preflight only, raw/ copied
t = tempfile.mkdtemp(); c = t + "/nocart"; sd = t + "/sd"; os.makedirs(sd)
dump_set(f"{sd}/dumps", BASE, raw=og9_raw(rng), priv=PRIV2, rom=False); bs = tree_files(f"{sd}/dumps")
o = run_path(c, sd, f"0:/dumps/{BASE}.sav")
r = case_ok("asr8 SD enc copy, files missing", o, sd, TID, ["report.txt", "raw/" + BASE + ".sav", "raw/" + BASE + "-priv.bin", "raw/" + BASE + ".txt"], False, bs, f"{sd}/dumps")
check("asr8 SD enc copy, files missing: why in the report", "NOT DECRYPTED: encrypted cart save copy" in r and "SAME game version" in r)
shutil.rmtree(t)

# Pokemon salvage: NER/main in the run folder
mm = SL.make_main(rng); dec = bytearray(rng.randbytes(size)); dec[0x1000:0x1000+SL.E] = mm; dec[0x80000:0x80000+SL.E] = mm
badp = set(range(0x20000 // 0x800, 0x60000 // 0x800)) | {0, 1}
raw = SL.survey_raw(badp, size // 0x800, rng)
for p_ in badp: dec[p_*0x800:(p_+1)*0x800] = rng.randbytes(0x800)
t = tempfile.mkdtemp(); c = t + "/cart"; sd = t + "/sd"; os.makedirs(sd)
cart(c, bytes(dec), raw=raw, tid=PTID); open(c + "/TESTCART.txt", "w").write(CARD2_TXT % PTID); bc = tree_files(c)
o = run(c, sd)
r = case_ok("asr8 Pokemon salvage", o, sd, PTID, ["report.txt", "NER/main"], False, bc, c)
check("asr8 Pokemon salvage: preflight verdict on a decryptable cart", "--- raw read check (preflight) ---" in r and "chip damage" in r and "NER: written" in r, r[:3000])
shutil.rmtree(t)

# generic failure with partial files: the data blocks of every file broken in both copies (the blocks shared with the
# file system metadata stay intact, so the file list can still be read) -> files_UNVERIFIED/, not Checkpoint
TG = {"a": {"big1.bin": rnd(0x9000, 61)}, "b": {"c": {"big2.bin": rnd(0xB000, 62)}}}
wantg = flat(TG)
l4g, _, metag = build_save_fs(TG, total=0x7E000)
imgg, infog = build_image([Part(l4g, None)]); bg = bytearray(imgg)
keep = set(l4_dpfs_blocks(infog, 0, 0, metag["data_off"]))
for key in ("dirtab", "filetab"):
    for b_ in metag["alloc"][key]: keep.update(l4_dpfs_blocks(infog, 0, metag["data_off"] + b_ * metag["data_bs"], metag["data_bs"]))
blk = set()
for pth, fi in metag["fidx"].items():
    for b_ in metag["alloc"].get(("f", fi), []):
        blk.update(l4_dpfs_blocks(infog, 0, metag["data_off"] + b_ * metag["data_bs"], metag["data_bs"]))
for j in sorted(blk - keep):
    for cpy in (0, 1):
        o_ = l3_phys(infog, 0, j, cpy)
        for k in range(0, 0x1000, 5): bg[o_ + k] ^= 0x6B
t = tempfile.mkdtemp(); c = t + "/cart"; sd = t + "/sd"; os.makedirs(sd)
cart(c, bytes(bg)); bc = tree_files(c)
o = run(c, sd)
lay = layout(sd)
r = REP(sd)
check("asr8 generic failure: files_UNVERIFIED keeps the directory structure", "report.txt" in lay and "files_UNVERIFIED/b/c/big2.bin" in lay and "files_UNVERIFIED/a/big1.bin" in lay and all(x == "report.txt" or x.startswith("files_UNVERIFIED") for x in lay), str(lay))
check("asr8 generic failure: same file set as the save", sorted(x[len("files_UNVERIFIED/"):] for x in lay if x.startswith("files_UNVERIFIED/")) == sorted(wantg), str(lay))
case_ok("asr8 generic failure", o, sd, TID, lay, False, bc, c)
check("asr8 generic failure: report marks every file UNVERIFIED, result FAILED", "FAILED (not a single file hash-verified)" in r and r.count("  UNVERIFIED") >= 2 and "  VERIFIED   " not in r and "files_UNVERIFIED/: " in r, r[-2500:])
check("asr8 generic failure: result screen", "Result: FAILED" in o and "files_UNVERIFIED/" in o and "Nothing was written to Checkpoint" in o, o[-800:])
shutil.rmtree(t)
# generic failure, nothing extractable
t = tempfile.mkdtemp(); c = t + "/cart"; sd = t + "/sd"; os.makedirs(sd)
cart(c, rnd(0x20000, 5), raw=rnd(0x22000, 6)); o = run(c, sd)
r = case_ok("asr8 generic nothing extractable", o, sd, TID, ["report.txt"], False)
check("asr8 generic nothing extractable: said", "files_UNVERIFIED/: nothing extractable" in r and "Nothing could be extracted" in o)
shutil.rmtree(t)

# menu entries for SD copies
good2 = ["0:/" + BASE + ".dec.sav", "0:/gm9/out/" + BASE + ".sav", "0:/x/000400000011c500_V02.SAV", "1:/" + BASE + ".dec.sav"]
bad2 = ["0:/" + BASE + "-priv.bin", "0:/" + BASE + ".3ds", "0:/" + BASE + ".txt", "0:/" + BASE + ".trim.3ds", "0:/TESTCART.dec.sav",
        "0:/gm9/out/ASR_" + TID + "_20261214_123456.dec.sav", "0:/x/read2_" + BASE + ".sav", "0:/x/" + BASE + "_read2.sav", "0:/main", "0:/x/00000001.sav"]
check("menu entry shown on SD dump copies", all(cand(x) for x in good2), str([x for x in good2 if not cand(x)]))
check("menu entry hidden on other SD files", not any(cand(x) for x in bad2), str([x for x in bad2 if cand(x)]))

print("glue tests: %d checks passed, %d failed" % (NPASS, len(FAILS)))
sys.exit(1 if FAILS else 0)
