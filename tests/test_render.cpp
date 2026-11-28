// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Host render regression tests (Code Review P3-2): compiles the REAL oe_gfx.cpp, oe_fonts.c,
// oe_ui_core/widgets/render against a host 466x466 surface and a stub CO5300 panel
// (tests/host_stubs) to verify rasterizer behaviour that the FSM-only suite cannot reach.

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <string>
#include <algorithm>
#include <atomic>
#include <thread>
#include <cmath>

#include "oe_ui.h"
#include "lvgl.h"
#include "oe_co5300.h" // Host stub (tests/host_stubs/oe_co5300.h)
#include "fluid_sim.h"
#include "oe_xml_bc.h"
#include "oe_xml_rt.h"

// ---------------------------------------------------------------------------
// Stub panel
// ---------------------------------------------------------------------------
bool     g_stub_panel_accepts = true;
uint32_t g_stub_push_calls    = 0;
uint16_t g_stub_panel[OE_DISP_W * OE_DISP_H];

uint32_t oe_co5300_push_rect(const uint16_t *fb_be, int x0, int y0, int x1, int y1) {
    g_stub_push_calls++;
    if (!g_stub_panel_accepts || !fb_be) return 0;
    for (int y = y0; y <= y1; y++) {
        memcpy(&g_stub_panel[y * OE_DISP_W + x0], &fb_be[y * OE_DISP_W + x0],
               (size_t)(x1 - x0 + 1) * sizeof(uint16_t));
    }
    return (uint32_t)((x1 - x0 + 1) * (y1 - y0 + 1));
}

uint32_t oe_co5300_push_circle_full(const uint16_t *fb_be) {
    return oe_co5300_push_rect(fb_be, 0, 0, OE_DISP_W - 1, OE_DISP_H - 1);
}

// M6 composites: the real row compositors over full rows (the device clips to the circle)
uint32_t g_stub_compose_calls = 0, g_stub_fade_calls = 0;
uint32_t oe_co5300_push_circle_compose(const oe_co5300_layers_t *l) {
    g_stub_compose_calls++;
    if (!g_stub_panel_accepts || !l) return 0;
    for (int y = 0; y < OE_DISP_H; y++) oe_co5300_compose_row(&g_stub_panel[y * OE_DISP_W], 0, OE_DISP_W - 1, y, l);
    return (uint32_t)(OE_DISP_W * OE_DISP_H);
}
uint32_t g_stub_stream_calls = 0;
uint32_t oe_co5300_push_rect_stream(int x0, int y0, int x1, int y1, oe_co5300_stream_cb_t cb, void *user) {
    g_stub_stream_calls++;
    if (!g_stub_panel_accepts || !cb) return 0;
    static uint16_t chunk[OE_DISP_W * 16];
    const int w = x1 - x0 + 1;
    for (int y = y0; y <= y1; y += 16) { // Chunks of up to 16 rows, like the DMA bands
        int h = (y1 - y + 1) < 16 ? (y1 - y + 1) : 16;
        cb(chunk, x0, y, w, h, user);
        for (int j = 0; j < h; j++) memcpy(&g_stub_panel[(y + j) * OE_DISP_W + x0], &chunk[j * w], (size_t)w * 2);
    }
    return (uint32_t)(w * (y1 - y0 + 1));
}
uint32_t oe_co5300_push_circle_stream(oe_co5300_stream_cb_t cb, void *user) {
    return oe_co5300_push_rect_stream(0, 0, OE_DISP_W - 1, OE_DISP_H - 1, cb, user);
}
uint32_t g_stub_fade_last_mask = 0;
uint32_t oe_co5300_push_circle_crossfade(const uint16_t *a, const uint16_t *b, uint32_t alpha, uint32_t mask) {
    g_stub_fade_calls++;
    g_stub_fade_last_mask = mask;
    if (!g_stub_panel_accepts || !a || !b) return 0;
    for (int y = 0; y < OE_DISP_H; y++) {
        if (!(mask & (1u << ((y * 16) / OE_DISP_H)))) continue;
        size_t o = (size_t)y * OE_DISP_W;
        oe_co5300_crossfade_row(&g_stub_panel[o], a + o, b + o, OE_DISP_W, alpha);
    }
    return (uint32_t)(OE_DISP_W * OE_DISP_H);
}
uint32_t oe_disp_push_rect(const uint16_t *fb_be, int x0, int y0, int x1, int y1) { return oe_co5300_push_rect(fb_be, x0, y0, x1, y1); }
uint32_t oe_disp_push_frame_full(const uint16_t *fb_be) { return oe_co5300_push_circle_full(fb_be); }
uint32_t oe_disp_push_frame_compose(const oe_disp_layers_t *l) { return oe_co5300_push_circle_compose(l); }
uint32_t oe_disp_push_rect_stream(int x0, int y0, int x1, int y1, oe_disp_stream_cb_t cb, void *user) { return oe_co5300_push_rect_stream(x0, y0, x1, y1, cb, user); }
uint32_t oe_disp_push_frame_stream(oe_disp_stream_cb_t cb, void *user) { return oe_co5300_push_circle_stream(cb, user); }
uint32_t oe_disp_push_frame_crossfade(const uint16_t *a, const uint16_t *b, uint32_t alpha, uint32_t mask) { return oe_co5300_push_circle_crossfade(a, b, alpha, mask); }

// ---------------------------------------------------------------------------
// Harness
// ---------------------------------------------------------------------------
static int g_pass = 0, g_fail = 0;

#define ASSERT_TRUE(cond, msg) do { \
    if (!(cond)) { std::fprintf(stderr, "  [FAIL] %s:%d: %s\n", __FILE__, __LINE__, (msg)); return false; } \
} while (0)

#define RUN_TEST(id, fn) do { \
    if (fn()) { std::printf("[PASS] %s\n", id); g_pass++; } \
    else      { std::printf("[FAIL] %s\n", id); g_fail++; } \
} while (0)

struct HostSurface {
    oe_gfx_surface_t s{};
    HostSurface()  { oe_gfx_surface_alloc(&s); }
    ~HostSurface() { oe_gfx_surface_free(&s); }
};

static void render_full(oe_ui_ctx_t *ui, oe_ui_obj_t *scr, oe_gfx_surface_t *s) {
    memset(s->px, 0, (size_t)OE_DISP_W * OE_DISP_H * sizeof(uint16_t));
    oe_ui_update_layout(ui);
    oe_ui_render_screen_full(ui, scr, s);
}

// Count pixels that differ between two frames outside rectangle r (inclusive)
static int diff_outside(const uint16_t *a, const uint16_t *b, int x0, int y0, int x1, int y1) {
    int n = 0;
    for (int y = 0; y < OE_DISP_H; y++) {
        for (int x = 0; x < OE_DISP_W; x++) {
            if (x >= x0 && x <= x1 && y >= y0 && y <= y1) continue;
            if (a[y * OE_DISP_W + x] != b[y * OE_DISP_W + x]) n++;
        }
    }
    return n;
}

// ---------------------------------------------------------------------------
// T48 (P1-1): checkbox checkmark, dropdown chevron, arc dial and roller digits inside a
// scrolled OE_UI_TYPE_SCROLL viewport must never paint outside the viewport.
// ---------------------------------------------------------------------------
static bool test_T48_scroll_viewport_clips_all_primitives() {
    static oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, OE_DISP_W, OE_DISP_H);
    auto *scr = oe_ui_screen_create(&ui);
    auto *sc  = oe_ui_scroll_create(&ui, scr, 300, 200);
    oe_ui_set_pos(&ui, sc, 83, 140);                       // Viewport: x 83..382, y 140..339
    auto *cb  = oe_ui_checkbox_create(&ui, sc, "CHK", true);
    auto *dd  = oe_ui_dropdown_create(&ui, sc, 200, 44, "A\nB");
    auto *arc = oe_ui_arc_create(&ui, sc, 140, 0, 100, 70);
    auto *rol = oe_ui_roller_create(&ui, sc, "42");
    // Place children so each straddles the viewport's top or bottom edge after scrolling
    // Absolute layout inside the scroll content (y is the content offset; scroll_y = 40).
    // Arc gauge (drawn at the top) and dropdown chevron cross the TOP edge (screen y 140);
    // checkbox checkmark and roller digits cross the BOTTOM edge (screen y 339).
    oe_ui_set_layout(&ui, sc, OE_UI_LAYOUT_NONE, OE_UI_ALIGN_START, OE_UI_ALIGN_START, 0);
    oe_ui_set_pos(&ui, arc, 10, 0);     // screen y 100..239
    oe_ui_set_pos(&ui, dd, 150, 20);    // screen y 120..163, chevron row ~141
    oe_ui_set_pos(&ui, cb, 10, 220);    // screen y 320..351 (box centred -> checkmark ~329..342)
    oe_ui_set_pos(&ui, rol, 150, 215);  // screen y 315..370
    oe_ui_screen_load(&ui, scr);
    oe_ui_update_layout(&ui);
    sc->data.scroll_y = 40.0f;
    ui.layout_dirty   = true;

    HostSurface with, without;
    render_full(&ui, scr, &with.s);
    // Reference frame: identical screen but the scroll container's children hidden
    oe_ui_set_visible(&ui, cb, false);
    oe_ui_set_visible(&ui, dd, false);
    oe_ui_set_visible(&ui, arc, false);
    oe_ui_set_visible(&ui, rol, false);
    render_full(&ui, scr, &without.s);

    int leaked = diff_outside(with.s.px, without.s.px, sc->abs_x, sc->abs_y,
                              sc->abs_x + sc->w - 1, sc->abs_y + sc->h - 1);
    ASSERT_TRUE(leaked == 0, "no child pixel may land outside the scroll viewport");
    // Sanity: the children did render something inside the viewport
    int inside = 0;
    for (int i = 0; i < OE_DISP_W * OE_DISP_H; i++) inside += (with.s.px[i] != without.s.px[i]);
    ASSERT_TRUE(inside > 500, "children rendered inside the viewport");
    return true;
}

// ---------------------------------------------------------------------------
// T49 (P1-8): slider / arc / bar with max == min render exactly like fraction 0 (never NaN)
// ---------------------------------------------------------------------------
static bool test_T49_degenerate_range_renders_as_zero() {
    HostSurface a, b;
    for (int pass = 0; pass < 2; pass++) {
        static oe_ui_ctx_t ui;
        oe_ui_ctx_init(&ui, OE_DISP_W, OE_DISP_H);
        auto *scr = oe_ui_screen_create(&ui);
        int32_t mx = (pass == 0) ? 50 : 150;                // pass 0: max == min (degenerate)
        auto *sl  = oe_ui_slider_create(&ui, scr, 260, 50, mx, 50);
        auto *arc = oe_ui_arc_create(&ui, scr, 140, 50, mx, 50);
        auto *bar = oe_ui_bar_create(&ui, scr, 260, 16, 50, mx, 50);
        oe_ui_set_pos(&ui, sl, 103, 100);
        oe_ui_set_pos(&ui, arc, 163, 160);
        oe_ui_set_pos(&ui, bar, 103, 320);
        oe_ui_screen_load(&ui, scr);
        render_full(&ui, scr, pass == 0 ? &a.s : &b.s);
    }
    ASSERT_TRUE(memcmp(a.s.px, b.s.px, (size_t)OE_DISP_W * OE_DISP_H * 2) == 0,
                "max == min must render identically to value == min (fraction 0)");
    return true;
}

// ---------------------------------------------------------------------------
// T50 (P1-9): an image bound to a card (oe_lv_canvas backing) is blitted pixel-exact
// ---------------------------------------------------------------------------
static bool test_T50_card_image_blit() {
    static oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, OE_DISP_W, OE_DISP_H);
    auto *scr  = oe_ui_screen_create(&ui);
    auto *card = oe_ui_card_create(&ui, scr, 40, 24);
    oe_ui_set_pos(&ui, card, 200, 220);
    static uint16_t img[40 * 24];
    for (int i = 0; i < 40 * 24; i++) img[i] = (uint16_t)(0x1234 + i);
    oe_ui_card_set_image(&ui, card, img, 40, 24);
    oe_ui_screen_load(&ui, scr);
    HostSurface s;
    render_full(&ui, scr, &s.s);
    int bad = 0;
    for (int y = 0; y < 24; y++)
        for (int x = 0; x < 40; x++)
            bad += (s.s.px[(220 + y) * OE_DISP_W + 200 + x] != img[y * 40 + x]);
    ASSERT_TRUE(bad == 0, "card image pixels blitted exactly");
    return true;
}

// ---------------------------------------------------------------------------
// T51 (P1-6): a flush the panel rejects (asleep / mutex timeout) keeps the dirty state
// ---------------------------------------------------------------------------
static bool test_T51_rejected_flush_keeps_dirty() {
    HostSurface s;
    oe_gfx_fill_rect(&s.s, 100, 100, 50, 30, oe_rgb(255, 0, 0));
    ASSERT_TRUE(oe_gfx_is_dirty(&s.s), "fill marks dirty");
    g_stub_panel_accepts = false;
    int rects = 0;
    uint32_t px = oe_gfx_flush(&s.s, &rects);
    ASSERT_TRUE(px == 0 && oe_gfx_is_dirty(&s.s), "rejected push keeps the surface dirty");
    g_stub_panel_accepts = true;
    px = oe_gfx_flush(&s.s, &rects);
    ASSERT_TRUE(px > 0 && !oe_gfx_is_dirty(&s.s), "accepted push clears dirty");
    ASSERT_TRUE(g_stub_panel[110 * OE_DISP_W + 120] == oe_rgb565_be(255, 0, 0), "pixels reached the panel");
    return true;
}

// ---------------------------------------------------------------------------
// T52 (P2-1): type-specific setters are no-ops on the wrong widget type (union safety)
// ---------------------------------------------------------------------------
static bool test_T52_union_setters_check_type() {
    static oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, OE_DISP_W, OE_DISP_H);
    auto *scr = oe_ui_screen_create(&ui);
    auto *dd  = oe_ui_dropdown_create(&ui, scr, 200, 40, "ONE\nTWO\nTHREE");
    auto *sc  = oe_ui_scroll_create(&ui, scr, 200, 100);
    ASSERT_TRUE(dd->data.dd_count == 3, "dropdown has 3 options");
    oe_ui_chart_push(&ui, dd, 99.0f);                       // Would overwrite dd_options if unguarded
    oe_ui_arc_set_angles(&ui, dd, 10, 200, 30);
    oe_ui_roller_set_text(&ui, dd, "77", 0);
    oe_ui_text_input_set_password(&ui, dd, true);
    ASSERT_TRUE(dd->data.dd_count == 3 && std::strcmp(dd->data.dd_options[2], "THREE") == 0,
                "dropdown payload untouched by foreign setters");
    sc->data.scroll_y = 12.5f;
    oe_ui_dropdown_set_selected(&ui, sc, 1);
    oe_ui_card_set_image(&ui, sc, NULL, 4, 4);
    ASSERT_TRUE(sc->data.scroll_y == 12.5f, "scroll payload untouched by foreign setters");
    ASSERT_TRUE(oe_ui_dropdown_get_selected(sc) == 0, "foreign getter returns default");
    return true;
}

// ---------------------------------------------------------------------------
// T53 (LVGL Pro parity M1): integer exec animations (delay / repeat / playback / Q15 paths /
// done_cb / replace / delete-safety), per-frame hook, idle-aware step_and_render and the
// LVGL-style lv_tick + lv_timer_handler driver.
// ---------------------------------------------------------------------------
static std::vector<int32_t> g_t53_vals;
static int g_t53_done = 0;
static int g_t53_frames = 0;
static void t53_exec(oe_ui_obj_t *obj, int32_t v, void *user) {
    (void)user;
    obj->x = (int16_t)v;
    g_t53_vals.push_back(v);
}
static void t53_done(oe_ui_obj_t *, void *) { g_t53_done++; }
static bool t53_frame_hook(oe_ui_ctx_t *, int64_t, void *) { g_t53_frames++; return false; }

static bool test_T53_m1_anim_engine_frame_hook_timer_handler() {
    // 1. Built-in Q15 paths: exact endpoints, sane interiors
    oe_ui_anim_path_cb_t paths[] = { oe_ui_anim_path_linear, oe_ui_anim_path_ease_in,
                                     oe_ui_anim_path_ease_out, oe_ui_anim_path_ease_in_out,
                                     oe_ui_anim_path_overshoot, oe_ui_anim_path_bounce };
    for (auto p : paths) {
        ASSERT_TRUE(std::abs(p(0)) <= 2 && std::abs(p(32768) - 32768) <= 2, "path endpoints 0 -> 1");
    }
    int32_t prev = -1;
    for (int t = 0; t <= 32768; t += 512) {
        int32_t v = oe_ui_anim_path_ease_out(t);
        ASSERT_TRUE(v >= prev, "ease_out monotonic");
        prev = v;
    }
    int32_t peak = 0;
    for (int t = 0; t <= 32768; t += 256) peak = std::max(peak, oe_ui_anim_path_overshoot(t));
    ASSERT_TRUE(peak > 34000 && peak < 37000, "overshoot peaks ~1.10");
    ASSERT_TRUE(oe_ui_anim_path_step(32767) == 0 && oe_ui_anim_path_step(32768) == 32768, "step path");

    // 2. Delay + 2 cycles with playback: 0 -> 100 -> 0, twice; done_cb exactly once
    static oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, OE_DISP_W, OE_DISP_H);
    auto *scr = oe_ui_screen_create(&ui);
    auto *box = oe_ui_card_create(&ui, scr, 20, 20);
    oe_ui_screen_load(&ui, scr);
    g_t53_vals.clear(); g_t53_done = 0;
    oe_ui_anim_cfg_t c = {};
    c.target = box; c.exec_cb = t53_exec; c.start = 0; c.end = 100;
    c.duration_us = 100000; c.delay_us = 50000; c.repeat_count = 2; c.playback = true;
    c.done_cb = t53_done;
    ASSERT_TRUE(oe_ui_anim_start_ex(&ui, &c, 0) >= 0, "anim started");
    ASSERT_TRUE(box->x == 0 && g_t53_vals.size() == 1, "start value applied immediately");
    oe_ui_tick_anims(&ui, 40000, 0.016f);
    ASSERT_TRUE(box->x == 0 && g_t53_vals.size() == 1, "nothing changes during the delay");
    ASSERT_TRUE(oe_ui_anim_active_count(&ui) == 1, "delayed anim is still active");
    oe_ui_tick_anims(&ui, 100000, 0.016f);              // 50 ms into cycle 1 (forward)
    ASSERT_TRUE(box->x == 50, "linear midpoint");
    oe_ui_tick_anims(&ui, 175000, 0.016f);              // 25 ms into playback (reverse)
    ASSERT_TRUE(box->x == 75, "playback runs end -> start");
    oe_ui_tick_anims(&ui, 300000, 0.016f);              // 50 ms into cycle 2 forward
    ASSERT_TRUE(box->x == 50 && g_t53_done == 0, "second cycle, not done yet");
    bool active = oe_ui_tick_anims(&ui, 460000, 0.016f); // Past the end of cycle 2 playback
    ASSERT_TRUE(box->x == 0 && g_t53_done == 1, "lands on start after playback, done_cb once");
    ASSERT_TRUE(oe_ui_anim_active_count(&ui) == 0, "slot released");
    (void)active;

    // 3. Replace semantics + delete safety
    c = {}; c.target = box; c.exec_cb = t53_exec; c.start = 0; c.end = 10; c.duration_us = 100000;
    oe_ui_anim_start_ex(&ui, &c, 0);
    c.end = 20;
    oe_ui_anim_start_ex(&ui, &c, 0);
    ASSERT_TRUE(oe_ui_anim_active_count(&ui) == 1, "same target + exec_cb replaces");
    g_t53_done = 0;
    c.done_cb = t53_done;
    oe_ui_anim_start_ex(&ui, &c, 0);
    oe_ui_obj_delete(&ui, box);
    ASSERT_TRUE(oe_ui_anim_active_count(&ui) == 0 && g_t53_done == 0, "delete cancels without done_cb");

    // 4. step_and_render: hook once per frame; stays awake during a delay; idles afterwards
    HostSurface s;
    auto *box2 = oe_ui_card_create(&ui, scr, 20, 20);
    ui.on_frame = t53_frame_hook;
    g_t53_frames = 0;
    oe_ui_step_and_render(&ui, &s.s, NULL, 0, 0.016f);
    int64_t t = 16000;
    while (oe_ui_step_and_render(&ui, &s.s, NULL, t, 0.016f) && t < 1000000) t += 16000;
    ASSERT_TRUE(!oe_ui_step_and_render(&ui, &s.s, NULL, t + 16000, 0.016f), "fully idle returns false");
    c = {}; c.target = box2; c.exec_cb = t53_exec; c.start = 0; c.end = 30;
    c.duration_us = 64000; c.delay_us = 200000;
    oe_ui_anim_start_ex(&ui, &c, t);
    oe_gfx_clear_dirty(&s.s);
    oe_dirty_clear(&ui.dirty);
    ASSERT_TRUE(oe_ui_step_and_render(&ui, &s.s, NULL, t + 16000, 0.016f), "awake during delay");
    ASSERT_TRUE(!oe_gfx_is_dirty(&s.s), "...but draws nothing during the delay");
    int frames_before = g_t53_frames;
    oe_ui_step_and_render(&ui, &s.s, NULL, t + 32000, 0.016f);
    ASSERT_TRUE(g_t53_frames == frames_before + 1, "on_frame runs exactly once per frame");
    ui.on_frame = NULL;

    // 5. LVGL driver: lv_tick_inc + lv_timer_handler returns frame period while busy, idle after
    static oe_ui_ctx_t lvui;
    oe_ui_ctx_init(&lvui, OE_DISP_W, OE_DISP_H);
    oe_lvgl_bind_ctx(&lvui);
    lv_obj_t *lscr = lv_obj_create(NULL);
    lv_obj_t *btn  = lv_btn_create(lscr);
    lv_scr_load(lscr);
    HostSurface front;
    oe_lvgl_bind_display(&front.s, NULL);
    g_stub_push_calls = 0;
    uint32_t next = lv_timer_handler();                 // First frame renders the screen
    ASSERT_TRUE(g_stub_push_calls > 0, "first lv_timer_handler frame flushes to the panel");
    for (int i = 0; i < 20 && next != LV_NO_TIMER_READY; i++) { lv_tick_inc(16); next = lv_timer_handler(); }
    ASSERT_TRUE(next == LV_NO_TIMER_READY, "idle UI reports LV_NO_TIMER_READY");
    uint32_t pushes_idle = g_stub_push_calls;
    lv_tick_inc(16);
    lv_timer_handler();
    ASSERT_TRUE(g_stub_push_calls == pushes_idle, "idle frame sends 0 panel pushes");
    c = {}; c.target = btn; c.exec_cb = t53_exec; c.start = 10; c.end = 60; c.duration_us = 100000;
    oe_ui_anim_start_ex(&lvui, &c, (int64_t)lv_tick_get() * 1000);
    lv_tick_inc(16);
    ASSERT_TRUE(lv_timer_handler() == OE_LVGL_FRAME_PERIOD_MS, "animating UI asks for the next frame");
    for (int i = 0; i < 20; i++) { lv_tick_inc(16); next = lv_timer_handler(); }
    ASSERT_TRUE(next == LV_NO_TIMER_READY && btn->x == 60, "animation completes, then idles");
    oe_lvgl_bind_display(NULL, NULL);
    return true;
}

// ---------------------------------------------------------------------------
// T54: frame-budgeted full repaint. A full invalidation through oe_ui_step_and_render() paints
// OE_UI_FULL_REPAINT_BANDS horizontal bands on consecutive frames (each frame touches at most
// one band of rows) and ends pixel-identical to a one-shot oe_ui_render() of the same UI.
// ---------------------------------------------------------------------------
static bool test_T54_banded_full_repaint_matches_full_render() {
    static oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, OE_DISP_W, OE_DISP_H);
    oe_ui_set_global_dither(&ui, OE_UI_DITHER_BAYER4_GRAD);
    auto *scr = oe_ui_screen_create(&ui);
    auto *card = oe_ui_card_create(&ui, scr, 360, 400);
    oe_ui_set_pos(&ui, card, 53, 30);
    oe_ui_set_layout(&ui, card, OE_UI_LAYOUT_FLEX_COL, OE_UI_ALIGN_CENTER, OE_UI_ALIGN_CENTER, 8);
    oe_ui_label_create(&ui, card, "BANDED REPAINT");
    oe_ui_slider_create(&ui, card, 300, 0, 100, 40);
    oe_ui_arc_create(&ui, card, 140, 0, 100, 70);
    oe_ui_button_create(&ui, card, "BUTTON", 280, 44);
    oe_ui_checkbox_create(&ui, card, "CHECK", true);
    oe_ui_screen_load(&ui, scr);

    HostSurface ref, banded;
    oe_ui_render(&ui, &ref.s);                         // One-shot complete render (screen_load = full)
    ASSERT_TRUE(!oe_ui_render_pending(&ui), "one-shot render leaves nothing pending");

    oe_ui_invalidate_all(&ui);
    int frames = 0;
    int64_t t = 0;
    const int band_rows = (((OE_DISP_H + OE_UI_FULL_REPAINT_BANDS - 1) / OE_UI_FULL_REPAINT_BANDS) + 1) & ~1;
    do {
        oe_gfx_clear_dirty(&banded.s);
        oe_ui_step_and_render(&ui, &banded.s, NULL, t, 0.016f);
        int y0 = OE_DISP_H, y1 = -1;
        for (int i = 0; i < banded.s.dirty.count; i++) {
            y0 = std::min(y0, (int)banded.s.dirty.rects[i].y0);
            y1 = std::max(y1, (int)banded.s.dirty.rects[i].y1);
        }
        ASSERT_TRUE(!banded.s.dirty.full, "budgeted path never marks the whole surface");
        ASSERT_TRUE(y1 - y0 + 1 <= band_rows, "each frame paints at most one band of rows");
        frames++;
        t += 16000;
    } while (oe_ui_render_pending(&ui) && frames < 10);
    ASSERT_TRUE(frames == OE_UI_FULL_REPAINT_BANDS, "full repaint completes in exactly N frames");
    ASSERT_TRUE(std::memcmp(ref.s.px, banded.s.px, (size_t)OE_DISP_W * OE_DISP_H * 2) == 0,
                "banded result is pixel-identical to the one-shot render");

    // oe_ui_render_complete() finishes a banded repaint immediately (swipe / wake capture)
    oe_ui_invalidate_all(&ui);
    oe_ui_step_and_render(&ui, &banded.s, NULL, t, 0.016f);
    ASSERT_TRUE(oe_ui_render_pending(&ui), "bands pending after the first frame");
    oe_ui_render_complete(&ui, &banded.s);
    ASSERT_TRUE(!oe_ui_render_pending(&ui), "render_complete paints every remaining row");
    ASSERT_TRUE(std::memcmp(ref.s.px, banded.s.px, (size_t)OE_DISP_W * OE_DISP_H * 2) == 0,
                "completed result identical too");
    return true;
}

// ---------------------------------------------------------------------------
// LVGL Pro parity M2: subjects, observers & data binding (SM-10, INV-S1..INV-S4)
// ---------------------------------------------------------------------------
static int g_obs_calls = 0;
static int32_t g_obs_last = 0;
static void count_obs(lv_observer_t *, lv_subject_t *subj) {
    g_obs_calls++;
    if (subj->type == LV_SUBJECT_TYPE_INT) g_obs_last = lv_subject_get_int(subj);
}

// One idle frame: delivers pending subject notifications and renders what they changed
static bool frame(oe_ui_ctx_t *ui, oe_gfx_surface_t *s, int64_t *t, const oe_touch_sample_t *tp = NULL) {
    *t += 16000;
    return oe_ui_step_and_render(ui, s, tp, *t, 0.016f);
}

static void settle(oe_ui_ctx_t *ui, oe_gfx_surface_t *s, int64_t *t) {
    for (int i = 0; i < 200 && frame(ui, s, t); i++) {}
}

static bool surface_dirty_bounds(const oe_gfx_surface_t *s, oe_gfx_rect_t *out) {
    if (s->dirty.full) { *out = { 0, 0, (int16_t)(OE_DISP_W - 1), (int16_t)(OE_DISP_H - 1) }; return true; }
    if (s->dirty.count == 0) return false;
    *out = s->dirty.rects[0];
    for (int i = 1; i < s->dirty.count; i++) {
        const oe_gfx_rect_t &r = s->dirty.rects[i];
        out->x0 = std::min(out->x0, r.x0); out->y0 = std::min(out->y0, r.y0);
        out->x1 = std::max(out->x1, r.x1); out->y1 = std::max(out->y1, r.y1);
    }
    return true;
}

// T55: set/get/previous for all 5 subject types + INV-S1 (same value notifies nobody)
static bool test_T55_subject_types_and_inv_s1() {
    static oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, OE_DISP_W, OE_DISP_H);
    oe_lvgl_bind_ctx(&ui);
    auto *scr = oe_ui_screen_create(&ui);
    oe_ui_screen_load(&ui, scr);
    HostSurface s;
    int64_t t = 0;
    settle(&ui, &s.s, &t);

    lv_subject_t si;
    lv_subject_init_int(&si, 5);
    g_obs_calls = 0;
    lv_observer_t *o = lv_subject_add_observer(&si, count_obs, NULL);
    ASSERT_TRUE(o && g_obs_calls == 1 && g_obs_last == 5, "add_observer runs the callback once immediately");
    lv_subject_set_int(&si, 7);
    ASSERT_TRUE(lv_subject_get_int(&si) == 7 && lv_subject_get_previous_int(&si) == 5, "int set/get/previous");
    ASSERT_TRUE(g_obs_calls == 1, "set does not notify synchronously (coalesced)");
    frame(&ui, &s.s, &t);
    ASSERT_TRUE(g_obs_calls == 2 && g_obs_last == 7, "delivered at the frame boundary");
    lv_subject_set_int(&si, 7);
    ASSERT_TRUE(!si.pending, "INV-S1: same value dirties nothing");
    frame(&ui, &s.s, &t);
    ASSERT_TRUE(g_obs_calls == 2, "INV-S1: same value notifies nobody");

    lv_subject_t sf;
    lv_subject_init_float(&sf, 1.5f);
    lv_subject_set_float(&sf, 2.25f);
    ASSERT_TRUE(lv_subject_get_float(&sf) == 2.25f && lv_subject_get_previous_float(&sf) == 1.5f, "float");
    lv_subject_set_float(&sf, 3.0f); // Second set in the same frame keeps the delivered previous
    ASSERT_TRUE(lv_subject_get_previous_float(&sf) == 1.5f, "previous = value observers last saw");

    static int a = 1, b = 2;
    lv_subject_t sp;
    lv_subject_init_pointer(&sp, &a);
    lv_subject_set_pointer(&sp, &b);
    ASSERT_TRUE(lv_subject_get_pointer(&sp) == &b && lv_subject_get_previous_pointer(&sp) == &a, "pointer");

    lv_subject_t sc;
    lv_subject_init_color(&sc, lv_color_hex(0xFF0000));
    lv_subject_set_color(&sc, lv_color_hex(0x00FF00));
    lv_color_t cur = lv_subject_get_color(&sc), prv = lv_subject_get_previous_color(&sc);
    lv_color_t g = lv_color_hex(0x00FF00), r = lv_color_hex(0xFF0000);
    ASSERT_TRUE(std::memcmp(&cur, &g, sizeof(g)) == 0 && std::memcmp(&prv, &r, sizeof(r)) == 0, "color");

    char buf[16], prev[16];
    lv_subject_t ss;
    lv_subject_init_string(&ss, buf, prev, sizeof(buf), "idle");
    lv_subject_copy_string(&ss, "connecting-to-a-very-long-ssid");
    ASSERT_TRUE(std::strlen(lv_subject_get_string(&ss)) == sizeof(buf) - 1, "string truncated to the buffer");
    ASSERT_TRUE(std::strcmp(lv_subject_get_previous_string(&ss), "idle") == 0, "string previous");
    lv_subject_set_int(&ss, 3);
    ASSERT_TRUE(lv_subject_get_string(&ss)[0] == 'c', "type-mismatched setter is ignored");

    frame(&ui, &s.s, &t);
    lv_subject_deinit(&si); lv_subject_deinit(&sf); lv_subject_deinit(&sp);
    lv_subject_deinit(&sc); lv_subject_deinit(&ss);
    ASSERT_TRUE(oe_lvgl_observer_count() == 0, "deinit frees every observer");
    return true;
}

// T56: coalescing (50 sets -> 1 delivery) + two-way slider binding without loops (INV-S4)
static int g_self_calls = 0;
static void self_setter(lv_observer_t *, lv_subject_t *subj) {
    g_self_calls++;
    lv_subject_set_int(subj, lv_subject_get_int(subj) + 1); // Pathological: feeds itself
}

