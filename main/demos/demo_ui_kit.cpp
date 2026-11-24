// Demo 9: ws_ui Retained-Mode UI/UX Primitive Library Showcase
// Demonstrates all 12 LVGL-comparable bare-metal primitives running at 60 FPS (< 16 ms)
// with 0-frame idle power savings:
//   Card, Label, Button (click + long-press), Switch (spring), Checkbox,
//   Slider (live CO5300 brightness!), Radial Arc Dial, Progress Bar,
//   Rolling Odometer Counter, Live Sparkline Chart, Inertial Scroll, Toast & Modal!

#include "demo_registry.h"
#include "ws_ui.h"
#include "ws_co5300.h"
#include "esp_heap_caps.h"

#include <stdio.h>

static ws_ui_ctx_t *s_ui       = NULL;
static bool         s_ui_built = false;

static ws_ui_obj_t *s_scr          = NULL;
static ws_ui_obj_t *s_scroll       = NULL;
static ws_ui_obj_t *s_arc          = NULL;
static ws_ui_obj_t *s_roller       = NULL;
static ws_ui_obj_t *s_bar          = NULL;
static ws_ui_obj_t *s_sw_theme     = NULL;
static ws_ui_obj_t *s_cb_chart     = NULL;
static ws_ui_obj_t *s_slider       = NULL;
static ws_ui_obj_t *s_lbl_bright   = NULL;
static ws_ui_obj_t *s_chart        = NULL;
static ws_ui_obj_t *s_toast        = NULL;
static ws_ui_obj_t *s_modal        = NULL;

static int64_t s_last_chart_us = 0;
static int64_t s_cur_now_us    = 0;

static void on_arc_changed(const ws_ui_event_t *ev) {
    if (ev->code != WS_UI_EV_VALUE_CHANGED || !s_ui) return;
    char buf[16];
    snprintf(buf, sizeof(buf), "%03ld", (long)ev->value);
    ws_ui_roller_set_text(s_ui, s_roller, buf, s_cur_now_us);
    ws_ui_bar_set_value(s_ui, s_bar, ev->value, true);
}

static void on_slider_changed(const ws_ui_event_t *ev) {
    if (ev->code != WS_UI_EV_VALUE_CHANGED || !s_ui) return;
    ws_ui_label_set_text_fmt(s_ui, s_lbl_bright, "OLED BRIGHTNESS: %ld%%", (long)ev->value);
    uint8_t lvl = (uint8_t)(25 + (ev->value * 230) / 100);
    ws_co5300_set_brightness(lvl);
}

static void on_switch_theme(const ws_ui_event_t *ev) {
    if (ev->code != WS_UI_EV_VALUE_CHANGED || !s_ui) return;
    ws_ui_theme_t th = ev->value ? ws_ui_theme_high_contrast() : ws_ui_theme_amoled_dark();
    ws_ui_set_theme(s_ui, &th);
    ws_ui_toast_show(s_ui, s_toast, ev->value ? "HIGH CONTRAST ON" : "AMOLED DARK THEME",
                     s_cur_now_us, 1600);
}

static void on_btn_toast(const ws_ui_event_t *ev) {
    if (!s_ui) return;
    if (ev->code == WS_UI_EV_CLICKED) {
        ws_ui_toast_show(s_ui, s_toast, "BUTTON CLICKED!", s_cur_now_us, 1500);
    } else if (ev->code == WS_UI_EV_LONG_PRESSED) {
        ws_ui_toast_show(s_ui, s_toast, "LONG PRESS FIRED!", s_cur_now_us, 1800);
    }
}

static void on_btn_open_modal(const ws_ui_event_t *ev) {
    if (ev->code == WS_UI_EV_CLICKED && s_ui) {
        ws_ui_modal_show(s_ui, s_modal, true);
    }
}

static void on_btn_close_modal(const ws_ui_event_t *ev) {
    if (ev->code == WS_UI_EV_CLICKED && s_ui) {
        ws_ui_modal_show(s_ui, s_modal, false);
        ws_ui_toast_show(s_ui, s_toast, "MODAL DISMISSED", s_cur_now_us, 1300);
    }
}

