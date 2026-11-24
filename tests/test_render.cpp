// Host render regression tests (Code Review P3-2): compiles the REAL oe_gfx.cpp, oe_fonts.c,
// oe_ui_core/widgets/render against a host 466x466 surface and a stub CO5300 panel
// (tests/host_stubs) to verify rasterizer behaviour that the FSM-only suite cannot reach.

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "oe_ui.h"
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

int main() {
    std::printf("=== ws-optimi Host Render Suite (T48..T52) ===\n");
    RUN_TEST("T48 oe_ui     scroll viewport clips checkbox/chevron/arc/roller (P1-1)", test_T48_scroll_viewport_clips_all_primitives);
    RUN_TEST("T49 oe_ui     max == min slider/arc/bar renders as fraction 0 (P1-8)", test_T49_degenerate_range_renders_as_zero);
    RUN_TEST("T50 oe_ui     card/canvas image blit is pixel-exact (P1-9)", test_T50_card_image_blit);
    RUN_TEST("T51 oe_gfx    rejected flush keeps dirty state (P1-6)", test_T51_rejected_flush_keeps_dirty);
    RUN_TEST("T52 oe_ui     union setters ignore wrong widget types (P2-1)", test_T52_union_setters_check_type);
    std::printf("=== Summary: %d PASSED, %d FAILED ===\n", g_pass, g_fail);
    return (g_fail == 0) ? 0 : 1;
}
