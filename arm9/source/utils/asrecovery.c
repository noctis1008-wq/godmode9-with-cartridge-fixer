// Advanced Save Recovery (ASR) - GodMode9 integration (asr8)
// One flow for every input: the inserted 3DS cartridge (C:/<name>.sav or -priv.bin; GodMode9's own on-console cart save
// crypto, gamecart/save_ctr.c, exposes the decrypted save as C:/<name>.dec.sav), the SD save of a digital title
// (A:/B:, read-only), or an SD copy of a cart dump (<TID>_v<NN>.dec.sav, or the encrypted .sav + .3ds + -priv.bin).
//   input -> one confirmation -> preflight (raw read check of the encrypted save, two reads on a cart) -> decrypt
//   -> recovery (Pokemon path: main + CRC16; generic mode: every file, IVFC hash tree) -> one result screen.
// Every run writes one folder 0:/gm9/out/ASR_<TID>_<time>/ (report.txt with the sections input / preflight / decrypt /
// recovery / outputs, and every by-product). Only a verified result goes to the Checkpoint folder
// 0:/3ds/Checkpoint/saves/<0xUNIQUE title>/advanced save recovery/. Never writes to the cart or next to the source files.
// License: GPLv2 (same as GodMode9).
#include "asrecovery.h"
#include "asrcore.h"
#include "fs.h"
#include "ui.h"
#include "sha.h"
#include "rtc.h"
#include "smdh.h"
#include "gameutil.h"
#include "fsdrive.h"
#include "fsutil.h"
#include <stdarg.h>

#define ASR_BUILD_TAG "GodMode9 RefFix " VERSION " + Advanced save recovery asr8 (Pokemon X/Y/OR/AS/S/M/US/UM + generic mode for any 3DS cart or digital SD title save; raw read check on every run; one output folder per run; SD copies of cart saves)"

// defined (non-static) in gameutil.c, not exported in gameutil.h
u32 LoadSmdhFromGameFile(const char* path, Smdh* smdh);
u32 GetTitleIdTmdPath(char* path_tmd, const u64 title_id, bool from_emunand);
// gamecart/save_ctr.c, virtual/vcart.c (asr7: SD copies of CARD2 cart saves)
typedef u32 (*CtrSaveRomRead)(void* buffer, u64 offset, u32 count, void* ctx);
u32 SetupCtrCard2SaveKeyFromDump(const u8* ncsd_hdr, const u8* priv_hdr, CtrSaveRomRead rom_read, void* ctx, u32* crypto);
void DecryptCtrCard2SaveBuffer(u8* buffer, u32 size);
void RefreshVCartSaveCrypto(void);

#define SRCNAME(d) (((d) == 'F') ? "save copy" : (d) ? "SD title save" : "cart save")

#define ASR_CKPT_SAVES  "0:/3ds/Checkpoint/saves"
#define ASR_BACKUP_NAME "advanced save recovery"
#define ASR_PREV_NAME   "advanced save recovery (prev state)"

void asr_sha256(uint8_t out[32], const void* data, uint32_t len) {
    // the SHA engine FIFO needs 32-bit aligned input
    if (!(((u32) data) & 3)) {
        sha_quick(out, data, len, SHA256_MODE);
        return;
    }
    static u8 tmp[0x1000] __attribute__((aligned(4)));
    const u8* p = (const u8*) data;
    sha_init(SHA256_MODE);
    while (len) {
        u32 n = (len > sizeof(tmp)) ? sizeof(tmp) : len;
        memcpy(tmp, p, n);
        sha_update(tmp, n);
        p += n; len -= n;
    }
    sha_get(out);
}

static void AsrProgress(const char* msg) {
    ShowString("Advanced save recovery\n \n%s", msg);
}

static const char* cart_suffixes[] = { ".dec.sav", "-priv.bin", ".trim.3ds", ".split.000", ".split.001", ".nds.enc", ".sav", ".3ds", ".txt", NULL };

// Digital (eShop) title save on the SD card: "A:/title/00040000/<8 hex>/data/00000001.sav" (A: = SysNAND SD, B: = EmuNAND SD).
// GodMode9 decrypts it transparently on A:/B: (plaintext DISA, magic at +0x100, no wear leveling). Case-insensitive.
// Returns the drive letter ('A'/'B') and the title ID (0x0004000000000000 | 8 hex digits), or 0 if the path has another shape.
static char ParseSdTitleSave(const char* path, u64* tid) {
    static const char mid[] = ":/title/00040000/";
    static const char tail[] = "/data/00000001.sav";
    if (!path || (strlen(path) != 1 + (sizeof(mid) - 1) + 8 + (sizeof(tail) - 1))) return 0;
    char drv = path[0];
    if (drv >= 'a' && drv <= 'z') drv -= 'a' - 'A';
    if (drv != 'A' && drv != 'B') return 0;
    if (strncasecmp(path + 1, mid, sizeof(mid) - 1) != 0) return 0;
    u64 lo = 0;
    const char* h = path + 1 + (sizeof(mid) - 1);
    for (int i = 0; i < 8; i++) {
        char c = h[i];
        u32 v;
        if (c >= '0' && c <= '9') v = c - '0';
        else if (c >= 'a' && c <= 'f') v = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') v = c - 'A' + 10;
        else return 0;
        lo = (lo << 4) | v;
    }
    if (strncasecmp(h + 8, tail, sizeof(tail) - 1) != 0) return 0;
    if (tid) *tid = 0x0004000000000000ULL | lo;
    return drv;
}

bool AsrIsCandidate(const char* path) {
    if (ParseSdTitleSave(path, NULL)) return true;
    const char* name = strrchr(path, '/');
    name = name ? name + 1 : path;
    // asr7: a copy of a cart dump on the SD card (or any other drive): <16 hex TID>_v<NN>.dec.sav / .sav
    if (!(DriveType(path) & DRV_CART)) return asr_dump_name(name, NULL, NULL, 64) != 0;
    size_t len = strlen(name);
    if ((len > 4) && (strncasecmp(name + len - 4, ".sav", 4) == 0)) return true;
    if ((len > 9) && (strncasecmp(name + len - 9, "-priv.bin", 9) == 0)) return true;
    return false;
}

// "C:/NAME.sav" -> "NAME"
static bool GetCartBaseName(char* base, size_t size, const char* path) {
    const char* name = strrchr(path, '/');
    name = name ? name + 1 : path;
    size_t len = strlen(name);
    for (const char** s = cart_suffixes; *s; s++) {
        size_t sl = strlen(*s);
        if ((len > sl) && (strncasecmp(name + len - sl, *s, sl) == 0)) {
            if (len - sl + 1 > size) return false;
            memcpy(base, name, len - sl);
            base[len - sl] = '\0';
            return true;
        }
    }
    return false;
}

