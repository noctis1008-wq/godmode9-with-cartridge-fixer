// Advanced Save Recovery (ASR) core - see asrcore.h
// C port of oras_gm9_save_tool.py (normal extraction + salvage mode).
// License: GPLv2 (same as GodMode9).
#include "asrcore.h"
#include <string.h>
#include <strings.h>
#include <stdlib.h>
#include <stdio.h>
#include <stdarg.h>

typedef uint8_t  U8;
typedef uint32_t U32;
typedef uint64_t U64;

// ---------------------------------------------------------------------------
// helpers
// ---------------------------------------------------------------------------
typedef struct { const U8* p; U64 n; } Sl;

static Sl sub(Sl s, U64 off, U64 len) {
    Sl r;
    if (off >= s.n) { r.p = s.p; r.n = 0; return r; }
    U64 m = s.n - off;
    if (len < m) m = len;
    r.p = s.p + off; r.n = m;
    return r;
}

static U32 rd32(Sl s, U64 off, int* err) {
    if (off > s.n || s.n - off < 4) { *err = 1; return 0; }
    const U8* p = s.p + off;
    return (U32) p[0] | ((U32) p[1] << 8) | ((U32) p[2] << 16) | ((U32) p[3] << 24);
}

static U64 rd64(Sl s, U64 off, int* err) {
    U64 lo = rd32(s, off, err);
    U64 hi = rd32(s, off + 4, err);
    return lo | (hi << 32);
}

static void lg(AsrResult* r, const char* fmt, ...) {
    size_t len = strlen(r->log);
    if (len + 1 >= sizeof(r->log)) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(r->log + len, sizeof(r->log) - len, fmt, ap);
    va_end(ap);
}

static void prog(AsrProgressFn f, const char* m) { if (f) f(m); }

static U8* g_scratch = NULL;
static U64 g_scratch_size = 0;
static U8* scratch(U64 size) {
    if (size > g_scratch_size) {
        U8* n = (U8*) realloc(g_scratch, size);
        if (!n) return NULL;
        g_scratch = n; g_scratch_size = size;
    }
    return g_scratch;
}

static void sha_sl(U8 out[32], Sl s) { asr_sha256(out, s.p, (U32) s.n); }

static int is_zero(const U8* p, U64 n) { for (U64 i = 0; i < n; i++) if (p[i]) return 0; return 1; }

// CRC16-CCITT (poly 0x1021, init 0xFFFF, no reflection) == python binascii.crc_hqx(data, 0xFFFF)
static uint16_t crc_tab[256];
static int crc_tab_ok = 0;
static uint16_t crc16_ccitt(const U8* p, U64 n) {
    if (!crc_tab_ok) {
        for (U32 i = 0; i < 256; i++) {
            uint16_t c = (uint16_t) (i << 8);
            for (int k = 0; k < 8; k++) c = (c & 0x8000) ? (uint16_t) ((c << 1) ^ 0x1021) : (uint16_t) (c << 1);
            crc_tab[i] = c;
        }
        crc_tab_ok = 1;
    }
    uint16_t c = 0xFFFF;
    for (U64 i = 0; i < n; i++) c = (uint16_t) ((c << 8) ^ crc_tab[((c >> 8) ^ p[i]) & 0xFF]);
    return c;
}

// Gen7 (SM/USUM): CRC16 reflected poly 0xA001, init 0xFFFF, final invert == PKHeX CRC16Invert
// (== python crc16_arc_inv in the PC tool)
static uint16_t crc7_tab[256];
static int crc7_tab_ok = 0;
static uint16_t crc16_gen7(const U8* p, U64 n) {
    if (!crc7_tab_ok) {
        for (U32 i = 0; i < 256; i++) {
            uint16_t c = (uint16_t) i;
            for (int k = 0; k < 8; k++) c = (c & 1) ? (uint16_t) ((c >> 1) ^ 0xA001) : (uint16_t) (c >> 1);
            crc7_tab[i] = c;
        }
        crc7_tab_ok = 1;
    }
    uint16_t c = 0xFFFF;
    for (U64 i = 0; i < n; i++) c = (uint16_t) ((c >> 8) ^ crc7_tab[(c ^ p[i]) & 0xFF]);
    return (uint16_t) ~c;
}

// Gen7 signature block (MemeCrypto, block 36 in SM and USUM): the game writes the signature at
// +0x100..+0x180 of that block AFTER computing the block CRC, so the CRC is checked with those
// 0x80 bytes treated as zero (same as PKHeX ClearMemeCrypto on load).
#define GEN7_SIG_BLOCK 36
#define GEN7_SIG_OFF   0x100
#define GEN7_SIG_LEN   0x80

static int is_gen7_len(U32 len) { return len == 0x6BE00 || len == 0x6CC00; }

// CRC of one game block, choosing the CRC variant by main size
static uint16_t block_crc_buf(U32 mlen, U32 bid, const U8* seg, U32 ln) {
    if (!is_gen7_len(mlen)) return crc16_ccitt(seg, ln);
    if (bid == GEN7_SIG_BLOCK && ln >= GEN7_SIG_OFF + GEN7_SIG_LEN) {
        U8* t = (U8*) malloc(ln);
        if (!t) return (uint16_t) 0x5A5A; // allocation failure
        memcpy(t, seg, ln);
        memset(t + GEN7_SIG_OFF, 0, GEN7_SIG_LEN);
        uint16_t c = crc16_gen7(t, ln);
        free(t);
        return c;
    }
    return crc16_gen7(seg, ln);
}

static uint16_t block_crc(const U8* m, U32 mlen, U32 bid, U32 off, U32 ln) {
    return block_crc_buf(mlen, bid, m + off, ln);
}

// combinations (same order as python itertools.combinations)
static int comb_first(int* idx, int k, int m) { if (k > m) return 0; for (int i = 0; i < k; i++) idx[i] = i; return 1; }
static int comb_next(int* idx, int k, int m) {
    int i = k - 1;
    while (i >= 0 && idx[i] == m - k + i) i--;
    if (i < 0) return 0;
    idx[i]++;
    for (int j = i + 1; j < k; j++) idx[j] = idx[j - 1] + 1;
    return 1;
}

// ---------------------------------------------------------------------------
// titles
// ---------------------------------------------------------------------------
const char* asr_game_name(uint64_t tid) {
    switch (tid) {
        case ASR_TID_X:  return "Pokemon X";
        case ASR_TID_Y:  return "Pokemon Y";
        case ASR_TID_OR: return "Pokemon Omega Ruby";
        case ASR_TID_AS: return "Pokemon Alpha Sapphire";
        case ASR_TID_SUN:  return "Pokemon Sun";
        case ASR_TID_MOON: return "Pokemon Moon";
        case ASR_TID_US:   return "Pokemon Ultra Sun";
        case ASR_TID_UM:   return "Pokemon Ultra Moon";
        default: return NULL;
    }
}

uint32_t asr_main_size_for(uint64_t tid) {
    switch (tid) {
        case ASR_TID_X: case ASR_TID_Y: return 0x65600;
        case ASR_TID_OR: case ASR_TID_AS: return 0x76000;
        case ASR_TID_SUN: case ASR_TID_MOON: return 0x6BE00;
        case ASR_TID_US: case ASR_TID_UM: return 0x6CC00;
        default: return 0;
    }
}

const char* asr_verdict_str(AsrVerdict v) {
    switch (v) {
        case ASR_V_FULL: return "FULLY VERIFIED";
        case ASR_V_PARTIAL: return "PARTIALLY UNVERIFIED";
        case ASR_V_BADBLOCKS: return "UNRECOVERABLE BLOCKS";
        default: return "FAILED";
    }
}

// ---------------------------------------------------------------------------
// DIFI / DPFS / IVFC
// ---------------------------------------------------------------------------
typedef struct { U64 o, s; U32 g; } Lv;
typedef struct {
    Lv lv[4];   // IVFC levels (offset, size, log2 block size)
    Lv dl[3];   // DPFS levels
    Sl master;  // master hash
    int ext_l4;
    int l1sel;
    U64 ext_l4_off;
} Geo;

#define MAX_LEVEL_SIZE 0x4000000ULL
#define MAX_OFFSET     0x1000000000000ULL

static int parse_difi(Sl desc, Geo* g, int mask_l1sel) {
    int e = 0;
    if (desc.n < 0x44 || memcmp(desc.p, "DIFI", 4) != 0) return 0;
    U64 ivfc_o = rd64(desc, 0x08, &e), ivfc_s = rd64(desc, 0x10, &e);
    U64 dpfs_o = rd64(desc, 0x18, &e), dpfs_s = rd64(desc, 0x20, &e);
    U64 hash_o = rd64(desc, 0x28, &e), hash_s = rd64(desc, 0x30, &e);
    g->ext_l4 = desc.p[0x38] != 0;
    g->l1sel = mask_l1sel ? (desc.p[0x39] & 1) : desc.p[0x39];
    g->ext_l4_off = rd64(desc, 0x3C, &e);
    Sl ivfc = sub(desc, ivfc_o, ivfc_s), dpfs = sub(desc, dpfs_o, dpfs_s);
    if (ivfc.n < 4 || memcmp(ivfc.p, "IVFC", 4) != 0) return 0;
    if (dpfs.n < 4 || memcmp(dpfs.p, "DPFS", 4) != 0) return 0;
    for (int i = 0; i < 4; i++) {
        g->lv[i].o = rd64(ivfc, 0x10 + 0x18 * i, &e);
        g->lv[i].s = rd64(ivfc, 0x18 + 0x18 * i, &e);
        g->lv[i].g = rd32(ivfc, 0x20 + 0x18 * i, &e);
    }
    for (int i = 0; i < 3; i++) {
        g->dl[i].o = rd64(dpfs, 0x08 + 0x18 * i, &e);
        g->dl[i].s = rd64(dpfs, 0x10 + 0x18 * i, &e);
        g->dl[i].g = rd32(dpfs, 0x18 + 0x18 * i, &e);
    }
    if (e) return 0;
    // C-only sanity guard against absurd geometry (python would just run forever)
    // (offsets may be garbage: slices are clamped like python; only sizes / block sizes that would
    //  make python allocate or loop astronomically are rejected)
    for (int i = 0; i < 4; i++)
        if (g->lv[i].g > 24 || g->lv[i].s > MAX_LEVEL_SIZE || g->lv[i].o > MAX_OFFSET) return 0;
    for (int i = 0; i < 3; i++)
        if (g->dl[i].s > MAX_LEVEL_SIZE || g->dl[i].o > MAX_OFFSET) return 0;
    // 2^40 > any accepted size: same effect as python's (arbitrary precision) huge block size
    if (g->dl[1].g > 40) g->dl[1].g = 40;
    if (g->dl[2].g > 40) g->dl[2].g = 40;
    if (g->ext_l4_off > MAX_OFFSET) g->ext_l4_off = MAX_OFFSET;
    g->master = sub(desc, hash_o, hash_s);
    return 1;
}

typedef struct {
    Sl part;
    Geo g;
    Sl L1c[2], L2c[2], L3c[2];
    U64 s2, s3, bs3;
    U32 g2, g3, nb3;
    int full; // both L3 copies complete -> assembled offsets are positional
    U8* l2buf;
} Part;

static int part_init(Part* P, Sl img, U64 p_off, U64 p_sz, const Geo* g) {
    memset(P, 0, sizeof(Part));
    P->part = sub(img, p_off, p_sz);
    P->g = *g;
    for (int c = 0; c < 2; c++) {
        P->L1c[c] = sub(P->part, g->dl[0].o + c * g->dl[0].s, g->dl[0].s);
        P->L2c[c] = sub(P->part, g->dl[1].o + c * g->dl[1].s, g->dl[1].s);
        P->L3c[c] = sub(P->part, g->dl[2].o + c * g->dl[2].s, g->dl[2].s);
    }
    P->s2 = g->dl[1].s; P->g2 = g->dl[1].g;
    P->s3 = g->dl[2].s; P->g3 = g->dl[2].g;
    P->bs3 = 1ULL << P->g3;
    P->nb3 = (U32) ((P->s3 + P->bs3 - 1) / P->bs3);
    P->full = (P->L3c[0].n == P->s3) && (P->L3c[1].n == P->s3);
    P->l2buf = (U8*) malloc(P->s2 ? P->s2 : 1);
    return P->l2buf != NULL;
}

static void part_free(Part* P) { free(P->l2buf); P->l2buf = NULL; }

static int bitsafe(Sl buf, U64 idx) {
    U64 w = (idx / 32) * 4;
    if (w + 4 > buf.n) return 0;
    U32 v = (U32) buf.p[w] | ((U32) buf.p[w+1] << 8) | ((U32) buf.p[w+2] << 16) | ((U32) buf.p[w+3] << 24);
    return (v >> (31 - (idx % 32))) & 1;
}

// DPFS bitmaps -> per-L3-block copy selection
static void selection(Part* P, int l1sel, int l1copy, int l2copy, U8* sel) {
    Sl L1 = P->L1c[(l1copy < 0) ? (l1sel & 1) : l1copy];
    U64 bs2 = 1ULL << P->g2, pos = 0;
    for (U64 i = 0; i < P->s2; i += bs2) {
        int c = (l2copy < 0) ? bitsafe(L1, i >> P->g2) : l2copy;
        Sl x = sub(P->L2c[c], i, bs2);
        memcpy(P->l2buf + pos, x.p, x.n);
        pos += x.n;
    }
    Sl L2 = { P->l2buf, pos };
    for (U32 j = 0; j < P->nb3; j++) sel[j] = (U8) bitsafe(L2, j);
}

static U64 assemble(const Part* P, const U8* sel, U8* out) {
    U64 pos = 0;
    for (U32 j = 0; j < P->nb3; j++) {
        Sl x = sub(P->L3c[sel[j] & 1], (U64) j * P->bs3, P->bs3);
        memcpy(out + pos, x.p, x.n);
        pos += x.n;
    }
    return pos;
}

static Sl level_bytes(const Part* P, Sl L3, int i) {
    if (i == 3 && P->g.ext_l4) return sub(P->part, P->g.ext_l4_off, P->g.lv[3].s);
    return sub(L3, P->g.lv[i].o, P->g.lv[i].s);
}

enum { H_OK = 0, H_NG = 1, H_ZERO = 2 };

static int hash_status(Sl data, U64 b, U64 bs, Sl parent) {
    Sl exp = sub(parent, b * 32, 32);
    if (exp.n < 32) return H_NG;
    if (is_zero(exp.p, 32)) return H_ZERO;
    Sl blk = sub(data, b * bs, bs);
    U8 h[32];
    if (blk.n == bs) {
        sha_sl(h, blk);
    } else {
        U8* t = scratch(bs);
        if (!t) return H_NG;
        memset(t, 0, bs);
        memcpy(t, blk.p, blk.n);
        asr_sha256(h, t, (U32) bs);
    }
    return memcmp(h, exp.p, 32) == 0 ? H_OK : H_NG;
}

typedef struct { U32 blocks, ok, ng, zero, skip; } IvRes;

static void ivfc_eval(const Part* P, const U8* sel, Sl master, int has_master, U8* L3buf, IvRes res[4]) {
    U64 n = assemble(P, sel, L3buf);
    Sl L3 = { L3buf, n };
    Sl parent = master;
    int hp = has_master;
    for (int i = 0; i < 4; i++) {
        U64 bs = 1ULL << P->g.lv[i].g;
        Sl data = level_bytes(P, L3, i);
        U32 nb = (U32) ((P->g.lv[i].s + bs - 1) / bs);
        memset(&res[i], 0, sizeof(IvRes));
        res[i].blocks = nb;
        for (U32 b = 0; b < nb; b++) {
            if (!hp) { res[i].skip++; continue; }
            int st = hash_status(data, b, bs, parent);
            if (st == H_OK) res[i].ok++; else if (st == H_NG) res[i].ng++; else res[i].zero++;
        }
        parent = data;
        hp = 1;
    }
}

// ---------------------------------------------------------------------------
// SAVE filesystem
// ---------------------------------------------------------------------------
typedef struct {
    Sl l4, fat, data;
    U32 data_bs, fat_n;
    U64 data_off;
    U32 main_first_block;
    U64 main_size;
} Fs;

#define MAX_CHAIN (1u << 20)

// returns malloc'd block list; NULL on error
static U32* fs_chain(const Fs* fs, U64 start_block, U32* count) {
    U32 cap = 64, n_out = 0;
    U32* out = (U32*) malloc(cap * sizeof(U32));
    if (!out) return NULL;
    U64 n = start_block + 1;
    U64 seen = 0;
    int e = 0;
    while (n) {
        U32 v = rd32(fs->fat, n * 8 + 4, &e);
        rd32(fs->fat, n * 8, &e);
        U64 last = n;
        if (v & 0x80000000u) last = rd32(fs->fat, (n + 1) * 8 + 4, &e) & 0x7FFFFFFFu;
        if (e) { free(out); return NULL; }
        for (U64 x = n - 1; x < last; x++) {
            if (n_out >= MAX_CHAIN) { free(out); return NULL; }
            if (n_out == cap) {
                cap *= 2;
                U32* t = (U32*) realloc(out, cap * sizeof(U32));
                if (!t) { free(out); return NULL; }
                out = t;
            }
            out[n_out++] = (U32) x;
        }
        n = v & 0x7FFFFFFFu;
        seen++;
        if (seen > (U64) fs->fat_n + 1) { free(out); return NULL; } // FAT loop
    }
    *count = n_out;
    return out;
}

