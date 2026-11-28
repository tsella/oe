// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OE_GFX_MAX_DIRTY_RECTS 16

typedef struct {
    int16_t x0, y0, x1, y1;
} oe_gfx_rect_t;

// Explicit Dirty-Rectangle Tracker State Machine (SM-5)
typedef enum {
    OE_DIRTY_CLEAN = 0,
    OE_DIRTY_RECTS,
    OE_DIRTY_FULL,
} oe_dirty_state_t;

typedef struct {
    int16_t       width;
    int16_t       height;
    oe_gfx_rect_t rects[OE_GFX_MAX_DIRTY_RECTS];
    int           count;
    bool          full;
} oe_dirty_tracker_t;

static inline void oe_dirty_init(oe_dirty_tracker_t *t, int16_t width, int16_t height) {
    memset(t, 0, sizeof(*t));
    t->width  = width;
    t->height = height;
}

static inline oe_dirty_state_t oe_dirty_get_state(const oe_dirty_tracker_t *t) {
    if (t->full) return OE_DIRTY_FULL;
    if (t->count > 0) return OE_DIRTY_RECTS;
    return OE_DIRTY_CLEAN;
}

static inline void oe_dirty_mark_full(oe_dirty_tracker_t *t) {
    t->full  = true;
    t->count = 0;
}

static inline void oe_dirty_clear(oe_dirty_tracker_t *t) {
    t->full  = false;
    t->count = 0;
}

static inline bool oe_dirty_is_dirty(const oe_dirty_tracker_t *t) {
    return t->full || t->count > 0;
}

// INV-G4: Direct full-screen flush is only valid when surface height == display height.
static inline bool oe_dirty_can_flush_direct(const oe_dirty_tracker_t *t, int disp_h) {
    return t && t->height == disp_h;
}

static inline bool oe_rect_overlaps(const oe_gfx_rect_t *a, const oe_gfx_rect_t *b) {
    return (a->x0 <= b->x1 && a->x1 >= b->x0 &&
            a->y0 <= b->y1 && a->y1 >= b->y0);
}

static inline bool oe_rect_near(const oe_gfx_rect_t *a, const oe_gfx_rect_t *b, int pad) {
    return (a->x0 <= b->x1 + pad && a->x1 >= b->x0 - pad &&
            a->y0 <= b->y1 + pad && a->y1 >= b->y0 - pad);
}

// INV-G2 & INV-G3: Clamp, 2px even-align, and iteratively merge transitively until fixed point.
// Guarantees NO two stored rects overlap (preventing duplicate QSPI pushes in one frame).
static inline void oe_dirty_mark(oe_dirty_tracker_t *t, int x0, int y0, int x1, int y1) {
    if (!t || t->full) return;
    if (x0 > x1 || y0 > y1) return;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= t->width)  x1 = t->width - 1;
    if (y1 >= t->height) y1 = t->height - 1;
    if (x0 > x1 || y0 > y1) return;

    // INV-G3: Align to board display pixel alignment (default 2px even-start / odd-end for CO5300)
#ifndef OE_DISP_ALIGN_PX
#define OE_DISP_ALIGN_PX 2
#endif
#if OE_DISP_ALIGN_PX > 1
    const int align_mask = OE_DISP_ALIGN_PX - 1;
    x0 &= ~align_mask;
    y0 &= ~align_mask;
    x1 |= align_mask;
    y1 |= align_mask;
#endif
    if (x1 >= t->width)  x1 = t->width - 1;
    if (y1 >= t->height) y1 = t->height - 1;
    if (x0 > x1 || y0 > y1) return;

    oe_gfx_rect_t cand = { (int16_t)x0, (int16_t)y0, (int16_t)x1, (int16_t)y1 };

    // INV-G2: Iterative transitive fixed-point merge loop.
    // Whenever `cand` absorbs `t->rects[i]`, its expanded bounding box may now overlap
    // or sit near earlier rects `t->rects[0..i-1]`, so restart scanning until a full pass
    // produces zero merges.
    bool merged_any;
    do {
        merged_any = false;
        for (int i = 0; i < t->count; i++) {
            oe_gfx_rect_t *r = &t->rects[i];
            bool overlaps = oe_rect_overlaps(&cand, r);
            bool near8    = !overlaps && oe_rect_near(&cand, r, 8);
            if (!overlaps && !near8) continue;

            int nx0 = (r->x0 < cand.x0) ? r->x0 : cand.x0;
            int ny0 = (r->y0 < cand.y0) ? r->y0 : cand.y0;
            int nx1 = (r->x1 > cand.x1) ? r->x1 : cand.x1;
            int ny1 = (r->y1 > cand.y1) ? r->y1 : cand.y1;

            bool should_merge = overlaps; // Always merge true overlaps to guarantee INV-G2!
            if (!should_merge) {
                int area_merged = (nx1 - nx0 + 1) * (ny1 - ny0 + 1);
                int area_sum = (r->x1 - r->x0 + 1) * (r->y1 - r->y0 + 1) +
                               (cand.x1 - cand.x0 + 1) * (cand.y1 - cand.y0 + 1);
                if (area_merged <= area_sum + (area_sum >> 1) + 512) {
                    should_merge = true;
                }
            }

            if (should_merge) {
                cand.x0 = (int16_t)nx0;
                cand.y0 = (int16_t)ny0;
                cand.x1 = (int16_t)nx1;
                cand.y1 = (int16_t)ny1;
                // Remove merged rect i by swapping with last element
                t->rects[i] = t->rects[t->count - 1];
                t->count--;
                merged_any = true;
                break; // Re-scan from 0 with expanded `cand`
            }
        }
    } while (merged_any);

    if (t->count < OE_GFX_MAX_DIRTY_RECTS) {
        t->rects[t->count++] = cand;
    } else {
        oe_dirty_mark_full(t);
    }
}

#ifdef __cplusplus
}
#endif