static void SanitizeCheckpointName(char* s) {
    // Checkpoint StringUtils::removeForbiddenCharacters(): ".,!\/:?*"<>|" -> ' ', trim trailing spaces
    static const char* illegal = ".,!\\/:?*\"<>|";
    for (char* p = s; *p; p++) if (strchr(illegal, *p)) *p = ' ';
    size_t l = strlen(s);
    while (l && s[l-1] == ' ') s[--l] = '\0';
}

static const char* FallbackEnglishTitle(u64 tid) {
    switch (tid) {
        case ASR_TID_X:  return "Pok\xC3\xA9mon X";
        case ASR_TID_Y:  return "Pok\xC3\xA9mon Y";
        case ASR_TID_OR: return "Pok\xC3\xA9mon Omega Ruby";
        case ASR_TID_AS: return "Pok\xC3\xA9mon Alpha Sapphire";
        case ASR_TID_SUN:  return "Pok\xC3\xA9mon Sun";
        case ASR_TID_MOON: return "Pok\xC3\xA9mon Moon";
        case ASR_TID_US:   return "Pok\xC3\xA9mon Ultra Sun";
        case ASR_TID_UM:   return "Pok\xC3\xA9mon Ultra Moon";
        default: return "Unknown";
    }
}

// find (or decide) the Checkpoint save folder for this title
// Checkpoint (3ds/source/paths.cpp): "/3ds/Checkpoint/saves/" + "0x%05X " (unique id = (u32) tid >> 8) + English SMDH short title
static bool FindCheckpointFolder(char* out, size_t size, u64 tid, const char* rom_path, bool* exists) {
    char prefix[16];
    char expected[160];
    snprintf(prefix, sizeof(prefix), "0x%05lX", (u32) (((u32) tid) >> 8));

    // expected name from the cartridge's SMDH (English title, like Checkpoint)
    char desc[SMDH_SIZE_DESC_SHORT + 1] = { 0 };
    Smdh* smdh = (Smdh*) malloc(sizeof(Smdh));
    if (smdh && rom_path && *rom_path && (LoadSmdhFromGameFile(rom_path, smdh) == 0)) GetSmdhDescShort(desc, smdh);
    free(smdh);
    SanitizeCheckpointName(desc);
    if (!*desc) {
        strncpy(desc, FallbackEnglishTitle(tid), sizeof(desc) - 1);
        SanitizeCheckpointName(desc);
    }
    snprintf(expected, sizeof(expected), "%s %s", prefix, desc);

    // 1) exact Checkpoint folder name exists?
    snprintf(out, size, "%s/%s", ASR_CKPT_SAVES, expected);
    if (PathExist(out)) { *exists = true; return true; }

    // 2) any folder starting with "0xUNIQUE" (e.g. created with another title string)
    DIR dir;
    FILINFO fno;
    bool found = false;
    if (fvx_opendir(&dir, ASR_CKPT_SAVES) == FR_OK) {
        while ((fvx_readdir(&dir, &fno) == FR_OK) && *(fno.fname)) {
            if (!(fno.fattrib & AM_DIR)) continue;
            size_t pl = strlen(prefix);
            if ((strncasecmp(fno.fname, prefix, pl) == 0) && ((fno.fname[pl] == ' ') || (fno.fname[pl] == '\0'))) {
                snprintf(out, size, "%s/%s", ASR_CKPT_SAVES, fno.fname);
                found = true;
                break;
            }
        }
        fvx_closedir(&dir);
    }
    if (found) { *exists = true; return true; }

    // 3) create it with Checkpoint's naming convention
    snprintf(out, size, "%s/%s", ASR_CKPT_SAVES, expected);
    *exists = false;
    return true;
}

static void TimeStamp(char* ts, size_t size) {
    DsTime t;
    get_dstime(&t);
    snprintf(ts, size, "20%02X%02X%02X_%02X%02X%02X", (unsigned) t.bcd_Y, (unsigned) t.bcd_M, (unsigned) t.bcd_D,
        (unsigned) t.bcd_h, (unsigned) t.bcd_m, (unsigned) t.bcd_s);
}

static bool WriteBackup(const char* folder, const u8* data, u32 size) {
    char path[320];
    if (fvx_rmkdir(folder) != FR_OK && !PathExist(folder)) return false;
    snprintf(path, sizeof(path), "%s/main", folder);
    return FileSetData(path, data, size, 0, true);
}

static u8* ReadCartImage(const char* dec_path, u32* psize) {
    u32 size = FileGetSize(dec_path);
    if (!size || (size > 0x800000)) {
        ShowPrompt(false, "Advanced save recovery\n \nUnexpected save size: 0x%lX", size);
        return NULL;
    }
    u8* img = (u8*) malloc(size);
    if (!img) {
        ShowPrompt(false, "Advanced save recovery\n \nOut of memory.");
        return NULL;
    }
    for (u32 pos = 0; pos < size; pos += 0x10000) {
        u32 n = (size - pos > 0x10000) ? 0x10000 : size - pos;
        UINT br = 0;
        if (!ShowProgress(pos, size, "Reading save (read-only)")) { free(img); return NULL; }
        if ((fvx_qread(dec_path, img + pos, pos, n, &br) != FR_OK) || (br != n)) {
            ShowPrompt(false, "Advanced save recovery\n \nError reading the save at 0x%lX.\nNothing was written.", pos);
            free(img);
            return NULL;
        }
    }
    ShowProgress(1, 1, "Reading save (read-only)");
    *psize = size;
    return img;
}

static void TxtField(char* out, size_t osz, const char* txt, const char* key) {
    size_t n = 0;
    const char* p = strstr(txt, key);
    p = p ? strchr(p, ':') : NULL;
    if (p) for (p++; *p == ' '; p++);
    while (p && *p && *p != '\n' && *p != '\r' && n + 1 < osz) out[n++] = *p++;
    out[n] = 0;
    if (!n) strcpy(out, "?");
}

static void WriteCrlf(const char* rpath, const char* rep) {
    size_t n = strlen(rep);
    char* out = (char*) malloc(n * 2 + 4);
    size_t o = 0;
    if (out) {
        for (size_t i = 0; rep[i]; i++) {
            if (rep[i] == '\n' && (i == 0 || rep[i-1] != '\r')) out[o++] = '\r';
            out[o++] = rep[i];
        }
        out[o] = 0;
    }
    fvx_rmkdir(OUTPUT_PATH);
    FileSetData(rpath, out ? out : rep, out ? o : n, 0, true);
    free(out);
}

