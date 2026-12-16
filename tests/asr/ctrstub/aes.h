// host stand-in for the 3DS AES engine: keyslots hold a key Y; the normal key of a slot is a synthetic function of it
#pragma once
#include <stdint.h>
#include <stddef.h>
#define AES_CNT_CART_SAVE_MODE 0
void setup_aeskeyY(uint8_t keyslot, const void* keyy);
void use_aeskey(uint32_t keyno);
void aes_cmac(void* inbuf, void* outbuf, size_t size);
void ctr_decrypt_byte(void *inbuf, void *outbuf, size_t size, size_t off, uint32_t mode, uint8_t *ctr);
