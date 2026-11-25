// Demo 9: oe_ui Retained-Mode UI/UX Primitive Library Showcase
// Showcases ALL 15 LVGL-comparable bare-metal primitives with 4x4 Ordered Bayer
// Dithering AND live multi-family Font Selection at 60 FPS (< 16 ms) + 0-frame idle:
//   Switch, Style Dropdown, Font Dropdown, Text Input + Built-in QWERTY Keyboard,
//   3 Interactive Checkboxes, Buttons (click + long-press), Brightness Slider,
//   Radial Arc Dial, Rolling Odometer, Progress Bar, Sparkline Chart, Toast & Modal!

#include "demo_registry.h"
#include "oe_ui.h"
#include "lvgl.h" // oe_lvgl_compat: lv_subject_* data binding (Phase 1 M2)
#include "oe_co5300.h"
#include "oe_es8311.h"
#include "oe_power.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <stdio.h>
#include <string.h>

static oe_ui_ctx_t *s_ui       = NULL;
static bool         s_ui_built = false;

static oe_ui_obj_t *s_scr          = NULL;
static oe_ui_obj_t *s_scroll       = NULL;
static oe_ui_obj_t *s_card1        = NULL;
static oe_ui_obj_t *s_card2        = NULL;
static oe_ui_obj_t *s_card3        = NULL;
static oe_ui_obj_t *s_card4        = NULL;
static oe_ui_obj_t *s_sw_dither    = NULL;
static oe_ui_obj_t *s_dd_style     = NULL;
static oe_ui_obj_t *s_dd_font      = NULL;
static oe_ui_obj_t *s_dd_power     = NULL;
static oe_ui_obj_t *s_input        = NULL;
static oe_ui_obj_t *s_cb_cards     = NULL;
static oe_ui_obj_t *s_cb_chart     = NULL;
static oe_ui_obj_t *s_cb_audio     = NULL;
static oe_ui_obj_t *s_slider       = NULL;
static oe_ui_obj_t *s_lbl_bright   = NULL;
static oe_ui_obj_t *s_arc          = NULL;
static oe_ui_obj_t *s_roller       = NULL;
static oe_ui_obj_t *s_bar          = NULL;
static oe_ui_obj_t *s_chart        = NULL;
static oe_ui_obj_t *s_toast        = NULL;
static oe_ui_obj_t *s_modal        = NULL;
static oe_ui_obj_t *s_kb           = NULL;

static int64_t s_last_chart_us = 0;
static int64_t s_cur_now_us    = 0;

// Code Review P2-7: clicks play on the shared persistent oe_es8311 worker. A new click preempts
// the previous one (no per-click task spawn/delete, no 2.5-4 KB transient stacks).
static void play_ui_click(uint16_t hz) {
    if (!s_cb_audio || !oe_ui_switch_is_checked(s_cb_audio)) return;
    int16_t pcm[240];
    for (int i = 0; i < 240; i++) {
        float env = 1.0f - (float)i / 240.0f;
        int phase = (i * (int)hz) / 16000;
        int16_t sq = (phase & 1) ? 4200 : -4200;
        pcm[i] = (int16_t)((float)sq * env * env);
    }
    oe_es8311_async_pcm(pcm, 240, 58); // Copied internally; returns immediately
}

static void on_switch_dither(const oe_ui_event_t *ev) {
    if (ev->code != OE_UI_EV_VALUE_CHANGED || !s_ui) return;
    play_ui_click(ev->value ? 1400 : 900);
    oe_ui_dither_t mode = ev->value ? OE_UI_DITHER_BAYER4_GRAD : OE_UI_DITHER_NONE;
    oe_ui_set_global_dither(s_ui, mode);
    oe_ui_dropdown_set_selected(s_ui, s_dd_style, ev->value ? 0 : 2);
    oe_ui_toast_show(s_ui, s_toast, ev->value ? "BAYER DITHER: ON" : "SOLID SMOOTH MODE",
                     s_cur_now_us, 1400);
}

static void on_dd_style(const oe_ui_event_t *ev) {
    if (ev->code != OE_UI_EV_VALUE_CHANGED || !s_ui) return;
    play_ui_click(1200);
    if (ev->value == 0) {
        oe_ui_theme_t th = oe_ui_theme_amoled_dark();
        oe_ui_set_theme(s_ui, &th);
        oe_ui_set_global_dither(s_ui, OE_UI_DITHER_BAYER4_GRAD);
        oe_ui_switch_set_checked(s_ui, s_sw_dither, true, true);
    } else if (ev->value == 1) {
        oe_ui_theme_t th = oe_ui_theme_amoled_dark();
        oe_ui_set_theme(s_ui, &th);
        oe_ui_set_global_dither(s_ui, OE_UI_DITHER_BAYER4);
        oe_ui_switch_set_checked(s_ui, s_sw_dither, true, true);
    } else if (ev->value == 2) {
        oe_ui_theme_t th = oe_ui_theme_amoled_dark();
        oe_ui_set_theme(s_ui, &th);
        oe_ui_set_global_dither(s_ui, OE_UI_DITHER_NONE);
        oe_ui_switch_set_checked(s_ui, s_sw_dither, false, true);
    } else {
        oe_ui_theme_t th = oe_ui_theme_high_contrast();
        oe_ui_set_theme(s_ui, &th);
        oe_ui_set_global_dither(s_ui, OE_UI_DITHER_BAYER4_GRAD);
        oe_ui_switch_set_checked(s_ui, s_sw_dither, true, true);
    }
    char msg[36];
    snprintf(msg, sizeof(msg), "STYLE: %s", oe_ui_dropdown_get_selected_str(s_dd_style));
    oe_ui_toast_show(s_ui, s_toast, msg, s_cur_now_us, 1400);
}

