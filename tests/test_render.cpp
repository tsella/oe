// Host render regression tests (Code Review P3-2): compiles the REAL oe_gfx.cpp, oe_fonts.c,
// oe_ui_core/widgets/render against a host 466x466 surface and a stub CO5300 panel
// (tests/host_stubs) to verify rasterizer behaviour that the FSM-only suite cannot reach.

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <algorithm>

#include "oe_ui.h"
#include "lvgl.h"
#include "oe_co5300.h" // Host stub (tests/host_stubs/oe_co5300.h)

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

int main() {
    std::printf("=== ws-optimi Host Render Suite (T48..T54) ===\n");
    RUN_TEST("T48 oe_ui     scroll viewport clips checkbox/chevron/arc/roller (P1-1)", test_T48_scroll_viewport_clips_all_primitives);
    RUN_TEST("T49 oe_ui     max == min slider/arc/bar renders as fraction 0 (P1-8)", test_T49_degenerate_range_renders_as_zero);
    RUN_TEST("T50 oe_ui     card/canvas image blit is pixel-exact (P1-9)", test_T50_card_image_blit);
    RUN_TEST("T51 oe_gfx    rejected flush keeps dirty state (P1-6)", test_T51_rejected_flush_keeps_dirty);
    RUN_TEST("T52 oe_ui     union setters ignore wrong widget types (P2-1)", test_T52_union_setters_check_type);
    RUN_TEST("T53 oe_ui     M1 anim engine + frame hook + lv_timer_handler", test_T53_m1_anim_engine_frame_hook_timer_handler);
    RUN_TEST("T54 oe_ui     banded full repaint == one-shot render, N frames", test_T54_banded_full_repaint_matches_full_render);
    std::printf("=== Summary: %d PASSED, %d FAILED ===\n", g_pass, g_fail);
    return (g_fail == 0) ? 0 : 1;
}
