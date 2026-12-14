// Advanced Save Recovery (ASR) core
// Platform-independent C port of the verified Python tool (oras_gm9_save_tool.py):
//   decrypted cart save image (DISA) -> DIFI/IVFC/DPFS -> SAVE FS -> "main"
//   for Pokemon X / Y / Omega Ruby / Alpha Sapphire, with an automatic salvage mode.
// No GodMode9 dependencies here; the platform provides asr_sha256().
// License: GPLv2 (same as GodMode9).
#pragma once

#include <stdint.h>
#include <stddef.h>

#define ASR_TID_X   0x0004000000055D00ULL
#define ASR_TID_Y   0x0004000000055E00ULL
#define ASR_TID_OR  0x000400000011C400ULL
#define ASR_TID_AS  0x000400000011C500ULL
#define ASR_TID_SUN  0x0004000000164800ULL
#define ASR_TID_MOON 0x0004000000175E00ULL
#define ASR_TID_US   0x00040000001B5000ULL
#define ASR_TID_UM   0x00040000001B5100ULL

typedef enum {
    ASR_MODE_NORMAL  = 0, // normal extraction, everything verified
    ASR_MODE_SALVAGE = 1, // salvage (repair) mode, entered automatically
} AsrMode;

typedef enum {
    ASR_V_FULL       = 0, // fully verified (IVFC hashes + all game block CRC16)
    ASR_V_PARTIAL    = 1, // all CRC16 OK, but some parts could not be verified by IVFC
    ASR_V_BADBLOCKS  = 2, // some game blocks have bad CRC16 (unrecoverable blocks)
    ASR_V_FAILED     = 3, // nothing could be extracted
} AsrVerdict;

typedef struct {
    AsrMode mode;
    AsrVerdict verdict;
    const char* game_name;
    uint32_t expected_main_size;
    uint8_t* main;        // malloc'd, caller frees via asr_result_free
    uint32_t main_size;
    uint8_t* prev;        // salvage only: previous save state, if different from main
    uint32_t prev_size;
    char best_tag[48];
    int used_previous_state; // salvage picked the previous save state (latest was inconsistent)
    int disa_header_broken;
    int layout_fallback;     // DISA header looked valid but was unusable -> default layout used (C-port extension)
    uint32_t crc_blocks, crc_bad, crc_fixed, unverified_blocks;
    char normal_fail[128];   // why normal mode was not fully verified
    char reason[256];
    char error[160];
    char log[16384];          // ASCII report text
} AsrResult;

typedef void (*AsrProgressFn)(const char* msg);

// platform hook (GM9: hardware SHA engine, host: software)
void asr_sha256(uint8_t out[32], const void* data, uint32_t len);

const char* asr_game_name(uint64_t tid);        // NULL if unsupported
uint32_t asr_main_size_for(uint64_t tid);       // 0 if unsupported
// force_salvage: 1 = skip normal mode (used by the host test harness)
int asr_run(const uint8_t* img, uint32_t img_size, uint64_t tid, int force_salvage,
            AsrResult* r, AsrProgressFn progress);
void asr_result_free(AsrResult* r);
const char* asr_verdict_str(AsrVerdict v);

// SPI flash (CARD1) wear leveling, V1 (128/512 KiB) and V2 (1 MiB): resolve block map + journal and
// produce the plain ENCRYPTED logical image (same as the Python tool's parse_wear_leveling + physical
// reordering; decryption is separate). raw_size must be a multiple of 0x1000 and >= 0x3000.
// out must hold raw_size - 0x2000 bytes. Returns 0 on success, <0 on error.
// info (optional, 6 u32): version, header_offset, journal_applied, flushcount, common_min_remap, unused_logical_sectors
int asr_spi_unmap(const uint8_t* raw, uint32_t raw_size, uint8_t* out, uint32_t* out_size, uint32_t info[6]);
// 1 if the raw image looks like an SPI wear-leveling image (valid block map CRC in header 0 or 0x1000)
int asr_spi_detect(const uint8_t* raw, uint32_t raw_size);

// Append structural diagnostics (headers, sizes, hash/CRC results, file list; no key material or save contents) to r->log
void asr_diagnose(const uint8_t* img, uint32_t img_size, uint64_t tid, AsrResult* r);
