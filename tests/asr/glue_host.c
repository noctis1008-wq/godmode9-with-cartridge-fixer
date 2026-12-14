// Host test of the GodMode9 glue (utils/asrecovery.c): runs AdvancedSaveRecovery() against a fake cartridge folder.
//   usage: glue_host <cart_dir> <sd_dir> <C:/ path of the .sav, or A:/B: SD title save path> [select] [diag]
//          glue_host --cand <path>      prints 1/0: would the file menu show the ASR entry for this path?
// The digital-title cases use fake SD drives: "A:/" -> $ASR_A, "B:/" -> $ASR_B (any write to them is reported as WRITE-VIOLATION).
// <cart_dir> plays the "C:" drive (NAME.sav, NAME.dec.sav, NAME-priv.bin, NAME.3ds, NAME.txt), <sd_dir> the SD card ("0:").
// All prompts are printed and auto-answered: yes/A; the select prompt answers [select] (default 0).
#include <sys/stat.h>
#include <dirent.h>
#include "gm9stub.h"
#include <sys/stat.h>
#include <dirent.h>
#include <stdarg.h>
#include <unistd.h>
#include "asrecovery.h"
void sha256_host(uint8_t out[32], const void* data, uint32_t len);
static const char *CART, *SD; static int SELECT = 0, DIAG = 0;
// FAT is case-insensitive: resolve every path component of the fake SD drives case-insensitively
static void ci_resolve(char* out, size_t osz, const char* root, const char* rel) {
    snprintf(out, osz, "%s", root);
    char comp[256];
    while (*rel) {
        size_t n = strcspn(rel, "/");
        snprintf(comp, sizeof(comp), "%.*s", (int) (n < 255 ? n : 255), rel);
        rel += n; while (*rel == '/') rel++;
        if (!comp[0]) continue;
        char cand[1024]; snprintf(cand, sizeof(cand), "%s/%s", out, comp);
        struct stat st; struct __dirstream* d;
        if (stat(cand, &st) != 0 && (d = opendir(out))) {
            struct dirent* e;
            while ((e = readdir(d))) if (!strcasecmp(e->d_name, comp)) { snprintf(cand, sizeof(cand), "%s/%s", out, e->d_name); break; }
            closedir(d);
        }
        snprintf(out, osz, "%s", cand);
    }
}
static char* mp(const char* p) {
    static char b[1024];
    if (!strncmp(p, "C:/", 3)) snprintf(b, sizeof(b), "%s/%s", CART, p + 3);
    else if (!strncmp(p, "0:/", 3)) snprintf(b, sizeof(b), "%s/%s", SD, p + 3);
    else if (!strncmp(p, "A:/", 3) && getenv("ASR_A")) ci_resolve(b, sizeof(b), getenv("ASR_A"), p + 3);
    else if (!strncmp(p, "B:/", 3) && getenv("ASR_B")) ci_resolve(b, sizeof(b), getenv("ASR_B"), p + 3);
    else snprintf(b, sizeof(b), "/nonexistent/%s", p);
    return b;
}
static bool is_sdrv(const char* p) { return (p[0] == 'A' || p[0] == 'B') && p[1] == ':'; }
static bool wv(const char* p) { if (is_sdrv(p)) { printf("WRITE-VIOLATION %.40s\n", p); return true; } return false; }
u32 DriveType(const char* p) { return !strncmp(p, "C:/", 3) ? DRV_CART : is_sdrv(p) ? (DRV_FAT | DRV_ALIAS | (p[0] == 'A' ? DRV_SYSNAND : DRV_EMUNAND)) : 0; }
bool PathExist(const char* p) { struct stat st; return stat(mp(p), &st) == 0; }
size_t FileGetSize(const char* p) { struct stat st; return stat(mp(p), &st) == 0 ? (size_t) st.st_size : 0; }
size_t FileGetData(const char* p, void* d, size_t n, size_t o) { FILE* f = fopen(mp(p), "rb"); if (!f) return 0; fseek(f, o, SEEK_SET); size_t r = fread(d, 1, n, f); fclose(f); return r; }
bool FileSetData(const char* p, const void* d, size_t n, size_t o, bool c) { (void) o; (void) c; if (wv(p)) return false; FILE* f = fopen(mp(p), "wb"); if (!f) return false; size_t w = n ? fwrite(d, 1, n, f) : 0; fclose(f); return w == n; }
FRESULT fvx_qread(const char* p, void* b, size_t o, UINT n, UINT* br) { size_t r = FileGetData(p, b, n, o); if (br) *br = (UINT) r; return r == n ? FR_OK : FR_DENIED; }
static FRESULT mk(char* t) { struct stat st; if (stat(t, &st) == 0) return FR_OK; char* s = strrchr(t, '/'); if (!s) return FR_DENIED; *s = 0; FRESULT r = mk(t); *s = '/'; if (r) return r; return mkdir(t, 0755) == 0 ? FR_OK : FR_DENIED; }
FRESULT fvx_rmkdir(const char* p) { if (wv(p)) return FR_DENIED; char t[1024]; snprintf(t, sizeof(t), "%s", mp(p)); return mk(t); }
FRESULT fvx_rmkpath(const char* p) { if (wv(p)) return FR_DENIED; char t[1024]; snprintf(t, sizeof(t), "%s", mp(p)); char* s = strrchr(t, '/'); if (!s) return FR_DENIED; *s = 0; return mk(t); }