static void on_dd_font(const oe_ui_event_t *ev) {
    if (ev->code != OE_UI_EV_VALUE_CHANGED || !s_ui) return;
    play_ui_click(1500);
    const oe_bm_font_t *f = &oe_font_ui_15;
    switch (ev->value) {
        case 0: f = &oe_font_ui_15;    break;
        case 1: f = &oe_font_mono_15;  break;
        case 2: f = &oe_font_serif_16; break;
        case 3: f = &oe_font_pixel_14; break;
        case 4: f = &oe_font_ui_20;    break;
        default: break;
    }
    oe_ui_set_default_font(s_ui, f);
    char msg[36];
    snprintf(msg, sizeof(msg), "FONT: %s", oe_ui_dropdown_get_selected_str(s_dd_font));
    oe_ui_toast_show(s_ui, s_toast, msg, s_cur_now_us, 1500);
}

static void on_text_input(const oe_ui_event_t *ev) {
    if (ev->code != OE_UI_EV_VALUE_CHANGED || !s_ui) return;
    play_ui_click(1600);
    const char *txt = oe_ui_text_input_get_text(s_input);
    char msg[OE_UI_TEXT_MAX];
    if (txt && txt[0]) snprintf(msg, sizeof(msg), "SAVED: %s", txt);
    else               snprintf(msg, sizeof(msg), "INPUT CLEARED");
    oe_ui_toast_show(s_ui, s_toast, msg, s_cur_now_us, 1600);
}

static void on_cb_cards(const oe_ui_event_t *ev) {
    if (ev->code != OE_UI_EV_VALUE_CHANGED || !s_ui) return;
    play_ui_click(1100);
    oe_ui_dither_t m = ev->value ? OE_UI_DITHER_INHERIT : OE_UI_DITHER_NONE;
    oe_ui_set_dither(s_ui, s_card1, m);
    oe_ui_set_dither(s_ui, s_card2, m);
    oe_ui_set_dither(s_ui, s_card3, m);
    oe_ui_set_dither(s_ui, s_card4, m);
}

static void on_cb_generic(const oe_ui_event_t *ev) {
    if (ev->code == OE_UI_EV_VALUE_CHANGED) play_ui_click(ev->value ? 1300 : 850);
}

// Card 3 (LVGL Pro parity M2): one `brightness` subject drives the slider, the rotary dial
// (both two-way), the label, the odometer and the panel; `battery` arrives from the telemetry
// task through lv_subject_set_int_async() and drives the bar + its label. No event callbacks.
static lv_subject_t s_subj_bright;
static lv_subject_t s_subj_batt;

static void on_bright_subject(lv_observer_t *obs, lv_subject_t *subj) {
    (void)obs;
    int32_t v = lv_subject_get_int(subj);
    if (v == lv_subject_get_previous_int(subj)) return; // Initial sync: keep the current panel level
    oe_power_set_user_brightness((uint8_t)(25 + (v * 230) / 100));
}

// Called from the telemetry task (any task): lock-free queue, delivered on the UI frame.
void demo_ui_kit_set_battery_async(int percent) {
    lv_subject_set_int_async(&s_subj_batt, percent);
}

static void on_dd_power(const oe_ui_event_t *ev) {
    if (ev->code != OE_UI_EV_VALUE_CHANGED || !s_ui) return;
    play_ui_click(1350);
    oe_pwr_profile_t p = (oe_pwr_profile_t)ev->value;
    oe_power_set_profile(p);
    const char *msg = (p == OE_PWR_PROFILE_SAVER)    ? "SAVER: 30FPS + AUTO-SLEEP" :
                      (p == OE_PWR_PROFILE_BALANCED) ? "BALANCED: AUTO-DIM/SLEEP"  :
                                                       "PERFORMANCE: 60FPS MAX";
    oe_ui_toast_show(s_ui, s_toast, msg, s_cur_now_us, 1800);
}

static void on_btn_sleep_now(const oe_ui_event_t *ev) {
    if (ev->code == OE_UI_EV_CLICKED && s_ui) {
        play_ui_click(650);
        oe_power_sleep_now();
    }
}

// ============================================================================
// Card 5: EASING LAB — LVGL Pro parity Phase 1 M1 integer exec animation engine
// Seven dots, one per built-in Q15 easing path. PLAY starts all seven with a staggered
// delay, 3 cycles each with playback (start -> end -> start). Every dot's done_cb counts in;
// when all seven land, the title reports the run and the kit returns to 0-frame idle.
// Pressing PLAY mid-run restarts everything (LVGL replace semantics: same target + setter).
// ============================================================================
static constexpr int LAB_N       = 7;
static constexpr int LAB_TRACK_W = 292;
static constexpr int LAB_DOT     = 14;
static constexpr int LAB_X0      = 92;                       // Dot travel starts after the name
static constexpr int LAB_X1      = LAB_TRACK_W - LAB_DOT - 24; // Room for the ~10% overshoot
static const char * const k_lab_names[LAB_N] = {
    "LINEAR", "EASE IN", "EASE OUT", "IN-OUT", "OVERSHOOT", "BOUNCE", "STEP",
};
static const oe_ui_anim_path_cb_t k_lab_paths[LAB_N] = {
    oe_ui_anim_path_linear, oe_ui_anim_path_ease_in, oe_ui_anim_path_ease_out,
    oe_ui_anim_path_ease_in_out, oe_ui_anim_path_overshoot, oe_ui_anim_path_bounce,
    oe_ui_anim_path_step,
};
static oe_ui_obj_t *s_lab_title = NULL;
static oe_ui_obj_t *s_lab_dot[LAB_N] = {};
static int          s_lab_done = 0;
static int          s_lab_runs = 0;

static void lab_set_x(oe_ui_obj_t *dot, int32_t x, void *user) {
    (void)user;
    oe_ui_set_pos(s_ui, dot, (int16_t)x, dot->y);
}

static void lab_dot_done(oe_ui_obj_t *dot, void *user) {
    (void)dot; (void)user;
    if (++s_lab_done == LAB_N) {
        oe_ui_label_set_text_fmt(s_ui, s_lab_title, "EASING LAB: RUN %d DONE, IDLE", s_lab_runs);
        play_ui_click(1800);
    }
}