static bool WriteGenFiles(const char* folder, const AsrGenFile* fl, u32 n, const u8* data, u32* nfail) {
    char p[420];
    if (fvx_rmkdir(folder) != FR_OK && !PathExist(folder)) return false;
    for (u32 i = 0; i < n; i++) {
        const AsrGenFile* f = &fl[i];
        if (!f->is_dir && (f->why == ASR_WHY_CHAIN)) continue; // nothing was extracted
        snprintf(p, sizeof(p), "%s/%s", folder, f->path);
        bool ok = f->is_dir ? ((fvx_rmkdir(p) == FR_OK) || PathExist(p)) :
            (((fvx_rmkpath(p) == FR_OK) || PathExist(folder)) && FileSetData(p, data + f->off, f->size, 0, true));
        if (!ok) (*nfail)++;
    }
    return true;
}

static void Hex32(char* out, const u8* h) {
    for (u32 i = 0; i < 32; i++) snprintf(out + 2*i, 3, "%02x", h[i]);
}

static bool BundleFile(const char* dir, const char* prefix, const char* src, const u8* data, u32 size) {
    char p[256];
    u8* tmp = NULL;
    const char* nm = strrchr(src, '/');
    nm = nm ? nm + 1 : src;
    if (!data) {
        size = FileGetSize(src);
        if (!size || size > 0x10000 || !(tmp = (u8*) malloc(size)) || FileGetData(src, tmp, size, 0) != size) { free(tmp); return false; }
        data = tmp;
    }
    snprintf(p, sizeof(p), "%s/%s%s", dir, prefix, nm);
    bool ok = ((fvx_rmkdir(dir) == FR_OK) || PathExist(dir)) && FileSetData(p, data, size, 0, true);
    free(tmp);
    return ok;
}

static u32 RomFileRead(void* buffer, u64 offset, u32 count, void* ctx) {
    UINT br = 0;
    return ((fvx_qread((const char*) ctx, buffer, offset, count, &br) == FR_OK) && (br == count)) ? 0 : 1;
}


// ---------------------------------------------------------------------------------------------
// asr8: one run = one state, one report (sections 1-5 in this order), one output folder
// ---------------------------------------------------------------------------------------------
enum { PL_CART = 0, PL_NODEC, PL_SDT, PL_DEC, PL_ENC };

typedef struct {
    char kind;                 // 0 = cart, 'A'/'B' = SD title save, 'F' = SD copy of a cart dump
    int plan;                  // PL_*
    int can_dec;               // a decrypted image exists or can be made
    int spi;                   // the raw image is an SPI flash image (wear leveling): page classes for information only
    u64 tid;
    char tidstr[20], base[64], ts[20], run[80], why[200], brief[200], rawline[64];
    char dec[256], sav[256], priv[256], rom[256], txt[256], rawsrc[256];
    u8 *raw, *raw2;            // preflight reads of the encrypted save (raw2 kept only when it differs)
    u32 raw_size, ndiff, first, dec_size, nc;
    int reads, have_sv, blank, wl;
    AsrRawSurvey sv;
    char* rep;                 // report text (LF; written as CRLF)
    size_t rl, rc;
    char outs[1536];           // section 5: outputs written
} AsrRun;
static AsrRun* R;

// append to the report (grows as needed)
static void Rp(const char* fmt, ...) {
    va_list ap;
    while (R->rep) {
        va_start(ap, fmt);
        int n = vsnprintf(R->rep + R->rl, R->rc - R->rl, fmt, ap);
        va_end(ap);
        if (n < 0) return;
        if (R->rl + n < R->rc) { R->rl += n; return; }
        char* p = (char*) realloc(R->rep, R->rc + n + 0x800);
        if (!p) { R->rep[R->rl] = 0; return; }
        R->rep = p;
        R->rc += n + 0x800;
    }
}

// append to section 5 (outputs written)
static void Out(const char* fmt, ...) {
    size_t l = strlen(R->outs);
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(R->outs + l, sizeof(R->outs) - l, fmt, ap);
    va_end(ap);
}

static void Flat(char* s) { for (; *s; s++) if (*s == '\n') *s = ' '; }

// cart facts: from GM9's C:/<name>.txt for the confirmation (report = 0), plus the raw read for the report (report = 1)
static void CartFacts(int report) {
    char txt[768] = { 0 }, st[32], id[32];
    if (*R->txt) FileGetData(R->txt, txt, sizeof(txt) - 1, 0);
    TxtField(st, sizeof(st), txt, "Save Type");
    TxtField(id, sizeof(id), txt, "Save chip ID");
    bool card2 = (strncasecmp(st, "CARD2", 5) == 0);
    u32 size = R->dec_size, raw_size = FileGetSize(R->sav);
    if (!report) {
        R->spi = !card2 && (*st != '?'); // GM9 names the chip of an SPI flash save: its raw image keeps the wear-leveling map in plain text
        if (card2) snprintf(R->brief, sizeof(R->brief), "Save type: CARD2 (no flash chip), 0x%lX bytes", size ? size : raw_size);
        else snprintf(R->brief, sizeof(R->brief), "Save chip: %s, ID %s, 0x%lX bytes", st, id, size ? size : raw_size);
        return;
    }
    Rp("source: cartridge (GAMECART drive C:)\nsave chip type (GM9): %s%s\nsave chip ID (GM9): %s\nsave size: 0x%lX (.sav 0x%lX; %s)\nwear leveling: %s\nflash content: %s\n",
        st, card2 ? " (CARD2: the save is stored in the cart's own memory, no separate flash chip)" : "", id, size, raw_size,
        !size ? "no .dec.sav" : (raw_size == size) ? "same size: no wear leveling" : (raw_size == size + 0x2000) ? ".sav = save + 0x2000: wear leveling resolved by GM9" : "unexpected size relation",
        R->wl ? (R->wl == 2 ? "present (V2, 1 MiB flash), resolved" : "present (V1), resolved") : "not detected",
        !R->raw ? "not read" : R->blank ? "BLANK (all 0xFF or 0x00): the game never saved or the save was erased" : "contains data");
}

static void Section1(const char* game, const char* path) {
    Rp("GodMode9 Advanced save recovery report\nbuild: %s\nrun folder: %s\n\n=== 1. input ===\nselected: %s\ntitle ID: %s%s\ngame: %s\n",
        ASR_BUILD_TAG, R->run, path, R->tidstr, (R->kind == 'F') ? " (from the file name)" : "",
        game ? game : "no special support: GENERIC mode (every file, IVFC hash tree only)");
    if (R->kind == 'F') {
        Rp("source: copy of a cartridge save on the SD card (not the cart itself)\n%s copy: %s\n",
            (R->plan == PL_DEC) ? "decrypted" : "encrypted", (R->plan == PL_DEC) ? R->dec : R->sav);
    } else if (R->kind) {
        Rp("source: SD title save of a digital title (not a cartridge)\ndrive: %c: (%s), read-only; GodMode9 decrypts the save transparently\n"
           "save image size: 0x%lX (plain DISA container, no wear leveling, no save chip)\n",
            R->kind, (R->kind == 'B') ? "EmuNAND SD" : "SysNAND SD", R->dec_size);
        return;
    } else CartFacts(1);
    Rp("-priv.bin: %s (0x%lX bytes)\n", PathExist(R->priv) ? "present" : "MISSING", (u32) FileGetSize(R->priv));
    char* tb = (char*) calloc(1, 0x401);
    if (tb && *R->txt) FileGetData(R->txt, tb, 0x400, 0);
    Rp("--- cart info (%s) ---\n%s\n", *R->txt ? R->txt : "-", (tb && *tb) ? tb : "(not available)");
    free(tb);
}