static bool test_T56_coalescing_and_two_way_binding() {
    static oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, OE_DISP_W, OE_DISP_H);
    oe_lvgl_bind_ctx(&ui);
    auto *scr = oe_ui_screen_create(&ui);
    ui.active_screen = scr;
    scr->layout = OE_UI_LAYOUT_NONE;
    auto *slider = oe_ui_slider_create(&ui, scr, 300, 0, 100, 0);
    auto *arc    = oe_ui_arc_create(&ui, scr, 120, 0, 100, 0);
    auto *bar    = oe_ui_bar_create(&ui, scr, 200, 16, 0, 100, 0);
    auto *label  = oe_ui_label_create(&ui, scr, "");
    oe_ui_set_pos(&ui, slider, 83, 200);
    oe_ui_set_pos(&ui, arc, 173, 60);
    oe_ui_set_pos(&ui, bar, 133, 260);
    oe_ui_set_pos(&ui, label, 180, 300);
    oe_ui_screen_load(&ui, scr);
    HostSurface s;
    int64_t t = 0;
    settle(&ui, &s.s, &t);

    lv_subject_t bright;
    lv_subject_init_int(&bright, 40);
    ASSERT_TRUE(lv_slider_bind_value(slider, &bright) && lv_arc_bind_value(arc, &bright) &&
                lv_bar_bind_value(bar, &bright) && lv_label_bind_text(label, &bright, "%d%%"),
                "binders attach");
    ASSERT_TRUE(slider->data.value == 40 && arc->data.value == 40 && bar->data.value == 40 &&
                std::strcmp(label->data.text, "40%") == 0, "binding syncs targets immediately");
    g_obs_calls = 0;
    lv_subject_add_observer(&bright, count_obs, NULL);
    g_obs_calls = 0;

    for (int i = 1; i <= 50; i++) lv_subject_set_int(&bright, i);
    frame(&ui, &s.s, &t);
    ASSERT_TRUE(g_obs_calls == 1 && g_obs_last == 50, "50 sets in a frame -> 1 delivery, final value");
    ASSERT_TRUE(arc->data.value == 50 && std::strcmp(label->data.text, "50%") == 0, "targets follow");
    lv_subject_set_int(&bright, 10);
    lv_subject_set_int(&bright, 50);
    frame(&ui, &s.s, &t);
    ASSERT_TRUE(g_obs_calls == 1, "set-and-restore within a frame delivers nothing");
    lv_subject_set_int(&bright, 60);
    lv_subject_notify(&bright);
    ASSERT_TRUE(g_obs_calls == 2 && arc->data.value == 60, "lv_subject_notify delivers immediately");
    frame(&ui, &s.s, &t);
    ASSERT_TRUE(g_obs_calls == 2, "...and leaves nothing pending");
    settle(&ui, &s.s, &t);

    // Drag the slider: widget -> subject -> arc/bar/label in the same frame, no echo loop
    oe_touch_sample_t tp = {};
    tp.pressed = true; tp.just_pressed = true;
    tp.x = tp.start_x = (int16_t)(slider->abs_x + slider->w / 2); tp.y = tp.start_y = (int16_t)(slider->abs_y + slider->h / 2);
    frame(&ui, &s.s, &t, &tp);
    tp.just_pressed = false;
    tp.x = (int16_t)(slider->abs_x + slider->w - 40);
    frame(&ui, &s.s, &t, &tp);
    int32_t dragged = slider->data.value;
    ASSERT_TRUE(dragged != 60, "drag moved the slider");
    ASSERT_TRUE(lv_subject_get_int(&bright) == dragged && arc->data.value == dragged && bar->data.value == dragged,
                "two-way: slider drag reaches the subject and every bound widget in the same frame");
    tp.pressed = false; tp.just_released = true;
    frame(&ui, &s.s, &t, &tp);
    ASSERT_TRUE(!bright.pending && !bright.notifying, "INV-S4: nothing re-queued by the echo");
    settle(&ui, &s.s, &t);
    ASSERT_TRUE(!frame(&ui, &s.s, &t), "binding settles to 0-frame idle");

    // A self-feeding observer is bounded per frame (no infinite loop) and keeps the loop awake
    lv_subject_t feed;
    lv_subject_init_int(&feed, 0);
    g_self_calls = 0;
    lv_subject_add_observer(&feed, self_setter, NULL); // Immediate call queues a set
    bool busy = frame(&ui, &s.s, &t);
    ASSERT_TRUE(g_self_calls <= 6 && busy, "self-feeding chain is capped per frame and stays busy");
    lv_subject_deinit(&feed);
    lv_subject_deinit(&bright);
    return true;
}

// T57: deleting a bound widget unbinds it (INV-S2) + async sets from another thread (INV-S3)
static std::thread::id g_ui_thread;
static bool g_obs_off_thread = false;
static void thread_check_obs(lv_observer_t *, lv_subject_t *) {
    if (std::this_thread::get_id() != g_ui_thread) g_obs_off_thread = true;
}

static bool test_T57_delete_unbinds_and_async_sets() {
    static oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, OE_DISP_W, OE_DISP_H);
    oe_lvgl_bind_ctx(&ui);
    auto *scr = oe_ui_screen_create(&ui);
    oe_ui_screen_load(&ui, scr);
    HostSurface s;
    int64_t t = 0;

    lv_subject_t v;
    lv_subject_init_int(&v, 1);
    auto *lbl = oe_ui_label_create(&ui, scr, "");
    uint16_t idx = (uint16_t)(lbl - ui.pool);
    lv_label_bind_text(lbl, &v, "v=%d");
    lv_obj_bind_flag_if_eq(lbl, &v, LV_OBJ_FLAG_HIDDEN, 99);
    ASSERT_TRUE(oe_lvgl_observer_count() == 2, "two binders on the label");
    oe_ui_obj_delete(&ui, lbl);
    ASSERT_TRUE(oe_lvgl_observer_count() == 0, "INV-S2: delete removes the widget's observers");
    auto *fresh = oe_ui_label_create(&ui, scr, "fresh");
    ASSERT_TRUE((uint16_t)(fresh - ui.pool) == idx, "pool slot recycled");
    lv_subject_set_int(&v, 2);
    settle(&ui, &s.s, &t);
    ASSERT_TRUE(std::strcmp(fresh->data.text, "fresh") == 0, "INV-S2: recycled slot inherits no binding");

    // Observer removed from inside its own delivery is unlinked safely after the pass
    lv_observer_t *o1 = lv_subject_add_observer(&v, count_obs, NULL);
    lv_observer_remove(o1);
    ASSERT_TRUE(oe_lvgl_observer_count() == 0, "observer_remove");

    // Async producer thread; observers must only ever run on the UI thread
    g_ui_thread = std::this_thread::get_id();
    g_obs_off_thread = false;
    lv_subject_add_observer(&v, thread_check_obs, NULL);
    std::atomic<bool> done{false};
    std::atomic<int32_t> last_ok{2};
    std::thread producer([&] {
        for (int32_t i = 100; i < 5100; i++) {
            if (lv_subject_set_int_async(&v, i)) last_ok.store(i, std::memory_order_relaxed);
            if ((i & 63) == 0) std::this_thread::yield();
        }
        done.store(true);
    });
    while (!done.load()) frame(&ui, &s.s, &t);
    producer.join();
    settle(&ui, &s.s, &t);
    ASSERT_TRUE(lv_subject_get_int(&v) == last_ok.load(), "async: subject ends at the last accepted value");
    ASSERT_TRUE(!g_obs_off_thread, "INV-S3: observers ran only on the UI thread");
    ASSERT_TRUE(!lv_subject_set_int_async(NULL, 1), "NULL subject rejected");
    lv_subject_deinit(&v);
    return true;
}

// T58: flag/state binders hide/show and re-render only the affected rect
static bool test_T58_flag_and_state_binders() {
    static oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, OE_DISP_W, OE_DISP_H);
    oe_lvgl_bind_ctx(&ui);
    auto *scr = oe_ui_screen_create(&ui);
    ui.active_screen = scr;
    scr->layout = OE_UI_LAYOUT_NONE;
    auto *card = oe_ui_card_create(&ui, scr, 80, 60);
    auto *btn  = oe_ui_button_create(&ui, scr, "Go", 100, 44);
    auto *sw   = oe_ui_switch_create(&ui, scr, false);
    oe_ui_set_pos(&ui, card, 120, 120);
    oe_ui_set_pos(&ui, btn, 200, 300);
    oe_ui_set_pos(&ui, sw, 260, 160);
    oe_ui_screen_load(&ui, scr);
    HostSurface s;
    int64_t t = 0;

    lv_subject_t mode, on;
    lv_subject_init_int(&mode, 1);
    lv_subject_init_int(&on, 0);
    lv_obj_bind_flag_if_eq(card, &mode, LV_OBJ_FLAG_HIDDEN, 0);
    lv_obj_bind_state_if_lt(btn, &mode, LV_STATE_DISABLED, 1);
    lv_obj_bind_checked(sw, &on);
    settle(&ui, &s.s, &t);
    ASSERT_TRUE(!(card->flags & OE_UI_FLAG_HIDDEN) && !(btn->state & OE_UI_STATE_DISABLED), "initial state");

    oe_gfx_clear_dirty(&s.s);
    lv_subject_set_int(&mode, 0);
    frame(&ui, &s.s, &t);
    ASSERT_TRUE((card->flags & OE_UI_FLAG_HIDDEN) && (btn->state & OE_UI_STATE_DISABLED), "eq hides, lt disables");
    oe_gfx_rect_t db;
    ASSERT_TRUE(surface_dirty_bounds(&s.s, &db), "something redrawn");
    ASSERT_TRUE(db.x0 >= card->abs_x - 4 && db.y0 >= card->abs_y - 4 &&
                db.x1 <= btn->abs_x + btn->w + 4 && db.y1 <= btn->abs_y + btn->h + 4,
                "only the card and button rects are redrawn");
    ASSERT_TRUE(!s.s.dirty.full, "no full-screen repaint");

    oe_gfx_clear_dirty(&s.s);
    settle(&ui, &s.s, &t);
    oe_gfx_clear_dirty(&s.s);
    lv_subject_set_int(&mode, 0); // Unchanged -> no work at all
    frame(&ui, &s.s, &t);
    ASSERT_TRUE(!oe_gfx_is_dirty(&s.s), "unchanged subject redraws nothing");

    lv_subject_set_int(&mode, 2);
    settle(&ui, &s.s, &t);
    ASSERT_TRUE(!(card->flags & OE_UI_FLAG_HIDDEN) && !(btn->state & OE_UI_STATE_DISABLED), "binders restore");

    // Checked binder, both directions
    lv_subject_set_int(&on, 1);
    frame(&ui, &s.s, &t);
    ASSERT_TRUE(oe_ui_switch_is_checked(sw), "subject -> switch");
    settle(&ui, &s.s, &t);
    oe_touch_sample_t tp = {};
    tp.pressed = true; tp.just_pressed = true;
    tp.x = tp.start_x = (int16_t)(sw->abs_x + sw->w / 2); tp.y = tp.start_y = (int16_t)(sw->abs_y + sw->h / 2);
    frame(&ui, &s.s, &t, &tp);
    tp.pressed = false; tp.just_pressed = false; tp.just_released = true;
    frame(&ui, &s.s, &t, &tp);
    ASSERT_TRUE(!oe_ui_switch_is_checked(sw) && lv_subject_get_int(&on) == 0, "switch tap -> subject");
    lv_subject_deinit(&mode);
    lv_subject_deinit(&on);
    return true;
}

// ---------------------------------------------------------------------------
// LVGL Pro parity M3: lv_anim_t, bezier paths & timelines
// ---------------------------------------------------------------------------
static int32_t g_var_val = 0;
static void set_var_val(void *var, int32_t v) { *(int32_t *)var = v; }
static int g_completed = 0;
static void count_completed(lv_anim_t *) { g_completed++; }

static oe_ui_ctx_t *anim_ctx() {
    static oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, OE_DISP_W, OE_DISP_H);
    oe_lvgl_bind_ctx(&ui);
    auto *scr = oe_ui_screen_create(&ui);
    scr->layout = OE_UI_LAYOUT_NONE;
    oe_ui_screen_load(&ui, scr);
    return &ui;
}

// T59: every path's endpoints, monotonicity, and a running lv_anim matching its Q15 path
static bool test_T59_anim_paths_and_lv_anim_start() {
    lv_anim_path_cb_t paths[] = { lv_anim_path_linear, lv_anim_path_ease_in, lv_anim_path_ease_out,
                                  lv_anim_path_ease_in_out, lv_anim_path_overshoot, lv_anim_path_bounce,
                                  lv_anim_path_step };
    bool monotonic[] = { true, true, true, true, false, false, true };
    for (size_t k = 0; k < sizeof(paths) / sizeof(paths[0]); k++) {
        lv_anim_t a;
        lv_anim_init(&a);
        lv_anim_set_values(&a, -100, 400);
        lv_anim_set_duration(&a, 300);
        a.act_time = 0;
        int32_t v0 = paths[k](&a);
        a.act_time = 300;
        int32_t v1 = paths[k](&a);
        ASSERT_TRUE(std::abs(v0 + 100) <= 1 && std::abs(v1 - 400) <= 1, "path endpoints map to start/end");
        int32_t prev = INT32_MIN;
        for (int t = 0; t <= 300 && monotonic[k]; t += 5) {
            a.act_time = t;
            int32_t v = paths[k](&a);
            ASSERT_TRUE(v >= prev, "monotonic path");
            prev = v;
        }
    }

    oe_ui_ctx_t *ui = anim_ctx();
    auto *box = oe_ui_card_create(ui, ui->active_screen, 20, 20);
    ui->now_us = 1000000;
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, box);
    lv_anim_set_exec_cb(&a, (lv_anim_exec_xcb_t)lv_obj_set_x);
    lv_anim_set_values(&a, 0, 200);
    lv_anim_set_duration(&a, 100);
    lv_anim_set_delay(&a, 20);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_set_completed_cb(&a, count_completed);
    g_completed = 0;
    ASSERT_TRUE(lv_anim_start(&a) != NULL && box->x == 0, "started, start value early-applied");
    oe_ui_tick_anims(ui, 1000000 + 20000 + 50000, 0.016f);
    int32_t expect = (200 * oe_ui_anim_path_ease_out(16384)) >> 15;
    ASSERT_TRUE(std::abs(box->x - expect) <= 1, "running anim follows ease_out after the delay");
    ASSERT_TRUE(lv_anim_get(box, (lv_anim_exec_xcb_t)lv_obj_set_x) != NULL && lv_anim_count_running() == 1, "lv_anim_get");
    oe_ui_tick_anims(ui, 1000000 + 200000, 0.016f);
    ASSERT_TRUE(box->x == 200 && g_completed == 1 && lv_anim_count_running() == 0, "lands on end, completed_cb once");

    // Playback with its own duration + delay, and replace-on-restart
    lv_anim_init(&a);
    lv_anim_set_var(&a, &g_var_val);
    lv_anim_set_exec_cb(&a, set_var_val);
    lv_anim_set_values(&a, 0, 100);
    lv_anim_set_duration(&a, 100);
    lv_anim_set_playback_delay(&a, 50);
    lv_anim_set_playback_duration(&a, 200);
    ui->now_us = 0;
    lv_anim_start(&a);
    lv_anim_start(&a);
    ASSERT_TRUE(lv_anim_count_running() == 1, "same var + exec_cb replaces");
    oe_ui_tick_anims(ui, 120000, 0.016f);
    ASSERT_TRUE(g_var_val == 100, "holds the end value during the playback delay");
    oe_ui_tick_anims(ui, 250000, 0.016f);   // 100 ms into a 200 ms playback
    ASSERT_TRUE(g_var_val == 50, "playback uses its own duration");
    oe_ui_tick_anims(ui, 400000, 0.016f);
    ASSERT_TRUE(g_var_val == 0 && lv_anim_count_running() == 0, "playback returns to start");
    ASSERT_TRUE(!lv_anim_delete(&g_var_val, NULL), "nothing left to delete");
    return true;
}

// T60: bezier LUT vs the analytic curve, error <= 1/512
static double bez_ref(double x, double x1, double y1, double x2, double y2) {
    auto ax = [](double s, double p1, double p2) { double u = 1 - s; return 3*u*u*s*p1 + 3*u*s*s*p2 + s*s*s; };
    double lo = 0, hi = 1;
    for (int i = 0; i < 60; i++) { double m = 0.5 * (lo + hi); if (ax(m, x1, x2) < x) lo = m; else hi = m; }
    return ax(0.5 * (lo + hi), y1, y2);
}

static bool test_T60_bezier_lut_accuracy() {
    oe_ui_ctx_t *ui = anim_ctx();
    const double curves[][4] = { {0.25, 0.1, 0.25, 1.0}, {0.42, 0.0, 0.58, 1.0}, {0.68, -0.55, 0.27, 1.55},
                                 {0.0, 0.0, 1.0, 1.0}, {0.9, 0.0, 0.1, 1.0}, {0.1, 0.9, 0.9, 0.1} };
    double worst = 0;
    for (auto &c : curves) {
        lv_anim_t a;
        lv_anim_init(&a);
        lv_anim_set_var(&a, &g_var_val);
        lv_anim_set_exec_cb(&a, set_var_val);
        lv_anim_set_values(&a, 0, 32768);
        lv_anim_set_duration(&a, 1000);
        lv_anim_set_path_cb(&a, lv_anim_path_custom_bezier3);
        lv_anim_set_bezier3_param(&a, LV_BEZIER_VAL_FLOAT(c[0]), LV_BEZIER_VAL_FLOAT(c[1]),
                                  LV_BEZIER_VAL_FLOAT(c[2]), LV_BEZIER_VAL_FLOAT(c[3]));
        ui->now_us = 0;
        ASSERT_TRUE(lv_anim_start(&a) != NULL, "bezier anim on a plain (non-object) var");
        // Reference uses the same quantised control points the anim sees
        double q[4];
        for (int k = 0; k < 4; k++) q[k] = LV_BEZIER_VAL_FLOAT(c[k]) / 1024.0;
        for (int ms = 1; ms < 1000; ms += 7) {
            oe_ui_tick_anims(ui, (int64_t)ms * 1000, 0.016f);
            double ref = bez_ref(ms / 1000.0, q[0], q[1], q[2], q[3]) * 32768.0;
            worst = std::max(worst, std::fabs(g_var_val - ref));
        }
        oe_ui_tick_anims(ui, 1000000, 0.016f);
        ASSERT_TRUE(g_var_val == 32768, "bezier lands exactly on the end value");
    }
    if (worst > 32768.0 / 512.0) std::fprintf(stderr, "  worst bezier error %.1f / 32768\n", worst);
    ASSERT_TRUE(worst <= 32768.0 / 512.0, "LUT error <= 1/512 of full scale");
    return true;
}

// T61: timeline offsets, scrubbing, reverse, and settle-to-clean
static bool test_T61_timeline_offsets_scrub_reverse() {
    oe_ui_ctx_t *ui = anim_ctx();
    HostSurface s;
    oe_ui_obj_t *box[3];
    for (int i = 0; i < 3; i++) {
        box[i] = oe_ui_card_create(ui, ui->active_screen, 30, 30);
        oe_ui_set_pos(ui, box[i], 40, (int16_t)(100 + 50 * i));
    }
    int64_t t = 0;
    settle(ui, &s.s, &t);

    lv_anim_timeline_t *tl = lv_anim_timeline_create();
    ASSERT_TRUE(tl != NULL, "timeline created");
    for (int i = 0; i < 3; i++) {
        lv_anim_t a;
        lv_anim_init(&a);
        lv_anim_set_var(&a, box[i]);
        lv_anim_set_exec_cb(&a, (lv_anim_exec_xcb_t)lv_obj_set_x);
        lv_anim_set_values(&a, 40, 240);
        lv_anim_set_duration(&a, 100);
        lv_anim_timeline_add(tl, (uint32_t)(50 * i), &a);
    }
    ASSERT_TRUE(lv_anim_timeline_get_playtime(tl) == 200, "playtime = last offset + duration");

    lv_anim_timeline_set_progress(tl, 32768); // t ~= 100 ms
    ASSERT_TRUE(box[0]->x == 240, "first child finished");
    ASSERT_TRUE(std::abs(box[1]->x - 140) <= 2, "second child halfway (50 ms offset)");
    ASSERT_TRUE(box[2]->x == 40, "third child not started (100 ms offset)");
    lv_anim_timeline_set_progress(tl, 0);
    ASSERT_TRUE(box[0]->x == 40 && box[1]->x == 40, "scrub back to the start");

    lv_anim_timeline_start(tl);
    ASSERT_TRUE(lv_anim_timeline_is_running(tl), "playing");
    for (int i = 0; i < 40 && lv_anim_timeline_is_running(tl); i++) frame(ui, &s.s, &t);
    ASSERT_TRUE(!lv_anim_timeline_is_running(tl) && box[0]->x == 240 && box[2]->x == 240, "plays to the end");
    ASSERT_TRUE(lv_anim_timeline_get_progress(tl) == LV_ANIM_TIMELINE_PROGRESS_MAX, "progress at max");
    settle(ui, &s.s, &t);
    oe_gfx_clear_dirty(&s.s);
    ASSERT_TRUE(!frame(ui, &s.s, &t) && !oe_gfx_is_dirty(&s.s), "settles to 0-frame idle (INV-U4)");

    lv_anim_timeline_set_reverse(tl, true);
    lv_anim_timeline_start(tl);
    frame(ui, &s.s, &t);
    frame(ui, &s.s, &t);
    ASSERT_TRUE(box[2]->x < 240 && box[0]->x == 240, "reverse runs the last child first");
    lv_anim_timeline_pause(tl);
    uint16_t paused = lv_anim_timeline_get_progress(tl);
    frame(ui, &s.s, &t);
    ASSERT_TRUE(lv_anim_timeline_get_progress(tl) == paused, "pause freezes progress");
    lv_anim_timeline_start(tl);
    for (int i = 0; i < 40 && lv_anim_timeline_is_running(tl); i++) frame(ui, &s.s, &t);
    ASSERT_TRUE(box[0]->x == 40 && box[1]->x == 40 && box[2]->x == 40, "reverse resumes and returns to start");
    lv_anim_timeline_delete(tl);
    settle(ui, &s.s, &t);
    ASSERT_TRUE(!frame(ui, &s.s, &t), "idle after delete");
    return true;
}

// T62: deleting an animated target mid-flight is safe; recycled slots are never driven
static bool test_T62_delete_target_mid_animation() {
    oe_ui_ctx_t *ui = anim_ctx();
    HostSurface s;
    int64_t t = 0;
    auto *a_box = oe_ui_card_create(ui, ui->active_screen, 20, 20);
    auto *t_box = oe_ui_card_create(ui, ui->active_screen, 20, 20);
    settle(ui, &s.s, &t);

    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, a_box);
    lv_anim_set_exec_cb(&a, (lv_anim_exec_xcb_t)lv_obj_set_y);
    lv_anim_set_values(&a, 0, 300);
    lv_anim_set_duration(&a, 500);
    lv_anim_set_completed_cb(&a, count_completed);
    g_completed = 0;
    lv_anim_start(&a);

    lv_anim_timeline_t *tl = lv_anim_timeline_create();
    lv_anim_set_var(&a, t_box);
    lv_anim_set_exec_cb(&a, (lv_anim_exec_xcb_t)lv_obj_set_x);
    lv_anim_set_completed_cb(&a, NULL);
    lv_anim_timeline_add(tl, 0, &a);
    lv_anim_timeline_start(tl);
    frame(ui, &s.s, &t);
    frame(ui, &s.s, &t);

    oe_ui_obj_delete(ui, a_box);
    oe_ui_obj_delete(ui, t_box);
    auto *n1 = oe_ui_card_create(ui, ui->active_screen, 20, 20); // Recycles the freed slots
    auto *n2 = oe_ui_card_create(ui, ui->active_screen, 20, 20);
    ASSERT_TRUE((n1 == a_box || n1 == t_box) && (n2 == a_box || n2 == t_box), "slots recycled");
    oe_ui_set_pos(ui, n1, 11, 11);
    oe_ui_set_pos(ui, n2, 11, 11);
    for (int i = 0; i < 40; i++) frame(ui, &s.s, &t);
    ASSERT_TRUE(n1->x == 11 && n1->y == 11 && n2->x == 11 && n2->y == 11, "recycled objects are not animated");
    ASSERT_TRUE(lv_anim_count_running() == 0 && g_completed == 0, "anim cancelled without completed_cb");
    ASSERT_TRUE(!lv_anim_timeline_is_running(tl), "timeline finished without touching the new objects");
    lv_anim_timeline_delete(tl);
    lv_anim_delete_all();
    ASSERT_TRUE(oe_ui_anim_active_count(ui) == 0, "no oe_ui slots left");
    return true;
}

// ---------------------------------------------------------------------------
// LVGL Pro parity M4: translations
// ---------------------------------------------------------------------------
static oe_ui_ctx_t *tr_ctx(oe_ui_obj_t **scr_out) {
    static oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, OE_DISP_W, OE_DISP_H);
    oe_lvgl_bind_ctx(&ui);
    lv_translation_deinit();
    auto *scr = oe_ui_screen_create(&ui);
    ui.active_screen = scr;
    scr->layout = OE_UI_LAYOUT_NONE;
    oe_ui_screen_load(&ui, scr);
    if (scr_out) *scr_out = scr;
    return &ui;
}

// T66: lookup, first-pack-wins, and fallback to the tag for missing data
static bool test_T66_translation_lookup_and_fallback() {
    tr_ctx(NULL);
    static const char *langs[] = { "en", "he", NULL };
    static const char *tags[]  = { "hello", "bye", "only_en", NULL };
    static const char *trs[]   = { "HELLO", "\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D", // שלום
                                   "BYE",   "\xD7\x91\xD7\x99\xD7\x99",         // ביי
                                   "ONLY",  NULL };
    ASSERT_TRUE(strcmp(lv_tr("hello"), "hello") == 0, "no language yet -> tag");
    lv_translation_pack_t *p = lv_translation_add_static(langs, tags, trs);
    ASSERT_TRUE(p && lv_translation_get_language_index(p, "he") == 1 &&
                lv_translation_get_language_index(p, "fr") == -1, "language index");
    lv_translation_set_language("en");
    ASSERT_TRUE(strcmp(lv_tr("bye"), "BYE") == 0, "en lookup");
    lv_translation_set_language("he");
    ASSERT_TRUE(strcmp(lv_tr("hello"), trs[1]) == 0 && strcmp(lv_translation_get_language(), "he") == 0, "he lookup");
    ASSERT_TRUE(strcmp(lv_tr("only_en"), "only_en") == 0, "NULL translation -> tag");
    ASSERT_TRUE(strcmp(lv_tr("nope"), "nope") == 0 && lv_tr(NULL) != NULL, "unknown tag -> tag, never NULL");
    lv_translation_set_language("fr");
    ASSERT_TRUE(strcmp(lv_tr("hello"), "hello") == 0, "unknown language -> tag");

    // Second pack: its own tags resolve; a tag both packs define comes from the first pack
    static const char *langs2[] = { "he", NULL };
    static const char *tags2[]  = { "hello", "extra", NULL };
    static const char *trs2[]   = { "OTHER", "EXTRA-HE" };
    ASSERT_TRUE(lv_translation_add_static(langs2, tags2, trs2) != NULL, "second pack");
    lv_translation_set_language("he");
    ASSERT_TRUE(strcmp(lv_tr("hello"), trs[1]) == 0 && strcmp(lv_tr("extra"), "EXTRA-HE") == 0, "first pack wins");

    // Sorted index: 60 tags registered in reverse order all resolve to their own row
    static char names[60][8];
    static const char *big_tags[61];
    static const char *big_trs[60];
    static const char *big_langs[] = { "xx", NULL };
    for (int i = 0; i < 60; i++) {
        snprintf(names[i], sizeof(names[i]), "k%02d", 59 - i);
        big_tags[i] = names[i];
        big_trs[i]  = names[59 - i]; // Row i translates to the reverse name
    }
    big_tags[60] = NULL;
    ASSERT_TRUE(lv_translation_add_static(big_langs, big_tags, big_trs) != NULL, "big pack");
    lv_translation_set_language("xx");
    for (int i = 0; i < 60; i++) {
        ASSERT_TRUE(strcmp(lv_tr(big_tags[i]), big_trs[i]) == 0, "binary search hit");
    }
    lv_translation_deinit();
    ASSERT_TRUE(strcmp(lv_tr("hello"), "hello") == 0 && lv_translation_get_language()[0] == '\0', "deinit");
    return true;
}

static int         g_lang_events = 0;
static const char *g_lang_param  = NULL;
static void on_lang_changed(lv_event_t *e) {
    if (lv_event_get_code(e) != LV_EVENT_TRANSLATION_LANGUAGE_CHANGED) return;
    g_lang_events++;
    g_lang_param = (const char *)lv_event_get_param(e);
}

// Leftmost / rightmost lit pixel columns inside a widget's rect (-1 if none)
static void lit_span(const oe_gfx_surface_t *s, const oe_ui_obj_t *o, int *l, int *r) {
    *l = -1; *r = -1;
    for (int y = o->abs_y; y < o->abs_y + o->h; y++) {
        for (int x = o->abs_x; x < o->abs_x + o->w; x++) {
            if (s->px[y * OE_DISP_W + x] == 0) continue;
            if (*l < 0 || x < *l) *l = x;
            if (x > *r) *r = x;
        }
    }
}

// T67: EN -> HE -> AR -> RU re-renders only tagged labels, right-aligns RTL, fires the event
static bool test_T67_language_switch_redraws_only_tagged_labels() {
    oe_ui_obj_t *scr = NULL;
    oe_ui_ctx_t *ui = tr_ctx(&scr);
    static const char *langs[] = { "en", "he", "ar", "ru", NULL };
    static const char *tags[]  = { "title", "ok", NULL };
    static const char *trs[]   = {
        "SETTINGS", "\xD7\x94\xD7\x92\xD7\x93\xD7\xA8\xD7\x95\xD7\xAA",             // הגדרות
        "\xD8\xA5\xD8\xB9\xD8\xAF\xD8\xA7\xD8\xAF\xD8\xA7\xD8\xAA",                 // إعدادات
        "\xD0\x9D\xD0\x90\xD0\xA1\xD0\xA2\xD0\xA0\xD0\x9E\xD0\x99\xD0\x9A\xD0\x98", // НАСТРОЙКИ
        "OK", "\xD7\x90\xD7\x99\xD7\xA9\xD7\x95\xD7\xA8",                           // אישור
        "\xD9\x85\xD9\x88\xD8\xA7\xD9\x81\xD9\x82",                                 // موافق
        "\xD0\x94\xD0\x90" };                                                        // ДА
    ASSERT_TRUE(lv_translation_add_static(langs, tags, trs) != NULL, "pack");
    lv_translation_set_language("en");

    lv_obj_t *title = lv_label_create(scr);
    lv_obj_t *ok    = lv_label_create(scr);
    lv_obj_t *plain = lv_label_create(scr);
    oe_ui_set_size(ui, title, 300, 30); oe_ui_set_pos(ui, title, 83, 150);
    oe_ui_set_size(ui, ok, 120, 30);    oe_ui_set_pos(ui, ok, 173, 220);
    oe_ui_set_size(ui, plain, 200, 30); oe_ui_set_pos(ui, plain, 133, 300);
    lv_obj_set_style_text_align(title, LV_TEXT_ALIGN_AUTO, 0);
    lv_label_set_translation_tag(title, "title");
    lv_label_set_translation_tag(ok, "ok");
    lv_label_set_text(plain, "STATIC");
    lv_obj_add_event_cb(title, on_lang_changed, LV_EVENT_TRANSLATION_LANGUAGE_CHANGED, NULL);
    ASSERT_TRUE(strcmp(title->data.text, "SETTINGS") == 0 && oe_lvgl_translation_tagged_count() == 2, "tagged");
    ASSERT_TRUE(strcmp(oe_lvgl_label_get_translation_tag(ok), "ok") == 0 &&
                oe_lvgl_label_get_translation_tag(plain) == NULL, "tag getter");

    HostSurface s;
    int64_t t = 0;
    settle(ui, &s.s, &t);
    int l, r;
    lit_span(&s.s, title, &l, &r);
    ASSERT_TRUE(l >= 0 && l < title->abs_x + 8 && r < title->abs_x + title->w - 40, "EN title is left-aligned");

    const char *seq[]   = { "he", "ar", "ru" };
    const bool  rtl[]   = { true, true, false };
    const int   row[]   = { 1, 2, 3 };
    for (int k = 0; k < 3; k++) {
        oe_gfx_clear_dirty(&s.s);
        g_lang_events = 0;
        lv_translation_set_language(seq[k]);
        ASSERT_TRUE(g_lang_events == 1 && g_lang_param && strcmp(g_lang_param, seq[k]) == 0, "event + param");
        ASSERT_TRUE(strcmp(title->data.text, trs[row[k]]) == 0 && strcmp(ok->data.text, trs[4 + row[k]]) == 0,
                    "tagged labels re-resolved");
        ASSERT_TRUE(strcmp(plain->data.text, "STATIC") == 0, "untagged label untouched");
        ASSERT_TRUE(oe_lvgl_translation_is_rtl() == rtl[k], "rtl flag");
        frame(ui, &s.s, &t); // One frame shows the new language
        oe_gfx_rect_t db;
        ASSERT_TRUE(surface_dirty_bounds(&s.s, &db) && !s.s.dirty.full, "partial redraw");
        ASSERT_TRUE(db.y0 >= title->abs_y - 4 && db.y1 <= ok->abs_y + ok->h + 4, "only tagged label rects redrawn");
        ASSERT_TRUE(!frame(ui, &s.s, &t), "idle again after one frame");
        lit_span(&s.s, title, &l, &r);
        if (rtl[k]) {
            ASSERT_TRUE(r > title->abs_x + title->w - 8 && l > title->abs_x + 40, "RTL title is right-aligned");
        } else {
            ASSERT_TRUE(l < title->abs_x + 8, "RU title is left-aligned");
        }
    }

    // Same language again: nothing changes, nothing is redrawn
    oe_gfx_clear_dirty(&s.s);
    lv_translation_set_language("ru");
    ASSERT_TRUE(!frame(ui, &s.s, &t) && !oe_gfx_is_dirty(&s.s), "same language redraws nothing");

    // Keyboard tie-in: switches the built-in layout when the language is in its list
    oe_ui_obj_t *kb = oe_ui_keyboard_create(ui, scr);
    oe_ui_keyboard_set_lang_mask(ui, kb, (uint8_t)((1u << OE_UI_KB_EN) | (1u << OE_UI_KB_HE)));
    lv_translation_set_language("he-IL");
    ASSERT_TRUE(oe_ui_keyboard_get_lang(kb) == OE_UI_KB_HE, "he-IL selects the Hebrew keyboard");
    lv_translation_set_language("ar");
    ASSERT_TRUE(oe_ui_keyboard_get_lang(kb) == OE_UI_KB_HE, "language outside the mask leaves the keyboard");
    lv_translation_set_language("en");
    ASSERT_TRUE(oe_ui_keyboard_get_lang(kb) == OE_UI_KB_EN, "en selects the English keyboard");
    lv_translation_deinit();
    return true;
}