static void lab_play(void) {
    if (!s_ui || !s_lab_title) return;
    s_lab_done = 0;
    s_lab_runs++;
    oe_ui_label_set_text_fmt(s_ui, s_lab_title, "EASING LAB: RUN %d PLAYING", s_lab_runs);
    for (int i = 0; i < LAB_N; i++) {
        oe_ui_anim_cfg_t c = {};
        c.target       = s_lab_dot[i];
        c.exec_cb      = lab_set_x;
        c.start        = LAB_X0;
        c.end          = LAB_X1;
        c.duration_us  = 900000;
        c.delay_us     = (int64_t)i * 90000;   // Staggered start
        c.repeat_count = 3;
        c.repeat_delay_us = 120000;
        c.playback     = true;
        c.path         = k_lab_paths[i];
        c.done_cb      = lab_dot_done;
        oe_ui_anim_start_ex(s_ui, &c, s_cur_now_us);
    }
}

static void on_btn_lab_play(const oe_ui_event_t *ev) {
    if (ev->code != OE_UI_EV_CLICKED || !s_ui) return;
    play_ui_click(1300);
    lab_play();
}

// Serial 'l' (main.cpp): scroll the lab card into view and play it, for hands-free benchmarking.
static oe_ui_obj_t *s_lab_card = NULL;
void demo_ui_kit_play_easing_lab(void) {
    if (!s_ui || !s_scroll || !s_lab_card) return;
    float max_s = (float)(s_scroll->data.content_h - s_scroll->h);
    s_scroll->data.scroll_y  = (max_s > 0.0f) ? max_s : 0.0f;
    s_scroll->data.scroll_vy = 0.0f;
    s_ui->layout_dirty = true;
    oe_ui_invalidate_all(s_ui);
    lab_play();
}

// ============================================================================
// Card 6: TIMELINE — LVGL Pro parity Phase 1 M3 (lv_anim_t + lv_anim_timeline_t)
// Four chips fly in on staggered offsets with different paths (overshoot, ease-out, a CSS
// "back" cubic bezier, bounce). One master anim drives the timeline's progress, so the slider
// scrubs it, REVERSE plays it backwards from wherever it is, and PLAY resumes forward.
// ============================================================================
static constexpr int TL_N       = 4;
static constexpr int TL_STAGE_W = 292;
static constexpr int TL_CHIP_W  = 128;
static constexpr int TL_X_END   = 22;                          // Leaves room for overshoot
static constexpr int TL_X_START = TL_STAGE_W - TL_CHIP_W - 6;
static const char * const k_tl_names[TL_N] = { "+0 OVERSHOOT", "+150 EASE OUT", "+300 BEZIER", "+450 BOUNCE" };
static lv_anim_timeline_t *s_tl        = NULL;
static oe_ui_obj_t        *s_tl_card   = NULL;
static oe_ui_obj_t        *s_tl_slider = NULL;
static oe_ui_obj_t        *s_tl_chip[TL_N] = {};

static void tl_build_anims(void) {
    s_tl = lv_anim_timeline_create();
    if (!s_tl) return;
    const lv_anim_path_cb_t paths[TL_N] = { lv_anim_path_overshoot, lv_anim_path_ease_out,
                                            lv_anim_path_custom_bezier3, lv_anim_path_bounce };
    for (int i = 0; i < TL_N; i++) {
        lv_anim_t a;
        lv_anim_init(&a);
        lv_anim_set_var(&a, s_tl_chip[i]);
        lv_anim_set_exec_cb(&a, (lv_anim_exec_xcb_t)lv_obj_set_x);
        lv_anim_set_values(&a, TL_X_START, TL_X_END);
        lv_anim_set_duration(&a, 600);
        lv_anim_set_path_cb(&a, paths[i]);
        lv_anim_set_bezier3_param(&a, LV_BEZIER_VAL_FLOAT(0.68f), LV_BEZIER_VAL_FLOAT(-0.55f),
                                  LV_BEZIER_VAL_FLOAT(0.27f), LV_BEZIER_VAL_FLOAT(1.55f));
        lv_anim_timeline_add(s_tl, (uint32_t)(150 * i), &a);
    }
    lv_anim_timeline_set_progress(s_tl, 0);
}

static void tl_play(bool reverse) {
    if (!s_tl) return;
    uint16_t p = lv_anim_timeline_get_progress(s_tl);
    if (!reverse && p == LV_ANIM_TIMELINE_PROGRESS_MAX) lv_anim_timeline_set_progress(s_tl, 0);
    if (reverse && p == 0) lv_anim_timeline_set_progress(s_tl, LV_ANIM_TIMELINE_PROGRESS_MAX);
    lv_anim_timeline_set_reverse(s_tl, reverse);
    lv_anim_timeline_start(s_tl);
}

static void on_btn_tl_play(const oe_ui_event_t *ev) {
    if (ev->code != OE_UI_EV_CLICKED) return;
    play_ui_click(1300);
    tl_play(false);
}

static void on_btn_tl_reverse(const oe_ui_event_t *ev) {
    if (ev->code != OE_UI_EV_CLICKED) return;
    play_ui_click(1000);
    tl_play(true);
}

static void on_tl_scrub(const oe_ui_event_t *ev) {
    if (ev->code != OE_UI_EV_VALUE_CHANGED || !s_tl) return;
    lv_anim_timeline_pause(s_tl);
    lv_anim_timeline_set_progress(s_tl, (uint16_t)((ev->value * LV_ANIM_TIMELINE_PROGRESS_MAX) / 100));
}

// Serial 't' (main.cpp): scroll to the timeline card and play it from the start.
void demo_ui_kit_play_timeline(void) {
    if (!s_ui || !s_scroll || !s_tl_card || !s_tl) return;
    float max_s = (float)(s_scroll->data.content_h - s_scroll->h);
    s_scroll->data.scroll_y  = (max_s > 0.0f) ? max_s : 0.0f;
    s_scroll->data.scroll_vy = 0.0f;
    s_ui->layout_dirty = true;
    oe_ui_invalidate_all(s_ui);
    lv_anim_timeline_set_progress(s_tl, 0);
    tl_play(false);
}

