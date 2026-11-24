// Demo 9: ws_ui Retained-Mode UI/UX Primitive Library Showcase
// Showcases ALL 15 LVGL-comparable bare-metal primitives with 4x4 Ordered Bayer
// Dithering AND live multi-family Font Selection at 60 FPS (< 16 ms) + 0-frame idle:
//   Switch, Style Dropdown, Font Dropdown, Text Input + Built-in QWERTY Keyboard,
//   3 Interactive Checkboxes, Buttons (click + long-press), Brightness Slider,
//   Radial Arc Dial, Rolling Odometer, Progress Bar, Sparkline Chart, Toast & Modal!

#include "demo_registry.h"
#include "ws_ui.h"
#include "ws_co5300.h"
#include "ws_es8311.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <stdio.h>
#include <string.h>

static ws_ui_ctx_t *s_ui       = NULL;
static bool         s_ui_built = false;

static ws_ui_obj_t *s_scr          = NULL;
static ws_ui_obj_t *s_scroll       = NULL;
static ws_ui_obj_t *s_card1        = NULL;
static ws_ui_obj_t *s_card2        = NULL;
static ws_ui_obj_t *s_card3        = NULL;
static ws_ui_obj_t *s_card4        = NULL;
static ws_ui_obj_t *s_sw_dither    = NULL;
static ws_ui_obj_t *s_dd_style     = NULL;
static ws_ui_obj_t *s_dd_font      = NULL;
static ws_ui_obj_t *s_input        = NULL;
static ws_ui_obj_t *s_cb_cards     = NULL;
static ws_ui_obj_t *s_cb_chart     = NULL;
static ws_ui_obj_t *s_cb_audio     = NULL;
static ws_ui_obj_t *s_slider       = NULL;
static ws_ui_obj_t *s_lbl_bright   = NULL;
static ws_ui_obj_t *s_arc          = NULL;
static ws_ui_obj_t *s_roller       = NULL;
static ws_ui_obj_t *s_bar          = NULL;
static ws_ui_obj_t *s_chart        = NULL;
static ws_ui_obj_t *s_toast        = NULL;
static ws_ui_obj_t *s_modal        = NULL;
static ws_ui_obj_t *s_kb           = NULL;

static int64_t s_last_chart_us = 0;
static int64_t s_cur_now_us    = 0;

static volatile uint16_t s_click_hz = 0;

static void click_audio_task(void *arg) {
    uint16_t hz = (uint16_t)(uintptr_t)arg;
    int16_t pcm[240];
    for (int i = 0; i < 240; i++) {
        float env = 1.0f - (float)i / 240.0f;
        int phase = (i * (int)hz) / 16000;
        int16_t sq = (phase & 1) ? 4200 : -4200;
        pcm[i] = (int16_t)((float)sq * env * env);
    }
    ws_es8311_play_pcm_mono(pcm, 240, 58);
    s_click_hz = 0;
    vTaskDelete(NULL);
}

static void play_ui_click(uint16_t hz) {
    if (!s_cb_audio || !ws_ui_switch_is_checked(s_cb_audio)) return;
    if (s_click_hz != 0) return; // Non-blocking guard: skip overlapping click
    s_click_hz = hz;
    if (xTaskCreatePinnedToCore(click_audio_task, "ui_clk", 2560,
                                (void *)(uintptr_t)hz, 2, NULL, 1) != pdPASS) {
        s_click_hz = 0;
    }
}

static void on_switch_dither(const ws_ui_event_t *ev) {
    if (ev->code != WS_UI_EV_VALUE_CHANGED || !s_ui) return;
    play_ui_click(ev->value ? 1400 : 900);
    ws_ui_dither_t mode = ev->value ? WS_UI_DITHER_BAYER4_GRAD : WS_UI_DITHER_NONE;
    ws_ui_set_global_dither(s_ui, mode);
    ws_ui_dropdown_set_selected(s_ui, s_dd_style, ev->value ? 0 : 2);
    ws_ui_toast_show(s_ui, s_toast, ev->value ? "BAYER DITHER: ON" : "SOLID SMOOTH MODE",
                     s_cur_now_us, 1400);
}