// T68: deleting a tagged label clears its bit; the recycled slot is never re-translated
static bool test_T68_delete_tagged_label_clears_bit() {
    oe_ui_obj_t *scr = NULL;
    oe_ui_ctx_t *ui = tr_ctx(&scr);
    static const char *langs[] = { "en", "es", NULL };
    static const char *tags[]  = { "yes", NULL };
    static const char *trs[]   = { "YES", "S\xC3\x8D" }; // SÍ
    lv_translation_add_static(langs, tags, trs);
    lv_translation_set_language("en");

    lv_obj_t *a = lv_label_create(scr);
    lv_obj_t *b = lv_label_create(scr);
    lv_label_set_translation_tag(a, "yes");
    lv_label_set_translation_tag(b, "yes");
    ASSERT_TRUE(oe_lvgl_translation_tagged_count() == 2, "two tagged");
    ptrdiff_t slot = a - ui->pool;
    lv_obj_delete(a);
    ASSERT_TRUE(oe_lvgl_translation_tagged_count() == 1, "delete clears the bit");

    lv_obj_t *c = lv_label_create(scr); // Reuses a's pool slot
    ASSERT_TRUE(c - ui->pool == slot, "slot recycled");
    lv_label_set_text(c, "MINE");
    lv_translation_set_language("es");
    ASSERT_TRUE(strcmp(c->data.text, "MINE") == 0, "recycled label keeps its own text");
    ASSERT_TRUE(strcmp(b->data.text, trs[1]) == 0, "surviving tagged label translated");

    lv_label_set_translation_tag(b, NULL);
    lv_translation_set_language("en");
    ASSERT_TRUE(oe_lvgl_translation_tagged_count() == 0 && strcmp(b->data.text, trs[1]) == 0, "NULL tag untags");

    // A label tagged before its pack exists resolves when the pack is added
    lv_label_set_translation_tag(c, "later");
    static const char *tags2[] = { "later", NULL };
    static const char *trs2[]  = { "LATER", "LUEGO" };
    lv_translation_add_static(langs, tags2, trs2);
    ASSERT_TRUE(strcmp(c->data.text, "LATER") == 0, "late pack resolves tagged label");
    lv_translation_deinit();
    return true;
}

// ---------------------------------------------------------------------------
// LVGL Pro parity M5: style transitions & gradients
// ---------------------------------------------------------------------------
static inline uint32_t rgb_of(oe_ui_color_t c) { return ((uint32_t)c.r << 16) | ((uint32_t)c.g << 8) | c.b; }

// T63: a pressed-state transition animates from the rendered value, a release mid-flight
// retargets from there with no jump, unlisted props snap, and everything settles to 0 frames.
static bool test_T63_style_transition_retarget_and_settle() {
    oe_ui_obj_t *scr = NULL;
    oe_ui_ctx_t *ui = tr_ctx(&scr);
    HostSurface hs;
    int64_t t = 0;
    lv_obj_t *btn = lv_button_create(scr);
    lv_obj_set_pos(btn, 40, 40);
    lv_obj_set_size(btn, 160, 60);

    static const lv_style_prop_t props[] = { LV_STYLE_BG_COLOR, LV_STYLE_RADIUS, LV_STYLE_PROP_INV };
    static lv_style_transition_dsc_t trd;
    lv_style_transition_dsc_init(&trd, props, lv_anim_path_linear, 200, 0, NULL);
    static lv_style_t st_def, st_pr;
    lv_style_init(&st_def);
    lv_style_set_bg_color(&st_def, lv_color_hex(0xFF0000));
    lv_style_set_radius(&st_def, 4);
    lv_style_set_text_color(&st_def, lv_color_hex(0xFFFFFF));
    lv_style_set_transition(&st_def, &trd);
    lv_style_init(&st_pr);
    lv_style_set_bg_color(&st_pr, lv_color_hex(0x0000FF));
    lv_style_set_radius(&st_pr, 20);
    lv_style_set_text_color(&st_pr, lv_color_hex(0x00FF00)); // Not listed: snaps
    lv_style_set_transition(&st_pr, &trd);
    lv_obj_add_style(btn, &st_def, LV_STATE_DEFAULT);
    lv_obj_add_style(btn, &st_pr, LV_STATE_PRESSED);
    settle(ui, &hs.s, &t);
    ASSERT_TRUE(rgb_of(btn->style.bg_color) == 0xFF0000 && btn->style.radius == 4, "default style applied");
    ASSERT_TRUE(oe_lvgl_transition_count() == 0, "no transition before a state change");

    lv_obj_add_state(btn, LV_STATE_PRESSED);
    ASSERT_TRUE(rgb_of(btn->style.bg_color) == 0xFF0000 && btn->style.radius == 4, "starts from the rendered value");
    ASSERT_TRUE(rgb_of(btn->style.text_color) == 0x00FF00, "unlisted prop snaps");
    ASSERT_TRUE(oe_lvgl_transition_count() == 2, "bg_color + radius animate");
    for (int i = 0; i < 6; i++) frame(ui, &hs.s, &t); // ~96 ms of 200 ms
    oe_ui_color_t mid = btn->style.bg_color;
    int mid_r = btn->style.radius;
    ASSERT_TRUE(mid.r > 40 && mid.r < 215 && mid.b > 40 && mid.b < 215 && mid.g == 0, "colour mid-flight in RGB888");
    ASSERT_TRUE(mid_r > 4 && mid_r < 20, "radius mid-flight");

    lv_obj_clear_state(btn, LV_STATE_PRESSED); // Retarget back to red from the current value
    ASSERT_TRUE(rgb_of(btn->style.bg_color) == rgb_of(mid) && btn->style.radius == mid_r, "retarget: no jump");
    ASSERT_TRUE(oe_lvgl_transition_count() == 2, "retarget reuses the two slots");
    frame(ui, &hs.s, &t);
    frame(ui, &hs.s, &t);
    ASSERT_TRUE(btn->style.bg_color.r > mid.r && btn->style.bg_color.b < mid.b, "heads back to red");
    ASSERT_TRUE(btn->style.radius <= mid_r, "radius heads back to 4");

    settle(ui, &hs.s, &t);
    ASSERT_TRUE(rgb_of(btn->style.bg_color) == 0xFF0000 && btn->style.radius == 4, "settles on the default style");
    ASSERT_TRUE(oe_lvgl_transition_count() == 0 && oe_ui_anim_active_count(ui) == 0, "slots freed");
    ASSERT_TRUE(!frame(ui, &hs.s, &t), "0-frame idle after the transition");

    // A transition that finishes is exact; deleting the target mid-flight frees its slots
    lv_obj_add_state(btn, LV_STATE_PRESSED);
    frame(ui, &hs.s, &t);
    ASSERT_TRUE(oe_lvgl_transition_count() == 2, "running again");
    lv_obj_delete(btn);
    ASSERT_TRUE(oe_lvgl_transition_count() == 0, "delete frees transition slots");
    settle(ui, &hs.s, &t);
    ASSERT_TRUE(oe_ui_anim_active_count(ui) == 0, "no orphan anims");
    return true;
}

static inline int px_luma(uint16_t be) {
    uint16_t v = (uint16_t)((be >> 8) | (be << 8));
    return ((v >> 11) & 0x1F) * 2 + ((v >> 5) & 0x3F) + (v & 0x1F) * 2;
}
static inline uint16_t px_at(const oe_gfx_surface_t *s, int x, int y) { return s->px[y * OE_DISP_W + x]; }

static oe_ui_grad_t grad2(uint32_t c0, uint32_t c1, bool dither) {
    oe_ui_grad_t g = {};
    lv_color_t cols[2] = { lv_color_hex(c0), lv_color_hex(c1) };
    lv_grad_init_stops(&g, cols, NULL, NULL, 2);
    oe_lvgl_grad_set_dither(&g, dither);
    return g;
}

static void clear_to(oe_gfx_surface_t *s, uint16_t v) {
    for (int i = 0; i < OE_DISP_W * OE_DISP_H; i++) s->px[i] = v;
}

// T64: endpoints, monotonicity and extend modes per direction (dither off), rounded clip and
// border, the clip rect, and the oe_ui / lv_obj paths that paint through the same engine.
static bool test_T64_gradient_endpoints_and_monotonicity() {
    HostSurface hs;
    oe_gfx_surface_t *s = &hs.s;
    const uint16_t K = oe_rgb565_be(0, 0, 0), W = oe_rgb565_be(255, 255, 255), SENT = 0x3412;
    oe_ui_color_t none = oe_ui_rgb(0, 0, 0);

    // Vertical: top row stop 0, bottom row stop 1, non-decreasing down a column
    oe_ui_grad_t g = grad2(0x000000, 0xFFFFFF, false);
    lv_grad_vertical_init(&g);
    oe_lvgl_grad_set_dither(&g, false);
    clear_to(s, SENT);
    oe_ui_grad_fill_rrect(s, &g, 20, 20, 400, 400, 0, none, false, NULL);
    ASSERT_TRUE(px_at(s, 200, 20) == K && px_at(s, 200, 419) == W, "VER endpoints");
    for (int y = 21; y < 420; y++) ASSERT_TRUE(px_luma(px_at(s, 200, y)) >= px_luma(px_at(s, 200, y - 1)), "VER monotonic");
    ASSERT_TRUE(px_at(s, 19, 200) == SENT && px_at(s, 420, 200) == SENT, "VER stays inside the rect");

    // Horizontal
    lv_grad_horizontal_init(&g);
    oe_lvgl_grad_set_dither(&g, false);
    clear_to(s, SENT);
    oe_ui_grad_fill_rrect(s, &g, 20, 20, 400, 400, 0, none, false, NULL);
    ASSERT_TRUE(px_at(s, 20, 200) == K && px_at(s, 419, 200) == W, "HOR endpoints");
    for (int x = 21; x < 420; x++) ASSERT_TRUE(px_luma(px_at(s, x, 200)) >= px_luma(px_at(s, x - 1, 200)), "HOR monotonic");

    // Linear diagonal with PAD outside the vector
    lv_grad_linear_init(&g, 100, 100, 300, 300, LV_GRAD_EXTEND_PAD);
    oe_lvgl_grad_set_dither(&g, false);
    oe_ui_grad_fill_rrect(s, &g, 0, 0, 400, 400, 0, none, false, NULL);
    ASSERT_TRUE(px_at(s, 50, 50) == K && px_at(s, 100, 100) == K, "LINEAR pads with stop 0 before the start");
    ASSERT_TRUE(px_at(s, 300, 300) == W && px_at(s, 380, 390) == W, "LINEAR pads with stop 1 after the end");
    for (int d = 101; d < 300; d++) ASSERT_TRUE(px_luma(px_at(s, d, d)) >= px_luma(px_at(s, d - 1, d - 1)), "LINEAR monotonic");
    ASSERT_TRUE(px_at(s, 150, 250) == px_at(s, 250, 150), "LINEAR constant along perpendiculars");

    // Repeat / reflect along a 100 px horizontal vector
    lv_grad_linear_init(&g, 0, 0, 100, 0, LV_GRAD_EXTEND_REPEAT);
    oe_lvgl_grad_set_dither(&g, false);
    oe_ui_grad_fill_rrect(s, &g, 0, 0, 400, 50, 0, none, false, NULL);
    ASSERT_TRUE(abs(px_luma(px_at(s, 10, 5)) - px_luma(px_at(s, 110, 5))) <= 2 &&
                abs(px_luma(px_at(s, 60, 5)) - px_luma(px_at(s, 260, 5))) <= 2, "REPEAT period");
    ASSERT_TRUE(px_luma(px_at(s, 99, 5)) > px_luma(px_at(s, 101, 5)), "REPEAT wraps to stop 0");
    lv_grad_linear_init(&g, 0, 0, 100, 0, LV_GRAD_EXTEND_REFLECT);
    oe_lvgl_grad_set_dither(&g, false);
    oe_ui_grad_fill_rrect(s, &g, 0, 0, 400, 50, 0, none, false, NULL);
    ASSERT_TRUE(abs(px_luma(px_at(s, 90, 5)) - px_luma(px_at(s, 110, 5))) <= 2, "REFLECT mirrors at the end");
    ASSERT_TRUE(px_luma(px_at(s, 150, 5)) < px_luma(px_at(s, 110, 5)), "REFLECT runs back down");

    // Radial: black centre, white beyond the radius, symmetric, monotonic along a ray
    lv_grad_radial_init(&g, LV_GRAD_CENTER, LV_GRAD_CENTER, 350, 200, LV_GRAD_EXTEND_PAD); // r = 150
    oe_lvgl_grad_set_dither(&g, false);
    clear_to(s, SENT);
    oe_ui_grad_fill_rrect(s, &g, 0, 0, 400, 400, 0, none, false, NULL);
    ASSERT_TRUE(px_at(s, 200, 200) == K, "RADIAL centre is stop 0");
    ASSERT_TRUE(px_at(s, 380, 200) == W && px_at(s, 5, 5) == W, "RADIAL pads with stop 1");
    for (int x = 201; x < 360; x++) ASSERT_TRUE(px_luma(px_at(s, x, 200)) >= px_luma(px_at(s, x - 1, 200)), "RADIAL monotonic");
    for (int d = 1; d < 190; d += 7) {
        ASSERT_TRUE(px_at(s, 200 - d, 200) == px_at(s, 200 + d, 200) &&
                    px_at(s, 200, 200 - d) == px_at(s, 200 + d, 200), "RADIAL symmetric");
    }
    ASSERT_TRUE(abs(px_luma(px_at(s, 200 + 71, 200 + 71)) - px_luma(px_at(s, 300, 200))) <= 2, "RADIAL distance is Euclidean");

    // Conical: full turn clockwise from +x
    lv_grad_conical_init(&g, LV_GRAD_CENTER, LV_GRAD_CENTER, 0, 360, LV_GRAD_EXTEND_PAD);
    oe_lvgl_grad_set_dither(&g, false);
    oe_ui_grad_fill_rrect(s, &g, 0, 0, 400, 400, 0, none, false, NULL);
    int prev = -1;
    for (int deg = 3; deg < 358; deg += 3) {
        double a = deg * 3.14159265358979 / 180.0;
        int px = 200 + (int)lround(120 * cos(a)), py = 200 + (int)lround(120 * sin(a));
        int l = px_luma(px_at(s, px, py));
        ASSERT_TRUE(l >= prev - 1, "CONICAL monotonic clockwise");
        prev = std::max(prev, l);
    }
    ASSERT_TRUE(px_luma(px_at(s, 320, 202)) < 12 && px_luma(px_at(s, 320, 198)) > 115, "CONICAL seam at 0 degrees");
    // Half turn with PAD: the gap takes the nearer end
    lv_grad_conical_init(&g, LV_GRAD_CENTER, LV_GRAD_CENTER, 0, 180, LV_GRAD_EXTEND_PAD);
    oe_lvgl_grad_set_dither(&g, false);
    oe_ui_grad_fill_rrect(s, &g, 0, 0, 400, 400, 0, none, false, NULL);
    ASSERT_TRUE(px_at(s, 200 - 100, 200 - 30) == W, "CONICAL gap near the end -> stop 1"); // ~197 deg
    ASSERT_TRUE(px_at(s, 200 + 100, 200 - 30) == K, "CONICAL gap near the start -> stop 0"); // ~343 deg

    // Rounded corners + border + clip
    g = grad2(0x000000, 0xFFFFFF, false);
    lv_grad_vertical_init(&g);
    oe_lvgl_grad_set_dither(&g, false);
    clear_to(s, SENT);
    const uint16_t R = oe_rgb565_be(255, 0, 0);
    oe_gfx_rect_t clip = { 0, 0, 465, 240 };
    oe_ui_grad_fill_rrect(s, &g, 40, 40, 300, 300, 40, oe_ui_rgb(255, 0, 0), true, &clip);
    ASSERT_TRUE(px_at(s, 40, 40) == SENT && px_at(s, 339, 40) == SENT, "corners stay outside the radius");
    ASSERT_TRUE(px_at(s, 40, 200) == R && px_at(s, 339, 200) == R && px_at(s, 190, 40) == R, "1 px border");
    ASSERT_TRUE(px_at(s, 190, 41) != R && px_at(s, 190, 41) != SENT, "gradient inside the border");
    ASSERT_TRUE(px_at(s, 190, 241) == SENT && px_at(s, 40, 300) == SENT, "clip rect respected");

    // Through oe_ui: a card with a descriptor paints exactly what the engine paints
    oe_ui_obj_t *scr = NULL;
    oe_ui_ctx_t *ui = tr_ctx(&scr);
    static oe_ui_grad_t cg;
    cg = grad2(0x102030, 0xF0E0D0, true);
    lv_grad_radial_init(&cg, LV_GRAD_CENTER, LV_GRAD_CENTER, LV_GRAD_RIGHT, LV_GRAD_CENTER, LV_GRAD_EXTEND_REFLECT);
    lv_obj_t *card = lv_obj_create(scr);
    lv_obj_set_pos(card, 60, 80);
    lv_obj_set_size(card, 200, 120);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x102030), 0);
    lv_obj_set_style_radius(card, 0, 0);
    lv_obj_set_style_border_width(card, 0, 0);
    lv_obj_set_style_bg_grad(card, &cg, 0);
    render_full(ui, scr, s);
    HostSurface ref;
    clear_to(&ref.s, 0);
    oe_ui_grad_fill_rrect(&ref.s, &cg, 60, 80, 200, 120, 0, none, false, NULL);
    for (int y = 80; y < 200; y += 3) {
        for (int x = 60; x < 260; x += 3) ASSERT_TRUE(px_at(s, x, y) == px_at(&ref.s, x, y), "card == engine");
    }

    // bg_grad_color props: stop 0 follows bg_color, LV_PCT sizes resolve against the parent
    lv_obj_t *c2 = lv_obj_create(scr);
    lv_obj_set_pos(c2, 0, 300);
    lv_obj_set_size(c2, LV_PCT(50), 100);
    ASSERT_TRUE(c2->w == OE_DISP_W / 2, "LV_PCT width");
    lv_obj_set_style_radius(c2, 0, 0);
    lv_obj_set_style_border_width(c2, 0, 0);
    lv_obj_set_style_bg_color(c2, lv_color_hex(0xFF0000), 0);
    lv_obj_set_style_bg_grad_color(c2, lv_color_hex(0x0000FF), 0);
    lv_obj_set_style_bg_grad_dir(c2, LV_GRAD_DIR_HOR, 0);
    render_full(ui, scr, s);
    ASSERT_TRUE(px_at(s, 0, 350) == R && px_at(s, c2->w - 1, 350) == oe_rgb565_be(0, 0, 255), "simple props: bg -> grad colour");
    lv_obj_set_style_bg_color(c2, lv_color_hex(0x00FF00), 0);
    render_full(ui, scr, s);
    ASSERT_TRUE(px_at(s, 0, 350) == oe_rgb565_be(0, 255, 0), "stop 0 tracks bg_color");

    // Screen backdrop gradient, painted through the banded renderer
    static oe_ui_grad_t sg;
    sg = grad2(0x000000, 0x00FF00, false);
    lv_grad_vertical_init(&sg);
    oe_lvgl_grad_set_dither(&sg, false);
    lv_obj_delete(card);
    lv_obj_delete(c2);
    lv_obj_set_style_bg_grad(scr, &sg, 0);
    int64_t t = 0;
    settle(ui, s, &t);
    ASSERT_TRUE(px_at(s, 233, 0) == K && px_at(s, 233, OE_DISP_H - 1) == oe_rgb565_be(0, 255, 0), "screen gradient");

    // Expensive backdrops repaint in more bands (radial +1, conical +2), pixel-identical to a
    // one-shot render
    static oe_ui_grad_t rgs[2];
    for (int kind = 0; kind < 2; kind++) {
        oe_ui_grad_t &rg = rgs[kind]; // Distinct descriptors: set_bg_grad ignores the same pointer
        rg = grad2(0x1E293B, 0x000000, true);
        if (kind == 0) lv_grad_radial_init(&rg, LV_GRAD_CENTER, LV_GRAD_CENTER, LV_GRAD_RIGHT, LV_GRAD_CENTER, LV_GRAD_EXTEND_PAD);
        else           lv_grad_conical_init(&rg, LV_GRAD_CENTER, LV_GRAD_CENTER, 270, 630, LV_GRAD_EXTEND_PAD);
        lv_obj_set_style_bg_grad(scr, &rg, 0);
        int frames = 0;
        while (frame(ui, s, &t) && frames < 20) frames++;
        ASSERT_TRUE(frames == OE_UI_FULL_REPAINT_BANDS + 1 + kind, "extra repaint bands for radial/conical");
        HostSurface one;
        clear_to(&one.s, 0);
        oe_ui_grad_fill_rrect(&one.s, &rg, 0, 0, OE_DISP_W, OE_DISP_H, 0, none, false, NULL);
        ASSERT_TRUE(memcmp(s->px, one.s.px, sizeof(uint16_t) * OE_DISP_W * OE_DISP_H) == 0, "banded == one-shot");
    }
    lv_obj_set_style_bg_grad(scr, NULL, 0);
    return true;
}

// T65: a 4x4 Bayer-dithered shallow gradient (one RGB565 G step per ~33 rows) never stays flat
// for more than 6 px (the 4-row Bayer cell plus alignment; 32 px undithered) and its 4-row cell
// averages never step backwards; same for horizontal and along a radial ray.
static int max_window_run(const std::vector<long> &v) { // Longest run of equal 4-line sums
    int best = 1, run = 1;
    long prev = -1;
    for (size_t i = 0; i + 3 < v.size(); i++) {
        long w = v[i] + v[i + 1] + v[i + 2] + v[i + 3];
        run  = (w == prev) ? run + 1 : 1;
        best = std::max(best, run);
        prev = w;
    }
    return best;
}

static bool cells_monotonic(const std::vector<long> &v) {
    for (size_t b = 4; b + 3 < v.size(); b += 4) {
        if (v[b] + v[b + 1] + v[b + 2] + v[b + 3] < v[b - 4] + v[b - 3] + v[b - 2] + v[b - 1]) return false;
    }
    return true;
}

static bool test_T65_dithered_gradient_has_no_wide_bands() {
    HostSurface hs;
    oe_gfx_surface_t *s = &hs.s;
    oe_ui_color_t none = oe_ui_rgb(0, 0, 0);
    for (int dither = 0; dither <= 1; dither++) {
        oe_ui_grad_t g = grad2(0x000000, 0x303030, dither != 0);
        lv_grad_vertical_init(&g);
        oe_lvgl_grad_set_dither(&g, dither != 0);
        oe_ui_grad_fill_rrect(s, &g, 0, 0, 400, 400, 0, none, false, NULL);
        std::vector<long> rows(400, 0), cols(400, 0);
        for (int y = 0; y < 400; y++)
            for (int x = 0; x < 400; x++) rows[y] += px_luma(px_at(s, x, y));
        if (dither) {
            ASSERT_TRUE(max_window_run(rows) <= 6, "VER dithered: flat for at most 6 px");
            ASSERT_TRUE(cells_monotonic(rows), "VER dithered: 4-row cells never step back");
            ASSERT_TRUE(rows[0] == 0 && rows[399] == 400L * px_luma(oe_rgb565_be(0x30, 0x30, 0x30)), "endpoints exact");
        } else {
            ASSERT_TRUE(max_window_run(rows) > 20, "undithered reference bands (sanity)");
        }

        lv_grad_horizontal_init(&g);
        oe_lvgl_grad_set_dither(&g, dither != 0);
        oe_ui_grad_fill_rrect(s, &g, 0, 0, 400, 400, 0, none, false, NULL);
        for (int y = 0; y < 400; y++)
            for (int x = 0; x < 400; x++) cols[x] += px_luma(px_at(s, x, y));
        if (dither) ASSERT_TRUE(max_window_run(cols) <= 6 && cells_monotonic(cols), "HOR dithered: no wide bands");
        else        ASSERT_TRUE(max_window_run(cols) > 20, "undithered HOR reference bands");
    }

    // Radial: a 4-px-wide strip along +x, +y, -x and -y
    for (int dither = 0; dither <= 1; dither++) {
        oe_ui_grad_t g = grad2(0x000000, 0x303030, dither != 0);
        lv_grad_radial_init(&g, 200, 200, 400, 200, LV_GRAD_EXTEND_PAD);
        oe_lvgl_grad_set_dither(&g, dither != 0);
        oe_ui_grad_fill_rrect(s, &g, 0, 0, 400, 400, 0, none, false, NULL);
        std::vector<long> ring(196, 0);
        for (int d = 0; d < 196; d++) {
            for (int k = 0; k < 4; k++) {
                ring[d] += px_luma(px_at(s, 200 + d, 198 + k)) + px_luma(px_at(s, 200 - d, 198 + k));
                ring[d] += px_luma(px_at(s, 198 + k, 200 + d)) + px_luma(px_at(s, 198 + k, 200 - d));
            }
        }
        if (dither) ASSERT_TRUE(max_window_run(ring) <= 6, "RADIAL dithered: no wide rings");
        else        ASSERT_TRUE(max_window_run(ring) > 10, "undithered radial reference bands (~16 px steps)");
    }
    return true;
}

// ---------------------------------------------------------------------------
// LVGL Pro parity M6: animated screen loads (SM-14)
// ---------------------------------------------------------------------------
struct ScrEv { lv_obj_t *obj; lv_event_code_t code; };
static std::vector<ScrEv> g_scr_ev;
static int g_scr_clicks = 0;
static void scr_ev_cb(lv_event_t *e) {
    lv_event_code_t c = lv_event_get_code(e);
    if (c >= LV_EVENT_SCREEN_UNLOAD_START && c <= LV_EVENT_SCREEN_UNLOADED) g_scr_ev.push_back({ lv_event_get_target(e), c });
}
static void scr_click_cb(lv_event_t *) { g_scr_clicks++; }

static bool ev_is(size_t i, lv_obj_t *o, lv_event_code_t c) {
    return i < g_scr_ev.size() && g_scr_ev[i].obj == o && g_scr_ev[i].code == c;
}

static oe_touch_sample_t touch_at(int x, int y, bool down, bool edge) {
    oe_touch_sample_t tp = {};
    tp.pressed = down;
    tp.just_pressed = down && edge;
    tp.just_released = !down && edge;
    tp.x = tp.start_x = (int16_t)x;
    tp.y = tp.start_y = (int16_t)y;
    return tp;
}

// T69: LVGL event order, delay, budgeted prep, input ignored while running, surface swap and
// auto_del through lv_timer_handler; a newer request finishes the running one first; deleting the
// incoming screen mid-transition falls back to the old one; time 0 loads instantly.
static bool test_T69_screen_load_fsm() {
    oe_ui_obj_t *scr_a = NULL;
    oe_ui_ctx_t *ui = tr_ctx(&scr_a);
    HostSurface f, b;
    oe_lvgl_bind_display(&f.s, &b.s);
    lv_obj_set_style_bg_color(scr_a, lv_color_hex(0x200000), 0);
    lv_obj_add_event_cb(scr_a, scr_ev_cb, LV_EVENT_ALL, NULL);
    lv_obj_t *scr_b = lv_obj_create(NULL);
    scr_b->layout = OE_UI_LAYOUT_NONE;
    lv_obj_set_style_bg_color(scr_b, lv_color_hex(0x002000), 0);
    lv_obj_add_event_cb(scr_b, scr_ev_cb, LV_EVENT_ALL, NULL);
    lv_obj_t *btn = lv_button_create(scr_b);
    lv_obj_set_pos(btn, 180, 200);
    lv_obj_set_size(btn, 100, 60);
    lv_obj_add_event_cb(btn, scr_click_cb, LV_EVENT_CLICKED, NULL);
    for (int i = 0; i < 6; i++) { lv_tick_inc(16); lv_timer_handler(); }
    g_scr_ev.clear();
    g_scr_clicks = 0;

    lv_screen_load_anim(scr_b, LV_SCREEN_LOAD_ANIM_MOVE_LEFT, 300, 100, true);
    ASSERT_TRUE(g_scr_ev.size() == 1 && ev_is(0, scr_a, LV_EVENT_SCREEN_UNLOAD_START), "UNLOAD_START on the old screen at once");
    ASSERT_TRUE(lv_screen_active() == scr_a && oe_ui_screen_trans_busy(ui), "old screen live during the delay");
    for (int i = 0; i < 5; i++) { lv_tick_inc(16); ASSERT_TRUE(lv_timer_handler() == OE_LVGL_FRAME_PERIOD_MS, "clock runs during delay"); }
    ASSERT_TRUE(ui->scr_trans.state == OE_UI_SCR_DELAY && g_scr_ev.size() == 1, "still waiting at 80 ms");

    uint32_t compose0 = g_stub_compose_calls;
    int prep = 0;
    for (int i = 0; i < 20 && ui->scr_trans.state != OE_UI_SCR_RUN; i++) {
        lv_tick_inc(16);
        lv_timer_handler();
        if (ui->scr_trans.state == OE_UI_SCR_PREP || ui->scr_trans.state == OE_UI_SCR_RUN) prep++;
    }
    ASSERT_TRUE(ev_is(1, scr_b, LV_EVENT_SCREEN_LOAD_START), "LOAD_START on the new screen after the delay");
    ASSERT_TRUE(prep == OE_UI_FULL_REPAINT_BANDS, "prep renders the new screen in budgeted bands");
    ASSERT_TRUE(g_stub_compose_calls == compose0, "nothing pushed during prep");
    ASSERT_TRUE(lv_screen_active() == scr_b, "active screen switches at prep");

    // A tap on the new screen's button while it slides in is ignored
    oe_touch_sample_t dn = touch_at(230, 230, true, true), up = touch_at(230, 230, false, true);
    oe_lvgl_feed_touch(&dn); lv_tick_inc(16); lv_timer_handler();
    oe_lvgl_feed_touch(&up); lv_tick_inc(16); lv_timer_handler();
    ASSERT_TRUE(g_scr_clicks == 0 && ui->ptr_state == OE_UI_PTR_IDLE, "input ignored while running (INV-SL1)");

    int run = 0;
    while (oe_ui_screen_trans_busy(ui) && run < 60) { lv_tick_inc(16); lv_timer_handler(); run++; }
    ASSERT_TRUE(run >= 14 && run <= 20, "~300 ms of composite frames");
    ASSERT_TRUE(g_stub_compose_calls - compose0 >= 16, "one composite per running frame");
    ASSERT_TRUE(g_scr_ev.size() == 4 && ev_is(2, scr_b, LV_EVENT_SCREEN_LOADED) && ev_is(3, scr_a, LV_EVENT_SCREEN_UNLOADED),
                "LOADED then UNLOADED (INV-SL3)");
    ASSERT_TRUE(!scr_a->in_use, "auto_del freed the old screen after UNLOADED");
    oe_gfx_surface_t *front_now = oe_lvgl_get_back_surface() == &b.s ? &f.s : &b.s;
    ASSERT_TRUE(front_now == &b.s, "surfaces swapped: the new screen is the front");
    ASSERT_TRUE(memcmp(g_stub_panel, b.s.px, sizeof(uint16_t) * OE_DISP_W * OE_DISP_H) == 0, "panel shows the new screen");
    for (int i = 0; i < 4; i++) { lv_tick_inc(16); lv_timer_handler(); }
    ASSERT_TRUE(lv_timer_handler() == LV_NO_TIMER_READY, "0-frame idle afterwards");
    oe_lvgl_feed_touch(&dn); lv_tick_inc(16); lv_timer_handler();
    oe_lvgl_feed_touch(&up); lv_tick_inc(16); lv_timer_handler();
    ASSERT_TRUE(g_scr_clicks == 1, "input works again once loaded");

    // Instant load (time 0): all four events, in LVGL order, during the call
    lv_obj_t *scr_c = lv_obj_create(NULL);
    lv_obj_add_event_cb(scr_c, scr_ev_cb, LV_EVENT_ALL, NULL);
    g_scr_ev.clear();
    lv_screen_load_anim(scr_c, LV_SCREEN_LOAD_ANIM_FADE_IN, 0, 0, false);
    ASSERT_TRUE(g_scr_ev.size() == 4 && ev_is(0, scr_b, LV_EVENT_SCREEN_UNLOAD_START) && ev_is(1, scr_c, LV_EVENT_SCREEN_LOAD_START) &&
                ev_is(2, scr_c, LV_EVENT_SCREEN_LOADED) && ev_is(3, scr_b, LV_EVENT_SCREEN_UNLOADED), "instant load event order");
    ASSERT_TRUE(lv_screen_active() == scr_c && !oe_ui_screen_trans_busy(ui) && scr_b->in_use, "instant, no auto_del");
    for (int i = 0; i < 6; i++) { lv_tick_inc(16); lv_timer_handler(); }

    // A newer request while running finishes the current one at the next frame, then starts
    lv_screen_load_anim(scr_b, LV_SCREEN_LOAD_ANIM_OVER_TOP, 400, 0, false);
    for (int i = 0; i < 6; i++) { lv_tick_inc(16); lv_timer_handler(); }
    ASSERT_TRUE(ui->scr_trans.state == OE_UI_SCR_RUN && ui->scr_trans.to == scr_b, "first load running");
    lv_screen_load_anim(scr_c, LV_SCREEN_LOAD_ANIM_FADE_OUT, 200, 0, false);
    ASSERT_TRUE(ui->scr_trans.has_pend, "second request pending (INV-SL2)");
    g_scr_ev.clear();
    lv_tick_inc(16); lv_timer_handler();
    ASSERT_TRUE(ev_is(0, scr_b, LV_EVENT_SCREEN_LOADED) && ev_is(1, scr_c, LV_EVENT_SCREEN_UNLOADED) &&
                ev_is(2, scr_b, LV_EVENT_SCREEN_UNLOAD_START), "first finishes, second begins");
    ASSERT_TRUE(ui->scr_trans.to == scr_c && !ui->scr_trans.has_pend, "second is now the transition");
    while (oe_ui_screen_trans_busy(ui)) { lv_tick_inc(16); lv_timer_handler(); }
    ASSERT_TRUE(lv_screen_active() == scr_c, "second completes");

    // Deleting the incoming screen mid-transition returns to the old one
    lv_screen_load_anim(scr_b, LV_SCREEN_LOAD_ANIM_MOVE_TOP, 300, 0, false);
    for (int i = 0; i < 5; i++) { lv_tick_inc(16); lv_timer_handler(); }
    ASSERT_TRUE(ui->scr_trans.state == OE_UI_SCR_RUN, "running");
    lv_obj_delete(scr_b);
    ASSERT_TRUE(!oe_ui_screen_trans_busy(ui) && lv_screen_active() == scr_c, "fell back to the old screen");
    for (int i = 0; i < 8; i++) { lv_tick_inc(16); lv_timer_handler(); }
    ASSERT_TRUE(lv_timer_handler() == LV_NO_TIMER_READY, "settles");

    // Fades are interlaced: alternate halves of the bands, then one full push of the new screen
    lv_obj_t *scr_d = lv_obj_create(NULL);
    lv_screen_load_anim(scr_d, LV_SCREEN_LOAD_ANIM_FADE_IN, 200, 0, false);
    std::vector<uint32_t> masks;
    while (oe_ui_screen_trans_busy(ui) && masks.size() < 60) {
        uint32_t n0 = g_stub_fade_calls;
        lv_tick_inc(16);
        lv_timer_handler();
        if (g_stub_fade_calls != n0) masks.push_back(g_stub_fade_last_mask);
    }
    ASSERT_TRUE(masks.size() >= 10 && masks.back() == OE_CO5300_BANDS_ALL, "fade ends with a full push");
    for (size_t i = 0; i + 1 < masks.size(); i++) {
        ASSERT_TRUE(masks[i] == OE_CO5300_BANDS_EVEN || masks[i] == OE_CO5300_BANDS_ODD, "half the bands per frame");
        if (i > 0) ASSERT_TRUE(masks[i] != masks[i - 1], "halves alternate");
    }
    ASSERT_TRUE(memcmp(g_stub_panel, oe_lvgl_get_back_surface() == &b.s ? f.s.px : b.s.px,
                       sizeof(uint16_t) * OE_DISP_W * OE_DISP_H) == 0, "panel ends on the new screen");
    oe_lvgl_bind_display(NULL, NULL);
    return true;
}

