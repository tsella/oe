// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Host suite for oe-studio's native target (docs/OE_NATIVE_TARGET.md): the C generated from
// examples/oe_xml/watch/watch.xml with --target native, linked against oe_ui and oe_gfx only (no
// oe_lvgl_compat in this program), driven through the real input, animation and frame path.
// The generated files are committed; oe_studio's S-suite fails if they are stale.
#include <cstdio>
#include <cstring>
#include <string>
#include "oe_ui.h"
#include "oe_co5300.h" // Host stub (tests/host_stubs/oe_co5300.h)
#include "../examples/oe_xml/watch/gen_native/watch_gen.h"
#include "../examples/oe_xml/fitness/gen_native/fitness_gen.h"
#include "oe_ui_compose.h"

// ---------------------------------------------------------------------------
// Stub panel (the frames a flush or a page transition pushes)
// ---------------------------------------------------------------------------
static uint32_t g_push_calls = 0;
static uint16_t g_panel[OE_DISP_W * OE_DISP_H];
uint32_t oe_co5300_push_rect(const uint16_t *fb_be, int x0, int y0, int x1, int y1) {
    g_push_calls++;
    if (!fb_be) return 0;
    for (int y = y0; y <= y1; y++)
        memcpy(&g_panel[y * OE_DISP_W + x0], &fb_be[y * OE_DISP_W + x0], (size_t)(x1 - x0 + 1) * sizeof(uint16_t));
    return (uint32_t)((x1 - x0 + 1) * (y1 - y0 + 1));
}
uint32_t oe_co5300_push_circle_full(const uint16_t *fb_be) { return oe_co5300_push_rect(fb_be, 0, 0, OE_DISP_W - 1, OE_DISP_H - 1); }
uint32_t oe_co5300_push_circle_compose(const oe_co5300_layers_t *l) {
    g_push_calls++;
    if (!l) return 0;
    for (int y = 0; y < OE_DISP_H; y++) oe_co5300_compose_row(&g_panel[y * OE_DISP_W], 0, OE_DISP_W - 1, y, l);
    return (uint32_t)(OE_DISP_W * OE_DISP_H);
}
uint32_t oe_co5300_push_rect_stream(int x0, int y0, int x1, int y1, oe_co5300_stream_cb_t cb, void *user) {
    g_push_calls++;
    if (!cb) return 0;
    static uint16_t chunk[OE_DISP_W * 16];
    const int w = x1 - x0 + 1;
    for (int y = y0; y <= y1; y += 16) {
        int h = (y1 - y + 1) < 16 ? (y1 - y + 1) : 16;
        cb(chunk, x0, y, w, h, user);
        for (int j = 0; j < h; j++) memcpy(&g_panel[(y + j) * OE_DISP_W + x0], &chunk[j * w], (size_t)w * 2);
    }
    return (uint32_t)(w * (y1 - y0 + 1));
}
uint32_t oe_co5300_push_circle_stream(oe_co5300_stream_cb_t cb, void *user) { return oe_co5300_push_rect_stream(0, 0, OE_DISP_W - 1, OE_DISP_H - 1, cb, user); }
uint32_t oe_co5300_push_circle_crossfade(const uint16_t *a, const uint16_t *b, uint32_t alpha, uint32_t mask) {
    g_push_calls++;
    if (!a || !b) return 0;
    for (int y = 0; y < OE_DISP_H; y++) {
        if (!(mask & (1u << ((y * 16) / OE_DISP_H)))) continue;
        size_t o = (size_t)y * OE_DISP_W;
        oe_co5300_crossfade_row(&g_panel[o], a + o, b + o, OE_DISP_W, alpha);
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
static oe_touch_sample_t touch_at(int x, int y, bool down, bool edge) {
    oe_touch_sample_t tp = {};
    tp.pressed = down;
    tp.just_pressed = down && edge;
    tp.just_released = !down && edge;
    tp.x = tp.start_x = (int16_t)x;
    tp.y = tp.start_y = (int16_t)y;
    return tp;
}
static oe_ui_obj_t *find_label(oe_ui_obj_t *o, const char *text) {
    if (!o) return nullptr;
    if (o->type == OE_UI_TYPE_LABEL && strcmp(o->data.text, text) == 0) return o;
    for (uint8_t i = 0; i < o->child_count; i++)
        if (oe_ui_obj_t *r = find_label(o->children[i], text)) return r;
    return nullptr;
}
static oe_ui_obj_t *find_text(oe_ui_obj_t *o, const char *text) { // A label or a button with this text
    if (!o) return nullptr;
    if ((o->type == OE_UI_TYPE_LABEL || o->type == OE_UI_TYPE_BUTTON) && strcmp(o->data.text, text) == 0) return o;
    for (uint8_t i = 0; i < o->child_count; i++)
        if (oe_ui_obj_t *r = find_text(o->children[i], text)) return r;
    return nullptr;
}
static oe_ui_obj_t *find_type(oe_ui_obj_t *o, oe_ui_type_t t) {
    if (!o) return nullptr;
    for (uint8_t i = 0; i < o->child_count; i++) {
        oe_ui_obj_t *c = o->children[i];
        if (c->type == t) return c;
        if (oe_ui_obj_t *r = find_type(c, t)) return r;
    }
    return nullptr;
}
static int pool_in_use(const oe_ui_ctx_t *ui) {
    int n = 0;
    for (int i = 0; i < OE_UI_MAX_OBJECTS; i++) n += ui->pool[i].in_use ? 1 : 0;
    return n;
}

// The board's frame loop: <name>_frame every 16 ms
struct NativeDriver {
    int64_t t = 0;
    bool (*fn)(const oe_touch_sample_t *, int64_t) = watch_frame;
    bool frame(const oe_touch_sample_t *tp = nullptr) { t += 16000; return fn(tp, t); }
    void settle() { for (int i = 0; i < 150; i++) frame(); }
    void press(const oe_ui_obj_t *o) { oe_touch_sample_t dn = touch_at(o->abs_x + o->w / 2, o->abs_y + o->h / 2, true, true); frame(&dn); }
    void release(const oe_ui_obj_t *o) { oe_touch_sample_t up = touch_at(o->abs_x + o->w / 2, o->abs_y + o->h / 2, false, true); frame(&up); }
    void tap(const oe_ui_obj_t *o) { press(o); release(o); }
    void drag(int x0, int y, int x1, int steps) {
        oe_touch_sample_t dn = touch_at(x0, y, true, true);
        frame(&dn);
        int px = x0;
        for (int k = 1; k <= steps; k++) {
            int x = x0 + (x1 - x0) * k / steps;
            oe_touch_sample_t mv = touch_at(x, y, true, false);
            mv.dx = (int16_t)(x - px);
            px = x;
            frame(&mv);
        }
        oe_touch_sample_t up = touch_at(x1, y, false, true);
        frame(&up);
    }
};

static int g_wakes = 0;
static void on_wake(void) { g_wakes++; }

// ---------------------------------------------------------------------------
// T103: the native watch app — direct bindings (set → widgets in the same call), two-way links,
// async sets drained by the frame hook (with a wake callback), look cascades on state changes
// (part root keeps its pressed look after its tap handler is attached), motion, navigation with
// history and page lifetime (binding slots freed with the page), translations, 0-frame idle,
// and partial frames equal to a full render.
// ---------------------------------------------------------------------------
static bool test_T103_native_watch() {
    static oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, OE_DISP_W, OE_DISP_H);
    oe_ui_set_global_dither(&ui, OE_UI_DITHER_NONE);
    static HostSurface front_s, back_s;
    NativeDriver d;
    watch_init(&ui, &front_s.s, &back_s.s);
    watch_set_wake(on_wake);
    oe_ui_obj_t *home = watch_page(WATCH_PAGE_HOME);
    ASSERT_TRUE(home && ui.active_screen == home && watch_current() == WATCH_PAGE_HOME, "start page loaded");
    d.settle();
    ASSERT_TRUE(watch_ui.home_title && strcmp(watch_ui.home_title->data.text, "Home") == 0, "@home translated (en)");
    ASSERT_TRUE(watch_ui.home_title->y == 70, "intro motion ends at y = 70");
    ASSERT_TRUE(watch_ui.vol_slider->data.value == 40, "intro motion ends at value 40");
    ASSERT_TRUE(find_label(home, "82%") && find_label(home, "Vol 40"), "fmt() and . bindings at their initial values");

    // Direct bindings: a set updates its widgets before it returns
    watch_set_batt(55);
    watch_set_volume(7);
    ASSERT_TRUE(find_label(home, "55%") && find_label(home, "Vol 7") && !find_label(home, "82%"), "bound labels update in the set");
    ASSERT_TRUE(watch_ui.vol_slider->data.value == 7, "linked slider follows its var");
    oe_ui_obj_t *bar = find_type(home, OE_UI_TYPE_BAR);
    ASSERT_TRUE(bar && bar->data.value == 55, "linked bar follows its var");
    watch_set_batt(250);
    ASSERT_TRUE(watch_get_batt() == 100 && find_label(home, "100%"), "setter clamps to the var's max");
    // Two-way: dragging the slider writes the var (and the label follows)
    oe_ui_obj_t *sl = watch_ui.vol_slider;
    d.drag(sl->abs_x + 20, sl->abs_y + 8, sl->abs_x + sl->w - 2, 8);
    d.frame();
    ASSERT_TRUE(watch_get_volume() > 90 && find_label(home, (std::string("Vol ") + std::to_string(watch_get_volume())).c_str()),
                "dragging the slider sets volume and its label");

    // Async: stored, the wake callback runs, applied by the next frame
    const int wakes0 = g_wakes;
    watch_set_volume_async(33);
    watch_set_dnd_async(true);
    ASSERT_TRUE(g_wakes == wakes0 + 2 && watch_get_volume() != 33, "async set waits for the frame (and wakes the UI task)");
    d.frame();
    ASSERT_TRUE(watch_get_volume() == 33 && watch_get_dnd() && find_label(home, "Vol 33"), "frame hook drains the async sets");
    watch_set_dnd(false);

    // Idle: no frame is busy and nothing is pushed
    d.settle();
    const uint32_t pushes = g_push_calls;
    int busy = 0;
    for (int i = 0; i < 10; i++) busy += d.frame() ? 1 : 0;
    ASSERT_TRUE(busy == 0 && g_push_calls == pushes, "idle: 0 busy frames, 0 pushes");
    watch_set_volume(watch_get_volume());
    ASSERT_TRUE(!d.frame() && g_push_calls == pushes, "setting a var to its value repaints nothing");

    // Look cascade: the part root (with its tap handler) shows its pressed look, then the base one
    oe_ui_obj_t *nav = watch_ui.nav;
    ASSERT_TRUE(nav && find_label(nav, "Settings"), "nav_button part instance with its input text");
    const oe_ui_color_t base = nav->style.bg_color;
    d.press(nav);
    ASSERT_TRUE(nav->style.bg_color.r == 0x36 && nav->style.bg_color.g == 0xD1 && nav->style.bg_color.b == 0xDC, "bg.pressed while pressed");
    oe_ui_obj_t *nav_l = find_label(nav, "Settings");
    ASSERT_TRUE(nav_l->style.text_color.r == 0 && nav_l->style.text_color.g == 0 && nav_l->style.text_color.b == 0, "label text-color.pressed");

    // Navigation: releasing goes to settings (created on demand)
    const int pool_home = pool_in_use(&ui);
    d.release(nav);
    ASSERT_TRUE(nav->style.bg_color.r == base.r && nav->style.bg_color.g == base.g && nav->style.bg_color.b == base.b, "base look again after release");
    d.settle();
    oe_ui_obj_t *settings = ui.active_screen;
    ASSERT_TRUE(watch_current() == WATCH_PAGE_SETTINGS && settings != home && settings == watch_page(WATCH_PAGE_SETTINGS), "go:settings");
    oe_ui_obj_t *cb = find_type(settings, OE_UI_TYPE_CHECKBOX);
    oe_ui_obj_t *mood = find_label(settings, "Ringing");
    ASSERT_TRUE(cb && mood, "settings page widgets and the ternary label");
    d.tap(cb);
    d.frame();
    ASSERT_TRUE(watch_get_dnd() && strcmp(mood->data.text, "Silent") == 0, "checkbox link + ternary binding");
    oe_ui_obj_t *roller = find_type(settings, OE_UI_TYPE_PICKER);
    ASSERT_TRUE(roller && roller->data.value == 1, "linked roller starts at timeout = 1");
    watch_set_timeout(3);
    ASSERT_TRUE(roller->data.value == 3, "roller follows its var");

    // Back to home: the settings page (not keep) is deleted with its bindings
    oe_ui_obj_t *back = find_label(settings, "Back");
    ASSERT_TRUE(back, "@back button label");
    d.tap(back);
    d.settle();
    ASSERT_TRUE(watch_current() == WATCH_PAGE_HOME && ui.active_screen == home, "go:home");
    ASSERT_TRUE(pool_in_use(&ui) == pool_home, "the settings page was deleted");
    watch_set_dnd(false); // Its mood label is gone: the binding slot must not be called
    watch_set_dnd(true);
    ASSERT_TRUE(watch_ui.home_title && watch_ui.home_title->y == 70 && !watch_ui.mood, "home handles survive (keep); settings handles cleared");
    // History: back() returns to settings, recreated fresh and bound to the current state
    watch_back();
    d.settle();
    ASSERT_TRUE(watch_current() == WATCH_PAGE_SETTINGS && find_label(ui.active_screen, "Silent"), "back() recreates settings at dnd = true");
    for (int i = 0; i < 5; i++) { watch_back(); d.settle(); } // Recreating pages again and again never runs out of slots
    watch_go(WATCH_PAGE_SETTINGS, OE_UI_SCR_ANIM_NONE, 0);
    d.settle();
    watch_set_dnd(false);
    ASSERT_TRUE(find_label(ui.active_screen, "Ringing"), "bindings of a page recreated many times still update");
    watch_go(WATCH_PAGE_HOME, OE_UI_SCR_ANIM_FADE_IN, 200);
    d.settle();
    ASSERT_TRUE(watch_current() == WATCH_PAGE_HOME, "animated go:home");

    // Translations switch tagged labels; unknown languages are ignored
    watch_set_language("he");
    ASSERT_TRUE(strcmp(watch_ui.home_title->data.text, "בית") == 0 && strcmp(watch_language(), "he") == 0, "lang he");
    watch_set_language("xx");
    ASSERT_TRUE(strcmp(watch_language(), "he") == 0, "unknown language ignored");
    watch_set_language("en");
    d.settle();

    // Partial updates equal a full render
    HostSurface ref;
    memset(ref.s.px, 0, (size_t)OE_DISP_W * OE_DISP_H * 2);
    oe_ui_update_layout(&ui);
    oe_ui_render_screen_full(&ui, ui.active_screen, &ref.s);
    oe_gfx_surface_t *fs = watch_front();
    ASSERT_TRUE(fs && memcmp(fs->px, ref.s.px, (size_t)OE_DISP_W * OE_DISP_H * 2) == 0, "front surface == full render");
    return true;
}

static bool same(oe_ui_color_t a, uint32_t hex) { return a.r == ((hex >> 16) & 255) && a.g == ((hex >> 8) & 255) && a.b == (hex & 255); }

// ---------------------------------------------------------------------------
// T104: the native fitness app — oe_ui_compose menu (sections, a switch in an item, page links,
// back button), a modal message box closed from its own footer button and by a page change,
// translated table cells, a colour var bound to looks (inline and inside a part's cascade), a
// part slot, and the chart fed by an expression.
// ---------------------------------------------------------------------------
static bool test_T104_native_fitness() {
    static oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, OE_DISP_W, OE_DISP_H);
    oe_ui_set_global_dither(&ui, OE_UI_DITHER_NONE);
    ASSERT_TRUE(ui.compose_ops == nullptr, "a native app's context has no compose ops (events go through on_event)");
    static HostSurface front_s, back_s;
    NativeDriver d;
    d.fn = fitness_frame;
    fitness_init(&ui, &front_s.s, &back_s.s);
    d.settle();
    oe_ui_obj_t *today = ui.active_screen;
    ASSERT_TRUE(fitness_current() == FITNESS_PAGE_TODAY && strcmp(fitness_ui.title->data.text, "Today") == 0, "start page, translated title");
    ASSERT_TRUE(find_label(today, "72 bpm"), "bound bpm label");
    const int pts = fitness_ui.trend->data.chart_count;
    fitness_set_hr(90);
    ASSERT_TRUE(find_label(today, "90 bpm") && fitness_ui.trend->data.chart_count == pts + 1, "hr updates the label and pushes a chart point");
    // Colour var: the title (inline) and the more button's border (inside its chip cascade)
    ASSERT_TRUE(same(fitness_ui.title->style.text_color, 0x36D1DC) && same(fitness_ui.more->style.border_color, 0x36D1DC), "accent at its initial colour");
    d.tap(fitness_ui.amber);
    ASSERT_TRUE(same(fitness_get_accent(), 0xE0902C) && same(fitness_ui.title->style.text_color, 0xE0902C), "set:accent from a button in the part's slot");
    ASSERT_TRUE(same(fitness_ui.more->style.border_color, 0xE0902C), "bound border colour inside a look cascade");
    d.press(fitness_ui.more);
    ASSERT_TRUE(same(fitness_ui.more->style.bg_color, 0x33405A) && same(fitness_ui.more->style.border_color, 0xE0902C), "pressed look keeps the bound border");
    d.release(fitness_ui.more);
    d.settle();

    // Menu: the root page with a linked switch, the switch writes its var
    ASSERT_TRUE(fitness_current() == FITNESS_PAGE_SETTINGS && fitness_ui.menu, "go:settings");
    ASSERT_TRUE(oe_ui_menu_current(fitness_ui.menu) == fitness_ui.main, "the menu shows its root page");
    oe_ui_obj_t *back_btn = oe_ui_menu_back_button(fitness_ui.menu);
    ASSERT_TRUE(back_btn && (back_btn->flags & OE_UI_FLAG_HIDDEN), "no back button on the root page");
    ASSERT_TRUE(oe_ui_switch_is_checked(fitness_ui.haptics_sw), "haptics switch follows its var");
    d.tap(fitness_ui.haptics_sw);
    ASSERT_TRUE(!fitness_get_haptics(), "switch writes the var");

    // Message box: shown from an item, modal; OK sets hr and closes it from its own handler
    fitness_set_hr(140);
    d.tap(fitness_ui.reset_item);
    d.settle();
    oe_ui_obj_t *ok = find_text(ui.active_screen, "OK");
    ASSERT_TRUE(ok && find_label(ui.active_screen, "Reset today?"), "show:reset opens the box over the page");
    const int pool_box = pool_in_use(&ui);
    d.tap(ok);
    d.settle();
    ASSERT_TRUE(fitness_get_hr() == 72 && !find_text(ui.active_screen, "OK") && pool_in_use(&ui) < pool_box, "OK: set:hr=72; close:reset (deleted from its own handler)");
    fitness_show_reset();
    d.settle();
    ASSERT_TRUE(find_text(ui.active_screen, "Cancel"), "shown again");
    fitness_set_language("he");
    fitness_close_reset();
    fitness_show_reset();
    d.settle();
    ASSERT_TRUE(find_text(ui.active_screen, "ביטול"), "button text resolves the language when the box is shown");
    fitness_set_language("en");
    fitness_close_reset();

    // Page link to the zones page; translated cells and a bound cell
    d.tap(fitness_ui.zones_item);
    d.settle();
    ASSERT_TRUE(oe_ui_menu_current(fitness_ui.menu) == fitness_ui.zones && !(back_btn->flags & OE_UI_FLAG_HIDDEN), "page link + back button");
    oe_ui_obj_t *tbl = fitness_ui.zones_table;
    ASSERT_TRUE(strcmp(oe_ui_table_get_cell(tbl, 0, 0), "Rest") == 0 && strcmp(oe_ui_table_get_cell(tbl, 1, 1), "> 132") == 0, "@rest and {'> ' . (hr + 60)}");
    fitness_set_language("he");
    ASSERT_TRUE(strcmp(oe_ui_table_get_cell(tbl, 0, 0), "מנוחה") == 0 && strcmp(oe_ui_table_get_cell(tbl, 1, 0), "שיא") == 0, "cells follow the language");
    fitness_set_language("en");
    fitness_set_hr(100);
    ASSERT_TRUE(strcmp(oe_ui_table_get_cell(tbl, 1, 1), "> 160") == 0, "bound cell follows hr");
    d.tap(back_btn);
    d.settle();
    ASSERT_TRUE(oe_ui_menu_current(fitness_ui.menu) == fitness_ui.main, "back button returns to the root page");

    // A box open while the page changes is closed with it
    fitness_show_reset();
    d.settle();
    fitness_go(FITNESS_PAGE_TODAY, OE_UI_SCR_ANIM_NONE, 0);
    d.settle();
    ASSERT_TRUE(fitness_current() == FITNESS_PAGE_TODAY && ui.active_screen == today && !find_text(ui.active_screen, "OK"), "page change closes the box");
    fitness_show_reset(); // Its handle was cleared: it opens again
    d.settle();
    ASSERT_TRUE(find_text(ui.active_screen, "OK"), "the box opens again on the new page");
    fitness_close_reset();

    d.settle();
    int busy = 0;
    for (int i = 0; i < 10; i++) busy += d.frame() ? 1 : 0;
    ASSERT_TRUE(busy == 0, "idle");
    HostSurface ref;
    memset(ref.s.px, 0, (size_t)OE_DISP_W * OE_DISP_H * 2);
    oe_ui_update_layout(&ui);
    oe_ui_render_screen_full(&ui, ui.active_screen, &ref.s);
    ASSERT_TRUE(memcmp(fitness_front()->px, ref.s.px, (size_t)OE_DISP_W * OE_DISP_H * 2) == 0, "front surface == full render");
    return true;
}