static void on_dd_style(const ws_ui_event_t *ev) {
    if (ev->code != WS_UI_EV_VALUE_CHANGED || !s_ui) return;
    play_ui_click(1200);
    if (ev->value == 0) {
        ws_ui_theme_t th = ws_ui_theme_amoled_dark();
        ws_ui_set_theme(s_ui, &th);
        ws_ui_set_global_dither(s_ui, WS_UI_DITHER_BAYER4_GRAD);
        ws_ui_switch_set_checked(s_ui, s_sw_dither, true, true);
    } else if (ev->value == 1) {
        ws_ui_theme_t th = ws_ui_theme_amoled_dark();
        ws_ui_set_theme(s_ui, &th);
        ws_ui_set_global_dither(s_ui, WS_UI_DITHER_BAYER4);
        ws_ui_switch_set_checked(s_ui, s_sw_dither, true, true);
    } else if (ev->value == 2) {
        ws_ui_theme_t th = ws_ui_theme_amoled_dark();
        ws_ui_set_theme(s_ui, &th);
        ws_ui_set_global_dither(s_ui, WS_UI_DITHER_NONE);
        ws_ui_switch_set_checked(s_ui, s_sw_dither, false, true);
    } else {
        ws_ui_theme_t th = ws_ui_theme_high_contrast();
        ws_ui_set_theme(s_ui, &th);
        ws_ui_set_global_dither(s_ui, WS_UI_DITHER_BAYER4_GRAD);
        ws_ui_switch_set_checked(s_ui, s_sw_dither, true, true);
    }
    char msg[36];
    snprintf(msg, sizeof(msg), "STYLE: %s", ws_ui_dropdown_get_selected_str(s_dd_style));
    ws_ui_toast_show(s_ui, s_toast, msg, s_cur_now_us, 1400);
}

static void on_dd_font(const ws_ui_event_t *ev) {
    if (ev->code != WS_UI_EV_VALUE_CHANGED || !s_ui) return;
    play_ui_click(1500);
    const ws_bm_font_t *f = &ws_font_ui_15;
    switch (ev->value) {
        case 0: f = &ws_font_ui_15;    break;
        case 1: f = &ws_font_mono_15;  break;
        case 2: f = &ws_font_serif_16; break;
        case 3: f = &ws_font_pixel_14; break;
        case 4: f = &ws_font_ui_20;    break;
        default: break;
    }
    ws_ui_set_default_font(s_ui, f);
    char msg[36];
    snprintf(msg, sizeof(msg), "FONT: %s", ws_ui_dropdown_get_selected_str(s_dd_font));
    ws_ui_toast_show(s_ui, s_toast, msg, s_cur_now_us, 1500);
}

static void on_text_input(const ws_ui_event_t *ev) {
    if (ev->code != WS_UI_EV_VALUE_CHANGED || !s_ui) return;
    play_ui_click(1600);
    const char *txt = ws_ui_text_input_get_text(s_input);
    char msg[38];
    if (txt && txt[0]) snprintf(msg, sizeof(msg), "SAVED: %.26s", txt);
    else               snprintf(msg, sizeof(msg), "INPUT CLEARED");
    ws_ui_toast_show(s_ui, s_toast, msg, s_cur_now_us, 1600);
}

static void on_cb_cards(const ws_ui_event_t *ev) {
    if (ev->code != WS_UI_EV_VALUE_CHANGED || !s_ui) return;
    play_ui_click(1100);
    ws_ui_dither_t m = ev->value ? WS_UI_DITHER_INHERIT : WS_UI_DITHER_NONE;
    ws_ui_set_dither(s_ui, s_card1, m);
    ws_ui_set_dither(s_ui, s_card2, m);
    ws_ui_set_dither(s_ui, s_card3, m);
    ws_ui_set_dither(s_ui, s_card4, m);
}

static void on_cb_generic(const ws_ui_event_t *ev) {
    if (ev->code == WS_UI_EV_VALUE_CHANGED) play_ui_click(ev->value ? 1300 : 850);
}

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

static void on_btn_toast(const ws_ui_event_t *ev) {
    if (!s_ui) return;
    if (ev->code == WS_UI_EV_CLICKED) {
        play_ui_click(1250);
        ws_ui_toast_show(s_ui, s_toast, "BUTTON CLICKED!", s_cur_now_us, 1500);
    } else if (ev->code == WS_UI_EV_LONG_PRESSED) {
        play_ui_click(700);
        ws_ui_toast_show(s_ui, s_toast, "LONG PRESS FIRED!", s_cur_now_us, 1800);
    }
}

static void on_btn_open_modal(const ws_ui_event_t *ev) {
    if (ev->code == WS_UI_EV_CLICKED && s_ui) {
        play_ui_click(1050);
        ws_ui_modal_show(s_ui, s_modal, true);
    }
}