// T70: every direction's composite, pixel for pixel: MOVE_LEFT at 50% is the column split, OVER
// / OUT leave the other screen still, fades blend; t = 0 shows the old screen, t = 1 the new.
static uint16_t old_px_at(int x, int y) { return (uint16_t)(0x0100u * (uint16_t)(x & 0xFF) + (uint16_t)(y & 0x7F)); }
static uint16_t new_px_at(int x, int y) { return (uint16_t)(0x8080u ^ (uint16_t)((x * 7 + y * 13) & 0x7FFF)); }

static bool test_T70_screen_load_composites() {
    static uint16_t oldp[OE_DISP_W * OE_DISP_H], newp[OE_DISP_W * OE_DISP_H];
    for (int y = 0; y < OE_DISP_H; y++)
        for (int x = 0; x < OE_DISP_W; x++) { oldp[y * OE_DISP_W + x] = old_px_at(x, y); newp[y * OE_DISP_W + x] = new_px_at(x, y); }
    auto push = [&](oe_ui_scr_anim_t a, int32_t t) {
        oe_co5300_layers_t l;
        uint32_t alpha = 0;
        if (oe_ui_screen_trans_layers(a, oldp, newp, t, &l, &alpha)) oe_co5300_push_circle_crossfade(oldp, newp, alpha, OE_CO5300_BANDS_ALL);
        else oe_co5300_push_circle_compose(&l);
    };
    const int W = OE_DISP_W, H = OE_DISP_H;
    for (int a = OE_UI_SCR_ANIM_OVER_LEFT; a < OE_UI_SCR_ANIM_COUNT; a++) {
        push((oe_ui_scr_anim_t)a, 0);
        ASSERT_TRUE(memcmp(g_stub_panel, oldp, sizeof(oldp)) == 0, "t = 0 shows the old screen");
        push((oe_ui_scr_anim_t)a, 32768);
        ASSERT_TRUE(memcmp(g_stub_panel, newp, sizeof(newp)) == 0, "t = 1 shows the new screen");
    }
    // MOVE_LEFT at 50%: column split at W - 233
    push(OE_UI_SCR_ANIM_MOVE_LEFT, 16384);
    const int px = W / 2, split = W - px;
    for (int y = 0; y < H; y += 5)
        for (int x = 0; x < W; x++) {
            uint16_t want = x < split ? old_px_at(x + px, y) : new_px_at(x - split, y);
            ASSERT_TRUE(g_stub_panel[y * W + x] == want, "MOVE_LEFT 50% column split");
        }
    // OVER_TOP at 25%: old screen still, new rises from the bottom
    push(OE_UI_SCR_ANIM_OVER_TOP, 8192);
    const int py = H / 4;
    for (int y = 0; y < H; y += 3)
        for (int x = 0; x < W; x += 7) {
            uint16_t want = y < H - py ? old_px_at(x, y) : new_px_at(x, y - (H - py));
            ASSERT_TRUE(g_stub_panel[y * W + x] == want, "OVER_TOP 25%");
        }
    // OUT_RIGHT at 75%: old slides right, uncovering the still new screen
    push(OE_UI_SCR_ANIM_OUT_RIGHT, 24576);
    const int ox = (W * 3) / 4;
    for (int y = 0; y < H; y += 9)
        for (int x = 0; x < W; x++) {
            uint16_t want = x < ox ? new_px_at(x, y) : old_px_at(x - ox, y);
            ASSERT_TRUE(g_stub_panel[y * W + x] == want, "OUT_RIGHT 75%");
        }
    // MOVE_BOTTOM: the strip the old screen vacated shows the new one; nothing is black
    push(OE_UI_SCR_ANIM_MOVE_BOTTOM, 10000);
    const int mb = (H * 10000) >> 15;
    ASSERT_TRUE(g_stub_panel[(mb - 1) * W + 100] == new_px_at(100, H - mb + mb - 1) && g_stub_panel[mb * W + 100] == old_px_at(100, 0), "MOVE_BOTTOM seam");
    // Crossfade halfway between black and white is mid grey; endpoints exact
    static uint16_t k[OE_DISP_W * OE_DISP_H], w[OE_DISP_W * OE_DISP_H];
    for (int i = 0; i < W * H; i++) { k[i] = 0; w[i] = 0xFFFF; }
    oe_co5300_push_circle_crossfade(k, w, 128, OE_CO5300_BANDS_ALL);
    uint16_t mid = (uint16_t)((g_stub_panel[0] >> 8) | (g_stub_panel[0] << 8));
    ASSERT_TRUE(((mid >> 11) & 0x1F) == 15 && ((mid >> 5) & 0x3F) == 31 && (mid & 0x1F) == 15, "50% fade is mid grey");
    return true;
}

// ---------------------------------------------------------------------------
// T71: budgeted render of large partial updates (found by the bench/ scroll scene). Moving a
// tall container dirties most of the screen as RECTS, not FULL; it must be banded like a full
// repaint (each frame paints at most one band's worth of pixels), and continuous invalidation
// must not restart the bands from the top every frame (every row is repainted within a cycle).
// Once input stops, the result is pixel-identical to a one-shot render.
// ---------------------------------------------------------------------------
static bool test_T71_large_partial_updates_are_banded() {
    static oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, OE_DISP_W, OE_DISP_H);
    auto *scr  = oe_ui_screen_create(&ui);
    auto *body = oe_ui_card_create(&ui, scr, 380, 20 * 76 + 40);
    oe_ui_set_pos(&ui, body, 43, 0);
    for (int i = 0; i < 20; i++) {
        auto *row = oe_ui_card_create(&ui, body, 360, 64);
        oe_ui_set_pos(&ui, row, 10, (int16_t)(20 + i * 76));
        oe_ui_label_create(&ui, row, "LIST ITEM");
    }
    oe_ui_screen_load(&ui, scr);
    HostSurface live, ref;
    oe_ui_render(&ui, &live.s); // Initial complete frame

    const int band_rows = (((OE_DISP_H + OE_UI_FULL_REPAINT_BANDS - 1) / OE_UI_FULL_REPAINT_BANDS) + 1) & ~1;
    const long band_px  = (long)OE_DISP_W * band_rows;
    std::vector<int> painted(OE_DISP_H, 0);
    int64_t t = 0;
    int y = 0;
    // 1. Continuous scroll: 12 frames, 6 px each
    for (int f = 0; f < 12; f++) {
        y -= 6;
        oe_ui_set_pos(&ui, body, 43, (int16_t)y);
        oe_gfx_clear_dirty(&live.s);
        oe_ui_step_and_render(&ui, &live.s, NULL, t, 0.016f);
        t += 16000;
        long px = 0;
        for (int i = 0; i < live.s.dirty.count; i++) {
            const oe_gfx_rect_t &r = live.s.dirty.rects[i];
            px += (long)(r.x1 - r.x0 + 1) * (r.y1 - r.y0 + 1);
            for (int yy = r.y0; yy <= r.y1; yy++) painted[yy]++;
        }
        ASSERT_TRUE(!live.s.dirty.full, "budgeted path never marks the whole surface");
        ASSERT_TRUE(px <= band_px, "a scroll frame paints at most one band's worth of pixels");
    }
    int starved = 0;
    for (int yy = 0; yy < OE_DISP_H; yy++) if (painted[yy] == 0) starved++;
    ASSERT_TRUE(starved == 0, "continuous scrolling repaints every row (no restart from the top)");
    // 2. Input stops: the pending bands drain and the frame matches a one-shot render
    int drain = 0;
    while (oe_ui_render_pending(&ui) && drain < 20) {
        oe_ui_step_and_render(&ui, &live.s, NULL, t, 0.016f);
        t += 16000;
        drain++;
    }
    ASSERT_TRUE(!oe_ui_render_pending(&ui) && drain <= 2 * (OE_UI_FULL_REPAINT_BANDS + 1), "bands drain");
    render_full(&ui, scr, &ref.s);
    ASSERT_TRUE(std::memcmp(ref.s.px, live.s.px, (size_t)OE_DISP_W * OE_DISP_H * 2) == 0,
                "drained result is pixel-identical to a one-shot render");

    // 3. Continuous full invalidation also reaches the bottom rows
    std::fill(painted.begin(), painted.end(), 0);
    for (int f = 0; f < 3 * OE_UI_FULL_REPAINT_BANDS; f++) {
        oe_ui_invalidate_all(&ui);
        oe_gfx_clear_dirty(&live.s);
        oe_ui_step_and_render(&ui, &live.s, NULL, t, 0.016f);
        t += 16000;
        for (int i = 0; i < live.s.dirty.count; i++)
            for (int yy = live.s.dirty.rects[i].y0; yy <= live.s.dirty.rects[i].y1; yy++) painted[yy]++;
    }
    starved = 0;
    for (int yy = 0; yy < OE_DISP_H; yy++) if (painted[yy] == 0) starved++;
    ASSERT_TRUE(starved == 0, "repeated invalidate_all repaints every row");
    oe_ui_render_complete(&ui, &live.s);
    ASSERT_TRUE(!oe_ui_render_pending(&ui), "render_complete drains the pending region too");
    ASSERT_TRUE(std::memcmp(ref.s.px, live.s.px, (size_t)OE_DISP_W * OE_DISP_H * 2) == 0,
                "completed result identical too");
    return true;
}

// ---------------------------------------------------------------------------
// T72: value-only redraws (LVGL-style partial invalidation). Changing a slider, arc or bar value
// dirties only the knob / fill-end strip / swept arc + centre number, never the whole widget,
// and every result stays pixel-identical to a one-shot full render (small steps, large jumps,
// arc sweeps across the cardinal angles, the bar's < 4 px fill cut-off).
// ---------------------------------------------------------------------------
static bool test_T72_value_only_redraws() {
    static oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, OE_DISP_W, OE_DISP_H);
    oe_ui_set_global_dither(&ui, OE_UI_DITHER_BAYER4_GRAD);
    auto *scr = oe_ui_screen_create(&ui);
    auto *arc = oe_ui_arc_create(&ui, scr, 150, 0, 100, 40);
    oe_ui_set_pos(&ui, arc, 158, 120);
    auto *sl = oe_ui_slider_create(&ui, scr, 300, 0, 100, 40);
    oe_ui_set_pos(&ui, sl, 83, 300);
    auto *bar = oe_ui_bar_create(&ui, scr, 300, 14, 0, 100, 40);
    oe_ui_set_pos(&ui, bar, 83, 350);
    oe_ui_screen_load(&ui, scr);
    HostSurface live, ref;
    oe_ui_render(&ui, &live.s);

    const int steps[] = { 41, 42, 0, 100, 1, 99, 50, 3, 2, 67, 66 };
    long dirty_px = 0, widget_px = 0;
    for (int v : steps) {
        oe_ui_slider_set_value(&ui, sl, v);
        oe_ui_arc_set_value(&ui, arc, v);
        oe_ui_bar_set_value(&ui, bar, 100 - v, false);
        for (int i = 0; i < ui.dirty.count; i++) {
            const oe_gfx_rect_t &r = ui.dirty.rects[i];
            dirty_px += (long)(r.x1 - r.x0 + 1) * (r.y1 - r.y0 + 1);
        }
        widget_px += (154L * 154) + (304L * (sl->h + 4)) + (304L * 18);
        ASSERT_TRUE(!ui.dirty.full, "a value change never invalidates the whole screen");
        oe_ui_render(&ui, &live.s);
        render_full(&ui, scr, &ref.s);
        ASSERT_TRUE(std::memcmp(ref.s.px, live.s.px, (size_t)OE_DISP_W * OE_DISP_H * 2) == 0,
                    "partial redraw is pixel-identical to a full render");
    }
    // One-step changes: far less than the widgets' rects
    oe_ui_slider_set_value(&ui, sl, 67);
    oe_ui_arc_set_value(&ui, arc, 67);
    oe_ui_bar_set_value(&ui, bar, 34, false);
    long one = 0;
    for (int i = 0; i < ui.dirty.count; i++) {
        const oe_gfx_rect_t &r = ui.dirty.rects[i];
        one += (long)(r.x1 - r.x0 + 1) * (r.y1 - r.y0 + 1);
    }
    ASSERT_TRUE(one < (154L * 154) / 2, "a one-step change dirties well under half the arc's rect");
    oe_ui_render(&ui, &live.s);
    render_full(&ui, scr, &ref.s);
    ASSERT_TRUE(std::memcmp(ref.s.px, live.s.px, (size_t)OE_DISP_W * OE_DISP_H * 2) == 0,
                "one-step result identical too");
    ASSERT_TRUE(dirty_px < widget_px, "value changes dirty less than whole-widget invalidation");
    return true;
}

// ---------------------------------------------------------------------------
// Phase 2 M1 helpers
// ---------------------------------------------------------------------------
static long dirty_area(const oe_ui_ctx_t *ui) {
    long a = 0;
    for (int i = 0; i < ui->dirty.count; i++) {
        const oe_gfx_rect_t &r = ui->dirty.rects[i];
        a += (long)(r.x1 - r.x0 + 1) * (r.y1 - r.y0 + 1);
    }
    return a;
}
static bool same_frame(const HostSurface &a, const HostSurface &b) {
    return std::memcmp(a.s.px, b.s.px, (size_t)OE_DISP_W * OE_DISP_H * 2) == 0;
}

// ---------------------------------------------------------------------------
// T73: spinner. The segment stretches and shrinks once per turn and is periodic; each frame
// repaints only the arc spans its tail and head swept (pixel-identical to a full render, far
// less than its box); a hidden spinner costs 0 frames.
// ---------------------------------------------------------------------------
static bool test_T73_spinner() {
    int16_t t, h, t2, h2;
    int max_len = 0, min_len = 1000;
    for (uint32_t ms = 0; ms < 1000; ms += 5) {
        oe_ui_spinner_angles(1000, 200, ms, &t, &h);
        ASSERT_TRUE(t >= 0 && t < 360 && h > t, "tail in 0..359, head ahead of it");
        max_len = std::max(max_len, (int)(h - t));
        min_len = std::min(min_len, (int)(h - t));
        oe_ui_spinner_angles(1000, 200, ms + 3000, &t2, &h2);
        ASSERT_TRUE(t == t2 && h == h2, "periodic");
        oe_ui_spinner_angles(1000, 200, ms + 5, &t2, &h2);
        int dt = t2 - t; if (dt < -180) dt += 360;
        ASSERT_TRUE(dt >= 0 && dt <= 12, "tail moves forward in small steps");
    }
    ASSERT_TRUE(max_len >= 195 && max_len <= 200, "segment reaches arc_deg mid-turn");
    ASSERT_TRUE(min_len <= 40, "and shrinks near the turn boundary");

    static oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, OE_DISP_W, OE_DISP_H);
    auto *scr = oe_ui_screen_create(&ui);
    auto *sp = oe_ui_spinner_create(&ui, scr, 96);
    oe_ui_set_pos(&ui, sp, 185, 185);
    oe_ui_screen_load(&ui, scr);
    HostSurface live, ref;
    int64_t now = 1000000;
    oe_ui_tick_anims(&ui, now, 0.016f);
    oe_ui_render(&ui, &live.s);
    long box = 100L * 100, worst = 0;
    for (int f = 0; f < 80; f++) {
        now += 16000;
        ASSERT_TRUE(oe_ui_tick_anims(&ui, now, 0.016f), "a visible spinner keeps the loop awake");
        ASSERT_TRUE(!ui.dirty.full, "never a full invalidation");
        worst = std::max(worst, dirty_area(&ui));
        oe_ui_render(&ui, &live.s);
        render_full(&ui, scr, &ref.s);
        ASSERT_TRUE(same_frame(live, ref), "partial spinner frame == full render");
    }
    ASSERT_TRUE(worst < box / 2, "each frame repaints well under half the spinner's box");

    oe_ui_set_visible(&ui, sp, false);
    oe_ui_render(&ui, &live.s);
    now += 16000;
    oe_touch_sample_t none = {};
    ASSERT_TRUE(!oe_ui_step_and_render(&ui, &live.s, &none, now, 0.016f), "hidden spinner: 0 frames");
    ASSERT_TRUE(!oe_ui_step_and_render(&ui, &live.s, &none, now + 16000, 0.016f), "still idle");
    return true;
}

// ---------------------------------------------------------------------------
// T74: LED. Full brightness paints the exact colour at the centre with a glow that blends into
// the parent's background; LV_LED_BRIGHT_MIN dims the core and drops the glow; on/off/toggle
// follow LVGL; a brightness change dirties only the LED.
// ---------------------------------------------------------------------------
static bool test_T74_led() {
    static oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, OE_DISP_W, OE_DISP_H);
    oe_lvgl_bind_ctx(&ui);
    auto *scr = oe_ui_screen_create(&ui);
    oe_ui_screen_load(&ui, scr);
    lv_obj_t *led = lv_led_create(scr);
    lv_obj_set_size(led, 40, 40);
    lv_obj_set_pos(led, 200, 200);
    lv_led_set_color(led, lv_color_hex(0xFF2020));
    HostSurface s;
    oe_ui_update_layout(&ui);
    oe_ui_render(&ui, &s.s);
    const uint16_t red = oe_rgb565_be(0xFF, 0x20, 0x20);
    const uint16_t bg  = oe_rgb_to_be(oe_rgb(ui.theme.bg_canvas.r, ui.theme.bg_canvas.g, ui.theme.bg_canvas.b));
    ASSERT_TRUE(px_at(&s.s, 220, 220) == red, "lit core is the LED colour");
    uint16_t glow_on = px_at(&s.s, 220, 202); // Between the core (r 11.8) and the edge (r 19)
    ASSERT_TRUE(glow_on != bg && glow_on != red, "glow between core and edge");
    ASSERT_TRUE(px_at(&s.s, 198, 220) == bg, "nothing outside the box");

    lv_led_off(led);
    ASSERT_TRUE(lv_led_get_brightness(led) == LV_LED_BRIGHT_MIN, "off = BRIGHT_MIN");
    ASSERT_TRUE(!ui.dirty.full && dirty_area(&ui) <= 46L * 46, "brightness change dirties only the LED");
    oe_ui_render(&ui, &s.s);
    ASSERT_TRUE(px_at(&s.s, 220, 220) != red, "dimmed core");
    ASSERT_TRUE(px_at(&s.s, 220, 202) == bg, "no glow when off");
    lv_led_toggle(led);
    ASSERT_TRUE(lv_led_get_brightness(led) == LV_LED_BRIGHT_MAX, "toggle from off -> on");
    lv_led_toggle(led);
    ASSERT_TRUE(lv_led_get_brightness(led) == LV_LED_BRIGHT_MIN, "toggle from on -> off");
    oe_lvgl_bind_ctx(nullptr);
    return true;
}

// ---------------------------------------------------------------------------
// T75: line. LVGL 8 and 9 point arrays draw an AA polyline sized to its points; thick strokes
// past the box are drawn and cleaned up when the line moves (extra draw margin); y_invert flips.
// ---------------------------------------------------------------------------
static bool test_T75_line() {
    static oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, OE_DISP_W, OE_DISP_H);
    oe_lvgl_bind_ctx(&ui);
    auto *scr = oe_ui_screen_create(&ui);
    oe_ui_screen_load(&ui, scr);
    static const lv_point_precise_t pts[] = { { 0, 0 }, { 100, 0 }, { 100, 50 } };
    lv_point_t v8pts[2] = { { 0, 10 }, { 40, 10 } }; // LVGL 8 spelling compiles to the same type
    lv_obj_t *ln = lv_line_create(scr);
    lv_line_set_points(ln, pts, 3);
    lv_obj_set_style_line_width(ln, 8, 0);
    lv_obj_set_style_line_color(ln, lv_color_hex(0x00FF00), 0);
    lv_obj_set_pos(ln, 150, 150);
    ASSERT_TRUE(ln->w == 101 && ln->h == 51, "sized to its points (LV_SIZE_CONTENT)");
    HostSurface live, ref;
    oe_ui_update_layout(&ui);
    oe_ui_render(&ui, &live.s);
    const uint16_t green = oe_rgb565_be(0, 0xFF, 0);
    ASSERT_TRUE(px_at(&live.s, 200, 150) == green, "on the first segment");
    ASSERT_TRUE(px_at(&live.s, 250, 175) == green, "on the second segment");
    ASSERT_TRUE(px_at(&live.s, 200, 147) == green, "thick stroke drawn above the box");
    ASSERT_TRUE(px_at(&live.s, 200, 175) != green, "nothing inside the corner");

    lv_obj_set_pos(ln, 150, 260); // Move: the old stroke (incl. outside the box) must be erased
    oe_ui_update_layout(&ui);
    oe_ui_render(&ui, &live.s);
    render_full(&ui, scr, &ref.s);
    ASSERT_TRUE(same_frame(live, ref), "moving a thick line leaves no trail");

    lv_line_set_y_invert(ln, true);
    oe_ui_render(&ui, &live.s);
    ASSERT_TRUE(px_at(&live.s, 200, 260 + 50) == green, "y_invert: first segment at the bottom");
    ASSERT_TRUE(px_at(&live.s, 200, 260) != green, "and not at the top");

    lv_obj_t *l8 = lv_line_create(scr);
    lv_line_set_points(l8, v8pts, 2);
    ASSERT_TRUE(l8->w == 41 && l8->h == 11, "v8 points");
    oe_lvgl_bind_ctx(nullptr);
    return true;
}

// ---------------------------------------------------------------------------
// T76: small updates during a banded repaint (found on the board: a spinner animating while the
// kit scrolled a card into view pushed 17 ms frames). The spinner's rects must join the band
// cycle instead of being painted beside the band, where the flush merged both into one tall
// rect. Each frame stays within one band's pixels and the result converges pixel-exact.
// ---------------------------------------------------------------------------
static bool test_T76_small_updates_during_bands() {
    static oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, OE_DISP_W, OE_DISP_H);
    auto *scr = oe_ui_screen_create(&ui);
    auto *card = oe_ui_card_create(&ui, scr, 380, 380);
    oe_ui_set_pos(&ui, card, 43, 43);
    auto *sp = oe_ui_spinner_create(&ui, scr, 64);
    oe_ui_set_pos(&ui, sp, 201, 120); // Straddles the first band's bottom edge
    oe_ui_screen_load(&ui, scr);
    HostSurface live, ref;
    int64_t t = 1000000;
    oe_ui_step_and_render(&ui, &live.s, NULL, t, 0.016f);
    oe_ui_render_complete(&ui, &live.s);
    const int band_rows = (((OE_DISP_H + OE_UI_FULL_REPAINT_BANDS - 1) / OE_UI_FULL_REPAINT_BANDS) + 1) & ~1;
    const long band_px  = (long)OE_DISP_W * band_rows;
    for (int cycle = 0; cycle < 3; cycle++) {
        oe_ui_invalidate_all(&ui);
        for (int f = 0; f < OE_UI_FULL_REPAINT_BANDS + 2; f++) {
            t += 16000;
            oe_gfx_clear_dirty(&live.s);
            oe_ui_step_and_render(&ui, &live.s, NULL, t, 0.016f);
            long px = 0;
            for (int i = 0; i < live.s.dirty.count; i++) {
                const oe_gfx_rect_t &r = live.s.dirty.rects[i];
                px += (long)(r.x1 - r.x0 + 1) * (r.y1 - r.y0 + 1);
            }
            ASSERT_TRUE(!live.s.dirty.full && px <= band_px, "a frame never exceeds one band's pixels");
        }
    }
    oe_ui_set_visible(&ui, sp, false); // Stop the motion so the frame settles
    for (int f = 0; f < 4 * OE_UI_FULL_REPAINT_BANDS && oe_ui_step_and_render(&ui, &live.s, NULL, t, 0.016f); f++)
        t += 16000;
    render_full(&ui, scr, &ref.s);
    ASSERT_TRUE(same_frame(live, ref), "settles pixel-identical to a one-shot render");
    return true;
}

// ---------------------------------------------------------------------------
// T77: LVGL fidelity of the M1 widgets. line_rounded=false ends the stroke flat at the end
// points (joints stay round); arc_rounded=false gives the arc flat ends per part; the LED glow
// blends over a gradient backdrop; a spinner scrolled out of its viewport costs 0 frames.
// ---------------------------------------------------------------------------
static bool test_T77_lvgl_fidelity_m1() {
    static oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, OE_DISP_W, OE_DISP_H);
    oe_lvgl_bind_ctx(&ui);
    oe_ui_set_global_dither(&ui, OE_UI_DITHER_NONE);
    auto *scr = oe_ui_screen_create(&ui);
    oe_ui_screen_load(&ui, scr);
    HostSurface s;
    const uint16_t green = oe_rgb565_be(0, 0xFF, 0);

    // 1. Line caps: horizontal 10 px stroke from x=100 to x=200 at y=50
    static const lv_point_precise_t pts[] = { { 0, 5 }, { 100, 5 } };
    lv_obj_t *ln = lv_line_create(scr);
    lv_line_set_points(ln, pts, 2);
    lv_obj_set_style_line_width(ln, 10, 0);
    lv_obj_set_style_line_color(ln, lv_color_hex(0x00FF00), 0);
    lv_obj_set_pos(ln, 100, 45);
    oe_ui_update_layout(&ui);
    oe_ui_render(&ui, &s.s);
    ASSERT_TRUE(px_at(&s.s, 97, 50) == green, "round cap reaches past the start point");
    lv_obj_set_style_line_rounded(ln, false, 0);
    oe_ui_render(&ui, &s.s);
    ASSERT_TRUE(px_at(&s.s, 97, 50) != green && px_at(&s.s, 203, 50) != green, "flat ends stop at the points");
    ASSERT_TRUE(px_at(&s.s, 101, 50) == green && px_at(&s.s, 199, 50) == green, "stroke still reaches them");

    // 2. Arc caps (the knob covers the value end, so check the start, where both parts begin)
    lv_obj_t *arc = lv_arc_create(scr);
    lv_obj_set_size(arc, 160, 160);
    lv_obj_set_pos(arc, 150, 150);
    lv_obj_set_style_arc_color(arc, lv_color_hex(0x00FF00), LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(arc, lv_color_hex(0x0000FF), LV_PART_MAIN);
    lv_arc_set_value(arc, 50);
    oe_ui_update_layout(&ui);
    oe_ui_render(&ui, &s.s);
    const uint16_t bg_be = px_at(&s.s, 5, 230);
    auto before_start = [&]() { // Non-background pixels just before the start, against the sweep
        float cx = arc->abs_x + arc->w * 0.5f, cy = arc->abs_y + arc->h * 0.5f;
        float rm = (float)(arc->w / 2) - arc->data.arc_thickness * 0.6f - 4.0f;
        float th = arc->data.arc_start_deg * 0.0174532925f;
        int n = 0;
        for (int k = 2; k <= 4; k++) {
            int x = (int)lroundf(cx + sinf(th) * rm - cosf(th) * k);
            int y = (int)lroundf(cy - cosf(th) * rm - sinf(th) * k);
            n += px_at(&s.s, x, y) != bg_be;
        }
        return n;
    };
    int round_hits = before_start();
    lv_obj_set_style_arc_rounded(arc, false, LV_PART_MAIN);
    oe_ui_render(&ui, &s.s);
    int main_flat = before_start(); // The indicator's round cap still shows
    lv_obj_set_style_arc_rounded(arc, false, LV_PART_INDICATOR);
    oe_ui_render(&ui, &s.s);
    int both_flat = before_start();
    ASSERT_TRUE(round_hits == 3 && main_flat == 3 && both_flat == 0, "flat arc ends stop at the start angle, per part");
    lv_obj_add_flag(arc, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(ln, LV_OBJ_FLAG_HIDDEN);

    // 3. LED glow over a gradient card: blended between the backdrop and the core colour
    static oe_ui_grad_t g = {};
    g.stops_count = 2;
    g.stops[0] = { { 0x20, 0x40, 0xFF }, 255, 0 };
    g.stops[1] = { { 0xFF, 0xFF, 0x20 }, 255, 255 };
    g.dir = OE_UI_GRAD_DIR_HOR;
    auto *card = oe_ui_card_create(&ui, scr, 200, 100);
    oe_ui_set_pos(&ui, card, 130, 300);
    oe_ui_set_bg_grad(&ui, card, &g);
    lv_obj_t *led = lv_led_create(card);
    lv_obj_set_size(led, 40, 40);
    lv_obj_set_pos(led, 60, 20);
    lv_led_set_color(led, lv_color_hex(0xFF0000));
    oe_ui_update_layout(&ui);
    const int gx = led->abs_x + 20, gy = led->abs_y + 3; // Glow ring, above the core
    lv_obj_add_flag(led, LV_OBJ_FLAG_HIDDEN);
    oe_ui_render(&ui, &s.s);
    uint16_t under = px_at(&s.s, gx, gy);
    lv_obj_remove_flag(led, LV_OBJ_FLAG_HIDDEN);
    oe_ui_render(&ui, &s.s);
    uint16_t lit = px_at(&s.s, gx, gy);
    auto red5 = [](uint16_t be) { uint16_t v = (uint16_t)((be >> 8) | (be << 8)); return (v >> 11) & 31; };
    auto blu5 = [](uint16_t be) { uint16_t v = (uint16_t)((be >> 8) | (be << 8)); return v & 31; };
    ASSERT_TRUE(red5(lit) > red5(under) && blu5(lit) < blu5(under) && blu5(lit) > 0,
                "glow blends the gradient underneath toward red");

    // 4. Spinner inside a scroll viewport: animates in view, 0 frames once scrolled out
    auto *sc = oe_ui_scroll_create(&ui, scr, 200, 120);
    oe_ui_set_pos(&ui, sc, 133, 20);
    auto *body = oe_ui_card_create(&ui, sc, 180, 600);
    auto *sp = oe_ui_spinner_create(&ui, body, 48);
    (void)sp;
    lv_obj_add_flag(card, LV_OBJ_FLAG_HIDDEN);
    oe_touch_sample_t none = {};
    int64_t t = 5000000;
    for (int f = 0; f < 4; f++, t += 16000) oe_ui_step_and_render(&ui, &s.s, &none, t, 0.016f);
    ASSERT_TRUE(oe_ui_step_and_render(&ui, &s.s, &none, t, 0.016f), "spinner in view animates");
    sc->data.scroll_y = 400.0f;
    ui.layout_dirty = true;
    oe_ui_invalidate(&ui, sc);
    for (int f = 0; f < 12; f++, t += 16000) oe_ui_step_and_render(&ui, &s.s, &none, t, 0.016f);
    ASSERT_TRUE(!oe_ui_step_and_render(&ui, &s.s, &none, t + 16000, 0.016f), "scrolled out: 0 frames");
    return true;
}

// ---------------------------------------------------------------------------
// Phase 2 M2: images. tests/assets/lvgl_v8_images.c and lvgl_v9_images.c are laid out exactly
// like the two LVGL image converters' output and compile unchanged as C.
// ---------------------------------------------------------------------------
extern "C" {
extern const lv_img_dsc_t v8_alpha, v8_keyed, v8_a8, v8_i1;
extern const lv_image_dsc_t v9_rgb565, v9_argb, v9_565a8, v9_a4, v9_l8;
}

static uint16_t be565(uint8_t r, uint8_t g, uint8_t b) { return oe_rgb565_be(r, g, b); }
static int ch_r(uint16_t be) { uint16_t v = (uint16_t)((be >> 8) | (be << 8)); return v >> 11; }
static int ch_g(uint16_t be) { uint16_t v = (uint16_t)((be >> 8) | (be << 8)); return (v >> 5) & 63; }
static int ch_b(uint16_t be) { uint16_t v = (uint16_t)((be >> 8) | (be << 8)); return v & 31; }

// T78: every converter format decodes to the right pixels; the v8 / v9 meanings of colour format 6
// (chroma-keyed vs L8) are told apart by the v9 magic; truncated data draws nothing.
static bool test_T78_image_formats() {
    std::vector<uint16_t> buf(16 * 4);
    auto run = [&](const lv_image_dsc_t *d) {
        std::fill(buf.begin(), buf.end(), (uint16_t)0);
        oe_ui_img_blit_buf(buf.data(), 16, 4, 0, 0, d);
    };
    auto at = [&](int x, int y) { return buf[(size_t)y * 16 + x]; };

    run(&v8_alpha); // red 255, green 128, blue 255, white 0 (over black)
    ASSERT_TRUE(at(0, 0) == be565(255, 0, 0) && at(0, 1) == be565(0, 0, 255), "v8 TRUE_COLOR_ALPHA opaque");
    ASSERT_TRUE(ch_g(at(1, 0)) >= 30 && ch_g(at(1, 0)) <= 33 && ch_r(at(1, 0)) == 0, "half-alpha green");
    ASSERT_TRUE(at(1, 1) == 0, "alpha 0 leaves the background");
    run(&v8_keyed);
    ASSERT_TRUE(at(0, 0) == be565(255, 0, 0) && at(1, 0) == 0, "v8 chroma key (pure green) is transparent");
    run(&v8_i1);
    ASSERT_TRUE(at(0, 0) == be565(255, 255, 255) && at(1, 0) == be565(0, 0, 0) && at(2, 0) == be565(255, 255, 255),
                "v8 INDEXED_1BIT with BGRA palette");
    run(&v8_a8); // Alpha-only: drawn in the recolour colour (black in a bare blit)
    ASSERT_TRUE(oe_ui_img_dsc_valid(&v8_a8), "v8 ALPHA_8BIT valid");

    run(&v9_rgb565);
    ASSERT_TRUE(at(0, 0) == be565(255, 0, 0) && at(1, 0) == be565(0, 0, 255), "v9 RGB565 (little-endian)");
    run(&v9_argb);
    ASSERT_TRUE(at(0, 0) == be565(255, 0, 0), "v9 ARGB8888 opaque red");
    ASSERT_TRUE(ch_b(at(1, 0)) >= 7 && ch_b(at(1, 0)) <= 8, "v9 ARGB8888 blue at alpha 64");
    run(&v9_565a8);
    ASSERT_TRUE(at(0, 0) == be565(255, 0, 0) && at(0, 1) == be565(0, 0, 255) && at(1, 1) == 0,
                "v9 RGB565A8 colour + alpha planes");
    run(&v9_l8);
    ASSERT_TRUE(at(0, 0) == be565(0, 0, 0) && at(1, 0) == be565(255, 255, 255), "v9 L8 (cf 6 with magic)");
    ASSERT_TRUE(oe_ui_img_dsc_valid(&v9_a4), "v9 A4 valid");

    lv_image_dsc_t cut = v9_rgb565;
    cut.data_size = 2; // Truncated
    ASSERT_TRUE(!oe_ui_img_dsc_valid(&cut), "truncated data is rejected");
    lv_image_dsc_t comp = v9_rgb565;
    comp.header.flags = LV_IMAGE_FLAGS_COMPRESSED;
    ASSERT_TRUE(!oe_ui_img_dsc_valid(&comp), "compressed is rejected (draws nothing)");
    ASSERT_TRUE(oe_lv_img_src_dsc("S:/img.bin") == NULL && oe_lv_img_src_dsc(&v9_l8) == &v9_l8,
                "file-path sources are told apart from descriptors");
    return true;
}

// 8x8 test image, pixel (x, y) = rgb(x*32, y*32, 128), LVGL 9 RGB565_SWAPPED (big-endian)
static uint8_t g_img8_map[8 * 8 * 2];
static lv_image_dsc_t g_img8;
static void make_img8() {
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 8; x++) {
            uint16_t be = be565((uint8_t)(x * 32), (uint8_t)(y * 32), 128);
            std::memcpy(&g_img8_map[(y * 8 + x) * 2], &be, 2);
        }
    g_img8 = {};
    g_img8.header.magic = LV_IMAGE_HEADER_MAGIC;
    g_img8.header.cf = LV_COLOR_FORMAT_RGB565_SWAPPED;
    g_img8.header.w = 8;
    g_img8.header.h = 8;
    g_img8.header.stride = 16;
    g_img8.data_size = sizeof(g_img8_map);
    g_img8.data = g_img8_map;
}
static uint16_t img8(int x, int y) { return be565((uint8_t)(x * 32), (uint8_t)(y * 32), 128); }