static U8* fs_read_chain(const Fs* fs, U64 start, U64 size, U64* out_len) {
    U32 nb = 0;
    U32* blocks = fs_chain(fs, start, &nb);
    if (!blocks) return NULL;
    U64 avail = (U64) nb * fs->data_bs;
    U64 cap = (size < avail) ? size : avail;
    U8* out = (U8*) malloc(cap ? cap : 1);
    if (!out) { free(blocks); return NULL; }
    U64 pos = 0;
    for (U32 i = 0; i < nb && pos < size; i++) {
        Sl x = sub(fs->data, (U64) blocks[i] * fs->data_bs, fs->data_bs);
        U64 take = x.n;
        if (pos + take > size) take = size - pos;
        if (pos + take > cap) take = cap - pos;
        memcpy(out + pos, x.p, take);
        pos += take;
    }
    free(blocks);
    *out_len = pos;
    return out;
}

// parse the SAVE header + FS info (also returns the table descriptors); 0 on success
static int fs_open(Sl l4, Fs* fs, U32 tb[4]) {
    int e = 0;
    memset(fs, 0, sizeof(Fs));
    fs->l4 = l4;
    if (l4.n < 4 || memcmp(l4.p, "SAVE", 4) != 0) return -1;
    U64 fi = rd64(l4, 8, &e);
    rd32(l4, fi + 0x64, &e); // whole fsinfo struct must exist
    fs->data_bs = rd32(l4, fi + 0x04, &e);
    U64 fat_off = rd64(l4, fi + 0x28, &e);
    fs->fat_n = rd32(l4, fi + 0x30, &e);
    fs->data_off = rd64(l4, fi + 0x38, &e);
    U32 data_n = rd32(l4, fi + 0x40, &e);
    tb[0] = rd32(l4, fi + 0x48, &e); // directory table: first block, max entries
    tb[1] = rd32(l4, fi + 0x50, &e);
    U32 file_blk = rd32(l4, fi + 0x58, &e);
    U32 file_max = rd32(l4, fi + 0x60, &e);
    tb[2] = file_blk; tb[3] = file_max;
    if (e) return -1;
    fs->fat = sub(l4, fat_off, ((U64) fs->fat_n + 1) * 8);
    fs->data = sub(l4, fs->data_off, (U64) data_n * fs->data_bs);
    return 0;
}

// parse SAVE FS and locate file "main"; 0 on success
static int fs_parse(Sl l4, Fs* fs) {
    int e = 0;
    U32 tb[4];
    if (fs_open(l4, fs, tb) != 0) return -1;
    U32 file_blk = tb[2], file_max = tb[3];
    U64 ftab_len = 0;
    U8* ftab = fs_read_chain(fs, file_blk, ((U64) file_max + 2) * 0x30, &ftab_len);
    if (!ftab) return -1;
    int found = 0;
    for (U64 i = 1; i < (U64) file_max + 2; i++) {
        if ((i + 1) * 0x30 > ftab_len) break;
        const U8* ent = ftab + i * 0x30;
        Sl es = { ent, 0x30 };
        U32 parent = rd32(es, 0, &e);
        const U8* name = ent + 4;
        int nl = 16;
        while (nl > 0 && name[nl - 1] == 0) nl--;
        if (parent && nl == 4 && memcmp(name, "main", 4) == 0) {
            fs->main_first_block = rd32(es, 0x1C, &e);
            fs->main_size = rd64(es, 0x20, &e);
            found = 1;
            break;
        }
    }
    free(ftab);
    return found ? 0 : -1;
}

// ---------------------------------------------------------------------------
// Gen6 main block table (footer "FEEB"/"BEEF", CRC16-CCITT)
// ---------------------------------------------------------------------------
typedef struct { U32 id, off, len; uint16_t ck; } GBlk;
#define MAX_GBLK 80

static int oras_blocks(const U8* m, U32 len, GBlk* out) {
    if (len < 0x200) return -1;
    U32 base = len - 0x200;
    for (U32 mo = 0x10; mo <= 0x14; mo += 4) {
        const U8* mg = m + base + mo;
        if (memcmp(mg, "FEEB", 4) == 0 || memcmp(mg, "BEEF", 4) == 0) {
            U32 i = base + mo + 4, off = 0;
            int n = 0;
            while (i + 8 <= len && n < MAX_GBLK) {
                U32 ln = (U32) m[i] | ((U32) m[i+1] << 8) | ((U32) m[i+2] << 16) | ((U32) m[i+3] << 24);
                U32 id = (U32) m[i+4] | ((U32) m[i+5] << 8);
                uint16_t ck = (uint16_t) (m[i+6] | (m[i+7] << 8));
                if (ln == 0 || (U64) off + ln > len) break;
                out[n].id = id; out[n].off = off; out[n].len = ln; out[n].ck = ck;
                n++;
                off += (ln + 0x1FF) & ~0x1FFu;
                i += 8;
            }
            return n;
        }
    }
    return -1;
}

typedef struct { int table; U32 count, ng; U32 bad[MAX_GBLK]; } CrcSum;

static void crc_summary(const U8* m, U32 len, CrcSum* cs) {
    GBlk b[MAX_GBLK];
    memset(cs, 0, sizeof(CrcSum));
    int n = oras_blocks(m, len, b);
    if (n < 0) return;
    cs->table = 1;
    cs->count = n;
    for (int i = 0; i < n; i++)
        if (block_crc(m, len, b[i].id, b[i].off, b[i].len) != b[i].ck) cs->bad[cs->ng++] = b[i].id;
    if (is_gen7_len(len)) {
        U32 expect = (len == 0x6BE00) ? 37 : 39;
        if ((U32) n != expect && cs->ng < MAX_GBLK) cs->bad[cs->ng++] = 0xFFFF; // block count mismatch
    }
}

// ---------------------------------------------------------------------------
// DISA header
// ---------------------------------------------------------------------------
typedef struct {
    U64 sec_off, pri_off, tsz, a_doff, a_dsz, a_off, a_sz;
    U64 b_doff, b_dsz, b_off, b_sz; // partition B (generic mode only)
    int pcount;
    int active;
    int has_hash;
    U8 hash[32];
} DisaH;

static int parse_disa_header(Sl img, DisaH* H) {
    Sl h = sub(img, 0x100, 0x100);
    int e = 0;
    if (h.n < 0x100 || memcmp(h.p, "DISA", 4) != 0) return 0;
    H->sec_off = rd64(h, 0x10, &e); H->pri_off = rd64(h, 0x18, &e); H->tsz = rd64(h, 0x20, &e);
    H->a_doff = rd64(h, 0x28, &e); H->a_dsz = rd64(h, 0x30, &e);
    H->a_off = rd64(h, 0x48, &e); H->a_sz = rd64(h, 0x50, &e);
    H->active = h.p[0x68];
    H->pcount = (int) rd32(h, 0x08, &e);
    H->b_doff = rd64(h, 0x38, &e); H->b_dsz = rd64(h, 0x40, &e);
    H->b_off = rd64(h, 0x58, &e); H->b_sz = rd64(h, 0x60, &e);
    memcpy(H->hash, h.p + 0x6C, 32);
    H->has_hash = 1;
    if (e) return 0;
    if (!(H->tsz > 0 && H->tsz <= 0x1000 && H->sec_off < img.n && H->pri_off < img.n &&
          H->a_off <= img.n && H->a_sz <= img.n - H->a_off)) return 0;
    return 1;
}

#define DEFAULT_LAYOUT_SIZE 0x100000U
static void default_disa(DisaH* H) {
    memset(H, 0, sizeof(DisaH));
    H->sec_off = 0x200; H->pri_off = 0x330; H->tsz = 0x12C;
    H->a_doff = 0; H->a_dsz = 0x12C; H->a_off = 0x1000; H->a_sz = 0xFF000;
    H->active = 1; H->has_hash = 0;
}

// ---------------------------------------------------------------------------
// normal mode
// ---------------------------------------------------------------------------
static int normal_mode(Sl img, U32 expected, AsrResult* r, U8** main_out, U32* main_len) {
    U8 h[32];
    *main_out = NULL; *main_len = 0;
    Sl hd = sub(img, 0x100, 0x100);
    int e = 0;
    if (hd.n < 0x100 || memcmp(hd.p, "DISA", 4) != 0) {
        snprintf(r->normal_fail, sizeof(r->normal_fail), "DISA magic missing at 0x100"); return -1;
    }
    U64 sec_off = rd64(hd, 0x10, &e), pri_off = rd64(hd, 0x18, &e), tsz = rd64(hd, 0x20, &e);
    U64 a_doff = rd64(hd, 0x28, &e), a_dsz = rd64(hd, 0x30, &e), a_off = rd64(hd, 0x48, &e), a_sz = rd64(hd, 0x50, &e);
    int active = hd.p[0x68];
    const U8* thash = hd.p + 0x6C;
    U64 t_off = (active == 1) ? sec_off : pri_off;
    sha_sl(h, sub(img, t_off, tsz));
    int table_ok = memcmp(h, thash, 32) == 0;
    if (!table_ok) {
        U64 other = (t_off == sec_off) ? pri_off : sec_off;
        sha_sl(h, sub(img, other, tsz));
        if (memcmp(h, thash, 32) == 0) { t_off = other; table_ok = 1; }
    }
    lg(r, "[normal] DISA active table 0x%llX, table SHA-256 %s\n", (unsigned long long) t_off, table_ok ? "OK" : "NG");
    Sl table = sub(img, t_off, tsz);
    Sl desc = sub(table, a_doff, a_dsz);
    Geo g;
    if (!parse_difi(desc, &g, 0) || g.l1sel > 1) {
        snprintf(r->normal_fail, sizeof(r->normal_fail), "DIFI/IVFC/DPFS header unreadable"); return -1;
    }
    Part P;
    if (!part_init(&P, img, a_off, a_sz, &g)) { snprintf(r->error, sizeof(r->error), "out of memory"); return -2; }
    U8* sel = (U8*) malloc(P.nb3 ? P.nb3 : 1);
    U8* L3buf = (U8*) malloc(P.s3 ? P.s3 : 1);
    if (!sel || !L3buf) { free(sel); free(L3buf); part_free(&P); snprintf(r->error, sizeof(r->error), "out of memory"); return -2; }
    selection(&P, g.l1sel, -1, -1, sel);
    IvRes iv[4];
    ivfc_eval(&P, sel, g.master, 1, L3buf, iv);
    U32 ivng = 0;
    for (int i = 0; i < 4; i++) {
        ivng += iv[i].ng;
        lg(r, "[normal] IVFC L%d: blocks %lu ok %lu ng %lu unhashed %lu\n", i + 1,
           (unsigned long) iv[i].blocks, (unsigned long) iv[i].ok, (unsigned long) iv[i].ng, (unsigned long) iv[i].zero);
    }
    U64 l3n = assemble(&P, sel, L3buf);
    Sl L3 = { L3buf, l3n };
    Sl l4 = level_bytes(&P, L3, 3);
    Fs fs;
    int ret = 0;
    if (fs_parse(l4, &fs) != 0) {
        snprintf(r->normal_fail, sizeof(r->normal_fail), "SAVE filesystem unreadable / no 'main'");
        ret = -1;
    } else if (fs.main_first_block == 0x80000000u) {
        snprintf(r->normal_fail, sizeof(r->normal_fail), "'main' is empty");
        ret = -1;
    } else {
        U64 ml = 0;
        U8* m = fs_read_chain(&fs, fs.main_first_block, fs.main_size, &ml);
        if (!m) {
            snprintf(r->normal_fail, sizeof(r->normal_fail), "'main' FAT chain broken");
            ret = -1;
        } else {
            *main_out = m; *main_len = (U32) ml;
            CrcSum cs;
            crc_summary(m, (U32) ml, &cs);
            r->crc_blocks = cs.count; r->crc_bad = cs.ng;
            lg(r, "[normal] main size 0x%lX, block table %s, CRC16 ok %lu / %lu\n", (unsigned long) ml,
               cs.table ? "found" : "MISSING", (unsigned long) (cs.count - cs.ng), (unsigned long) cs.count);
            if (!table_ok) snprintf(r->normal_fail, sizeof(r->normal_fail), "DISA partition table hash mismatch");
            else if (ivng) snprintf(r->normal_fail, sizeof(r->normal_fail), "IVFC hash mismatch (%lu blocks)", (unsigned long) ivng);
            else if (ml != expected) snprintf(r->normal_fail, sizeof(r->normal_fail), "main size 0x%lX != expected 0x%lX", (unsigned long) ml, (unsigned long) expected);
            else if (!cs.table || cs.count == 0) snprintf(r->normal_fail, sizeof(r->normal_fail), "main block table missing");
            else if (cs.ng) snprintf(r->normal_fail, sizeof(r->normal_fail), "%lu game blocks with bad CRC16", (unsigned long) cs.ng);
            else ret = 1; // fully verified
        }
    }
    free(sel); free(L3buf); part_free(&P);
    return ret;
}

// ---------------------------------------------------------------------------
// salvage mode
// ---------------------------------------------------------------------------
enum { S_NONE = 0, S_CURRENT, S_OTHER, S_UNHASHED, S_UNUSED, S_UNV_CURRENT };

#define MAX_COMBO_TREE 256
#define MAX_UNITS 12
#define MAX_COMBO_CRC 4096

typedef struct {
    int has_master;
    Sl master;
    int hash_tree_ng;
} SalvInfo;

static int hash_levels_ok(const Part* P, Sl L3, Sl master, int has_master) {
    Sl parent = master;
    int hp = has_master;
    for (int i = 0; i < 3; i++) {
        U64 bs = 1ULL << P->g.lv[i].g;
        Sl data = sub(L3, P->g.lv[i].o, P->g.lv[i].s);
        if (hp) {
            U32 nb = (U32) ((P->g.lv[i].s + bs - 1) / bs);
            for (U32 b = 0; b < nb; b++) if (hash_status(data, b, bs, parent) == H_NG) return 0;
        }
        parent = data;
        hp = 1;
    }
    return 1;
}

static void patch_block(const Part* P, U8* L3buf, U32 j, int c) {
    Sl x = sub(P->L3c[c], (U64) j * P->bs3, P->bs3);
    memcpy(L3buf + (U64) j * P->bs3, x.p, x.n);
}

// per L4 block group check (component), python check(sx)
static int comp_check(const Part* P, const U8* sx, U64 b0, U64 b1, Sl l3hash, int* allzero) {
    U64 o4 = P->g.lv[3].o, s4 = P->g.lv[3].s, bs4 = 1ULL << P->g.lv[3].g;
    int all_ok = 1;
    *allzero = 1;
    for (U64 b = b0; b <= b1; b++) {
        U64 a0 = o4 + b * bs4;
        U64 a1e = o4 + (b + 1) * bs4; if (a1e > o4 + s4) a1e = o4 + s4;
        U64 j0 = a0 / P->bs3, j1 = (a1e - 1) / P->bs3;
        U64 per = (P->bs3 < P->s3) ? P->bs3 : P->s3;
        U64 cap = (j1 - j0 + 1) * per;
        U8* blk = scratch(cap + bs4);
        if (!blk) return 0;
        U64 pos = 0;
        for (U64 j = j0; j <= j1; j++) {
            int c = (j < P->nb3) ? sx[j] : 0;
            Sl x = sub(P->L3c[c], j * P->bs3, P->bs3);
            memcpy(blk + pos, x.p, x.n);
            pos += x.n;
        }
        Sl bl = { blk, pos };
        Sl d = sub(bl, a0 - j0 * P->bs3, bs4);
        // hash_status(d, 0, bs4, l3hash[b*32:b*32+32]); d may be padded in place (scratch has room)
        Sl exp = sub(l3hash, b * 32, 32);
        int st;
        if (exp.n < 32) st = H_NG;
        else if (is_zero(exp.p, 32)) st = H_ZERO;
        else {
            U8 h[32];
            U8* dp = blk + (a0 - j0 * P->bs3 < pos ? a0 - j0 * P->bs3 : pos);
            if (d.n < bs4) memset(dp + d.n, 0, bs4 - d.n);
            asr_sha256(h, dp, (U32) bs4);
            st = memcmp(h, exp.p, 32) == 0 ? H_OK : H_NG;
        }
        if (st == H_NG) all_ok = 0;
        if (st != H_ZERO) *allzero = 0;
    }
    return all_ok;
}

