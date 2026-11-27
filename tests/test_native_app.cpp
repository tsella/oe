// Host suite for oe-studio's native target (docs/OE_NATIVE_TARGET.md): the C generated from
// examples/oe_xml/watch/watch.xml with --target native, linked against oe_ui and oe_gfx only (no
// oe_lvgl_compat in this program), driven through the real input, animation and frame path.
// The generated files are committed; tools/oe_studio's S-suite fails if they are stale.
#include <cstdio>
#include <cstring>
#include <string>
#include "oe_ui.h"
#include "oe_co5300.h" // Host stub (tests/host_stubs/oe_co5300.h)
#include "../examples/oe_xml/watch/gen_native/watch_gen.h"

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
    bool frame(const oe_touch_sample_t *tp = nullptr) { t += 16000; return watch_frame(tp, t); }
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

int main() {
    std::printf("=== ws-optimi Host Native App Suite (T103) ===\n");
    RUN_TEST("T103 oe-xml   native watch app: direct bindings, async sets, look cascades, navigation, translations, 0-frame idle", test_T103_native_watch);
    std::printf("=== Summary: %d PASSED, %d FAILED ===\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
