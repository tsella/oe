// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Reproducible micro-benchmark comparing naive/stock algorithms vs ws-optimi production implementations.
// Compiles directly against oe_gfx_dirty.h, oe_co5300_fsm.h, oe_ui_core.cpp, and oe_ui_widgets.cpp.

#include <cstdio>
#include <cstdint>
#include <cstring>
#include <cmath>
#include <chrono>
#include <vector>

#include "oe_co5300_fsm.h"
#include "oe_gfx_dirty.h"
#include "oe_ui_core.h"

using Clock = std::chrono::steady_clock;

// Baseline naive non-transitive dirty-rect tracker (mirrors original single-pass bug #5A)
struct NaiveDirty {
    oe_gfx_rect_t rects[16];
    int count = 0;
    bool full = false;

    void mark(int x0, int y0, int x1, int y1) {
        if (full || x0 > x1 || y0 > y1) return;
        x0 &= ~1; y0 &= ~1; x1 |= 1; y1 |= 1;
        if (x1 >= 466) x1 = 465;
        if (y1 >= 466) y1 = 465;
        for (int i = 0; i < count; i++) {
            auto &r = rects[i];
            if (x0 <= r.x1 + 8 && x1 >= r.x0 - 8 && y0 <= r.y1 + 8 && y1 >= r.y0 - 8) {
                int nx0 = x0 < r.x0 ? x0 : r.x0;
                int ny0 = y0 < r.y0 ? y0 : r.y0;
                int nx1 = x1 > r.x1 ? x1 : r.x1;
                int ny1 = y1 > r.y1 ? y1 : r.y1;
                int am = (nx1 - nx0 + 1) * (ny1 - ny0 + 1);
                int as = (r.x1 - r.x0 + 1) * (r.y1 - r.y0 + 1) + (x1 - x0 + 1) * (y1 - y0 + 1);
                if (am <= as + (as >> 1) + 512) {
                    r = { (int16_t)nx0, (int16_t)ny0, (int16_t)nx1, (int16_t)ny1 };
                    return; // Bug #5A: returns without re-checking rects[i+1..count-1]
                }
            }
        }
        if (count < 16) rects[count++] = { (int16_t)x0, (int16_t)y0, (int16_t)x1, (int16_t)y1 };
        else { full = true; count = 0; }
    }
};

static uint32_t s_rng = 0xCAFEBABEu;
static inline uint32_t rnd() {
    uint32_t x = s_rng;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    s_rng = x;
    return x;
}

