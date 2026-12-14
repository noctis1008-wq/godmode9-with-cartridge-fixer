// Advanced Save Recovery (ASR) core - see asrcore.h
// C port of oras_gm9_save_tool.py (normal extraction + salvage mode).
// License: GPLv2 (same as GodMode9).
#include "asrcore.h"
#include <string.h>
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

// parse SAVE FS and locate file "main"; 0 on success
static int fs_parse(Sl l4, Fs* fs) {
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
    U32 file_blk = rd32(l4, fi + 0x58, &e);
    U32 file_max = rd32(l4, fi + 0x60, &e);
    if (e) return -1;
    fs->fat = sub(l4, fat_off, ((U64) fs->fat_n + 1) * 8);
    fs->data = sub(l4, fs->data_off, (U64) data_n * fs->data_bs);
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
    memcpy(H->hash, h.p + 0x6C, 32);
    H->has_hash = 1;
    if (e) return 0;
    if (!(H->tsz > 0 && H->tsz <= 0x1000 && H->sec_off < img.n && H->pri_off < img.n &&
          H->a_off <= img.n && H->a_sz <= img.n - H->a_off)) return 0;
    return 1;
}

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

typedef struct { const char* tag; Geo geo; int has_geo; Sl master; int has_master; int l1sel; int latest; } Anchor;

static int salvage_mode(Sl img, AsrResult* r, AsrProgressFn progress) {
    U8 h[32];
    DisaH H;
    int ret = -1;
    if (!parse_disa_header(img, &H)) {
        default_disa(&H);
        r->disa_header_broken = 1;
        lg(r, "[salvage] DISA header unreadable -> default ORAS/XY CARD2 layout\n");
    }
    struct { U64 off; int sha_ok; int geo_ok; Geo geo; } tb[2];
    Anchor an[3];
    int na = 0;
    int latest = 0, prev = 1;
  retry_layout:
    na = 0;
    U64 offs2[2] = { H.sec_off, H.pri_off };
    for (int t = 0; t < 2; t++) {
        Sl tt = sub(img, offs2[t], H.tsz);
        tb[t].off = offs2[t];
        tb[t].sha_ok = 0;
        if (H.has_hash) { sha_sl(h, tt); tb[t].sha_ok = memcmp(h, H.hash, 32) == 0; }
        tb[t].geo_ok = parse_difi(sub(tt, H.a_doff, H.a_dsz), &tb[t].geo, 1);
        lg(r, "[salvage] table 0x%llX: SHA-256 %s, DIFI %s\n", (unsigned long long) offs2[t],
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
        an[na++] = (Anchor) { "latest", tb[latest].geo, 1, tb[latest].geo.master, 1, tb[latest].geo.l1sel, 1 };
    } else {
        if (tb[latest].geo_ok)
            an[na++] = (Anchor) { "latest_unverified", tb[latest].geo, 1, tb[latest].geo.master, 1, tb[latest].geo.l1sel, 1 };
        if (tb[prev].geo_ok)
            an[na++] = (Anchor) { "latest_reconstructed", tb[prev].geo, 1, tb[prev].geo.master, 0, 1 - tb[prev].geo.l1sel, 1 };
        lg(r, "  latest partition table is damaged\n");
    }
    if (tb[prev].geo_ok)
        an[na++] = (Anchor) { "previous", tb[prev].geo, 1, tb[prev].geo.master, 1, tb[prev].geo.l1sel, 0 };
    if (!na && !r->disa_header_broken) {
        // C-port extension (python stops here): the DISA header parsed but points to garbage
        // -> retry with the known ORAS/XY CARD2 layout
        lg(r, "  no readable partition table via DISA header -> retrying with default ORAS/XY CARD2 layout\n");
        default_disa(&H);
        r->disa_header_broken = 1;
        r->layout_fallback = 1;
        goto retry_layout;
    }
    if (!na) {
        snprintf(r->error, sizeof(r->error), "both partition tables unreadable (DIFI broken)");
        return -1;
    }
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
       (img_size == 0x100000) ? "0x100000: CARD2 cart (no wear leveling), or full-size image" : "unexpected size");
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
