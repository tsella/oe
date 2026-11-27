// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#pragma once
// Frame timing for the real-LVGL builds: wrap the display refresh timer so each refresh that
// flushed pixels is timed from its start until the last flush has completed.
#include "bench.h"
#include "lvgl.h"
#include "esp_timer.h"

static uint32_t s_flush_calls, s_flush_px;
static void (*s_orig_refr)(lv_timer_t *);

static inline void bench_count_flush(const lv_area_t *a) {
    s_flush_calls++;
    s_flush_px += (uint32_t)((a->x2 - a->x1 + 1) * (a->y2 - a->y1 + 1));
}

static void bench_refr_wrap(lv_timer_t *t) {
    uint32_t c0 = s_flush_calls;
    s_flush_px  = 0;
    int64_t t0 = esp_timer_get_time();
    s_orig_refr(t);
    lv_disp_t *d = lv_disp_get_default();
    while (d && d->driver->draw_buf->flushing) { } // Async flush: wait for the last DMA
    uint32_t us = (uint32_t)(esp_timer_get_time() - t0);
    if (s_flush_calls != c0) bench_frame(us, s_flush_px);
}

static inline void bench_hook_refr(lv_disp_t *d) {
    s_orig_refr = d->refr_timer->timer_cb;
    d->refr_timer->timer_cb = bench_refr_wrap;
}

static void bench_rounder_even(lv_disp_drv_t *drv, lv_area_t *a) { // CO5300: even start, odd end
    (void)drv;
    a->x1 &= ~1;
    a->y1 &= ~1;
    a->x2 |= 1;
    a->y2 |= 1;
}