// ---------------------------------------------------------------------------
// Card 7: LANGUAGE — LVGL Pro parity Phase 1 M4 (lv_translation_* + tagged labels)
// ---------------------------------------------------------------------------
// One static pack (flash only). Tapping a language button calls lv_translation_set_language():
// the four tagged labels re-resolve, Hebrew/Arabic right-align (LV_TEXT_ALIGN_AUTO), the
// keyboard switches layout, and the status label hears LV_EVENT_TRANSLATION_LANGUAGE_CHANGED.
// Russian strings are upper case: the bundled UI fonts carry Cyrillic capitals only
// (tools/check_translations.py checks every string against oe_font_ui_15/20 in CI).
static constexpr int TR_LANGS = 4;
static const char *k_tr_langs[TR_LANGS + 1] = { "en", "he", "ar", "ru", NULL };
static const char *k_tr_tags[] = { "tr_title", "tr_bright", "tr_batt", "tr_hello", NULL };
static const char *k_tr_strings[] = {
    "TRANSLATIONS", "תרגומים",    "ترجمات",         "ПЕРЕВОДЫ",
    "BRIGHTNESS",   "בהירות",     "السطوع",         "ЯРКОСТЬ",
    "BATTERY",      "סוללה",      "البطارية",       "БАТАРЕЯ",
    "HELLO, WORLD", "שלום עולם",  "مرحبا بالعالم",  "ПРИВЕТ, МИР",
};
static const char *const k_tr_btn[TR_LANGS] = { "EN", "HE", "AR", "RU" };
static oe_ui_obj_t *s_tr_card   = NULL;
static oe_ui_obj_t *s_tr_status = NULL;
static int          s_tr_cur    = 0;

static void tr_set(int idx) {
    s_tr_cur = idx;
    int64_t t0 = esp_timer_get_time();
    lv_translation_set_language(k_tr_langs[idx]);
    ESP_LOGI("ui_kit", "[LANG] %s set in %d us (%u tagged labels)", k_tr_langs[idx],
             (int)(esp_timer_get_time() - t0), (unsigned)oe_lvgl_translation_tagged_count());
}

static void on_btn_lang(const oe_ui_event_t *ev) {
    if (ev->code != OE_UI_EV_CLICKED) return;
    play_ui_click(1150);
    tr_set((int)(intptr_t)ev->user_data);
}

static void on_lang_changed(lv_event_t *e) {
    const char *lang = (const char *)lv_event_get_param(e);
    lv_label_set_text_fmt(lv_event_get_target(e), "LANG=%s  %s", lang ? lang : "?",
                          oe_lvgl_translation_is_rtl() ? "RTL" : "LTR");
}

// Serial 'r' (main.cpp): scroll the language card into view and step to the next language.
void demo_ui_kit_next_language(void) {
    if (!s_ui || !s_scroll || !s_tr_card) return;
    float max_s = (float)(s_scroll->data.content_h - s_scroll->h);
    float want  = (float)(s_tr_card->y - 8);
    s_scroll->data.scroll_y  = (want < max_s) ? want : (max_s > 0.0f ? max_s : 0.0f);
    s_scroll->data.scroll_vy = 0.0f;
    s_ui->layout_dirty = true;
    oe_ui_invalidate_all(s_ui);
    tr_set((s_tr_cur + 1) % TR_LANGS);
}

static void on_btn_toast(const oe_ui_event_t *ev) {
    if (!s_ui) return;
    if (ev->code == OE_UI_EV_CLICKED) {
        play_ui_click(1250);
        oe_ui_toast_show(s_ui, s_toast, "BUTTON CLICKED!", s_cur_now_us, 1500);
    } else if (ev->code == OE_UI_EV_LONG_PRESSED) {
        play_ui_click(700);
        oe_ui_toast_show(s_ui, s_toast, "LONG PRESS FIRED!", s_cur_now_us, 1800);
    }
}

static void on_btn_open_modal(const oe_ui_event_t *ev) {
    if (ev->code == OE_UI_EV_CLICKED && s_ui) {
        play_ui_click(1050);
        oe_ui_modal_show(s_ui, s_modal, true);
    }
}

static void on_btn_close_modal(const oe_ui_event_t *ev) {
    if (ev->code == OE_UI_EV_CLICKED && s_ui) {
        play_ui_click(900);
        oe_ui_modal_show(s_ui, s_modal, false);
        oe_ui_toast_show(s_ui, s_toast, "MODAL DISMISSED", s_cur_now_us, 1300);
    }
}