// python _salvage_partition (fallback = "current")
static int salvage_partition(const Part* P, const U8* cur_sel, U8* sel, U8* status, Sl master, int has_master,
                             int* hash_tree_ng, U8* L3buf) {
    const Geo* g = &P->g;
    U32 nb = P->nb3;
    memcpy(sel, cur_sel, nb);
    memset(status, S_NONE, nb);
    // --- Phase A: DPFS blocks holding IVFC L1..L3
    int* T = (int*) malloc(sizeof(int) * (nb + 1));
    int nT = 0;
    if (!T) return -1;
    for (U32 j = 0; j < nb; j++) {
        int in = 0;
        for (int i = 0; i < 3 && !in; i++) {
            U64 s = g->lv[i].s ? g->lv[i].s : 1;
            U64 lo = g->lv[i].o / P->bs3, hi = (g->lv[i].o + s - 1) / P->bs3;
            if (j >= lo && j <= hi) in = 1;
        }
        if (in) T[nT++] = (int) j;
    }
    U64 l3n = assemble(P, sel, L3buf);
    U8* sx = (U8*) malloc(nb ? nb : 1);
    int* idx = (int*) malloc(sizeof(int) * (nT + 1));
    if (!sx || !idx) { free(T); free(sx); free(idx); return -1; }
    int chosen = 0, combos = 0;
    int* chosen_idx = (int*) malloc(sizeof(int) * (nT + 1));
    int chosen_k = 0;
    for (int k = 0; k <= nT && !chosen && combos <= MAX_COMBO_TREE; k++) {
        if (!comb_first(idx, k, nT)) continue;
        do {
            combos++;
            if (combos > MAX_COMBO_TREE) break;
            int ok;
            if (P->full) {
                for (int q = 0; q < k; q++) patch_block(P, L3buf, T[idx[q]], 1 - sel[T[idx[q]]]);
                Sl L3 = { L3buf, l3n };
                ok = hash_levels_ok(P, L3, master, has_master);
                for (int q = 0; q < k; q++) patch_block(P, L3buf, T[idx[q]], sel[T[idx[q]]]);
            } else {
                memcpy(sx, sel, nb);
                for (int q = 0; q < k; q++) sx[T[idx[q]]] ^= 1;
                U64 n2 = assemble(P, sx, L3buf);
                Sl L3 = { L3buf, n2 };
                ok = hash_levels_ok(P, L3, master, has_master);
            }
            if (ok) {
                chosen = 1; chosen_k = k;
                for (int q = 0; q < k; q++) chosen_idx[q] = idx[q];
                break;
            }
        } while (comb_next(idx, k, nT));
    }
    if (chosen) {
        for (int t = 0; t < nT; t++) status[T[t]] = S_CURRENT;
        for (int q = 0; q < chosen_k; q++) { sel[T[chosen_idx[q]]] ^= 1; status[T[chosen_idx[q]]] = S_OTHER; }
        *hash_tree_ng = 0;
    } else {
        for (int t = 0; t < nT; t++) status[T[t]] = S_UNV_CURRENT;
        *hash_tree_ng = 1;
    }
    free(idx); free(chosen_idx);
    l3n = assemble(P, sel, L3buf);
    Sl L3 = { L3buf, l3n };
    Sl l3h = sub(L3, g->lv[2].o, g->lv[2].s);
    U8* l3hash_buf = (U8*) malloc(l3h.n ? l3h.n : 1);
    if (!l3hash_buf) { free(T); free(sx); return -1; }
    memcpy(l3hash_buf, l3h.p, l3h.n);
    Sl l3hash = { l3hash_buf, l3h.n };
    // --- Phase B: L4 data blocks
    U64 o4 = g->lv[3].o, s4 = g->lv[3].s, bs4 = 1ULL << g->lv[3].g;
    U64 nb4 = (s4 + bs4 - 1) / bs4;
    if (!g->ext_l4 && nb4) {
        int* fidx = (int*) malloc(sizeof(int) * (nb + 1));
        int* free_j = (int*) malloc(sizeof(int) * (nb + 1));
        if (!fidx || !free_j) { free(fidx); free(free_j); free(T); free(sx); free(l3hash_buf); return -1; }
        U64 b = 0;
        while (b < nb4) {
            // component = maximal run of L4 blocks sharing DPFS blocks
            U64 b0 = b, prev_j1 = 0;
            {
                U64 a1e = o4 + (b + 1) * bs4; if (a1e > o4 + s4) a1e = o4 + s4;
                prev_j1 = (a1e - 1) / P->bs3;
            }
            U64 jlo = (o4 + b0 * bs4) / P->bs3;
            b++;
            while (b < nb4) {
                U64 a0 = o4 + b * bs4;
                if (a0 / P->bs3 != prev_j1) break;
                U64 a1e = o4 + (b + 1) * bs4; if (a1e > o4 + s4) a1e = o4 + s4;
                prev_j1 = (a1e - 1) / P->bs3;
                b++;
            }
            U64 b1 = b - 1, jhi = prev_j1;
            int nfree = 0;
            for (U64 j = jlo; j <= jhi && j < nb; j++) if (status[j] == S_NONE) free_j[nfree++] = (int) j;
            int best = 0, best_k = 0, best_allzero = 0, n = 0;
            int* best_idx = fidx; // reuse after search
            int* cidx = (int*) malloc(sizeof(int) * (nfree + 1));
            if (!cidx) { free(fidx); free(free_j); free(T); free(sx); free(l3hash_buf); return -1; }
            for (int k = 0; k <= nfree && !best && n <= MAX_COMBO_TREE; k++) {
                if (!comb_first(cidx, k, nfree)) continue;
                do {
                    n++;
                    if (n > MAX_COMBO_TREE) break;
                    memcpy(sx, sel, nb);
                    for (int q = 0; q < k; q++) sx[free_j[cidx[q]]] ^= 1;
                    int az;
                    if (comp_check(P, sx, b0, b1, l3hash, &az)) {
                        best = 1; best_k = k; best_allzero = az;
                        for (int q = 0; q < k; q++) best_idx[q] = cidx[q];
                        break;
                    }
                } while (comb_next(cidx, k, nfree));
            }
            free(cidx);
            if (best) {
                for (int q = 0; q < nfree; q++) status[free_j[q]] = best_allzero ? S_UNHASHED : S_CURRENT;
                for (int q = 0; q < best_k; q++) {
                    int j = free_j[best_idx[q]];
                    sel[j] ^= 1;
                    if (!best_allzero) status[j] = S_OTHER;
                }
            } else {
                for (int q = 0; q < nfree; q++) status[free_j[q]] = S_UNV_CURRENT;
            }
        }
        free(fidx); free(free_j);
    }
    for (U32 j = 0; j < nb; j++) if (status[j] == S_NONE) status[j] = S_UNUSED;
    free(T); free(sx); free(l3hash_buf);
    return 0;
}

typedef struct { U64* offs; U32 n; U32 bs; U32 size; int from_fs; } ChunkMap;

static U8* build_main(const Part* P, const U8* sel, const ChunkMap* cm, const signed char* override, U32* out_len) {
    U64 o4 = P->g.lv[3].o;
    U64 cap = (U64) cm->n * cm->bs;
    U8* out = (U8*) malloc(cap ? cap : 1);
    if (!out) return NULL;
    U64 pos = 0;
    for (U32 k = 0; k < cm->n; k++) {
        U64 v = o4 + cm->offs[k];
        U64 j = v / P->bs3;
        int c = (j < P->nb3) ? sel[j] : 0;
        if (override && override[k] >= 0) c = override[k];
        Sl x = sub(P->L3c[c], v, cm->bs);
        memcpy(out + pos, x.p, x.n);
        pos += x.n;
    }
    if (pos > cm->size) pos = cm->size;
    *out_len = (U32) pos;
    return out;
}

static int chunk_map(const Part* P, const U8* sel, U8* L3buf, ChunkMap* cm, AsrResult* r) {
    memset(cm, 0, sizeof(ChunkMap));
    U64 l3n = assemble(P, sel, L3buf);
    Sl L3 = { L3buf, l3n };
    Sl l4 = level_bytes(P, L3, 3);
    Fs fs;
    if (fs_parse(l4, &fs) == 0) {
        U32 nb = 0;
        U32* bl = fs_chain(&fs, fs.main_first_block, &nb);
        if (bl) {
            cm->offs = (U64*) malloc(sizeof(U64) * (nb ? nb : 1));
            if (!cm->offs) { free(bl); return -1; }
            for (U32 i = 0; i < nb; i++) cm->offs[i] = fs.data_off + (U64) bl[i] * fs.data_bs;
            cm->n = nb; cm->bs = fs.data_bs; cm->size = (U32) fs.main_size; cm->from_fs = 1;
            free(bl);
            return 0;
        }
    }
    // fallback: default location L4+0x2400, size decided by the block table
    static const U32 hints[4] = { 0x76000, 0x65600, 0x6BE00, 0x6CC00 };
    for (int h = 0; h < 5; h++) {
        U32 size = (h < 4) ? hints[h] : 0x76000;
        cm->bs = 0x200; cm->size = size; cm->n = size / 0x200; cm->from_fs = 0;
        free(cm->offs);
        cm->offs = (U64*) malloc(sizeof(U64) * cm->n);
        if (!cm->offs) return -1;
        for (U32 k = 0; k < cm->n; k++) cm->offs[k] = 0x2400 + (U64) k * 0x200;
        if (h == 4) {
            lg(r, "  SAVE FS unreadable and no block table found; assuming default main location\n");
            return 0;
        }
        U32 ml = 0;
        U8* m = build_main(P, sel, cm, NULL, &ml);
        if (!m) return -1;
        GBlk gb[MAX_GBLK];
        int found = oras_blocks(m, ml, gb) >= 0;
        free(m);
        if (found) {
            lg(r, "  SAVE FS unreadable; using default main location (L4+0x2400, size 0x%lX)\n", (unsigned long) size);
            return 0;
        }
    }
    return 0;
}

// python _crc_fix: swap 0x200 chunks between the two DPFS copies to fix bad CRC16 blocks
static int crc_fix(const Part* P, const U8* sel, const U8* status, const ChunkMap* cm, U8* m, U32 mlen,
                   signed char* override, int* n_fixed, int* has_table) {
    U64 o4 = P->g.lv[3].o;
    U32 bs = cm->bs;
    GBlk blocks[MAX_GBLK];
    *n_fixed = 0;
    memset(override, -1, cm->n);
    int nbk = oras_blocks(m, mlen, blocks);
    *has_table = nbk >= 0;
    if (nbk < 0) return 0;
    for (int bi = 0; bi < nbk; bi++) {
        U32 off = blocks[bi].off, ln = blocks[bi].len;
        uint16_t ck = blocks[bi].ck;
        uint16_t base_crc = block_crc(m, mlen, blocks[bi].id, off, ln);
        if (base_crc == ck) continue;
        // candidate units: chunks whose two copies differ
        typedef struct { int pri; U32 k; U32 j; uint16_t delta; int valid; } Unit;
        Unit units[512];
        int nu = 0;
        U32 k0 = off / bs, k1 = (off + ln - 1) / bs;
        for (U32 k = k0; k <= k1 && nu < 512; k++) {
            if (k >= cm->n) break;
            U64 v = o4 + cm->offs[k];
            U64 j = v / P->bs3;
            Sl a = sub(P->L3c[0], v, bs), b = sub(P->L3c[1], v, bs);
            int differs = (a.n != b.n) || memcmp(a.p, b.p, a.n) != 0;
            if (!differs) continue;
            int unv = (j < P->nb3) && status[j] == S_UNV_CURRENT;
            units[nu].pri = unv ? 0 : 1; units[nu].k = k; units[nu].j = (U32) j; units[nu].valid = 1;
            nu++;
        }
        // sort by (pri, k)  (python: units.sort() on (pri, k, j))
        for (int x = 1; x < nu; x++) {
            Unit t = units[x]; int y = x - 1;
            while (y >= 0 && (units[y].pri > t.pri || (units[y].pri == t.pri && units[y].k > t.k))) { units[y+1] = units[y]; y--; }
            units[y+1] = t;
        }
        if (nu > MAX_UNITS) nu = MAX_UNITS;
        // CRC is affine: crc(seg ^ D) = crc(seg) ^ crc0(D); precompute each unit's delta exactly
        U8* trial = (U8*) malloc(ln);
        if (!trial) return -1;
        for (int u = 0; u < nu; u++) {
            U32 k = units[u].k;
            int c = 1 - ((units[u].j < P->nb3) ? sel[units[u].j] : 0);
            if (override[k] >= 0) c = 1 - override[k];
            U64 v = o4 + cm->offs[k];
            Sl piece = sub(P->L3c[c], v, bs);
            int64_t s0 = (int64_t) k * bs - off;
            int64_t lo = s0 > 0 ? s0 : 0, hi = (s0 + bs < (int64_t) ln) ? s0 + bs : (int64_t) ln;
            if (piece.n < bs) { units[u].valid = 0; units[u].delta = 0; continue; }
            memcpy(trial, m + off, ln);
            memcpy(trial + lo, piece.p + (lo - s0), (size_t) (hi - lo));
            units[u].delta = (uint16_t) (block_crc_buf(mlen, blocks[bi].id, trial, ln) ^ base_crc);
        }
        free(trial);
        int idx[MAX_UNITS + 1], found = 0, found_r = 0, found_idx[MAX_UNITS + 1];
        int n = 0;
        for (int rr = 1; rr <= nu && !found && n <= MAX_COMBO_CRC; rr++) {
            if (!comb_first(idx, rr, nu)) continue;
            do {
                n++;
                if (n > MAX_COMBO_CRC) break;
                uint16_t c = base_crc;
                int valid = 1;
                for (int q = 0; q < rr; q++) { c ^= units[idx[q]].delta; if (!units[idx[q]].valid) valid = 0; }
                if (valid && c == ck) {
                    found = 1; found_r = rr;
                    for (int q = 0; q < rr; q++) found_idx[q] = idx[q];
                    break;
                }
            } while (comb_next(idx, rr, nu));
        }
        if (found) {
            for (int q = 0; q < found_r; q++) {
                Unit* u = &units[found_idx[q]];
                U32 k = u->k;
                int cur = (override[k] >= 0) ? override[k] : ((u->j < P->nb3) ? sel[u->j] : 0);
                override[k] = (signed char) (1 - cur);
                U64 v = o4 + cm->offs[k];
                Sl piece = sub(P->L3c[override[k]], v, bs);
                U64 dst = (U64) k * bs;
                if (dst < mlen) {
                    U64 take = mlen - dst; if (take > bs) take = bs; if (take > piece.n) take = piece.n;
                    memcpy(m + dst, piece.p, take);
                }
            }
            (*n_fixed)++;
        }
    }
    return 0;
}

typedef struct {
    char tag[40];
    int anchor; int latest; int pure; int master_checked; int hash_tree_ng;
    U8* main; U32 main_len;
    CrcSum crc;
    IvRes iv[4];
    U32 unverified; int fixed; int has_crc_blocks;
} Cand;

#define MAX_CANDS 9

static void rank_of(const Cand* c, int rk[7]) {
    int crc_ng = c->crc.table ? (int) c->crc.ng : 999;
    int unv;
    if (!c->pure) unv = (int) c->unverified;
    else unv = (int) (c->iv[3].ng + c->iv[0].ng + c->iv[1].ng + c->iv[2].ng);
    rk[0] = crc_ng; rk[1] = unv; rk[2] = c->pure ? 0 : c->fixed; rk[3] = c->pure ? 0 : c->hash_tree_ng;
    rk[4] = c->pure ? 0 : (c->master_checked ? 0 : 1); rk[5] = c->latest ? 0 : 1; rk[6] = c->pure ? 1 : 0;
}

static int rank_cmp(const Cand* a, const Cand* b) {
    int ra[7], rb[7];
    rank_of(a, ra); rank_of(b, rb);
    for (int i = 0; i < 7; i++) if (ra[i] != rb[i]) return ra[i] < rb[i] ? -1 : 1;
    return 0;
}

static int same_main(const Cand* a, const Cand* b) {
    return a->main_len == b->main_len && memcmp(a->main, b->main, a->main_len) == 0;
}

typedef struct { const char* tag; Geo geo; int has_geo; Sl master; int has_master; int l1sel; int latest; U64 toff; int inv; } Anchor;

// Reads the DISA header, checks both partition table copies and lists the save states ("anchors") to analyse:
// latest (verified / unverified / reconstructed from the other table) and previous. Retries with the known
// ORAS/XY CARD2 layout when the header is unusable. Hp is updated (layout actually used). 0 on success.
static int make_anchors(Sl img, AsrResult* r, const char* pfx, DisaH* Hp, Anchor* an, int* na_out) {
    U8 h[32];
    DisaH H = *Hp;
    int na = 0;
    int latest = 0, prev = 1;
    if (!parse_disa_header(img, &H)) {
        // the default layout is the one of the 1 MiB ORAS/XY saves (CARD2 carts): never guess it for other sizes
        if (img.n != DEFAULT_LAYOUT_SIZE) {
            snprintf(r->error, sizeof(r->error), "DISA header unreadable and the save size 0x%lX is not the 0x100000 of the default layout", (unsigned long) img.n);
            lg(r, "[%s] DISA header unreadable, no default layout for this save size\n", pfx);
            return -1;
        }
        default_disa(&H);
        r->disa_header_broken = 1;
        lg(r, "[%s] DISA header unreadable -> default 1 MiB layout (as in ORAS/XY CARD2 saves)\n", pfx);
    }
    struct { U64 off; int sha_ok; int geo_ok; Geo geo; } tb[2];
  retry_layout:
    na = 0;
    U64 offs2[2] = { H.sec_off, H.pri_off };
    for (int t = 0; t < 2; t++) {
        Sl tt = sub(img, offs2[t], H.tsz);
        tb[t].off = offs2[t];
        tb[t].sha_ok = 0;
        if (H.has_hash) { sha_sl(h, tt); tb[t].sha_ok = memcmp(h, H.hash, 32) == 0; }
        tb[t].geo_ok = parse_difi(sub(tt, H.a_doff, H.a_dsz), &tb[t].geo, 1);
        lg(r, "[%s] table 0x%llX: SHA-256 %s, DIFI %s\n", pfx, (unsigned long long) offs2[t],
           tb[t].sha_ok ? "OK" : "NG", tb[t].geo_ok ? "OK" : "unreadable");
    }
    int act = (H.active == 1) ? 0 : 1;
    latest = act;
    if (!tb[act].sha_ok && tb[1 - act].sha_ok) {
        latest = 1 - act;
        lg(r, "  header's table hash NG, other table OK -> using it as latest\n");
    }
    prev = 1 - latest;
    if (!H.has_hash)
        lg(r, "  which state is latest is unknown (DISA header broken); main = table 0x%llX, prev state = other\n",
           (unsigned long long) tb[latest].off);
    if (tb[latest].geo_ok && tb[latest].sha_ok) {
        an[na++] = (Anchor) { "latest", tb[latest].geo, 1, tb[latest].geo.master, 1, tb[latest].geo.l1sel, 1, tb[latest].off, 0 };
    } else {
        if (tb[latest].geo_ok)
            an[na++] = (Anchor) { "latest_unverified", tb[latest].geo, 1, tb[latest].geo.master, 1, tb[latest].geo.l1sel, 1, tb[latest].off, 0 };
        if (tb[prev].geo_ok)
            an[na++] = (Anchor) { "latest_reconstructed", tb[prev].geo, 1, tb[prev].geo.master, 0, 1 - tb[prev].geo.l1sel, 1, tb[prev].off, 1 };
        lg(r, "  latest partition table is damaged\n");
    }
    if (tb[prev].geo_ok)
        an[na++] = (Anchor) { "previous", tb[prev].geo, 1, tb[prev].geo.master, 1, tb[prev].geo.l1sel, 0, tb[prev].off, 0 };
    if (!na && !r->disa_header_broken && img.n == DEFAULT_LAYOUT_SIZE) {
        // C-port extension (python stops here): the DISA header parsed but points to garbage
        // -> retry with the known 1 MiB ORAS/XY layout (only for 0x100000-byte saves)
        lg(r, "  no readable partition table via DISA header -> retrying with the default 1 MiB layout (as in ORAS/XY CARD2 saves)\n");
        default_disa(&H);
        r->disa_header_broken = 1;
        r->layout_fallback = 1;
        goto retry_layout;
    }
    if (!na) {
        snprintf(r->error, sizeof(r->error), "both partition tables unreadable (DIFI broken)");
        return -1;
    }
    *Hp = H;
    *na_out = na;
    return 0;
}

