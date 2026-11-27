// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef ESP_PLATFORM
#include "esp_attr.h"
#include "sdkconfig.h"
#else
#ifndef IRAM_ATTR
#define IRAM_ATTR
#endif
#endif

#ifdef __cplusplus
extern "C" {
#endif

// ============================================================================
// ESP32-S3 Xtensa LX7 PIE 128-bit SIMD Pixel Kernels (Roadmap 1.2 + 1.5)
// Register note: these kernels overwrite PIE vector register q0 without saving it (GCC cannot
// express a q-register clobber). Cross-task safety relies on the ESP-IDF FreeRTOS port's PIE
// coprocessor context switching. Never call them in the middle of your own asm/intrinsic
// sequence (e.g. an esp-dsp kernel) that keeps a live value in q0. The "memory" clobber orders
// them against surrounding loads/stores.
// Writes 8 RGB565 pixels (16 bytes) per ee.vst.128.ip instruction on ESP32-S3;
// falls back cleanly to 32-bit paired writes on host / non-S3 targets.
// ============================================================================

static inline void oe_simd_fill_u16(uint16_t *dst, uint16_t val_be, size_t count) {
    if (!dst || count == 0) return;

#if defined(ESP_PLATFORM) && defined(CONFIG_IDF_TARGET_ESP32S3)
    // Scalar head until 16-byte aligned
    while (count > 0 && (((uintptr_t)dst) & 15u) != 0u) {
        *dst++ = val_be;
        count--;
    }

    size_t blocks = count >> 3; // 8 uint16_t = 16 bytes per PIE 128-bit store
    if (blocks > 0) {
        uint32_t pair = ((uint32_t)val_be << 16) | (uint32_t)val_be;
        uint32_t __attribute__((aligned(16))) vec[4] = { pair, pair, pair, pair };
        uint16_t *p = dst;
        asm volatile(
            "ee.vld.128.ip q0, %1, 0\n"
            "loopnez %2, 1f\n"
            "  ee.vst.128.ip q0, %0, 16\n"
            "1:\n"
            : "+r"(p)
            : "r"(vec), "r"(blocks)
            : "memory"
        );
        dst = p;
        count &= 7u;
    }
    while (count-- > 0) {
        *dst++ = val_be;
    }
#else
    for (size_t i = 0; i < count; i++) {
        dst[i] = val_be;
    }
#endif
}

static inline void oe_simd_zero_bytes(void *dst, size_t bytes) {
    if (!dst || bytes == 0) return;
#if defined(ESP_PLATFORM) && defined(CONFIG_IDF_TARGET_ESP32S3)
    uint8_t *p = (uint8_t *)dst;
    while (bytes > 0 && (((uintptr_t)p) & 15u) != 0u) {
        *p++ = 0;
        bytes--;
    }
    size_t blocks = bytes >> 4;
    if (blocks > 0) {
        asm volatile(
            "ee.zero.q q0\n"
            "loopnez %1, 1f\n"
            "  ee.vst.128.ip q0, %0, 16\n"
            "1:\n"
            : "+r"(p)
            : "r"(blocks)
            : "memory"
        );
        bytes &= 15u;
    }
    while (bytes-- > 0) *p++ = 0;
#else
    memset(dst, 0, bytes);
#endif
}

static inline void oe_simd_memcpy_aligned(void *dst, const void *src, size_t bytes) {
    if (!dst || !src || bytes == 0) return;
#if defined(ESP_PLATFORM) && defined(CONFIG_IDF_TARGET_ESP32S3)
    if (((((uintptr_t)dst) | ((uintptr_t)src)) & 15u) == 0u && bytes >= 32u) {
        uint8_t *d = (uint8_t *)dst;
        const uint8_t *s = (const uint8_t *)src;
        size_t blocks = bytes >> 4;
        asm volatile(
            "loopnez %2, 1f\n"
            "  ee.vld.128.ip q0, %1, 16\n"
            "  ee.vst.128.ip q0, %0, 16\n"
            "1:\n"
            : "+r"(d), "+r"(s)
            : "r"(blocks)
            : "memory"
        );
        size_t rem = bytes & 15u;
        while (rem-- > 0) *d++ = *s++;
        return;
    }
#endif
    memcpy(dst, src, bytes);
}

#ifdef __cplusplus
}
#endif
