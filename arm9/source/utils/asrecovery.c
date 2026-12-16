// Advanced Save Recovery (ASR) - GodMode9 integration
// Reads the inserted 3DS cartridge save (or the SD save of a digital title, read-only), lets GodMode9's own
// on-console cart save crypto (gamecart/save_ctr.c, exposed as C:/<name>.dec.sav) decrypt it,
// extracts "main" with asrcore.c (normal mode, automatic salvage mode on failure) and writes it
// as a Checkpoint backup: 0:/3ds/Checkpoint/saves/<0xUNIQUE title>/advanced save recovery/main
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

#define ASR_BUILD_TAG "GodMode9 RefFix " VERSION " + Advanced save recovery asr7 (generic mode for any 3DS cart or digital SD title save incl. newest + previous state; Pokemon X/Y/OR/AS/Sun/Moon/US/UM keep their dedicated path; raw survey + partial main for NER Pokemon Recovery on failure; raw diagnosis without .dec.sav; SD copies of cart saves: .dec.sav, or .sav + .3ds + private header)"

static void WriteCrlf(const char* rpath, const char* rep);

// Write the text report to 0:/gm9/out (also when recovery failed, for debugging).
// extra: cartridge-level lines collected before asr_run (sizes, cart type). No key material.
static void WriteReport(const char* rpath, const char* game, const char* tidstr, const char* extra,
                        const AsrResult* res, const char* folder, int prev_state, const char* diag_note) {
    char* rep = (char*) malloc(sizeof(res->log) + 2048);
    if (!rep) return;
    u8 h[32];
    char hs[65] = "-";
    if (res->main) {
        sha_quick(h, res->main, res->main_size, SHA256_MODE);
        for (u32 i = 0; i < 32; i++) snprintf(hs + 2*i, 3, "%02x", h[i]);
    }
    int l = snprintf(rep, 2048,
        "GodMode9 Advanced save recovery report\r\n"
        "build: %s\r\n"
        "game: %s (%s)\r\nmode: %s\r\nresult: %s\r\nreason: %s\r\nerror: %s\r\nnormal mode note: %s\r\n"
        "candidate: %s\r\nprevious save state used: %s\r\n"
        "game blocks: %lu, bad CRC16: %lu, fixed by swapping copies: %lu, IVFC-unverified DPFS blocks: %lu\r\n"
        "main: %s (0x%lX bytes) sha256 %s\r\nprev state: %s\r\n"
        "diagnostic image: %s\r\n"
        "%s\r\n",
        ASR_BUILD_TAG,
        game, tidstr, (res->mode == ASR_MODE_NORMAL) ? "NORMAL" : "SALVAGE (automatic)",
        asr_verdict_str(res->verdict), res->reason, res->error[0] ? res->error : "-", res->normal_fail[0] ? res->normal_fail : "-",
        res->best_tag, res->used_previous_state ? "YES" : "no",
        res->crc_blocks, res->crc_bad, res->crc_fixed, res->unverified_blocks,
        res->main ? folder : "(not written)", res->main_size, hs,
        prev_state == 1 ? "written" : (prev_state == 0 ? "-" : "write failed"),
        diag_note ? diag_note : "not saved",
        extra ? extra : "");
    if (l > 0 && l < 2048) {
        memcpy(rep + l, res->log, strlen(res->log) + 1);
        WriteCrlf(rpath, rep);
    }
    free(rep);
}

// defined (non-static) in gameutil.c, not exported in gameutil.h
u32 LoadSmdhFromGameFile(const char* path, Smdh* smdh);
u32 GetTitleIdTmdPath(char* path_tmd, const u64 title_id, bool from_emunand);
// gamecart/save_ctr.c, virtual/vcart.c (asr7: SD copies of CARD2 cart saves)
typedef u32 (*CtrSaveRomRead)(void* buffer, u64 offset, u32 count, void* ctx);
u32 SetupCtrCard2SaveKeyFromDump(const u8* ncsd_hdr, const u8* priv_hdr, CtrSaveRomRead rom_read, void* ctx, u32* crypto);
void DecryptCtrCard2SaveBuffer(u8* buffer, u32 size);
void RefreshVCartSaveCrypto(void);

// asr7: where the image of an SD copy came from (report)
static char g_srcnote[400];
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

// ---------------------------------------------------------------------------------------------
// Generic mode: any 3DS (CTR) cartridge title. Everything is extracted and rated by the IVFC hash tree only.
// ---------------------------------------------------------------------------------------------

// read the whole decrypted save (GM9 decrypts on-console, wear leveling already resolved for SPI carts)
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

static void SaveDiagImage(const char* tidstr, const char* ts, const char* dec_path, char* note, size_t nsz) {
    char dp[160];
    snprintf(dp, sizeof(dp), "%s/ASR_%s_%s.dec.sav", OUTPUT_PATH, tidstr, ts);
    u32 fl = 0;
    bool ok = PathCopy(dp, dec_path, &fl);
    if (note) snprintf(note, nsz, "%s %s", ok ? "saved:" : "WRITE FAILED:", dp);
    ShowPrompt(false, "Advanced save recovery\n \n%s\n%s", ok ? "Diagnostic image saved:" : "Could not save diagnostic image:", dp);
}