static int salvage_mode(Sl img, AsrResult* r, AsrProgressFn progress) {
    DisaH H;
    Anchor an[3];
    int na = 0, ret = -1;
    memset(&H, 0, sizeof(H));
    if (make_anchors(img, r, "salvage", &H, an, &na) != 0) return -1;
    Cand cands[MAX_CANDS];
    int nc = 0;
    memset(cands, 0, sizeof(cands));
    for (int a = 0; a < na; a++) {
        char msg[64];
        snprintf(msg, sizeof(msg), "Salvage: analysing state %d/%d...", a + 1, na);
        prog(progress, msg);
        Part P;
        if (!part_init(&P, img, H.a_off, H.a_sz, &an[a].geo)) goto oom;
        U32 nb = P.nb3;
        U8* cur_sel = (U8*) malloc(nb + 1);
        U8* sel = (U8*) malloc(nb + 1);
        U8* status = (U8*) malloc(nb + 1);
        U8* psel = (U8*) malloc(nb + 1);
        U8* L3buf = (U8*) malloc(P.s3 ? P.s3 : 1);
        signed char* override = NULL;
        ChunkMap cm;
        memset(&cm, 0, sizeof(cm));
        int tree_ng = 0;
        if (!cur_sel || !sel || !status || !psel || !L3buf) goto anchor_oom;
        selection(&P, an[a].l1sel, -1, -1, cur_sel);
        if (salvage_partition(&P, cur_sel, sel, status, an[a].master, an[a].has_master, &tree_ng, L3buf) != 0) goto anchor_oom;
        if (chunk_map(&P, sel, L3buf, &cm, r) != 0) goto anchor_oom;
        {
            Cand* c = &cands[nc];
            snprintf(c->tag, sizeof(c->tag), "salvage_%s", an[a].tag);
            c->anchor = a; c->latest = an[a].latest; c->pure = 0;
            c->master_checked = an[a].has_master; c->hash_tree_ng = tree_ng;
            c->main = build_main(&P, sel, &cm, NULL, &c->main_len);
            override = (signed char*) malloc(cm.n + 1);
            if (!c->main || !override) goto anchor_oom;
            if (crc_fix(&P, sel, status, &cm, c->main, c->main_len, override, &c->fixed, &c->has_crc_blocks) != 0) goto anchor_oom;
            ivfc_eval(&P, sel, an[a].master, an[a].has_master, L3buf, c->iv);
            crc_summary(c->main, c->main_len, &c->crc);
            // unverified DPFS blocks used by main
            U8* seen = (U8*) calloc(nb + 1, 1);
            if (!seen) goto anchor_oom;
            c->unverified = 0;
            for (U32 k = 0; k < cm.n; k++) {
                U64 j = (P.g.lv[3].o + cm.offs[k]) / P.bs3;
                if (j < nb && status[j] == S_UNV_CURRENT && !seen[j]) { seen[j] = 1; c->unverified++; }
            }
            free(seen);
            U32 cnt[6] = { 0 };
            for (U32 j = 0; j < nb; j++) cnt[status[j] < 6 ? status[j] : 0]++;
            U32 flips = 0;
            for (U32 j = 0; j < nb; j++) flips += (sel[j] != cur_sel[j]);
            lg(r, "  [%s] main from %s, DPFS blocks: current %lu, other(old) %lu, unhashed %lu, unused %lu, unverified %lu; flips %lu\n",
               c->tag, cm.from_fs ? "SAVE FS" : "default location", (unsigned long) cnt[S_CURRENT], (unsigned long) cnt[S_OTHER],
               (unsigned long) cnt[S_UNHASHED], (unsigned long) cnt[S_UNUSED], (unsigned long) cnt[S_UNV_CURRENT], (unsigned long) flips);
            nc++;
        }
        for (int p = 0; p < 2; p++) {
            if (p == 1 && strcmp(an[a].tag, "previous") == 0) continue;
            Cand* c = &cands[nc];
            for (U32 j = 0; j < nb; j++) psel[j] = p ? (U8) (1 - cur_sel[j]) : cur_sel[j];
            if (strcmp(an[a].tag, "previous") == 0 && p == 0) snprintf(c->tag, sizeof(c->tag), "prev_state");
            else snprintf(c->tag, sizeof(c->tag), "%s_%s", p ? "inverted" : "current_only", an[a].tag);
            c->anchor = a; c->latest = an[a].latest; c->pure = 1; c->master_checked = 1;
            c->main = build_main(&P, psel, &cm, NULL, &c->main_len);
            if (!c->main) goto anchor_oom;
            ivfc_eval(&P, psel, an[a].master, an[a].has_master, L3buf, c->iv);
            crc_summary(c->main, c->main_len, &c->crc);
            nc++;
        }
        free(cur_sel); free(sel); free(status); free(psel); free(L3buf); free(override); free(cm.offs); part_free(&P);
        continue;
    anchor_oom:
        free(cur_sel); free(sel); free(status); free(psel); free(L3buf); free(override); free(cm.offs); part_free(&P);
        goto oom;
    }
    {
        int best = 0;
        for (int i = 1; i < nc; i++) if (rank_cmp(&cands[i], &cands[best]) < 0) best = i;
        // same main -> prefer salvage result (stable sort by rank over salvage candidates)
        int order[MAX_CANDS], no = 0;
        for (int i = 0; i < nc; i++) if (!cands[i].pure) order[no++] = i;
        for (int x = 1; x < no; x++) {
            int t = order[x], y = x - 1;
            while (y >= 0 && rank_cmp(&cands[order[y]], &cands[t]) > 0) { order[y+1] = order[y]; y--; }
            order[y+1] = t;
        }
        for (int x = 0; x < no; x++) if (same_main(&cands[order[x]], &cands[best])) { best = order[x]; break; }
        Cand* B = &cands[best];
        for (int i = 0; i < nc; i++) {
            lg(r, "  %s %-28s CRC NG %s%lu / L4 NG %lu\n", (i == best) ? "*" : " ", cands[i].tag,
               cands[i].crc.table ? "" : "(no table) ", (unsigned long) cands[i].crc.ng, (unsigned long) cands[i].iv[3].ng);
        }
        snprintf(r->best_tag, sizeof(r->best_tag), "%s", B->tag);
        U32 ivng_all = B->iv[0].ng + B->iv[1].ng + B->iv[2].ng + B->iv[3].ng;
        if (!B->crc.table) {
            r->verdict = ASR_V_BADBLOCKS;
            snprintf(r->reason, sizeof(r->reason), "main block table unreadable");
        } else if (B->crc.ng > 0) {
            r->verdict = ASR_V_BADBLOCKS;
            int l = snprintf(r->reason, sizeof(r->reason), "%lu game block(s) with bad CRC16:", (unsigned long) B->crc.ng);
            for (U32 i = 0; i < B->crc.ng && l < (int) sizeof(r->reason) - 8; i++)
                l += snprintf(r->reason + l, sizeof(r->reason) - l, " %lu", (unsigned long) B->crc.bad[i]);
        } else if ((!B->pure && (B->unverified || B->fixed || !B->master_checked || B->hash_tree_ng)) ||
                   (B->pure && ivng_all)) {
            r->verdict = ASR_V_PARTIAL;
            snprintf(r->reason, sizeof(r->reason), "all CRC16 OK, but some parts could not be verified by IVFC hashes");
        } else {
            r->verdict = ASR_V_FULL;
            snprintf(r->reason, sizeof(r->reason), "IVFC hashes and all game block CRC16 match");
        }
        if (r->disa_header_broken && r->verdict == ASR_V_FULL) {
            r->verdict = ASR_V_PARTIAL;
            snprintf(r->reason, sizeof(r->reason), "DISA header broken: cannot tell which of the 2 save states is latest (data itself is consistent)");
        }
        r->used_previous_state = !B->latest;
        r->crc_blocks = B->crc.count; r->crc_bad = B->crc.ng;
        r->crc_fixed = B->pure ? 0 : (U32) B->fixed;
        r->unverified_blocks = B->pure ? 0 : B->unverified;
        r->main = B->main; r->main_size = B->main_len; B->main = NULL;
        for (int i = 0; i < nc; i++) {
            if (strcmp(cands[i].tag, "prev_state") == 0 && cands[i].main &&
                !(cands[i].main_len == r->main_size && memcmp(cands[i].main, r->main, r->main_size) == 0)) {
                r->prev = cands[i].main; r->prev_size = cands[i].main_len; cands[i].main = NULL;
            }
        }
        ret = 0;
    }
    for (int i = 0; i < nc; i++) free(cands[i].main);
    return ret;
oom:
    for (int i = 0; i < nc; i++) free(cands[i].main);
    snprintf(r->error, sizeof(r->error), "out of memory");
    return -1;
}

// ---------------------------------------------------------------------------
// entry
// ---------------------------------------------------------------------------
static void diag_blocks(AsrResult* r, const U8* m, U32 len, const char* tag);

int asr_run(const uint8_t* img_p, uint32_t img_size, uint64_t tid, int force_salvage,
            AsrResult* r, AsrProgressFn progress) {
    memset(r, 0, sizeof(AsrResult));
    r->verdict = ASR_V_FAILED;
    r->game_name = asr_game_name(tid);
    r->expected_main_size = asr_main_size_for(tid);
    if (!r->game_name) {
        snprintf(r->error, sizeof(r->error), "unsupported title %016llX", (unsigned long long) tid);
        return -1;
    }
    Sl img = { img_p, img_size };
    lg(r, "title %016llX (%s), save image 0x%lX bytes\n", (unsigned long long) tid, r->game_name, (unsigned long) img_size);
    if (!force_salvage) {
        prog(progress, "Normal mode: verifying DISA/DIFI/IVFC/CRC...");
        U8* m = NULL; U32 ml = 0;
        int nr = normal_mode(img, r->expected_main_size, r, &m, &ml);
        if (nr == 1) {
            r->mode = ASR_MODE_NORMAL;
            r->verdict = ASR_V_FULL;
            r->main = m; r->main_size = ml;
            snprintf(r->best_tag, sizeof(r->best_tag), "normal");
            snprintf(r->reason, sizeof(r->reason), "IVFC hashes and all game block CRC16 match");
            lg(r, "result: mode NORMAL, %s\n", asr_verdict_str(r->verdict));
            asr_diagnose(img_p, img_size, tid, r);
            return 0;
        }
        free(m);
        if (nr == -2) { asr_diagnose(img_p, img_size, tid, r); return -1; }
        lg(r, "normal mode not fully verified: %s -> entering salvage mode\n", r->normal_fail);
    }
    r->mode = ASR_MODE_SALVAGE;
    if (salvage_mode(img, r, progress) != 0) {
        r->verdict = ASR_V_FAILED;
        lg(r, "result: FAILED (%s)\n", r->error);
        asr_diagnose(img_p, img_size, tid, r);
        return -1;
    }
    if (r->main_size != r->expected_main_size) {
        lg(r, "warning: main size 0x%lX differs from expected 0x%lX\n", (unsigned long) r->main_size, (unsigned long) r->expected_main_size);
        if (r->verdict == ASR_V_FULL) {
            r->verdict = ASR_V_PARTIAL;
            snprintf(r->reason, sizeof(r->reason), "main size does not match this game");
        }
    }
    lg(r, "result: mode %s, %s, candidate %s, reason: %s\n", r->mode == ASR_MODE_NORMAL ? "NORMAL" : "SALVAGE",
       asr_verdict_str(r->verdict), r->best_tag, r->reason);
    if (r->main && r->mode == ASR_MODE_SALVAGE) diag_blocks(r, r->main, r->main_size, "output main");
    if (r->prev) diag_blocks(r, r->prev, r->prev_size, "output prev state");
    asr_diagnose(img_p, img_size, tid, r);
    return 0;
}


// ---------------------------------------------------------------------------
// Structural diagnostics for the text report (no key material, no save contents:
// only headers, sizes, offsets, hash/CRC results and file names).
// ---------------------------------------------------------------------------
static void diag_blocks(AsrResult* r, const U8* m, U32 len, const char* tag) {
    GBlk b[MAX_GBLK];
    int n = oras_blocks(m, len, b);
    if (n < 0) { lg(r, "[diag] %s block table: MISSING (no BEEF/FEEB footer)\n", tag); return; }
    lg(r, "[diag] %s block table: %d entries, CRC variant %s%s\n", tag, n,
       is_gen7_len(len) ? "Gen7 CRC16Invert" : "Gen6 CRC16-CCITT",
       is_gen7_len(len) ? " (signature block 36 checked with +0x100..+0x180 zeroed)" : "");
    U32 bad = 0;
    for (int i = 0; i < n; i++) {
        uint16_t c = block_crc(m, len, b[i].id, b[i].off, b[i].len);
        int ok = (c == b[i].ck);
        if (!ok) bad++;
        lg(r, "[diag]   blk %2lu off 0x%05lX len 0x%05lX stored %04X calc %04X %s\n",
           (unsigned long) b[i].id, (unsigned long) b[i].off, (unsigned long) b[i].len, b[i].ck, c, ok ? "OK" : "NG");
    }
    if (is_gen7_len(len)) {
        U32 expect = (len == 0x6BE00) ? 37 : 39;
        lg(r, "[diag] %s block count %d, expected %lu for this Gen7 size: %s\n", tag, n, (unsigned long) expect,
           ((U32) n == expect) ? "OK" : "MISMATCH");
        U32 ms = (len == 0x6BE00) ? 0x1200 : 0x1400;
        if (len > ms + 4) {
            U8 gb = m[ms + 4];
            const char* nm = (gb == 30) ? "Sun" : (gb == 31) ? "Moon" : (gb == 32) ? "Ultra Sun" : (gb == 33) ? "Ultra Moon" : "unknown";
            lg(r, "[diag] %s game byte @0x%lX = %u (%s)\n", tag, (unsigned long) (ms + 4), gb, nm);
        }
    } else if (len == 0x76000 && len > 0x14004) {
        lg(r, "[diag] %s game byte @0x14004 = %u\n", tag, m[0x14004]);
    }
    lg(r, "[diag] %s blocks with bad CRC: %lu / %d\n", tag, (unsigned long) bad, n);
}

static void diag_fs(AsrResult* r, Sl l4, U32 expected) {
    int e = 0;
    if (l4.n < 0x20 || memcmp(l4.p, "SAVE", 4) != 0) {
        lg(r, "[diag] SAVE FS: magic missing at start of IVFC L4 (L4 size 0x%llX)\n", (unsigned long long) l4.n);
        return;
    }
    U64 fi = rd64(l4, 8, &e);
    U32 data_bs = rd32(l4, fi + 0x04, &e);
    U64 fat_off = rd64(l4, fi + 0x28, &e);
    U32 fat_n = rd32(l4, fi + 0x30, &e);
    U64 data_off = rd64(l4, fi + 0x38, &e);
    U32 data_n = rd32(l4, fi + 0x40, &e);
    U32 file_blk = rd32(l4, fi + 0x58, &e);
    U32 file_max = rd32(l4, fi + 0x60, &e);
    if (e) { lg(r, "[diag] SAVE FS: header truncated\n"); return; }
    lg(r, "[diag] SAVE FS: L4 size 0x%llX, fsinfo@0x%llX, data block 0x%lX, FAT@0x%llX n 0x%lX, data@0x%llX n 0x%lX, file table blk %lu, max files %lu\n",
       (unsigned long long) l4.n, (unsigned long long) fi, (unsigned long) data_bs, (unsigned long long) fat_off,
       (unsigned long) fat_n, (unsigned long long) data_off, (unsigned long) data_n, (unsigned long) file_blk, (unsigned long) file_max);
    if (!data_bs || data_bs > 0x10000 || file_max > 4096) { lg(r, "[diag] SAVE FS: implausible sizes\n"); return; }
    Fs fs;
    memset(&fs, 0, sizeof(fs));
    fs.l4 = l4; fs.data_bs = data_bs; fs.fat_n = fat_n; fs.data_off = data_off;
    fs.fat = sub(l4, fat_off, ((U64) fat_n + 1) * 8);
    fs.data = sub(l4, data_off, (U64) data_n * data_bs);
    U64 ftab_len = 0;
    U8* ftab = fs_read_chain(&fs, file_blk, ((U64) file_max + 2) * 0x30, &ftab_len);
    if (!ftab) { lg(r, "[diag] SAVE FS: file table chain unreadable\n"); return; }
    int nfiles = 0, found_main = 0;
    for (U64 i = 1; i < (U64) file_max + 2; i++) {
        if ((i + 1) * 0x30 > ftab_len) break;
        const U8* ent = ftab + i * 0x30;
        Sl es = { ent, 0x30 };
        U32 parent = rd32(es, 0, &e);
        char nm[17];
        int nl = 0;
        for (int k = 0; k < 16 && ent[4 + k]; k++) { U8 ch = ent[4 + k]; nm[nl++] = (ch >= 0x20 && ch < 0x7F) ? (char) ch : '?'; }
        nm[nl] = 0;
        if (!parent && !nl) continue;
        U32 blk = rd32(es, 0x1C, &e);
        U64 sz = rd64(es, 0x20, &e);
        nfiles++;
        lg(r, "[diag]   file[%llu] parent %lu \"%s\" first block 0x%lX size 0x%llX\n", (unsigned long long) i,
           (unsigned long) parent, nm, (unsigned long) blk, (unsigned long long) sz);
        if (parent && nl == 4 && memcmp(nm, "main", 4) == 0) {
            found_main = 1;
            lg(r, "[diag] main size found 0x%llX, expected 0x%lX for this title: %s\n", (unsigned long long) sz,
               (unsigned long) expected, (sz == expected) ? "match" : "MISMATCH");
            if (blk != 0x80000000u && sz && sz <= 0x200000) {
                U64 ml = 0;
                U8* m = fs_read_chain(&fs, blk, sz, &ml);
                if (m) { diag_blocks(r, m, (U32) ml, "latest(current copy)"); free(m); }
                else lg(r, "[diag] main FAT chain broken\n");
            }
        }
    }
    free(ftab);
    if (!found_main) lg(r, "[diag] file \"main\" NOT found (%d file entries)\n", nfiles);
}

