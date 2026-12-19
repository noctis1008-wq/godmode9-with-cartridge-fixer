// Minimal host stand-ins for the GodMode9 APIs used by utils/asrecovery.c (test only, no GM9 code).
// "C:/" maps to $ASR_CART, "0:/" to $ASR_SD. See glue_host.c.
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64; typedef unsigned int UINT;
#define VERSION "host-test"
#define OUTPUT_PATH "0:/gm9/out"
#define PRINTF_ARGS(n)
#define DRV_CART 1
#define DRV_FAT (1UL<<1)
#define DRV_ALIAS (1UL<<2)
#define DRV_SYSNAND (1UL<<3)
#define DRV_EMUNAND (1UL<<4)
typedef int FRESULT;
#define FR_OK 0
#define FR_DENIED 7
#define AM_DIR 0x10
#define SHA256_MODE 1
#define SMDH_SIZE_DESC_SHORT 0x80
typedef struct { int dummy; } Smdh;
typedef struct { void* h; } GM9DIR;
#define DIR GM9DIR
typedef struct { char fname[256]; unsigned fattrib; } FILINFO;
typedef struct { u8 bcd_Y, bcd_M, bcd_D, bcd_h, bcd_m, bcd_s; } DsTime;
static inline u64 getle64(const u8* p) { u64 v = 0; for (int i = 7; i >= 0; i--) v = (v << 8) | p[i]; return v; }
u32 DriveType(const char* path);
bool PathExist(const char* path);
size_t FileGetSize(const char* path);
size_t FileGetData(const char* path, void* data, size_t size, size_t off);
bool FileSetData(const char* path, const void* data, size_t size, size_t off, bool create);
FRESULT fvx_qread(const char* path, void* buf, size_t ofs, UINT btr, UINT* br);
FRESULT fvx_rmkdir(const char* path);
FRESULT fvx_rmkpath(const char* path);
FRESULT fvx_opendir(DIR* d, const char* path);
FRESULT fvx_readdir(DIR* d, FILINFO* f);
FRESULT fvx_closedir(DIR* d);
bool CheckWritePermissions(const char* path);
bool PathCopy(const char* destdir, const char* src, u32* flags);
bool PathMoveCopy(const char* dst, const char* src, u32* flags, bool move);
bool ShowPrompt(bool ask, const char* fmt, ...);
void ShowString(const char* fmt, ...);
bool ShowProgress(u64 cur, u64 total, const char* op);
u32 ShowSelectPrompt(int n, const char** opts, const char* fmt, ...);
void sha_quick(void* out, const void* data, u32 len, u32 mode);
void sha_init(u32 mode); void sha_update(const void* d, u32 n); void sha_get(void* out);
void get_dstime(DsTime* t);
void GetSmdhDescShort(char* desc, const Smdh* s);