// asr6: when no verified main could be built (Pokemon path). Looks at the raw cart read (is the save area really
// ciphertext?) and rebuilds a best-effort, UNVERIFIED main for NER Pokemon Recovery / PKHeX. Never writes to Checkpoint
// (Checkpoint would restore it to the game): the files go to 0:/gm9/out/ASR_<tid>_<ts> for NER/.
// Appends its findings to the report (r->log). summary gets 2-4 short lines for the prompt.
static void SalvageForNer(const u8* img, u32 size, u64 tid, const char* tidstr, const char* ts, const char* sav_path,
                          AsrResult* r, char* summary, size_t ssz) {
    AsrRawSurvey sv;
    u8* bad = NULL;
    int have_sv = 0;
    summary[0] = 0;
    u32 raw_size = sav_path[0] ? FileGetSize(sav_path) : 0;
    if (raw_size >= ASR_RAW_PAGE && raw_size <= 0x110000) {
        u8* raw = (u8*) malloc(raw_size);
        if (raw && FileGetData(sav_path, raw, raw_size, 0) == raw_size && asr_raw_survey(raw, raw_size, &sv) == 0) {
            have_sv = 1;
            // CARD2: the decrypted image has the same offsets as the raw read, so a page that is not ciphertext is unreadable
            if (raw_size == size && (bad = (u8*) malloc(sv.pages))) for (u32 i = 0; i < sv.pages; i++) bad[i] = (sv.cls[i] != ASR_PG_CIPHER);
        }
        free(raw);
    }
    size_t ll = strlen(r->log);
    if (have_sv) {
        u32 nc = sv.pages - sv.n[ASR_PG_CIPHER];
        snprintf(r->log + ll, sizeof(r->log) - ll, "\n--- asr6 raw survey ---\n%s%s", sv.text,
            !bad ? "  (not a CARD2 1:1 image: shown for information only; SPI saves keep their block map in plain text)\n" :
            nc ? "  => the pages that are not ciphertext did not come back from the cart as save data:\n     decryption and parsing cannot succeed there, whatever the keys (a medium problem, not a software one)\n" : "");
        if (bad && nc) snprintf(summary, ssz, "Raw check: %lu%% of the save area\nis not save data (cart did not\nreturn it). Not a software error.\n", (unsigned long) (nc * 100u / sv.pages));
        asr_raw_free(&sv);
    }
    AsrSalvage sl;
    ShowString("Advanced save recovery\n \nLooking for usable parts\nfor NER Pokemon Recovery...");
    asr_salvage(img, size, tid, bad, &sl);
    ll = strlen(r->log);
    snprintf(r->log + ll, sizeof(r->log) - ll, "\n--- asr6 salvage for NER Pokemon Recovery ---\n%s", sl.text);
    char dir[160], path[200];
    snprintf(dir, sizeof(dir), "%s/ASR_%s_%s for NER", OUTPUT_PATH, tidstr, ts);
    const u8* out = sl.main;
    u32 osz = sl.main_size;
    u8* zimg = NULL;
    const char* name = "main";
    if (!out && sl.pkm_image) {
        // no copy of the main: the readable image (unreadable pages zeroed) still lets the tool find the Pokemon
        zimg = (u8*) malloc(size);
        if (zimg) {
            memcpy(zimg, img, size);
            if (bad) for (u32 i = 0; i < size / ASR_RAW_PAGE; i++) if (bad[i]) memset(zimg + i * ASR_RAW_PAGE, 0, ASR_RAW_PAGE);
            out = zimg; osz = size; name = "salvage_image.bin";
        }
    }
    int written = 0;
    if (out && (fvx_rmkdir(dir) == FR_OK || PathExist(dir))) {
        snprintf(path, sizeof(path), "%s/%s", dir, name);
        written = FileSetData(path, out, osz, 0, true);
    }
    ll = strlen(r->log);
    snprintf(r->log + ll, sizeof(r->log) - ll, "salvage output: %s%s%s\n", out ? (written ? "written " : "WRITE FAILED ") : "nothing usable", out ? dir : "", out ? (sl.main ? "/main" : "/salvage_image.bin") : "");
    size_t sl0 = strlen(summary);
    if (out && written)
        snprintf(summary + sl0, ssz - sl0, "Partial data for NER Pokemon\nRecovery (%s, %lu Pokemon\nwith valid checksum):\n%s/%s\n",
            sl.main ? "rebuilt main" : "no main found", (unsigned long) (sl.main ? sl.pkm_main : sl.pkm_image), dir, name);
    else
        snprintf(summary + sl0, ssz - sl0, "No usable parts found for\nNER Pokemon Recovery.\n");
    free(zimg);
    asr_salvage_free(&sl);
    free(bad);
}

// value of "key : value" in the GM9 cart info text (C:/NAME.txt)
static void TxtField(char* out, size_t osz, const char* txt, const char* key) {
    size_t n = 0;
    const char* p = strstr(txt, key);
    p = p ? strchr(p, ':') : NULL;
    if (p) for (p++; *p == ' '; p++);
    while (p && *p && *p != '\n' && *p != '\r' && n + 1 < osz) out[n++] = *p++;
    out[n] = 0;
    if (!n) strcpy(out, "?");
}

