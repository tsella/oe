// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#pragma once
// Host stub for ESP-IDF heap_caps_* (Code Review P3-2 host render tests)
#include <stdlib.h>
#define MALLOC_CAP_SPIRAM   (1u << 10)
#define MALLOC_CAP_INTERNAL (1u << 11)
#define MALLOC_CAP_DMA      (1u << 3)
static inline void *heap_caps_calloc(size_t n, size_t sz, unsigned caps) { (void)caps; return calloc(n, sz); }
static inline void *heap_caps_malloc(size_t sz, unsigned caps) { (void)caps; return malloc(sz); }
static inline void heap_caps_free(void *p) { free(p); }
