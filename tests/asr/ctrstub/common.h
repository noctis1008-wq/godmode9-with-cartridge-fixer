// host stand-in for GodMode9 common.h (save_ctr host test only)
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;
typedef int8_t s8; typedef int16_t s16; typedef int32_t s32; typedef int64_t s64;
typedef volatile uint16_t vu16;
#define PACKED_STRUCT __attribute__((packed))
#define PACKED_ALIGN(n) __attribute__((packed, aligned(n)))
#ifndef min
#define min(a,b) (((a) < (b)) ? (a) : (b))
#endif