// flash facts for the prompts/report: chip type and ID as GM9 reports them, size relation, wear leveling, blank
static int FlashInfo(char* out, size_t osz, char* brief, size_t bsz, const char* base, u32 size, int* raw_blank) {
    char path[96], txt[768] = { 0 }, st[32], id[32];
    snprintf(path, sizeof(path), "C:/%s.txt", base);
    FileGetData(path, txt, sizeof(txt) - 1, 0);
    TxtField(st, sizeof(st), txt, "Save Type");
    TxtField(id, sizeof(id), txt, "Save chip ID");
    snprintf(path, sizeof(path), "C:/%s.sav", base);
    u32 raw_size = FileGetSize(path);
    int wl = 0, blank = 0;
    u8* raw = (raw_size >= 0x1000 && raw_size <= 0x110000) ? (u8*) malloc(raw_size) : NULL;
    if (raw && (FileGetData(path, raw, raw_size, 0) == raw_size)) {
        wl = asr_spi_version(raw, raw_size);
        blank = asr_blank_kind(raw, raw_size);
    }
    free(raw);
    *raw_blank = blank;
    bool card2 = (strncasecmp(st, "CARD2", 5) == 0);
    if (card2)
        snprintf(brief, bsz, "Save type: CARD2 (no flash chip), 0x%lX bytes\nWear leveling: no%s", size, blank ? "\nSAVE IS BLANK (all 0xFF/0x00)" : "");
    else
        snprintf(brief, bsz, "Save chip: %s, ID %s, 0x%lX bytes\nWear leveling: %s%s", st, id, size, wl ? "yes" : "no", blank ? "\nSAVE CHIP IS BLANK (all 0xFF/0x00)" : "");
    snprintf(out, osz,
        "save chip type (GM9): %s%s\n"
        "save chip ID (GM9): %s\n"
        "save size: 0x%lX (.sav 0x%lX; %s)\n"
        "wear leveling: %s\n"
        "flash content: %s\n",
        st, card2 ? " (CARD2: the save is stored in the cart's own memory, no separate flash chip)" : "", id, size, raw_size,
        (raw_size == size) ? "same size: no wear leveling" : (raw_size == size + 0x2000) ? ".sav = save + 0x2000: wear leveling resolved by GM9" : "unexpected size relation",
        wl ? (wl == 2 ? "present (V2, 1 MiB flash), resolved" : "present (V1), resolved") : "not detected",
        blank ? "BLANK (all 0xFF or 0x00): the game never saved or the save was erased" : "contains data");
    return wl;
}

// facts for the prompts/report of a digital (SD) title save: no flash chip, no wear leveling, image read as-is
static void SdInfo(char* out, size_t osz, char* brief, size_t bsz, char drv, const char* path, u32 size) {
    if (drv == 'F') {
        snprintf(brief, bsz, "Copy of a cart save (not the cart),\n0x%lX bytes", size);
        snprintf(out, osz, "source: copy of a cartridge save on the SD card (not the cart itself)\r\n"
            "decrypted image: %s (0x%lX bytes)\r\n%s\r\n", path, size, g_srcnote);
        return;
    }
    const char* dn = (drv == 'B') ? "EmuNAND SD" : "SysNAND SD";
    snprintf(brief, bsz, "SD title save (digital), drive %c:\nNo wear leveling, 0x%lX bytes", drv, size);
    snprintf(out, osz,
        "source: SD title save of a digital title (not a cartridge)\r\n"
        "drive: %c: (%s), read-only; GodMode9 decrypts the save transparently\r\n"
        "path: %s\r\n"
        "save image size: 0x%lX (plain DISA container, no wear leveling, no save chip)\r\n",
        drv, dn, path, size);
}

// text report: LF -> CRLF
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