// item 2: preflight = raw read check of the encrypted save. A cart is always read twice: one more read of at most
// 1 MiB (+8 KiB) is cheap and is the only way to tell bad contacts (reads differ) from chip damage (same wrong data).
static void PreflightRead(void) {
    const char* src = R->rawsrc;
    u32 size = *src ? FileGetSize(src) : 0;
    if (size < ASR_RAW_PAGE || size > 0x800000) return;
    R->reads = R->kind ? 1 : 2;
    R->raw = (u8*) malloc(size);
    R->raw2 = (R->reads == 2) ? (u8*) malloc(size) : NULL;
    if (!R->raw || ((R->reads == 2) && !R->raw2)) goto fail;
    for (int k = 0; k < R->reads; k++) {
        ShowString("Advanced save recovery\n \nRaw read check (read-only)\nread %d of %d...", k + 1, R->reads);
        if (FileGetData(src, k ? R->raw2 : R->raw, size, 0) != size) goto fail;
    }
    R->raw_size = size;
    if (R->raw2 && !(R->ndiff = asr_raw_compare(R->raw, R->raw2, size, &R->first))) { free(R->raw2); R->raw2 = NULL; }
    R->have_sv = (asr_raw_survey(R->raw, size, &R->sv) == 0);
    R->blank = asr_blank_kind(R->raw, size);
    if (!R->kind) R->wl = asr_spi_version(R->raw, size);
    R->spi = R->spi || R->wl || (R->dec_size && (size == R->dec_size + 0x2000));
    return;
fail:
    free(R->raw); free(R->raw2);
    R->raw = R->raw2 = NULL;
}

static void PreflightText(void) {
    Rp("\n=== 2. preflight: raw read check ===\n");
    R->brief[0] = R->rawline[0] = 0;
    if (!*R->rawsrc) {
        Rp("preflight: not applicable (already decrypted: this input has no raw encrypted save)\n");
        return;
    }
    if (!R->raw) {
        Rp("preflight: raw save %s missing, unreadable or of unexpected size (0x%lX): not checked\n", R->rawsrc, (u32) FileGetSize(R->rawsrc));
        snprintf(R->rawline, sizeof(R->rawline), "Raw read check: not possible\n");
        return;
    }
    u8 h[32];
    char h1[65], h2[65];
    asr_sha256(h, R->raw, R->raw_size);
    Hex32(h1, h);
    if (R->raw2) { asr_sha256(h, R->raw2, R->raw_size); Hex32(h2, h); }
    Rp("raw save: %s (0x%lX bytes), %s\nread 1 sha256: %s\nread 2 sha256: %s\n", R->rawsrc, R->raw_size,
        (R->reads == 2) ? "cartridge: always read twice (contact problem vs chip damage)" : "file copy: one read",
        h1, (R->reads != 2) ? "- (file copy: one read only)" : R->raw2 ? h2 : h1);
    if (!R->have_sv) { Rp("raw survey: out of memory\n"); return; }
    R->nc = ASR_PG_SUSPECT(R->sv.n); // all-0xFF / PART pages: never written (normal on CARD2)
    char* t = (char*) malloc(0x1000);
    if (t) {
        asr_nodec_text(&R->sv, R->reads, R->ndiff, R->first, t, 0x1000, R->brief, sizeof(R->brief), R->spi ? 2 : R->can_dec ? 1 : 0);
        Rp("%s", t);
        free(t);
    }
    Rp("--- raw survey ---\n%s", R->sv.text);
    if (R->ndiff) snprintf(R->rawline, sizeof(R->rawline), "Raw read check: 2 reads DIFFER!\n");
    else if (!R->spi && R->nc) snprintf(R->rawline, sizeof(R->rawline), "Raw read check: %lu%% not save data\n", (unsigned long) (R->nc * 100u / R->sv.pages));
    else snprintf(R->rawline, sizeof(R->rawline), "Raw read check: OK\n");
}

static void NcsdLine(void) {
    u8 nc[0x200];
    if (*R->rom && (FileGetData(R->rom, nc, 0x200, 0) == 0x200))
        Rp("NCSD header (%s): magic %s, save crypto flags [1]=%02X [3]=%02X [7]=%02X, extra keysel %02X\n",
            R->rom, memcmp(nc + 0x100, "NCSD", 4) ? "MISSING (header not read correctly)" : "ok", nc[0x189], nc[0x18B], nc[0x18F], nc[0x1FF]);
    else Rp("NCSD header: not available (no .3ds)\n");
}

// decrypted save image, or NULL (R->why says why). The cart path is unchanged: GodMode9's C:/<name>.dec.sav.
static u8* DecryptStage(u32* psize) {
    u8* img = NULL;
    Rp("\n=== 3. decrypt / key source ===\n");
    if ((R->kind != 'A') && (R->kind != 'B')) NcsdLine();
    if ((R->plan == PL_ENC) && R->can_dec) {
        // SD copy of an encrypted CARD2 cart save: key from the .3ds/.trim.3ds header + ExHeader and this cart's
        // -priv.bin, built by the same code as for the inserted cart (gamecart/save_ctr.c)
        u8 ncsd[0x200], pv[0x50];
        u32 size = R->raw_size, crypto = 0;
        if (!R->raw || (size < 0x1000) || (size & 0x1FF) || (FileGetData(R->rom, ncsd, 0x200, 0) != 0x200) ||
            memcmp(ncsd + 0x100, "NCSD", 4) || (FileGetData(R->priv, pv, 0x50, 0) != 0x50)) {
            snprintf(R->why, sizeof(R->why), "unexpected .sav size, or the .3ds\nheader / -priv.bin is not valid");
        } else if ((img = (u8*) malloc(size))) {
            memcpy(img, R->raw, size);
            ShowString("Advanced save recovery\n \nDecrypting the save copy...");
            u32 rc = SetupCtrCard2SaveKeyFromDump(ncsd, pv, RomFileRead, (void*) R->rom, &crypto);
            if (!rc) DecryptCtrCard2SaveBuffer(img, size);
            RefreshVCartSaveCrypto(); // the inserted cart (if any) gets its own save keys back
            if (!rc && !memcmp(img + 0x100, "DISA", 4)) {
                char dp[160];
                snprintf(dp, sizeof(dp), "%s/%s.dec.sav", R->run, R->base);
                bool w = FileSetData(dp, img, size, 0, true);
                Rp("decrypted on the console from the encrypted copy %s\nsave key: built from the FILE header of %s + %s (save crypto type %lu), not from a cart\nDISA container: found\n",
                    R->sav, R->rom, R->priv, crypto);
                Out("decrypted image: %s %s\n  (in the run folder, not next to the source .sav; select it in GodMode9 to rerun the recovery without .3ds / -priv.bin)\n",
                    w ? "written" : "WRITE FAILED", dp);
                *psize = size;
                return img;
            }
            snprintf(R->why, sizeof(R->why), "%s", (rc == 2) ? "not a CARD2 cart (-priv.bin): SD copies\nof SPI flash saves are not supported" :
                rc ? "the save key could not be set up\nfrom the .3ds header" : "decryption gave no save (no DISA):\nother game version, another cart's\n-priv.bin, or damaged data");
            free(img);
            img = NULL;
        } else snprintf(R->why, sizeof(R->why), "out of memory");
    } else if (R->can_dec) {
        if (R->plan == PL_CART) Rp("key source: GodMode9's own cart save crypto on the console; decrypted image %s (read-only)\n", R->dec);
        else if (R->plan == PL_SDT) Rp("key source: GodMode9 decrypts the SD title save transparently on %c: (read-only)\n", R->kind);
        else Rp("decrypted save copy (.dec.sav) used as-is: %s\n", R->dec);
        if ((img = ReadCartImage(R->dec, psize))) return img;
        snprintf(R->why, sizeof(R->why), "the decrypted save could not be read");
    }
    char w[200];
    snprintf(w, sizeof(w), "%s", R->why);
    Flat(w);
    Rp("NOT DECRYPTED: %s\n", w);
    return NULL;
}