static void ui_kit_build(void) {
    if (s_ui_built) return;
    s_ui = (oe_ui_ctx_t *)heap_caps_calloc(1, sizeof(oe_ui_ctx_t), MALLOC_CAP_SPIRAM);
    if (!s_ui) return;
    s_ui_built = true;

    oe_ui_ctx_init(s_ui, OE_DISP_W, OE_DISP_H);
    oe_lvgl_bind_ctx(s_ui); // Subjects/binders ride the ctx frame, delete and value hooks
    // Start in 4x4 Ordered Bayer Gradient Dithered mode so the aesthetic is immediately visible!
    oe_ui_set_global_dither(s_ui, OE_UI_DITHER_BAYER4_GRAD);
    oe_ui_set_default_font(s_ui, &oe_font_mono_15);

    s_scr = oe_ui_screen_create(s_ui);

    // Scrollable main viewport cleanly tucked inside circular chrome (y = 66..396)
    s_scroll = oe_ui_scroll_create(s_ui, s_scr, 344, 330);
    oe_ui_set_pos(s_ui, s_scroll, 61, 66);
    oe_ui_set_layout(s_ui, s_scroll, OE_UI_LAYOUT_FLEX_COL, OE_UI_ALIGN_START, OE_UI_ALIGN_CENTER, 12);

    // --- Card 1: Dither Switch + Style, Font & Power Profile Dropdowns + Text Input ---
    s_card1 = oe_ui_card_create(s_ui, s_scroll, 320, 256);
    oe_ui_set_layout(s_ui, s_card1, OE_UI_LAYOUT_FLEX_COL, OE_UI_ALIGN_CENTER, OE_UI_ALIGN_CENTER, 7);

    oe_ui_obj_t *row_dith = oe_ui_card_create(s_ui, s_card1, 292, 34);
    row_dith->style.has_bg = false;
    row_dith->style.border_width = 0;
    oe_ui_set_padding(s_ui, row_dith, 0, 0);
    oe_ui_set_layout(s_ui, row_dith, OE_UI_LAYOUT_FLEX_ROW, OE_UI_ALIGN_SPACE_BETWEEN, OE_UI_ALIGN_CENTER, 8);

    oe_ui_obj_t *l_dith = oe_ui_label_create(s_ui, row_dith, "BAYER DITHERED");
    oe_ui_set_size(s_ui, l_dith, 210, 28);
    l_dith->style.text_align = OE_UI_TEXT_LEFT;

    s_sw_dither = oe_ui_switch_create(s_ui, row_dith, true);
    oe_ui_set_event_cb(s_sw_dither, on_switch_dither, NULL);

    s_dd_style = oe_ui_dropdown_create(s_ui, s_card1, 292, 38,
                                       "BAYER GRADIENT\nBAYER HALFTONE\nSOLID SMOOTH\nHIGH CONTRAST");
    oe_ui_set_event_cb(s_dd_style, on_dd_style, NULL);

    s_dd_font = oe_ui_dropdown_create(s_ui, s_card1, 292, 38,
                                      "SF ROUNDED 15\nMONO 15\nSERIF 16\nPIXEL 14\nLARGE UI 20");
    oe_ui_dropdown_set_selected(s_ui, s_dd_font, 1); // Start on crisp MONO 15
    oe_ui_set_event_cb(s_dd_font, on_dd_font, NULL);

    s_dd_power = oe_ui_dropdown_create(s_ui, s_card1, 292, 38,
                                       "PWR: PERFORMANCE\nPWR: BALANCED\nPWR: BATTERY SAVER");
    oe_ui_dropdown_set_selected(s_ui, s_dd_power, (uint8_t)oe_power_get_profile());
    oe_ui_set_event_cb(s_dd_power, on_dd_power, NULL);

    s_input = oe_ui_text_input_create(s_ui, s_card1, 292, 38, "TYPE (EN/HE/AR/ES/RU)");
    oe_ui_set_event_cb(s_input, on_text_input, NULL);

    // --- Card 2: 3 Interactive Checkboxes + Buttons (Toast / Modal / Sleep Now) ---
    s_card2 = oe_ui_card_create(s_ui, s_scroll, 320, 232);
    oe_ui_set_layout(s_ui, s_card2, OE_UI_LAYOUT_FLEX_COL, OE_UI_ALIGN_CENTER, OE_UI_ALIGN_CENTER, 6);

    s_cb_cards = oe_ui_checkbox_create(s_ui, s_card2, "DITHER CARDS", true);
    oe_ui_set_size(s_ui, s_cb_cards, 292, 32);
    oe_ui_set_event_cb(s_cb_cards, on_cb_cards, NULL);

    s_cb_chart = oe_ui_checkbox_create(s_ui, s_card2, "LIVE LATENCY CHART", true);
    oe_ui_set_size(s_ui, s_cb_chart, 292, 32);
    oe_ui_set_event_cb(s_cb_chart, on_cb_generic, NULL);

    s_cb_audio = oe_ui_checkbox_create(s_ui, s_card2, "TACTILE CLICK BEEP", false);
    oe_ui_set_size(s_ui, s_cb_audio, 292, 32);
    oe_ui_set_event_cb(s_cb_audio, on_cb_generic, NULL);

    oe_ui_obj_t *row_btn = oe_ui_card_create(s_ui, s_card2, 292, 46);
    row_btn->style.has_bg = false;
    row_btn->style.border_width = 0;
    oe_ui_set_padding(s_ui, row_btn, 0, 0);
    oe_ui_set_layout(s_ui, row_btn, OE_UI_LAYOUT_FLEX_ROW, OE_UI_ALIGN_SPACE_BETWEEN, OE_UI_ALIGN_CENTER, 10);

    oe_ui_obj_t *b_toast = oe_ui_button_create(s_ui, row_btn, "TOAST / HOLD", 140, 42);
    oe_ui_set_event_cb(b_toast, on_btn_toast, NULL);

    oe_ui_obj_t *b_modal = oe_ui_button_create(s_ui, row_btn, "OPEN MODAL", 140, 42);
    b_modal->style.bg_color     = s_ui->theme.secondary;
    b_modal->style.border_color = s_ui->theme.secondary;
    oe_ui_set_event_cb(b_modal, on_btn_open_modal, NULL);

    oe_ui_obj_t *b_sleep = oe_ui_button_create(s_ui, s_card2, "SLEEP SCREEN NOW", 292, 40);
    b_sleep->style.bg_color     = s_ui->theme.bg_card_elevated;
    b_sleep->style.border_color = s_ui->theme.warning;
    b_sleep->style.text_color   = s_ui->theme.warning;
    oe_ui_set_event_cb(b_sleep, on_btn_sleep_now, NULL);

    // --- Card 3: Brightness Slider + Rotary Arc Dial + Odometer + Progress Bar ---
    s_card3 = oe_ui_card_create(s_ui, s_scroll, 320, 232);
    oe_ui_set_layout(s_ui, s_card3, OE_UI_LAYOUT_FLEX_COL, OE_UI_ALIGN_CENTER, OE_UI_ALIGN_CENTER, 6);

    s_lbl_bright = oe_ui_label_create(s_ui, s_card3, "OLED BRIGHTNESS: 82%");
    oe_ui_set_size(s_ui, s_lbl_bright, 286, 20);
    s_lbl_bright->style.text_color = s_ui->theme.text_muted;

    s_slider = oe_ui_slider_create(s_ui, s_card3, 286, 0, 100, 82);

    oe_ui_obj_t *row_arc = oe_ui_card_create(s_ui, s_card3, 292, 114);
    row_arc->style.has_bg = false;
    row_arc->style.border_width = 0;
    oe_ui_set_padding(s_ui, row_arc, 2, 0);
    oe_ui_set_layout(s_ui, row_arc, OE_UI_LAYOUT_FLEX_ROW, OE_UI_ALIGN_SPACE_BETWEEN, OE_UI_ALIGN_CENTER, 8);

    s_arc = oe_ui_arc_create(s_ui, row_arc, 110, 0, 100, 82);

    oe_ui_obj_t *col_r = oe_ui_card_create(s_ui, row_arc, 152, 100);
    col_r->style.has_bg = false;
    col_r->style.border_width = 0;
    oe_ui_set_padding(s_ui, col_r, 0, 0);
    oe_ui_set_layout(s_ui, col_r, OE_UI_LAYOUT_FLEX_COL, OE_UI_ALIGN_CENTER, OE_UI_ALIGN_CENTER, 4);

    oe_ui_obj_t *l_dial = oe_ui_label_create(s_ui, col_r, "BATTERY --%");
    oe_ui_set_size(s_ui, l_dial, 144, 20);
    l_dial->style.text_color = s_ui->theme.text_muted;

    s_roller = oe_ui_roller_create(s_ui, col_r, "068");
    oe_ui_set_size(s_ui, s_roller, 134, 56);

    s_bar = oe_ui_bar_create(s_ui, s_card3, 286, 14, 0, 100, 0);

    lv_subject_init_int(&s_subj_bright, 82);
    lv_subject_init_int(&s_subj_batt, 0);
    lv_label_bind_text(s_lbl_bright, &s_subj_bright, "OLED BRIGHTNESS: %d%%");
    lv_slider_bind_value(s_slider, &s_subj_bright);
    lv_arc_bind_value(s_arc, &s_subj_bright);
    lv_label_bind_text(s_roller, &s_subj_bright, "%03d"); // ROLLER target rolls its digits
    lv_subject_add_observer(&s_subj_bright, on_bright_subject, NULL);
    lv_bar_bind_value(s_bar, &s_subj_batt);
    lv_label_bind_text(l_dial, &s_subj_batt, "BATTERY %d%%");

    // --- Card 4: Live Frame-Time Sparkline Chart ---
    s_card4 = oe_ui_card_create(s_ui, s_scroll, 320, 116);
    oe_ui_set_layout(s_ui, s_card4, OE_UI_LAYOUT_FLEX_COL, OE_UI_ALIGN_CENTER, OE_UI_ALIGN_CENTER, 6);

    oe_ui_obj_t *l_ch = oe_ui_label_create(s_ui, s_card4, "FRAME LATENCY (0-16MS)");
    oe_ui_set_size(s_ui, l_ch, 290, 20);
    l_ch->style.text_color = s_ui->theme.text_muted;

    s_chart = oe_ui_chart_create(s_ui, s_card4, 290, 70, 0.0f, 16.0f);
    oe_ui_chart_set_warn(s_ui, s_chart, 14.0f);
    for (int i = 0; i < 16; i++) oe_ui_chart_push(s_ui, s_chart, 2.5f + (float)(i % 4) * 0.6f);

    // --- Card 5: Easing Lab (Phase 1 M1 animation engine) ---
    oe_ui_obj_t *card5 = oe_ui_card_create(s_ui, s_scroll, 320, 254);
    s_lab_card = card5;
    oe_ui_set_layout(s_ui, card5, OE_UI_LAYOUT_FLEX_COL, OE_UI_ALIGN_CENTER, OE_UI_ALIGN_CENTER, 5);

    s_lab_title = oe_ui_label_create(s_ui, card5, "EASING LAB: TAP PLAY");
    oe_ui_set_size(s_ui, s_lab_title, 290, 20);
    s_lab_title->style.text_color = s_ui->theme.text_muted;

    for (int i = 0; i < LAB_N; i++) {
        oe_ui_obj_t *track = oe_ui_card_create(s_ui, card5, LAB_TRACK_W, 20);
        oe_ui_set_layout(s_ui, track, OE_UI_LAYOUT_NONE, OE_UI_ALIGN_START, OE_UI_ALIGN_START, 0);
        oe_ui_set_padding(s_ui, track, 0, 0);
        track->style.radius       = 10;
        track->style.border_width = 0;
        track->style.bg_color     = s_ui->theme.track;

        oe_ui_obj_t *name = oe_ui_label_create(s_ui, track, k_lab_names[i]);
        oe_ui_set_size(s_ui, name, 84, 20);
        oe_ui_set_pos(s_ui, name, 8, 0);
        name->style.text_align = OE_UI_TEXT_LEFT;
        name->style.text_color = s_ui->theme.text_muted;

        s_lab_dot[i] = oe_ui_card_create(s_ui, track, LAB_DOT, LAB_DOT);
        oe_ui_set_pos(s_ui, s_lab_dot[i], LAB_X0, 3);
        s_lab_dot[i]->style.radius       = LAB_DOT / 2;
        s_lab_dot[i]->style.border_width = 0;
        s_lab_dot[i]->style.bg_color     = s_ui->theme.primary;
    }

    oe_ui_obj_t *b_play = oe_ui_button_create(s_ui, card5, "PLAY (7 CURVES x3)", 292, 38);
    oe_ui_set_event_cb(b_play, on_btn_lab_play, NULL);

    // --- Card 6: Timeline (Phase 1 M3 lv_anim_timeline_t) ---
    s_tl_card = oe_ui_card_create(s_ui, s_scroll, 320, 252);
    oe_ui_set_layout(s_ui, s_tl_card, OE_UI_LAYOUT_FLEX_COL, OE_UI_ALIGN_CENTER, OE_UI_ALIGN_CENTER, 6);

    oe_ui_obj_t *tl_title = oe_ui_label_create(s_ui, s_tl_card, "TIMELINE: 4 OFFSETS, 1050 MS");
    oe_ui_set_size(s_ui, tl_title, 290, 20);
    tl_title->style.text_color = s_ui->theme.text_muted;

    oe_ui_obj_t *stage = oe_ui_card_create(s_ui, s_tl_card, TL_STAGE_W, 112);
    oe_ui_set_layout(s_ui, stage, OE_UI_LAYOUT_NONE, OE_UI_ALIGN_START, OE_UI_ALIGN_START, 0);
    oe_ui_set_padding(s_ui, stage, 0, 0);
    stage->style.border_width = 0;
    stage->style.bg_color     = s_ui->theme.track;
    const oe_ui_color_t chip_cols[TL_N] = { s_ui->theme.primary, s_ui->theme.success,
                                            s_ui->theme.warning, s_ui->theme.danger };
    for (int i = 0; i < TL_N; i++) {
        s_tl_chip[i] = oe_ui_card_create(s_ui, stage, TL_CHIP_W, 22);
        if (!s_tl_chip[i]) break; // Pool exhausted (CONFIG_OE_UI_MAX_OBJECTS): skip, never crash
        oe_ui_set_layout(s_ui, s_tl_chip[i], OE_UI_LAYOUT_NONE, OE_UI_ALIGN_START, OE_UI_ALIGN_START, 0);
        oe_ui_set_padding(s_ui, s_tl_chip[i], 0, 0);
        oe_ui_set_pos(s_ui, s_tl_chip[i], TL_X_START, (int16_t)(5 + 27 * i));
        s_tl_chip[i]->style.radius       = 11;
        s_tl_chip[i]->style.border_width = 0;
        s_tl_chip[i]->style.bg_color     = chip_cols[i];
        oe_ui_obj_t *nm = oe_ui_label_create(s_ui, s_tl_chip[i], k_tl_names[i]);
        if (!nm) continue;
        oe_ui_set_size(s_ui, nm, TL_CHIP_W, 22);
        nm->style.text_align = OE_UI_TEXT_CENTER;
        nm->style.text_color = oe_ui_rgb(0, 0, 0);
    }

    s_tl_slider = oe_ui_slider_create(s_ui, s_tl_card, 286, 0, 100, 0);
    oe_ui_set_event_cb(s_tl_slider, on_tl_scrub, NULL);

    oe_ui_obj_t *tl_row = oe_ui_card_create(s_ui, s_tl_card, 292, 44);
    tl_row->style.has_bg = false;
    tl_row->style.border_width = 0;
    oe_ui_set_padding(s_ui, tl_row, 0, 0);
    oe_ui_set_layout(s_ui, tl_row, OE_UI_LAYOUT_FLEX_ROW, OE_UI_ALIGN_SPACE_BETWEEN, OE_UI_ALIGN_CENTER, 8);
    oe_ui_obj_t *b_tl_play = oe_ui_button_create(s_ui, tl_row, "PLAY", 140, 40);
    oe_ui_set_event_cb(b_tl_play, on_btn_tl_play, NULL);
    oe_ui_obj_t *b_tl_rev = oe_ui_button_create(s_ui, tl_row, "REVERSE", 140, 40);
    b_tl_rev->style.bg_color = s_ui->theme.bg_card_elevated;
    oe_ui_set_event_cb(b_tl_rev, on_btn_tl_reverse, NULL);
    tl_build_anims();

    // --- Card 7: Language (Phase 1 M4 lv_translation_*) ---
    lv_translation_add_static(k_tr_langs, k_tr_tags, k_tr_strings);
    s_tr_card = oe_ui_card_create(s_ui, s_scroll, 320, 236);
    oe_ui_set_layout(s_ui, s_tr_card, OE_UI_LAYOUT_FLEX_COL, OE_UI_ALIGN_CENTER, OE_UI_ALIGN_CENTER, 6);
    for (int i = 0; k_tr_tags[i]; i++) {
        oe_ui_obj_t *lbl = oe_ui_label_create(s_ui, s_tr_card, "");
        if (!lbl) break; // Pool exhausted (CONFIG_OE_UI_MAX_OBJECTS): skip, never crash
        oe_ui_set_size(s_ui, lbl, 290, 26);
        lbl->style.font       = &oe_font_ui_20; // mono_15 (the kit default) has no HE/AR/RU glyphs
        lbl->style.text_align = (i == 0) ? OE_UI_TEXT_CENTER : OE_UI_TEXT_AUTO;
        if (i == 0) lbl->style.text_color = s_ui->theme.primary;
        lv_label_set_translation_tag(lbl, k_tr_tags[i]);
    }
    s_tr_status = oe_ui_label_create(s_ui, s_tr_card, "LANG=en  LTR");
    if (s_tr_status) {
        oe_ui_set_size(s_ui, s_tr_status, 290, 20);
        s_tr_status->style.text_color = s_ui->theme.text_muted;
        lv_obj_add_event_cb(s_tr_status, on_lang_changed, LV_EVENT_TRANSLATION_LANGUAGE_CHANGED, NULL);
    }
    oe_ui_obj_t *tr_row = oe_ui_card_create(s_ui, s_tr_card, 292, 44);
    if (tr_row) {
        tr_row->style.has_bg = false;
        tr_row->style.border_width = 0;
        oe_ui_set_padding(s_ui, tr_row, 0, 0);
        oe_ui_set_layout(s_ui, tr_row, OE_UI_LAYOUT_FLEX_ROW, OE_UI_ALIGN_SPACE_BETWEEN, OE_UI_ALIGN_CENTER, 6);
        for (int i = 0; i < TR_LANGS; i++) {
            oe_ui_obj_t *b = oe_ui_button_create(s_ui, tr_row, k_tr_btn[i], 66, 40);
            if (b) oe_ui_set_event_cb(b, on_btn_lang, (void *)(intptr_t)i);
        }
    }

    // --- Floating Toast, Modal & Built-in QWERTY Keyboard Overlays ---
    s_toast = oe_ui_toast_create(s_ui, s_scr);

    s_modal = oe_ui_modal_create(s_ui, s_scr, "OE_UI MODAL", 276, 168);
    oe_ui_obj_t *m_msg = oe_ui_label_create(s_ui, s_modal, "TRAPS BACKGROUND HITS");
    oe_ui_set_size(s_ui, m_msg, 240, 24);
    m_msg->style.text_color = s_ui->theme.text_muted;
    oe_ui_obj_t *m_ok = oe_ui_button_create(s_ui, s_modal, "DISMISS", 136, 42);
    m_ok->style.bg_color = s_ui->theme.success;
    oe_ui_set_event_cb(m_ok, on_btn_close_modal, NULL);

    s_kb = oe_ui_keyboard_create(s_ui, s_scr);
    tr_set(0); // After the keyboard exists, so it follows the language too

    oe_ui_screen_load(s_ui, s_scr);
}