static void WriteGenReport(const char* rpath, const char* tidstr, const char* extra, const AsrGenResult* G,
                           const char* folder, const char* prev_folder, const char* diag_note, u32 nfail) {
    const AsrResult* r = &G->r;
    size_t ll = strlen(r->log), tl = G->table ? strlen(G->table) : 0;
    char* rep = (char*) malloc(2048 + ll + tl + strlen(extra));
    if (!rep) return;
    int l = snprintf(rep, 2048 + strlen(extra),
        "GodMode9 Advanced save recovery report (GENERIC mode)\nbuild: %s\ntitle ID: %s\n"
        "mode: %s\nresult: %s\nreason: %s\nerror: %s\nsave state used: %s%s\n"
        "files: %lu (%lu FULLY VERIFIED, %lu RECOVERED FROM PREVIOUS COPY, %lu UNVERIFIED), write failures: %lu\n"
        "output folder (%s): %s\nprevious state folder (%s): %s\ndiagnostic image: %s\n%s\n",
        ASR_BUILD_TAG, tidstr, (r->verdict == ASR_V_FAILED) ? "-" : (r->mode == ASR_MODE_NORMAL) ? "NORMAL" : "SALVAGE (automatic)",
        asr_verdict_str(r->verdict), r->reason, r->error[0] ? r->error : "-", G->anchor[0] ? G->anchor : "-",
        r->disa_header_broken ? " (DISA header damaged)" : "",
        G->n_files - G->n_dirs, G->n_full, G->n_prev, G->n_unv, nfail,
        G->n_alt ? "newest save state" : (r->used_previous_state ? "previous save state" : "save state"), folder,
        "older save state, complete copy", prev_folder, diag_note, extra);
    if (l > 0) {
        memcpy(rep + l, r->log, ll);
        if (tl) memcpy(rep + l + ll, G->table, tl);
        rep[l + ll + tl] = 0;
        WriteCrlf(rpath, rep);
    }
    free(rep);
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

static u32 AsrGeneric(const char* base, u64 tid, const char* tidstr, const char* dec_path, const char* sav_path,
                      const char* priv_path, const char* rom_path, char sd_drv) {
    u8* img = NULL;
    AsrGenResult* G = NULL;
    u32 ret = 1, size = 0, nfail = 0;
    char extra[640], brief[160], nds_path[128];
    int raw_blank = 0;

    if (!sd_drv && !tid) {
        snprintf(nds_path, sizeof(nds_path), "C:/%s.nds", base);
        ShowPrompt(false, "Advanced save recovery\n \n%s\nNothing was written.", PathExist(nds_path) ?
            "DS / DSi cartridges are not covered\n(3DS cartridge saves only)." : "Could not read the title ID from the\ncart header (not a 3DS cartridge?).");
        return 1;
    }
    if (!sd_drv && (!PathExist(sav_path) || !PathExist(priv_path))) {
        ShowPrompt(false, "Advanced save recovery\n \nCart save (.sav) or private header\n(-priv.bin) not found.\nNothing was written.");
        return 1;
    }
    if (!PathExist(dec_path)) {
        ShowPrompt(false, "Advanced save recovery\n \n%s not found:\n%s\nNothing was written.", (sd_drv == 'F') ? "Save copy" : "SD title save", dec_path);
        return 1;
    }
    char ckpt[200], folder[300], prev_folder[300], ts[20], altmsg[160] = "";
    bool ckpt_exists = false;
    FindCheckpointFolder(ckpt, sizeof(ckpt), tid, rom_path, &ckpt_exists);
    if (sd_drv) SdInfo(extra, sizeof(extra), brief, sizeof(brief), sd_drv, dec_path, FileGetSize(dec_path));
    else FlashInfo(extra, sizeof(extra), brief, sizeof(brief), base, FileGetSize(dec_path), &raw_blank);
    if (!ShowPrompt(true, "Advanced save recovery (generic mode)\n \nTitle ID: %s\n%s\n \nNo special support for this title: all files\nof the save are extracted and checked with\nthe save hash tree only.\nRead the %s (read-only) and save\nthe files to the Checkpoint folder?", tidstr, brief, SRCNAME(sd_drv)))
        return 1;

    img = ReadCartImage(dec_path, &size);
    if (!img) return 1;
    G = (AsrGenResult*) malloc(sizeof(AsrGenResult));
    if (!G) {
        ShowPrompt(false, "Advanced save recovery\n \nOut of memory.");
        goto done;
    }
    int rc = asr_generic_run(img, size, tid, 0, G, AsrProgress);
    free(img); img = NULL;
    TimeStamp(ts, sizeof(ts));

    if (rc < 0 || !G->n_files) {
        char rp0[128];
        snprintf(rp0, sizeof(rp0), "%s/ASR_%s_%s.txt", OUTPUT_PATH, tidstr, ts);
        WriteGenReport(rp0, tidstr, extra, G, "(not written)", "-", "not saved", 0);
        if (ShowPrompt(true, "Advanced save recovery (generic mode)\n \nResult: FAILED\n%s%s\n \nNothing was written to Checkpoint.\nReport: %s\n \nAlso save decrypted image for diagnostics?\n(default: No = press B)",
                raw_blank ? "The save chip is blank (never saved).\n" : "", G->r.error, rp0))
            SaveDiagImage(tidstr, ts, dec_path, NULL, 0);
        goto done;
    }

    snprintf(folder, sizeof(folder), "%s/%s", ckpt, ASR_BACKUP_NAME);
    snprintf(prev_folder, sizeof(prev_folder), "%s/%s", ckpt, ASR_PREV_NAME);
    if (PathExist(folder) || (G->n_alt && PathExist(prev_folder))) {
        const char* opts[3] = { "Save as new folder (with date/time)", "Overwrite existing", "Cancel" };
        u32 sel = ShowSelectPrompt(3, opts, "Advanced save recovery\n \nA previous result already exists in:\n%s", ASR_BACKUP_NAME);
        if (sel == 1) {
            snprintf(folder, sizeof(folder), "%s/%s %s", ckpt, ASR_BACKUP_NAME, ts);
            snprintf(prev_folder, sizeof(prev_folder), "%s/%s %s", ckpt, ASR_PREV_NAME, ts);
        } else if (sel != 2) {
            ShowPrompt(false, "Advanced save recovery\n \nCancelled. Nothing was written.");
            goto done;
        }
    }
    if (!CheckWritePermissions(ckpt)) goto done;
    if (!WriteGenFiles(folder, G->files, G->n_files, G->data, &nfail)) {
        ShowPrompt(false, "Advanced save recovery\n \nFailed writing to\n%s", folder);
        goto done;
    }
    if (G->n_alt) {
        if (!WriteGenFiles(prev_folder, G->alt_files, G->n_alt, G->alt_data, &nfail)) nfail++;
        snprintf(altmsg, sizeof(altmsg), "Main folder = NEWEST state. Older state\n(%lu files, %s) in '(prev state)'.\n", (unsigned long) (G->n_alt - G->alt_dirs), G->alt_unv ? "some UNVERIFIED" : "hash-verified");
    }
    char rpath[128], diag_note[200] = "not saved";
    snprintf(rpath, sizeof(rpath), "%s/ASR_%s_%s.txt", OUTPUT_PATH, tidstr, ts);
    ShowPrompt(false, "Advanced save recovery (generic mode)\n \nTitle ID: %s\nMode: %s\nResult: %s\nFiles: %lu, verified %lu, prev. copy %lu,\nUNVERIFIED %lu%s\n%s%s%s \nSaved: %s\nReport: %s",
        tidstr, (G->r.mode == ASR_MODE_NORMAL) ? "NORMAL" : "SALVAGE (automatic)",
        asr_verdict_str(G->r.verdict), G->n_files - G->n_dirs, G->n_full, G->n_prev, G->n_unv,
        nfail ? " (write errors!)" : "",
        G->r.used_previous_state ? "NOTE: the latest save state was broken,\nan older one was used.\n" : "", altmsg,
        (G->n_unv || G->r.verdict != ASR_V_FULL) ? "See the report: unverified files may be bad!\n" : "",
        folder, rpath);
    if (ShowPrompt(true, "Advanced save recovery\n \nAlso save decrypted image for diagnostics?\n \nIt would be written to\n0:/gm9/out (decrypted save data).\n \nA = Yes    B = No (default)"))
        SaveDiagImage(tidstr, ts, dec_path, diag_note, sizeof(diag_note));
    WriteGenReport(rpath, tidstr, extra, G, folder, G->n_alt ? prev_folder : "(none: no differing older state)", diag_note, nfail);
    ret = nfail ? 1 : 0;

done:
    free(img);
    if (G) { asr_generic_free(G); free(G); }
    return ret;
}

// ---------------------------------------------------------------------------------------------
// asr7: no .dec.sav (the cart save crypto could not be set up), and SD copies of cart dumps
// ---------------------------------------------------------------------------------------------

static void Hex32(char* out, const u8* h) {
    for (u32 i = 0; i < 32; i++) snprintf(out + 2*i, 3, "%02x", h[i]);
}

// copy one file into the raw bundle folder (data == NULL: read the small file src first)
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

// Diagnose the raw (encrypted) .sav when there is no decrypted image: page survey, two reads compared (cart only),
// cart info (.txt) and NCSD save crypto fields in a report 0:/gm9/out/ASR_<tid>_<time>_noDec.txt; on a cart, optionally
// (default No) copies .sav, -priv.bin and .txt to 0:/gm9/out/ASR_<tid>_<time> raw bundle/. Never writes to the cart or Checkpoint.
static u32 AsrNoDec(const char* tidstr, const char* sav, const char* priv, const char* rom, const char* txt, int cart, const char* why) {
    u32 size = FileGetSize(sav), ndiff = 0, first = 0, ret = 1, nb = 0;
    if (!ShowPrompt(true, "Advanced save recovery\n \nNo decrypted save (.dec.sav):\n%s\n \nDiagnose the raw .sav instead?\n(read-only; a report is written\nto 0:/gm9/out)", why))
        return 1;
    if (size < ASR_RAW_PAGE || size > 0x800000) {
        ShowPrompt(false, "Advanced save recovery\n \nRaw save (.sav) missing or of\nunexpected size (0x%lX).\nNothing was written.", size);
        return 1;
    }
    u8* a = (u8*) malloc(size);
    u8* b = cart ? (u8*) malloc(size) : NULL;
    char* rep = (char*) malloc(0x2000);
    AsrRawSurvey sv;
    sv.cls = NULL;
    char brief[200], ts[20], rpath[128], bdir[128], hs1[65], hs2[65] = "- (file copy: one read only)", ncl[200], *txb = NULL;
    u8 h[32], nc[0x200];
    char why1[200];
    snprintf(why1, sizeof(why1), "%s", why);
    for (char* p = why1; *p; p++) if (*p == '\n') *p = ' ';
    if (!a || !rep || (cart && !b)) {
        ShowPrompt(false, "Advanced save recovery\n \nOut of memory.");
        goto done;
    }
    for (int k = 0; k < (cart ? 2 : 1); k++) {
        ShowString("Advanced save recovery\n \nReading the raw save (read-only)\nread %d of %d...", k + 1, cart ? 2 : 1);
        if (FileGetData(sav, k ? b : a, size, 0) != size) {
            ShowPrompt(false, "Advanced save recovery\n \nError reading\n%s\nNothing was written.", sav);
            goto done;
        }
    }
    if (cart) {
        ndiff = asr_raw_compare(a, b, size, &first);
        asr_sha256(h, b, size);
        Hex32(hs2, h);
    }
    asr_sha256(h, a, size);
    Hex32(hs1, h);
    if (asr_raw_survey(a, size, &sv) != 0) {
        ShowPrompt(false, "Advanced save recovery\n \nOut of memory.");
        goto done;
    }
    snprintf(ncl, sizeof(ncl), "NCSD header: not available (no .3ds)");
    if (*rom && (FileGetData(rom, nc, 0x200, 0) == 0x200))
        snprintf(ncl, sizeof(ncl), "NCSD header (%s): magic %s, save crypto flags [1]=%02X [3]=%02X [7]=%02X, extra keysel %02X",
            rom, memcmp(nc + 0x100, "NCSD", 4) ? "MISSING (header not read correctly)" : "ok", nc[0x189], nc[0x18B], nc[0x18F], nc[0x1FF]);
    TimeStamp(ts, sizeof(ts));
    snprintf(rpath, sizeof(rpath), "%s/ASR_%s_%s_noDec.txt", OUTPUT_PATH, tidstr, ts);
    int l = snprintf(rep, 0x2000,
        "GodMode9 Advanced save recovery report (NO .dec.sav: raw diagnosis, nothing was decrypted or written to Checkpoint)\n"
        "build: %s\ntitle ID: %s\nsource: %s (%s)\nwhy: %s\nraw .sav size: 0x%lX\nread 1 sha256: %s\nread 2 sha256: %s\n"
        "-priv.bin: %s (0x%lX bytes)\n%s\n",
        ASR_BUILD_TAG, tidstr, sav, cart ? "cartridge, read twice" : "file copy", why1, size, hs1, hs2,
        PathExist(priv) ? "present" : "MISSING", (u32) FileGetSize(priv), ncl);
    char brief0[200] = "";
    if (l > 0 && l < 0x1000) asr_nodec_text(&sv, cart ? 2 : 1, ndiff, first, rep + l, 0x2000 - 0x600 - l, brief0, sizeof(brief0));
    snprintf(brief, sizeof(brief), "%s", brief0);
    int bundle = cart && ShowPrompt(true, "Advanced save recovery\n \nNo .dec.sav - raw diagnosis\n%sReport: %s\n \nCopy .sav, -priv.bin and .txt into\none folder to send to a rescuer?\n(default: No = press B)", brief, rpath);
    if (!cart) ShowPrompt(false, "Advanced save recovery\n \nNo .dec.sav - raw diagnosis\n%sReport: %s", brief, rpath);
    if (bundle) {
        snprintf(bdir, sizeof(bdir), "%s/ASR_%s_%s raw bundle", OUTPUT_PATH, tidstr, ts);
        nb = BundleFile(bdir, "", sav, a, size) + BundleFile(bdir, "", priv, NULL, 0) + BundleFile(bdir, "", txt, NULL, 0);
        if (ndiff) nb += BundleFile(bdir, "read2_", sav, b, size);
    }
    l = strlen(rep);
    l += snprintf(rep + l, 0x2000 - l, "raw bundle: %s%s (%lu files)\n", bundle ? bdir : "not saved", (bundle && nb < 3) ? " INCOMPLETE" : "", nb);
    txb = (char*) calloc(1, 0x401);
    if (txb && *txt) FileGetData(txt, txb, 0x400, 0);
    l += snprintf(rep + l, 0x2000 - l, "\n--- cart info (%s) ---\n%s\n\n--- raw survey ---\n", *txt ? txt : "-", (txb && *txb) ? txb : "(not available)");
    if (l > 0 && l < 0x2000) snprintf(rep + l, 0x2000 - l, "%s", sv.text);
    WriteCrlf(rpath, rep);
    if (bundle) ShowPrompt(false, "Advanced save recovery\n \nRaw bundle%s:\n%s", (nb < 3) ? " (INCOMPLETE)" : "", bdir);
    ret = 0;

done:
    asr_raw_free(&sv);
    free(txb);
    free(rep);
    free(b);
    free(a);
    return ret;
}

static u32 RomFileRead(void* buffer, u64 offset, u32 count, void* ctx) {
    UINT br = 0;
    return ((fvx_qread((const char*) ctx, buffer, offset, count, &br) == FR_OK) && (br == count)) ? 0 : 1;
}

// SD copy of an encrypted CARD2 cart save (<TID>_v<NN>.sav): decrypt it with the save key built (by the same code as for
// the inserted cart, gamecart/save_ctr.c) from the .3ds/.trim.3ds header + ExHeader and this cart's -priv.bin, check
// the DISA container and write <TID>_v<NN>.dec.sav next to it. 0 = written (dec), else handled here (diagnosis / error).
static u32 AsrDecryptCopy(const char* tidstr, const char* sav, const char* priv, const char* rom, const char* txt, const char* dec) {
    u8 ncsd[0x200], pv[0x50];
    u32 size = FileGetSize(sav), crypto = 0;
    if (!*rom || !PathExist(priv))
        return AsrNoDec(tidstr, sav, priv, rom, txt, 0, "encrypted cart save copy. To decrypt\nit, put next to it (same name):\n- the -priv.bin of THIS cart\n- a .3ds or .trim.3ds dump of the\n  SAME game version (any good cart)");
    if ((size < 0x1000) || (size > 0x800000) || (size & 0x1FF) || (FileGetData(rom, ncsd, 0x200, 0) != 0x200) ||
        memcmp(ncsd + 0x100, "NCSD", 4) || (FileGetData(priv, pv, 0x50, 0) != 0x50)) {
        ShowPrompt(false, "Advanced save recovery\n \nUnexpected .sav size (0x%lX), or the\n.3ds header / -priv.bin is not valid.\nNothing was written.", size);
        return 1;
    }
    if (!ShowPrompt(true, "Advanced save recovery\n \nEncrypted cart save copy. Decrypt it\nwith the key built from the .3ds\nheader + -priv.bin, write\n%s\nand run the recovery on it?", dec))
        return 1;
    u8* img = (u8*) malloc(size);
    if (!img || (FileGetData(sav, img, size, 0) != size)) {
        free(img);
        ShowPrompt(false, "Advanced save recovery\n \nCould not read the save copy.\nNothing was written.");
        return 1;
    }
    ShowString("Advanced save recovery\n \nDecrypting the save copy...");
    u32 rc = SetupCtrCard2SaveKeyFromDump(ncsd, pv, RomFileRead, (void*) rom, &crypto);
    if (!rc) DecryptCtrCard2SaveBuffer(img, size);
    RefreshVCartSaveCrypto(); // the inserted cart (if any) gets its own save keys back
    bool ok = !rc && !memcmp(img + 0x100, "DISA", 4);
    bool w = ok && FileSetData(dec, img, size, 0, true);
    free(img);
    if (!ok) return AsrNoDec(tidstr, sav, priv, rom, txt, 0, (rc == 2) ? "not a CARD2 cart (-priv.bin): SD copies\nof SPI flash saves are not supported" :
        rc ? "the save key could not be set up\nfrom the .3ds header" : "decryption gave no save (no DISA):\nother game version, another cart's\n-priv.bin, or damaged data");
    if (!w) {
        ShowPrompt(false, "Advanced save recovery\n \nCould not write\n%s", dec);
        return 1;
    }
    snprintf(g_srcnote, sizeof(g_srcnote), "decrypted on the console from the encrypted copy %s\r\n"
        "save key: built from the FILE header of %s + %s (save crypto type %lu), not from a cart",
        sav, rom, priv, crypto);
    return 0;
}

u32 AdvancedSaveRecovery(const char* path) {
    char base[64];
    char dec_path[256], priv_path[256], rom_path[256], sav_path[256], txt_path[256];
    char tidstr[20];
    u64 tid = 0;
    u8* img = NULL;
    AsrResult* res = NULL;
    u32 ret = 1;
    char extra[512] = "";

    char sd_drv = ParseSdTitleSave(path, &tid);
    const char* fname = strrchr(path, '/');
    fname = fname ? fname + 1 : path;
    int dn = (!sd_drv && !(DriveType(path) & DRV_CART)) ? asr_dump_name(fname, &tid, base, sizeof(base)) : 0;
    g_srcnote[0] = '\0';
    if (dn) {
        // asr7: copy of a cart dump on the SD card (or any non-cart drive); title ID from the file name
        int dl = (int) (fname - path);
        snprintf(dec_path, sizeof(dec_path), "%.*s%s.dec.sav", dl, path, base);
        snprintf(sav_path, sizeof(sav_path), "%.*s%s.sav", dl, path, base);
        snprintf(priv_path, sizeof(priv_path), "%.*s%s-priv.bin", dl, path, base);
        snprintf(txt_path, sizeof(txt_path), "%.*s%s.txt", dl, path, base);
        snprintf(rom_path, sizeof(rom_path), "%.*s%s.3ds", dl, path, base);
        if (!PathExist(rom_path)) snprintf(rom_path, sizeof(rom_path), "%.*s%s.trim.3ds", dl, path, base);
        if (!PathExist(rom_path)) rom_path[0] = '\0';
        if (!PathExist(sav_path)) sav_path[0] = '\0';
        if (!PathExist(txt_path)) txt_path[0] = '\0';
        snprintf(tidstr, sizeof(tidstr), "%016llX", tid);
        if (PathExist(dec_path))
            snprintf(g_srcnote, sizeof(g_srcnote), "decrypted save copy (.dec.sav) used as-is: %s\r\ntitle ID: from the file name", dec_path);
        else if (AsrDecryptCopy(tidstr, sav_path, priv_path, rom_path, txt_path, dec_path) != 0)
            return 1;
        sd_drv = 'F';
    } else if (sd_drv) {
        // digital title: the image is the save itself (already decrypted by GM9 on A:/B:); SMDH comes from the title's TMD
        base[0] = sav_path[0] = priv_path[0] = rom_path[0] = '\0';
        snprintf(dec_path, sizeof(dec_path), "%s", path);
        if (GetTitleIdTmdPath(rom_path, tid, sd_drv == 'B') != 0) rom_path[0] = '\0';
    } else {
        if (!(DriveType(path) & DRV_CART) || !GetCartBaseName(base, sizeof(base), path)) {
            ShowPrompt(false, "Advanced save recovery\n \nPlease select the .sav (or -priv.bin)\nof a 3DS game cart in the GAMECART drive,\nthe SD title save (data/00000001.sav)\nof a digital title on A: / B:, or a copy\n<title ID>_v<NN>.sav / .dec.sav on SD.");
            return 1;
        }
        snprintf(dec_path, sizeof(dec_path), "C:/%s.dec.sav", base);
        snprintf(priv_path, sizeof(priv_path), "C:/%s-priv.bin", base);
        snprintf(sav_path, sizeof(sav_path), "C:/%s.sav", base);
        snprintf(rom_path, sizeof(rom_path), "C:/%s.3ds", base);
        if (!PathExist(rom_path)) snprintf(rom_path, sizeof(rom_path), "C:/%s.trim.3ds", base);
        snprintf(txt_path, sizeof(txt_path), "C:/%s.txt", base);

        // title ID from the cartridge NCSD header (media ID @ 0x108)
        u8 ncsd[0x200];
        if (PathExist(rom_path) && (fvx_qread(rom_path, ncsd, 0, sizeof(ncsd), NULL) == FR_OK) &&
            (memcmp(ncsd + 0x100, "NCSD", 4) == 0)) tid = getle64(ncsd + 0x108);
    }
    snprintf(tidstr, sizeof(tidstr), "%016llX", tid);

    // asr7: cart inserted, but GodMode9 could not set up its save crypto (no .dec.sav): diagnose the raw read instead
    if (!sd_drv && !PathExist(dec_path) && PathExist(sav_path)) {
        char nds[96];
        snprintf(nds, sizeof(nds), "C:/%s.nds", base);
        if (tid || !PathExist(nds))
            return AsrNoDec(tidstr, sav_path, priv_path, PathExist(rom_path) ? rom_path : "", txt_path, 1,
                "GodMode9 could not set up the\ncart save crypto");
    }

    const char* game = asr_game_name(tid);
    if (!game) return AsrGeneric(base, tid, tidstr, dec_path, sav_path, priv_path, rom_path, sd_drv);
    if (!sd_drv && (!PathExist(sav_path) || !PathExist(priv_path))) {
        ShowPrompt(false, "Advanced save recovery\n \nCart save (.sav) or private header\n(-priv.bin) not found.\nNothing was written.");
        return 1;
    }
    if (!PathExist(dec_path)) {
        ShowPrompt(false, "Advanced save recovery\n \n%s not found:\n%s\nNothing was written.", (sd_drv == 'F') ? "Save copy" : "SD title save", dec_path);
        return 1;
    }

    if (!ShowPrompt(true, "Advanced save recovery\n \nGame: %s\nTitle ID: %s\n \nRead the %s (read-only),\nextract 'main' and save it to the\nCheckpoint folder?", game, tidstr, SRCNAME(sd_drv)))
        return 1;

    // read the decrypted save image from the cartridge (GM9 decrypts on-console)
    u32 size = 0;
    img = ReadCartImage(dec_path, &size);
    if (!img) goto done;
    res = (AsrResult*) malloc(sizeof(AsrResult));
    if (!res) {
        ShowPrompt(false, "Advanced save recovery\n \nOut of memory.");
        goto done;
    }

    if (sd_drv) {
        char brief0[160];
        SdInfo(extra, sizeof(extra), brief0, sizeof(brief0), sd_drv, dec_path, size);
    } else {
        // cartridge-level diagnostics (sizes only, no key material)
        u32 raw_size = FileGetSize(sav_path);
        u32 priv_size = FileGetSize(priv_path);
        const char* ctype;
        if (raw_size && size == raw_size) ctype = "CARD2 (no wear leveling; .dec.sav size == .sav size)";
        else if (raw_size && size + 0x2000 == raw_size) ctype = "SPI flash (wear leveling resolved by GM9; .dec.sav size == .sav size - 0x2000)";
        else ctype = "unknown (.dec.sav / .sav size relationship unexpected)";
        snprintf(extra, sizeof(extra),
            "cartridge: %s\r\n"
            "C:/%s.sav size: 0x%lX\r\n"
            "C:/%s.dec.sav size: 0x%lX (image read: 0x%lX)\r\n"
            "C:/%s-priv.bin size: 0x%lX, present: %s\r\n"
            "save chip type: %s\r\n",
            base, base, raw_size, base, size, size, base, priv_size, PathExist(priv_path) ? "yes" : "no", ctype);
    }
    asr_run(img, size, tid, 0, res, AsrProgress);

    int failed = (!res->main || res->verdict == ASR_V_FAILED);
    if (failed) {
        char ts0[20], rp0[128], salv[320];
        TimeStamp(ts0, sizeof(ts0));
        SalvageForNer(img, size, tid, tidstr, ts0, (sd_drv && sd_drv != 'F') ? "" : sav_path, res, salv, sizeof(salv));   // asr6
        free(img); img = NULL;
        snprintf(rp0, sizeof(rp0), "%s/ASR_%s_%s.txt", OUTPUT_PATH, tidstr, ts0);
        WriteReport(rp0, game, tidstr, extra, res, "", 0, "not saved");
        int save_diag = ShowPrompt(true, "Advanced save recovery\n \nMode: %s\nResult: FAILED\n%s\n \n%sNothing was written to Checkpoint.\nReport: %s\n \nAlso save decrypted image for diagnostics?\n(default: No = press B)",
            (res->mode == ASR_MODE_NORMAL) ? "NORMAL" : "SALVAGE (automatic)", res->error, salv, rp0);
        if (save_diag) SaveDiagImage(tidstr, ts0, dec_path, NULL, 0);
        goto done;
    }

    free(img); img = NULL;

    // destination folder
    char ckpt[200], folder[300], prev_folder[300], ts[20];
    bool ckpt_exists = false;
    TimeStamp(ts, sizeof(ts));
    FindCheckpointFolder(ckpt, sizeof(ckpt), tid, rom_path, &ckpt_exists);
    snprintf(folder, sizeof(folder), "%s/%s", ckpt, ASR_BACKUP_NAME);
    snprintf(prev_folder, sizeof(prev_folder), "%s/%s", ckpt, ASR_PREV_NAME);

    char main_path[320];
    snprintf(main_path, sizeof(main_path), "%s/main", folder);
    bool clash = PathExist(main_path);
    if (res->prev) {
        char p2[320];
        snprintf(p2, sizeof(p2), "%s/main", prev_folder);
        clash = clash || PathExist(p2);
    }
    if (clash) {
        const char* opts[3] = { "Save as new folder (with date/time)", "Overwrite existing", "Cancel" };
        u32 sel = ShowSelectPrompt(3, opts, "Advanced save recovery\n \nA previous result already exists in:\n%s", ASR_BACKUP_NAME);
        if (sel == 1) {
            snprintf(folder, sizeof(folder), "%s/%s %s", ckpt, ASR_BACKUP_NAME, ts);
            snprintf(prev_folder, sizeof(prev_folder), "%s/%s %s", ckpt, ASR_PREV_NAME, ts);
        } else if (sel != 2) {
            ShowPrompt(false, "Advanced save recovery\n \nCancelled. Nothing was written.");
            goto done;
        }
    }

    if (!CheckWritePermissions(ckpt)) goto done;
    if (!WriteBackup(folder, res->main, res->main_size)) {
        ShowPrompt(false, "Advanced save recovery\n \nFailed writing to\n%s", folder);
        goto done;
    }
    bool prev_ok = false;
    if (res->prev) prev_ok = WriteBackup(prev_folder, res->prev, res->prev_size);

    // text report (outside the Checkpoint folder: Checkpoint would restore every file in a backup folder)
    char rpath[128];
    snprintf(rpath, sizeof(rpath), "%s/ASR_%s_%s.txt", OUTPUT_PATH, tidstr, ts);
    char diag_note[200] = "not saved";

    ShowPrompt(false, "Advanced save recovery\n \nGame: %s\nMode: %s\nResult: %s\n%s\n%s%s \nSaved: %s/main%s%s\nReport: %s",
        game,
        (res->mode == ASR_MODE_NORMAL) ? "NORMAL" : "SALVAGE (entered automatically)",
        asr_verdict_str(res->verdict), res->reason,
        res->used_previous_state ? "NOTE: the latest save state was broken,\nthe PREVIOUS save state was restored.\n" : "",
        (res->verdict != ASR_V_FULL) ? "Check the main with PKHeX before use!\n" : "",
        folder,
        res->prev ? "\nOther save state: " : "", res->prev ? ASR_PREV_NAME : "",
        rpath);
    if (ShowPrompt(true, "Advanced save recovery\n \nAlso save decrypted image for diagnostics?\n \nIt would be written to\n0:/gm9/out (decrypted save data).\n \nA = Yes    B = No (default)")) {
        SaveDiagImage(tidstr, ts, dec_path, diag_note, sizeof(diag_note));
    }
    WriteReport(rpath, game, tidstr, extra, res, folder, res->prev ? (prev_ok ? 1 : -1) : 0, diag_note);

    ret = 0;

done:
    free(img);
    if (res) { asr_result_free(res); free(res); }
    return ret;
}