FRESULT fvx_opendir(DIR* d, const char* p) { d->h = opendir(mp(p)); return d->h ? FR_OK : FR_DENIED; }
FRESULT fvx_readdir(DIR* d, FILINFO* f) { struct dirent* e = d->h ? readdir((struct __dirstream*) d->h) : NULL; f->fname[0] = 0; if (!e) return FR_OK; snprintf(f->fname, sizeof(f->fname), "%s", e->d_name); f->fattrib = e->d_type == DT_DIR ? AM_DIR : 0; return FR_OK; }
FRESULT fvx_closedir(DIR* d) { if (d->h) closedir((struct __dirstream*) d->h); return FR_OK; }
bool CheckWritePermissions(const char* p) { (void) p; return true; }
bool PathCopy(const char* dst, const char* src, u32* fl) { (void) fl; if (wv(dst)) return false; fvx_rmkpath(dst); char a[1024], cmd[2200]; snprintf(a, sizeof(a), "%s", mp(src)); snprintf(cmd, sizeof(cmd), "cp '%s' '%s'", a, mp(dst)); return system(cmd) == 0; }
static void show(const char* k, const char* fmt, va_list ap) { printf("[%s] ", k); vprintf(fmt, ap); printf("\n"); }
bool ShowPrompt(bool ask, const char* fmt, ...) { va_list ap; va_start(ap, fmt); show(ask ? "ASK" : "MSG", fmt, ap); va_end(ap); return ask ? (strstr(fmt, "diagnostics?") ? DIAG : 1) : true; }
void ShowString(const char* fmt, ...) { (void) fmt; }
bool ShowProgress(u64 c, u64 t, const char* o) { (void) c; (void) t; (void) o; return true; }
u32 ShowSelectPrompt(int n, const char** o, const char* fmt, ...) { (void) n; (void) o; va_list ap; va_start(ap, fmt); show("SELECT", fmt, ap); va_end(ap); return SELECT; }
void sha_quick(void* out, const void* d, u32 n, u32 m) { (void) m; sha256_host(out, d, n); }
void sha_init(u32 m) { (void) m; } void sha_update(const void* d, u32 n) { (void) d; (void) n; } void sha_get(void* o) { (void) o; }
void get_dstime(DsTime* t) { t->bcd_Y = 0x26; t->bcd_M = 0x12; t->bcd_D = 0x14; t->bcd_h = 0x12; t->bcd_m = 0x34; t->bcd_s = 0x56; }
void GetSmdhDescShort(char* d, const Smdh* s) { (void) s; snprintf(d, 0x80, "Host Test Game"); }
u32 LoadSmdhFromGameFile(const char* path, Smdh* smdh) { (void) smdh; return (is_sdrv(path) && !PathExist(path)) ? 1 : 0; }
// like gameutil.c: highest content/*.tmd of the title
u32 GetTitleIdTmdPath(char* out, const u64 tid, bool emu) {
    char dir[160], best[256] = "";
    snprintf(dir, sizeof(dir), "%c:/title/%08lX/%08lX/content", emu ? 'B' : 'A', (unsigned long) (tid >> 32), (unsigned long) (u32) tid);
    DIR d; FILINFO f;
    if (fvx_opendir(&d, dir) != FR_OK) return 1;
    while (fvx_readdir(&d, &f) == FR_OK && f.fname[0]) {
        size_t l = strlen(f.fname);
        if (l > 4 && !strcasecmp(f.fname + l - 4, ".tmd") && strcasecmp(f.fname, best) > 0) snprintf(best, sizeof(best), "%s", f.fname);
    }
    fvx_closedir(&d);
    if (!best[0]) return 1;
    snprintf(out, 128, "%s/%s", dir, best);
    return 0;
}
#include "../../arm9/source/utils/asrecovery.c"
int main(int argc, char** argv) {
    if (argc == 3 && !strcmp(argv[1], "--cand")) { printf("%d\n", AsrIsCandidate(argv[2]) ? 1 : 0); return 0; }
    if (argc < 4) { fprintf(stderr, "usage\n"); return 2; }
    CART = argv[1]; SD = argv[2];
    if (argc > 4) SELECT = atoi(argv[4]);
    if (argc > 5) DIAG = atoi(argv[5]);
    u32 r = AdvancedSaveRecovery(argv[3]);
    printf("RESULT %lu\n", (unsigned long) r);
    return 0;
}