void asr_diagnose(const uint8_t* img_p, uint32_t img_size, uint64_t tid, AsrResult* r) {
    Sl img = { img_p, img_size };
    U8 h[32];
    int e = 0;
    U32 expected = asr_main_size_for(tid);
    lg(r, "---- structural diagnostics ----\n");
    lg(r, "[diag] decrypted image size 0x%lX -> %s\n", (unsigned long) img_size,
       (img_size == 0xFE000) ? "0xFE000: SPI flash cart, wear leveling already resolved by GM9" :
       (img_size == 0x100000) ? "0x100000: CARD2 cart (no wear leveling), or full-size image" : "other size (e.g. SD title save of a digital game, or a small save chip)");
    {
        // quick signature of the header area: an all-0xFF / undecrypted image is easy to spot
        U32 ff = 0, zz = 0;
        for (U32 i = 0; i < 0x1000 && i < img_size; i++) { if (img_p[i] == 0xFF) ff++; if (img_p[i] == 0) zz++; }
        lg(r, "[diag] first 0x1000 bytes: 0xFF %lu, 0x00 %lu\n", (unsigned long) ff, (unsigned long) zz);
    }
    Sl hd = sub(img, 0x100, 0x100);
    if (hd.n < 0x100 || memcmp(hd.p, "DISA", 4) != 0) {
        lg(r, "[diag] DISA magic at 0x100: MISSING (decryption failed, wrong layout, or not a save image)\n");
        lg(r, "---- end diagnostics ----\n");
        return;
    }
    U32 ver = rd32(hd, 0x04, &e), pc = rd32(hd, 0x08, &e);
    U64 sec_off = rd64(hd, 0x10, &e), pri_off = rd64(hd, 0x18, &e), tsz = rd64(hd, 0x20, &e);
    U64 a_doff = rd64(hd, 0x28, &e), a_dsz = rd64(hd, 0x30, &e), b_doff = rd64(hd, 0x38, &e), b_dsz = rd64(hd, 0x40, &e);
    U64 a_off = rd64(hd, 0x48, &e), a_sz = rd64(hd, 0x50, &e), b_off = rd64(hd, 0x58, &e), b_sz = rd64(hd, 0x60, &e);
    int active = hd.p[0x68];
    lg(r, "[diag] DISA: magic OK, version 0x%lX, partitions %lu, active flag %d\n", (unsigned long) ver, (unsigned long) pc, active);
    lg(r, "[diag] DISA: secondary table @0x%llX, primary table @0x%llX, table size 0x%llX\n",
       (unsigned long long) sec_off, (unsigned long long) pri_off, (unsigned long long) tsz);
    lg(r, "[diag] DISA: part A desc @0x%llX size 0x%llX, part A @0x%llX size 0x%llX\n",
       (unsigned long long) a_doff, (unsigned long long) a_dsz, (unsigned long long) a_off, (unsigned long long) a_sz);
    lg(r, "[diag] DISA: part B desc @0x%llX size 0x%llX, part B @0x%llX size 0x%llX\n",
       (unsigned long long) b_doff, (unsigned long long) b_dsz, (unsigned long long) b_off, (unsigned long long) b_sz);
    if (tsz == 0 || tsz > 0x10000) { lg(r, "[diag] table size implausible\n---- end diagnostics ----\n"); return; }
    for (int t = 0; t < 2; t++) {
        U64 to = t ? pri_off : sec_off;
        Sl tb = sub(img, to, tsz);
        sha_sl(h, tb);
        int ok = (tb.n == tsz) && memcmp(h, hd.p + 0x6C, 32) == 0;
        lg(r, "[diag] %s table @0x%llX: readable 0x%llX/0x%llX bytes, SHA-256 %s%s\n", t ? "primary" : "secondary",
           (unsigned long long) to, (unsigned long long) tb.n, (unsigned long long) tsz, ok ? "OK" : "NG",
           (to == ((active == 1) ? sec_off : pri_off)) ? " (active)" : "");
    }
    U64 t_off = (active == 1) ? sec_off : pri_off;
    {
        sha_sl(h, sub(img, t_off, tsz));
        if (memcmp(h, hd.p + 0x6C, 32) != 0) {
            U64 other = (t_off == sec_off) ? pri_off : sec_off;
            sha_sl(h, sub(img, other, tsz));
            if (memcmp(h, hd.p + 0x6C, 32) == 0) t_off = other;
        }
    }
    Sl table = sub(img, t_off, tsz);
    Sl desc = sub(table, a_doff, a_dsz);
    Geo g;
    if (!parse_difi(desc, &g, 0)) {
        lg(r, "[diag] DIFI/IVFC/DPFS descriptor of partition A unreadable (desc 0x%llX bytes, table used @0x%llX)\n",
           (unsigned long long) desc.n, (unsigned long long) t_off);
        lg(r, "---- end diagnostics ----\n");
        return;
    }
    lg(r, "[diag] DIFI: OK, L1 selector %d, external L4 %s @0x%llX, master hash %llu bytes\n", g.l1sel,
       g.ext_l4 ? "yes" : "no", (unsigned long long) g.ext_l4_off, (unsigned long long) g.master.n);
    for (int i = 0; i < 4; i++)
        lg(r, "[diag]   IVFC L%d: offset 0x%llX size 0x%llX block 2^%lu\n", i + 1, (unsigned long long) g.lv[i].o,
           (unsigned long long) g.lv[i].s, (unsigned long) g.lv[i].g);
    for (int i = 0; i < 3; i++)
        lg(r, "[diag]   DPFS L%d: offset 0x%llX size 0x%llX block 2^%lu\n", i + 1, (unsigned long long) g.dl[i].o,
           (unsigned long long) g.dl[i].s, (unsigned long) g.dl[i].g);
    if (g.l1sel > 1) lg(r, "[diag] L1 selector > 1: invalid\n");
    if (a_off > img.n || a_sz > img.n - a_off || !a_sz) { lg(r, "[diag] partition A outside image\n---- end diagnostics ----\n"); return; }
    Part P;
    if (!part_init(&P, img, a_off, a_sz, &g)) { lg(r, "[diag] out of memory in diagnostics\n"); return; }
    U8* sel = (U8*) malloc(P.nb3 ? P.nb3 : 1);
    U8* L3buf = (U8*) malloc(P.s3 ? P.s3 : 1);
    if (!sel || !L3buf) { free(sel); free(L3buf); part_free(&P); lg(r, "[diag] out of memory in diagnostics\n"); return; }
    lg(r, "[diag] DPFS L3 copies: copy0 0x%llX bytes, copy1 0x%llX bytes, blocks %lu, both complete: %s\n",
       (unsigned long long) P.L3c[0].n, (unsigned long long) P.L3c[1].n, (unsigned long) P.nb3, P.full ? "yes" : "no");
    selection(&P, (g.l1sel > 1) ? 0 : g.l1sel, -1, -1, sel);
    IvRes iv[4];
    ivfc_eval(&P, sel, g.master, 1, L3buf, iv);
    for (int i = 0; i < 4; i++)
        lg(r, "[diag]   IVFC L%d check (current selection): blocks %lu ok %lu ng %lu unhashed %lu\n", i + 1,
           (unsigned long) iv[i].blocks, (unsigned long) iv[i].ok, (unsigned long) iv[i].ng, (unsigned long) iv[i].zero);
    U64 l3n = assemble(&P, sel, L3buf);
    Sl L3 = { L3buf, l3n };
    diag_fs(r, level_bytes(&P, L3, 3), expected);
    free(sel); free(L3buf); part_free(&P);
    lg(r, "---- end diagnostics ----\n");
}

void asr_result_free(AsrResult* r) {
    free(r->main); r->main = NULL;
    free(r->prev); r->prev = NULL;
    free(g_scratch); g_scratch = NULL; g_scratch_size = 0;
}

// ---------------------------------------------------------------------------
// SPI flash wear leveling (CARD1). Port of GM9 save_ctr.c InitSaveWearLeveling()
// and the Python tool's parse_wear_leveling(). Output is the encrypted logical image;
// unused virtual sectors become 0xFF (GM9 ReadDecryptedCard1Save does the same).
// ---------------------------------------------------------------------------
static uint16_t crc16_gm9(const U8* b, U32 n) {
    // CRC-16/MODBUS variant as in GM9 crc16_quick (word-wise nibble table)
    static const uint16_t tab[16] = { 0x0000, 0xCC01, 0xD801, 0x1400, 0xF001, 0x3C00, 0x2800, 0xE401,
                                      0xA001, 0x6C00, 0x7800, 0xB401, 0x5000, 0x9C01, 0x8801, 0x4400 };
    uint16_t crc = 0xFFFF;
    for (U32 i = 0; i + 1 < n; i += 2) {
        uint16_t cur = (uint16_t) (b[i] | (b[i+1] << 8));
        for (int k = 0; k < 4; k++)
            crc = (uint16_t) ((crc >> 4) ^ tab[crc & 0xF] ^ tab[(cur >> (4 * k)) & 0xF]);
    }
    return crc;
}

typedef struct { U8 rc, used, phys; } WlEnt;

static int wl_parse(const U8* raw, U32 raw_size, U32 ho, WlEnt* ent, U32* nbm_out, int* ver, U32* applied_out, U32* flush, U32* minrc) {
    U32 n_phys = raw_size / 0x1000;
    U32 nbm = n_phys - 1;
    int v; U32 bm_size;
    if (n_phys > 128) { v = 2; bm_size = 0x400; }
    else { v = 1; bm_size = 8 + nbm * 10 + 2; }
    if (ho + 0x1000 > raw_size) return 0;
    const U8* bm = raw + ho;
    uint16_t stored = (uint16_t) (bm[bm_size - 2] | (bm[bm_size - 1] << 8));
    if (crc16_gm9(bm, bm_size - 2) != stored) return 0;
    for (U32 i = 0; i < nbm; i++) {
        if (v == 2) {
            U8 b0 = bm[8 + 2*i], b1 = bm[9 + 2*i];
            ent[i].rc = b0 & 0x7F; ent[i].used = b0 >> 7; ent[i].phys = b1;
        } else {
            U8 b0 = bm[8 + 10*i], rc = bm[9 + 10*i];
            ent[i].rc = rc; ent[i].used = b0 >> 7; ent[i].phys = b0 & 0x7F;
        }
    }
    const U8* j = raw + ho + bm_size;
    U32 nj = (0x1000 - bm_size) / 32;
    U32 idx = 0, applied = 0;
    for (; idx < nj; idx++) {
        const U8* e = j + idx * 32;
        U8 src_v = e[0], dst_v = e[1], dst_p = e[2], src_p = e[3], ndrc = e[4], src_rc = e[5];
        if (dst_p) {
            if (src_v >= nbm) break;
            ent[src_v].rc = ndrc; ent[src_v].used = 1; ent[src_v].phys = dst_p;
            if (dst_p != src_p && dst_v < nbm) { ent[dst_v].rc = src_rc; ent[dst_v].used = 0; ent[dst_v].phys = src_p; }
            applied++;
        }
    }
    for (U32 k = idx; k < nj; k++) {
        const U8* e = j + k * 32;
        for (int q = 0; q < 32; q++) if (e[q] != 0xFF) return 0;
    }
    *nbm_out = nbm; *ver = v; *applied_out = applied;
    *flush = (U32) bm[0] | ((U32) bm[1] << 8) | ((U32) bm[2] << 16) | ((U32) bm[3] << 24);
    *minrc = (U32) bm[4] | ((U32) bm[5] << 8) | ((U32) bm[6] << 16) | ((U32) bm[7] << 24);
    return 1;
}

int asr_spi_detect(const uint8_t* raw, uint32_t raw_size) {
    if (raw_size < 0x3000 || (raw_size % 0x1000)) return 0;
    WlEnt* ent = (WlEnt*) malloc(sizeof(WlEnt) * (raw_size / 0x1000));
    if (!ent) return 0;
    U32 a, b, c, d; int v;
    int ok = wl_parse(raw, raw_size, 0, ent, &a, &v, &b, &c, &d) || wl_parse(raw, raw_size, 0x1000, ent, &a, &v, &b, &c, &d);
    free(ent);
    return ok;
}

int asr_spi_unmap(const uint8_t* raw, uint32_t raw_size, uint8_t* out, uint32_t* out_size, uint32_t info[6]) {
    if (raw_size < 0x3000 || (raw_size % 0x1000)) return -1;
    WlEnt* ent = (WlEnt*) malloc(sizeof(WlEnt) * (raw_size / 0x1000));
    if (!ent) return -2;
    U32 nbm = 0, applied = 0, flush = 0, minrc = 0, ho = 0; int v = 0;
    if (!wl_parse(raw, raw_size, 0, ent, &nbm, &v, &applied, &flush, &minrc)) {
        ho = 0x1000;
        if (!wl_parse(raw, raw_size, 0x1000, ent, &nbm, &v, &applied, &flush, &minrc)) { free(ent); return -3; }
    }
    U32 n_phys = raw_size / 0x1000;
    U32 logical = (n_phys - 2) * 0x1000;
    U32 unused = 0;
    for (U32 vs = 0; vs < logical / 0x1000; vs++) {
        if (ent[vs].used) {
            U32 phys = ent[vs].phys;
            if ((U64) phys * 0x1000 + 0x1000 > raw_size) { free(ent); return -4; }
            memcpy(out + vs * 0x1000, raw + phys * 0x1000, 0x1000);
        } else {
            memset(out + vs * 0x1000, 0xFF, 0x1000);
            unused++;
        }
    }
    if (out_size) *out_size = logical;
    if (info) { info[0] = v; info[1] = ho; info[2] = applied; info[3] = flush; info[4] = minrc; info[5] = unused; }
    free(ent);
    return 0;
}

// ---------------------------------------------------------------------------
// generic mode: every file of the SAVE file system, rated by the IVFC hash tree only
// ---------------------------------------------------------------------------
#define GEN_MAX_ENTRIES 4096
#define GEN_MAX_FILE    0x4000000U
#define GEN_MAX_DATA    0x4000000U

typedef struct {
    AsrGenFile* f;
    U32 n, cap;
    U8* data;
    U32 dlen, dcap;
    U32 n_full, n_prev, n_unv, unv_bytes;
    int a_ok;     // partition A (the save data) was read
    int meta_bad; // file system metadata or the hash tree could not be verified in some partition
    int clean;    // no IVFC mismatch anywhere (normal mode result)
} GenSet;

static void gs_free(GenSet* s) { free(s->f); free(s->data); memset(s, 0, sizeof(*s)); }

static AsrGenFile* gs_add(GenSet* s) {
    if (s->n >= GEN_MAX_ENTRIES) return NULL;
    if (s->n == s->cap) {
        U32 nc = s->cap ? s->cap * 2 : 32;
        AsrGenFile* t = (AsrGenFile*) realloc(s->f, nc * sizeof(AsrGenFile));
        if (!t) return NULL;
        s->f = t; s->cap = nc;
    }
    AsrGenFile* f = &s->f[s->n++];
    memset(f, 0, sizeof(*f));
    return f;
}

static int gs_reserve(GenSet* s, U32 n, U32* off) {
    if (n > GEN_MAX_DATA - s->dlen) return 0;
    if (s->dlen + n > s->dcap) {
        U32 nc = s->dcap ? s->dcap * 2 : 0x10000;
        while (nc < s->dlen + n) nc *= 2;
        U8* t = (U8*) realloc(s->data, nc);
        if (!t) return 0;
        s->data = t; s->dcap = nc;
    }
    memset(s->data + s->dlen, 0, n);
    *off = s->dlen;
    s->dlen += n;
    return 1;
}

static void add_range(AsrGenFile* f, U64 start, U64 len) {
    f->unv_bytes += (U32) len;
    if (f->n_rng && f->rng[f->n_rng - 1][0] + f->rng[f->n_rng - 1][1] == start) { f->rng[f->n_rng - 1][1] += (U32) len; return; }
    if (f->n_rng < 6) { f->rng[f->n_rng][0] = (U32) start; f->rng[f->n_rng][1] = (U32) len; f->n_rng++; return; }
    f->rng[5][1] = (U32) (start + len - f->rng[5][0]); // out of slots: widen the last range
}

typedef struct {
    GenSet* s;
    Sl l4;
    U8* bq;           // per IVFC L4 block: bit0 = not verified, bit1 = taken from the other DPFS copy
    U32 nb4, sh4;
    Fs fs;
    int tree_bad, meta_unv, meta_rec;
    const char* pfx;
    U32 dir_max, file_max, visited;
    U8* dtab; U64 dlen;
    U8* ftab; U64 flen;
} GCtx;

