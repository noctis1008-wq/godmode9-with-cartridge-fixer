// host test harness for asrcore.c
#include "asrcore.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
void sha256_host(uint8_t out[32], const void* data, uint32_t len);
void asr_sha256(uint8_t out[32], const void* data, uint32_t len) { sha256_host(out, data, len); }
static void hexs(char* o, const uint8_t* d, uint32_t n) { uint8_t h[32]; sha256_host(h, d, n); for (int i = 0; i < 32; i++) sprintf(o + 2*i, "%02x", h[i]); }
static void wr(const char* dir, const char* name, const uint8_t* d, uint32_t n) {
    char p[1024]; snprintf(p, sizeof(p), "%s/%s", dir, name);
    FILE* f = fopen(p, "wb"); if (!f) { perror(p); exit(3); } fwrite(d, 1, n, f); fclose(f);
}
int main(int argc, char** argv) {
    if (argc < 4) { fprintf(stderr, "usage: %s <dec.sav> <tid hex> <outdir> [--force-salvage]\n", argv[0]); return 2; }
    FILE* f = fopen(argv[1], "rb"); if (!f) { perror(argv[1]); return 2; }
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t* img = malloc(n); if (fread(img, 1, n, f) != (size_t) n) return 2; fclose(f);
    uint64_t tid = strtoull(argv[2], NULL, 16);
    int force = (argc > 4 && strcmp(argv[4], "--force-salvage") == 0);
    AsrResult* r = malloc(sizeof(AsrResult));
    int rc = asr_run(img, (uint32_t) n, tid, force, r, NULL);
    char ms[65] = "", ps[65] = "";
    if (r->main) { hexs(ms, r->main, r->main_size); wr(argv[3], "main", r->main, r->main_size); }
    if (r->prev) { hexs(ps, r->prev, r->prev_size); wr(argv[3], "main_prev_state", r->prev, r->prev_size); }
    wr(argv[3], "report.txt", (const uint8_t*) r->log, strlen(r->log));
    printf("{\"rc\":%d,\"mode\":\"%s\",\"verdict\":\"%s\",\"best\":\"%s\",\"main_sha256\":\"%s\",\"prev_sha256\":\"%s\",\"used_prev\":%d,\"layout_fallback\":%d,\"crc_bad\":%u,\"normal_fail\":\"%s\",\"error\":\"%s\"}\n",
           rc, r->mode == ASR_MODE_NORMAL ? "normal" : "salvage", asr_verdict_str(r->verdict), r->best_tag, ms, ps,
           r->used_previous_state, r->layout_fallback, r->crc_bad, r->normal_fail, r->error);
    asr_result_free(r); free(r); free(img);
    return 0;
}