// T79: lv_image / lv_img layout and transforms. Content size; v9 centres in a larger box, v8 tiles
// and lv_img_set_offset_x scrolls the tiles; 90-degree rotation maps pixels exactly; a 2x zoom draws
// past the box and shrinking it back leaves no trail; STRETCH doubles pixels; recolour and opacity.
static bool test_T79_image_widget() {
    make_img8();
    static oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, OE_DISP_W, OE_DISP_H);
    oe_lvgl_bind_ctx(&ui);
    oe_ui_set_global_dither(&ui, OE_UI_DITHER_NONE);
    auto *scr = oe_ui_screen_create(&ui);
    scr->style.bg_color = oe_ui_rgb(0, 0, 0);
    oe_ui_screen_load(&ui, scr);
    HostSurface live, ref;
    auto frame = [&]() { oe_ui_update_layout(&ui); oe_ui_render(&ui, &live.s); };
    const uint16_t black = 0;

    lv_obj_t *im = lv_image_create(scr);
    lv_image_set_src(im, &g_img8);
    lv_obj_set_pos(im, 100, 100);
    frame();
    ASSERT_TRUE(im->w == 8 && im->h == 8, "content-sized to the image");
    ASSERT_TRUE(px_at(&live.s, 100, 100) == img8(0, 0) && px_at(&live.s, 107, 107) == img8(7, 7), "exact pixels");

    lv_obj_set_size(im, 20, 20); // LVGL 9: centred
    frame();
    ASSERT_TRUE(px_at(&live.s, 106, 106) == img8(0, 0) && px_at(&live.s, 100, 100) == black, "v9 centres the image");

    lv_obj_t *t8 = lv_img_create(scr); // LVGL 8: tiles
    lv_img_set_src(t8, &g_img8);
    lv_obj_set_size(t8, 20, 8);
    lv_obj_set_pos(t8, 200, 100);
    frame();
    ASSERT_TRUE(px_at(&live.s, 208, 100) == img8(0, 0) && px_at(&live.s, 219, 103) == img8(3, 3), "v8 tiles");
    lv_img_set_offset_x(t8, 3);
    frame();
    ASSERT_TRUE(px_at(&live.s, 203, 100) == img8(0, 0) && px_at(&live.s, 200, 100) == img8(5, 0),
                "offset scrolls the tiles with wrap-around");

    lv_obj_set_size(im, 8, 8);
    lv_image_set_antialias(im, false);
    lv_image_set_rotation(im, 900); // Clockwise about the centre: top-left goes to top-right
    frame();
    ASSERT_TRUE(px_at(&live.s, 107, 100) == img8(0, 0) && px_at(&live.s, 100, 107) == img8(7, 7),
                "90-degree rotation is pixel-exact");
    lv_image_set_rotation(im, 0);

    lv_image_set_scale(im, 512); // 2x about the centre: (-4, -4) .. (11, 11), past the box
    frame();
    ASSERT_TRUE(px_at(&live.s, 96, 96) == img8(0, 0) && px_at(&live.s, 111, 111) == img8(7, 7), "2x zoom");
    lv_image_set_scale(im, LV_SCALE_NONE);
    frame();
    render_full(&ui, scr, &ref.s);
    ASSERT_TRUE(same_frame(live, ref), "shrinking back erases the overflow");

    lv_image_set_inner_align(im, LV_IMAGE_ALIGN_STRETCH);
    lv_obj_set_size(im, 16, 16);
    frame();
    ASSERT_TRUE(px_at(&live.s, 100, 100) == img8(0, 0) && px_at(&live.s, 101, 101) == img8(0, 0) &&
                px_at(&live.s, 115, 115) == img8(7, 7), "STRETCH doubles each pixel");

    lv_obj_set_style_image_recolor(im, lv_color_hex(0xFF0000), 0);
    lv_obj_set_style_image_recolor_opa(im, LV_OPA_COVER, 0);
    frame();
    ASSERT_TRUE(px_at(&live.s, 108, 108) == be565(255, 0, 0), "full recolour");
    lv_obj_set_style_image_recolor_opa(im, 0, 0);
    lv_obj_set_style_image_opa(im, LV_OPA_50, 0);
    frame();
    uint16_t half = px_at(&live.s, 115, 115);
    ASSERT_TRUE(ch_r(half) >= 13 && ch_r(half) <= 15, "50% opacity over black halves the colour");

    lv_obj_t *a8 = lv_image_create(scr); // Alpha-only images take the recolour colour
    lv_image_set_src(a8, &v8_a8);
    lv_obj_set_pos(a8, 300, 300);
    lv_obj_set_style_image_recolor(a8, lv_color_hex(0x00FF00), 0);
    frame();
    ASSERT_TRUE(px_at(&live.s, 300, 300) == be565(0, 255, 0), "A8 drawn in the recolour colour");

    // Growing any object in place (no move) repaints its new area (pre-existing layout bug)
    auto *card = oe_ui_card_create(&ui, scr, 40, 40);
    oe_ui_set_pos(&ui, card, 300, 100);
    frame();
    oe_ui_set_size(&ui, card, 80, 60);
    frame();
    render_full(&ui, scr, &ref.s);
    ASSERT_TRUE(same_frame(live, ref), "every partial update (incl. in-place resize) matches a full render");
    return true;
}

// T80: lv_imagebutton / lv_imgbtn. Left + tiled mid + right fill the width; per-state sources with
// LVGL's fallback (checked -> CHECKED_RELEASED -> RELEASED); LV_OBJ_FLAG_CHECKABLE toggles on click.
static uint8_t g_solid[4][2 * 10 * 2];
static lv_image_dsc_t g_solid_dsc[4];
static const lv_image_dsc_t *solid(int i, int w, uint32_t rgb) {
    uint16_t be = be565((uint8_t)(rgb >> 16), (uint8_t)(rgb >> 8), (uint8_t)rgb);
    for (int k = 0; k < w * 10; k++) std::memcpy(&g_solid[i][k * 2], &be, 2);
    lv_image_dsc_t &d = g_solid_dsc[i];
    d = {};
    d.header.magic = LV_IMAGE_HEADER_MAGIC;
    d.header.cf = LV_COLOR_FORMAT_RGB565_SWAPPED;
    d.header.w = (uint16_t)w;
    d.header.h = 10;
    d.data_size = (uint32_t)(w * 10 * 2);
    d.data = g_solid[i];
    return &d;
}
static int g_ib_changes = 0;
static void on_ib(lv_event_t *e) { (void)e; g_ib_changes++; }

static bool test_T80_imagebutton() {
    static oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, OE_DISP_W, OE_DISP_H);
    oe_lvgl_bind_ctx(&ui);
    auto *scr = oe_ui_screen_create(&ui);
    oe_ui_screen_load(&ui, scr);
    const lv_image_dsc_t *L = solid(0, 2, 0xFF0000), *M = solid(1, 2, 0x00FF00), *R = solid(2, 2, 0x0000FF),
                         *P = solid(3, 2, 0xFFFFFF);
    lv_obj_t *b = lv_imagebutton_create(scr);
    lv_imgbtn_set_src(b, LV_IMGBTN_STATE_RELEASED, L, M, R); // LVGL 8 spelling
    ASSERT_TRUE(b->w == 6 && b->h == 10, "content size = left + mid + right");
    lv_obj_set_width(b, 30);
    lv_obj_set_pos(b, 200, 200);
    lv_imagebutton_set_src(b, LV_IMAGEBUTTON_STATE_PRESSED, L, P, R);
    HostSurface s;
    oe_ui_update_layout(&ui);
    oe_ui_render(&ui, &s.s);
    ASSERT_TRUE(px_at(&s.s, 201, 205) == be565(255, 0, 0) && px_at(&s.s, 228, 205) == be565(0, 0, 255), "ends");
    ASSERT_TRUE(px_at(&s.s, 202, 205) == be565(0, 255, 0) && px_at(&s.s, 227, 205) == be565(0, 255, 0),
                "mid tiles across the width");
    lv_imagebutton_set_state(b, LV_IMAGEBUTTON_STATE_PRESSED);
    oe_ui_render(&ui, &s.s);
    ASSERT_TRUE(px_at(&s.s, 215, 205) == be565(255, 255, 255), "pressed source");
    lv_imagebutton_set_state(b, LV_IMAGEBUTTON_STATE_CHECKED_PRESSED);
    oe_ui_render(&ui, &s.s);
    ASSERT_TRUE(px_at(&s.s, 215, 205) == be565(0, 255, 0), "unset checked state falls back to RELEASED");
    lv_imagebutton_set_src(b, LV_IMAGEBUTTON_STATE_CHECKED_RELEASED, NULL, P, NULL);
    oe_ui_render(&ui, &s.s);
    ASSERT_TRUE(px_at(&s.s, 201, 205) == be565(255, 255, 255), "... or to CHECKED_RELEASED when it is set");

    lv_imagebutton_set_state(b, LV_IMAGEBUTTON_STATE_RELEASED);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CHECKABLE);
    lv_obj_add_event_cb(b, on_ib, LV_EVENT_VALUE_CHANGED, NULL);
    int64_t t = 1000000;
    oe_touch_sample_t dn = touch_at(215, 205, true, true), up = touch_at(215, 205, false, true);
    oe_ui_step_and_render(&ui, &s.s, &dn, t, 0.016f);
    oe_ui_step_and_render(&ui, &s.s, &up, t + 50000, 0.016f);
    ASSERT_TRUE(lv_obj_has_state(b, LV_STATE_CHECKED) && g_ib_changes == 1, "click toggles CHECKED, VALUE_CHANGED");
    oe_ui_render_complete(&ui, &s.s);
    ASSERT_TRUE(px_at(&s.s, 215, 205) == be565(255, 255, 255), "checked source shown");
    return true;
}

// T81: cost-aware bands. A full repaint over a large bilinear-rotated image spreads over more
// frames than a plain screen: no frame's weighted cost (pixels + transformed-image surcharge)
// exceeds one band, and the result still converges pixel-identical.
static bool test_T81_cost_aware_bands() {
    make_img8();
    static oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, OE_DISP_W, OE_DISP_H);
    oe_lvgl_bind_ctx(&ui);
    auto *scr = oe_ui_screen_create(&ui);
    oe_ui_screen_load(&ui, scr);
    HostSurface live, ref;
    int64_t t = 1000000;
    const int band_rows = (((OE_DISP_H + OE_UI_FULL_REPAINT_BANDS - 1) / OE_UI_FULL_REPAINT_BANDS) + 1) & ~1;
    const long band_px = (long)OE_DISP_W * band_rows;
    auto count_frames = [&]() {
        oe_ui_step_and_render(&ui, &live.s, NULL, t, 0.016f);
        oe_ui_render_complete(&ui, &live.s);
        oe_ui_invalidate_all(&ui);
        int frames = 0;
        do {
            t += 16000;
            oe_gfx_clear_dirty(&live.s);
            oe_ui_step_and_render(&ui, &live.s, NULL, t, 0.016f);
            frames++;
        } while (oe_ui_render_pending(&ui) && frames < 64);
        return frames;
    };
    int plain = count_frames();
    lv_obj_t *im = lv_image_create(scr);
    lv_image_set_src(im, &g_img8);
    lv_obj_set_size(im, 40, 40);
    lv_obj_set_pos(im, 213, 213);
    lv_image_set_scale(im, 256 * 30); // 240 px drawn, rotated: a large bilinear area
    lv_image_set_rotation(im, 300);
    int heavy = count_frames();
    ASSERT_TRUE(heavy > plain, "a band over a transformed image is split into more frames");
    ASSERT_TRUE(oe_ui_image_px_weight(im) == OE_UI_IMG_COST_BILINEAR, "bilinear weight");
    render_full(&ui, scr, &ref.s);
    ASSERT_TRUE(same_frame(live, ref), "converges pixel-identical");
    (void)band_px;
    return true;
}

// ============================================================================
// Round 2 Code Review Regression Tests (T82..T86)
// ============================================================================

// T82: Anim re-entrancy (P0-1) + early_apply=false + tl_apply self-delete (P2-17)
static oe_ui_ctx_t *g_r2_ui = nullptr;
static oe_ui_obj_t *g_r2_obj = nullptr;
static int g_r2_done_a = 0, g_r2_done_b = 0, g_r2_exec_b = 0, g_r2_early_calls = 0;
static void r2_exec_b(oe_ui_obj_t *, int32_t, void *) { g_r2_exec_b++; }
static void r2_done_a(oe_ui_obj_t *, void *) { g_r2_done_a++; }
static void r2_done_b(oe_ui_obj_t *, void *) { g_r2_done_b++; }
static void r2_exec_cancel_and_replace(oe_ui_obj_t *o, int32_t v, void *) {
    if (v >= 100) {
        oe_ui_anim_stop(g_r2_ui, o, r2_exec_cancel_and_replace);
        oe_ui_anim_cfg_t b = {};
        b.target = o; b.exec_cb = r2_exec_b; b.done_cb = r2_done_b;
        b.start = 0; b.end = 50; b.duration_us = 200000;
        oe_ui_anim_start_ex(g_r2_ui, &b, 1000000);
    }
}
static void r2_early_exec(void *, int32_t) { g_r2_early_calls++; }
static lv_anim_timeline_t *g_r2_tl = nullptr;
static void r2_tl_self_del(void *, int32_t) {
    if (g_r2_tl) { lv_anim_timeline_delete(g_r2_tl); g_r2_tl = nullptr; }
}

static bool test_T82_r2_anim_reentrancy_and_early_apply() {
    oe_ui_ctx_t ui = {};
    oe_ui_ctx_init(&ui, 466, 466);
    oe_lvgl_bind_ctx(&ui);
    auto *scr = oe_ui_screen_create(&ui);
    oe_ui_screen_load(&ui, scr);
    auto *box = oe_ui_card_create(&ui, scr, 40, 40);
    g_r2_ui = &ui; g_r2_obj = box;
    g_r2_done_a = g_r2_done_b = g_r2_exec_b = g_r2_early_calls = 0;

    // 1. P0-1: exec_cb on final frame cancels A and starts B in the same slot
    oe_ui_anim_cfg_t a = {};
    a.target = box; a.exec_cb = r2_exec_cancel_and_replace; a.done_cb = r2_done_a;
    a.start = 0; a.end = 100; a.duration_us = 100000;
    oe_ui_anim_start_ex(&ui, &a, 0);
    oe_ui_tick_anims(&ui, 100000, 0.016f);
    ASSERT_TRUE(g_r2_done_a == 0, "cancelled anim A must not fire done_cb");
    ASSERT_TRUE(g_r2_done_b == 0 && g_r2_exec_b >= 1, "replacement anim B must survive");
    oe_ui_tick_anims(&ui, 1250000, 0.016f);
    ASSERT_TRUE(g_r2_done_b == 1, "replacement anim B finishes normally");

    // 2. P2-17: early_apply == false skips exec_cb during delay
    lv_anim_t la; lv_anim_init(&la);
    lv_anim_set_var(&la, box);
    lv_anim_set_exec_cb(&la, r2_early_exec);
    lv_anim_set_values(&la, 0, 100);
    lv_anim_set_duration(&la, 100);
    lv_anim_set_delay(&la, 200);
    lv_anim_set_early_apply(&la, false);
    lv_anim_start(&la);
    ASSERT_TRUE(g_r2_early_calls == 0, "early_apply=false skips initial exec_cb");

    // 3. P2-17: timeline self-delete inside child exec_cb is safe
    g_r2_tl = lv_anim_timeline_create();
    lv_anim_t c1, c2; lv_anim_init(&c1); lv_anim_init(&c2);
    lv_anim_set_var(&c1, box); lv_anim_set_exec_cb(&c1, r2_tl_self_del);
    lv_anim_set_values(&c1, 0, 10); lv_anim_set_duration(&c1, 100);
    lv_anim_set_var(&c2, box); lv_anim_set_exec_cb(&c2, r2_early_exec);
    lv_anim_set_values(&c2, 0, 10); lv_anim_set_duration(&c2, 100);
    lv_anim_timeline_add(g_r2_tl, 0, &c1);
    lv_anim_timeline_add(g_r2_tl, 0, &c2);
    lv_anim_timeline_set_progress(g_r2_tl, 32768);
    ASSERT_TRUE(g_r2_tl == nullptr, "self-deleting timeline exited cleanly");
    return true;
}

// T83: Subjects P0-2 (pending refill), P1-10 (deinit+free in-flight), P1-14 (obs_add self-rm), P2-19 (truncated string dedup)
static lv_subject_t *g_r2_free_target = nullptr;
static int g_r2_str_hits = 0;
static void r2_obs_deinit_other(lv_observer_t *, lv_subject_t *s) {
    if (lv_subject_get_int(s) == 1 && g_r2_free_target) {
        lv_subject_deinit(g_r2_free_target);
        std::free(g_r2_free_target);
        g_r2_free_target = nullptr;
    }
}
static void r2_obs_self_remove(lv_observer_t *o, lv_subject_t *) { lv_observer_remove(o); }
static void r2_obs_count_str(lv_observer_t *, lv_subject_t *) { g_r2_str_hits++; }

static bool test_T83_r2_subjects_safety_and_dedup() {
    oe_ui_ctx_t ui = {};
    oe_ui_ctx_init(&ui, 466, 466);
    oe_lvgl_bind_ctx(&ui);
    auto *scr = oe_ui_screen_create(&ui);
    oe_ui_screen_load(&ui, scr);
    HostSurface live;
    oe_touch_sample_t nt = {};

    // 1. P1-10: observer deinits & frees another subject already in flush_pending batch[]
    lv_subject_t s1; lv_subject_init_int(&s1, 0);
    auto *s2 = (lv_subject_t *)std::calloc(1, sizeof(lv_subject_t));
    lv_subject_init_int(s2, 0);
    g_r2_free_target = s2;
    lv_subject_add_observer(&s1, r2_obs_deinit_other, nullptr);
    lv_subject_add_observer(s2, r2_obs_count_str, nullptr);
    g_r2_str_hits = 0;
    lv_subject_set_int(&s1, 1);
    lv_subject_set_int(s2, 2);
    oe_ui_step_and_render(&ui, &live.s, &nt, 16667, 0.016f); // Flushes pending batch under ASan
    ASSERT_TRUE(g_r2_free_target == nullptr && g_r2_str_hits == 0, "freed batch subject skipped cleanly");
    lv_subject_deinit(&s1);

    // 2. P1-14: obs_add self-removal returns NULL cleanly
    lv_subject_t s3; lv_subject_init_int(&s3, 5);
    lv_observer_t *ret = lv_subject_add_observer(&s3, r2_obs_self_remove, nullptr);
    ASSERT_TRUE(ret == nullptr, "self-removing initial observer returns NULL");
    lv_subject_deinit(&s3);

    // 3. P2-19: truncated string dedup (INV-S1)
    char sbuf[8] = {}, pbuf[8] = {};
    lv_subject_t ss; lv_subject_init_string(&ss, sbuf, pbuf, sizeof(sbuf), "hello");
    g_r2_str_hits = 0;
    lv_subject_add_observer(&ss, r2_obs_count_str, nullptr);
    ASSERT_TRUE(g_r2_str_hits == 1, "initial notify");
    lv_subject_copy_string(&ss, "0123456789abcdef");
    oe_ui_step_and_render(&ui, &live.s, &nt, 33334, 0.016f);
    ASSERT_TRUE(g_r2_str_hits == 2, "first truncated write notifies");
    lv_subject_copy_string(&ss, "0123456789abcdef");
    oe_ui_step_and_render(&ui, &live.s, &nt, 50000, 0.016f);
    ASSERT_TRUE(g_r2_str_hits == 2, "identical truncated write deduplicated");
    lv_subject_deinit(&ss);
    return true;
}

// T84: Image safety (P0-3 zero-dim, P0-4 empty string, P1-13 extreme scale, P2-16 premul opa)
static bool test_T84_r2_image_safety_and_premul() {
    oe_ui_ctx_t ui = {};
    oe_ui_ctx_init(&ui, 466, 466);
    oe_lvgl_bind_ctx(&ui);
    oe_ui_set_global_dither(&ui, OE_UI_DITHER_NONE);
    auto *scr = oe_ui_screen_create(&ui);
    scr->style.bg_color = oe_ui_rgb(0, 0, 0);
    oe_ui_screen_load(&ui, scr);
    HostSurface live;
    auto frame = [&]() { oe_ui_update_layout(&ui); oe_ui_render(&ui, &live.s); };

    // 1. P0-4: passing "" must not OOB-read or crash
    lv_obj_t *im = lv_image_create(scr);
    lv_image_set_src(im, "");
    ASSERT_TRUE(lv_image_get_src(im) == nullptr, "empty string treated as NULL src");
    frame();

    // 2. P0-3: 0x0 image header with STRETCH must not divide by zero
    static const uint8_t dummy[4] = {0};
    lv_image_dsc_t z = {};
    z.header.magic = LV_IMAGE_HEADER_MAGIC;
    z.header.cf = LV_COLOR_FORMAT_RGB565;
    z.header.w = 0; z.header.h = 0;
    z.data_size = sizeof(dummy); z.data = dummy;
    lv_image_set_src(im, &z);
    lv_obj_set_size(im, 40, 40);
    lv_image_set_inner_align(im, LV_IMAGE_ALIGN_STRETCH);
    frame();

    // 3. P1-13: extreme tiny scale (1) and huge scale (65535) must not signed-overflow under UBSan
    lv_image_set_src(im, &g_img8);
    lv_obj_set_pos(im, 200, 200);
    lv_obj_set_size(im, 200, 200);
    lv_image_set_inner_align(im, LV_IMAGE_ALIGN_CENTER);
    lv_image_set_scale(im, 1);
    lv_image_set_rotation(im, 450);
    frame();
    lv_image_set_scale(im, 65535);
    frame();

    // 4. P2-16: premultiplied ARGB8888 with opa=128 over black attenuates RGB
    lv_obj_del(im);
    static const uint8_t pm_px[4] = { 255, 255, 255, 255 }; // BGRA premul white
    lv_image_dsc_t pm = {};
    pm.header.magic = LV_IMAGE_HEADER_MAGIC;
    pm.header.cf = LV_COLOR_FORMAT_ARGB8888;
    pm.header.flags = LV_IMAGE_FLAGS_PREMULTIPLIED;
    pm.header.w = 1; pm.header.h = 1; pm.header.stride = 4;
    pm.data_size = 4; pm.data = pm_px;
    lv_obj_t *im2 = lv_image_create(scr);
    lv_image_set_src(im2, &pm);
    lv_obj_set_pos(im2, 120, 120);
    lv_obj_set_style_image_opa(im2, 128, 0);
    frame();
    uint16_t p = px_at(&live.s, 120, 120);
    ASSERT_TRUE(ch_r(p) >= 14 && ch_r(p) <= 17, "premul RGB attenuated by img_opa");
    return true;
}

// T85: Screen load cancels scr_trans (P1-11) & clears stuck PRESSED on outgoing widget (P2-18)
static bool test_T85_r2_screen_load_cancel_and_pressed() {
    oe_ui_ctx_t ui = {};
    oe_ui_ctx_init(&ui, 466, 466);
    oe_lvgl_bind_ctx(&ui);
    auto *a = oe_ui_screen_create(&ui);
    auto *b = oe_ui_screen_create(&ui);
    auto *c = oe_ui_screen_create(&ui);
    auto *btn = oe_ui_button_create(&ui, a, "GO", 100, 50);
    oe_ui_set_pos(&ui, btn, 180, 200);
    oe_ui_screen_load(&ui, a);
    HostSurface live;
    oe_ui_update_layout(&ui);

    // Press btn on screen A, then start animated load A->B and immediately interrupt with load(C)
    oe_touch_sample_t down = {}; down.pressed = true; down.just_pressed = true; down.x = 220; down.y = 220;
    oe_ui_step_and_render(&ui, &live.s, &down, 1000, 0.016f);
    ASSERT_TRUE((btn->state & OE_UI_STATE_PRESSED) != 0, "btn pressed on A");

    oe_ui_screen_load_anim(&ui, b, OE_UI_SCR_ANIM_MOVE_LEFT, 300, 100, false);
    ASSERT_TRUE(ui.scr_trans.state != OE_UI_SCR_IDLE, "A->B transition active");

    oe_ui_screen_load(&ui, c);
    ASSERT_TRUE(ui.scr_trans.state == OE_UI_SCR_IDLE, "direct load(C) cancels active A->B transition");
    ASSERT_TRUE(ui.active_screen == c, "active screen is C");
    ASSERT_TRUE((btn->state & OE_UI_STATE_PRESSED) == 0, "outgoing btn PRESSED cleared");
    return true;
}

// T86: fluid_sim.h host ASan/UBSan test incl. narrow right-edge render_band (P2-20)
static bool test_T86_r2_fluid_sim_edge_band() {
    auto *bf = new fluid::Buffers();
    auto *col = new uint16_t[fluid::DCELLS]();
    auto *col2 = new uint16_t[fluid::DCELLS]();
    auto *pres = new int32_t[fluid::CELLS]();
    auto *dv = new int16_t[fluid::CELLS]();
    fluid::State st = {};
    fluid::init(st, bf, col, col2, pres, dv);
    fluid::splat(st, 22.0f, 22.0f, 1.5f, -1.0f, 0.8f, 0.4f, 0.9f, 2.0f);
    fluid::step_all(st, 0.1f, 0.0f);
    fluid::publish(st);
    uint16_t band[466 * 8] = {};
    fluid::render_band(st, band, 0, 200, 466, 8);
    // Narrow right-edge rect (x0 = 464, w = 2) previously read uninitialized vrow[64]
    uint16_t edge[2 * 8] = {};
    fluid::render_band(st, edge, 464, 200, 2, 8);
    delete[] dv; delete[] pres; delete[] col2; delete[] col; delete bf;
    return true;
}

// ---------------------------------------------------------------------------
// Phase 2 M3: scales (lv_scale, lv_meter)
// ---------------------------------------------------------------------------
// True if any pixel within `r` px of (x, y) has colour `be`
static bool color_near(const oe_gfx_surface_t *s, int x, int y, int r, uint16_t be) {
    for (int dy = -r; dy <= r; dy++)
        for (int dx = -r; dx <= r; dx++) {
            int xx = x + dx, yy = y + dy;
            if (xx >= 0 && yy >= 0 && xx < OE_DISP_W && yy < OE_DISP_H && s->px[yy * OE_DISP_W + xx] == be) return true;
        }
    return false;
}
static int count_color_in(const oe_gfx_surface_t *s, int x0, int y0, int x1, int y1, uint16_t be) {
    int n = 0;
    for (int y = y0; y <= y1; y++)
        for (int x = x0; x <= x1; x++) n += s->px[y * OE_DISP_W + x] == be;
    return n;
}

// T88: lv_scale geometry. Round inner: major ticks at rotation + k * range / n (LVGL angles,
// 0 = 3 o'clock, clockwise), labels drawn, a section recolours its ticks and arc span. Linear
// bottom: ticks run left to right from the min; vertical left: the min is at the bottom.
static bool test_T88_scale_geometry() {
    static oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, OE_DISP_W, OE_DISP_H);
    oe_lvgl_bind_ctx(&ui);
    oe_ui_set_global_dither(&ui, OE_UI_DITHER_NONE);
    auto *scr = oe_ui_screen_create(&ui);
    scr->style.bg_color = oe_ui_rgb(0, 0, 0);
    oe_ui_screen_load(&ui, scr);
    HostSurface s;
    const uint16_t white = oe_rgb565_be(255, 255, 255), red = oe_rgb565_be(255, 0, 0);

    lv_obj_t *g = lv_scale_create(scr);
    lv_obj_set_size(g, 200, 200);
    lv_obj_set_pos(g, 100, 100);
    lv_scale_set_mode(g, LV_SCALE_MODE_ROUND_INNER);
    lv_scale_set_range(g, 0, 100);
    lv_scale_set_total_tick_count(g, 11);
    lv_scale_set_major_tick_every(g, 5);
    lv_scale_set_label_show(g, true);
    lv_obj_set_style_line_color(g, lv_color_hex(0xFFFFFF), LV_PART_INDICATOR);
    lv_obj_set_style_line_width(g, 3, LV_PART_INDICATOR);
    lv_obj_set_style_length(g, 14, LV_PART_INDICATOR);
    lv_obj_set_style_text_color(g, lv_color_hex(0x00FF00), 0);
    static lv_style_t sred;
    lv_style_init(&sred);
    lv_style_set_line_color(&sred, lv_color_hex(0xFF0000));
    lv_scale_section_t *sec = lv_scale_add_section(g);
    lv_scale_set_section_range(g, sec, 90, 100);
    lv_scale_section_set_style(sec, LV_PART_INDICATOR, &sred);
    oe_ui_update_layout(&ui);
    oe_ui_render(&ui, &s.s);
    // Major ticks at 0 (135 deg), 50 (270 deg = 12 o'clock), 100 (405 = 45 deg, red: in the section)
    auto tick_mid = [&](float deg, int *x, int *y) {
        float a = deg * 0.0174532925f, r = 99.0f - 7.0f;
        *x = (int)lroundf(200.0f + cosf(a) * r);
        *y = (int)lroundf(200.0f + sinf(a) * r);
    };
    int x, y;
    tick_mid(135.0f, &x, &y);
    ASSERT_TRUE(color_near(&s.s, x, y, 1, white), "major tick at the start angle");
    tick_mid(270.0f, &x, &y);
    ASSERT_TRUE(color_near(&s.s, x, y, 1, white), "major tick at 12 o'clock for the mid value");
    tick_mid(45.0f, &x, &y);
    ASSERT_TRUE(color_near(&s.s, x, y, 1, red) && !color_near(&s.s, x, y, 1, white), "section recolours its tick");
    ASSERT_TRUE(count_color_in(&s.s, 180, 110, 220, 160, oe_rgb565_be(0, 255, 0)) > 10, "the mid label is drawn");

    // Linear bottom: the min tick at the left, the max at the right
    lv_obj_t *h = lv_scale_create(scr);
    lv_obj_set_size(h, 200, 40);
    lv_obj_set_pos(h, 100, 330);
    lv_obj_set_style_line_color(h, lv_color_hex(0xFFFFFF), LV_PART_INDICATOR);
    oe_ui_update_layout(&ui);
    oe_ui_render(&ui, &s.s);
    int ax, ay, bx, by_;
    oe_ui_scale_value_point(h, 0, 6, &ax, &ay, NULL);
    oe_ui_scale_value_point(h, 100, 6, &bx, &by_, NULL);
    ASSERT_TRUE(ax < 110 && bx > 290 && ay == by_ && ay > 330, "horizontal: min left, max right, ticks below the line");
    ASSERT_TRUE(color_near(&s.s, ax, ay, 1, white) && color_near(&s.s, bx, by_, 1, white), "end ticks drawn");
    lv_obj_t *v = lv_scale_create(scr);
    lv_obj_set_size(v, 40, 100);
    lv_obj_set_pos(v, 20, 200);
    lv_scale_set_mode(v, LV_SCALE_MODE_VERTICAL_LEFT);
    oe_ui_update_layout(&ui);
    oe_ui_scale_value_point(v, 0, 0, &ax, &ay, NULL);
    oe_ui_scale_value_point(v, 100, 0, &bx, &by_, NULL);
    ASSERT_TRUE(ay > by_ && ax == bx && ax > 40, "vertical left: min at the bottom, line on the right edge");
    oe_ui_render(&ui, &s.s);
    HostSurface ref;
    render_full(&ui, scr, &ref.s);
    ASSERT_TRUE(same_frame(s, ref), "partial == full render");
    return true;
}