static void ui_kit_build(void) {
    if (s_ui_built) return;
    s_ui = (ws_ui_ctx_t *)heap_caps_calloc(1, sizeof(ws_ui_ctx_t), MALLOC_CAP_SPIRAM);
    if (!s_ui) return;
    s_ui_built = true;

    ws_ui_ctx_init(s_ui, WS_DISP_W, WS_DISP_H);
    s_scr = ws_ui_screen_create(s_ui);

    // Scrollable main viewport cleanly tucked inside circular chrome (y = 66..398)
    s_scroll = ws_ui_scroll_create(s_ui, s_scr, 344, 330);
    ws_ui_set_pos(s_ui, s_scroll, 61, 66);
    ws_ui_set_layout(s_ui, s_scroll, WS_UI_LAYOUT_FLEX_COL, WS_UI_ALIGN_START, WS_UI_ALIGN_CENTER, 12);

    // --- Card 1: Rotary Arc Dial + Mechanical Odometer Roller + Spring Progress Bar ---
    ws_ui_obj_t *c1 = ws_ui_card_create(s_ui, s_scroll, 320, 184);
    ws_ui_set_layout(s_ui, c1, WS_UI_LAYOUT_FLEX_COL, WS_UI_ALIGN_CENTER, WS_UI_ALIGN_CENTER, 8);

    ws_ui_obj_t *row1 = ws_ui_card_create(s_ui, c1, 296, 124);
    row1->style.has_bg = false;
    row1->style.border_width = 0;
    ws_ui_set_padding(s_ui, row1, 4, 2);
    ws_ui_set_layout(s_ui, row1, WS_UI_LAYOUT_FLEX_ROW, WS_UI_ALIGN_SPACE_BETWEEN, WS_UI_ALIGN_CENTER, 10);

    s_arc = ws_ui_arc_create(s_ui, row1, 118, 0, 100, 68);
    ws_ui_set_event_cb(s_arc, on_arc_changed, NULL);

    ws_ui_obj_t *col_r = ws_ui_card_create(s_ui, row1, 152, 108);
    col_r->style.has_bg = false;
    col_r->style.border_width = 0;
    ws_ui_set_padding(s_ui, col_r, 0, 0);
    ws_ui_set_layout(s_ui, col_r, WS_UI_LAYOUT_FLEX_COL, WS_UI_ALIGN_CENTER, WS_UI_ALIGN_CENTER, 6);

    ws_ui_obj_t *l_dial = ws_ui_label_create(s_ui, col_r, "ROTARY DIAL");
    ws_ui_set_size(s_ui, l_dial, 146, 20);
    l_dial->style.text_color = s_ui->theme.text_muted;

    s_roller = ws_ui_roller_create(s_ui, col_r, "068");
    ws_ui_set_size(s_ui, s_roller, 134, 58);

    s_bar = ws_ui_bar_create(s_ui, c1, 286, 14, 0, 100, 68);

    // --- Card 2: Brightness Slider + Spring Switch + Checkbox ---
    ws_ui_obj_t *c2 = ws_ui_card_create(s_ui, s_scroll, 320, 146);
    ws_ui_set_layout(s_ui, c2, WS_UI_LAYOUT_FLEX_COL, WS_UI_ALIGN_CENTER, WS_UI_ALIGN_CENTER, 8);

    s_lbl_bright = ws_ui_label_create(s_ui, c2, "OLED BRIGHTNESS: 82%");
    ws_ui_set_size(s_ui, s_lbl_bright, 280, 20);
    s_lbl_bright->style.text_color = s_ui->theme.text_muted;

    s_slider = ws_ui_slider_create(s_ui, c2, 286, 0, 100, 82);
    ws_ui_set_event_cb(s_slider, on_slider_changed, NULL);

    ws_ui_obj_t *row2 = ws_ui_card_create(s_ui, c2, 286, 42);
    row2->style.has_bg = false;
    row2->style.border_width = 0;
    ws_ui_set_padding(s_ui, row2, 0, 0);
    ws_ui_set_layout(s_ui, row2, WS_UI_LAYOUT_FLEX_ROW, WS_UI_ALIGN_SPACE_BETWEEN, WS_UI_ALIGN_CENTER, 8);

    s_cb_chart = ws_ui_checkbox_create(s_ui, row2, "LIVE CHART", true);
    ws_ui_set_size(s_ui, s_cb_chart, 168, 34);

    s_sw_theme = ws_ui_switch_create(s_ui, row2, false);
    ws_ui_set_event_cb(s_sw_theme, on_switch_theme, NULL);

    // --- Card 3: Buttons (Click / Long-Press / Modal) ---
    ws_ui_obj_t *c3 = ws_ui_card_create(s_ui, s_scroll, 320, 74);
    ws_ui_set_layout(s_ui, c3, WS_UI_LAYOUT_FLEX_ROW, WS_UI_ALIGN_SPACE_BETWEEN, WS_UI_ALIGN_CENTER, 12);

    ws_ui_obj_t *b_toast = ws_ui_button_create(s_ui, c3, "TOAST / HOLD", 138, 44);
    ws_ui_set_event_cb(b_toast, on_btn_toast, NULL);

    ws_ui_obj_t *b_modal = ws_ui_button_create(s_ui, c3, "OPEN MODAL", 138, 44);
    b_modal->style.bg_color     = s_ui->theme.secondary;
    b_modal->style.border_color = s_ui->theme.secondary;
    ws_ui_set_event_cb(b_modal, on_btn_open_modal, NULL);

    // --- Card 4: Live Frame-Time Sparkline Chart ---
    ws_ui_obj_t *c4 = ws_ui_card_create(s_ui, s_scroll, 320, 118);
    ws_ui_set_layout(s_ui, c4, WS_UI_LAYOUT_FLEX_COL, WS_UI_ALIGN_CENTER, WS_UI_ALIGN_CENTER, 6);

    ws_ui_obj_t *l_ch = ws_ui_label_create(s_ui, c4, "WS_UI FRAME LATENCY (0-16MS)");
    ws_ui_set_size(s_ui, l_ch, 290, 20);
    l_ch->style.text_color = s_ui->theme.text_muted;

    s_chart = ws_ui_chart_create(s_ui, c4, 290, 72, 0.0f, 16.0f);
    ws_ui_chart_set_warn(s_ui, s_chart, 14.0f);
    for (int i = 0; i < 16; i++) ws_ui_chart_push(s_ui, s_chart, 2.5f + (float)(i % 4) * 0.6f);

    // --- Floating Toast & Modal Overlay (children of screen, painted on top!) ---
    s_toast = ws_ui_toast_create(s_ui, s_scr);

    s_modal = ws_ui_modal_create(s_ui, s_scr, "WS_UI MODAL", 276, 168);
    ws_ui_obj_t *m_msg = ws_ui_label_create(s_ui, s_modal, "TRAPS BACKGROUND HITS");
    ws_ui_set_size(s_ui, m_msg, 240, 24);
    m_msg->style.text_color = s_ui->theme.text_muted;
    ws_ui_obj_t *m_ok = ws_ui_button_create(s_ui, s_modal, "DISMISS", 136, 42);
    m_ok->style.bg_color = s_ui->theme.success;
    ws_ui_set_event_cb(m_ok, on_btn_close_modal, NULL);

    ws_ui_screen_load(s_ui, s_scr);
}