static void on_btn_close_modal(const ws_ui_event_t *ev) {
    if (ev->code == WS_UI_EV_CLICKED && s_ui) {
        play_ui_click(900);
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
    // Start in 4x4 Ordered Bayer Gradient Dithered mode so the aesthetic is immediately visible!
    ws_ui_set_global_dither(s_ui, WS_UI_DITHER_BAYER4_GRAD);
    ws_ui_set_default_font(s_ui, &ws_font_mono_15);

    s_scr = ws_ui_screen_create(s_ui);

    // Scrollable main viewport cleanly tucked inside circular chrome (y = 66..396)
    s_scroll = ws_ui_scroll_create(s_ui, s_scr, 344, 330);
    ws_ui_set_pos(s_ui, s_scroll, 61, 66);
    ws_ui_set_layout(s_ui, s_scroll, WS_UI_LAYOUT_FLEX_COL, WS_UI_ALIGN_START, WS_UI_ALIGN_CENTER, 12);

    // --- Card 1: Dither Switch + Style Dropdown + Font Dropdown + Text Input ---
    s_card1 = ws_ui_card_create(s_ui, s_scroll, 320, 210);
    ws_ui_set_layout(s_ui, s_card1, WS_UI_LAYOUT_FLEX_COL, WS_UI_ALIGN_CENTER, WS_UI_ALIGN_CENTER, 8);

    ws_ui_obj_t *row_dith = ws_ui_card_create(s_ui, s_card1, 292, 34);
    row_dith->style.has_bg = false;
    row_dith->style.border_width = 0;
    ws_ui_set_padding(s_ui, row_dith, 0, 0);
    ws_ui_set_layout(s_ui, row_dith, WS_UI_LAYOUT_FLEX_ROW, WS_UI_ALIGN_SPACE_BETWEEN, WS_UI_ALIGN_CENTER, 8);

    ws_ui_obj_t *l_dith = ws_ui_label_create(s_ui, row_dith, "BAYER DITHERED");
    ws_ui_set_size(s_ui, l_dith, 210, 28);
    l_dith->style.text_align = WS_UI_TEXT_LEFT;

    s_sw_dither = ws_ui_switch_create(s_ui, row_dith, true);
    ws_ui_set_event_cb(s_sw_dither, on_switch_dither, NULL);

    s_dd_style = ws_ui_dropdown_create(s_ui, s_card1, 292, 40,
                                       "BAYER GRADIENT\nBAYER HALFTONE\nSOLID SMOOTH\nHIGH CONTRAST");
    ws_ui_set_event_cb(s_dd_style, on_dd_style, NULL);

    s_dd_font = ws_ui_dropdown_create(s_ui, s_card1, 292, 40,
                                      "SF ROUNDED 15\nMONO 15\nSERIF 16\nPIXEL 14\nLARGE UI 20");
    ws_ui_dropdown_set_selected(s_ui, s_dd_font, 1); // Start on crisp MONO 15
    ws_ui_set_event_cb(s_dd_font, on_dd_font, NULL);

    s_input = ws_ui_text_input_create(s_ui, s_card1, 292, 40, "TAP TO TYPE...");
    ws_ui_set_event_cb(s_input, on_text_input, NULL);

    // --- Card 2: 3 Interactive Checkboxes + 2 Buttons ---
    s_card2 = ws_ui_card_create(s_ui, s_scroll, 320, 184);
    ws_ui_set_layout(s_ui, s_card2, WS_UI_LAYOUT_FLEX_COL, WS_UI_ALIGN_CENTER, WS_UI_ALIGN_CENTER, 6);

    s_cb_cards = ws_ui_checkbox_create(s_ui, s_card2, "DITHER CARDS", true);
    ws_ui_set_size(s_ui, s_cb_cards, 292, 32);
    ws_ui_set_event_cb(s_cb_cards, on_cb_cards, NULL);

    s_cb_chart = ws_ui_checkbox_create(s_ui, s_card2, "LIVE LATENCY CHART", true);
    ws_ui_set_size(s_ui, s_cb_chart, 292, 32);
    ws_ui_set_event_cb(s_cb_chart, on_cb_generic, NULL);

    s_cb_audio = ws_ui_checkbox_create(s_ui, s_card2, "TACTILE CLICK BEEP", false);
    ws_ui_set_size(s_ui, s_cb_audio, 292, 32);
    ws_ui_set_event_cb(s_cb_audio, on_cb_generic, NULL);

    ws_ui_obj_t *row_btn = ws_ui_card_create(s_ui, s_card2, 292, 46);
    row_btn->style.has_bg = false;
    row_btn->style.border_width = 0;
    ws_ui_set_padding(s_ui, row_btn, 0, 0);
    ws_ui_set_layout(s_ui, row_btn, WS_UI_LAYOUT_FLEX_ROW, WS_UI_ALIGN_SPACE_BETWEEN, WS_UI_ALIGN_CENTER, 10);

    ws_ui_obj_t *b_toast = ws_ui_button_create(s_ui, row_btn, "TOAST / HOLD", 140, 42);
    ws_ui_set_event_cb(b_toast, on_btn_toast, NULL);

    ws_ui_obj_t *b_modal = ws_ui_button_create(s_ui, row_btn, "OPEN MODAL", 140, 42);
    b_modal->style.bg_color     = s_ui->theme.secondary;
    b_modal->style.border_color = s_ui->theme.secondary;
    ws_ui_set_event_cb(b_modal, on_btn_open_modal, NULL);

    // --- Card 3: Brightness Slider + Rotary Arc Dial + Odometer + Progress Bar ---
    s_card3 = ws_ui_card_create(s_ui, s_scroll, 320, 232);
    ws_ui_set_layout(s_ui, s_card3, WS_UI_LAYOUT_FLEX_COL, WS_UI_ALIGN_CENTER, WS_UI_ALIGN_CENTER, 6);

    s_lbl_bright = ws_ui_label_create(s_ui, s_card3, "OLED BRIGHTNESS: 82%");
    ws_ui_set_size(s_ui, s_lbl_bright, 286, 20);
    s_lbl_bright->style.text_color = s_ui->theme.text_muted;

    s_slider = ws_ui_slider_create(s_ui, s_card3, 286, 0, 100, 82);
    ws_ui_set_event_cb(s_slider, on_slider_changed, NULL);

    ws_ui_obj_t *row_arc = ws_ui_card_create(s_ui, s_card3, 292, 114);
    row_arc->style.has_bg = false;
    row_arc->style.border_width = 0;
    ws_ui_set_padding(s_ui, row_arc, 2, 0);
    ws_ui_set_layout(s_ui, row_arc, WS_UI_LAYOUT_FLEX_ROW, WS_UI_ALIGN_SPACE_BETWEEN, WS_UI_ALIGN_CENTER, 8);

    s_arc = ws_ui_arc_create(s_ui, row_arc, 110, 0, 100, 68);
    ws_ui_set_event_cb(s_arc, on_arc_changed, NULL);

    ws_ui_obj_t *col_r = ws_ui_card_create(s_ui, row_arc, 152, 100);
    col_r->style.has_bg = false;
    col_r->style.border_width = 0;
    ws_ui_set_padding(s_ui, col_r, 0, 0);
    ws_ui_set_layout(s_ui, col_r, WS_UI_LAYOUT_FLEX_COL, WS_UI_ALIGN_CENTER, WS_UI_ALIGN_CENTER, 4);

    ws_ui_obj_t *l_dial = ws_ui_label_create(s_ui, col_r, "ROTARY DIAL");
    ws_ui_set_size(s_ui, l_dial, 144, 20);
    l_dial->style.text_color = s_ui->theme.text_muted;

    s_roller = ws_ui_roller_create(s_ui, col_r, "068");
    ws_ui_set_size(s_ui, s_roller, 134, 56);

    s_bar = ws_ui_bar_create(s_ui, s_card3, 286, 14, 0, 100, 68);

    // --- Card 4: Live Frame-Time Sparkline Chart ---
    s_card4 = ws_ui_card_create(s_ui, s_scroll, 320, 116);
    ws_ui_set_layout(s_ui, s_card4, WS_UI_LAYOUT_FLEX_COL, WS_UI_ALIGN_CENTER, WS_UI_ALIGN_CENTER, 6);

    ws_ui_obj_t *l_ch = ws_ui_label_create(s_ui, s_card4, "FRAME LATENCY (0-16MS)");
    ws_ui_set_size(s_ui, l_ch, 290, 20);
    l_ch->style.text_color = s_ui->theme.text_muted;

    s_chart = ws_ui_chart_create(s_ui, s_card4, 290, 70, 0.0f, 16.0f);
    ws_ui_chart_set_warn(s_ui, s_chart, 14.0f);
    for (int i = 0; i < 16; i++) ws_ui_chart_push(s_ui, s_chart, 2.5f + (float)(i % 4) * 0.6f);

    // --- Floating Toast, Modal & Built-in QWERTY Keyboard Overlays ---
    s_toast = ws_ui_toast_create(s_ui, s_scr);

    s_modal = ws_ui_modal_create(s_ui, s_scr, "WS_UI MODAL", 276, 168);
    ws_ui_obj_t *m_msg = ws_ui_label_create(s_ui, s_modal, "TRAPS BACKGROUND HITS");
    ws_ui_set_size(s_ui, m_msg, 240, 24);
    m_msg->style.text_color = s_ui->theme.text_muted;
    ws_ui_obj_t *m_ok = ws_ui_button_create(s_ui, s_modal, "DISMISS", 136, 42);
    m_ok->style.bg_color = s_ui->theme.success;
    ws_ui_set_event_cb(m_ok, on_btn_close_modal, NULL);

    s_kb = ws_ui_keyboard_create(s_ui, s_scr);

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
    demo_draw_chrome(s, &g_demo_ui_kit, sys->demo_index, sys->demo_count, "15 PRIMITIVES + DITHER");
    ws_gfx_mark_full(s);
}

static void ui_kit_on_boot(void) {
    if (!s_ui) return;
    // BOOT button cycles Dither Mode live: BAYER_GRAD -> BAYER4 -> NONE
    ws_ui_dither_t cur = s_ui->dither_mode;
    ws_ui_dither_t nxt = (cur == WS_UI_DITHER_BAYER4_GRAD) ? WS_UI_DITHER_BAYER4 :
                         (cur == WS_UI_DITHER_BAYER4)      ? WS_UI_DITHER_NONE   :
                                                             WS_UI_DITHER_BAYER4_GRAD;
    ws_ui_set_global_dither(s_ui, nxt);
    ws_ui_switch_set_checked(s_ui, s_sw_dither, nxt != WS_UI_DITHER_NONE, true);
    ws_ui_dropdown_set_selected(s_ui, s_dd_style,
                                nxt == WS_UI_DITHER_BAYER4_GRAD ? 0 :
                                nxt == WS_UI_DITHER_BAYER4      ? 1 : 2);
    ws_ui_toast_show(s_ui, s_toast,
                     nxt == WS_UI_DITHER_BAYER4_GRAD ? "BOOT: BAYER GRAD" :
                     nxt == WS_UI_DITHER_BAYER4      ? "BOOT: BAYER FLAT" : "BOOT: SOLID SMOOTH",
                     s_cur_now_us, 1400);
}

static bool ui_kit_step(ws_gfx_surface_t *s, const ws_touch_sample_t *tp,
                        bool touch_for_demo, const demo_sys_ctx_t *sys) {
    if (!s_ui) return false;
    s_cur_now_us = sys->now_us;

    bool kb_open = (s_ui->active_keyboard != NULL);

    if (!kb_open && ws_ui_switch_is_checked(s_cb_chart) && (sys->now_us - s_last_chart_us >= 250000LL)) {
        s_last_chart_us = sys->now_us;
        float sample = (sys->last_frame_ms > 0.1f) ? sys->last_frame_ms : 1.5f;
        ws_ui_chart_push(s_ui, s_chart, sample);
    }

    const ws_touch_sample_t *eff_tp = touch_for_demo ? tp : NULL;
    bool drew = ws_ui_step_and_render(s_ui, s, eff_tp, sys->now_us, sys->dt_s);

    // Re-stamp header/footer chrome ONLY if a full redraw occurred and keyboard is not covering screen
    if (drew && s->dirty.full && s_ui->active_keyboard == NULL) {
        demo_draw_chrome(s, &g_demo_ui_kit, sys->demo_index, sys->demo_count, "15 PRIMITIVES + DITHER");
    }
    return drew;
}

const ws_demo_t g_demo_ui_kit = {
    .id              = "ws-ui-kit",
    .title           = "WS_UI PRIMITIVES",
    .family          = "Bare-Metal LVGL-Alt",
    .hint            = "SCROLL / DROPDOWN / TYPE",
    .init            = ui_kit_init,
    .on_enter        = ui_kit_on_enter,
    .on_exit         = NULL,
    .on_boot_btn     = ui_kit_on_boot,
    .step_and_render = ui_kit_step,
};