static void ui_kit_init(void) {
    ui_kit_build();
}

static void ui_kit_on_enter(oe_gfx_surface_t *s, const demo_sys_ctx_t *sys) {
    ui_kit_build();
    if (!s_ui) return;
    s_cur_now_us    = sys->now_us;
    s_last_chart_us = sys->now_us;
    if (s_dd_power) oe_ui_dropdown_set_selected(s_ui, s_dd_power, (uint8_t)oe_power_get_profile());
    oe_ui_invalidate_all(s_ui);
    oe_ui_render(s_ui, s);
    demo_draw_chrome(s, &g_demo_ui_kit, sys->demo_index, sys->demo_count, "15 PRIMITIVES + DITHER");
    oe_gfx_mark_full(s);
}

static void ui_kit_on_boot(void) {
    if (!s_ui) return;
    // BOOT button cycles Dither Mode live: BAYER_GRAD -> BAYER4 -> NONE
    oe_ui_dither_t cur = s_ui->dither_mode;
    oe_ui_dither_t nxt = (cur == OE_UI_DITHER_BAYER4_GRAD) ? OE_UI_DITHER_BAYER4 :
                         (cur == OE_UI_DITHER_BAYER4)      ? OE_UI_DITHER_NONE   :
                                                             OE_UI_DITHER_BAYER4_GRAD;
    oe_ui_set_global_dither(s_ui, nxt);
    oe_ui_switch_set_checked(s_ui, s_sw_dither, nxt != OE_UI_DITHER_NONE, true);
    oe_ui_dropdown_set_selected(s_ui, s_dd_style,
                                nxt == OE_UI_DITHER_BAYER4_GRAD ? 0 :
                                nxt == OE_UI_DITHER_BAYER4      ? 1 : 2);
    oe_ui_toast_show(s_ui, s_toast,
                     nxt == OE_UI_DITHER_BAYER4_GRAD ? "BOOT: BAYER GRAD" :
                     nxt == OE_UI_DITHER_BAYER4      ? "BOOT: BAYER FLAT" : "BOOT: SOLID SMOOTH",
                     s_cur_now_us, 1400);
}

