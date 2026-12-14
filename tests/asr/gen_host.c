// host test harness for the generic mode of asrcore.c
// usage: gen_host <dec.sav> <tid hex> <outdir> [--force-salvage]
// writes every extracted file below <outdir>/files/ and prints one JSON object per line:
//   {"summary":...} then {"path":..,"dir":..,"verdict":..,"why":..,"size":..,"decl":..,"sha":..,"unv":..,"rng":[[start,len],..]}
#include "asrcore.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
void sha256_host(uint8_t out[32], const void* data, uint32_t len);
void asr_sha256(uint8_t out[32], const void* data, uint32_t len) { sha256_host(out, data, len); }
static void hexs(char* o, const uint8_t* d, uint32_t n) { uint8_t h[32]; sha256_host(h, d, n); for (int i = 0; i < 32; i++) sprintf(o + 2*i, "%02x", h[i]); }
static void mkdirs(char* p) { for (char* c = p + 1; *c; c++) if (*c == '/') { *c = 0; mkdir(p, 0755); *c = '/'; } }
int main(int argc, char** argv) {
    if (argc < 4) { fprintf(stderr, "usage: %s <dec.sav> <tid hex> <outdir> [--force-salvage]\n", argv[0]); return 2; }
    FILE* f = fopen(argv[1], "rb"); if (!f) { perror(argv[1]); return 2; }
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t* img = malloc(n ? n : 1); if (fread(img, 1, n, f) != (size_t) n) return 2; fclose(f);
    uint64_t tid = strtoull(argv[2], NULL, 16);
    int force = (argc > 4 && strcmp(argv[4], "--force-salvage") == 0);
    AsrGenResult* G = malloc(sizeof(AsrGenResult));
    int rc = asr_generic_run(img, (uint32_t) n, tid, force, G, NULL);
    char out[1200];
    snprintf(out, sizeof(out), "%s/report.txt", argv[3]);
    FILE* rf = fopen(out, "wb");
    if (rf) { fputs(G->r.log, rf); if (G->table) fputs(G->table, rf); fclose(rf); }
    printf("{\"summary\":true,\"rc\":%d,\"mode\":\"%s\",\"verdict\":\"%s\",\"anchor\":\"%s\",\"files\":%lu,\"dirs\":%lu,\"full\":%lu,\"prev\":%lu,\"unv\":%lu,\"broken_hdr\":%d,\"n_alt\":%lu,\"alt_anchor\":\"%s\",\"alt_unv\":%lu,\"alt_full\":%lu,\"alt_prev\":%lu,\"error\":\"%s\"}\n",
           rc, G->r.mode == ASR_MODE_NORMAL ? "normal" : "salvage", asr_verdict_str(G->r.verdict), G->anchor,
           (unsigned long) (G->n_files - G->n_dirs), (unsigned long) G->n_dirs, (unsigned long) G->n_full, (unsigned long) G->n_prev,
           (unsigned long) G->n_unv, G->r.disa_header_broken, (unsigned long) G->n_alt, G->alt_anchor, (unsigned long) G->alt_unv, (unsigned long) G->alt_full, (unsigned long) G->alt_prev, G->r.error);
    for (int part = 0; rc == 0 && part < 2; part++) {
        AsrGenFile* fl = part ? G->alt_files : G->files;
        uint8_t* dat = part ? G->alt_data : G->data;
        uint32_t n = part ? G->n_alt : G->n_files;
        for (uint32_t i = 0; i < n; i++) {
            AsrGenFile* e = &fl[i];
            char sh[65] = "";
            if (!e->is_dir) {
                hexs(sh, e->size ? dat + e->off : (const uint8_t*) "", e->size);
                if (e->why != ASR_WHY_CHAIN) {
                    snprintf(out, sizeof(out), "%s/%s/%s", argv[3], part ? "files_prev" : "files", e->path);
                    char tmp[1200]; snprintf(tmp, sizeof(tmp), "%s", out); mkdirs(tmp);
                    FILE* wf = fopen(out, "wb"); if (wf) { if (e->size) fwrite(dat + e->off, 1, e->size, wf); fclose(wf); }
                }
            }
            printf("{\"alt\":%d,\"cmp\":%d,\"path\":\"%s\",\"dir\":%d,\"verdict\":%d,\"why\":%d,\"size\":%lu,\"decl\":%lu,\"sha\":\"%s\",\"unv\":%lu,\"rng\":[",
                   part, e->cmp, e->path, e->is_dir, e->verdict, e->why, (unsigned long) e->size, (unsigned long) e->decl_size, sh, (unsigned long) e->unv_bytes);
            for (int k = 0; k < e->n_rng; k++) printf("%s[%lu,%lu]", k ? "," : "", (unsigned long) e->rng[k][0], (unsigned long) e->rng[k][1]);
            printf("]}\n");
        }
    }
    asr_generic_free(G); free(G); free(img);
    return 0;
}
