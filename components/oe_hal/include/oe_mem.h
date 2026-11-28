// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// PSRAM-optional memory placement and allocation helpers.
// Keeps 0 B internal DRAM overhead on PSRAM boards while falling back cleanly on non-PSRAM targets
// and host builds.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#endif

#if defined(ESP_PLATFORM) && defined(CONFIG_SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY)
#define OE_EXT_BSS EXT_RAM_BSS_ATTR
#else
#define OE_EXT_BSS
#endif

#ifdef __cplusplus
extern "C" {
#endif

static inline void *oe_alloc_ext(size_t bytes) {
#if defined(ESP_PLATFORM) && defined(CONFIG_SPIRAM)
    void *p = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (p) return p;
    return heap_caps_malloc(bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
#elif defined(ESP_PLATFORM)
    return heap_caps_malloc(bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
#else
    return malloc(bytes);
#endif
}

static inline void *oe_calloc_ext(size_t count, size_t size) {
#if defined(ESP_PLATFORM) && defined(CONFIG_SPIRAM)
    void *p = heap_caps_calloc(count, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (p) return p;
    return heap_caps_calloc(count, size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
#elif defined(ESP_PLATFORM)
    return heap_caps_calloc(count, size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
#else
    return calloc(count, size);
#endif
}

static inline void *oe_alloc_dma(size_t bytes) {
#ifdef ESP_PLATFORM
    return heap_caps_malloc(bytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
#else
    return malloc(bytes);
#endif
}

static inline void oe_free_ext(void *ptr) {
    if (!ptr) return;
#ifdef ESP_PLATFORM
    heap_caps_free(ptr);
#else
    free(ptr);
#endif
}

#ifdef __cplusplus
}
#endif
