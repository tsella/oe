// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#pragma once

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// Panel geometry (CO5300 on Waveshare 1.75/1.75C). Overridable at build time
// (e.g. target_compile_definitions(... OE_DISP_X_GAP=0)) for other CO5300 modules.
#ifndef OE_DISP_W
#define OE_DISP_W      466
#endif
#ifndef OE_DISP_H
#define OE_DISP_H      466
#endif
#ifndef OE_DISP_X_GAP
#define OE_DISP_X_GAP  6
#endif

// Explicit Display Power State Machine (SM-2)
typedef enum {
    OE_DISP_ST_UNINIT = 0,
    OE_DISP_ST_ACTIVE,
    OE_DISP_ST_SLEEPING,
} oe_co5300_state_t;

typedef struct {
    int x0, y0, x1, y1; // clamped, 2px even-aligned [0..465]
    int w, h;
    bool valid;
} oe_co5300_rect_t;

// INV-D3: Clamp & enforce CO5300 2-pixel even-start / odd-end boundary alignment.
static inline oe_co5300_rect_t oe_co5300_align_rect(int x0, int y0, int x1, int y1) {
    oe_co5300_rect_t r = { 0, 0, 0, 0, 0, 0, false };
    if (x0 > x1 || y0 > y1) return r;
    if (x1 < 0 || y1 < 0 || x0 >= OE_DISP_W || y0 >= OE_DISP_H) return r;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= OE_DISP_W) x1 = OE_DISP_W - 1;
    if (y1 >= OE_DISP_H) y1 = OE_DISP_H - 1;

    x0 &= ~1;
    y0 &= ~1;
    x1 |= 1;
    y1 |= 1;
    if (x1 >= OE_DISP_W) x1 = OE_DISP_W - 1;
    if (y1 >= OE_DISP_H) y1 = OE_DISP_H - 1;
    if (x0 > x1 || y0 > y1) return r;

    r.x0 = x0; r.y0 = y0; r.x1 = x1; r.y1 = y1;
    r.w  = x1 - x0 + 1;
    r.h  = y1 - y0 + 1;
    r.valid = true;
    return r;
}

// Portable ping-pong DMA queue controller (tested on host for Issue #2A deadlock fix).
// INV-D2: in_flight tracks ONLY transactions where queue_fn returned true;
// on any queue failure, all prior in-flight transactions are drained and loop aborts safely.
typedef bool (*oe_dma_queue_fn)(int buf_idx, int chunk_idx, bool first, bool has_more, void *ctx);
typedef bool (*oe_dma_wait_fn)(void *ctx);

typedef struct {
    int  chunks_queued;
    int  chunks_drained;
    bool aborted_on_error;
} oe_dma_run_result_t;

static inline oe_dma_run_result_t oe_co5300_run_pingpong_dma(
    int num_chunks, oe_dma_queue_fn queue_fn, oe_dma_wait_fn wait_fn, void *ctx) {
    oe_dma_run_result_t res = { 0, 0, false };
    int cur_buf = 0;
    int in_flight = 0;

    for (int i = 0; i < num_chunks; i++) {
        if (in_flight == 2) {
            if (wait_fn) wait_fn(ctx);
            in_flight--;
            res.chunks_drained++;
        }
        bool first    = (i == 0);
        bool has_more = (i + 1 < num_chunks);
        if (!queue_fn(cur_buf, i, first, has_more, ctx)) {
            res.aborted_on_error = true;
            break; // INV-D2: Do NOT increment in_flight on failed queue!
        }
        in_flight++;
        res.chunks_queued++;
        cur_buf ^= 1;
    }

    while (in_flight > 0) {
        if (wait_fn) wait_fn(ctx);
        in_flight--;
        res.chunks_drained++;
    }
    return res;
}

// Check if pixel push is permitted in current state (INV-D1).
static inline bool oe_co5300_can_push(oe_co5300_state_t st) {
    return st == OE_DISP_ST_ACTIVE;
}

#ifdef __cplusplus
}
#endif
