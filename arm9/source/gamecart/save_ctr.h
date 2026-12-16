#pragma once

#include "gamecart.h"

u32 InitCtrCardSave(CartData *);
u32 ReadDecryptedCtrCardSave(u8* buffer, u64 offset, u64 count, CartData* cdata);

// Advanced save recovery: CARD2 save keys from a cart dump on the SD card (.3ds header + -priv.bin), then decrypt a .sav
typedef u32 (*CtrSaveRomRead)(void* buffer, u64 offset, u32 count, void* ctx);
u32 SetupCtrCard2SaveKeyFromDump(const u8* ncsd_hdr, const u8* priv_hdr, CtrSaveRomRead rom_read, void* ctx, u32* crypto);
void DecryptCtrCard2SaveBuffer(u8* buffer, u32 size);