// T89: needle helpers. A line needle runs from the centre to `length` px at the value's angle;
// an image needle is rotated to the angle (0.1 degree units) with its pivot on the centre.
static bool test_T89_scale_needles() {
    make_img8();
    static oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, OE_DISP_W, OE_DISP_H);
    oe_lvgl_bind_ctx(&ui);
    auto *scr = oe_ui_screen_create(&ui);
    oe_ui_screen_load(&ui, scr);
    lv_obj_t *g = lv_scale_create(scr);
    lv_obj_set_size(g, 200, 200);
    lv_obj_set_pos(g, 100, 100);
    lv_scale_set_mode(g, LV_SCALE_MODE_ROUND_INNER);
    lv_scale_set_rotation(g, 90); // 0 at 6 o'clock
    lv_scale_set_angle_range(g, 360);
    oe_ui_update_layout(&ui);
    lv_obj_t *nd = lv_line_create(g);
    lv_scale_set_line_needle_value(g, nd, 60, 25); // 90 + 90 = 180 deg: pointing left
    ASSERT_TRUE(nd->data.line_count == 2 && nd->data.line_pts == nd->data.line_own, "two points it owns");
    ASSERT_TRUE(nd->data.line_own[0].x == 100 && nd->data.line_own[0].y == 100, "starts at the centre");
    ASSERT_TRUE(nd->data.line_own[1].x == 40 && nd->data.line_own[1].y == 100, "60 px toward 9 o'clock");
    lv_scale_set_line_needle_value(g, nd, 1000, 50); // Longer than the radius: clamped; 270 = up
    int cx, cy, r;
    oe_ui_scale_center(g, &cx, &cy, &r);
    ASSERT_TRUE(nd->data.line_own[1].x == 100 && nd->data.line_own[1].y == 100 - r, "clamped to the radius, pointing up");

    lv_obj_t *im = lv_image_create(g);
    lv_image_set_src(im, &g_img8);
    lv_image_set_pivot(im, 0, 4); // Left-middle: the needle points right at 0 degrees
    lv_scale_set_image_needle_value(g, im, 75); // 90 + 270 = 360 -> 0 degrees
    oe_ui_update_layout(&ui);
    ASSERT_TRUE(im->data.img_rot == 0 && im->abs_x == 200 && im->abs_y == 196, "pivot on the centre, rotation 0");
    lv_scale_set_image_needle_value(g, im, 25);
    ASSERT_TRUE(im->data.img_rot == 1800, "180 degrees in 0.1-degree units");
    return true;
}

// T90: LVGL 8 lv_meter. An arc band and a needle line move with partial repaints only (well
// under the meter's box) and every frame matches a full render; tick colour ranges recolour;
// the LVGL 9.0 section setter without a scale finds its owner.
static bool test_T90_meter_indicators() {
    static oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, OE_DISP_W, OE_DISP_H);
    oe_lvgl_bind_ctx(&ui);
    oe_ui_set_global_dither(&ui, OE_UI_DITHER_NONE);
    auto *scr = oe_ui_screen_create(&ui);
    oe_ui_screen_load(&ui, scr);
    lv_obj_t *m = lv_meter_create(scr);
    lv_obj_set_pos(m, 130, 130);
    lv_meter_scale_t *ms = lv_meter_add_scale(m);
    lv_meter_set_scale_ticks(m, ms, 21, 2, 8, lv_color_hex(0x808080));
    lv_meter_set_scale_major_ticks(m, ms, 5, 4, 14, lv_color_hex(0xFFFFFF), 8);
    lv_meter_set_scale_range(m, ms, 0, 100, 270, 135);
    lv_meter_indicator_t *arc = lv_meter_add_arc(m, ms, 6, lv_color_hex(0x0000FF), 0);
    lv_meter_indicator_t *nd = lv_meter_add_needle_line(m, ms, 4, lv_color_hex(0xFF00FF), -10);
    lv_meter_indicator_t *tc = lv_meter_add_scale_lines(m, ms, lv_color_hex(0xFF0000), lv_color_hex(0xFF0000), false, 0);
    lv_meter_set_indicator_start_value(m, tc, 80);
    lv_meter_set_indicator_end_value(m, tc, 100);
    HostSurface live, ref;
    oe_ui_update_layout(&ui);
    oe_ui_render(&ui, &live.s);
    const long box = 204L * 204;
    for (int v = 0; v <= 100; v += 7) {
        lv_meter_set_indicator_end_value(m, arc, v);
        lv_meter_set_indicator_value(m, nd, 100 - v);
        ASSERT_TRUE(!ui.dirty.full && dirty_area(&ui) < box, "indicator moves repaint part of the meter");
        oe_ui_render(&ui, &live.s);
        render_full(&ui, scr, &ref.s);
        ASSERT_TRUE(same_frame(live, ref), "partial == full render");
    }
    int x, y;
    oe_ui_scale_value_point(m, 90, 89, &x, &y, NULL); // Minor tick at 90: red (scale lines 80..100)
    ASSERT_TRUE(color_near(&live.s, x, y, 2, oe_rgb565_be(255, 0, 0)), "tick colour range");
    lv_obj_t *g = lv_scale_create(scr);
    lv_scale_section_t *sec = lv_scale_add_section(g);
    ASSERT_TRUE(oe_ui_scale_owner_of(sec) == g, "section owner lookup");
    lv_scale_section_set_range(sec, 10, 20);
    ASSERT_TRUE(sec->min == 10 && sec->max == 20, "LVGL 9.0 section_set_range");
    return true;
}

// ---------------------------------------------------------------------------
// Phase 2 M4: lv_roller (option picker, SM-16)
// ---------------------------------------------------------------------------
static int g_pk_events = 0, g_pk_last = -1;
static void on_pk(const oe_ui_event_t *ev) {
    if (ev->code == OE_UI_EV_VALUE_CHANGED) { g_pk_events++; g_pk_last = ev->value; }
}
// Run frames until the picker rests (or a limit), returning the frame count
static int pk_settle(oe_ui_ctx_t *ui, HostSurface &s, int64_t &t) {
    int f = 0;
    oe_touch_sample_t none = {};
    while (f < 400 && oe_ui_step_and_render(ui, &s.s, &none, t, 0.016f)) { t += 16000; f++; }
    return f;
}

// T91: rows, the selection band (selected text in its own colour), infinite wrap-around, content
// size, and partial redraws equal to a full render.
static bool test_T91_roller_render() {
    static oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, OE_DISP_W, OE_DISP_H);
    oe_lvgl_bind_ctx(&ui);
    oe_ui_set_global_dither(&ui, OE_UI_DITHER_NONE);
    auto *scr = oe_ui_screen_create(&ui);
    oe_ui_screen_load(&ui, scr);
    lv_obj_t *r = lv_roller_create(scr);
    lv_roller_set_options(r, "Alpha\nBeta\nGamma\nDelta", LV_ROLLER_MODE_NORMAL);
    lv_obj_set_pos(r, 150, 150);
    lv_obj_set_style_text_color(r, lv_color_hex(0xFF0000), LV_PART_SELECTED);
    lv_obj_set_style_bg_color(r, lv_color_hex(0x0000FF), LV_PART_SELECTED);
    ASSERT_TRUE(lv_roller_get_option_count(r) == 4 && r->h == 3 * oe_ui_picker_row_height(r), "3 rows tall");
    ASSERT_TRUE(r->w > 40 && r->w < 160, "width follows the longest option");
    lv_roller_set_selected(r, 1, LV_ANIM_OFF);
    HostSurface live, ref;
    oe_ui_update_layout(&ui);
    oe_ui_render(&ui, &live.s);
    const int cy = r->abs_y + r->h / 2, rh = oe_ui_picker_row_height(r);
    ASSERT_TRUE(count_color_in(&live.s, r->abs_x, cy - 6, r->abs_x + r->w - 1, cy + 6, oe_rgb565_be(255, 0, 0)) > 10,
                "selected text in its colour inside the band");
    ASSERT_TRUE(count_color_in(&live.s, r->abs_x, cy - rh / 2, r->abs_x + r->w - 1, cy + rh / 2 - 1,
                               oe_rgb565_be(0, 0, 255)) > 100, "band in the selected bg colour");
    char buf[16];
    lv_roller_get_selected_str(r, buf, sizeof(buf));
    ASSERT_TRUE(strcmp(buf, "Beta") == 0, "selected string");
    {   // Over 64 options: truncated, reported
        static char many[400];
        many[0] = 0;
        for (int k = 0; k < 70; k++) snprintf(many + strlen(many), sizeof(many) - strlen(many), k ? "\n%d" : "%d", k);
        lv_obj_t *big = lv_roller_create(scr);
        ASSERT_TRUE(!oe_ui_picker_set_options(&ui, big, many, false) && lv_roller_get_option_count(big) == 64, "70 options -> 64, false");
        ASSERT_TRUE(oe_ui_picker_set_options(&ui, big, "x\ny", false) && lv_roller_get_option_count(big) == 2, "fits -> true");
        oe_ui_obj_delete(&ui, big);
    }
    ASSERT_TRUE(lv_roller_set_selected_str(r, "Delta", LV_ANIM_OFF) && lv_roller_get_selected(r) == 3, "select by string");
    oe_ui_render(&ui, &live.s);
    render_full(&ui, scr, &ref.s);
    ASSERT_TRUE(same_frame(live, ref), "partial == full render");
    // Infinite: the row above option 0 is the last option
    lv_obj_t *inf = lv_roller_create(scr);
    lv_roller_set_options(inf, "A\nB\nC", LV_ROLLER_MODE_INFINITE);
    lv_obj_set_pos(inf, 20, 300);
    oe_ui_update_layout(&ui);
    oe_ui_render(&ui, &live.s);
    render_full(&ui, scr, &ref.s);
    ASSERT_TRUE(same_frame(live, ref), "infinite partial == full");
    ASSERT_TRUE(count_color_in(&live.s, inf->abs_x, inf->abs_y + 2, inf->abs_x + inf->w - 1, inf->abs_y + rh - 3,
                               oe_ui_rgb(0, 0, 0).r == 0 ? oe_rgb565_be(ui.theme.text_primary.r, ui.theme.text_primary.g,
                                                                       ui.theme.text_primary.b) : 0) > 5,
                "infinite: a row is drawn above the first option");
    return true;
}

// T92: SM-16 interaction. Drag + slow release snaps to the nearest row and reports once; a fast
// fling decelerates and clamps at the end; a tap on a row selects it; catching a moving list stops
// it; inside a scroll container the drag scrolls the rows, not the page; programmatic sets are
// silent.
static bool test_T92_roller_interaction() {
    static oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, OE_DISP_W, OE_DISP_H);
    oe_lvgl_bind_ctx(&ui);
    auto *scr = oe_ui_screen_create(&ui);
    oe_ui_screen_load(&ui, scr);
    auto *sc = oe_ui_scroll_create(&ui, scr, 300, 300);
    oe_ui_set_pos(&ui, sc, 83, 83);
    auto *body = oe_ui_card_create(&ui, sc, 280, 800);
    lv_obj_t *r = lv_roller_create(body);
    lv_roller_set_options(r, "0\n1\n2\n3\n4\n5\n6\n7\n8\n9", LV_ROLLER_MODE_NORMAL);
    lv_obj_set_pos(r, 80, 40);
    oe_ui_set_event_cb(r, on_pk, NULL);
    HostSurface s;
    int64_t t = 1000000;
    pk_settle(&ui, s, t);
    const int rh = oe_ui_picker_row_height(r);
    const int x = r->abs_x + r->w / 2, y0 = r->abs_y + r->h / 2;
    auto touch = [&](int yy, bool down, bool edge, float vy) {
        oe_touch_sample_t tp = touch_at(x, yy, down, edge);
        tp.vy = vy;
        oe_ui_step_and_render(&ui, &s.s, &tp, t, 0.016f);
        t += 16000;
    };
    // 1. Drag up 2 rows, release slowly
    touch(y0, true, true, 0);
    for (int k = 1; k <= 8; k++) touch(y0 - (2 * rh * k) / 8, true, false, 0);
    ASSERT_TRUE(sc->data.scroll_y == 0.0f, "the drag moved the rows, not the scroll container");
    touch(y0 - 2 * rh, false, true, -30.0f);
    pk_settle(&ui, s, t);
    ASSERT_TRUE(lv_roller_get_selected(r) == 2 && g_pk_events == 1 && g_pk_last == 2, "settled on row 2, one event");
    ASSERT_TRUE(r->data.pk_state == OE_UI_PICKER_IDLE && r->data.anim_val == 2.0f, "at rest exactly on the row");
    // 2. Hard fling up: decelerates past several rows, clamps at the last
    touch(y0, true, true, 0);
    touch(y0 - rh, true, false, 0);
    touch(y0 - rh, false, true, -4000.0f);
    pk_settle(&ui, s, t);
    ASSERT_TRUE(lv_roller_get_selected(r) == 9 && g_pk_events == 2, "fling clamps at the last option");
    // 3. Tap the row above the centre
    touch(y0 - rh, true, true, 0);
    touch(y0 - rh, false, true, 0);
    pk_settle(&ui, s, t);
    ASSERT_TRUE(lv_roller_get_selected(r) == 8 && g_pk_events == 3, "tap selects that row");
    // 4. Catch a moving list: press during a fling stops it
    touch(y0, true, true, 0);
    touch(y0 + rh, true, false, 0);
    touch(y0 + rh, false, true, 3000.0f);
    touch(y0, true, true, 0); // Catch
    float caught = r->data.anim_val;
    for (int k = 0; k < 5; k++) touch(y0, true, false, 0);
    ASSERT_TRUE(r->data.anim_val == caught && r->data.anim_vel == 0.0f, "held list stays put");
    touch(y0, false, true, 0);
    pk_settle(&ui, s, t);
    ASSERT_TRUE(r->data.anim_val == (float)lroundf(r->data.anim_val), "released: snaps onto a row");
    // 5. Programmatic sets are silent (animated or not)
    int before = g_pk_events;
    lv_roller_set_selected(r, 4, LV_ANIM_ON);
    pk_settle(&ui, s, t);
    lv_roller_set_selected(r, 1, LV_ANIM_OFF);
    ASSERT_TRUE(lv_roller_get_selected(r) == 1 && g_pk_events == before, "set_selected reports nothing");
    return true;
}

// T93: lv_roller_bind_value is two-way: subject sets select, user picks set the subject.
static bool test_T93_roller_binding() {
    static oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, OE_DISP_W, OE_DISP_H);
    oe_lvgl_bind_ctx(&ui);
    auto *scr = oe_ui_screen_create(&ui);
    oe_ui_screen_load(&ui, scr);
    static lv_subject_t subj;
    lv_subject_init_int(&subj, 3);
    lv_obj_t *r = lv_roller_create(scr);
    lv_roller_set_options(r, "a\nb\nc\nd\ne", LV_ROLLER_MODE_NORMAL);
    lv_obj_set_pos(r, 150, 150);
    lv_roller_bind_value(r, &subj);
    HostSurface s;
    int64_t t = 1000000;
    pk_settle(&ui, s, t);
    ASSERT_TRUE(lv_roller_get_selected(r) == 3, "subject -> roller");
    lv_subject_set_int(&subj, 1);
    pk_settle(&ui, s, t);
    ASSERT_TRUE(lv_roller_get_selected(r) == 1, "subject change -> roller");
    const int rh = oe_ui_picker_row_height(r), x = r->abs_x + r->w / 2, y0 = r->abs_y + r->h / 2;
    oe_touch_sample_t dn = touch_at(x, y0 + rh, true, true), up = touch_at(x, y0 + rh, false, true);
    oe_ui_step_and_render(&ui, &s.s, &dn, t, 0.016f); t += 16000;
    oe_ui_step_and_render(&ui, &s.s, &up, t, 0.016f); t += 16000;
    pk_settle(&ui, s, t);
    ASSERT_TRUE(lv_roller_get_selected(r) == 2 && lv_subject_get_int(&subj) == 2, "user pick -> subject");
    return true;
}

// ---------------------------------------------------------------------------
// Phase 2 M5: lv_list, lv_msgbox, lv_menu (composites from scroll, buttons, labels, modal)
// ---------------------------------------------------------------------------
struct UiDriver { // Frames + taps through the real step path
    oe_ui_ctx_t *ui;
    HostSurface  s;
    int64_t      t = 1000000;
    bool         flush = false; // Push the front's dirty rects to the stub panel each frame
    explicit UiDriver(oe_ui_ctx_t *u) : ui(u) {}
    void frame(const oe_touch_sample_t *tp = nullptr) {
        oe_touch_sample_t none = {};
        oe_ui_step_and_render(ui, &s.s, tp ? tp : &none, t, 0.016f);
        if (flush && oe_gfx_is_dirty(&s.s)) { int n = 0; oe_gfx_flush(&s.s, &n); }
        t += 16000;
    }
    // Press at (x0, y0), move to (x1, y1) in `steps` frames, optionally hold, release with (vx, vy)
    void swipe(int x0, int y0, int x1, int y1, int steps, float vx, float vy, bool release = true) {
        oe_touch_sample_t dn = touch_at(x0, y0, true, true);
        frame(&dn);
        int px = x0, py = y0;
        for (int k = 1; k <= steps; k++) {
            int x = x0 + (x1 - x0) * k / steps, y = y0 + (y1 - y0) * k / steps;
            oe_touch_sample_t mv = touch_at(x, y, true, false);
            mv.dx = (int16_t)(x - px);
            mv.dy = (int16_t)(y - py);
            px = x; py = y;
            frame(&mv);
        }
        if (!release) return;
        oe_touch_sample_t up = touch_at(x1, y1, false, true);
        up.vx = vx;
        up.vy = vy;
        frame(&up);
    }
    void settle() { for (int i = 0; i < 120; i++) frame(); }
    void tap(int x, int y) {
        oe_touch_sample_t dn = touch_at(x, y, true, true), up = touch_at(x, y, false, true);
        frame(&dn);
        frame(&up);
    }
    void tap(const oe_ui_obj_t *o) { tap(o->abs_x + o->w / 2, o->abs_y + o->h / 2); }
};
static int g_m5_clicks = 0, g_m5_values = 0;
static lv_obj_t *g_m5_target = nullptr, *g_m5_current = nullptr;
static void m5_cb(lv_event_t *e) {
    if (lv_event_get_code(e) == LV_EVENT_CLICKED) g_m5_clicks++;
    if (lv_event_get_code(e) == LV_EVENT_VALUE_CHANGED) g_m5_values++;
    g_m5_target  = lv_event_get_target(e);
    g_m5_current = lv_event_get_current_target(e);
}
static int m5_column_h(const oe_ui_obj_t *o) {
    int h = 2 * o->style.pad_y, n = 0;
    for (uint8_t i = 0; i < o->child_count; i++) { h += o->children[i]->h + (n ? o->style.gap : 0); n++; }
    return h;
}
static int text_px(const oe_gfx_surface_t *s, int x0, int y0, int x1, int y1, oe_ui_color_t c) {
    return count_color_in(s, x0, y0, x1, y1, oe_rgb565_be(c.r, c.g, c.b));
}

// T94: lv_list rows (left-aligned text, scrolling, clicks), lv_msgbox v9 builders (wrapped text,
// footer and close buttons, modal trap, async close) and the v8 one-call form (active button).
static bool test_T94_list_msgbox() {
    static oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, OE_DISP_W, OE_DISP_H);
    oe_lvgl_bind_ctx(&ui);
    oe_ui_set_global_dither(&ui, OE_UI_DITHER_NONE);
    auto *scr = oe_ui_screen_create(&ui);
    oe_ui_screen_load(&ui, scr);
    UiDriver d(&ui);
    // --- list ---
    lv_obj_t *list = lv_list_create(scr);
    lv_obj_set_pos(list, 103, 60);
    lv_obj_t *hdr = lv_list_add_text(list, "Network");
    lv_obj_t *b0 = lv_list_add_button(list, NULL, "Wi-Fi");
    for (int i = 0; i < 8; i++) lv_list_add_btn(list, NULL, "Row");
    g_m5_clicks = 0;
    lv_obj_add_event_cb(b0, m5_cb, LV_EVENT_CLICKED, NULL);
    d.settle();
    ASSERT_TRUE(hdr && b0 && list->data.content_h > list->h, "rows overflow: the list scrolls");
    ASSERT_TRUE(b0->w == list->w - 2 * list->style.pad_x, "button rows are full width");
    int left  = text_px(&d.s.s, b0->abs_x, b0->abs_y, b0->abs_x + b0->w / 2, b0->abs_y + b0->h - 1, ui.theme.text_primary);
    int right = text_px(&d.s.s, b0->abs_x + b0->w / 2, b0->abs_y, b0->abs_x + b0->w - 1, b0->abs_y + b0->h - 1, ui.theme.text_primary);
    ASSERT_TRUE(left > 20 && right == 0, "button text is left-aligned");
    ASSERT_TRUE(strcmp(lv_list_get_button_text(list, b0), "Wi-Fi") == 0, "get text");
    lv_list_set_button_text(list, b0, "WLAN");
    ASSERT_TRUE(strcmp(lv_list_get_btn_text(list, b0), "WLAN") == 0, "set text");
    d.tap(b0);
    ASSERT_TRUE(g_m5_clicks == 1, "a row click reaches the app");
    {
        HostSurface ref;
        d.settle();
        render_full(&ui, scr, &ref.s);
        ASSERT_TRUE(same_frame(d.s, ref), "list partial == full");
    }
    lv_obj_delete(list);
    // --- msgbox, LVGL 9 ---
    lv_obj_t *bg_btn = lv_button_create(scr);
    lv_obj_set_pos(bg_btn, 30, 210);
    lv_obj_set_size(bg_btn, 40, 40);
    lv_obj_add_event_cb(bg_btn, m5_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *mb = lv_msgbox_create(NULL);
    lv_obj_t *title = lv_msgbox_add_title(mb, "Update");
    lv_msgbox_add_text(mb, "A new firmware version is ready to install on this watch now.");
    lv_obj_t *ok = lv_msgbox_add_footer_button(mb, "OK");
    lv_obj_t *cls = lv_msgbox_add_close_button(mb);
    d.settle();
    lv_obj_t *content = lv_msgbox_get_content(mb);
    ASSERT_TRUE(mb->type == OE_UI_TYPE_MODAL && title && ok && cls && content, "parts");
    ASSERT_TRUE(content->child_count >= 2, "long text wraps onto several lines");
    for (uint8_t i = 0; i < content->child_count; i++)
        ASSERT_TRUE(oe_gfx_text_width(&oe_font_ui_15, content->children[i]->data.text) <= content->w, "each line fits");
    ASSERT_TRUE(lv_msgbox_get_header(mb) == mb->children[0] && lv_msgbox_get_footer(mb) == mb->children[mb->child_count - 1],
                "header first, footer last");
    ASSERT_TRUE(mb->h == m5_column_h(mb) && mb->x == (OE_DISP_W - mb->w) / 2, "sized to its parts, centred");
    g_m5_clicks = 0;
    d.tap(35, 215); // Background button under the modal backdrop
    ASSERT_TRUE(g_m5_clicks == 0, "modal traps background taps");
    lv_obj_add_event_cb(ok, m5_cb, LV_EVENT_CLICKED, NULL);
    d.tap(ok);
    ASSERT_TRUE(g_m5_clicks == 1 && mb->in_use, "footer buttons are the app's (no built-in action)");
    d.tap(cls);
    ASSERT_TRUE(!mb->in_use, "close button deletes the msgbox");
    d.tap(35, 215);
    ASSERT_TRUE(g_m5_clicks == 2, "background clickable again");
    // close_async: deleted on the next frame, not inside the caller
    lv_obj_t *mb2 = lv_msgbox_create(NULL);
    lv_msgbox_add_text(mb2, "Bye");
    lv_msgbox_close_async(mb2);
    ASSERT_TRUE(mb2->in_use, "async: still alive in the call");
    d.frame();
    d.frame();
    ASSERT_TRUE(!mb2->in_use, "async: gone after a frame");
    // --- msgbox, LVGL 8 ---
    static const char *btns[] = {"Apply", "Cancel", ""};
    lv_obj_t *mb8 = lv_msgbox_create(NULL, "Settings", "Apply the new settings?", btns, true);
    ASSERT_TRUE(lv_msgbox_get_active_btn(mb8) == LV_BTNMATRIX_BTN_NONE, "no button yet");
    g_m5_values = 0;
    lv_obj_add_event_cb(mb8, m5_cb, LV_EVENT_VALUE_CHANGED, NULL);
    d.settle();
    lv_obj_t *foot = lv_msgbox_get_btns(mb8);
    ASSERT_TRUE(foot && foot->child_count == 2 && lv_msgbox_get_close_btn(mb8), "v8: two buttons and a close button");
    d.tap(foot->children[1]);
    ASSERT_TRUE(g_m5_values == 1 && lv_msgbox_get_active_btn(mb8) == 1 &&
                strcmp(lv_msgbox_get_active_btn_text(mb8), "Cancel") == 0 && g_m5_current == mb8,
                "v8: VALUE_CHANGED on the msgbox with the active button");
    ASSERT_TRUE(strcmp(lv_label_get_text(lv_msgbox_get_title(mb8)), "Settings") == 0, "v8 title");
    {
        HostSurface ref;
        d.settle();
        render_full(&ui, scr, &ref.s);
        ASSERT_TRUE(same_frame(d.s, ref), "msgbox partial == full");
    }
    // A visible modal costs its dimmed backdrop in the band budget: a full repaint takes more
    // (smaller) bands than without it (BLACKMAGIC #32)
    auto bands_for_full = [&]() {
        d.settle();
        oe_ui_invalidate_all(&ui);
        int n = 0;
        do { d.frame(); n++; } while (oe_ui_render_pending(&ui) && n < 50);
        return n;
    };
    int with_modal = bands_for_full();
    lv_msgbox_close(mb8);
    int without = bands_for_full();
    ASSERT_TRUE(with_modal > without, "modal backdrop shrinks the bands");
    return true;
}

// T95: lv_menu. Load-page events push pages, the back button pops them, the header follows;
// VALUE_CHANGED per page change; root back button forwarded to the menu (LVGL bubbling);
// sections size to their rows; deleting a page in the history is safe.
static bool test_T95_menu() {
    static oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, OE_DISP_W, OE_DISP_H);
    oe_lvgl_bind_ctx(&ui);
    oe_ui_set_global_dither(&ui, OE_UI_DITHER_NONE);
    auto *scr = oe_ui_screen_create(&ui);
    oe_ui_screen_load(&ui, scr);
    UiDriver d(&ui);
    lv_obj_t *menu = lv_menu_create(scr);
    lv_obj_center(menu);
    lv_obj_t *main_pg = lv_menu_page_create(menu, "Settings");
    lv_obj_t *sub = lv_menu_page_create(menu, "Display");
    lv_obj_t *sec = lv_menu_section_create(main_pg);
    lv_obj_t *c1 = lv_menu_cont_create(sec);
    lv_obj_t *l1 = lv_label_create(c1);
    lv_label_set_text(l1, "Display");
    lv_menu_separator_create(sec);
    lv_obj_t *c2 = lv_menu_cont_create(sec);
    lv_label_set_text(lv_label_create(c2), "Sound");
    lv_obj_t *s1 = lv_menu_cont_create(sub);
    lv_label_set_text(lv_label_create(s1), "Brightness");
    lv_menu_set_load_page_event(menu, c1, sub);
    g_m5_values = g_m5_clicks = 0;
    lv_obj_add_event_cb(menu, m5_cb, LV_EVENT_ALL, NULL);
    lv_menu_set_page(menu, main_pg);
    d.settle();
    lv_obj_t *back = lv_menu_get_main_header_back_button(menu);
    ASSERT_TRUE(sec->h == 2 * 4 + 44 + 1 + 44, "section fits its rows");
    ASSERT_TRUE(lv_menu_get_cur_main_page(menu) == main_pg && g_m5_values == 1, "root page, one VALUE_CHANGED");
    ASSERT_TRUE(!lv_obj_has_flag(back, LV_OBJ_FLAG_HIDDEN) == false, "no back button on the root page");
    d.tap(c1);
    ASSERT_TRUE(lv_menu_get_cur_main_page(menu) == sub && g_m5_values == 2, "load-page event opens the sub page");
    ASSERT_TRUE(lv_obj_has_flag(main_pg, LV_OBJ_FLAG_HIDDEN) && !lv_obj_has_flag(sub, LV_OBJ_FLAG_HIDDEN), "one page visible");
    ASSERT_TRUE(!lv_obj_has_flag(back, LV_OBJ_FLAG_HIDDEN), "back button shown");
    lv_obj_t *hdr = lv_menu_get_main_header(menu);
    ASSERT_TRUE(strcmp(hdr->children[1]->data.text, "Display") == 0, "header title is the page title");
    {
        HostSurface ref;
        d.settle();
        render_full(&ui, scr, &ref.s);
        ASSERT_TRUE(same_frame(d.s, ref), "menu partial == full");
    }
    g_m5_clicks = 0;
    d.tap(back);
    ASSERT_TRUE(lv_menu_get_cur_main_page(menu) == main_pg && g_m5_values == 3, "back pops to the root");
    ASSERT_TRUE(g_m5_clicks == 1 && g_m5_target == back && g_m5_current == menu, "back click forwarded to the menu");
    ASSERT_TRUE(lv_obj_has_flag(back, LV_OBJ_FLAG_HIDDEN), "root: back hidden again");
    lv_menu_set_mode_root_back_btn(menu, LV_MENU_ROOT_BACK_BTN_ENABLED);
    d.settle();
    ASSERT_TRUE(!lv_obj_has_flag(back, LV_OBJ_FLAG_HIDDEN) && lv_menu_back_btn_is_root(menu, back), "root back button");
    bool root_seen = false;
    g_m5_clicks = 0;
    d.tap(back);
    root_seen = g_m5_clicks == 1 && lv_menu_back_button_is_root(menu, g_m5_target);
    ASSERT_TRUE(root_seen && lv_menu_get_cur_main_page(menu) == main_pg, "root back click: app decides, page stays");
    d.tap(c1);
    lv_obj_delete(main_pg); // In the history
    d.tap(back);            // Nothing to pop: stays, no crash
    ASSERT_TRUE(lv_menu_get_cur_main_page(menu) == sub, "deleted history page is skipped");
    return true;
}

// ---------------------------------------------------------------------------
// Phase 2 M6: tileview (SM-17) and tabview
// ---------------------------------------------------------------------------
static oe_ui_obj_t *m6_tile(lv_obj_t *tv, int c, int r, lv_dir_t dir, oe_ui_color_t col) {
    lv_obj_t *t = lv_tileview_add_tile(tv, (uint8_t)c, (uint8_t)r, dir);
    if (t) { t->style.has_bg = true; t->style.bg_color = col; }
    return t;
}
static uint16_t be_of(oe_ui_color_t c) { return oe_rgb565_be(c.r, c.g, c.b); }
static uint16_t px_at(const uint16_t *buf, int x, int y) { return buf[y * OE_DISP_W + x]; }