static U8 gq_range(const GCtx* g, U64 off, U64 len) {
    if (!len) return 0;
    U64 b0 = off >> g->sh4, b1 = (off + len - 1) >> g->sh4;
    U8 q = 0;
    if (b1 >= g->nb4) { q = 1; if (b0 >= g->nb4) return q; b1 = g->nb4 - 1; }
    for (U64 b = b0; b <= b1; b++) q |= g->bq[b];
    return q;
}

static U8 chain_q(const GCtx* g, U32 start) {
    U32 nb = 0;
    U32* bl = fs_chain(&g->fs, start, &nb);
    if (!bl) return 1;
    U8 q = 0;
    for (U32 i = 0; i < nb; i++) q |= gq_range(g, g->fs.data_off + (U64) bl[i] * g->fs.data_bs, g->fs.data_bs);
    free(bl);
    return q;
}

static void gen_name(char* out, const U8* nm, U32 idx) {
    int n = 16, o = 0;
    while (n > 0 && nm[n - 1] == 0) n--;
    for (int i = 0; i < n; i++) {
        U8 c = nm[i];
        out[o++] = (c < 0x20 || c > 0x7E || strchr("\\/:*?\"<>|", c)) ? '_' : (char) c;
    }
    out[o] = 0;
    if (o && (out[o - 1] == '.' || out[o - 1] == ' ')) out[o - 1] = '_';
    if (!o || !strcmp(out, ".") || !strcmp(out, "..")) snprintf(out, 20, "_entry%lu", (unsigned long) idx);
}

// verdict of one file from its block flags
static void gen_rate(const GCtx* g, AsrGenFile* f, U8 q, int why) {
    if (!why && (q & 1)) why = ASR_WHY_DATA;
    if (!why && g->meta_unv) why = ASR_WHY_META;
    if (!why && g->tree_bad) why = ASR_WHY_TREE;
    f->why = (U8) why;
    if (why) { f->verdict = ASR_FV_UNV; g->s->n_unv++; g->s->unv_bytes += f->unv_bytes; }
    else if ((q & 2) || g->meta_rec) { f->verdict = ASR_FV_PREV; g->s->n_prev++; }
    else { f->verdict = ASR_FV_FULL; g->s->n_full++; }
}

static void gen_file(GCtx* g, const char* path, U32 first, U64 size) {
    GenSet* s = g->s;
    AsrGenFile* f = gs_add(s);
    if (!f) return;
    snprintf(f->path, sizeof(f->path), "%s%s", g->pfx, path);
    U64 decl = (size > GEN_MAX_FILE) ? GEN_MAX_FILE : size;
    f->decl_size = (U32) decl;
    U32 nb = 0, bs = g->fs.data_bs;
    U32* bl = NULL;
    int why = 0;
    if (decl && first != 0x80000000u) {
        bl = fs_chain(&g->fs, first, &nb);
        if (!bl) why = ASR_WHY_CHAIN;
    }
    U64 take = decl;
    if (take > (U64) nb * bs) take = (U64) nb * bs;
    U32 off = 0;
    U8 q = 0;
    if (take && !gs_reserve(s, (U32) take, &off)) { free(bl); s->n--; return; }
    f->off = off; f->size = (U32) take;
    for (U64 i = 0; i * bs < take; i++) {
        U64 co = (U64) bl[i] * bs, n = take - i * bs;
        if (n > bs) n = bs;
        Sl x = sub(g->fs.data, co, n);
        memcpy(s->data + off + i * bs, x.p, x.n);
        U8 cq = gq_range(g, g->fs.data_off + co, n);
        if (x.n < n) cq |= 1;
        if (cq & 1) add_range(f, i * bs, n);
        q |= cq;
    }
    if (take < decl) { add_range(f, take, decl - take); if (!why) why = ASR_WHY_TRUNC; }
    free(bl);
    gen_rate(g, f, q, why);
}

static void gen_dir_entry(GCtx* g, const char* path) {
    AsrGenFile* f = gs_add(g->s);
    if (!f) return;
    snprintf(f->path, sizeof(f->path), "%s%s", g->pfx, path);
    f->is_dir = 1;
}

static U32 le32(const U8* p) { return (U32) p[0] | ((U32) p[1] << 8) | ((U32) p[2] << 16) | ((U32) p[3] << 24); }

static void gen_walk(GCtx* g, U32 d, char* path, int plen, int depth) {
    U32 maxd = g->dir_max + 1, maxf = g->file_max + 1;
    if (!d || d > maxd || (U64) (d + 1) * 0x28 > g->dlen || depth > 10 || plen > ASR_GEN_PATH - 40) return;
    const U8* de = g->dtab + (U64) d * 0x28;
    U32 f = le32(de + 0x1C);
    while (f && f <= maxf && (U64) (f + 1) * 0x30 <= g->flen && ++g->visited <= maxd + maxf + 4) {
        const U8* fe = g->ftab + (U64) f * 0x30;
        char nm[24];
        gen_name(nm, fe + 4, f);
        snprintf(path + plen, ASR_GEN_PATH - plen, "%s", nm);
        gen_file(g, path, le32(fe + 0x1C), (U64) le32(fe + 0x20) | ((U64) le32(fe + 0x24) << 32));
        f = le32(fe + 0x14);
    }
    U32 sd = le32(de + 0x18);
    while (sd && sd <= maxd && (U64) (sd + 1) * 0x28 <= g->dlen && ++g->visited <= maxd + maxf + 4) {
        const U8* se = g->dtab + (U64) sd * 0x28;
        char nm[24];
        gen_name(nm, se + 4, sd);
        int l = plen + snprintf(path + plen, ASR_GEN_PATH - plen, "%s", nm);
        gen_dir_entry(g, path);
        path[l++] = '/'; path[l] = 0;
        gen_walk(g, sd, path, l, depth + 1);
        path[plen] = 0;
        sd = le32(se + 0x14);
    }
}

// raw (non SAVE) partition payload: one file
static void gen_raw(GCtx* g, const char* name, U64 want) {
    GenSet* s = g->s;
    AsrGenFile* f = gs_add(s);
    if (!f) return;
    snprintf(f->path, sizeof(f->path), "%s%s", g->pfx, name);
    U64 take = g->l4.n < want ? g->l4.n : want;
    if (take > GEN_MAX_FILE) take = GEN_MAX_FILE;
    U32 off = 0;
    if (take && !gs_reserve(s, (U32) take, &off)) { s->n--; return; }
    if (take) memcpy(s->data + off, g->l4.p, take);
    f->off = off; f->size = f->decl_size = (U32) take;
    U8 q = 0;
    for (U32 b = 0; b < g->nb4; b++) {
        q |= g->bq[b];
        if (g->bq[b] & 1) add_range(f, (U64) b << g->sh4, 1ULL << g->sh4);
    }
    gen_rate(g, f, q, 0);
}

// One DISA partition: DPFS selection (+ automatic salvage), IVFC verification, file extraction.
// 0 = read, -1 = unusable, -2 = out of memory.
static int gen_partition(GenSet* s, AsrResult* r, Sl img, U64 p_off, U64 p_sz, const Geo* geo, int l1sel, Sl master,
                         int has_master, int salvage, int old_state, const char* pfx, const char* tag, U32* ivng_out) {
    Part P;
    for (int i = 0; i < 4; i++) if (geo->lv[i].g < 7 || geo->lv[i].g > 20) { lg(r, "  [%s] IVFC geometry unusable\n", tag); return -1; }
    if (geo->dl[2].s > img.n || geo->dl[2].s == 0 || geo->lv[3].s > MAX_LEVEL_SIZE) {
        lg(r, "  [%s] DPFS geometry unusable\n", tag); return -1;
    }
    if (!part_init(&P, img, p_off, p_sz, geo)) return -2;
    if (P.nb3 > 0x100000) { part_free(&P); lg(r, "  [%s] DPFS geometry unusable\n", tag); return -1; }
    U32 nb = P.nb3, sh4 = geo->lv[3].g;
    U64 bs4 = 1ULL << sh4, o4 = geo->lv[3].o, s4 = geo->lv[3].s;
    U32 nb4 = (U32) ((s4 + bs4 - 1) >> sh4);
    GCtx g;
    memset(&g, 0, sizeof(g));
    U8* cur_sel = (U8*) malloc(nb + 1);
    U8* sel = (U8*) malloc(nb + 1);
    U8* status = (U8*) malloc(nb + 1);
    U8* L3buf = (U8*) malloc(P.s3 ? P.s3 : 1);
    g.bq = (U8*) calloc(nb4 + 1, 1);
    int ret = -2;
    if (!cur_sel || !sel || !status || !L3buf || !g.bq || nb4 > 0x100000 || nb > 0x100000) goto out;
    selection(&P, l1sel, -1, -1, cur_sel);
    int tree_ng = 0;
    if (salvage) {
        if (salvage_partition(&P, cur_sel, sel, status, master, has_master, &tree_ng, L3buf) != 0) goto out;
    } else {
        memcpy(sel, cur_sel, nb);
    }
    IvRes iv[4];
    ivfc_eval(&P, sel, master, has_master, L3buf, iv);
    U32 ivng = iv[0].ng + iv[1].ng + iv[2].ng + iv[3].ng;
    U32 flips = 0;
    for (U32 j = 0; j < nb; j++) flips += (sel[j] != cur_sel[j]);
    *ivng_out += ivng;
    lg(r, "  [%s] IVFC ok/ng/unhashed: L1 %lu/%lu/%lu L2 %lu/%lu/%lu L3 %lu/%lu/%lu L4 %lu/%lu/%lu; DPFS blocks %lu, other copy used for %lu%s\n", tag,
       (unsigned long) iv[0].ok, (unsigned long) iv[0].ng, (unsigned long) iv[0].zero,
       (unsigned long) iv[1].ok, (unsigned long) iv[1].ng, (unsigned long) iv[1].zero,
       (unsigned long) iv[2].ok, (unsigned long) iv[2].ng, (unsigned long) iv[2].zero,
       (unsigned long) iv[3].ok, (unsigned long) iv[3].ng, (unsigned long) iv[3].zero,
       (unsigned long) nb, (unsigned long) flips, has_master ? "" : "; master hash unavailable");
    {
        U64 n3 = assemble(&P, sel, L3buf);
        Sl L3 = { L3buf, n3 };
        Sl l4 = level_bytes(&P, L3, 3);
        Sl l3h = level_bytes(&P, L3, 2);
        g.s = s; g.l4 = l4; g.nb4 = nb4; g.sh4 = sh4; g.pfx = pfx;
        g.tree_bad = !has_master || (iv[0].ng + iv[1].ng + iv[2].ng) != 0;
        for (U32 b = 0; b < nb4; b++) {
            int st = hash_status(l4, b, bs4, l3h);
            U8 q = 0;
            if (st == H_NG || (st == H_ZERO && !is_zero(sub(l4, (U64) b << sh4, bs4).p, sub(l4, (U64) b << sh4, bs4).n))) q |= 1;
            if (!geo->ext_l4) {
                U64 j0 = (o4 + ((U64) b << sh4)) / P.bs3, j1 = (o4 + ((U64) (b + 1) << sh4) - 1) / P.bs3;
                for (U64 j = j0; j <= j1 && j < nb; j++) if (sel[j] != cur_sel[j]) q |= 2;
            }
            g.bq[b] = q;
        }
        U32 tb[4];
        if (fs_open(l4, &g.fs, tb) != 0) {
            if (l4.n >= 4 && memcmp(l4.p, "SAVE", 4) == 0) { lg(r, "  [%s] SAVE header present but unreadable\n", tag); ret = -1; goto out; }
            lg(r, "  [%s] no SAVE file system in this partition -> extracting the raw IVFC data\n", tag);
            g.meta_rec = old_state;
            if (g.tree_bad) s->meta_bad = 1;
            char nm[24];
            snprintf(nm, sizeof(nm), "partition_%s.bin", tag);
            gen_raw(&g, nm, s4);
            ret = 0;
            goto out;
        }
        if (g.fs.data_bs < 0x80 || g.fs.data_bs > 0x10000 || (g.fs.data_bs & (g.fs.data_bs - 1)) || g.fs.fat_n > 0x100000 ||
            tb[1] > 0x10000 || tb[3] > 0x10000) {
            lg(r, "  [%s] SAVE FS parameters implausible\n", tag); ret = -1; goto out;
        }
        g.dir_max = tb[1]; g.file_max = tb[3];
        g.dtab = fs_read_chain(&g.fs, tb[0], ((U64) g.dir_max + 2) * 0x28, &g.dlen);
        g.ftab = fs_read_chain(&g.fs, tb[2], ((U64) g.file_max + 2) * 0x30, &g.flen);
        if (!g.dtab || !g.ftab) { lg(r, "  [%s] directory/file table chain broken\n", tag); ret = -1; goto out; }
        U8 mq = gq_range(&g, 0, g.fs.data_off) | chain_q(&g, tb[0]) | chain_q(&g, tb[2]);
        g.meta_unv = mq & 1; g.meta_rec = ((mq >> 1) & 1) | old_state;
        if (g.meta_unv || g.tree_bad) s->meta_bad = 1;
        if (g.meta_unv) lg(r, "  [%s] FS metadata (header/FAT/tables) failed IVFC verification\n", tag);
        char path[ASR_GEN_PATH];
        path[0] = 0;
        U32 n0 = s->n;
        gen_walk(&g, 1, path, 0, 0);
        lg(r, "  [%s] SAVE FS: block size 0x%lX, %lu entries listed (max dirs %lu, files %lu)\n", tag, (unsigned long) g.fs.data_bs,
           (unsigned long) (s->n - n0), (unsigned long) g.dir_max, (unsigned long) g.file_max);
        ret = 0;
    }
out:
    free(g.dtab); free(g.ftab); free(g.bq);
    free(cur_sel); free(sel); free(status); free(L3buf);
    part_free(&P);
    return ret;
}

// run partition A (and B if the DISA header has one) for one save state
static int gen_anchor(GenSet* s, AsrResult* r, Sl img, const DisaH* H, const Anchor* a, int salvage, U32* ivng) {
    char tag[8];
    *ivng = 0;
    int ra = gen_partition(s, r, img, H->a_off, H->a_sz, &a->geo, a->l1sel, a->master, a->has_master, salvage, !a->latest, "", "A", ivng);
    s->a_ok = (ra == 0);
    if (ra == -2) return -2;
    if (H->pcount > 1 && s->a_ok) {
        Geo gb;
        snprintf(tag, sizeof(tag), "B");
        if (parse_difi(sub(sub(img, a->toff, H->tsz), H->b_doff, H->b_dsz), &gb, 1)) {
            int rb = gen_partition(s, r, img, H->b_off, H->b_sz, &gb, a->inv ? 1 - gb.l1sel : gb.l1sel, gb.master,
                                   a->has_master, salvage, !a->latest, "partB/", tag, ivng);
            if (rb == -2) return -2;
            if (rb != 0) *ivng += 1;
        } else {
            lg(r, "  [B] partition B descriptor unreadable\n");
            *ivng += 1;
        }
    }
    return 0;
}

int asr_blank_kind(const uint8_t* p, uint32_t n) {
    if (!n) return 0;
    uint8_t a = p[0];
    if (a != 0xFF && a != 0x00) return 0;
    for (uint32_t i = 1; i < n; i++) if (p[i] != a) return 0;
    return a == 0xFF ? 1 : 2;
}

int asr_spi_version(const uint8_t* raw, uint32_t raw_size) {
    if (raw_size < 0x3000 || (raw_size % 0x1000)) return 0;
    WlEnt* ent = (WlEnt*) malloc(sizeof(WlEnt) * (raw_size / 0x1000));
    if (!ent) return 0;
    U32 a, b, c, d; int v = 0;
    int ok = wl_parse(raw, raw_size, 0, ent, &a, &v, &b, &c, &d) || wl_parse(raw, raw_size, 0x1000, ent, &a, &v, &b, &c, &d);
    free(ent);
    return ok ? v : 0;
}

const char* asr_file_verdict_str(int v) {
    return v == ASR_FV_FULL ? "FULLY VERIFIED" : v == ASR_FV_PREV ? "RECOVERED FROM PREVIOUS COPY (verified)" : "UNVERIFIED";
}

const char* asr_why_str(int why) {
    switch (why) {
        case ASR_WHY_DATA: return "data blocks do not match the IVFC hashes";
        case ASR_WHY_META: return "file system metadata could not be verified";
        case ASR_WHY_TREE: return "IVFC hash tree itself could not be verified";
        case ASR_WHY_TRUNC: return "file data is shorter than its size (broken block chain)";
        case ASR_WHY_CHAIN: return "block chain is broken, nothing extracted";
        default: return "";
    }
}