// item 3: decryption was not possible: the raw files go into the run folder automatically (small: the raw save,
// -priv.bin, .txt and the 2nd read if it differed), so the whole folder can be sent to a rescuer
static void CopyRaw(void) {
    char d[100];
    if (!R->raw) { Out("raw/: not copied (no raw save could be read)\n"); return; }
    snprintf(d, sizeof(d), "%s/raw", R->run);
    u32 nb = BundleFile(d, "", R->rawsrc, R->raw, R->raw_size);
    if (PathExist(R->priv)) nb += BundleFile(d, "", R->priv, NULL, 0);
    if (*R->txt) nb += BundleFile(d, "", R->txt, NULL, 0);
    if (R->raw2) nb += BundleFile(d, "read2_", R->rawsrc, R->raw2, R->raw_size);
    Out("raw/: %s (%lu files: raw .sav%s%s%s), copied automatically because decryption was not possible\n",
        d, nb, PathExist(R->priv) ? ", -priv.bin" : "", *R->txt ? ", .txt" : "", R->raw2 ? ", read2_ (the 2nd read differed)" : "");
}

// Checkpoint folder for a verified result; asks only when a previous result is there. 0 = cancelled
static int CkptFolders(char* folder, char* prev_folder, size_t fsz, bool has_prev, int generic) {
    char ckpt[200], p[340];
    bool ex = false;
    FindCheckpointFolder(ckpt, sizeof(ckpt), R->tid, R->rom, &ex);
    snprintf(folder, fsz, "%s/%s", ckpt, ASR_BACKUP_NAME);
    snprintf(prev_folder, fsz, "%s/%s", ckpt, ASR_PREV_NAME);
    bool clash;
    if (generic) clash = PathExist(folder) || (has_prev && PathExist(prev_folder));
    else {
        snprintf(p, sizeof(p), "%s/main", folder);
        clash = PathExist(p);
        snprintf(p, sizeof(p), "%s/main", prev_folder);
        clash = clash || (has_prev && PathExist(p));
    }
    if (clash) {
        const char* opts[3] = { "Save as new folder (with date/time)", "Overwrite existing", "Cancel" };
        u32 sel = ShowSelectPrompt(3, opts, "Advanced save recovery\n \nA previous result already exists in:\n%s", ASR_BACKUP_NAME);
        if (sel == 1) {
            snprintf(folder, fsz, "%s/%s %s", ckpt, ASR_BACKUP_NAME, R->ts);
            snprintf(prev_folder, fsz, "%s/%s %s", ckpt, ASR_PREV_NAME, R->ts);
        } else if (sel != 2) return 0;
    }
    return CheckWritePermissions(ckpt) ? 1 : 0;
}

// asr6: no verified main (Pokemon path): rebuild a best-effort, UNVERIFIED main for NER Pokemon Recovery / PKHeX into
// <run>/NER/ (never Checkpoint: Checkpoint would restore it to the game). Uses the preflight page classes.
static void SalvageForNer(const u8* img, u32 size, char* summary, size_t ssz) {
    u8* bad = NULL;
    summary[0] = 0;
    // CARD2: the decrypted image has the same offsets as the raw read, so a page that is not ciphertext is unreadable
    if (R->have_sv && !R->spi && (R->raw_size == size) && (bad = (u8*) malloc(R->sv.pages))) {
        for (u32 i = 0; i < R->sv.pages; i++) bad[i] = (R->sv.cls[i] != ASR_PG_CIPHER) && (R->sv.cls[i] != ASR_PG_PART);
        if (R->nc) {
            Rp("raw read check: the pages that are not ciphertext did not come back from the cart as save data:\n"
               "  decryption and parsing cannot succeed there, whatever the keys (a medium problem, not a software one)\n");
            snprintf(summary, ssz, "Raw check: %lu%% of the save area\nis not save data (cart did not\nreturn it). Not a software error.\n",
                (unsigned long) (R->nc * 100u / R->sv.pages));
        }
    }
    AsrSalvage sl;
    ShowString("Advanced save recovery\n \nLooking for usable parts\nfor NER Pokemon Recovery...");
    asr_salvage(img, size, R->tid, bad, &sl);
    Rp("\n--- salvage for NER Pokemon Recovery ---\n%s", sl.text);
    char dir[100], path[140];
    snprintf(dir, sizeof(dir), "%s/NER", R->run);
    const u8* out = sl.main;
    u32 osz = sl.main_size;
    u8* zimg = NULL;
    const char* name = "main";
    if (!out && sl.pkm_image && (zimg = (u8*) malloc(size))) {
        // no copy of the main: the readable image (unreadable pages zeroed) still lets the tool find the Pokemon
        memcpy(zimg, img, size);
        if (bad) for (u32 i = 0; i < size / ASR_RAW_PAGE; i++) if (bad[i]) memset(zimg + i * ASR_RAW_PAGE, 0, ASR_RAW_PAGE);
        out = zimg; osz = size; name = "salvage_image.bin";
    }
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    int written = out && ((fvx_rmkdir(dir) == FR_OK) || PathExist(dir)) && FileSetData(path, out, osz, 0, true);
    if (out) Out("NER: %s %s (UNVERIFIED partial data for NER Pokemon Recovery / PKHeX, %s)\n", written ? "written" : "WRITE FAILED", path,
        sl.main ? "rebuilt main" : "no copy of the main found");
    else Out("NER: nothing usable found\n");
    size_t sl0 = strlen(summary);
    if (written)
        snprintf(summary + sl0, ssz - sl0, "Partial data for NER Pokemon\nRecovery (%s, %lu Pokemon\nwith valid checksum): NER/%s\n",
            sl.main ? "rebuilt main" : "no main found", (unsigned long) (sl.main ? sl.pkm_main : sl.pkm_image), name);
    else snprintf(summary + sl0, ssz - sl0, "No usable parts found for\nNER Pokemon Recovery.\n");
    free(zimg);
    asr_salvage_free(&sl);
    free(bad);
}