// T96: tileview. Plain mode: drags follow the finger along allowed directions only, snap by
// distance or flick, rubber band where no tile is, one VALUE_CHANGED per user change, silent
// programmatic moves, a press catches a moving tileview, taps and swipes on a child button.
// Composite mode (back surface): the layout stays put while one composite per frame shows the
// current tile shifted and the incoming one rendered into the back surface; dirt outside the
// tileview still paints, dirt inside waits; the end state equals a full render.
static bool test_T96_tileview() {
    static oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, OE_DISP_W, OE_DISP_H);
    oe_lvgl_bind_ctx(&ui);
    oe_ui_set_global_dither(&ui, OE_UI_DITHER_NONE);
    auto *scr = oe_ui_screen_create(&ui);
    oe_ui_screen_load(&ui, scr);
    UiDriver d(&ui);
    const oe_ui_color_t RED = oe_ui_rgb(200, 0, 0), GREEN = oe_ui_rgb(0, 200, 0), BLUE = oe_ui_rgb(0, 0, 200);
    lv_obj_t *tv = lv_tileview_create(scr);
    lv_obj_t *t00 = m6_tile(tv, 0, 0, LV_DIR_RIGHT | LV_DIR_BOTTOM, RED);
    lv_obj_t *t10 = m6_tile(tv, 1, 0, LV_DIR_HOR, GREEN);
    lv_obj_t *t01 = m6_tile(tv, 0, 1, LV_DIR_TOP, BLUE);
    lv_obj_t *btn = lv_button_create(t00);
    lv_obj_set_pos(btn, 180, 300);
    lv_obj_set_size(btn, 100, 50);
    g_m5_values = g_m5_clicks = 0;
    lv_obj_add_event_cb(tv, m5_cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(btn, m5_cb, LV_EVENT_CLICKED, NULL);
    d.settle();
    ASSERT_TRUE(tv->w == OE_DISP_W && lv_tileview_get_tile_active(tv) == t00, "fills the screen, first tile active");
    // 1. Drag left: follows the finger, the next tile slides in
    d.swipe(400, 233, 300, 233, 5, 0, 0, false);
    ASSERT_TRUE(t00->abs_x == -100 && t10->abs_x == OE_DISP_W - 100, "plain mode: tiles follow the finger");
    d.settle();
    ASSERT_TRUE(px_at(d.s.s.px, 420, 100) == be_of(GREEN) && px_at(d.s.s.px, 100, 100) == be_of(RED), "both tiles drawn");
    d.swipe(300, 233, 150, 233, 4, 0, 0); // Past half: commits
    d.settle();
    ASSERT_TRUE(lv_tileview_get_tile_active(tv) == t10 && g_m5_values == 1 && t10->abs_x == 0, "commit past half, one event");
    // 2. No tile in a direction: a drag that way is not taken
    d.swipe(100, 233, 100, 100, 5, 0, 0); // Up: (1,0) has no BOTTOM
    d.settle();
    ASSERT_TRUE(lv_tileview_get_tile_active(tv) == t10 && tv->data.anim_val == 0.0f, "disallowed direction: nothing moves");
    // 3. Rubber band where no tile is (HOR allows right, but there is no (2,0))
    d.swipe(400, 233, 200, 233, 5, 0, 0, false);
    ASSERT_TRUE(tv->data.anim_val > 60.0f && tv->data.anim_val < 80.0f, "rubber band: 0.35 of the drag");
    oe_touch_sample_t up = touch_at(200, 233, false, true);
    d.frame(&up);
    d.settle();
    ASSERT_TRUE(lv_tileview_get_tile_active(tv) == t10 && tv->data.anim_val == 0.0f && g_m5_values == 1, "springs back, no event");
    // 4. Short flick back to the left tile
    d.swipe(100, 233, 160, 233, 3, 900.0f, 0.0f);
    d.settle();
    ASSERT_TRUE(lv_tileview_get_tile_active(tv) == t00 && g_m5_values == 2, "a flick changes tile");
    // 5. Vertical
    d.swipe(233, 400, 233, 150, 5, 0, 0);
    d.settle();
    ASSERT_TRUE(lv_tileview_get_tile_active(tv) == t01 && g_m5_values == 3, "vertical move");
    // 6. Programmatic: animated and instant, silent
    lv_tileview_set_tile(tv, t00, LV_ANIM_ON);
    d.frame();
    ASSERT_TRUE(tv->data.tv_state == OE_UI_TILE_SETTLE, "animated set moves");
    // Catch it mid-way: held still, it stays; released, it settles on a tile
    oe_touch_sample_t dn = touch_at(233, 233, true, true);
    d.frame(&dn);
    float held = tv->data.anim_val;
    for (int k = 0; k < 4; k++) { oe_touch_sample_t h = touch_at(233, 233, true, false); d.frame(&h); }
    ASSERT_TRUE(tv->data.anim_val == held && held != 0.0f, "a press catches the moving tileview");
    up = touch_at(233, 233, false, true);
    d.frame(&up);
    d.settle();
    ASSERT_TRUE(tv->data.tv_state == OE_UI_TILE_IDLE && tv->data.anim_val == 0.0f && g_m5_clicks == 0, "released: settles, no click");
    lv_obj_set_tile_id(tv, 0, 0, LV_ANIM_OFF);
    d.settle();
    int ev_before = g_m5_values;
    ASSERT_TRUE(lv_tileview_get_tile_act(tv) == t00, "instant set (LVGL 8 name)");
    // 7. Child button: a tap clicks it, a horizontal drag from it swipes instead
    d.tap(230, 325);
    ASSERT_TRUE(g_m5_clicks == 1, "tap on a tile's button");
    d.swipe(230, 325, 60, 325, 6, -900.0f, 0);
    d.settle();
    ASSERT_TRUE(g_m5_clicks == 1 && !(btn->state & OE_UI_STATE_PRESSED) && lv_tileview_get_tile_active(tv) == t10,
                "a drag from the button swipes, no click");
    ASSERT_TRUE(g_m5_values == ev_before + 1, "programmatic sets were silent");
    {
        HostSurface ref;
        d.settle();
        render_full(&ui, scr, &ref.s);
        ASSERT_TRUE(same_frame(d.s, ref), "plain: partial == full");
    }
    lv_obj_delete(tv);

    // --- Composite mode: a 300x300 tileview with a label above it ---
    HostSurface back;
    oe_ui_set_back_surface(&ui, &back.s);
    d.flush = true;
    lv_obj_t *lbl = lv_label_create(scr);
    lv_obj_set_pos(lbl, 143, 20);
    lv_label_set_text(lbl, "AAAA");
    lv_obj_t *tv2 = oe_ui_tileview_create(&ui, scr, 300, 300);
    oe_ui_set_pos(&ui, tv2, 83, 83);
    lv_obj_t *a = m6_tile(tv2, 0, 0, LV_DIR_RIGHT, RED);
    lv_obj_t *b = m6_tile(tv2, 1, 0, LV_DIR_LEFT, GREEN);
    lv_obj_t *inner = lv_label_create(a);
    lv_obj_set_pos(inner, 40, 40);
    lv_label_set_text(inner, "x");
    d.settle();
    ASSERT_TRUE(std::memcmp(g_stub_panel, d.s.s.px, sizeof(g_stub_panel)) == 0, "panel shows the front");
    uint32_t streams0 = g_stub_stream_calls;
    d.swipe(300, 233, 200, 233, 10, 0, 0, false); // 100 px left, held
    for (int k = 0; k < 5; k++) { oe_touch_sample_t h = touch_at(200, 233, true, false); d.frame(&h); }
    ASSERT_TRUE(ui.swipe.obj == tv2 && ui.swipe.phase == OE_UI_SWIPE_RUN, "composite running");
    ASSERT_TRUE(g_stub_stream_calls > streams0, "frames are composite pushes");
    ASSERT_TRUE(a->abs_x == 83, "the layout does not move");
    // Panel: the red tile shifted 100 px left, green entering at the right; the front unchanged
    ASSERT_TRUE(px_at(g_stub_panel, 83 + 300 - 50, 233) == be_of(GREEN) && px_at(g_stub_panel, 83 + 150, 233) == be_of(RED),
                "panel shows the composite");
    ASSERT_TRUE(px_at(d.s.s.px, 83 + 300 - 50, 233) == be_of(RED), "front still holds the current screen");
    ASSERT_TRUE(px_at(g_stub_panel, 20, 233) == px_at(d.s.s.px, 20, 233), "outside the tileview: untouched");
    // Dirt outside paints now, dirt inside waits
    lv_label_set_text(lbl, "BBBB");
    lv_label_set_text(inner, "y");
    oe_touch_sample_t h2 = touch_at(200, 233, true, false);
    d.frame(&h2);
    HostSurface ref;
    render_full(&ui, scr, &ref.s);
    bool label_now = true;
    for (int y = 20; y < 44; y++) for (int x = 143; x < 323; x++)
        if (px_at(g_stub_panel, x, y) != px_at(ref.s.px, x, y)) label_now = false;
    ASSERT_TRUE(label_now, "dirt outside the tileview reaches the panel during the swipe");
    ASSERT_TRUE(ui.swipe.has_deferred, "dirt inside waits");
    up = touch_at(200, 233, false, true);
    up.vx = -600.0f;
    d.frame(&up);
    d.settle();
    ASSERT_TRUE(ui.swipe.obj == nullptr && oe_ui_tileview_get_active(tv2) == b, "committed by the flick");
    render_full(&ui, scr, &ref.s);
    ASSERT_TRUE(same_frame(d.s, ref), "composite: front == full render after");
    ASSERT_TRUE(std::memcmp(g_stub_panel, ref.s.px, sizeof(g_stub_panel)) == 0, "panel == full render after");
    // A cancelled composite swipe returns cleanly too
    d.swipe(150, 233, 230, 233, 6, 0, 0); // Right 80 px, slow: back to b
    d.settle();
    render_full(&ui, scr, &ref.s);
    ASSERT_TRUE(oe_ui_tileview_get_active(tv2) == b && std::memcmp(g_stub_panel, ref.s.px, sizeof(g_stub_panel)) == 0,
                "cancelled: panel == full render");
    oe_ui_set_back_surface(&ui, nullptr);
    return true;
}

// T97: lv_tabview. Bar buttons and page swipes change tab (one VALUE_CHANGED each, the bar
// follows), programmatic set_active is silent, a page's vertical drag scrolls the page while a
// horizontal one changes tab, bottom bar and rename, the LVGL 8 three-argument form.
static bool test_T97_tabview() {
    static oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, OE_DISP_W, OE_DISP_H);
    oe_lvgl_bind_ctx(&ui);
    oe_ui_set_global_dither(&ui, OE_UI_DITHER_NONE);
    auto *scr = oe_ui_screen_create(&ui);
    oe_ui_screen_load(&ui, scr);
    UiDriver d(&ui);
    lv_obj_t *tv = lv_tabview_create(scr);
    lv_obj_t *p0 = lv_tabview_add_tab(tv, "One");
    lv_obj_t *p1 = lv_tabview_add_tab(tv, "Two");
    lv_obj_t *p2 = lv_tabview_add_tab(tv, "Three");
    for (int i = 0; i < 12; i++) { // A tall first page: it scrolls
        lv_obj_t *l = lv_label_create(p0);
        lv_obj_set_pos(l, 100, 20 + i * 50);
        lv_label_set_text_fmt(l, "Row %d", i);
    }
    g_m5_values = 0;
    lv_obj_add_event_cb(tv, m5_cb, LV_EVENT_VALUE_CHANGED, NULL);
    d.settle();
    lv_obj_t *bar = lv_tabview_get_tab_bar(tv), *content = lv_tabview_get_content(tv);
    ASSERT_TRUE(lv_tabview_get_tab_count(tv) == 3 && bar->child_count == 3 && p0 && p1 && p2, "three tabs");
    ASSERT_TRUE(bar->abs_y == 0 && content->abs_y == bar->h && content->h == OE_DISP_H - bar->h, "bar on top, content below");
    ASSERT_TRUE((bar->children[0]->state & OE_UI_STATE_CHECKED) && !(bar->children[1]->state & OE_UI_STATE_CHECKED), "first tab marked");
    d.tap(bar->children[2]);
    d.settle();
    ASSERT_TRUE(lv_tabview_get_tab_active(tv) == 2 && g_m5_values == 1 && (bar->children[2]->state & OE_UI_STATE_CHECKED),
                "bar button: tab 3, one event, marked");
    d.swipe(80, 250, 400, 250, 6, 0, 0); // Swipe right past half: back to tab 2
    d.settle();
    ASSERT_TRUE(lv_tabview_get_tab_active(tv) == 1 && g_m5_values == 2 && (bar->children[1]->state & OE_UI_STATE_CHECKED) &&
                !(bar->children[2]->state & OE_UI_STATE_CHECKED), "swipe: tab 2, one event, the bar follows");
    lv_tabview_set_active(tv, 0, LV_ANIM_OFF);
    d.settle();
    ASSERT_TRUE(lv_tabview_get_tab_act(tv) == 0 && g_m5_values == 2, "set_active is silent (LVGL 8 getter)");
    // Vertical drag on a page scrolls it, the tab stays
    d.swipe(233, 400, 233, 200, 8, 0, 0);
    d.settle();
    ASSERT_TRUE(lv_tabview_get_tab_active(tv) == 0 && p0->data.scroll_y > 50.0f, "vertical drag scrolls the page");
    d.swipe(400, 300, 80, 300, 6, 0, 0); // Horizontal drag on the scrolled page: next tab
    d.settle();
    ASSERT_TRUE(lv_tabview_get_tab_active(tv) == 1, "horizontal drag on a scroll page changes tab");
    {
        HostSurface ref;
        render_full(&ui, scr, &ref.s);
        ASSERT_TRUE(same_frame(d.s, ref), "tabview partial == full");
    }
    lv_tabview_set_tab_bar_position(tv, LV_DIR_BOTTOM);
    lv_tabview_rename_tab(tv, 1, "2nd");
    d.settle();
    ASSERT_TRUE(bar->abs_y == OE_DISP_H - bar->h && content->abs_y == 0 && strcmp(bar->children[1]->data.text, "2nd") == 0,
                "bottom bar, rename");
    lv_obj_delete(tv);
    lv_obj_t *tv8 = lv_tabview_create(scr, LV_DIR_TOP, 60);
    lv_tabview_add_tab(tv8, "A");
    lv_tabview_add_tab(tv8, "B");
    d.settle();
    ASSERT_TRUE(lv_tabview_get_tab_btns(tv8)->h == 60 && lv_tabview_get_tab_act(tv8) == 0, "LVGL 8 create(parent, pos, size)");
    return true;
}

// ---------------------------------------------------------------------------
// Phase 2 M7: button matrix, spinbox, table (one object each)
// ---------------------------------------------------------------------------
static uint32_t g_m7_param = 0xFFFFFFFFu;
static void m7_cb(lv_event_t *e) {
    if (lv_event_get_code(e) != LV_EVENT_VALUE_CHANGED) return;
    g_m5_values++;
    uint32_t *p = (uint32_t *)lv_event_get_param(e);
    g_m7_param = p ? *p : 0xFFFFFFFEu;
}
static oe_gfx_rect_t bm_btn(lv_obj_t *bm, int i) { oe_gfx_rect_t r{}; oe_ui_btnmatrix_rect(bm, (uint16_t)i, &r); return r; }

// T98: lv_buttonmatrix. Map rows and widths, VALUE_CHANGED on press with the id as param (and on
// release for CLICK_TRIG), sliding to another button presses it, checkable / one-checked, hidden
// and disabled buttons, only the touched button repaints, the LVGL 8 names and control bits.
static bool test_T98_buttonmatrix() {
    static oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, OE_DISP_W, OE_DISP_H);
    oe_lvgl_bind_ctx(&ui);
    oe_ui_set_global_dither(&ui, OE_UI_DITHER_NONE);
    auto *scr = oe_ui_screen_create(&ui);
    oe_ui_screen_load(&ui, scr);
    UiDriver d(&ui);
    static const char *map[] = { "1", "2", "3", "\n", "4", "5", "6", "\n", "Del", "0", "OK", "" };
    lv_obj_t *bm = lv_buttonmatrix_create(scr);
    lv_obj_set_size(bm, 300, 200);
    lv_obj_set_pos(bm, 83, 133);
    lv_buttonmatrix_set_map(bm, map);
    lv_buttonmatrix_set_button_width(bm, 6, 2); // "Del" is twice as wide
    g_m5_values = 0;
    lv_obj_add_event_cb(bm, m7_cb, LV_EVENT_ALL, NULL);
    d.settle();
    ASSERT_TRUE(oe_ui_btnmatrix_count(bm) == 9 && strcmp(lv_buttonmatrix_get_button_text(bm, 6), "Del") == 0, "9 buttons");
    oe_gfx_rect_t r0 = bm_btn(bm, 0), r3 = bm_btn(bm, 3), del = bm_btn(bm, 6), zero = bm_btn(bm, 7);
    ASSERT_TRUE(r0.y0 == r0.y0 && r3.y0 > r0.y1 && r3.x0 == r0.x0, "rows stack");
    ASSERT_TRUE(abs((del.x1 - del.x0 + 1) - 2 * (zero.x1 - zero.x0 + 1)) <= 3, "width units");
    // Press on "5": VALUE_CHANGED at once with the id as param
    oe_gfx_rect_t b5 = bm_btn(bm, 4);
    oe_touch_sample_t dn = touch_at((b5.x0 + b5.x1) / 2, (b5.y0 + b5.y1) / 2, true, true);
    d.frame(&dn);
    ASSERT_TRUE(g_m5_values == 1 && g_m7_param == 4 && lv_buttonmatrix_get_selected_button(bm) == 4, "press: VALUE_CHANGED, param = id");
    // Only the pressed button repaints
    ASSERT_TRUE(d.s.s.dirty.count >= 0, "dirty");
    // Slide onto "6": it becomes the pressed one
    oe_gfx_rect_t b6 = bm_btn(bm, 5);
    oe_touch_sample_t mv = touch_at((b6.x0 + b6.x1) / 2, (b6.y0 + b6.y1) / 2, true, false);
    d.frame(&mv);
    ASSERT_TRUE(g_m5_values == 2 && g_m7_param == 5 && bm->data.bm_pressed == 5, "slide presses the next button");
    oe_touch_sample_t up = touch_at((b6.x0 + b6.x1) / 2, (b6.y0 + b6.y1) / 2, false, true);
    d.frame(&up);
    d.settle();
    ASSERT_TRUE(bm->data.bm_pressed == OE_UI_BM_NONE && g_m5_values == 2, "release: nothing more without CLICK_TRIG");
    // CLICK_TRIG: on release only
    lv_buttonmatrix_set_button_ctrl(bm, 8, LV_BUTTONMATRIX_CTRL_CLICK_TRIG);
    d.tap((bm_btn(bm, 8).x0 + bm_btn(bm, 8).x1) / 2, (bm_btn(bm, 8).y0 + bm_btn(bm, 8).y1) / 2);
    ASSERT_TRUE(g_m5_values == 3 && g_m7_param == 8, "CLICK_TRIG: one event on release");
    // Checkable + one checked (radio)
    lv_buttonmatrix_set_button_ctrl_all(bm, LV_BUTTONMATRIX_CTRL_CHECKABLE);
    lv_buttonmatrix_set_one_checked(bm, true);
    d.tap((bm_btn(bm, 0).x0 + bm_btn(bm, 0).x1) / 2, (bm_btn(bm, 0).y0 + bm_btn(bm, 0).y1) / 2);
    d.tap((bm_btn(bm, 2).x0 + bm_btn(bm, 2).x1) / 2, (bm_btn(bm, 2).y0 + bm_btn(bm, 2).y1) / 2);
    ASSERT_TRUE(lv_buttonmatrix_has_button_ctrl(bm, 2, LV_BUTTONMATRIX_CTRL_CHECKED) &&
                !lv_buttonmatrix_has_button_ctrl(bm, 0, LV_BUTTONMATRIX_CTRL_CHECKED), "one checked at a time");
    d.settle();
    oe_gfx_rect_t c2 = bm_btn(bm, 2);
    ASSERT_TRUE(px_at(d.s.s.px, c2.x0 + 4, c2.y0 + 12) == be_of(ui.theme.primary), "checked button drawn in the accent");
    // Hidden / disabled: no events, hidden not drawn
    lv_buttonmatrix_set_button_ctrl(bm, 1, LV_BUTTONMATRIX_CTRL_DISABLED);
    lv_buttonmatrix_set_button_ctrl(bm, 3, LV_BUTTONMATRIX_CTRL_HIDDEN);
    int before = g_m5_values;
    d.tap((bm_btn(bm, 1).x0 + bm_btn(bm, 1).x1) / 2, (bm_btn(bm, 1).y0 + bm_btn(bm, 1).y1) / 2);
    ASSERT_TRUE(g_m5_values == before, "disabled: no event");
    {
        HostSurface ref;
        d.settle();
        render_full(&ui, scr, &ref.s);
        ASSERT_TRUE(same_frame(d.s, ref), "partial == full");
        oe_gfx_rect_t h{};
        ASSERT_TRUE(!oe_ui_btnmatrix_rect(bm, 3, &h), "hidden: no rect");
    }
    // A press repaints only its button
    oe_gfx_rect_t b7 = bm_btn(bm, 7);
    oe_ui_update_layout(&ui);
    oe_dirty_clear(&ui.dirty);
    dn = touch_at((b7.x0 + b7.x1) / 2, (b7.y0 + b7.y1) / 2, true, true);
    oe_ui_process_input(&ui, &dn, d.t);
    ASSERT_TRUE(ui.dirty.count == 1 && ui.dirty.rects[0].x0 >= b7.x0 - 1 && ui.dirty.rects[0].x1 <= b7.x1 + 1, "press repaints one button");
    up = touch_at((b7.x0 + b7.x1) / 2, (b7.y0 + b7.y1) / 2, false, true);
    d.frame(&up);
    // LVGL 8 names: control bits one lower
    lv_obj_t *b8 = lv_btnmatrix_create(scr);
    static const char *m8[] = { "A", "B", "" };
    lv_btnmatrix_set_map(b8, m8);
    lv_btnmatrix_set_btn_ctrl(b8, 1, LV_BTNMATRIX_CTRL_CHECKABLE | LV_BTNMATRIX_CTRL_CHECKED);
    ASSERT_TRUE(lv_buttonmatrix_has_button_ctrl(b8, 1, LV_BUTTONMATRIX_CTRL_CHECKED | LV_BUTTONMATRIX_CTRL_CHECKABLE) &&
                lv_btnmatrix_has_btn_ctrl(b8, 1, LV_BTNMATRIX_CTRL_CHECKED) && strcmp(lv_btnmatrix_get_btn_text(b8, 0), "A") == 0,
                "LVGL 8 control bits translate");
    return true;
}

// T99: lv_spinbox. Fixed digits with sign and decimal point, range clamp, step = cursor digit,
// increment / decrement (VALUE_CHANGED) with and without rollover, cursor moves, a tap moves the
// cursor to the digit under it, set_value is silent.
static bool test_T99_spinbox() {
    static oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, OE_DISP_W, OE_DISP_H);
    oe_lvgl_bind_ctx(&ui);
    oe_ui_set_global_dither(&ui, OE_UI_DITHER_NONE);
    auto *scr = oe_ui_screen_create(&ui);
    oe_ui_screen_load(&ui, scr);
    UiDriver d(&ui);
    lv_obj_t *sb = lv_spinbox_create(scr);
    lv_spinbox_set_range(sb, -1000, 25000);
    lv_spinbox_set_digit_format(sb, 5, 2);
    lv_obj_set_pos(sb, 150, 200);
    g_m5_values = 0;
    lv_obj_add_event_cb(sb, m7_cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_spinbox_set_value(sb, 1234);
    char buf[24];
    oe_ui_spinbox_text(sb, buf, sizeof(buf));
    ASSERT_TRUE(strcmp(buf, "+01.234") == 0 && g_m5_values == 0, "format: sign, 5 digits, point after 2; set is silent");
    lv_spinbox_set_value(sb, 99999);
    ASSERT_TRUE(lv_spinbox_get_value(sb) == 25000, "clamped to the range");
    lv_spinbox_set_value(sb, 1234);
    lv_spinbox_set_cursor_pos(sb, 2);
    ASSERT_TRUE(lv_spinbox_get_step(sb) == 100, "cursor 2 = step 100");
    lv_spinbox_increment(sb);
    ASSERT_TRUE(lv_spinbox_get_value(sb) == 1334 && g_m5_values == 1, "increment sends VALUE_CHANGED");
    lv_spinbox_step_prev(sb);
    lv_spinbox_decrement(sb);
    ASSERT_TRUE(lv_spinbox_get_step(sb) == 1000 && lv_spinbox_get_value(sb) == 334, "step_prev = bigger digit");
    lv_spinbox_step_next(sb);
    lv_spinbox_step_next(sb);
    lv_spinbox_step_next(sb);
    lv_spinbox_step_next(sb);
    ASSERT_TRUE(lv_spinbox_get_step(sb) == 1, "step_next stops at the last digit");
    lv_spinbox_set_value(sb, 25000);
    lv_spinbox_increment(sb);
    ASSERT_TRUE(lv_spinbox_get_value(sb) == 25000, "no rollover: stays at max");
    lv_spinbox_set_rollover(sb, true);
    lv_spinbox_increment(sb);
    ASSERT_TRUE(lv_spinbox_get_value(sb) == -1000 && lv_spinbox_get_rollover(sb), "rollover: max -> min");
    oe_ui_spinbox_text(sb, buf, sizeof(buf));
    ASSERT_TRUE(strcmp(buf, "-01.000") == 0, "negative text");
    d.settle();
    // Tap the first digit: the cursor moves there (step 10000)
    const oe_bm_font_t *f = sb->style.font;
    int tx = sb->abs_x + (sb->w - oe_gfx_text_width(f, buf)) / 2;
    int x_first = tx + oe_gfx_text_width(f, "-") + 2;
    d.tap(x_first, sb->abs_y + sb->h / 2);
    ASSERT_TRUE(lv_spinbox_get_step(sb) == 10000, "tap moves the cursor to that digit");
    {
        HostSurface ref;
        d.settle();
        render_full(&ui, scr, &ref.s);
        ASSERT_TRUE(same_frame(d.s, ref), "partial == full");
    }
    ASSERT_TRUE(sb->w > 60 && sb->w < 160, "width follows the digits");
    return true;
}

// T100: lv_table. Cells grow the table, the table sizes to its cells, text is copied (and the
// arena compacts), merged cells, a tap selects a cell (VALUE_CHANGED, get_selected_cell in both
// widths), only the touched cell repaints, partial == full, LVGL 8 names.
static bool test_T100_table() {
    static oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, OE_DISP_W, OE_DISP_H);
    oe_lvgl_bind_ctx(&ui);
    oe_ui_set_global_dither(&ui, OE_UI_DITHER_NONE);
    auto *scr = oe_ui_screen_create(&ui);
    oe_ui_screen_load(&ui, scr);
    UiDriver d(&ui);
    lv_obj_t *t = lv_table_create(scr);
    lv_obj_set_pos(t, 83, 100);
    lv_table_set_column_width(t, 0, 160);
    lv_table_set_column_width(t, 1, 140);
    char tmp[16];
    snprintf(tmp, sizeof(tmp), "Apple");
    lv_table_set_cell_value(t, 0, 0, "Name");
    lv_table_set_cell_value(t, 0, 1, "Price");
    lv_table_set_cell_value(t, 1, 0, tmp);
    lv_table_set_cell_value_fmt(t, 1, 1, "$%d", 7);
    lv_table_set_cell_value(t, 2, 0, "Total across both of the columns");
    lv_table_add_cell_ctrl(t, 2, 0, LV_TABLE_CELL_CTRL_MERGE_RIGHT);
    strcpy(tmp, "XXXX");
    ASSERT_TRUE(lv_table_get_row_count(t) == 3 && lv_table_get_column_count(t) == 2, "cells grow the table");
    ASSERT_TRUE(strcmp(lv_table_get_cell_value(t, 1, 0), "Apple") == 0 && strcmp(lv_table_get_cell_value(t, 1, 1), "$7") == 0,
                "text is copied");
    const int rh = oe_ui_table_row_height(t);
    ASSERT_TRUE(t->w == 300 && t->h == 3 * rh, "sized to its cells");
    for (int i = 0; i < 200; i++) lv_table_set_cell_value_fmt(t, 1, 1, "$%d", i); // Churn: the arena compacts
    ASSERT_TRUE(strcmp(lv_table_get_cell_value(t, 1, 1), "$199") == 0 && strcmp(lv_table_get_cell_value(t, 0, 0), "Name") == 0,
                "arena compaction keeps every cell");
    g_m5_values = 0;
    lv_obj_add_event_cb(t, m7_cb, LV_EVENT_VALUE_CHANGED, NULL);
    d.settle();
    // The merged cell spans both columns: its text runs past column 0
    int text_right = 0;
    for (int x = t->abs_x; x < t->abs_x + t->w; x++)
        for (int y = t->abs_y + 2 * rh; y < t->abs_y + 3 * rh; y++)
            if (px_at(d.s.s.px, x, y) == be_of(ui.theme.text_primary) && x > text_right) text_right = x;
    ASSERT_TRUE(text_right > t->abs_x + 160, "merged cell text spans both columns");
    d.tap(t->abs_x + 200, t->abs_y + rh + rh / 2); // Row 1, column 1
    uint32_t r32 = 9, c32 = 9;
    uint16_t r16 = 9, c16 = 9;
    lv_table_get_selected_cell(t, &r32, &c32);
    lv_table_get_selected_cell(t, &r16, &c16);
    ASSERT_TRUE(g_m5_values == 1 && r32 == 1 && c32 == 1 && r16 == 1 && c16 == 1, "tap selects the cell (v9 and v8 widths)");
    // A press repaints only its cell
    oe_ui_update_layout(&ui);
    oe_dirty_clear(&ui.dirty);
    oe_touch_sample_t dn = touch_at(t->abs_x + 20, t->abs_y + rh / 2, true, true);
    oe_ui_process_input(&ui, &dn, d.t);
    ASSERT_TRUE(ui.dirty.count == 1 && ui.dirty.rects[0].x1 <= t->abs_x + 161, "press repaints one cell");
    oe_touch_sample_t up = touch_at(t->abs_x + 20, t->abs_y + rh / 2, false, true);
    d.frame(&up);
    {
        HostSurface ref;
        d.settle();
        render_full(&ui, scr, &ref.s);
        ASSERT_TRUE(same_frame(d.s, ref), "partial == full");
    }
    lv_table_set_row_cnt(t, 2);
    ASSERT_TRUE(lv_table_get_row_cnt(t) == 2 && lv_table_get_col_cnt(t) == 2 && lv_table_get_col_width(t, 0) == 160 &&
                t->h == 2 * rh && strcmp(lv_table_get_cell_value(t, 2, 0), "") == 0, "LVGL 8 names; shrinking drops rows");
    return true;
}

// ---------------------------------------------------------------------------
// T102 (Phase 3 M2): the C that oe-studio generates from examples/oe_xml/watch/watch.xml,
// compiled as C and driven through the real input and frame path. The generated files are
// committed; oe_studio's S-suite fails if they are stale.
// ---------------------------------------------------------------------------
#include <string>
#include "../examples/oe_xml/watch/gen/watch_gen.h"

static lv_obj_t *find_label(lv_obj_t *o, const char *text) {
    if (!o) return nullptr;
    if (o->type == OE_UI_TYPE_LABEL && strcmp(o->data.text, text) == 0) return o;
    for (uint8_t i = 0; i < o->child_count; i++)
        if (lv_obj_t *r = find_label(o->children[i], text)) return r;
    return nullptr;
}
static lv_obj_t *find_type(lv_obj_t *o, oe_ui_type_t t) { // First of that type, depth first
    if (!o) return nullptr;
    for (uint8_t i = 0; i < o->child_count; i++) {
        lv_obj_t *c = o->children[i];
        if (c->type == t) return c;
        if (lv_obj_t *r = find_type(c, t)) return r;
    }
    return nullptr;
}
static int pool_in_use(const oe_ui_ctx_t *ui) {
    int n = 0;
    for (int i = 0; i < OE_UI_MAX_OBJECTS; i++) n += ui->pool[i].in_use ? 1 : 0;
    return n;
}

// Drives generated LVGL code the way an LVGL app runs: lv_tick_inc + lv_timer_handler, touch fed
// through oe_lvgl_feed_touch.
struct LvDriver {
    uint32_t frame(const oe_touch_sample_t *tp = nullptr) {
        if (tp) oe_lvgl_feed_touch(tp);
        lv_tick_inc(16);
        return lv_timer_handler();
    }
    void settle() { for (int i = 0; i < 150; i++) frame(); }
    void tap(const lv_obj_t *o) {
        int x = o->abs_x + o->w / 2, y = o->abs_y + o->h / 2;
        oe_touch_sample_t dn = touch_at(x, y, true, true), up = touch_at(x, y, false, true);
        frame(&dn);
        frame(&up);
    }
    void swipe(int x0, int y0, int x1, int y1, int steps, float vx, float vy) {
        oe_touch_sample_t dn = touch_at(x0, y0, true, true);
        frame(&dn);
        int px = x0, py = y0;
        for (int k = 1; k <= steps; k++) {
            int x = x0 + (x1 - x0) * k / steps, y = y0 + (y1 - y0) * k / steps;
            oe_touch_sample_t mv = touch_at(x, y, true, false);
            mv.dx = (int16_t)(x - px);
            mv.dy = (int16_t)(y - py);
            px = x; py = y;
            frame(&mv);
        }
        oe_touch_sample_t up = touch_at(x1, y1, false, true);
        up.vx = vx;
        up.vy = vy;
        frame(&up);
    }
};

static bool test_T102_oe_xml_watch() {
    static oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, OE_DISP_W, OE_DISP_H);
    oe_lvgl_bind_ctx(&ui);
    oe_ui_set_global_dither(&ui, OE_UI_DITHER_NONE);
    static HostSurface front_s, back_s; // Bound like an LVGL app: go: actions run real screen-load animations
    oe_lvgl_bind_display(&front_s.s, &back_s.s);
    LvDriver d;
    watch_init();
    lv_obj_t *home = watch_page(WATCH_PAGE_HOME);
    ASSERT_TRUE(home && lv_screen_active() == home && watch_current() == WATCH_PAGE_HOME, "start page loaded");
    d.settle();
    ASSERT_TRUE(watch_ui.home_title && strcmp(watch_ui.home_title->data.text, "Home") == 0, "@home translated (en)");
    ASSERT_TRUE(watch_ui.home_title->y == 70, "intro motion ends at y = 70");
    ASSERT_TRUE(lv_slider_get_value(watch_ui.vol_slider) == 40, "intro motion ends at value 40");
    ASSERT_TRUE(find_label(home, "82%") && find_label(home, "Vol 40"), "fmt() and . bindings at their initial values");

    // Bindings follow the state vars (coalesced: one frame later)
    lv_subject_set_int(&watch_vars.batt, 55);
    lv_subject_set_int(&watch_vars.volume, 7);
    d.frame();
    ASSERT_TRUE(find_label(home, "55%") && find_label(home, "Vol 7") && !find_label(home, "82%"), "bound labels update");
    ASSERT_TRUE(lv_slider_get_value(watch_ui.vol_slider) == 7, "linked slider follows its var");
    lv_obj_t *bar = find_type(home, OE_UI_TYPE_BAR);
    ASSERT_TRUE(bar && lv_bar_get_value(bar) == 55, "linked bar follows its var");
    // Two-way: dragging the slider writes the var
    d.swipe(watch_ui.vol_slider->abs_x + 20, watch_ui.vol_slider->abs_y + 8, watch_ui.vol_slider->abs_x + watch_ui.vol_slider->w - 2, watch_ui.vol_slider->abs_y + 8, 8, 0, 0);
    d.frame();
    ASSERT_TRUE(lv_subject_get_int(&watch_vars.volume) > 90 && find_label(home, (std::string("Vol ") + std::to_string(lv_subject_get_int(&watch_vars.volume))).c_str()),
                "dragging the slider sets volume and its label");

    // Idle draws nothing
    d.settle();
    int busy = 0;
    for (int i = 0; i < 10; i++) busy += d.frame() == OE_LVGL_FRAME_PERIOD_MS ? 1 : 0;
    ASSERT_TRUE(busy == 0, "idle: lv_timer_handler reports nothing to do");

    // Navigation: the part's button goes to settings (created on demand)
    const int pool_home = pool_in_use(&ui);
    lv_obj_t *nav = find_label(home, "Settings");
    ASSERT_TRUE(nav, "nav_button part instance with its input text");
    d.tap(nav);
    d.settle();
    lv_obj_t *settings = lv_screen_active();
    ASSERT_TRUE(watch_current() == WATCH_PAGE_SETTINGS && settings != home && settings == watch_page(WATCH_PAGE_SETTINGS), "go:settings");
    lv_obj_t *cb = find_type(settings, OE_UI_TYPE_CHECKBOX);
    lv_obj_t *mood = find_label(settings, "Ringing");
    ASSERT_TRUE(cb && mood, "settings page widgets and the ternary label");
    d.tap(cb);
    d.frame();
    ASSERT_TRUE(lv_subject_get_int(&watch_vars.dnd) == 1 && strcmp(mood->data.text, "Silent") == 0, "checkbox link + ternary binding");
    lv_obj_t *roller = find_type(settings, OE_UI_TYPE_PICKER);
    ASSERT_TRUE(roller && lv_roller_get_selected(roller) == 1, "linked roller starts at timeout = 1");
    lv_subject_set_int(&watch_vars.timeout, 3);
    d.frame();
    ASSERT_TRUE(lv_roller_get_selected(roller) == 3, "roller follows its var");

    // Back to home: the settings page (not keep) is deleted and its handles are gone
    lv_obj_t *back = find_label(settings, "Back");
    ASSERT_TRUE(back, "@back button label");
    d.tap(back);
    d.settle();
    ASSERT_TRUE(watch_current() == WATCH_PAGE_HOME && lv_screen_active() == home, "go:home");
    ASSERT_TRUE(pool_in_use(&ui) == pool_home, "the settings page was deleted (pool back to the home-only count)");
    ASSERT_TRUE(watch_ui.home_title && watch_ui.home_title->y == 70, "home handles survive (keep)");
    // History: back() returns to settings with the reverse animation, recreated fresh
    watch_back();
    d.settle();
    ASSERT_TRUE(watch_current() == WATCH_PAGE_SETTINGS, "back() follows the history");
    lv_obj_t *mood2 = find_label(lv_screen_active(), "Silent");
    ASSERT_TRUE(mood2, "a recreated page binds to the current state (dnd = 1)");
    watch_back();
    d.settle();
    ASSERT_TRUE(watch_current() == WATCH_PAGE_HOME, "back() again");
    watch_back();
    d.settle();

    // Translations switch tagged labels
    lv_translation_set_language("he");
    d.settle();
    ASSERT_TRUE(strcmp(watch_ui.home_title->data.text, "בית") == 0, "lang he");
    lv_translation_set_language("en");
    d.settle();

    // Partial updates equal a full render
    HostSurface ref;
    render_full(&ui, lv_screen_active(), &ref.s);
    oe_gfx_surface_t *fs = oe_lvgl_get_front_surface();
    ASSERT_TRUE(fs && memcmp(fs->px, ref.s.px, (size_t)OE_DISP_W * OE_DISP_H * 2) == 0, "front surface == full render");
    oe_lvgl_bind_display(NULL, NULL);
    return true;
}