static void tp(AsrGenResult* G, size_t* len, size_t* cap, const char* fmt, ...) {
    char b[320];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(b, sizeof(b), fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    if ((size_t) n >= sizeof(b)) n = sizeof(b) - 1;
    if (*len + n + 1 > *cap) {
        size_t nc = *cap ? *cap * 2 : 2048;
        while (nc < *len + n + 1) nc *= 2;
        char* t = (char*) realloc(G->table, nc);
        if (!t) return;
        G->table = t; *cap = nc;
    }
    memcpy(G->table + *len, b, n);
    *len += n;
    G->table[*len] = 0;
}

// FAT is case-insensitive: entries whose path equals an earlier one (ignoring case) get a "~N" suffix
static void gen_dedupe(AsrGenFile* f, U32 n) {
    for (U32 i = 1; i < n; i++)
        for (U32 j = 0; j < i; j++)
            if (!strcasecmp(f[i].path, f[j].path)) {
                size_t l = strlen(f[i].path);
                if (l > ASR_GEN_PATH - 12) l = ASR_GEN_PATH - 12;
                snprintf(f[i].path + l, 12, "~%u", (unsigned) (i & 0xFFFF));
                j = (U32) -1;
            }
}

// compare two file lists by path: sets cmp (SAME / DIFF / ONLY) on both; returns 1 if the states differ at all
static int gen_compare(AsrGenFile* a, U32 na, const U8* da, AsrGenFile* b, U32 nb, const U8* db) {
    int diff = (na != nb);
    for (int pass = 0; pass < 2; pass++) {
        AsrGenFile *x = pass ? b : a, *y = pass ? a : b;
        U32 nx = pass ? nb : na, ny = pass ? na : nb;
        const U8 *dx = pass ? db : da, *dy = pass ? da : db;
        for (U32 i = 0; i < nx; i++) {
            x[i].cmp = ASR_CMP_ONLY;
            for (U32 k = 0; k < ny; k++) {
                if (strcmp(x[i].path, y[k].path)) continue;
                x[i].cmp = (x[i].is_dir == y[k].is_dir && x[i].size == y[k].size &&
                            (x[i].is_dir || !x[i].size || !memcmp(dx + x[i].off, dy + y[k].off, x[i].size))) ? ASR_CMP_SAME : ASR_CMP_DIFF;
                break;
            }
            diff |= (x[i].cmp != ASR_CMP_SAME);
        }
    }
    return diff;
}

static void gen_tab(AsrGenResult* G, size_t* len, size_t* cap, const AsrGenFile* fl, U32 n, U32 nd, U32 nf, U32 np, U32 nu) {
    tp(G, len, cap, "files: %lu (%lu directories): %lu FULLY VERIFIED, %lu RECOVERED FROM PREVIOUS COPY (verified), %lu UNVERIFIED\n",
       (unsigned long) (n - nd), (unsigned long) nd, (unsigned long) nf, (unsigned long) np, (unsigned long) nu);
    for (U32 i = 0; i < n; i++) {
        const AsrGenFile* f = &fl[i];
        if (i >= 400) { tp(G, len, cap, "  ... %lu more entries not listed\n", (unsigned long) (n - i)); break; }
        if (f->is_dir) { tp(G, len, cap, "  %-12s %s/\n", "(directory)", f->path); continue; }
        tp(G, len, cap, "  %-12s 0x%08lX  %s%s\n", f->verdict == ASR_FV_FULL ? "VERIFIED" : f->verdict == ASR_FV_PREV ? "PREV-COPY" : "UNVERIFIED",
           (unsigned long) f->size, f->path, f->cmp == ASR_CMP_SAME ? "  [same in the other state]" : f->cmp == ASR_CMP_DIFF ? "  [DIFFERS from the other state]" : f->cmp == ASR_CMP_ONLY ? "  [only in this state]" : "");
        if (f->decl_size != f->size) tp(G, len, cap, "      declared size 0x%lX, extracted 0x%lX\n", (unsigned long) f->decl_size, (unsigned long) f->size);
        if (f->verdict == ASR_FV_UNV) {
            tp(G, len, cap, "      why: %s; unverified bytes: %lu\n", asr_why_str(f->why), (unsigned long) f->unv_bytes);
            for (int k = 0; k < f->n_rng; k++)
                tp(G, len, cap, "      unverified range 0x%lX-0x%lX\n", (unsigned long) f->rng[k][0], (unsigned long) (f->rng[k][0] + f->rng[k][1] - 1));
        }
    }
}

static void gen_table(AsrGenResult* G) {
    size_t len = 0, cap = 0;
    if (G->n_alt) tp(G, &len, &cap, "== folder 'advanced save recovery': NEWEST save state (%s) ==\n", G->anchor);
    else if (G->r.used_previous_state) tp(G, &len, &cap, "== folder 'advanced save recovery': PREVIOUS (older) save state (%s), the newest could not be used ==\n", G->anchor);
    gen_tab(G, &len, &cap, G->files, G->n_files, G->n_dirs, G->n_full, G->n_prev, G->n_unv);
    if (G->n_alt) {
        tp(G, &len, &cap, "\n== folder 'advanced save recovery (prev state)': PREVIOUS save state (%s), complete copy ==\n", G->alt_anchor);
        gen_tab(G, &len, &cap, G->alt_files, G->n_alt, G->alt_dirs, G->alt_full, G->alt_prev, G->alt_unv);
    }
}

int asr_generic_run(const uint8_t* img_p, uint32_t img_size, uint64_t tid, int force_salvage,
                    AsrGenResult* G, AsrProgressFn progress) {
    memset(G, 0, sizeof(*G));
    AsrResult* r = &G->r;
    r->verdict = ASR_V_FAILED;
    Sl img = { img_p, img_size };
    lg(r, "generic mode: title %016llX, save image 0x%lX bytes\n", (unsigned long long) tid, (unsigned long) img_size);
    int bk = asr_blank_kind(img_p, img_size);
    if (bk) { snprintf(r->error, sizeof(r->error), "save image is blank (all 0x%02X): nothing to recover", bk == 1 ? 0xFF : 0x00); return -1; }
    int magic = img_size >= 0x104 && memcmp(img_p + 0x100, "DISA", 4) == 0;
    lg(r, "DISA magic at 0x100: %s\n", magic ? "present" : "MISSING");
    DisaH H;
    Anchor an[3];
    int na = 0;
    memset(&H, 0, sizeof(H));
    if (img_size < 0x2000 || make_anchors(img, r, "disa", &H, an, &na) != 0) {
        if (!r->error[0] || img_size < 0x2000) snprintf(r->error, sizeof(r->error), "no usable DISA save container%s", magic ? "" : " (unformatted save, wrong key/private header, or not a 3DS CTR save)");
        else if (!magic) snprintf(r->error + strlen(r->error), sizeof(r->error) - strlen(r->error), "; no DISA magic: unformatted save or wrong key/private header");
        return -1;
    }
    lg(r, "DISA: %d partition(s), %d save state(s) to analyse\n", H.pcount > 1 ? 2 : 1, na);
    GenSet res[3];
    memset(res, 0, sizeof(res));
    U32 ivng = 0;
    int mode_normal = 0, ma = -1, aa = -1;
    if (!force_salvage && !strcmp(an[0].tag, "latest")) {
        prog(progress, "Reading save file system...");
        if (gen_anchor(&res[0], r, img, &H, &an[0], 0, &ivng) == -2) { gs_free(&res[0]); snprintf(r->error, sizeof(r->error), "out of memory"); return -1; }
        if (res[0].a_ok && ivng == 0) { ma = 0; mode_normal = 1; }
        else {
            lg(r, "normal mode not clean (%s) -> automatic salvage mode\n", res[0].a_ok ? "IVFC hash mismatch" : "SAVE file system unreadable");
            gs_free(&res[0]);
        }
    }
    if (ma < 0) {
        // salvage: analyse every save state. main = the best "latest" state, alt = the previous state if it differs
        int L = -1, P = -1;
        for (int a = 0; a < na; a++) {
            char msg[64];
            snprintf(msg, sizeof(msg), "Salvage: analysing state %d/%d...", a + 1, na);
            prog(progress, msg);
            lg(r, "[salvage_%s]\n", an[a].tag);
            if (gen_anchor(&res[a], r, img, &H, &an[a], 1, &ivng) == -2) {
                for (int k = 0; k <= a; k++) gs_free(&res[k]);
                snprintf(r->error, sizeof(r->error), "out of memory");
                return -1;
            }
            if (!res[a].a_ok) continue;
            if (!an[a].latest) P = a;
            else if (L < 0 || res[a].meta_bad < res[L].meta_bad || (res[a].meta_bad == res[L].meta_bad &&
                     (res[a].n_unv < res[L].n_unv || (res[a].n_unv == res[L].n_unv && res[a].unv_bytes < res[L].unv_bytes)))) L = a;
        }
        ma = (L < 0 || (P >= 0 && !res[L].n && res[P].n)) ? P : L;
        if (ma >= 0 && ma == L && P >= 0) aa = P;
    }
    r->mode = mode_normal ? ASR_MODE_NORMAL : ASR_MODE_SALVAGE;
    if (ma < 0) {
        for (int k = 0; k < 3; k++) gs_free(&res[k]);
        snprintf(r->error, sizeof(r->error), "SAVE file system unreadable in every save state");
        return -1;
    }
    int best_a = ma;
    GenSet best = res[ma], alt;
    memset(&alt, 0, sizeof(alt));
    if (aa >= 0) alt = res[aa];
    for (int k = 0; k < 3; k++) if (k != ma && k != aa) gs_free(&res[k]);
    gen_dedupe(best.f, best.n);
    if (aa >= 0) {
        gen_dedupe(alt.f, alt.n);
        if (gen_compare(best.f, best.n, best.data, alt.f, alt.n, alt.data)) {
            lg(r, "[select] newest state (%s) -> main folder, previous state (%s) differs -> saved separately\n", an[ma].tag, an[aa].tag);
            snprintf(G->alt_anchor, sizeof(G->alt_anchor), "%s", an[aa].tag);
            G->alt_files = alt.f; G->n_alt = alt.n; G->alt_data = alt.data; G->alt_data_size = alt.dlen;
            G->alt_full = alt.n_full; G->alt_prev = alt.n_prev; G->alt_unv = alt.n_unv;
            for (U32 i = 0; i < alt.n; i++) G->alt_dirs += alt.f[i].is_dir;
        } else {
            lg(r, "[select] previous state (%s) is identical to the newest (%s): one copy only\n", an[aa].tag, an[ma].tag);
            for (U32 i = 0; i < best.n; i++) best.f[i].cmp = 0;
            gs_free(&alt);
        }
    }
    snprintf(G->anchor, sizeof(G->anchor), "%s", mode_normal ? "latest" : an[best_a].tag);
    snprintf(r->best_tag, sizeof(r->best_tag), "%s", G->anchor);
    G->files = best.f; G->n_files = best.n; G->data = best.data; G->data_size = best.dlen;
    G->n_full = best.n_full; G->n_prev = best.n_prev; G->n_unv = best.n_unv;
    int meta_bad = best.meta_bad;
    for (U32 i = 0; i < G->n_files; i++) G->n_dirs += G->files[i].is_dir;
    r->used_previous_state = !(mode_normal || an[best_a].latest);
    if (meta_bad && !G->n_unv) {
        r->verdict = ASR_V_PARTIAL;
        snprintf(r->reason, sizeof(r->reason), "file system metadata / hash tree could not be verified: the file list may be incomplete");
    } else if (G->n_unv) {
        r->verdict = ASR_V_PARTIAL;
        snprintf(r->reason, sizeof(r->reason), "%lu file(s) UNVERIFIED (IVFC hash tree only, no game knowledge)", (unsigned long) G->n_unv);
    } else if (G->n_prev) {
        r->verdict = ASR_V_PARTIAL;
        snprintf(r->reason, sizeof(r->reason), "all files verified, but %lu file(s) come from the previous copy (older data)", (unsigned long) G->n_prev);
    } else if (r->disa_header_broken || r->used_previous_state || (!mode_normal && strcmp(an[best_a].tag, "latest") != 0)) {
        r->verdict = ASR_V_PARTIAL;
        snprintf(r->reason, sizeof(r->reason), "all files verified, but the save state used is not confirmed to be the latest (damaged DISA header/table)");
    } else {
        r->verdict = ASR_V_FULL;
        snprintf(r->reason, sizeof(r->reason), "every data block matches the IVFC hash tree");
    }
    if (G->n_alt) {
        size_t l = strlen(r->reason);
        snprintf(r->reason + l, sizeof(r->reason) - l, "; the previous save state%s was saved separately", G->alt_unv ? "" : " (hash-verified)");
    }
    gen_table(G);
    return 0;
}

void asr_generic_free(AsrGenResult* G) {
    free(G->files); free(G->data); free(G->table); free(G->alt_files); free(G->alt_data);
    G->files = NULL; G->data = NULL; G->table = NULL; G->alt_files = NULL; G->alt_data = NULL;
    free(g_scratch); g_scratch = NULL; g_scratch_size = 0;
}

// ---------------------------------------------------------------------------
// Raw survey + salvage for NER Pokemon Recovery (asr6)
// ---------------------------------------------------------------------------
static U32 page_hash(const U8* p, U32 n) { U32 h = 2166136261u; for (U32 i = 0; i < n; i++) h = (h ^ p[i]) * 16777619u; return h; }

int asr_raw_survey(const uint8_t* raw, uint32_t size, AsrRawSurvey* s) {
    memset(s, 0, sizeof(*s));
    U32 np = size / ASR_RAW_PAGE;
    if (!np) return -1;
    s->pages = np;
    s->cls = (U8*) malloc(np);
    U32* hs = (U32*) malloc(np * sizeof(U32));
    if (!s->cls || !hs) { free(hs); free(s->cls); s->cls = NULL; return -1; }
    for (U32 i = 0; i < np; i++) {
        const U8* p = raw + (U64) i * ASR_RAW_PAGE;
        U32 seen[8] = { 0 }, distinct = 0;
        int ff = 1, zz = 1;
        for (U32 k = 0; k < ASR_RAW_PAGE; k++) {
            U8 b = p[k];
            if (!(seen[b >> 5] & (1u << (b & 31)))) { seen[b >> 5] |= 1u << (b & 31); distinct++; }
            ff &= (b == 0xFF); zz &= (b == 0x00);
        }
        hs[i] = 0;
        // 2 KiB of ciphertext has ~255.6 distinct byte values on average; plain save data has far fewer
        if (ff) s->cls[i] = ASR_PG_FF;
        else if (zz) s->cls[i] = ASR_PG_ZERO;
        else if (distinct >= 200) s->cls[i] = ASR_PG_CIPHER;
        else {
            // ciphertext, then unwritten 0xFF up to the end of the page: the last page of a written area
            U32 t = 0, hd = 0, hseen[8] = { 0 };
            while (t < ASR_RAW_PAGE && p[ASR_RAW_PAGE - 1 - t] == 0xFF) t++;
            U32 L = ASR_RAW_PAGE - t;
            for (U32 k = 0; k < L; k++) { U8 b = p[k]; if (!(hseen[b >> 5] & (1u << (b & 31)))) { hseen[b >> 5] |= 1u << (b & 31); hd++; } }
            // random bytes: L=32 -> ~30 distinct, L=256 -> ~162, L>=1024 -> ~251; require ~70% of that
            U32 need = (L >= 1024) ? 176 : (L >= 256) ? 113 + (L - 256) * 63 / 768 : L * 113 / 256;
            if (t >= 16 && L >= 32 && hd >= need) s->cls[i] = ASR_PG_PART;
            else { s->cls[i] = ASR_PG_LOW; hs[i] = page_hash(p, ASR_RAW_PAGE) | 1; }
        }
    }
    // the most frequent low-entropy page (a fixed response of the cart for whole NAND pages)
    U32 best = 0, best_n = 0;
    for (U32 i = 0; i < np; i++) {
        if (!hs[i]) continue;
        U32 c = 0;
        for (U32 j = 0; j < np; j++)
            if (hs[j] == hs[i] && !memcmp(raw + (U64) j * ASR_RAW_PAGE, raw + (U64) i * ASR_RAW_PAGE, ASR_RAW_PAGE)) c++;
        if (c > best_n) { best_n = c; best = i; }
        if (best_n * 2 > np) break;
    }
    if (best_n >= 4) {
        s->pattern_pages = best_n;
        memcpy(s->pattern_head, raw + (U64) best * ASR_RAW_PAGE, 8);
        for (U32 j = 0; j < np; j++)
            if (hs[j] == hs[best] && !memcmp(raw + (U64) j * ASR_RAW_PAGE, raw + (U64) best * ASR_RAW_PAGE, ASR_RAW_PAGE)) s->cls[j] = ASR_PG_PATTERN;
    }
    free(hs);
    for (U32 i = 0; i < np; i++) s->n[s->cls[i]]++;

    static const char* nm[ASR_PG_N] = { "ciphertext (looks like save data)", "fixed pattern", "all 0xFF (never written: normal)", "all 0x00", "other non-ciphertext", "ciphertext, then 0xFF (end of written data: normal)" };
    char* w = s->text;
    size_t left = sizeof(s->text);
    int l = snprintf(w, left, "raw survey (encrypted save as read from the cart, 0x%X-byte pages): %lu pages, ciphertext %lu (%lu%%), never written (0xFF) %lu (%lu%%), suspect %lu (%lu%%)\n",
        ASR_RAW_PAGE, (unsigned long) np, (unsigned long) (s->n[0] + s->n[ASR_PG_PART]), (unsigned long) ((s->n[0] + s->n[ASR_PG_PART]) * 100u / np),
        (unsigned long) s->n[ASR_PG_FF], (unsigned long) (s->n[ASR_PG_FF] * 100u / np),
        (unsigned long) ASR_PG_SUSPECT(s->n), (unsigned long) (ASR_PG_SUSPECT(s->n) * 100u / np));
    if (l > 0 && (size_t) l < left) { w += l; left -= l; }
    if (s->pattern_pages) {
        l = snprintf(w, left, "  fixed pattern page x%lu, starts %02X %02X %02X %02X %02X %02X %02X %02X\n", (unsigned long) s->pattern_pages,
            s->pattern_head[0], s->pattern_head[1], s->pattern_head[2], s->pattern_head[3],
            s->pattern_head[4], s->pattern_head[5], s->pattern_head[6], s->pattern_head[7]);
        if (l > 0 && (size_t) l < left) { w += l; left -= l; }
    }
    for (U32 i = 0; i < np && left > 80; ) {
        U32 j = i;
        while (j < np && s->cls[j] == s->cls[i]) j++;
        l = snprintf(w, left, "  0x%06lX-0x%06lX %s\n", (unsigned long) (i * ASR_RAW_PAGE), (unsigned long) (j * ASR_RAW_PAGE - 1), nm[s->cls[i]]);
        if (l > 0 && (size_t) l < left) { w += l; left -= l; }
        i = j;
    }
    return 0;
}

void asr_raw_free(AsrRawSurvey* s) { free(s->cls); s->cls = NULL; }

// PK6/PK7: 232-byte box entry, bytes 0x08..0xE7 encrypted with the LCRNG seeded by the encryption constant (0x00),
// checksum (0x06) = sum of the decrypted u16 words; the four 56-byte blocks are shuffled by ((EC >> 13) & 31) % 24.
static const U8 pkm_blockpos[24][4] = {
    {0,1,2,3},{0,1,3,2},{0,2,1,3},{0,3,1,2},{0,2,3,1},{0,3,2,1},{1,0,2,3},{1,0,3,2},{2,0,1,3},{3,0,1,2},{2,0,3,1},{3,0,2,1},
    {1,2,0,3},{1,3,0,2},{2,1,0,3},{3,1,0,2},{2,3,0,1},{3,2,0,1},{1,2,3,0},{1,3,2,0},{2,1,3,0},{3,1,2,0},{2,3,1,0},{3,2,1,0} };

int asr_pkm_valid(const uint8_t* p, uint32_t max_species) {
    if (p[4] || p[5]) return 0; // unused, always 0 in a real entry
    U32 ec = (U32) p[0] | ((U32) p[1] << 8) | ((U32) p[2] << 16) | ((U32) p[3] << 24);
    uint16_t ck = (uint16_t) (p[6] | (p[7] << 8));
    U32 seed = ec;
    uint16_t sum = 0, d[112];
    U32 nonzero = 0;
    for (U32 i = 0; i < 112; i++) {
        seed = seed * 0x41C64E6Du + 0x6073u;
        d[i] = (uint16_t) ((p[8 + 2*i] | (p[9 + 2*i] << 8)) ^ (seed >> 16));
        sum = (uint16_t) (sum + d[i]);
        nonzero |= d[i];
    }
    if (!nonzero || sum != ck) return 0;
    // species is the first word of block A; block A sits at position pkm_blockpos[sv][0] of the shuffled data
    U32 sv = ((ec >> 13) & 31) % 24;
    U32 species = d[pkm_blockpos[sv][0] * 28];
    return species >= 1 && species <= max_species;
}

static U32 pkm_max_species(U32 main_len) { return is_gen7_len(main_len) ? 807 : 721; }

// distinct valid entries in [p, p+n), skipping unreadable pages (bad, relative to base offset `at` of the image)
static U32 pkm_count(const U8* p, U32 n, U32 max_species, const U8* bad, U32 at, U32 bad_pages) {
    U32 found = 0, cap = 1024;
    U32* seen = (U32*) malloc(cap * sizeof(U32)); // offsets of accepted entries, for the duplicate check
    if (!seen) return 0;
    for (U32 o = 0; o + 232 <= n; o += 4) {
        if (bad) {
            U32 a = (at + o) / ASR_RAW_PAGE, b = (at + o + 231) / ASR_RAW_PAGE;
            if ((a < bad_pages && bad[a]) || (b < bad_pages && bad[b])) continue;
        }
        if (!asr_pkm_valid(p + o, max_species)) continue;
        int dup = 0;
        for (U32 k = 0; k < found && !dup; k++) dup = !memcmp(p + seen[k], p + o, 232);
        if (dup) continue;
        if (found == cap) break;
        seen[found++] = o;
    }
    free(seen);
    return found;
}

static int page_bad(const U8* bad, U32 bad_pages, U32 off) { U32 pg = off / ASR_RAW_PAGE; return bad && pg < bad_pages && bad[pg]; }

int asr_salvage(const uint8_t* img, uint32_t size, uint64_t tid, const uint8_t* bad, AsrSalvage* s) {
    memset(s, 0, sizeof(*s));
    U32 E = asr_main_size_for(tid);
    U32 bad_pages = (size + ASR_RAW_PAGE - 1) / ASR_RAW_PAGE;
    if (!E || size < E) {
        snprintf(s->text, sizeof(s->text), "salvage: not possible (unsupported title or image smaller than the main)\n");
        return -1;
    }
    U32 maxsp = pkm_max_species(E);
    s->pkm_image = pkm_count(img, size, maxsp, bad, 0, bad_pages);

    // copies of the main: the block table magic sits at main + E - 0x200 + 0x10 (Gen6) or + 0x14 (Gen7)
    U32 cand[4], cand_ok[4], nc = 0;
    for (U32 i = 0; i + 4 <= size && nc < 4; i += 4) {
        if (memcmp(img + i, "BEEF", 4) && memcmp(img + i, "FEEB", 4)) continue;
        if (page_bad(bad, bad_pages, i)) continue;
        for (U32 mo = 0x10; mo <= 0x14; mo += 4) {
            if (i < E - 0x200 + mo) continue;
            U32 st = i - (E - 0x200 + mo);
            if ((U64) st + E > size) continue;
            GBlk b[MAX_GBLK];
            int n = oras_blocks(img + st, E, b);
            if (n < 8) continue;
            int dup = 0;
            for (U32 k = 0; k < nc; k++) dup |= (cand[k] == st);
            if (dup) continue;
            U32 ok = 0;
            for (int k = 0; k < n; k++) if (block_crc(img + st, E, b[k].id, b[k].off, b[k].len) == b[k].ck) ok++;
            cand[nc] = st; cand_ok[nc] = ok; nc++;
            break;
        }
    }
    s->copies = nc;
    int l;
    if (!nc) {
        snprintf(s->text, sizeof(s->text),
            "salvage: no copy of the main found (its block table is not in a readable part of the save)\n"
            "salvage: Pokemon with a valid checksum in the readable image: %lu (positions unknown)\n", (unsigned long) s->pkm_image);
        return 0;
    }
    // best copy first (most blocks with a matching CRC16, then the lowest offset)
    for (U32 a = 0; a < nc; a++) for (U32 b2 = a + 1; b2 < nc; b2++)
        if (cand_ok[b2] > cand_ok[a] || (cand_ok[b2] == cand_ok[a] && cand[b2] < cand[a])) {
            U32 t = cand[a]; cand[a] = cand[b2]; cand[b2] = t; t = cand_ok[a]; cand_ok[a] = cand_ok[b2]; cand_ok[b2] = t;
        }
    for (U32 k = 0; k < nc; k++) s->copy_off[k] = cand[k];

    U8* m = (U8*) malloc(E);
    if (!m) { snprintf(s->text, sizeof(s->text), "salvage: out of memory\n"); return -1; }
    // start page by page: the first copy whose page is readable, else 0x00
    for (U32 o = 0; o < E; ) {
        U32 n = ASR_RAW_PAGE - ((cand[0] + o) % ASR_RAW_PAGE);
        if (n > E - o) n = E - o;
        int done = 0;
        for (U32 k = 0; k < nc && !done; k++) {
            // a page boundary of the image may fall inside this run for another copy: check both ends
            if (page_bad(bad, bad_pages, cand[k] + o) || page_bad(bad, bad_pages, cand[k] + o + n - 1)) continue;
            memcpy(m + o, img + cand[k] + o, n);
            done = 1;
        }
        if (!done) { memset(m + o, 0, n); s->zero_bytes += n; }
        o += n;
    }
    // then block by block: a block whose CRC16 matches in some copy comes whole from that copy (best copy first).
    // Each copy is checked against its OWN block table when that is readable (the other DPFS copy can hold an older,
    // self-consistent state of a block); the rebuilt table then gets that block's CRC16, so the main stays consistent.
    GBlk b[MAX_GBLK];
    int nb = oras_blocks(m, E, b);
    if (nb < 0) nb = oras_blocks(img + cand[0], E, b);
    if (nb < 0) nb = 0;
    s->blocks = (U32) nb;
    U32 tpos = E - 0x200 + ((memcmp(m + E - 0x200 + 0x10, "BEEF", 4) && memcmp(m + E - 0x200 + 0x10, "FEEB", 4)) ? 0x14 : 0x10) + 4;
    for (int i = 0; i < nb; i++) {
        if (block_crc(m, E, b[i].id, b[i].off, b[i].len) == b[i].ck) { s->blocks_ok++; continue; }
        for (U32 k = 0; k < nc; k++) {
            const U8* c = img + cand[k];
            int readable = 1; // only readable bytes (a CRC match over unreadable pages would be a coincidence)
            for (U32 o = b[i].off; o < b[i].off + b[i].len && readable; o += 0x100) readable = !page_bad(bad, bad_pages, cand[k] + o);
            readable = readable && !page_bad(bad, bad_pages, cand[k] + b[i].off + b[i].len - 1);
            if (!readable) continue;
            uint16_t want = b[i].ck;
            GBlk ob[MAX_GBLK];
            int on = page_bad(bad, bad_pages, cand[k] + E - 0x200) ? -1 : oras_blocks(c, E, ob);
            if (on > i && ob[i].id == b[i].id && ob[i].off == b[i].off && ob[i].len == b[i].len) want = ob[i].ck;
            if (block_crc(c, E, b[i].id, b[i].off, b[i].len) != want) continue;
            memcpy(m + b[i].off, c + b[i].off, b[i].len);
            if (want != b[i].ck && tpos + 8 * (U32) i + 8 <= E) { m[tpos + 8*i + 6] = (U8) want; m[tpos + 8*i + 7] = (U8) (want >> 8); }
            s->blocks_ok++; s->blocks_other_copy += (k != 0);
            break;
        }
    }
    // recount the bytes that stayed unreadable (zero bytes may have been replaced by a whole block from another copy)
    s->zero_bytes = 0;
    for (U32 o = 0; o < E; o++) {
        int any = 0;
        for (U32 k = 0; k < nc && !any; k++) any = !page_bad(bad, bad_pages, cand[k] + o);
        if (!any) s->zero_bytes++;
    }
    s->main = m; s->main_size = E;
    s->pkm_main = pkm_count(m, E, maxsp, NULL, 0, 0);
    l = snprintf(s->text, sizeof(s->text),
        "salvage: copies of the main found by their block table: %lu (image offsets", (unsigned long) nc);
    for (U32 k = 0; k < nc && l > 0 && (size_t) l < sizeof(s->text); k++)
        l += snprintf(s->text + l, sizeof(s->text) - l, " 0x%lX", (unsigned long) cand[k]);
    if (l > 0 && (size_t) l < sizeof(s->text))
        snprintf(s->text + l, sizeof(s->text) - l, ")\n"
            "salvage: rebuilt main 0x%lX bytes: game blocks %lu, CRC16 OK %lu (from another copy: %lu), unreadable bytes set to 0x00: 0x%lX (%lu%%)\n"
            "salvage: Pokemon with a valid checksum: %lu in the rebuilt main, %lu in the readable image\n"
            "salvage: UNVERIFIED - open it with NER Pokemon Recovery or PKHeX; do not restore it to the game as is\n",
            (unsigned long) E, (unsigned long) s->blocks, (unsigned long) s->blocks_ok, (unsigned long) s->blocks_other_copy,
            (unsigned long) s->zero_bytes, (unsigned long) ((U64) s->zero_bytes * 100u / E),
            (unsigned long) s->pkm_main, (unsigned long) s->pkm_image);
    return 0;
}

void asr_salvage_free(AsrSalvage* s) { free(s->main); s->main = NULL; }

// ---------------------------------------------------------------------------
// asr7: no .dec.sav (GodMode9 could not set up the cart save crypto) and SD copies of cart dumps
// ---------------------------------------------------------------------------
static int hexval(char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

int asr_dump_name(const char* name, uint64_t* tid, char* base, size_t bsz) {
    U64 t = 0;
    size_t i, len = strlen(name);
    for (i = 0; i < 16; i++) {
        int v = (i < len) ? hexval(name[i]) : -1;
        if (v < 0) return 0;
        t = (t << 4) | (U64) v;
    }
    if (len < 19 || name[16] != '_' || (name[17] != 'v' && name[17] != 'V')) return 0;
    for (i = 18; i < len && name[i] >= '0' && name[i] <= '9'; i++);
    if (i == 18 || i > 23) return 0;
    int kind = !strcasecmp(name + i, ".dec.sav") ? ASR_DN_DEC : !strcasecmp(name + i, ".sav") ? ASR_DN_SAV : 0;
    if (!kind || i + 1 > bsz) return 0;
    if (base) { memcpy(base, name, i); base[i] = 0; }
    if (tid) *tid = t;
    return kind;
}

U32 asr_raw_compare(const uint8_t* a, const uint8_t* b, uint32_t size, uint32_t* first) {
    U32 n = 0;
    if (first) *first = 0;
    for (U32 o = 0; o < size; o += ASR_RAW_PAGE) {
        U32 k = (size - o < ASR_RAW_PAGE) ? size - o : ASR_RAW_PAGE;
        if (memcmp(a + o, b + o, k)) { if (!n && first) *first = o; n++; }
    }
    return n;
}

void asr_nodec_text(const AsrRawSurvey* sv, int reads, uint32_t ndiff, uint32_t first, char* rep, size_t rsz, char* brief, size_t bsz, int mode) {
    U32 np = sv->pages, nc = ASR_PG_SUSPECT(sv->n); // all-0xFF / PART pages: never written, normal on CARD2
    U32 pct[ASR_PG_N];
    for (int k = 0; k < ASR_PG_N; k++) pct[k] = np ? sv->n[k] * 100u / np : 0;
    pct[0] = np ? (sv->n[ASR_PG_CIPHER] + sv->n[ASR_PG_PART]) * 100u / np : 0;
    char regs[96] = "", *w = regs;
    U32 nreg = (np + 63) / 64, ndata = 0;
    // 128 KiB regions (64 pages): which of them hold ciphertext
    for (U32 r = 0; r < nreg && w < regs + sizeof(regs) - 8; r++) {
        U32 c = 0;
        for (U32 i = r * 64; i < np && i < r * 64 + 64; i++) c += (sv->cls[i] == ASR_PG_CIPHER) || (sv->cls[i] == ASR_PG_PART);
        if (c) { w += snprintf(w, regs + sizeof(regs) - w, " %lu", (unsigned long) r); ndata++; }
    }
    if (!ndata) snprintf(regs, sizeof(regs), " none");
    const char* verdict;
    if (sv->n[ASR_PG_FF] == np || sv->n[ASR_PG_ZERO] == np)
        verdict = "The save area is BLANK (all 0xFF or all 0x00): the game never saved, the save was erased,\n"
                  "or the cart returned no data at all. There is nothing to decrypt.\n";
    else if (reads == 2 && ndiff)
        verdict = "The two reads DIFFER: the cart does not return the same data twice. This points to a\n"
                  "CONTACT / COMMUNICATION problem (dirty or worn contacts, loose slot), not to the save itself.\n"
                  "Clean the contacts, re-insert and dump again. Do not trust any single read until two reads match.\n";
    else if (mode == 2)
        verdict = "SPI flash image: its wear-leveling map is plain text, so the page classes are for information only.\n";
    else if (reads == 2 && nc)
        verdict = "The two reads are IDENTICAL, but part of the save area is neither ciphertext nor unwritten (0xFF):\nthe cart returns "
                  "the same wrong data every time. This points to damage of the cart's memory or controller\n"
                  "(chip damage), or the save area really holds this data. Cleaning is unlikely to help,\n"
                  "but compare with a dump after cleaning anyway.\n";
    else if (reads == 2 && mode == 1)
        verdict = "The two reads are IDENTICAL and every written page looks like ciphertext: the raw read looks intact.\n"
                  "(all-0xFF pages are areas the game never wrote: normal on a CARD2 cart)\n";
    else if (reads == 2)
        verdict = "The two reads are IDENTICAL and the whole save area looks like ciphertext: the save data\n"
                  "itself looks intact. The missing .dec.sav then points to a HEADER-ONLY failure: GodMode9 could\n"
                  "not build the save key from the cart header / ExHeader / private header. Clean the contacts and\n"
                  "re-insert; or copy the .sav and -priv.bin to the SD card next to a .3ds/.trim.3ds dump of the SAME\n"
                  "game version (this or any other good cart) and run Advanced save recovery on the SD copy.\n";
    else
        verdict = "Only one read (file copy, not the cart): run this on the cart to compare two reads.\n";
    int l = snprintf(rep, rsz,
        "%s"
        "pages (0x%X bytes): %lu; ciphertext %lu%%, fixed pattern %lu%%, all 0x00 %lu%%, all 0xFF %lu%%, other %lu%%\n"
        "128 KiB regions with ciphertext (of %lu):%s\n",
        mode ? "--- raw read check (preflight) ---\n" : "--- asr7 raw diagnosis (no .dec.sav) ---\n", ASR_RAW_PAGE, (unsigned long) np, (unsigned long) pct[0], (unsigned long) pct[1], (unsigned long) pct[3],
        (unsigned long) pct[2], (unsigned long) pct[4], (unsigned long) nreg, regs);
    if (l > 0 && (size_t) l < rsz) {
        int m = (reads != 2) ? snprintf(rep + l, rsz - l, "two reads of the raw save: not done (file copy)\n") :
            ndiff ? snprintf(rep + l, rsz - l, "two reads of the raw save: DIFFERENT (%lu of %lu pages differ, first at 0x%lX)\n",
                (unsigned long) ndiff, (unsigned long) np, (unsigned long) first)
            : snprintf(rep + l, rsz - l, "two reads of the raw save: IDENTICAL (0 of %lu pages differ)\n", (unsigned long) np);
        if (m > 0) l += m;
    }
    if (l > 0 && (size_t) l < rsz) snprintf(rep + l, rsz - l, "%s", verdict);
    snprintf(brief, bsz, "Ciphertext %lu%%, pattern %lu%%,\n00: %lu%%, FF: %lu%%\n128K regions with data:%s\n%s",
        (unsigned long) pct[0], (unsigned long) pct[1], (unsigned long) pct[3], (unsigned long) pct[2], regs,
        reads != 2 ? "" : ndiff ? "2 reads DIFFER: contact problem?\n" : (mode == 2) ? "2 reads identical\n" : nc ? "2 reads identical: chip damage?\n" :
        mode ? "2 reads identical: raw read OK\n" : "2 reads identical: header problem?\n");
}
