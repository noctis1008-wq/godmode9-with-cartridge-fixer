// asr7 unit tests (synthetic data only): GodMode9 cart dump names, double-read compare and the no-.dec.sav diagnosis text.
//   usage: asr7_host      prints one line per failed check and a summary; exit 1 on failure
#include "asrcore.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
void sha256_host(uint8_t out[32], const void* data, uint32_t len);
void asr_sha256(uint8_t out[32], const void* data, uint32_t len) { sha256_host(out, data, len); }

static int npass = 0, nfail = 0;
static void check(const char* name, int cond, const char* info) {
    if (cond) npass++;
    else { nfail++; printf("[FAIL] %s %s\n", name, info ? info : ""); }
}

static uint32_t rs = 12345;
static uint8_t rnd(void) { rs = rs * 1103515245u + 12345u; return (uint8_t) (rs >> 16); }

// 1 MiB raw read: ciphertext-like pages in the given 128 KiB regions, the "00 11 00 11, then zeros" page elsewhere
static void make_raw(uint8_t* raw, uint32_t size, uint32_t regmask) {
    for (uint32_t r = 0; r < size / 0x20000; r++)
        for (uint32_t o = r * 0x20000; o < (r + 1) * 0x20000; o += 0x800) {
            if (regmask & (1u << r)) for (uint32_t k = 0; k < 0x800; k++) raw[o + k] = rnd();
            else { memset(raw + o, 0, 0x800); raw[o + 1] = 0x11; raw[o + 3] = 0x11; }
        }
}

static void nodec(const uint8_t* raw, uint32_t size, int reads, uint32_t ndiff, uint32_t first, char* rep, char* brief) {
    AsrRawSurvey sv;
    if (asr_raw_survey(raw, size, &sv) != 0) { check("survey", 0, "failed"); rep[0] = brief[0] = 0; return; }
    asr_nodec_text(&sv, reads, ndiff, first, rep, 4096, brief, 200, 0);
    asr_raw_free(&sv);
}

int main(void) {
    // --- dump names ---
    uint64_t tid = 0; char base[64];
    check("dec name", asr_dump_name("000400000011C500_v02.dec.sav", &tid, base, sizeof(base)) == ASR_DN_DEC && tid == 0x000400000011C500ULL && !strcmp(base, "000400000011C500_v02"), base);
    check("sav name", asr_dump_name("000400000011c500_V00.SAV", &tid, base, sizeof(base)) == ASR_DN_SAV && tid == 0x000400000011C500ULL && !strcmp(base, "000400000011c500_V00"), base);
    check("long version", asr_dump_name("0004000000055D00_v1024.dec.sav", &tid, base, sizeof(base)) == ASR_DN_DEC && tid == 0x0004000000055D00ULL, base);
    static const char* bad[] = { "000400000011C500_v02-priv.bin", "000400000011C500_v02.3ds", "000400000011C500_v02.trim.3ds", "000400000011C500_v02.txt",
        "000400000011C500.sav", "000400000011C500_v.sav", "000400000011C50_v02.sav", "000400000011C5000_v02.sav", "000400000011C50G_v02.sav",
        "000400000011C500_x02.sav", "000400000011C500-v02.sav", "000400000011C500_v02.sav.bak", "000400000011C500_v02.dec.sav.txt",
        "000400000011C500_v02_read2.sav", "read2_000400000011C500_v02.sav", "000400000011C500_v123456.sav", "ASR_000400000011C500_20261216_120000.dec.sav",
        "00000001.sav", "main", "", ".sav", "000400000011C500_v02", NULL };
    for (int i = 0; bad[i]; i++) {
        char info[96]; snprintf(info, sizeof(info), "'%s'", bad[i]);
        check("other names are not dumps", asr_dump_name(bad[i], NULL, NULL, 64) == 0, info);
    }
    check("base buffer too small", asr_dump_name("000400000011C500_v02.sav", NULL, base, 8) == 0, NULL);

    // --- double read compare ---
    uint32_t size = 0x100000, first = 7;
    uint8_t* a = malloc(size); uint8_t* b = malloc(size);
    for (uint32_t i = 0; i < size; i++) a[i] = rnd();
    memcpy(b, a, size);
    check("identical reads", asr_raw_compare(a, b, size, &first) == 0 && first == 0, NULL);
    b[3 * 0x800 + 5] ^= 1; b[7 * 0x800] ^= 0x80; b[7 * 0x800 + 0x7FF] ^= 2; b[size - 1] ^= 4;
    check("differing pages counted once each", asr_raw_compare(a, b, size, &first) == 3 && first == 3 * 0x800, NULL);
    check("partial last page", asr_raw_compare(a, b, 0x1801, &first) == 0 && asr_raw_compare(a, b, 0x1806, &first) == 1 && first == 0x1800, NULL);

    // --- no-.dec.sav diagnosis text ---
    char rep[4096], brief[200];
    make_raw(a, size, (1u << 0) | (1u << 3) | (1u << 7));
    nodec(a, size, 2, 0, 0, rep, brief);
    check("regions listed", strstr(rep, "128 KiB regions with ciphertext (of 8): 0 3 7\n") != NULL, rep);
    check("ratios", strstr(rep, "ciphertext 37%, fixed pattern 62%, all 0x00 0%, all 0xFF 0%") != NULL, rep);
    check("identical bad reads -> chip damage", strstr(rep, "IDENTICAL (0 of 512 pages differ") && strstr(rep, "chip damage") && strstr(brief, "chip damage?"), rep);
    check("brief", strstr(brief, "Ciphertext 37%, pattern 62%") && strstr(brief, "128K regions with data: 0 3 7"), brief);
    nodec(a, size, 2, 4, 0x1800, rep, brief);
    check("different reads -> contact problem", strstr(rep, "DIFFERENT (4 of 512 pages differ, first at 0x1800)") && strstr(rep, "CONTACT / COMMUNICATION") && strstr(brief, "contact problem?"), rep);
    nodec(a, size, 1, 0, 0, rep, brief);
    check("file copy: one read", strstr(rep, "not done (file copy)") && strstr(rep, "Only one read") && !strstr(brief, "2 reads"), rep);
    make_raw(a, size, 0xFF);
    nodec(a, size, 2, 0, 0, rep, brief);
    check("all ciphertext, identical -> header-only failure", strstr(rep, "(of 8): 0 1 2 3 4 5 6 7\n") && strstr(rep, "HEADER-ONLY") && strstr(brief, "header problem?"), rep);
    memset(a, 0xFF, size);
    nodec(a, size, 2, 0, 0, rep, brief);
    check("blank", strstr(rep, "BLANK") && strstr(rep, "(of 8): none") && strstr(rep, "all 0xFF 100%"), rep);
    make_raw(a, 0x20000 * 3, 0x2);
    nodec(a, 0x20000 * 3, 2, 0, 0, rep, brief);
    check("smaller save: 3 regions", strstr(rep, "(of 3): 1\n") != NULL, rep);
    char small[64], sb[16];
    AsrRawSurvey sv; make_raw(a, size, 0x81); asr_raw_survey(a, size, &sv);
    asr_nodec_text(&sv, 2, 1, 0x800, small, sizeof(small), sb, sizeof(sb), 0);
    check("tiny buffers stay terminated", strlen(small) < sizeof(small) && strlen(sb) < sizeof(sb), NULL);
    asr_raw_free(&sv);
    free(a); free(b);
    printf("asr7 unit tests: %d checks passed, %d failed\n", npass, nfail);
    return nfail ? 1 : 0;
}