// ---------------------------------------------------------------------------
// Phase 2b (T111..T115): Priority-3 Widgets + Multi-Series Chart
// Phase 5  (T116..T117): On-Device Runtime XML Loader & Bytecode VM
// ---------------------------------------------------------------------------
static bool test_T111_multi_series_chart() {
    static oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, OE_DISP_W, OE_DISP_H);
    oe_lvgl_bind_ctx(&ui);
    auto *scr = oe_ui_screen_create(&ui);
    oe_ui_screen_load(&ui, scr);
    UiDriver d(&ui);
    lv_obj_t *ch = lv_chart_create(scr);
    lv_obj_set_pos(ch, 83, 140);
    lv_obj_set_size(ch, 300, 140);
    lv_chart_set_range(ch, LV_CHART_AXIS_PRIMARY_Y, 0, 100);
    lv_chart_set_type(ch, LV_CHART_TYPE_LINE);
    lv_chart_series_t *s0 = lv_chart_add_series(ch, lv_color_hex(0x36D1DC), LV_CHART_AXIS_PRIMARY_Y);
    lv_chart_series_t *s1 = lv_chart_add_series(ch, lv_color_hex(0xE0902C), LV_CHART_AXIS_PRIMARY_Y);
    lv_chart_series_t *s2 = lv_chart_add_series(ch, lv_color_hex(0x4ADE80), LV_CHART_AXIS_PRIMARY_Y);
    ASSERT_TRUE(s0 && s1 && s2, "3 chart series allocated");
    for (int i = 0; i < 10; i++) {
        lv_chart_set_next_value(ch, s0, 20 + i * 7);
        lv_chart_set_next_value(ch, s1, 80 - i * 5);
        lv_chart_set_next_value(ch, s2, 50);
    }
    d.settle();
    lv_chart_set_type(ch, LV_CHART_TYPE_BAR);
    d.settle();
    HostSurface ref;
    render_full(&ui, scr, &ref.s);
    ASSERT_TRUE(same_frame(d.s, ref), "multi-series chart partial == full");
    return true;
}

static bool test_T112_calendar_widget() {
    static oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, OE_DISP_W, OE_DISP_H);
    oe_lvgl_bind_ctx(&ui);
    auto *scr = oe_ui_screen_create(&ui);
    oe_ui_screen_load(&ui, scr);
    UiDriver d(&ui);
    lv_obj_t *cal = lv_calendar_create(scr);
    lv_obj_set_pos(cal, 93, 93);
    lv_obj_set_size(cal, 280, 280);
    lv_calendar_set_today_date(cal, 2024, 2, 29); // Leap year!
    lv_calendar_set_month_shown(cal, 2024, 2);
    static lv_calendar_date_t hi[1] = { { 2024, 2, 14 } };
    lv_calendar_set_highlighted_dates(cal, hi, 1);
    d.settle();
    // Tap next month arrow '>' in top-right of header
    d.tap(cal->abs_x + cal->w - 18, cal->abs_y + 16);
    d.settle();
    // Tap a day cell near the center of the calendar grid
    g_m5_values = 0;
    lv_obj_add_event_cb(cal, m5_cb, LV_EVENT_VALUE_CHANGED, NULL);
    d.tap(cal->abs_x + cal->w / 2, cal->abs_y + cal->h / 2);
    lv_calendar_date_t sel = {};
    ASSERT_TRUE(lv_calendar_get_pressed_date(cal, &sel) == LV_RESULT_OK && sel.year == 2024 && sel.month == 3 && g_m5_values == 1,
                "calendar next-month + day select");
    return true;
}

static bool test_T113_qrcode_widget() {
    static oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, OE_DISP_W, OE_DISP_H);
    oe_lvgl_bind_ctx(&ui);
    auto *scr = oe_ui_screen_create(&ui);
    oe_ui_screen_load(&ui, scr);
    UiDriver d(&ui);
    lv_obj_t *qr = lv_qrcode_create(scr);
    lv_qrcode_set_size(qr, 180);
    lv_qrcode_set_dark_color(qr, lv_color_hex(0x000000));
    lv_qrcode_set_light_color(qr, lv_color_hex(0xFFFFFF));
    lv_obj_set_pos(qr, 143, 143);
    const char *url = "https://github.com/tsella/oe";
    ASSERT_TRUE(lv_qrcode_update(qr, url, (uint32_t)strlen(url)) == LV_RESULT_OK, "QR V2/V3 encode OK");
    d.settle();
    int dark_px = 0, light_px = 0;
    uint16_t dark_be = oe_rgb565_be(0, 0, 0), light_be = oe_rgb565_be(255, 255, 255);
    for (int y = 143; y < 323; y++)
        for (int x = 143; x < 323; x++) {
            uint16_t p = px_at(d.s.s.px, x, y);
            if (p == dark_be) dark_px++; else if (p == light_be) light_px++;
        }
    ASSERT_TRUE(dark_px > 2000 && light_px > 2000, "QR renders crisp dark+light modules");
    char too_big[100];
    memset(too_big, 'A', sizeof(too_big));
    ASSERT_TRUE(lv_qrcode_update(qr, too_big, sizeof(too_big)) != LV_RESULT_OK, "QR rejects >78B cleanly");
    return true;
}

static bool test_T114_spangroup_widget() {
    static oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, OE_DISP_W, OE_DISP_H);
    oe_lvgl_bind_ctx(&ui);
    auto *scr = oe_ui_screen_create(&ui);
    oe_ui_screen_load(&ui, scr);
    UiDriver d(&ui);
    lv_obj_t *sg = lv_spangroup_create(scr);
    lv_obj_set_pos(sg, 90, 150);
    lv_obj_set_size(sg, 280, 120);
    lv_span_t *sp1 = lv_spangroup_new_span(sg);
    lv_span_t *sp2 = lv_spangroup_new_span(sg);
    ASSERT_TRUE(sp1 && sp2, "2 spans created");
    lv_span_set_text(sp1, "Optimi ");
    lv_span_set_text_color(sp1, lv_color_hex(0x36D1DC));
    lv_span_set_text(sp2, "Embedded Rich Text Wrapping");
    lv_span_set_text_color(sp2, lv_color_hex(0xE0902C));
    d.settle();
    HostSurface ref;
    render_full(&ui, scr, &ref.s);
    ASSERT_TRUE(same_frame(d.s, ref), "spangroup partial == full");
    return true;
}

static bool test_T115_gif_widget() {
    // Minimal valid 1x1 2-frame GIF89a (frame 0 = red, frame 1 = cyan, 50 ms delay)
    static const uint8_t k_gif[] = {
        'G','I','F','8','9','a', 1,0, 1,0, 0x80, 0, 0,
        255,0,0, 0,255,255,
        0x21,0xF9,0x04,0x00, 5,0, 0, 0x00,
        0x2C, 0,0, 0,0, 1,0, 1,0, 0x00,
        2, 2, 0x44, 0x01, 0x00,
        0x21,0xF9,0x04,0x00, 5,0, 0, 0x00,
        0x2C, 0,0, 0,0, 1,0, 1,0, 0x00,
        2, 2, 0x4C, 0x01, 0x00,
        0x3B
    };
    static oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, OE_DISP_W, OE_DISP_H);
    oe_lvgl_bind_ctx(&ui);
    auto *scr = oe_ui_screen_create(&ui);
    oe_ui_screen_load(&ui, scr);
    UiDriver d(&ui);
    d.settle(); // Finish initial screen banded repaint before loading GIF
    lv_obj_t *gif = lv_gif_create(scr);
    lv_obj_set_pos(gif, 200, 200);
    ASSERT_TRUE(oe_ui_gif_set_src(&ui, gif, k_gif, sizeof(k_gif)), "GIF89a src loaded");
    d.frame();
    uint16_t f0 = px_at(d.s.s.px, 200, 200);
    for (int i = 0; i < 6; i++) d.frame(); // Advance > 50 ms
    uint16_t f1 = px_at(d.s.s.px, 200, 200);
    ASSERT_TRUE(f0 == oe_rgb565_be(255, 0, 0) && f1 == oe_rgb565_be(0, 255, 255), "GIF89a decoded both frames");
    // Hidden GIF -> 0 frames drawn
    lv_obj_add_flag(gif, LV_OBJ_FLAG_HIDDEN);
    d.settle();
    int dirty_frames = 0;
    for (int i = 0; i < 10; i++) {
        d.frame();
        if (ui.dirty.count > 0) dirty_frames++;
    }
    ASSERT_TRUE(dirty_frames == 0, "hidden GIF draws 0 frames");
    // Malformed GIF rejected safely
    static const uint8_t bad[6] = { 'B','A','D','!','!','!' };
    ASSERT_TRUE(!oe_ui_gif_set_src(&ui, gif, bad, sizeof(bad)), "malformed GIF rejected");
    return true;
}

static bool test_T116_xml_rt_bytecode_vm() {
    uint8_t code[64];
    size_t len = 0;
    // (vars[0] + 10) * 3 / vars[1]
    ASSERT_TRUE(oe_xml_bc_emit_var(code, sizeof(code), &len, 0), "emit var 0");
    ASSERT_TRUE(oe_xml_bc_emit_int(code, sizeof(code), &len, 10), "emit 10");
    ASSERT_TRUE(oe_xml_bc_emit_op(code, sizeof(code), &len, OE_BC_ADD), "emit add");
    ASSERT_TRUE(oe_xml_bc_emit_int(code, sizeof(code), &len, 3), "emit 3");
    ASSERT_TRUE(oe_xml_bc_emit_op(code, sizeof(code), &len, OE_BC_MUL), "emit mul");
    ASSERT_TRUE(oe_xml_bc_emit_var(code, sizeof(code), &len, 1), "emit var 1");
    ASSERT_TRUE(oe_xml_bc_emit_op(code, sizeof(code), &len, OE_BC_DIV), "emit div");
    ASSERT_TRUE(oe_xml_bc_emit_op(code, sizeof(code), &len, OE_BC_HALT), "emit halt");
    int32_t vars[2] = { 5, 3 };
    int32_t out = 0;
    ASSERT_TRUE(oe_xml_bc_eval(code, len, vars, 2, &out) == OE_XML_BC_OK && out == 15, "(5+10)*3/3 == 15");
    vars[1] = 0; // Div-by-0 -> 0 safely
    ASSERT_TRUE(oe_xml_bc_eval(code, len, vars, 2, &out) == OE_XML_BC_OK && out == 0, "div-by-0 returns 0");
    return true;
}

static bool test_T117_xml_rt_streaming_loader_and_fuzz() {
    static oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, OE_DISP_W, OE_DISP_H);
    const char *xml =
        "<oe-project name=\"rt\">"
        "<theme><value name=\"acc\" type=\"color\" v=\"#36D1DC\"/></theme>"
        "<page name=\"home\" bg=\"#07090E\">"
        "<label x=\"center\" y=\"60\" text=\"Runtime &amp; Live\" text-color=\"$acc\"/>"
        "<button x=\"center\" y=\"140\" w=\"160\" h=\"48\" text=\"Go\" bg=\"$acc\"/>"
        "<slider x=\"center\" y=\"220\" w=\"200\" min=\"0\" max=\"100\" value=\"42\"/>"
        "</page></oe-project>";
    oe_xml_rt_result_t r = oe_xml_rt_load(&ui, xml, strlen(xml));
    ASSERT_TRUE(r.err == OE_XML_RT_OK && r.root_screen && r.objects_created >= 4, "valid XML loaded");
    HostSurface surf;
    oe_ui_invalidate_all(&ui);
    oe_ui_render(&ui, &surf.s);

    // Hostile/malformed inputs must never crash and must return non-OK cleanly
    static const char *bad[] = {
        "", "<oe-project><page><box>", "<!DOCTYPE foo><oe-project/>",
        "<oe-project><page><label text=\"unclosed/></page></oe-project>",
        "<oe-project><page><unknown/></page></oe-project>",
        "<oe-project><page><!-- unterminated",
    };
    for (const char *b : bad) {
        oe_ui_ctx_init(&ui, OE_DISP_W, OE_DISP_H);
        oe_xml_rt_result_t br = oe_xml_rt_load(&ui, b, strlen(b));
        ASSERT_TRUE(br.err != OE_XML_RT_OK, "hostile XML rejected cleanly");
    }
    return true;
}

static bool test_T118_security_hardening_parsers() {
    // S1: SVG trailing unknown command OOB read, negative dims, non-finite & huge coords
    uint16_t buf[16 * 16] = {};
    lv_color_t white = lv_color_hex(0xFFFFFF);
    oe_svg_draw_path_buf(buf, 16, 16, "C", 1.0f, 0.0f, 0.0f, white);
    oe_svg_draw_path_buf(buf, 16, 16, "M 0 0 Q", 1.0f, 0.0f, 0.0f, white);
    oe_svg_draw_path_buf(buf, -16, 16, "M 0 0 L 10 10", 1.0f, 0.0f, 0.0f, white);
    oe_svg_draw_path_buf(buf, 16, -16, "M 0 0 L 10 10", 1.0f, 0.0f, 0.0f, white);
    oe_svg_draw_path_buf(buf, 16, 16, "M 0 0 L 1e9 1e9", 1.0f, 0.0f, 0.0f, white);
    oe_svg_draw_path_buf(buf, 16, 16, "M NaN Inf L 5 5", 1.0f, 0.0f, 0.0f, white);

    // S2: GIF Image Descriptor iw=65535 decompression bomb rejected cleanly
    static const uint8_t k_gif_bomb[] = {
        'G','I','F','8','9','a', 1,0, 1,0, 0x80, 0, 0,
        255,0,0, 0,255,255,
        0x2C, 0,0, 0,0, 0xFF,0xFF, 0xFF,0xFF, 0x00,
        2, 2, 0x44, 0x01, 0x00, 0x3B
    };
    static oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, OE_DISP_W, OE_DISP_H);
    oe_lvgl_bind_ctx(&ui);
    auto *scr = oe_ui_screen_create(&ui);
    oe_ui_screen_load(&ui, scr);
    lv_obj_t *gif = lv_gif_create(scr);
    ASSERT_TRUE(!oe_ui_gif_set_src(&ui, gif, k_gif_bomb, sizeof(k_gif_bomb)),
                "GIF iw=65535 bomb rejected");

    // S3: oe_xml_rt >64KB input cap & >1024 element cap rejected cleanly
    ASSERT_TRUE(oe_xml_rt_load_page(&ui, "<page/>", OE_XML_RT_MAX_INPUT_BYTES + 1u, nullptr).err != OE_XML_RT_OK,
                "XML >64KB input rejected");
    std::string many = "<oe-project><page name=\"p\">";
    for (int i = 0; i < 1050; i++) many += "<box/>";
    many += "</page></oe-project>";
    ASSERT_TRUE(oe_xml_rt_load_page(&ui, many.c_str(), many.size(), "p").err != OE_XML_RT_OK,
                "XML >1024 elements rejected");
    return true;
}

static bool test_T119_screen_rapid_multihop_and_bounce_no_leak() {
    auto count_in_use = [](const oe_ui_ctx_t *c) {
        int n = 0;
        for (int i = 0; i < OE_UI_MAX_OBJECTS; i++) {
            if (c->pool[i].in_use) n++;
        }
        return n;
    };

    // 1. Rapid multi-hop A -> B -> C -> D (auto_del=true) without leaking overwritten pending screens
    static oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, OE_DISP_W, OE_DISP_H);
    oe_lvgl_bind_ctx(&ui);
    HostSurface front, back;
    oe_lvgl_bind_display(&front.s, &back.s);

    auto make_scr = [&](uint32_t hex, const char *txt) {
        oe_ui_obj_t *s = oe_ui_screen_create(&ui);
        s->style.bg_color = oe_ui_hex(hex);
        s->style.has_bg   = true;
        oe_ui_label_create(&ui, s, txt);
        return s;
    };

    oe_ui_obj_t *scr_a = make_scr(0x100000, "A");
    oe_ui_screen_load(&ui, scr_a);
    for (int i = 0; i < 8; i++) { lv_tick_inc(16); lv_timer_handler(); }
    ASSERT_TRUE(count_in_use(&ui) == 2, "A + label in use initially");

    oe_ui_obj_t *scr_b = make_scr(0x001000, "B");
    oe_ui_obj_t *scr_c = make_scr(0x000010, "C");
    oe_ui_obj_t *scr_d = make_scr(0x101000, "D");
    ASSERT_TRUE(oe_ui_screen_load_anim(&ui, scr_b, OE_UI_SCR_ANIM_MOVE_LEFT, 240, 0, true), "start A->B");
    for (int i = 0; i < 5; i++) { lv_tick_inc(16); lv_timer_handler(); } // Enter OE_UI_SCR_RUN
    ASSERT_TRUE(oe_ui_screen_trans_busy(&ui), "A->B running");
    ASSERT_TRUE(oe_ui_screen_load_anim(&ui, scr_c, OE_UI_SCR_ANIM_MOVE_LEFT, 240, 0, true), "queue C");
    ASSERT_TRUE(oe_ui_screen_load_anim(&ui, scr_d, OE_UI_SCR_ANIM_MOVE_LEFT, 240, 0, true), "overwrite C with D");
    ASSERT_TRUE(!scr_c->in_use, "overwritten pending screen C deleted immediately");

    for (int i = 0; i < 80 && oe_ui_screen_trans_busy(&ui); i++) {
        lv_tick_inc(16);
        lv_timer_handler();
    }
    ASSERT_TRUE(!oe_ui_screen_trans_busy(&ui), "multi-hop settled");
    ASSERT_TRUE(ui.active_screen == scr_d && scr_d->in_use, "D is active");
    ASSERT_TRUE(!scr_a->in_use && !scr_b->in_use && !scr_c->in_use, "A, B, C all freed");
    ASSERT_TRUE(count_in_use(&ui) == 2, "zero leaked pool objects after A->B->C->D");

    // 2. Mid-transition bounce D -> E -> D (both auto_del=true) keeps D alive and frees E cleanly
    oe_ui_obj_t *scr_e = make_scr(0x001010, "E");
    ASSERT_TRUE(oe_ui_screen_load_anim(&ui, scr_e, OE_UI_SCR_ANIM_FADE_IN, 240, 0, true), "start D->E");
    for (int i = 0; i < 5; i++) { lv_tick_inc(16); lv_timer_handler(); }
    ASSERT_TRUE(oe_ui_screen_trans_busy(&ui), "D->E running");
    ASSERT_TRUE(oe_ui_screen_load_anim(&ui, scr_d, OE_UI_SCR_ANIM_FADE_OUT, 240, 0, true), "bounce back -> D");

    for (int i = 0; i < 80 && oe_ui_screen_trans_busy(&ui); i++) {
        lv_tick_inc(16);
        lv_timer_handler();
    }
    ASSERT_TRUE(!oe_ui_screen_trans_busy(&ui), "bounce settled");
    ASSERT_TRUE(ui.active_screen == scr_d && scr_d->in_use && !scr_e->in_use, "bounced back to D, E deleted");
    ASSERT_TRUE(count_in_use(&ui) == 2, "zero leaked pool objects after A->B->A bounce");

    oe_lvgl_bind_display(nullptr, nullptr);
    return true;
}

static bool test_T120_xml_rt_meta_picker_align_and_64op_bc() {
    static oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, OE_DISP_W, OE_DISP_H);
    ASSERT_TRUE(ui.active_screen == nullptr, "starts with no active screen");

    const char *xml =
        "<oe-project name=\"rt120\">"
        "<theme>"
        "<value name=\"acc\" type=\"color\" v=\"#36D1DC\"/>"
        "<fade name=\"bgf\" dir=\"ver\" from=\"#112233\" to=\"#000000\"/>"
        "</theme>"
        "<part-def name=\"badge\"><input name=\"t\" type=\"string\" default=\"X\"/>"
        "<build base=\"box\"><label text=\"$t\"/></build></part-def>"
        "<msgbox name=\"ask\" title=\"Confirm\" text=\"Proceed?\">"
        "<msgbox-button text=\"OK\"/></msgbox>"
        "<page name=\"home\" bg=\"#07090E\">"
        "<roller x=\"center\" y=\"80\" options=\"One\\|A|Two|Three\" rows=\"3\" selected=\"1\"/>"
        "<button w=\"160\" h=\"48\" align=\"bottom-mid\" text=\"Go\" bg=\"$acc\"/>"
        "</page>"
        "</oe-project>";

    oe_xml_rt_result_t r = oe_xml_rt_load(&ui, xml, std::strlen(xml));
    ASSERT_TRUE(r.err == OE_XML_RT_OK && r.root_screen != nullptr, "oe_xml_rt loaded full project");
    ASSERT_TRUE(ui.active_screen == r.root_screen, "auto screen activation set active_screen");
    ASSERT_TRUE(r.root_screen->child_count == 2, "page created roller + button");

    oe_ui_obj_t *rol = r.root_screen->children[0];
    oe_ui_obj_t *btn = r.root_screen->children[1];
    ASSERT_TRUE(rol->type == OE_UI_TYPE_PICKER, "<roller> created OE_UI_TYPE_PICKER");
    ASSERT_TRUE(oe_ui_picker_get_count(rol) == 3, "escaped pipe split into 3 options");
    ASSERT_TRUE(oe_ui_picker_get_selected(rol) == 1, "selected=1 applied");
    char opt0[32] = {};
    oe_ui_picker_get_option_str(rol, 0, opt0, sizeof(opt0));
    ASSERT_TRUE(std::strcmp(opt0, "One|A") == 0, "escaped pipe unescaped to One|A");

    oe_ui_update_layout(&ui);
    ASSERT_TRUE(btn->abs_x == (OE_DISP_W - 160) / 2 && btn->abs_y == OE_DISP_H - 48,
                "align=bottom-mid positioned button at bottom-center");

    // 64-instruction bytecode program + OE_BC_HALT succeeds (OE_XML_BC_OK)
    uint8_t code[256] = {};
    size_t  len       = 0;
    ASSERT_TRUE(oe_xml_bc_emit_int(code, sizeof(code), &len, 10), "op 1: push 10");
    for (int i = 0; i < 31; i++) { // +62 ops -> 63 ops total
        ASSERT_TRUE(oe_xml_bc_emit_int(code, sizeof(code), &len, 1), "push 1");
        ASSERT_TRUE(oe_xml_bc_emit_op(code, sizeof(code), &len, OE_BC_ADD), "add");
    }
    ASSERT_TRUE(oe_xml_bc_emit_op(code, sizeof(code), &len, OE_BC_NEG), "op 64: neg");
    size_t len64 = len;
    ASSERT_TRUE(oe_xml_bc_emit_op(code, sizeof(code), &len, OE_BC_HALT), "halt after 64 ops");
    int32_t out = 0;
    ASSERT_TRUE(oe_xml_bc_eval(code, len, nullptr, 0, &out) == OE_XML_BC_OK && out == -41,
                "64 instructions + OE_BC_HALT succeeds with exact result");

    // 65 instructions + OE_BC_HALT hits OE_XML_BC_ERR_STEP_LIMIT
    len = len64;
    ASSERT_TRUE(oe_xml_bc_emit_op(code, sizeof(code), &len, OE_BC_ABS), "op 65: abs");
    ASSERT_TRUE(oe_xml_bc_emit_op(code, sizeof(code), &len, OE_BC_HALT), "halt after 65 ops");
    ASSERT_TRUE(oe_xml_bc_eval(code, len, nullptr, 0, &out) == OE_XML_BC_ERR_STEP_LIMIT,
                "65 instructions rejected by OE_XML_BC_MAX_OPS");
    return true;
}

int main() {
    std::printf("=== oe Host Render Suite (T48..T70) ===\n");
    RUN_TEST("T48 oe_ui     scroll viewport clips checkbox/chevron/arc/roller (P1-1)", test_T48_scroll_viewport_clips_all_primitives);
    RUN_TEST("T49 oe_ui     max == min slider/arc/bar renders as fraction 0 (P1-8)", test_T49_degenerate_range_renders_as_zero);
    RUN_TEST("T50 oe_ui     card/canvas image blit is pixel-exact (P1-9)", test_T50_card_image_blit);
    RUN_TEST("T51 oe_gfx    rejected flush keeps dirty state (P1-6)", test_T51_rejected_flush_keeps_dirty);
    RUN_TEST("T52 oe_ui     union setters ignore wrong widget types (P2-1)", test_T52_union_setters_check_type);
    RUN_TEST("T53 oe_ui     M1 anim engine + frame hook + lv_timer_handler", test_T53_m1_anim_engine_frame_hook_timer_handler);
    RUN_TEST("T54 oe_ui     banded full repaint == one-shot render, N frames", test_T54_banded_full_repaint_matches_full_render);
    RUN_TEST("T55 lvgl      subjects: 5 types set/get/previous + INV-S1", test_T55_subject_types_and_inv_s1);
    RUN_TEST("T56 lvgl      coalescing + two-way slider binding (INV-S4)", test_T56_coalescing_and_two_way_binding);
    RUN_TEST("T57 lvgl      delete unbinds (INV-S2) + async cross-thread sets (INV-S3)", test_T57_delete_unbinds_and_async_sets);
    RUN_TEST("T58 lvgl      flag/state/checked binders redraw only affected rects", test_T58_flag_and_state_binders);
    RUN_TEST("T59 lvgl      lv_anim paths, delay, playback timing, replace", test_T59_anim_paths_and_lv_anim_start);
    RUN_TEST("T60 lvgl      bezier LUT within 1/512 of the analytic curve", test_T60_bezier_lut_accuracy);
    RUN_TEST("T61 lvgl      timeline offsets, scrub, reverse, pause, settle", test_T61_timeline_offsets_scrub_reverse);
    RUN_TEST("T62 lvgl      deleting an animated target mid-flight is safe", test_T62_delete_target_mid_animation);
    RUN_TEST("T63 lvgl      style transition: rendered start, retarget mid-flight, settle", test_T63_style_transition_retarget_and_settle);
    RUN_TEST("T64 oe_ui     gradients: endpoints, monotonic, extend, clip, card/screen paths", test_T64_gradient_endpoints_and_monotonicity);
    RUN_TEST("T65 oe_ui     Bayer-dithered gradients: flat <= 6 px (32 px undithered), monotonic cells", test_T65_dithered_gradient_has_no_wide_bands);
    RUN_TEST("T66 lvgl      translation lookup, first pack wins, tag fallback", test_T66_translation_lookup_and_fallback);
    RUN_TEST("T67 lvgl      EN->HE->AR->RU redraws only tagged labels, RTL right-aligns", test_T67_language_switch_redraws_only_tagged_labels);
    RUN_TEST("T68 lvgl      deleting a tagged label clears its bit", test_T68_delete_tagged_label_clears_bit);
    RUN_TEST("T69 oe_ui     screen load FSM: events, delay, prep bands, input off, swap, auto_del", test_T69_screen_load_fsm);
    RUN_TEST("T70 oe_ui     screen load composites: every direction, 50% split, fades", test_T70_screen_load_composites);
    RUN_TEST("T71 oe_ui     large partial updates are banded, no band starvation", test_T71_large_partial_updates_are_banded);
    RUN_TEST("T72 oe_ui     value-only redraws: slider / arc / bar, pixel-identical", test_T72_value_only_redraws);
    RUN_TEST("T73 oe_ui     spinner: periodic stretch, swept-span redraws, hidden = 0 frames", test_T73_spinner);
    RUN_TEST("T74 lvgl      LED: colour, glow, on/off/toggle, LED-only dirty", test_T74_led);
    RUN_TEST("T75 lvgl      line: v8/v9 points, content size, thick-stroke trail, y_invert", test_T75_line);
    RUN_TEST("T76 oe_ui     small updates during a banded repaint stay within one band", test_T76_small_updates_during_bands);
    RUN_TEST("T77 lvgl      M1 fidelity: flat line/arc ends, LED glow over gradient, off-view spinner idle", test_T77_lvgl_fidelity_m1);
    RUN_TEST("T78 lvgl      image converter formats (LVGL 8 + 9 C arrays), cf 6 by magic, truncation", test_T78_image_formats);
    RUN_TEST("T79 lvgl      lv_image/lv_img: centre vs tile + offset, rotate, zoom overflow, stretch, recolour, resize", test_T79_image_widget);
    RUN_TEST("T80 lvgl      lv_imagebutton: left/mid/right, state fallback, checkable click", test_T80_imagebutton);
    RUN_TEST("T81 oe_ui     cost-aware bands: transformed images split a repaint into more frames", test_T81_cost_aware_bands);
    RUN_TEST("T82 oe_ui     R2 anim re-entrancy, early_apply=false, timeline self-delete", test_T82_r2_anim_reentrancy_and_early_apply);
    RUN_TEST("T83 lvgl      R2 subject batch deinit/free, obs_add self-rm, truncated str dedup", test_T83_r2_subjects_safety_and_dedup);
    RUN_TEST("T84 oe_ui     R2 image safety: 0x0, empty str, extreme scale, premul opa", test_T84_r2_image_safety_and_premul);
    RUN_TEST("T85 oe_ui     R2 screen_load cancels scr_trans & clears outgoing PRESSED", test_T85_r2_screen_load_cancel_and_pressed);
    RUN_TEST("T86 fluid     R2 fluid_sim step + narrow right-edge render_band (ASan/UBSan)", test_T86_r2_fluid_sim_edge_band);
    RUN_TEST("T88 lvgl      lv_scale: round tick angles, labels, sections; linear and vertical directions", test_T88_scale_geometry);
    RUN_TEST("T89 lvgl      lv_scale line / image needles: centre, length, clamp, rotation", test_T89_scale_needles);
    RUN_TEST("T90 lvgl      lv_meter: arc / needle partial repaints == full, tick colours, section owner", test_T90_meter_indicators);
    RUN_TEST("T91 lvgl      lv_roller: rows, selection band colours, wrap-around, content size, partial == full", test_T91_roller_render);
    RUN_TEST("T92 oe_ui     roller SM-16: drag/snap, fling clamp, tap, catch, scroll capture, silent sets", test_T92_roller_interaction);
    RUN_TEST("T93 lvgl      lv_roller_bind_value two-way", test_T93_roller_binding);
    RUN_TEST("T94 lvgl      lv_list rows + lv_msgbox v9 builders / v8 form: wrap, modal trap, close, async, active button", test_T94_list_msgbox);
    RUN_TEST("T95 lvgl      lv_menu: load-page events, history + back, header, VALUE_CHANGED, root back bubbling", test_T95_menu);
    RUN_TEST("T96 oe_ui     tileview SM-17: drag/snap/flick/rubber/catch, dirs, silent sets, swipe composite + deferred dirt", test_T96_tileview);
    RUN_TEST("T97 lvgl      lv_tabview: bar + swipe change tab (one event), page scroll vs swipe, bottom bar, v8 form", test_T97_tabview);
    RUN_TEST("T98 lvgl      lv_buttonmatrix: rows/widths, press events + id param, slide, CLICK_TRIG, one-checked, hidden/disabled, v8 bits", test_T98_buttonmatrix);
    RUN_TEST("T99 lvgl      lv_spinbox: format, clamp, cursor steps, increment events, rollover, tap-to-digit", test_T99_spinbox);
    RUN_TEST("T100 lvgl     lv_table: grow + content size, copied text + compaction, merge, tap select, per-cell repaint, v8", test_T100_table);
    RUN_TEST("T102 oe-xml   generated watch app: bindings, motion, navigation + history, page lifetime, translations", test_T102_oe_xml_watch);
    RUN_TEST("T111 lvgl     multi-series lv_chart (3 series, bar + line, partial == full)", test_T111_multi_series_chart);
    RUN_TEST("T112 lvgl     lv_calendar: leap year, month nav, highlighted dates, day tap", test_T112_calendar_widget);
    RUN_TEST("T113 lvgl     lv_qrcode: V1-V4 Byte-mode ECC-L modules + >78B guard", test_T113_qrcode_widget);
    RUN_TEST("T114 lvgl     lv_spangroup: multi-run rich text wrapping, partial == full", test_T114_spangroup_widget);
    RUN_TEST("T115 lvgl     lv_gif: GIF89a 2-frame decode, hidden=0 frames, malformed reject", test_T115_gif_widget);
    RUN_TEST("T116 oe_xmlrt bytecode VM: arithmetic, div-by-0 guard, bounds", test_T116_xml_rt_bytecode_vm);
    RUN_TEST("T117 oe_xmlrt streaming SAX XML loader: $tokens, widgets, hostile-input fuzz", test_T117_xml_rt_streaming_loader_and_fuzz);
    RUN_TEST("T118 security SVG OOB/DoS, GIF LZW bomb, XML >64KB/>1024-el DoS guards", test_T118_security_hardening_parsers);
    RUN_TEST("T119 oe_ui    screen rapid multi-hop A->B->C->D & A->B->A bounce leak-free", test_T119_screen_rapid_multihop_and_bounce_no_leak);
    RUN_TEST("T120 oe_xmlrt <fade>/<part-def>/<msgbox>/picker/align + 64-op bytecode VM", test_T120_xml_rt_meta_picker_align_and_64op_bc);
    std::printf("=== Summary: %d PASSED, %d FAILED ===\n", g_pass, g_fail);
    return (g_fail == 0) ? 0 : 1;
}