// ---------------------------------------------------------------------------
// T105: oe_ui_compose without compose ops (the native path): part handlers on on_event, reports on
// the owner's on_event with the part as target, state released when the owner is deleted.
// ---------------------------------------------------------------------------
static int g_ev_n = 0;
static oe_ui_event_code_t g_ev_code;
static oe_ui_obj_t *g_ev_target = nullptr;
static void on_owner(const oe_ui_event_t *e) { g_ev_n++; g_ev_code = e->code; g_ev_target = e->target; }
static int g_del_calls = 0;
static void count_deletes(oe_ui_obj_t *) { g_del_calls++; }

static oe_ui_ctx_t *g_t105_ctx;
static oe_gfx_surface_t *g_t105_s;
static bool t105_frame(const oe_touch_sample_t *tp, int64_t t) { return oe_ui_step_and_render(g_t105_ctx, g_t105_s, tp, t, 0.016f); }

static bool test_T105_compose_native_ops() {
    static oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, OE_DISP_W, OE_DISP_H);
    static HostSurface s;
    g_t105_ctx = &ui;
    g_t105_s = &s.s;
    oe_ui_obj_t *scr = oe_ui_screen_create(&ui);
    oe_ui_screen_load(&ui, scr);
    NativeDriver d;
    d.fn = t105_frame;

    // Tab view: a bar tap reports VALUE_CHANGED on the tabview; set_active does not
    oe_ui_obj_t *tv = oe_ui_tabview_create(&ui, scr);
    ASSERT_TRUE(tv && oe_ui_tabview_add_tab(&ui, tv, "A") && oe_ui_tabview_add_tab(&ui, tv, "B") && oe_ui_tabview_add_tab(&ui, tv, "C"), "tab view with 3 tabs");
    ASSERT_TRUE(oe_ui_tabview_count(tv) == 3 && oe_ui_tabview_active(tv) == 0, "count and first tab");
    oe_ui_set_event_cb(tv, on_owner, NULL);
    d.settle();
    oe_ui_obj_t *bar = oe_ui_tabview_bar(tv);
    g_ev_n = 0;
    d.tap(bar->children[2]);
    d.settle();
    ASSERT_TRUE(g_ev_n == 1 && g_ev_code == OE_UI_EV_VALUE_CHANGED && g_ev_target == tv, "a tab tap reports once on the tabview");
    ASSERT_TRUE(oe_ui_tabview_active(tv) == 2 && (bar->children[2]->state & OE_UI_STATE_CHECKED) && !(bar->children[0]->state & OE_UI_STATE_CHECKED), "tab 2 active and marked");
    oe_ui_tabview_set_active(&ui, tv, 0, false);
    ASSERT_TRUE(g_ev_n == 1 && oe_ui_tabview_active(tv) == 0, "set_active is silent");
    oe_ui_obj_delete(&ui, tv);
    ASSERT_TRUE(oe_ui_tabview_count(tv) == 0 && !oe_ui_tabview_bar(tv), "deleting the tabview releases its state");

    // Menu: a page link, page changes reported, the back tap reported with the button as target
    oe_ui_obj_t *menu = oe_ui_menu_create(&ui, scr);
    oe_ui_obj_t *pa = oe_ui_menu_page_create(&ui, menu, "A"), *pb = oe_ui_menu_page_create(&ui, menu, "B");
    oe_ui_obj_t *item = oe_ui_menu_cont_create(&ui, pa);
    ASSERT_TRUE(menu && pa && pb && item, "menu with two pages and an item");
    oe_ui_menu_set_load_page(&ui, item, pb);
    oe_ui_set_event_cb(menu, on_owner, NULL);
    g_ev_n = 0;
    oe_ui_menu_set_page(&ui, menu, pa);
    ASSERT_TRUE(g_ev_n == 1 && g_ev_code == OE_UI_EV_VALUE_CHANGED && oe_ui_menu_current(menu) == pa, "set_page reports VALUE_CHANGED");
    d.settle();
    d.tap(item);
    d.settle();
    oe_ui_obj_t *back = oe_ui_menu_back_button(menu);
    ASSERT_TRUE(oe_ui_menu_current(menu) == pb && g_ev_n == 2 && back && !(back->flags & OE_UI_FLAG_HIDDEN), "the linked item opens page B; back button shown");
    ASSERT_TRUE(!oe_ui_menu_back_is_root(menu, back), "history is not empty");
    d.tap(back);
    d.settle();
    ASSERT_TRUE(oe_ui_menu_current(menu) == pa && g_ev_n == 4 && g_ev_code == OE_UI_EV_CLICKED && g_ev_target == back, "back: page change, then CLICKED on the menu with the button as target");
    ASSERT_TRUE(oe_ui_menu_back_is_root(menu, back), "back at the root");
    oe_ui_obj_delete(&ui, menu);
    ASSERT_TRUE(!oe_ui_menu_current(menu) && !oe_ui_menu_back_button(menu), "deleting the menu releases its state");

    // Message box: footer events, then the close button deletes it
    oe_ui_obj_t *mb = oe_ui_msgbox_create(&ui, NULL);
    ASSERT_TRUE(mb && mb->type == OE_UI_TYPE_MODAL && oe_ui_msgbox_add_title(&ui, mb, "Title"), "modal box with a title");
    oe_ui_obj_t *close = oe_ui_msgbox_add_close_button(&ui, mb);
    oe_ui_msgbox_set_footer_events(&ui, mb, true);
    oe_ui_obj_t *f0 = oe_ui_msgbox_add_footer_button(&ui, mb, "One"), *f1 = oe_ui_msgbox_add_footer_button(&ui, mb, "Two");
    ASSERT_TRUE(close && f0 && f1 && oe_ui_msgbox_active_button(mb) == 0xFFFF, "close and footer buttons, none active");
    oe_ui_set_event_cb(mb, on_owner, NULL);
    d.settle();
    g_ev_n = 0;
    d.tap(f1);
    ASSERT_TRUE(g_ev_n == 1 && g_ev_code == OE_UI_EV_VALUE_CHANGED && oe_ui_msgbox_active_button(mb) == 1, "footer tap reports with the active button");
    d.tap(close);
    d.settle();
    ASSERT_TRUE(!mb->in_use && !oe_ui_msgbox_title(mb), "the close button deletes the box and its state");

    // Delete listeners: once per object, children first
    ASSERT_TRUE(oe_ui_add_delete_listener(count_deletes) && oe_ui_add_delete_listener(count_deletes), "adding a listener twice is a no-op");
    oe_ui_obj_t *list = oe_ui_list_create(&ui, scr);
    ASSERT_TRUE(list && oe_ui_list_add_text(&ui, list, "Head") && oe_ui_list_add_button(&ui, list, NULL, "Row"), "list with a text and a button row");
    g_del_calls = 0;
    oe_ui_obj_delete(&ui, list);
    ASSERT_TRUE(g_del_calls == 3, "the listener runs for the list and both rows");
    return true;
}

int main() {
    std::printf("=== ws-optimi Host Native App Suite (T103..T105) ===\n");
    RUN_TEST("T103 oe-xml   native watch app: direct bindings, async sets, look cascades, navigation, translations, 0-frame idle", test_T103_native_watch);
    RUN_TEST("T104 oe-xml   native fitness app: menu, message box, translated cells, colour looks, part slot, chart", test_T104_native_fitness);
    RUN_TEST("T105 oe_ui    oe_ui_compose on the native path: part handlers, owner reports with targets, state released on delete", test_T105_compose_native_ops);
    std::printf("=== Summary: %d PASSED, %d FAILED ===\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