static const char* ModeStr(const AsrResult* r) { return (r->mode == ASR_MODE_NORMAL) ? "NORMAL" : "SALVAGE (automatic)"; }

// Pokemon path; scr = result screen text. 0 = a verified main is in the Checkpoint folder
static u32 RecoverPokemon(const u8* img, u32 size, const char* game, char* scr, size_t ssz) {
    AsrResult* res = (AsrResult*) malloc(sizeof(AsrResult));
    u32 ret = 1;
    if (!res) { snprintf(scr, ssz, "Out of memory.\n"); Rp("\n=== 4. recovery result ===\nout of memory\n"); return 1; }
    asr_run(img, size, R->tid, 0, res, AsrProgress);
    char hs[65] = "-";
    if (res->main) { u8 h[32]; asr_sha256(h, res->main, res->main_size); Hex32(hs, h); }
    Rp("\n=== 4. recovery result (Pokemon path) ===\nmode: %s\nresult: %s\nreason: %s\nerror: %s\nnormal mode note: %s\n"
       "candidate: %s\nprevious save state used: %s\ngame blocks: %lu, bad CRC16: %lu, fixed by swapping copies: %lu, IVFC-unverified DPFS blocks: %lu\n"
       "main: 0x%lX bytes, sha256 %s\n%s",
        ModeStr(res), asr_verdict_str(res->verdict), res->reason, res->error[0] ? res->error : "-", res->normal_fail[0] ? res->normal_fail : "-",
        res->best_tag, res->used_previous_state ? "YES" : "no", res->crc_blocks, res->crc_bad, res->crc_fixed, res->unverified_blocks,
        res->main_size, hs, res->log);
    if (!res->main || (res->verdict == ASR_V_FAILED)) {
        char salv[320];
        SalvageForNer(img, size, salv, sizeof(salv));   // asr6
        Out("Checkpoint: nothing written (no verified main)\n");
        snprintf(scr, ssz, "Game: %s\nMode: %s\nResult: FAILED\n%s\n \n%sNothing was written to Checkpoint.\n", game, ModeStr(res), res->error, salv);
    } else {
        char folder[300], prev_folder[300];
        if (!CkptFolders(folder, prev_folder, sizeof(folder), res->prev != NULL, 0)) {
            Out("Checkpoint: cancelled, nothing written\n");
            snprintf(scr, ssz, "Game: %s\nResult: %s\nCancelled: nothing was written\nto Checkpoint.\n", game, asr_verdict_str(res->verdict));
        } else if (!WriteBackup(folder, res->main, res->main_size)) {
            Out("Checkpoint: WRITE FAILED %s/main\n", folder);
            snprintf(scr, ssz, "Failed writing to\n%s\n", folder);
        } else {
            Out("Checkpoint: %s/main (0x%lX bytes, %s)\n", folder, res->main_size, asr_verdict_str(res->verdict));
            if (res->prev) Out("Checkpoint, other save state: %s/main %s\n", prev_folder, WriteBackup(prev_folder, res->prev, res->prev_size) ? "written" : "WRITE FAILED");
            snprintf(scr, ssz, "Game: %s\nMode: %s\nResult: %s\n%s\n%s%s%sSaved: %s/main%s%s\n", game, ModeStr(res),
                asr_verdict_str(res->verdict), res->reason,
                res->used_previous_state ? "NOTE: the latest save state was broken,\nthe PREVIOUS save state was restored.\n" : "",
                (res->verdict != ASR_V_FULL) ? "Check the main with PKHeX before use!\n" : "", R->rawline,
                folder, res->prev ? "\nOther save state: " : "", res->prev ? ASR_PREV_NAME : "");
            ret = 0;
        }
    }
    asr_result_free(res);
    free(res);
    return ret;
}