static bool ui_kit_step(oe_gfx_surface_t *s, const oe_touch_sample_t *tp,
                        bool touch_for_demo, const demo_sys_ctx_t *sys) {
    if (!s_ui) return false;
    s_cur_now_us = sys->now_us;

    bool kb_open = (s_ui->active_keyboard != NULL);

    if (!kb_open && oe_ui_switch_is_checked(s_cb_chart) && (sys->now_us - s_last_chart_us >= 250000LL)) {
        s_last_chart_us = sys->now_us;
        float sample = (sys->last_frame_ms > 0.1f) ? sys->last_frame_ms : 1.5f;
        oe_ui_chart_push(s_ui, s_chart, sample);
    }

    // Timeline playback moves the scrub slider (programmatic: fires no VALUE_CHANGED)
    if (s_tl && lv_anim_timeline_is_running(s_tl)) {
        oe_ui_slider_set_value(s_ui, s_tl_slider,
                               (int32_t)((lv_anim_timeline_get_progress(s_tl) * 100 + 32767) / LV_ANIM_TIMELINE_PROGRESS_MAX));
    }

    const oe_touch_sample_t *eff_tp = touch_for_demo ? tp : NULL;
    bool drew = oe_ui_step_and_render(s_ui, s, eff_tp, sys->now_us, sys->dt_s);
    // A swipe / wake capture needs the whole frame now, not the next band (prep is unbudgeted)
    if (oe_co5300_stream_capture_armed() && oe_ui_render_pending(s_ui)) {
        oe_ui_render_complete(s_ui, s);
        drew = true;
    }

    // Restore header/footer chrome inside every freshly repainted region that overlaps it.
    // Full repaints arrive as horizontal bands over several frames (oe_ui_render_budgeted),
    // so this runs per region, clipped, instead of once per full frame.
    if (drew && s_ui->active_keyboard == NULL) {
        for (int i = 0; i < s->dirty.count || (s->dirty.full && i == 0); i++) {
            oe_gfx_rect_t r = s->dirty.full
                ? oe_gfx_rect_t{ 0, 0, (int16_t)(OE_DISP_W - 1), (int16_t)(OE_DISP_H - 1) }
                : s->dirty.rects[i];
            if (r.y0 < 64 || r.y1 > 416) {
                demo_draw_chrome_clipped(s, &g_demo_ui_kit, sys->demo_index, sys->demo_count,
                                         "15 PRIMITIVES + DITHER", &r);
            }
        }
    }
    return drew;
}

const oe_demo_t g_demo_ui_kit = {
    .id              = "oe-ui-kit",
    .title           = "OE_UI PRIMITIVES",
    .family          = "Bare-Metal LVGL-Alt",
    .hint            = "SCROLL / DROPDOWN / TYPE",
    .init            = ui_kit_init,
    .on_enter        = ui_kit_on_enter,
    .on_exit         = NULL,
    .on_boot_btn     = ui_kit_on_boot,
    .step_and_render = ui_kit_step,
};