int main() {
    // 1. Dirty-Rect Overlapping Pixel Elimination (10,000 multi-widget frames)
    constexpr int FRAMES = 10000;
    uint64_t naive_px = 0, opt_px = 0;
    int naive_overlap_frames = 0, opt_overlap_frames = 0;
    int naive_rects_tot = 0, opt_rects_tot = 0;

    for (int f = 0; f < FRAMES; f++) {
        NaiveDirty nd;
        oe_dirty_tracker_t od;
        oe_dirty_init(&od, 466, 466);

        // Simulate 5 widgets invalidating overlapping/bridging boxes (e.g. toast + slider + label + chart)
        int bx = 60 + (int)(rnd() % 180);
        int by = 80 + (int)(rnd() % 180);
        int boxes[5][4] = {
            { bx, by, bx + 70, by + 50 },
            { bx + 110, by, bx + 180, by + 50 },
            { bx + 55, by + 10, bx + 125, by + 44 }, // Bridges box 0 & box 1
            { bx + 20, by + 35, bx + 150, by + 75 },
            { 160, 40, 300, 62 },
        };
        for (int k = 0; k < 5; k++) {
            nd.mark(boxes[k][0], boxes[k][1], boxes[k][2], boxes[k][3]);
            oe_dirty_mark(&od, boxes[k][0], boxes[k][1], boxes[k][2], boxes[k][3]);
        }

        auto calc_px = [](const oe_gfx_rect_t *r, int n, bool full, int &ov_cnt) -> uint64_t {
            if (full) return 182668ULL;
            uint64_t s = 0;
            for (int i = 0; i < n; i++) {
                s += (uint64_t)(r[i].x1 - r[i].x0 + 1) * (uint64_t)(r[i].y1 - r[i].y0 + 1);
                for (int j = i + 1; j < n; j++) {
                    if (oe_rect_overlaps(&r[i], &r[j])) ov_cnt++;
                }
            }
            return s;
        };
        int nov = 0, oov = 0;
        naive_px += calc_px(nd.rects, nd.count, nd.full, nov);
        opt_px   += calc_px(od.rects, od.count, od.full, oov);
        if (nov > 0) naive_overlap_frames++;
        if (oov > 0) opt_overlap_frames++;
        naive_rects_tot += nd.count;
        opt_rects_tot   += od.count;
    }

    // 2. Arc Rasterizer Pixel Evaluations: Naive 2D BBox vs Row-Wise Annular Chord Culling
    const float r_mid = 216.0f, thick = 10.0f;
    const float ro = r_mid + thick * 0.5f + 0.8f;
    const float ri = r_mid - thick * 0.5f - 0.8f;
    int bbox_evals = 0, annular_evals = 0;
    int by0 = (int)floorf(233.0f - ro), by1 = (int)ceilf(233.0f + ro);
    int bx0 = by0, bx1 = by1;
    bbox_evals = (bx1 - bx0 + 1) * (by1 - by0 + 1);
    for (int y = by0; y <= by1; y++) {
        float dy = (float)y - 233.0f;
        float dy2 = dy * dy;
        if (dy2 >= ro * ro) continue;
        float hw_out = sqrtf(ro * ro - dy2);
        int lx = (int)floorf(233.0f - hw_out), rx = (int)ceilf(233.0f + hw_out);
        if (dy2 < ri * ri) {
            float hw_in = sqrtf(ri * ri - dy2);
            int ilx = (int)ceilf(233.0f - hw_in), irx = (int)floorf(233.0f + hw_in);
            annular_evals += (ilx - lx + 1) + (rx - irx + 1);
        } else {
            annular_evals += (rx - lx + 1);
        }
    }

    // 3. oe_ui Retained-Mode Core Throughput (Layout + Hit-Test + Anim Tick)
    oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, 466, 466);
    auto *scr = oe_ui_screen_create(&ui);
    auto *sc  = oe_ui_scroll_create(&ui, scr, 344, 330);
    oe_ui_set_pos(&ui, sc, 61, 66);
    for (int i = 0; i < 6; i++) {
        auto *card = oe_ui_card_create(&ui, sc, 310, 84);
        oe_ui_set_layout(&ui, card, OE_UI_LAYOUT_FLEX_ROW, OE_UI_ALIGN_SPACE_BETWEEN, OE_UI_ALIGN_CENTER, 8);
        oe_ui_label_create(&ui, card, "ROW ITEM");
        oe_ui_switch_create(&ui, card, (i & 1) != 0);
    }
    oe_ui_screen_load(&ui, scr);

    constexpr int ITERS = 50000;
    auto t0 = Clock::now();
    for (int i = 0; i < ITERS; i++) {
        ui.layout_dirty = true;
        oe_ui_update_layout(&ui);
    }
    auto t1 = Clock::now();
    double layout_us = std::chrono::duration<double, std::micro>(t1 - t0).count() / ITERS;

    volatile uintptr_t sink = 0;
    auto t2 = Clock::now();
    for (int i = 0; i < ITERS; i++) {
        sink ^= (uintptr_t)oe_ui_hit_test(&ui, 230, 150 + (i % 180));
    }
    auto t3 = Clock::now();
    double hit_us = std::chrono::duration<double, std::micro>(t3 - t2).count() / ITERS;
    (void)sink;

    std::printf("DIRTY_NAIVE_PX=%llu\n", (unsigned long long)naive_px);
    std::printf("DIRTY_OPT_PX=%llu\n", (unsigned long long)opt_px);
    std::printf("DIRTY_NAIVE_OVERLAP_FRAMES=%d/%d\n", naive_overlap_frames, FRAMES);
    std::printf("DIRTY_OPT_OVERLAP_FRAMES=%d/%d\n", opt_overlap_frames, FRAMES);
    std::printf("DIRTY_NAIVE_AVG_RECTS=%.2f\n", (double)naive_rects_tot / FRAMES);
    std::printf("DIRTY_OPT_AVG_RECTS=%.2f\n", (double)opt_rects_tot / FRAMES);
    std::printf("ARC_BBOX_EVALS=%d\n", bbox_evals);
    std::printf("ARC_ANNULAR_EVALS=%d\n", annular_evals);
    std::printf("ARC_REDUCTION_PCT=%.1f\n", 100.0 * (1.0 - (double)annular_evals / (double)bbox_evals));
    std::printf("OE_UI_LAYOUT_US=%.3f\n", layout_us);
    std::printf("OE_UI_HITTEST_US=%.3f\n", hit_us);
    std::printf("OE_UI_CTX_BYTES=%zu\n", sizeof(oe_ui_ctx_t));
    std::printf("OE_UI_OBJ_BYTES=%zu\n", sizeof(oe_ui_obj_t));
    return 0;
}