// generic mode; item 5: when not a single file is hash-verified (or nothing could be read), the files that could be
// extracted go to <run>/files_UNVERIFIED/ (never to Checkpoint), marked per file in the report table
static u32 RecoverGeneric(const u8* img, u32 size, char* scr, size_t ssz) {
    AsrGenResult* G = (AsrGenResult*) malloc(sizeof(AsrGenResult));
    u32 ret = 1, nfail = 0;
    if (!G) { snprintf(scr, ssz, "Out of memory.\n"); Rp("\n=== 4. recovery result ===\nout of memory\n"); return 1; }
    int rc = asr_generic_run(img, size, R->tid, 0, G, AsrProgress);
    const AsrResult* r = &G->r;
    u32 nf = G->n_files - G->n_dirs;
    int ok = (rc >= 0) && ((nf && (G->n_full + G->n_prev)) || (G->n_alt && (G->alt_full + G->alt_prev)));
    Rp("\n=== 4. recovery result (generic mode) ===\nmode: %s\nresult: %s\nreason: %s\nerror: %s\nsave state used: %s%s\n"
       "files: %lu (%lu FULLY VERIFIED, %lu RECOVERED FROM PREVIOUS COPY, %lu UNVERIFIED)\n%s",
        (rc < 0) ? "-" : ModeStr(r), ok ? asr_verdict_str(r->verdict) : "FAILED (not a single file hash-verified)",
        r->reason[0] ? r->reason : "-", r->error[0] ? r->error : "-", G->anchor[0] ? G->anchor : "-",
        r->disa_header_broken ? " (DISA header damaged)" : "", nf, G->n_full, G->n_prev, G->n_unv, r->log);
    if (G->table) Rp("%s", G->table);
    char folder[300], prev_folder[300], altmsg[160] = "";
    if (!ok) {
        snprintf(folder, sizeof(folder), "%s/files_UNVERIFIED", R->run);
        if ((rc >= 0) && (G->n_files || G->n_alt)) {
            WriteGenFiles(folder, G->files, G->n_files, G->data, &nfail);
            if (G->n_alt) {
                snprintf(prev_folder, sizeof(prev_folder), "%s (prev state)", folder);
                WriteGenFiles(prev_folder, G->alt_files, G->n_alt, G->alt_data, &nfail);
            }
            Out("files_UNVERIFIED/: %s (%lu files, none hash-verified; verdict per file in the table of section 4)%s%s%s\n",
                folder, nf, G->n_alt ? "; older save state: " : "", G->n_alt ? prev_folder : "", nfail ? "; WRITE ERRORS" : "");
            snprintf(altmsg, sizeof(altmsg), "UNVERIFIED files (%lu) in\nfiles_UNVERIFIED/ - not for Checkpoint.\n", nf);
        } else {
            Out("files_UNVERIFIED/: nothing extractable\n");
            snprintf(altmsg, sizeof(altmsg), "Nothing could be extracted.\n");
        }
        Out("Checkpoint: nothing written\n");
        snprintf(scr, ssz, "Title ID: %s\nResult: FAILED\n%s%s\n%s%sNothing was written to Checkpoint.\n", R->tidstr,
            R->blank ? "The save is blank (never saved).\n" : "", r->error[0] ? r->error : "no file passed the hash check", R->rawline, altmsg);
    } else if (!CkptFolders(folder, prev_folder, sizeof(folder), G->n_alt != 0, 1)) {
        Out("Checkpoint: cancelled, nothing written\n");
        snprintf(scr, ssz, "Title ID: %s\nCancelled: nothing was written\nto Checkpoint.\n", R->tidstr);
    } else if (!WriteGenFiles(folder, G->files, G->n_files, G->data, &nfail)) {
        Out("Checkpoint: WRITE FAILED %s\n", folder);
        snprintf(scr, ssz, "Failed writing to\n%s\n", folder);
    } else {
        if (G->n_alt) {
            if (!WriteGenFiles(prev_folder, G->alt_files, G->n_alt, G->alt_data, &nfail)) nfail++;
            snprintf(altmsg, sizeof(altmsg), "Main folder = NEWEST state. Older state\n(%lu files, %s) in '(prev state)'.\n",
                (unsigned long) (G->n_alt - G->alt_dirs), G->alt_unv ? "some UNVERIFIED" : "hash-verified");
        }
        Out("Checkpoint output folder (%s): %s\nprevious state folder (older save state, complete copy): %s\nwrite failures: %lu\n",
            G->n_alt ? "newest save state" : (r->used_previous_state ? "previous save state" : "save state"), folder,
            G->n_alt ? prev_folder : "(none: no differing older state)", nfail);
        snprintf(scr, ssz, "Title ID: %s\nMode: %s\nResult: %s\nFiles: %lu, verified %lu, prev. copy %lu,\nUNVERIFIED %lu%s\n%s%s%s%sSaved: %s\n",
            R->tidstr, ModeStr(r), asr_verdict_str(r->verdict), nf, G->n_full, G->n_prev, G->n_unv, nfail ? " (write errors!)" : "",
            r->used_previous_state ? "NOTE: the latest save state was broken,\nan older one was used.\n" : "", altmsg,
            (G->n_unv || (r->verdict != ASR_V_FULL)) ? "See the report: unverified files may be bad!\n" : "", R->rawline, folder);
        ret = nfail ? 1 : 0;
    }
    asr_generic_free(G);
    free(G);
    return ret;
}