static void ui_kit_init(void) {
    ui_kit_build();
}

static void ui_kit_on_enter(ws_gfx_surface_t *s, const demo_sys_ctx_t *sys) {
    ui_kit_build();
    if (!s_ui) return;
    s_cur_now_us    = sys->now_us;
    s_last_chart_us = sys->now_us;
    ws_ui_invalidate_all(s_ui);
    ws_ui_render(s_ui, s);
    demo_draw_chrome(s, &g_demo_ui_kit, sys->demo_index, sys->demo_count, "12 LVGL-LIKE PRIMITIVES");
    ws_gfx_mark_full(s);
}

static void ui_kit_on_boot(void) {
    if (!s_ui) return;
    int32_t next = (s_arc->data.value + 17) % 101;
    ws_ui_arc_set_value(s_ui, s_arc, next);
    char buf[16];
    snprintf(buf, sizeof(buf), "%03ld", (long)next);
    ws_ui_roller_set_text(s_ui, s_roller, buf, s_cur_now_us);
    ws_ui_bar_set_value(s_ui, s_bar, next, true);
    ws_ui_toast_show(s_ui, s_toast, "BOOT: RANDOMIZED DIAL", s_cur_now_us, 1400);
}

static bool ui_kit_step(ws_gfx_surface_t *s, const ws_touch_sample_t *tp,
                        bool touch_for_demo, const demo_sys_ctx_t *sys) {
    if (!s_ui) return false;
    s_cur_now_us = sys->now_us;

    if (ws_ui_switch_is_checked(s_cb_chart) && (sys->now_us - s_last_chart_us >= 250000LL)) {
        s_last_chart_us = sys->now_us;
        float sample = (sys->last_frame_ms > 0.1f) ? sys->last_frame_ms : 1.5f;
        ws_ui_chart_push(s_ui, s_chart, sample);
    }

    const ws_touch_sample_t *eff_tp = touch_for_demo ? tp : NULL;
    bool drew = ws_ui_step_and_render(s_ui, s, eff_tp, sys->now_us, sys->dt_s);

    // Re-stamp header/footer chrome ONLY if a full redraw occurred (e.g., modal open/close)
    if (drew && s->dirty.full) {
        demo_draw_chrome(s, &g_demo_ui_kit, sys->demo_index, sys->demo_count, "12 LVGL-LIKE PRIMITIVES");
    }
    return drew;
}

const ws_demo_t g_demo_ui_kit = {
    .id              = "ws-ui-kit",
    .title           = "WS_UI PRIMITIVES",
    .family          = "Bare-Metal LVGL-Alt",
    .hint            = "SCROLL / DIAL / SLIDE / HOLD",
    .init            = ui_kit_init,
    .on_enter        = ui_kit_on_enter,
    .on_exit         = NULL,
    .on_boot_btn     = ui_kit_on_boot,
    .step_and_render = ui_kit_step,
};
