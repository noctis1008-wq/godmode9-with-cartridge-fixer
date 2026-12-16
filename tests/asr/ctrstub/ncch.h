// host copy of the NCCH header / ExHeader layout (arm9/source/game/ncch.h); DecryptNcch is recorded, data is NoCrypto
#pragma once
#include "common.h"
#define NCCH_MEDIA_UNIT 0x200
#define NCCH_EXTHDR_OFFSET 0x200
typedef struct {
    char name[8];
    u8  reserved0[0x5];
    u8  flag;
    u16 remaster_version;
    u8  sci_data[0x30];
    u8  dependencies[0x180];
    u64 savedata_size;
    u64 jump_id;
    u8  reserved1[0x30];
    u64 aci_title_id;
    u32 aci_core_version;
    u8  aci_data[0x200 - 0xC];
    u8  signature[0x100];
    u8  public_key[0x100];
    u64 aci_limit_title_id;
    u32 aci_limit_core_version;
    u8  aci_limit_data[0x200 - 0xC];
} __attribute__((packed, aligned(16))) NcchExtHeader;
typedef struct {
    u8  signature[0x100];
    u8  magic[0x4];
    u32 size;
    u64 partitionId;
    u16 makercode;
    u16 version;
    u32 hash_seed;
    u64 programId;
    u8  reserved0[0x10];
    u8  hash_logo[0x20];
    char productcode[0x10];
    u8  hash_exthdr[0x20];
    u32 size_exthdr;
    u8  reserved1[0x4];
    u8  flags[0x8];
    u32 offset_plain;
    u32 size_plain;
    u32 offset_logo;
    u32 size_logo;
    u32 offset_exefs;
    u32 size_exefs;
    u32 size_exefs_hash;
    u8  reserved2[0x4];
    u32 offset_romfs;
    u32 size_romfs;
    u32 size_romfs_hash;
    u8  reserved3[0x4];
    u8  hash_exefs[0x20];
    u8  hash_romfs[0x20];
} __attribute__((packed, aligned(16))) NcchHeader;
_Static_assert(sizeof(NcchHeader) == 0x200 && sizeof(NcchExtHeader) == 0x800, "NCCH sizes");
_Static_assert(offsetof(NcchHeader, programId) == 0x118 && offsetof(NcchHeader, offset_exefs) == 0x1A0, "NCCH offsets");
_Static_assert(offsetof(NcchExtHeader, signature) == 0x400, "ExHeader signature");
typedef struct { int dummy; } ExeFsHeader;
u32 HostDecryptNcch(void* data, u32 offset, u32 size, NcchHeader* ncch, ExeFsHeader* exefs);
#define DecryptNcch(data, offset, size, ncch, exefs) HostDecryptNcch(data, offset, size, ncch, exefs)