static u32 AsrRunAll(const char* path) {
    const char* fname = strrchr(path, '/');
    fname = fname ? fname + 1 : path;
    char kind = ParseSdTitleSave(path, &R->tid);
    int dn = (!kind && !(DriveType(path) & DRV_CART)) ? asr_dump_name(fname, &R->tid, R->base, sizeof(R->base)) : 0;
    if (dn) {
        // asr7: copy of a cart dump on the SD card (or any non-cart drive); title ID from the file name
        int dl = (int) (fname - path);
        snprintf(R->dec, sizeof(R->dec), "%.*s%s.dec.sav", dl, path, R->base);
        snprintf(R->sav, sizeof(R->sav), "%.*s%s.sav", dl, path, R->base);
        snprintf(R->priv, sizeof(R->priv), "%.*s%s-priv.bin", dl, path, R->base);
        snprintf(R->txt, sizeof(R->txt), "%.*s%s.txt", dl, path, R->base);
        snprintf(R->rom, sizeof(R->rom), "%.*s%s.3ds", dl, path, R->base);
        if (!PathExist(R->rom)) snprintf(R->rom, sizeof(R->rom), "%.*s%s.trim.3ds", dl, path, R->base);
        if (!PathExist(R->rom)) R->rom[0] = '\0';
        if (!PathExist(R->sav)) R->sav[0] = '\0';
        if (!PathExist(R->txt)) R->txt[0] = '\0';
        kind = 'F';
        snprintf(R->rawsrc, sizeof(R->rawsrc), "%s", R->sav); // a sibling raw .sav of a .dec.sav copy is checked too
        if (PathExist(R->dec)) R->plan = PL_DEC, R->can_dec = 1;
        else {
            R->plan = PL_ENC;
            R->can_dec = *R->rom && PathExist(R->priv);
            snprintf(R->why, sizeof(R->why), "encrypted cart save copy. To decrypt\nit, put next to it (same name):\n- the -priv.bin of THIS cart\n- a .3ds or .trim.3ds dump of the\n  SAME game version (any good cart)");
        }
        R->dec_size = FileGetSize((R->plan == PL_DEC) ? R->dec : R->sav);
    } else if (kind) {
        // digital title: the image is the save itself (already decrypted by GM9 on A:/B:); SMDH comes from the title's TMD
        snprintf(R->dec, sizeof(R->dec), "%s", path);
        if (GetTitleIdTmdPath(R->rom, R->tid, kind == 'B') != 0) R->rom[0] = '\0';
        if (!PathExist(R->dec)) {
            ShowPrompt(false, "Advanced save recovery\n \nSD title save not found:\n%s\nNothing was written.", R->dec);
            return 1;
        }
        R->plan = PL_SDT; R->can_dec = 1;
        R->dec_size = FileGetSize(R->dec);
    } else {
        char nds[96];
        if (!(DriveType(path) & DRV_CART) || !GetCartBaseName(R->base, sizeof(R->base), path)) {
            ShowPrompt(false, "Advanced save recovery\n \nPlease select the .sav (or -priv.bin)\nof a 3DS game cart in the GAMECART drive,\nthe SD title save (data/00000001.sav)\nof a digital title on A: / B:, or a copy\n<title ID>_v<NN>.sav / .dec.sav on SD.");
            return 1;
        }
        snprintf(R->dec, sizeof(R->dec), "C:/%s.dec.sav", R->base);
        snprintf(R->priv, sizeof(R->priv), "C:/%s-priv.bin", R->base);
        snprintf(R->sav, sizeof(R->sav), "C:/%s.sav", R->base);
        snprintf(R->rom, sizeof(R->rom), "C:/%s.3ds", R->base);
        if (!PathExist(R->rom)) snprintf(R->rom, sizeof(R->rom), "C:/%s.trim.3ds", R->base);
        if (!PathExist(R->rom)) R->rom[0] = '\0';
        snprintf(R->txt, sizeof(R->txt), "C:/%s.txt", R->base);
        snprintf(nds, sizeof(nds), "C:/%s.nds", R->base);
        // title ID from the cartridge NCSD header (media ID @ 0x108)
        u8 ncsd[0x200];
        if (*R->rom && (fvx_qread(R->rom, ncsd, 0, sizeof(ncsd), NULL) == FR_OK) &&
            (memcmp(ncsd + 0x100, "NCSD", 4) == 0)) R->tid = getle64(ncsd + 0x108);
        bool have_dec = PathExist(R->dec);
        if (!R->tid && (have_dec || PathExist(nds))) {
            ShowPrompt(false, "Advanced save recovery\n \n%s\nNothing was written.", PathExist(nds) ?
                "DS / DSi cartridges are not covered\n(3DS cartridge saves only)." : "Could not read the title ID from the\ncart header (not a 3DS cartridge?).");
            return 1;
        }
        if (!PathExist(R->sav) || (have_dec && !PathExist(R->priv))) {
            ShowPrompt(false, "Advanced save recovery\n \nCart save (.sav) or private header\n(-priv.bin) not found.\nNothing was written.");
            return 1;
        }
        if (have_dec) R->plan = PL_CART, R->can_dec = 1;
        else {
            // asr7: cart inserted, but GodMode9 could not set up its save crypto (no .dec.sav)
            R->plan = PL_NODEC;
            snprintf(R->why, sizeof(R->why), "GodMode9 could not set up the\ncart save crypto (no .dec.sav)");
        }
        snprintf(R->rawsrc, sizeof(R->rawsrc), "%s", R->sav);
        R->dec_size = have_dec ? FileGetSize(R->dec) : 0;
        if (!*R->txt || !PathExist(R->txt)) R->txt[0] = '\0';
    }
    R->kind = kind;
    snprintf(R->tidstr, sizeof(R->tidstr), "%016llX", R->tid);
    const char* game = asr_game_name(R->tid);

    // item 4: one confirmation (what is read, where the output goes)
    if (!kind) CartFacts(0);
    else if (kind == 'F') snprintf(R->brief, sizeof(R->brief), "Copy of a cart save (not the cart),\n%s, 0x%lX bytes", (R->plan == PL_DEC) ? "decrypted" : "encrypted", R->dec_size);
    else snprintf(R->brief, sizeof(R->brief), "SD title save (digital), drive %c:\nNo wear leveling, 0x%lX bytes", kind, R->dec_size);
    TimeStamp(R->ts, sizeof(R->ts));
    snprintf(R->run, sizeof(R->run), "%s/ASR_%s_%s", OUTPUT_PATH, R->tidstr, R->ts);
    char what[320] = "";
    if (!R->can_dec) snprintf(what, sizeof(what), "No decrypted save (.dec.sav):\n%s\nOnly the raw save is checked.\n", R->why);
    else if (R->plan == PL_ENC) snprintf(what, sizeof(what), "Encrypted copy: decrypt it with the\n.3ds header + -priv.bin, then recover.\n");
    if (!ShowPrompt(true, "Advanced save recovery%s\n \n%s%s%sTitle ID: %s\n%s\n \nRead the %s (read-only).\n%s%s \nOutput folder:\n%s/\n%sContinue?",
            game ? "" : " (generic mode)", game ? "Game: " : "", game ? game : "", game ? "\n" : "", R->tidstr, R->brief, SRCNAME(kind), what,
            game ? "" : "No special support: every file is\nchecked with the save hash tree only.\n", R->run,
            R->can_dec ? "Verified result: Checkpoint folder.\n" : ""))
        return 1;
    if ((fvx_rmkdir(R->run) != FR_OK) && !PathExist(R->run)) {
        ShowPrompt(false, "Advanced save recovery\n \nCould not create\n%s\nNothing was written.", R->run);
        return 1;
    }
    R->rc = 0x8000;
    if ((R->rep = (char*) malloc(R->rc))) R->rep[0] = 0;

    PreflightRead();
    Section1(game, path);
    PreflightText();
    u32 size = 0, ret = 1;
    u8* img = DecryptStage(&size);
    char scr[640];
    int dec_ok = (img != NULL);
    if (!img) {
        CopyRaw();
        Rp("\n=== 4. recovery result ===\nnot attempted: no decrypted save image\n");
        Out("Checkpoint: nothing written\n");
        snprintf(scr, sizeof(scr), "No decrypted save:\n%s\n \n%s%sNothing was decrypted.\n", R->why, R->brief, R->raw ? "Raw files copied to raw/.\n" : "");
    } else {
        // the raw reads are not needed any more (the page classes stay for the salvage)
        free(R->raw); free(R->raw2);
        R->raw = R->raw2 = NULL;
        ret = game ? RecoverPokemon(img, size, game, scr, sizeof(scr)) : RecoverGeneric(img, size, scr, sizeof(scr));
        free(img);
    }

    // item 4: one result screen; the decrypted image (user data) is saved only on request (default No)
    const char* gm = game ? "" : " (generic mode)";
    if (dec_ok && (R->plan != PL_ENC)) {
        if (ShowPrompt(true, "Advanced save recovery%s\n \n%s \nFolder: %s/\n \nA = also save the decrypted image\n    for diagnostics?\nB = no (default)", gm, scr, R->run)) {
            char dp[160];
            u32 fl = 0;
            if (R->base[0]) snprintf(dp, sizeof(dp), "%s/%s.dec.sav", R->run, R->base);
            else snprintf(dp, sizeof(dp), "%s/decrypted_save.bin", R->run);
            Out("decrypted image (diagnostics): %s %s\n", PathMoveCopy(dp, R->dec, &fl, false) ? "saved" : "WRITE FAILED", dp);
        } else Out("decrypted image (diagnostics): not saved (default)\n");
    } else ShowPrompt(false, "Advanced save recovery%s\n \n%s \nFolder: %s/", gm, scr, R->run);

    char rp[100];
    snprintf(rp, sizeof(rp), "%s/report.txt", R->run);
    Rp("\n=== 5. outputs written ===\n%sreport: %s\nnothing was written to the cart or next to the source files\n", R->outs, rp);
    WriteCrlf(rp, R->rep ? R->rep : "GodMode9 Advanced save recovery report\nout of memory\n");
    return ret;
}

u32 AdvancedSaveRecovery(const char* path) {
    R = (AsrRun*) calloc(1, sizeof(AsrRun));
    if (!R) {
        ShowPrompt(false, "Advanced save recovery\n \nOut of memory.");
        return 1;
    }
    u32 ret = AsrRunAll(path);
    asr_raw_free(&R->sv);
    free(R->raw);
    free(R->raw2);
    free(R->rep);
    free(R);
    R = NULL;
    return ret;
}
