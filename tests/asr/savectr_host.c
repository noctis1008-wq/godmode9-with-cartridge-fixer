// Host test of the REAL gamecart/save_ctr.c save key setup + CARD2 decryption (synthetic data and keys only).
// The 3DS AES engine is replaced by a synthetic model (normal key = key Y XOR a fixed per-slot key X, AES-128 from OpenSSL),
// the same model test_savectr.py uses to build the encrypted image; the cart is replaced by files.
//   savectr_host dump <rom.3ds> <priv.bin> <enc.sav> <out.dec>   SD path: SetupCtrCard2SaveKeyFromDump + DecryptCtrCard2SaveBuffer
//   savectr_host cart <rom.3ds> <priv.bin> <enc.sav> <out.dec>   live-cart path: InitCtrCardSave + ReadDecryptedCtrCardSave (odd chunks)
// prints "rc <n> crypto <type> keyY <hex of the key Y set for slot 0x37>" (synthetic test keys only)
#include <stdio.h>
#include <stdlib.h>
#include <openssl/evp.h>
#include <openssl/cmac.h>
#include "gamecart.h"
#include "save_ctr.h"
#include "ncch.h"
#include "aes.h"

int host_is_o3ds = 1;
void sha256_host(uint8_t out[32], const void* data, uint32_t len);
void sha_quick(void* res, const void* src, u32 size, u32 mode) { (void) mode; sha256_host(res, src, size); }
u16 crc16_quick(const void* src, u32 len) { (void) src; (void) len; return 0; }

static u8 keyy[0x40][16]; static int keyy_set[0x40]; static u32 cur_slot = 0;
static int ndecrypt_ncch = 0;
u32 HostDecryptNcch(void* data, u32 offset, u32 size, NcchHeader* ncch, ExeFsHeader* exefs) { (void) data; (void) offset; (void) size; (void) ncch; (void) exefs; ndecrypt_ncch++; return 0; }
void setup_aeskeyY(uint8_t slot, const void* y) { memcpy(keyy[slot & 0x3F], y, 16); keyy_set[slot & 0x3F] = 1; }
void use_aeskey(uint32_t slot) { cur_slot = slot & 0x3F; }
static void normal_key(u8 k[16]) { for (int i = 0; i < 16; i++) k[i] = keyy[cur_slot][i] ^ (u8) (cur_slot * 7 + i); }
static void aes_ecb(const u8 key[16], const u8 in[16], u8 out[16]) {
    EVP_CIPHER_CTX* c = EVP_CIPHER_CTX_new(); int l = 0;
    EVP_EncryptInit_ex(c, EVP_aes_128_ecb(), NULL, key, NULL); EVP_CIPHER_CTX_set_padding(c, 0);
    EVP_EncryptUpdate(c, out, &l, in, 16); EVP_CIPHER_CTX_free(c);
}
void aes_cmac(void* in, void* out, size_t blocks) {
    u8 k[16]; size_t ol = 0; normal_key(k);
    CMAC_CTX* c = CMAC_CTX_new(); CMAC_Init(c, k, 16, EVP_aes_128_cbc(), NULL);
    CMAC_Update(c, in, blocks * 16); CMAC_Final(c, out, &ol); CMAC_CTX_free(c);
}
// AES-CTR, 128-bit big-endian counter = ctr + byte offset / 16 (as GodMode9's ctr_decrypt_byte)
void ctr_decrypt_byte(void* inbuf, void* outbuf, size_t size, size_t off, uint32_t mode, uint8_t* ctr) {
    (void) mode; u8 k[16], blk[16], ks[16]; normal_key(k);
    u8* in = inbuf; u8* out = outbuf;
    for (size_t i = 0; i < size; ) {
        size_t abs = off + i, bi = abs / 16, bo = abs % 16;
        memcpy(blk, ctr, 16);
        unsigned carry = 0; size_t add = bi;
        for (int j = 15; j >= 0; j--) { unsigned v = blk[j] + (unsigned) (add & 0xFF) + carry; blk[j] = (u8) v; carry = v >> 8; add >>= 8; }
        aes_ecb(k, blk, ks);
        for (; bo < 16 && i < size; bo++, i++) out[i] = in[i] ^ ks[bo];
    }
}

