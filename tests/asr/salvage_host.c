// Host harness for the asr6 raw survey + salvage (asrcore.c):
//   salvage_host <dec image> <tid hex> <out main> [raw .sav]
// prints the report text; with a raw .sav the survey's non-ciphertext pages are treated as unreadable (CARD2: 1:1 offsets).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "asrcore.h"
void sha256_host(uint8_t out[32], const void* data, uint32_t len);
void asr_sha256(uint8_t out[32], const void* data, uint32_t len) { sha256_host(out, data, len); }
static uint8_t* rd(const char* p, uint32_t* n) {
    FILE* f = fopen(p, "rb"); if (!f) return NULL;
    fseek(f, 0, SEEK_END); long l = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t* b = malloc(l ? l : 1); if (fread(b, 1, l, f) != (size_t) l) { fclose(f); free(b); return NULL; }
    fclose(f); *n = (uint32_t) l; return b;
}
int main(int argc, char** argv) {
    if (argc < 4) { fprintf(stderr, "usage: salvage_host <dec> <tid> <out main> [raw]\n"); return 2; }
    uint32_t n = 0, rn = 0;
    uint8_t* img = rd(argv[1], &n);
    if (!img) return 2;
    uint64_t tid = strtoull(argv[2], NULL, 16);
    AsrRawSurvey sv; uint8_t* bad = NULL;
    if (argc > 4) {
        uint8_t* raw = rd(argv[4], &rn);
        if (!raw || asr_raw_survey(raw, rn, &sv) != 0) return 2;
        fputs(sv.text, stdout);
        printf("SURVEY pages=%u cipher=%u pattern=%u ff=%u allzero=%u low=%u pattern_pages=%u\n", sv.pages, sv.n[0], sv.n[1], sv.n[2], sv.n[3], sv.n[4], sv.pattern_pages);
        bad = malloc(sv.pages);
        for (uint32_t i = 0; i < sv.pages; i++) bad[i] = sv.cls[i] != ASR_PG_CIPHER;
        asr_raw_free(&sv); free(raw);
    }
    AsrSalvage s;
    int r = asr_salvage(img, n, tid, bad, &s);
    fputs(s.text, stdout);
    printf("SALVAGE r=%d copies=%u blocks=%u ok=%u other=%u zero=%u pkm_main=%u pkm_image=%u", r, s.copies, s.blocks, s.blocks_ok, s.blocks_other_copy, s.zero_bytes, s.pkm_main, s.pkm_image);
    for (uint32_t k = 0; k < s.copies; k++) printf(" copy%u=0x%X", k, s.copy_off[k]);
    printf("\n");
    if (s.main) { FILE* f = fopen(argv[3], "wb"); fwrite(s.main, 1, s.main_size, f); fclose(f); }
    asr_salvage_free(&s); free(bad); free(img);
    return 0;
}