static u8* rom; static size_t rom_size; static u8* sav; static size_t sav_size;
u32 ReadCartBytes(void* buffer, u64 offset, u64 count, CartData* cdata, bool blank) {
    (void) cdata; (void) blank;
    memset(buffer, 0xFF, count);
    if (offset < rom_size) memcpy(buffer, rom + offset, (offset + count > rom_size) ? rom_size - offset : count);
    return 0;
}
u32 ReadCartSave(u8* buffer, u64 offset, u64 count, CartData* cdata) {
    (void) cdata;
    if (offset + count > sav_size) return 1;
    memcpy(buffer, sav + offset, count);
    return 0;
}
static u32 FileRomRead(void* buffer, u64 offset, u32 count, void* ctx) { return ReadCartBytes(buffer, offset, count, (CartData*) ctx, false); }

static u8* load(const char* p, size_t* n) {
    FILE* f = fopen(p, "rb"); if (!f) { perror(p); exit(2); }
    fseek(f, 0, SEEK_END); *n = ftell(f); fseek(f, 0, SEEK_SET);
    u8* b = malloc(*n ? *n : 1); if (fread(b, 1, *n, f) != *n) exit(2); fclose(f); return b;
}

int main(int argc, char** argv) {
    if (argc != 6) { fprintf(stderr, "usage\n"); return 2; }
    if (getenv("HOST_N3DS")) host_is_o3ds = 0;
    size_t pn; u8* priv = load(argv[3], &pn);
    rom = load(argv[2], &rom_size); sav = load(argv[4], &sav_size);
    u8* out = malloc(sav_size);
    u32 rc, crypto = 0xFFFFFFFF;
    if (!strcmp(argv[1], "dump")) {
        memcpy(out, sav, sav_size);
        rc = SetupCtrCard2SaveKeyFromDump(rom, priv, FileRomRead, NULL, &crypto);
        if (!rc) DecryptCtrCard2SaveBuffer(out, sav_size);
    } else {
        CartData* cd = calloc(1, sizeof(CartData));
        memset(cd->header, 0xFF, 0x4000 + PRIV_HDR_SIZE);
        memcpy(cd->header, rom, 0x200);
        memcpy(cd->header + 0x4000, priv, 0x50);
        memcpy(&cd->cart_id, priv + 0x40, 4); memcpy(&cd->cart_id2, priv + 0x44, 4);
        cd->cart_type = CART_CTR; cd->save_type = (cd->cart_id & 0x8000000) ? CARD_SAVE_CARD2 : CARD_SAVE_NONE; cd->save_size = sav_size;
        rc = InitCtrCardSave(cd);
        // read like a file copy of C:/<name>.dec.sav would, in odd-sized chunks (start/end misalignment paths)
        for (u32 o = 0; !rc && o < sav_size; ) {
            u32 n = (o % 3 == 0) ? 0x1234 : 0x3001;
            if (o + n > sav_size) n = sav_size - o;
            if (ReadDecryptedCtrCardSave(out + o, o, n, cd)) { rc = 9; break; }
            o += n;
        }
        free(cd);
    }
    printf("rc %u crypto %d keyY ", rc, (int) crypto);
    for (int i = 0; i < 16; i++) printf("%02x", keyy_set[0x37] ? keyy[0x37][i] : 0);
    printf(" ncchdec %d\n", ndecrypt_ncch);
    FILE* f = fopen(argv[5], "wb"); fwrite(out, 1, rc ? 0 : sav_size, f); fclose(f);
    return 0;
}
