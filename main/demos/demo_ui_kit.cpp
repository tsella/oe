// Demo 9: oe_ui Retained-Mode UI/UX Primitive Library Showcase
// Showcases ALL 15 LVGL-comparable bare-metal primitives with 4x4 Ordered Bayer
// Dithering AND live multi-family Font Selection at 60 FPS (< 16 ms) + 0-frame idle:
//   Switch, Style Dropdown, Font Dropdown, Text Input + Built-in QWERTY Keyboard,
//   3 Interactive Checkboxes, Buttons (click + long-press), Brightness Slider,
//   Radial Arc Dial, Rolling Odometer, Progress Bar, Sparkline Chart, Toast & Modal!

#include "demo_registry.h"
#include "oe_ui.h"
#include "lvgl.h" // oe_lvgl_compat: subjects (M2), anims (M3), translations (M4), gradients + transitions (M5)
#include "oe_co5300.h"
#include "oe_es8311.h"
#include "oe_power.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"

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
    if (!s_ui) return;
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

// ---------------------------------------------------------------------------
// Card 8: GRADIENTS + TRANSITIONS — LVGL Pro parity Phase 1 M5
// ---------------------------------------------------------------------------
// Four lv_grad_dsc_t swatches (vertical, horizontal, radial, conical; Bayer-dithered) and two
// buttons whose PRESSED / CHECKED styles carry an lv_style_transition_dsc_t, so bg colour,
// radius and border animate instead of snapping (release mid-flight retargets smoothly).
// Serial 'k' times every gradient kind full-screen, then cycles the screen backdrop through
// none / radial / conical / linear so the banded live repaint can be benchmarked ('b').
static lv_grad_dsc_t s_g_sw[4];
static lv_grad_dsc_t s_g_scr[3];
static const char *const k_g_scr_names[4] = { "NONE", "RADIAL", "CONICAL", "LINEAR" };
static int          s_g_scr_cur = 0;
static bool         s_g_benched = false;
static oe_ui_obj_t *s_g_status  = NULL;
static oe_ui_obj_t *s_g_card    = NULL;

static const lv_style_prop_t k_tr_props[] = {
    LV_STYLE_BG_COLOR, LV_STYLE_RADIUS, LV_STYLE_BORDER_COLOR, LV_STYLE_BORDER_WIDTH, LV_STYLE_PROP_INV,
};
static lv_style_transition_dsc_t s_tr_dsc;
static lv_style_t s_st_morph, s_st_morph_pr, s_st_glow, s_st_glow_on;

static void on_btn_glow(const oe_ui_event_t *ev) {
    if (ev->code != OE_UI_EV_CLICKED) return;
    play_ui_click(1300);
    if (lv_obj_has_state(ev->target, LV_STATE_CHECKED)) lv_obj_clear_state(ev->target, LV_STATE_CHECKED);
    else                                                 lv_obj_add_state(ev->target, LV_STATE_CHECKED);
}

static void grad_init(void) {
    const lv_color_t c_ver[2] = { s_ui->theme.primary, lv_color_hex(0x05070D) };
    const lv_color_t c_hor[3] = { lv_color_hex(0xFF3D7F), lv_color_hex(0xFFB020), lv_color_hex(0x22D3EE) };
    const lv_color_t c_rad[2] = { lv_color_hex(0xFFF3B0), lv_color_hex(0x7C2D12) };
    const lv_color_t c_con[4] = { lv_color_hex(0xEF4444), lv_color_hex(0x22C55E), lv_color_hex(0x3B82F6), lv_color_hex(0xEF4444) };
    lv_grad_init_stops(&s_g_sw[0], c_ver, NULL, NULL, 2);
    lv_grad_vertical_init(&s_g_sw[0]);
    lv_grad_init_stops(&s_g_sw[1], c_hor, NULL, NULL, 3);
    lv_grad_horizontal_init(&s_g_sw[1]);
    lv_grad_init_stops(&s_g_sw[2], c_rad, NULL, NULL, 2);
    lv_grad_radial_init(&s_g_sw[2], LV_GRAD_CENTER, LV_GRAD_CENTER, LV_GRAD_RIGHT, LV_GRAD_CENTER, LV_GRAD_EXTEND_PAD);
    lv_grad_init_stops(&s_g_sw[3], c_con, NULL, NULL, 4);
    lv_grad_conical_init(&s_g_sw[3], LV_GRAD_CENTER, LV_GRAD_CENTER, 0, 360, LV_GRAD_EXTEND_PAD);

    // Full-screen backdrops: dark, shallow ramps (the hardest case for RGB565 banding)
    const lv_color_t c_bg[2] = { lv_color_hex(0x1E293B), lv_color_hex(0x000000) };
    for (int i = 0; i < 3; i++) lv_grad_init_stops(&s_g_scr[i], c_bg, NULL, NULL, 2);
    lv_grad_radial_init(&s_g_scr[0], LV_GRAD_CENTER, LV_GRAD_CENTER, LV_GRAD_RIGHT, LV_GRAD_CENTER, LV_GRAD_EXTEND_PAD);
    lv_grad_conical_init(&s_g_scr[1], LV_GRAD_CENTER, LV_GRAD_CENTER, 270, 270 + 360, LV_GRAD_EXTEND_PAD);
    lv_grad_linear_init(&s_g_scr[2], 0, 0, LV_GRAD_RIGHT, LV_GRAD_BOTTOM, LV_GRAD_EXTEND_PAD);
}

// Full-screen render cost of each gradient kind into a scratch PSRAM surface (not a UI frame)
static void grad_bench(void) {
    oe_gfx_surface_t t = {};
    if (!oe_gfx_surface_alloc(&t)) {
        ESP_LOGW("ui_kit", "[GRAD] bench: no PSRAM for a scratch surface");
        return;
    }
    lv_grad_dsc_t ver = s_g_scr[0];
    lv_grad_vertical_init(&ver);
    const struct { const char *name; const lv_grad_dsc_t *g; } k[] = {
        { "vertical", &ver }, { "linear", &s_g_scr[2] }, { "radial", &s_g_scr[0] }, { "conical", &s_g_scr[1] },
    };
    const oe_gfx_rect_t band = { 0, 0, (int16_t)(OE_DISP_W - 1), (int16_t)(OE_DISP_H / 3) };
    for (size_t i = 0; i < sizeof(k) / sizeof(k[0]); i++) {
        int64_t best_full = INT64_MAX, best_band = INT64_MAX;
        for (int rep = 0; rep < 3; rep++) {
            int64_t t0 = esp_timer_get_time();
            oe_ui_grad_fill_rrect(&t, k[i].g, 0, 0, OE_DISP_W, OE_DISP_H, 0, lv_color_black(), false, NULL);
            int64_t t1 = esp_timer_get_time();
            oe_ui_grad_fill_rrect(&t, k[i].g, 0, 0, OE_DISP_W, OE_DISP_H, 0, lv_color_black(), false, &band);
            int64_t t2 = esp_timer_get_time();
            if (t1 - t0 < best_full) best_full = t1 - t0;
            if (t2 - t1 < best_band) best_band = t2 - t1;
        }
        ESP_LOGI("ui_kit", "[GRAD] %-8s dithered full 466x466 %5d us | 1/3 band %5d us", k[i].name,
                 (int)best_full, (int)best_band);
    }
    oe_gfx_surface_free(&t);
}

// Serial 'k' (main.cpp)
void demo_ui_kit_cycle_backdrop(void) {
    if (!s_ui || !s_scr) return;
    if (!s_g_benched) {
        grad_bench();
        s_g_benched = true;
    }
    s_g_scr_cur = (s_g_scr_cur + 1) % 4;
    lv_obj_set_style_bg_grad(s_scr, s_g_scr_cur ? &s_g_scr[s_g_scr_cur - 1] : NULL, 0);
    if (s_g_status) lv_label_set_text_fmt(s_g_status, "BACKDROP: %s  (SERIAL K)", k_g_scr_names[s_g_scr_cur]);
    ESP_LOGI("ui_kit", "[GRAD] screen backdrop -> %s", k_g_scr_names[s_g_scr_cur]);
}

static void build_grad_card(void) {
    grad_init();
    lv_style_transition_dsc_init(&s_tr_dsc, k_tr_props, lv_anim_path_ease_out, 260, 0, NULL);

    s_g_card = oe_ui_card_create(s_ui, s_scroll, 320, 236);
    if (!s_g_card) return;
    oe_ui_set_layout(s_ui, s_g_card, OE_UI_LAYOUT_FLEX_COL, OE_UI_ALIGN_CENTER, OE_UI_ALIGN_CENTER, 8);
    oe_ui_obj_t *title = oe_ui_label_create(s_ui, s_g_card, "GRADIENTS + TRANSITIONS");
    if (title) {
        oe_ui_set_size(s_ui, title, 290, 20);
        title->style.text_color = s_ui->theme.text_muted;
    }
    oe_ui_obj_t *sw_row = oe_ui_card_create(s_ui, s_g_card, 292, 70);
    if (sw_row) {
        sw_row->style.has_bg = false;
        sw_row->style.border_width = 0;
        oe_ui_set_padding(s_ui, sw_row, 0, 0);
        oe_ui_set_layout(s_ui, sw_row, OE_UI_LAYOUT_FLEX_ROW, OE_UI_ALIGN_SPACE_BETWEEN, OE_UI_ALIGN_CENTER, 0);
        for (int i = 0; i < 4; i++) {
            oe_ui_obj_t *sw = oe_ui_card_create(s_ui, sw_row, 66, 66);
            if (!sw) break;
            sw->style.radius = 16;
            sw->style.border_width = 0;
            lv_obj_set_style_bg_grad(sw, &s_g_sw[i], 0);
        }
    }
    oe_ui_obj_t *b_row = oe_ui_card_create(s_ui, s_g_card, 292, 52);
    if (b_row) {
        b_row->style.has_bg = false;
        b_row->style.border_width = 0;
        oe_ui_set_padding(s_ui, b_row, 0, 0);
        oe_ui_set_layout(s_ui, b_row, OE_UI_LAYOUT_FLEX_ROW, OE_UI_ALIGN_SPACE_BETWEEN, OE_UI_ALIGN_CENTER, 8);

        lv_style_init(&s_st_morph);
        lv_style_set_bg_color(&s_st_morph, s_ui->theme.primary);
        lv_style_set_radius(&s_st_morph, 8);
        lv_style_set_transition(&s_st_morph, &s_tr_dsc);
        lv_style_init(&s_st_morph_pr);
        lv_style_set_bg_color(&s_st_morph_pr, s_ui->theme.danger);
        lv_style_set_radius(&s_st_morph_pr, 24);
        lv_style_set_transition(&s_st_morph_pr, &s_tr_dsc);
        oe_ui_obj_t *b1 = oe_ui_button_create(s_ui, b_row, "HOLD: MORPH", 140, 48);
        if (b1) {
            lv_obj_add_style(b1, &s_st_morph, LV_STATE_DEFAULT);
            lv_obj_add_style(b1, &s_st_morph_pr, LV_STATE_PRESSED);
        }

        lv_style_init(&s_st_glow);
        lv_style_set_bg_color(&s_st_glow, s_ui->theme.bg_card_elevated);
        lv_style_set_border_color(&s_st_glow, s_ui->theme.border);
        lv_style_set_border_width(&s_st_glow, 1);
        lv_style_set_transition(&s_st_glow, &s_tr_dsc);
        lv_style_init(&s_st_glow_on);
        lv_style_set_bg_color(&s_st_glow_on, s_ui->theme.success);
        lv_style_set_border_color(&s_st_glow_on, lv_color_white());
        lv_style_set_border_width(&s_st_glow_on, 3);
        lv_style_set_transition(&s_st_glow_on, &s_tr_dsc);
        oe_ui_obj_t *b2 = oe_ui_button_create(s_ui, b_row, "TAP: GLOW", 140, 48);
        if (b2) {
            lv_obj_add_style(b2, &s_st_glow, LV_STATE_DEFAULT);
            lv_obj_add_style(b2, &s_st_glow_on, LV_STATE_CHECKED);
            oe_ui_set_event_cb(b2, on_btn_glow, NULL);
        }
    }
    s_g_status = oe_ui_label_create(s_ui, s_g_card, "BACKDROP: NONE  (SERIAL K)");
    if (s_g_status) {
        oe_ui_set_size(s_ui, s_g_status, 290, 20);
        s_g_status->style.text_color = s_ui->theme.text_muted;
    }
}

// ---------------------------------------------------------------------------
// Second screen: animated screen loads — LVGL Pro parity Phase 1 M6 (SM-14)
// ---------------------------------------------------------------------------
// Serial 'w' (or the detail screen's BACK button) runs the next of 8 loads between the kit and a
// detail screen: all four MOVE directions, OVER_LEFT / OUT_RIGHT and FADE_IN / FADE_OUT. The kit
// owns a back surface for the incoming screen; main.cpp owns the front one and cannot swap it, so
// on DONE the kit repaints the front in bands (the panel already shows the same pixels).
static const struct { oe_ui_scr_anim_t anim; const char *name; } k_scr_seq[] = {
    { OE_UI_SCR_ANIM_MOVE_LEFT, "MOVE_LEFT" },   { OE_UI_SCR_ANIM_MOVE_RIGHT, "MOVE_RIGHT" },
    { OE_UI_SCR_ANIM_MOVE_TOP, "MOVE_TOP" },     { OE_UI_SCR_ANIM_MOVE_BOTTOM, "MOVE_BOTTOM" },
    { OE_UI_SCR_ANIM_OVER_LEFT, "OVER_LEFT" },   { OE_UI_SCR_ANIM_OUT_RIGHT, "OUT_RIGHT" },
    { OE_UI_SCR_ANIM_FADE_IN, "FADE_IN" },       { OE_UI_SCR_ANIM_FADE_OUT, "FADE_OUT" },
};
static constexpr int      SCR_SEQ_N   = sizeof(k_scr_seq) / sizeof(k_scr_seq[0]);
static constexpr uint32_t SCR_TIME_MS = 400;
static oe_gfx_surface_t   s_scr_back  = {};
static oe_ui_obj_t       *s_detail    = NULL;
static oe_ui_obj_t       *s_detail_lbl = NULL;
static int                s_scr_step  = 0;
static lv_grad_dsc_t      s_detail_grad;
// Per-transition frame stats
static int     s_scr_prep_n = 0, s_scr_run_n = 0;
static int64_t s_scr_prep_max = 0, s_scr_run_max = 0, s_scr_run_sum = 0;

static void scr_next(void);
static void on_btn_detail_back(const oe_ui_event_t *ev) {
    if (ev->code == OE_UI_EV_CLICKED) scr_next();
}

// ---------------------------------------------------------------------------
// Card 12: ROLLER — LVGL Pro parity Phase 2 M4 (lv_roller, SM-16)
// ---------------------------------------------------------------------------
// A month roller (normal) and a minutes roller (infinite, 5 rows). Drag, fling or tap a row; the
// list snaps with a critically damped spring and reports one VALUE_CHANGED when it rests. Serial
// 'o' scrolls here and flings the minutes roller (the release path a finger takes), then the kit
// idles at 0 frames.
static oe_ui_obj_t *s_r_card   = NULL;
static lv_obj_t    *s_r_month  = NULL;
static lv_obj_t    *s_r_min    = NULL;
static oe_ui_obj_t *s_r_status = NULL;

static void r_show(void) {
    if (!s_r_status || !s_r_month || !s_r_min) return;
    char m[12], mm[4];
    lv_roller_get_selected_str(s_r_month, m, sizeof(m));
    lv_roller_get_selected_str(s_r_min, mm, sizeof(mm));
    oe_ui_label_set_text_fmt(s_ui, s_r_status, "%s  :%s", m, mm);
}
static void on_roller(const oe_ui_event_t *ev) {
    if (ev->code != OE_UI_EV_VALUE_CHANGED) return;
    play_ui_click(900);
    r_show();
}
void demo_ui_kit_roller_fling(void) {
    if (!s_ui || !s_scroll || !s_r_card || !s_r_min || !oe_ui_picker_ops) return;
    float max_s = (float)(s_scroll->data.content_h - s_scroll->h);
    float want  = (float)(s_r_card->y - 8);
    s_scroll->data.scroll_y  = (want < max_s) ? want : (max_s > 0.0f ? max_s : 0.0f);
    s_scroll->data.scroll_vy = 0.0f;
    s_ui->layout_dirty = true;
    oe_ui_invalidate_all(s_ui);
    oe_ui_picker_ops->press(s_ui, s_r_min);
    oe_ui_picker_ops->release(s_ui, s_r_min, -1400.0f); // A firm upward flick
}

static void build_roller_card(void) {
    s_r_card = oe_ui_card_create(s_ui, s_scroll, 320, 236);
    if (!s_r_card) return;
    oe_ui_set_layout(s_ui, s_r_card, OE_UI_LAYOUT_FLEX_COL, OE_UI_ALIGN_CENTER, OE_UI_ALIGN_CENTER, 8);
    oe_ui_obj_t *title = oe_ui_label_create(s_ui, s_r_card, "ROLLER");
    if (title) { oe_ui_set_size(s_ui, title, 290, 20); title->style.text_color = s_ui->theme.primary; }
    oe_ui_obj_t *row = oe_ui_card_create(s_ui, s_r_card, 292, 150);
    if (row) {
        row->style.has_bg = false;
        row->style.border_width = 0;
        oe_ui_set_padding(s_ui, row, 0, 0);
        oe_ui_set_layout(s_ui, row, OE_UI_LAYOUT_FLEX_ROW, OE_UI_ALIGN_SPACE_BETWEEN, OE_UI_ALIGN_CENTER, 8);
        s_r_month = lv_roller_create(row);
        if (s_r_month) {
            lv_roller_set_options(s_r_month, "January\nFebruary\nMarch\nApril\nMay\nJune\nJuly\n"
                                             "August\nSeptember\nOctober\nNovember\nDecember", LV_ROLLER_MODE_NORMAL);
            lv_roller_set_selected(s_r_month, 2, LV_ANIM_OFF);
            oe_ui_set_event_cb(s_r_month, on_roller, NULL);
        }
        s_r_min = lv_roller_create(row);
        if (s_r_min) {
            lv_roller_set_options(s_r_min, "00\n05\n10\n15\n20\n25\n30\n35\n40\n45\n50\n55", LV_ROLLER_MODE_INFINITE);
            lv_roller_set_visible_row_count(s_r_min, 5);
            lv_obj_set_style_bg_color(s_r_min, lv_color_hex(0x22C55E), LV_PART_SELECTED);
            lv_obj_set_style_text_color(s_r_min, lv_color_hex(0x04130A), LV_PART_SELECTED);
            oe_ui_set_event_cb(s_r_min, on_roller, NULL);
        }
    }
    s_r_status = oe_ui_label_create(s_ui, s_r_card, "");
    if (s_r_status) {
        oe_ui_set_size(s_ui, s_r_status, 290, 20);
        s_r_status->style.text_color = s_ui->theme.text_muted;
    }
    r_show();
}

// ---------------------------------------------------------------------------
// Card 13: LIST + MSGBOX + MENU — LVGL Pro parity Phase 2 M5 (composites)
// ---------------------------------------------------------------------------
// An lv_list (scrolls inside the kit's scroll), an lv_menu with a sub page, and an lv_msgbox that
// a list row opens over the whole screen. Serial 'u' scrolls here, opens the menu's sub page,
// pops the msgbox, then closes it and goes back: each step is a partial repaint, then 0 frames.
static oe_ui_obj_t *s_c_card   = NULL;
static lv_obj_t    *s_c_menu   = NULL;
static lv_obj_t    *s_c_root   = NULL;
static lv_obj_t    *s_c_sub    = NULL;
static lv_obj_t    *s_c_mb     = NULL;
static oe_ui_obj_t *s_c_status = NULL;
static int          s_c_step   = 0;

static void c_msgbox(const char *what) {
    if (s_c_mb && s_c_mb->in_use) return;
    s_c_mb = lv_msgbox_create(NULL);
    lv_msgbox_add_title(s_c_mb, what);
    lv_msgbox_add_close_button(s_c_mb);
    lv_msgbox_add_text(s_c_mb, "Opened from a list row. The box is modal: the kit behind it ignores taps.");
    lv_obj_t *ok = lv_msgbox_add_footer_button(s_c_mb, "OK");
    if (ok) lv_obj_add_event_cb(ok, [](lv_event_t *e) {
        (void)e;
        lv_msgbox_close_async(s_c_mb);
    }, LV_EVENT_CLICKED, NULL);
}
static void c_on_row(lv_event_t *e) {
    play_ui_click(1100);
    lv_obj_t *b = lv_event_get_target(e);
    c_msgbox(b ? b->data.text : "Row");
}
static void c_on_menu(lv_event_t *e) {
    if (lv_event_get_code(e) != LV_EVENT_VALUE_CHANGED || !s_c_status) return;
    lv_obj_t *pg = lv_menu_get_cur_main_page(s_c_menu);
    oe_ui_label_set_text_fmt(s_ui, s_c_status, "MENU: %s", pg ? pg->data.text : "-");
}
void demo_ui_kit_composites_step(void) {
    if (!s_ui || !s_scroll || !s_c_card) return;
    if (s_c_step == 0) {
        float max_s = (float)(s_scroll->data.content_h - s_scroll->h);
        float want  = (float)(s_c_card->y - 8);
        s_scroll->data.scroll_y  = (want < max_s) ? want : (max_s > 0.0f ? max_s : 0.0f);
        s_scroll->data.scroll_vy = 0.0f;
        s_ui->layout_dirty = true;
        oe_ui_invalidate_all(s_ui);
    }
    switch (s_c_step++ % 4) { // Each 'u' advances one step: sub page, msgbox, close, back
        case 0: lv_menu_set_page(s_c_menu, s_c_sub); break;
        case 1: c_msgbox("Serial"); break;
        case 2: if (s_c_mb && s_c_mb->in_use) lv_msgbox_close(s_c_mb); break;
        case 3: lv_menu_set_page(s_c_menu, s_c_root); lv_menu_clear_history(s_c_menu); break;
    }
}

static void build_composites_card(void) {
    s_c_card = oe_ui_card_create(s_ui, s_scroll, 320, 470);
    if (!s_c_card) return;
    oe_ui_set_layout(s_ui, s_c_card, OE_UI_LAYOUT_FLEX_COL, OE_UI_ALIGN_CENTER, OE_UI_ALIGN_CENTER, 8);
    oe_ui_obj_t *title = oe_ui_label_create(s_ui, s_c_card, "LIST + MENU + MSGBOX");
    if (title) { oe_ui_set_size(s_ui, title, 290, 20); title->style.text_color = s_ui->theme.primary; }
    lv_obj_t *list = lv_list_create(s_c_card);
    if (list) {
        lv_obj_set_size(list, 292, 150);
        lv_list_add_text(list, "Connectivity");
        const char *rows[] = {"Wi-Fi", "Bluetooth", "Location"};
        for (const char *r : rows) {
            lv_obj_t *b = lv_list_add_button(list, NULL, r);
            if (b) lv_obj_add_event_cb(b, c_on_row, LV_EVENT_CLICKED, NULL);
        }
        lv_list_add_text(list, "Device");
        lv_obj_t *b = lv_list_add_button(list, NULL, "About");
        if (b) lv_obj_add_event_cb(b, c_on_row, LV_EVENT_CLICKED, NULL);
    }
    s_c_menu = lv_menu_create(s_c_card);
    if (s_c_menu) {
        lv_obj_set_size(s_c_menu, 292, 230);
        s_c_root = lv_menu_page_create(s_c_menu, "Settings");
        s_c_sub  = lv_menu_page_create(s_c_menu, "Display");
        lv_obj_t *sec = lv_menu_section_create(s_c_root);
        lv_obj_t *c1 = lv_menu_cont_create(sec);
        lv_label_set_text(lv_label_create(c1), "Display  >");
        lv_menu_set_load_page_event(s_c_menu, c1, s_c_sub);
        lv_menu_separator_create(sec);
        lv_label_set_text(lv_label_create(lv_menu_cont_create(sec)), "Sound");
        lv_obj_t *d1 = lv_menu_cont_create(s_c_sub);
        lv_label_set_text(lv_label_create(d1), "Always on");
        lv_obj_t *sw = lv_switch_create(d1);
        (void)sw;
        lv_obj_add_event_cb(s_c_menu, c_on_menu, LV_EVENT_VALUE_CHANGED, NULL);
        lv_menu_set_page(s_c_menu, s_c_root);
    }
    s_c_status = oe_ui_label_create(s_ui, s_c_card, "MENU: Settings");
    if (s_c_status) {
        oe_ui_set_size(s_ui, s_c_status, 290, 20);
        s_c_status->style.text_color = s_ui->theme.text_muted;
    }
}

// ---------------------------------------------------------------------------
// Card 14: TABVIEW + TILEVIEW — LVGL Pro parity Phase 2 M6 (SM-17 swipe composite)
// ---------------------------------------------------------------------------
// An lv_tabview in the card (swipe the pages or tap the bar; the first page scrolls) and a
// full-screen lv_tileview on its own screen (TILES): three tiles in a row with gradient
// backgrounds. With the kit's back surface, every swipe frame is one composite push of the
// current screen and the incoming tile, however busy the tiles are. Serial 'z' steps: next tab,
// open TILES, next tile, next tile, back to the kit.
static oe_ui_obj_t *s_t_card  = NULL;
static lv_obj_t    *s_t_tabs  = NULL;
static oe_ui_obj_t *s_tiles   = NULL;  // Screen
static lv_obj_t    *s_t_tv    = NULL;
static int          s_t_step  = 0;
static lv_grad_dsc_t s_t_grad[3];
static oe_ui_obj_t *s_t_status = NULL;

static void t_back(lv_event_t *e) {
    (void)e;
    play_ui_click(900);
    oe_ui_screen_load(s_ui, s_scr);
}
static void t_on_tabs(lv_event_t *e) {
    (void)e;
    if (s_t_status) oe_ui_label_set_text_fmt(s_ui, s_t_status, "TAB %u", (unsigned)lv_tabview_get_tab_active(s_t_tabs) + 1);
}
static void t_open(lv_event_t *e) {
    (void)e;
    play_ui_click(1300);
    if (s_tiles) oe_ui_screen_load(s_ui, s_tiles);
}
void demo_ui_kit_tiles_step(void) {
    if (!s_ui || !s_scroll || !s_t_card || !s_t_tv) return;
    switch (s_t_step++ % 5) {
        case 0: {
            if (s_ui->active_screen != s_scr) oe_ui_screen_load(s_ui, s_scr);
            float max_s = (float)(s_scroll->data.content_h - s_scroll->h);
            float want  = (float)(s_t_card->y - 8);
            s_scroll->data.scroll_y  = (want < max_s) ? want : (max_s > 0.0f ? max_s : 0.0f);
            s_scroll->data.scroll_vy = 0.0f;
            s_ui->layout_dirty = true;
            oe_ui_invalidate_all(s_ui);
            lv_tabview_set_active(s_t_tabs, (lv_tabview_get_tab_active(s_t_tabs) + 1) % 3, LV_ANIM_ON);
            break;
        }
        case 1: oe_ui_screen_load(s_ui, s_tiles); lv_obj_set_tile_id(s_t_tv, 0, 0, LV_ANIM_OFF); break;
        case 2: lv_obj_set_tile_id(s_t_tv, 1, 0, LV_ANIM_ON); break;
        case 3: lv_obj_set_tile_id(s_t_tv, 2, 0, LV_ANIM_ON); break;
        case 4: oe_ui_screen_load(s_ui, s_scr); break;
    }
}

static void build_tiles_screen(void) {
    s_tiles = oe_ui_screen_create(s_ui);
    if (!s_tiles) return;
    s_t_tv = lv_tileview_create(s_tiles);
    if (!s_t_tv) return;
    static const uint32_t cols[3][2] = { {0x7C3AED, 0x020617}, {0x059669, 0x020617}, {0xDB2777, 0x020617} };
    static const char *names[3] = { "TILE 1  >", "<  TILE 2  >", "<  TILE 3" };
    for (int i = 0; i < 3; i++) {
        lv_dir_t dir = (i == 0) ? LV_DIR_RIGHT : (i == 2 ? LV_DIR_LEFT : LV_DIR_HOR);
        lv_obj_t *t = lv_tileview_add_tile(s_t_tv, (uint8_t)i, 0, dir);
        if (!t) return;
        const lv_color_t c[2] = { lv_color_hex(cols[i][0]), lv_color_hex(cols[i][1]) };
        lv_grad_init_stops(&s_t_grad[i], c, NULL, NULL, 2);
        lv_grad_radial_init(&s_t_grad[i], LV_GRAD_CENTER, LV_GRAD_CENTER, LV_GRAD_RIGHT, LV_GRAD_BOTTOM, LV_GRAD_EXTEND_PAD);
        lv_obj_set_style_bg_grad(t, &s_t_grad[i], 0);
        t->style.has_bg = true;
        oe_ui_set_layout(s_ui, t, OE_UI_LAYOUT_FLEX_COL, OE_UI_ALIGN_CENTER, OE_UI_ALIGN_CENTER, 14);
        oe_ui_obj_t *l = oe_ui_label_create(s_ui, t, names[i]);
        if (l) { oe_ui_set_size(s_ui, l, 300, 32); l->style.font = &oe_font_ui_26; }
        lv_obj_t *arc = lv_arc_create(t);
        if (arc) { lv_obj_set_size(arc, 150, 150); lv_arc_set_value(arc, 30 + 30 * i); }
        lv_obj_t *b = lv_button_create(t);
        if (b) {
            lv_obj_set_size(b, 140, 46);
            lv_label_set_text(lv_label_create(b), "BACK");
            lv_obj_add_event_cb(b, t_back, LV_EVENT_CLICKED, NULL);
        }
    }
}

static void build_tabs_card(void) {
    s_t_card = oe_ui_card_create(s_ui, s_scroll, 320, 340);
    if (!s_t_card) return;
    oe_ui_set_layout(s_ui, s_t_card, OE_UI_LAYOUT_FLEX_COL, OE_UI_ALIGN_CENTER, OE_UI_ALIGN_CENTER, 8);
    oe_ui_obj_t *title = oe_ui_label_create(s_ui, s_t_card, "TABVIEW + TILEVIEW");
    if (title) { oe_ui_set_size(s_ui, title, 290, 20); title->style.text_color = s_ui->theme.primary; }
    lv_obj_t *holder = lv_obj_create(s_t_card);
    if (holder) {
        lv_obj_set_size(holder, 292, 220);
        holder->style.pad_x = holder->style.pad_y = 0;
        holder->flags |= OE_UI_FLAG_CLIP_CHILD;
        s_t_tabs = lv_tabview_create(holder);
    }
    if (s_t_tabs) {
        const char *names[3] = { "Feed", "Stats", "About" };
        for (int i = 0; i < 3; i++) {
            lv_obj_t *pg = lv_tabview_add_tab(s_t_tabs, names[i]);
            if (!pg) break;
            int rows = (i == 0) ? 6 : 2; // The first page is taller than the view: it scrolls
            for (int r = 0; r < rows; r++) {
                lv_obj_t *l = lv_label_create(pg);
                lv_obj_set_pos(l, 56, 12 + r * 34);
                lv_label_set_text_fmt(l, "%s item %d", names[i], r + 1);
            }
        }
        lv_obj_add_event_cb(s_t_tabs, t_on_tabs, LV_EVENT_VALUE_CHANGED, NULL);
    }
    oe_ui_obj_t *row = oe_ui_card_create(s_ui, s_t_card, 292, 46);
    if (row) {
        row->style.has_bg = false;
        row->style.border_width = 0;
        oe_ui_set_padding(s_ui, row, 0, 0);
        oe_ui_set_layout(s_ui, row, OE_UI_LAYOUT_FLEX_ROW, OE_UI_ALIGN_SPACE_BETWEEN, OE_UI_ALIGN_CENTER, 6);
        s_t_status = oe_ui_label_create(s_ui, row, "TAB 1");
        if (s_t_status) { oe_ui_set_size(s_ui, s_t_status, 150, 20); s_t_status->style.text_color = s_ui->theme.text_muted; }
        lv_obj_t *open = lv_button_create(row);
        if (open) {
            lv_obj_set_size(open, 110, 40);
            lv_label_set_text(lv_label_create(open), "TILES");
            lv_obj_add_event_cb(open, t_open, LV_EVENT_CLICKED, NULL);
        }
    }
    build_tiles_screen();
    // Swipes composite from the kit's spare full-screen surface (shared with screen loads)
    if (!s_scr_back.px && !oe_gfx_surface_alloc(&s_scr_back)) {
        ESP_LOGW("ui_kit", "[TILE] no PSRAM for the back surface: swipes repaint");
    }
    oe_ui_set_back_surface(s_ui, s_scr_back.px ? &s_scr_back : NULL);
}

// ---------------------------------------------------------------------------
// Card 15: BUTTON MATRIX + SPINBOX + TABLE — LVGL Pro parity Phase 2 M7 (grid widgets)
// ---------------------------------------------------------------------------
// One object each: a spinbox driven by a button matrix (- < > + on press, SAVE on release), and
// a table that logs every saved value. Each press repaints only the touched button or cell.
// Serial ';' scrolls here and presses through the matrix: +, >, +, SAVE.
static oe_ui_obj_t *s_m_card  = NULL;
static lv_obj_t    *s_m_spin  = NULL;
static lv_obj_t    *s_m_keys  = NULL;
static lv_obj_t    *s_m_table = NULL;
static int          s_m_saved = 0;
static int          s_m_step  = 0;
static const char  *s_m_map[] = { "-", "<", ">", "+", "\n", "SAVE", "" };

static void m_key(uint32_t id) {
    switch (id) {
        case 0: lv_spinbox_decrement(s_m_spin); break;
        case 1: lv_spinbox_step_prev(s_m_spin); break;
        case 2: lv_spinbox_step_next(s_m_spin); break;
        case 3: lv_spinbox_increment(s_m_spin); break;
        case 4: { // SAVE: newest first, 4 rows of history
            for (int r = 3; r > 1; r--) {
                lv_table_set_cell_value(s_m_table, r, 0, lv_table_get_cell_value(s_m_table, r - 1, 0));
                lv_table_set_cell_value(s_m_table, r, 1, lv_table_get_cell_value(s_m_table, r - 1, 1));
            }
            char buf[16];
            oe_ui_spinbox_text(s_m_spin, buf, sizeof(buf));
            lv_table_set_cell_value_fmt(s_m_table, 1, 0, "#%d", ++s_m_saved);
            lv_table_set_cell_value(s_m_table, 1, 1, buf);
            break;
        }
        default: break;
    }
}
static void m_on_keys(lv_event_t *e) {
    if (lv_event_get_code(e) != LV_EVENT_VALUE_CHANGED) return;
    play_ui_click(1000);
    m_key(*(uint32_t *)lv_event_get_param(e));
}
void demo_ui_kit_grid_step(void) {
    if (!s_ui || !s_scroll || !s_m_card || !s_m_keys) return;
    if (s_m_step % 4 == 0) {
        float max_s = (float)(s_scroll->data.content_h - s_scroll->h);
        float want  = (float)(s_m_card->y - 8);
        s_scroll->data.scroll_y  = (want < max_s) ? want : (max_s > 0.0f ? max_s : 0.0f);
        s_scroll->data.scroll_vy = 0.0f;
        s_ui->layout_dirty = true;
        oe_ui_invalidate_all(s_ui);
    }
    static const uint32_t seq[4] = { 3, 2, 3, 4 };
    const uint32_t id = seq[s_m_step++ % 4];
    lv_buttonmatrix_set_selected_button(s_m_keys, id);
    m_key(id);
}

static void build_grid_card(void) {
    s_m_card = oe_ui_card_create(s_ui, s_scroll, 320, 380);
    if (!s_m_card) return;
    oe_ui_set_layout(s_ui, s_m_card, OE_UI_LAYOUT_FLEX_COL, OE_UI_ALIGN_CENTER, OE_UI_ALIGN_CENTER, 8);
    oe_ui_obj_t *title = oe_ui_label_create(s_ui, s_m_card, "BUTTON MATRIX + SPINBOX + TABLE");
    if (title) { oe_ui_set_size(s_ui, title, 290, 20); title->style.text_color = s_ui->theme.primary; }
    s_m_spin = lv_spinbox_create(s_m_card);
    if (s_m_spin) {
        lv_spinbox_set_range(s_m_spin, -9999, 99999);
        lv_spinbox_set_digit_format(s_m_spin, 5, 3);
        lv_spinbox_set_value(s_m_spin, 12345);
        lv_spinbox_set_rollover(s_m_spin, true);
    }
    s_m_keys = lv_buttonmatrix_create(s_m_card);
    if (s_m_keys) {
        lv_obj_set_size(s_m_keys, 292, 112);
        lv_buttonmatrix_set_map(s_m_keys, s_m_map);
        lv_buttonmatrix_set_button_ctrl(s_m_keys, 4, LV_BUTTONMATRIX_CTRL_CLICK_TRIG); // SAVE on release
        lv_obj_add_event_cb(s_m_keys, m_on_keys, LV_EVENT_VALUE_CHANGED, NULL);
    }
    s_m_table = lv_table_create(s_m_card);
    if (s_m_table) {
        lv_table_set_column_width(s_m_table, 0, 110);
        lv_table_set_column_width(s_m_table, 1, 180);
        lv_table_set_cell_value(s_m_table, 0, 0, "Saved");
        lv_table_set_cell_value(s_m_table, 0, 1, "Value");
        lv_table_set_row_count(s_m_table, 4);
    }
}

static void build_detail_screen(void) {
    s_detail = oe_ui_screen_create(s_ui);
    if (!s_detail) return;
    const lv_color_t c[2] = { lv_color_hex(0x1D4ED8), lv_color_hex(0x020617) };
    lv_grad_init_stops(&s_detail_grad, c, NULL, NULL, 2);
    lv_grad_radial_init(&s_detail_grad, LV_GRAD_CENTER, LV_PCT(35), LV_GRAD_RIGHT, LV_GRAD_BOTTOM, LV_GRAD_EXTEND_PAD);
    lv_obj_set_style_bg_grad(s_detail, &s_detail_grad, 0);
    oe_ui_set_layout(s_ui, s_detail, OE_UI_LAYOUT_FLEX_COL, OE_UI_ALIGN_CENTER, OE_UI_ALIGN_CENTER, 14);
    oe_ui_obj_t *t = oe_ui_label_create(s_ui, s_detail, "SECOND SCREEN");
    if (t) {
        oe_ui_set_size(s_ui, t, 300, 30);
        t->style.font = &oe_font_ui_26;
        t->style.text_align = OE_UI_TEXT_CENTER;
    }
    s_detail_lbl = oe_ui_label_create(s_ui, s_detail, "");
    if (s_detail_lbl) {
        oe_ui_set_size(s_ui, s_detail_lbl, 300, 24);
        s_detail_lbl->style.text_align = OE_UI_TEXT_CENTER;
        s_detail_lbl->style.text_color = oe_ui_hex(0xBFDBFE);
    }
    oe_ui_obj_t *b = oe_ui_button_create(s_ui, s_detail, "BACK", 160, 48);
    if (b) oe_ui_set_event_cb(b, on_btn_detail_back, NULL);
}

static void scr_next(void) {
    if (!s_ui || !s_detail || oe_ui_screen_trans_busy(s_ui)) return;
    if (!s_scr_back.px && !oe_gfx_surface_alloc(&s_scr_back)) {
        ESP_LOGW("ui_kit", "[SCR] no PSRAM for the back surface: loads are instant");
    }
    const int i = s_scr_step % SCR_SEQ_N;
    oe_ui_obj_t *to = (s_ui->active_screen == s_detail) ? s_scr : s_detail;
    if (to == s_detail && s_detail_lbl) {
        char buf[40];
        snprintf(buf, sizeof(buf), "%s  %u MS", k_scr_seq[i].name, (unsigned)SCR_TIME_MS);
        oe_ui_label_set_text(s_ui, s_detail_lbl, buf);
    }
    s_scr_prep_n = s_scr_run_n = 0;
    s_scr_prep_max = s_scr_run_max = s_scr_run_sum = 0;
    oe_ui_screen_load_anim(s_ui, to, k_scr_seq[i].anim, SCR_TIME_MS, 0, false);
    s_scr_step++;
}

// Serial 'w' (main.cpp)
void demo_ui_kit_next_screen_anim(void) { scr_next(); }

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

// ---------------------------------------------------------------------------
// Card 9: WIDGETS+ — LVGL Pro parity Phase 2 M1 (lv_spinner, lv_led, lv_line)
// ---------------------------------------------------------------------------
// LOAD shows a spinner for 2 s (it animates only while shown, so the kit still idles at 0
// frames), then steps the LED row; the line is a static sparkline. Serial 'v' scrolls here and
// presses LOAD.
static oe_ui_obj_t *s_w_card    = NULL;
static lv_obj_t    *s_w_spin    = NULL;
static lv_obj_t    *s_w_led[3]  = {};
static oe_ui_obj_t *s_w_status  = NULL;
static int          s_w_step    = 0;
static const lv_point_precise_t k_w_line[] = {
    { 0, 34 }, { 30, 12 }, { 60, 26 }, { 90, 4 }, { 120, 22 }, { 150, 14 }, { 180, 30 },
    { 210, 8 }, { 240, 18 }, { 270, 2 },
};

static void w_noop(oe_ui_obj_t *o, int32_t v, void *u) { (void)o; (void)v; (void)u; }
static void w_load_done(oe_ui_obj_t *o, void *u) {
    (void)o; (void)u;
    lv_obj_add_flag(s_w_spin, LV_OBJ_FLAG_HIDDEN);
    s_w_step++;
    for (int i = 0; i < 3; i++) {
        if (i == s_w_step % 3) lv_led_on(s_w_led[i]);
        else                   lv_led_off(s_w_led[i]);
    }
    oe_ui_label_set_text_fmt(s_ui, s_w_status, "LOADED %d, IDLE", s_w_step);
}

static void w_load(void) {
    if (!s_ui || !s_w_spin || !lv_obj_has_flag(s_w_spin, LV_OBJ_FLAG_HIDDEN)) return;
    lv_obj_remove_flag(s_w_spin, LV_OBJ_FLAG_HIDDEN);
    oe_ui_label_set_text(s_ui, s_w_status, "LOADING...");
    oe_ui_anim_cfg_t c = {};
    c.exec_cb     = w_noop;
    c.start       = 0;
    c.end         = 1;
    c.duration_us = 2000000;
    c.done_cb     = w_load_done;
    oe_ui_anim_start_ex(s_ui, &c, s_cur_now_us);
}

static void on_btn_w_load(const oe_ui_event_t *ev) {
    if (ev->code != OE_UI_EV_CLICKED) return;
    play_ui_click(1250);
    w_load();
}

void demo_ui_kit_widgets_load(void) {
    if (!s_ui || !s_scroll || !s_w_card) return;
    float max_s = (float)(s_scroll->data.content_h - s_scroll->h);
    float want  = (float)(s_w_card->y - 8);
    s_scroll->data.scroll_y  = (want < max_s) ? want : (max_s > 0.0f ? max_s : 0.0f);
    s_scroll->data.scroll_vy = 0.0f;
    s_ui->layout_dirty = true;
    oe_ui_invalidate_all(s_ui);
    w_load();
}

static void build_widgets_card(void) {
    s_w_card = oe_ui_card_create(s_ui, s_scroll, 320, 214);
    if (!s_w_card) return;
    oe_ui_set_layout(s_ui, s_w_card, OE_UI_LAYOUT_FLEX_COL, OE_UI_ALIGN_CENTER, OE_UI_ALIGN_CENTER, 8);
    oe_ui_obj_t *title = oe_ui_label_create(s_ui, s_w_card, "SPINNER + LED + LINE");
    if (title) { oe_ui_set_size(s_ui, title, 290, 20); title->style.text_color = s_ui->theme.primary; }
    oe_ui_obj_t *row = oe_ui_card_create(s_ui, s_w_card, 292, 56);
    if (row) {
        row->style.has_bg = false;
        row->style.border_width = 0;
        oe_ui_set_padding(s_ui, row, 0, 0);
        oe_ui_set_layout(s_ui, row, OE_UI_LAYOUT_FLEX_ROW, OE_UI_ALIGN_SPACE_BETWEEN, OE_UI_ALIGN_CENTER, 6);
        s_w_spin = lv_spinner_create(row, 1000, 240);
        if (s_w_spin) {
            lv_obj_set_size(s_w_spin, 52, 52);
            lv_obj_add_flag(s_w_spin, LV_OBJ_FLAG_HIDDEN);
        }
        static const uint32_t k_cols[3] = { 0xEF4444, 0xF59E0B, 0x22C55E };
        for (int i = 0; i < 3; i++) {
            s_w_led[i] = lv_led_create(row);
            if (!s_w_led[i]) break;
            lv_obj_set_size(s_w_led[i], 34, 34);
            lv_led_set_color(s_w_led[i], lv_color_hex(k_cols[i]));
            if (i != 0) lv_led_off(s_w_led[i]);
        }
        oe_ui_obj_t *load = oe_ui_button_create(s_ui, row, "LOAD", 84, 40);
        if (load) oe_ui_set_event_cb(load, on_btn_w_load, NULL);
    }
    lv_obj_t *ln = lv_line_create(s_w_card);
    if (ln) {
        lv_line_set_points(ln, k_w_line, sizeof(k_w_line) / sizeof(k_w_line[0]));
        lv_obj_set_style_line_width(ln, 4, 0);
        lv_obj_set_style_line_color(ln, lv_color_hex(0x38BDF8), 0);
    }
    s_w_status = oe_ui_label_create(s_ui, s_w_card, "TAP LOAD");
    if (s_w_status) {
        oe_ui_set_size(s_ui, s_w_status, 290, 20);
        s_w_status->style.text_color = s_ui->theme.text_muted;
    }
}

// ---------------------------------------------------------------------------
// Card 10: IMAGES — LVGL Pro parity Phase 2 M2 (lv_image, lv_imagebutton)
// ---------------------------------------------------------------------------
// The assets (kit_images.c, tools/gen_demo_images.py) are LVGL 9 image-converter C arrays used
// unchanged. SPIN animates lv_image_set_rotation + scale with lv_anim (bilinear), the A8 bolt
// takes its colour from image_recolor, and the pill is a checkable lv_imagebutton whose state
// recolours the bolt. Serial 'x' scrolls here and presses SPIN.
extern "C" {
LV_IMAGE_DECLARE(kit_orb);
LV_IMAGE_DECLARE(kit_bolt);
LV_IMAGE_DECLARE(kit_pill_l);  LV_IMAGE_DECLARE(kit_pill_m);  LV_IMAGE_DECLARE(kit_pill_r);
LV_IMAGE_DECLARE(kit_pill_pl); LV_IMAGE_DECLARE(kit_pill_pm); LV_IMAGE_DECLARE(kit_pill_pr);
LV_IMAGE_DECLARE(kit_pill_cl); LV_IMAGE_DECLARE(kit_pill_cm); LV_IMAGE_DECLARE(kit_pill_cr);
}
static oe_ui_obj_t *s_i_card   = NULL;
static lv_obj_t    *s_i_spin   = NULL;
static lv_obj_t    *s_i_bolt   = NULL;
static oe_ui_obj_t *s_i_status = NULL;

static void i_set_rot(void *o, int32_t v) { lv_image_set_rotation((lv_obj_t *)o, v); }
static void i_set_scale(void *o, int32_t v) { lv_image_set_scale((lv_obj_t *)o, (uint32_t)v); }
static void i_spin_done(lv_anim_t *a) {
    (void)a;
    oe_ui_label_set_text(s_ui, s_i_status, "SPUN, IDLE");
}

static void i_spin(void) {
    if (!s_ui || !s_i_spin) return;
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, s_i_spin);
    lv_anim_set_exec_cb(&a, i_set_rot);
    lv_anim_set_values(&a, 0, 3600);
    lv_anim_set_duration(&a, 1400);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_in_out);
    lv_anim_set_completed_cb(&a, i_spin_done);
    lv_anim_start(&a);
    lv_anim_t z;
    lv_anim_init(&z);
    lv_anim_set_var(&z, s_i_spin);
    lv_anim_set_exec_cb(&z, i_set_scale);
    lv_anim_set_values(&z, 256, 352);
    lv_anim_set_duration(&z, 700);
    lv_anim_set_playback_duration(&z, 700);
    lv_anim_set_path_cb(&z, lv_anim_path_ease_out);
    lv_anim_start(&z);
    oe_ui_label_set_text(s_ui, s_i_status, "SPINNING...");
}

static void on_btn_i_spin(const oe_ui_event_t *ev) {
    if (ev->code != OE_UI_EV_CLICKED) return;
    play_ui_click(1350);
    i_spin();
}

static void on_i_pill(lv_event_t *e) {
    bool on = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
    lv_obj_set_style_image_recolor(s_i_bolt, on ? lv_color_hex(0xFACC15) : lv_color_hex(0x64748B), 0);
    oe_ui_label_set_text(s_ui, s_i_status, on ? "BOLT ON" : "BOLT OFF");
    play_ui_click(on ? 1500 : 900);
}

// Serial 'q' (main.cpp): time the image painter into a scratch PSRAM surface (not a UI frame)
void demo_ui_kit_images_bench(void) {
    if (!s_ui || !s_i_spin) return;
    oe_gfx_surface_t t = {};
    if (!oe_gfx_surface_alloc(&t)) return;
    struct { const char *name; int16_t rot; uint16_t scale; bool aa; } k[] = {
        { "plain 1x", 0, 256, true }, { "nearest 45deg 1.375x", 450, 352, false },
        { "bilinear 45deg 1.375x", 450, 352, true }, { "bilinear 0deg 1.375x", 0, 352, true },
    };
    oe_ui_obj_t saved = *s_i_spin;
    s_i_spin->abs_x = s_i_spin->abs_y = 187; // On-screen wherever the card is scrolled
    const oe_gfx_rect_t all = { 0, 0, (int16_t)(OE_DISP_W - 1), (int16_t)(OE_DISP_H - 1) };
    for (size_t i = 0; i < sizeof(k) / sizeof(k[0]); i++) {
        s_i_spin->data.img_rot = k[i].rot;
        s_i_spin->data.img_scale_x = s_i_spin->data.img_scale_y = k[i].scale;
        s_i_spin->data.img_antialias = k[i].aa;
        int64_t best = INT64_MAX;
        for (int rep = 0; rep < 5; rep++) {
            int64_t t0 = esp_timer_get_time();
            oe_ui_image_paint(&t, s_i_spin, &all);
            int64_t dt = esp_timer_get_time() - t0;
            if (dt < best) best = dt;
        }
        int side = (int)(64 * k[i].scale / 256);
        ESP_LOGI("ui_kit", "[IMG] %-22s %5d us  (%d px drawn, %d ns/px)", k[i].name, (int)best, side * side,
                 (int)(best * 1000 / (side * side)));
    }
    *s_i_spin = saved;
    oe_gfx_surface_free(&t);
}

void demo_ui_kit_images_spin(void) {
    if (!s_ui || !s_scroll || !s_i_card) return;
    float max_s = (float)(s_scroll->data.content_h - s_scroll->h);
    float want  = (float)(s_i_card->y - 8);
    s_scroll->data.scroll_y  = (want < max_s) ? want : (max_s > 0.0f ? max_s : 0.0f);
    s_scroll->data.scroll_vy = 0.0f;
    s_ui->layout_dirty = true;
    oe_ui_invalidate_all(s_ui);
    i_spin();
}

static void build_images_card(void) {
    s_i_card = oe_ui_card_create(s_ui, s_scroll, 320, 232);
    if (!s_i_card) return;
    oe_ui_set_layout(s_ui, s_i_card, OE_UI_LAYOUT_FLEX_COL, OE_UI_ALIGN_CENTER, OE_UI_ALIGN_CENTER, 8);
    oe_ui_obj_t *title = oe_ui_label_create(s_ui, s_i_card, "IMAGE + IMAGEBUTTON");
    if (title) { oe_ui_set_size(s_ui, title, 290, 20); title->style.text_color = s_ui->theme.primary; }
    oe_ui_obj_t *row = oe_ui_card_create(s_ui, s_i_card, 292, 92);
    if (row) {
        row->style.has_bg = false;
        row->style.border_width = 0;
        oe_ui_set_padding(s_ui, row, 0, 0);
        oe_ui_set_layout(s_ui, row, OE_UI_LAYOUT_FLEX_ROW, OE_UI_ALIGN_SPACE_BETWEEN, OE_UI_ALIGN_CENTER, 6);
        lv_obj_t *still = lv_image_create(row);
        if (still) lv_image_set_src(still, &kit_orb);
        s_i_spin = lv_image_create(row);
        if (s_i_spin) {
            lv_image_set_src(s_i_spin, &kit_orb);
            lv_obj_set_size(s_i_spin, 92, 92); // Room for the 1.375x zoom while it turns
        }
        s_i_bolt = lv_image_create(row);
        if (s_i_bolt) lv_obj_set_style_image_recolor(s_i_bolt, lv_color_hex(0x64748B), 0);
        if (s_i_bolt) lv_image_set_src(s_i_bolt, &kit_bolt);
        oe_ui_obj_t *spin = oe_ui_button_create(s_ui, row, "SPIN", 70, 40);
        if (spin) oe_ui_set_event_cb(spin, on_btn_i_spin, NULL);
    }
    lv_obj_t *pill = lv_imagebutton_create(s_i_card);
    if (pill) {
        lv_imagebutton_set_src(pill, LV_IMAGEBUTTON_STATE_RELEASED, &kit_pill_l, &kit_pill_m, &kit_pill_r);
        lv_imagebutton_set_src(pill, LV_IMAGEBUTTON_STATE_PRESSED, &kit_pill_pl, &kit_pill_pm, &kit_pill_pr);
        lv_imagebutton_set_src(pill, LV_IMAGEBUTTON_STATE_CHECKED_RELEASED, &kit_pill_cl, &kit_pill_cm, &kit_pill_cr);
        lv_obj_set_width(pill, 200);
        lv_obj_add_flag(pill, LV_OBJ_FLAG_CHECKABLE);
        lv_obj_add_event_cb(pill, on_i_pill, LV_EVENT_VALUE_CHANGED, NULL);
    }
    s_i_status = oe_ui_label_create(s_ui, s_i_card, "TAP SPIN OR THE PILL");
    if (s_i_status) {
        oe_ui_set_size(s_ui, s_i_status, 290, 20);
        s_i_status->style.text_color = s_ui->theme.text_muted;
    }
}

// ---------------------------------------------------------------------------
// Card 11: SCALE — LVGL Pro parity Phase 2 M3 (lv_scale + sections + needle)
// ---------------------------------------------------------------------------
// A round LVGL 9 gauge with green / amber / red sections and a line needle, and a linear scale.
// SWEEP (or serial 'y', which also scrolls here) runs the needle 0 -> 100 -> 0 with lv_anim;
// each step repaints only the slice the needle swept, then the kit idles at 0 frames.
static oe_ui_obj_t *s_s_card  = NULL;
static lv_obj_t    *s_s_gauge = NULL;
static lv_obj_t    *s_s_needle = NULL;
static oe_ui_obj_t *s_s_status = NULL;
static lv_style_t   s_s_green, s_s_amber, s_s_red, s_s_green_m, s_s_amber_m, s_s_red_m;

static void s_set_needle(void *obj, int32_t v) {
    (void)obj;
    lv_scale_set_line_needle_value(s_s_gauge, s_s_needle, 62, v);
    oe_ui_label_set_text_fmt(s_ui, s_s_status, "VALUE %ld", (long)v);
}
static void s_sweep_done(lv_anim_t *a) {
    (void)a;
    oe_ui_label_set_text(s_ui, s_s_status, "SWEPT, IDLE");
}
static void s_sweep(void) {
    if (!s_ui || !s_s_gauge || !s_s_needle) return;
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, s_s_needle);
    lv_anim_set_exec_cb(&a, s_set_needle);
    lv_anim_set_values(&a, 0, 100);
    lv_anim_set_duration(&a, 1200);
    lv_anim_set_playback_duration(&a, 1200);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_in_out);
    lv_anim_set_completed_cb(&a, s_sweep_done);
    lv_anim_start(&a);
}
static void on_btn_s_sweep(const oe_ui_event_t *ev) {
    if (ev->code != OE_UI_EV_CLICKED) return;
    play_ui_click(1200);
    s_sweep();
}
void demo_ui_kit_scale_sweep(void) {
    if (!s_ui || !s_scroll || !s_s_card) return;
    float max_s = (float)(s_scroll->data.content_h - s_scroll->h);
    float want  = (float)(s_s_card->y - 8);
    s_scroll->data.scroll_y  = (want < max_s) ? want : (max_s > 0.0f ? max_s : 0.0f);
    s_scroll->data.scroll_vy = 0.0f;
    s_ui->layout_dirty = true;
    oe_ui_invalidate_all(s_ui);
    s_sweep();
}

static void s_section(lv_obj_t *g, int32_t lo, int32_t hi, lv_style_t *ticks, lv_style_t *main, uint32_t rgb) {
    lv_style_init(ticks);
    lv_style_set_line_color(ticks, lv_color_hex(rgb));
    lv_style_set_text_color(ticks, lv_color_hex(rgb));
    lv_style_init(main);
    lv_style_set_arc_color(main, lv_color_hex(rgb));
    lv_style_set_arc_width(main, 5);
    lv_scale_section_t *sec = lv_scale_add_section(g);
    if (!sec) return;
    lv_scale_set_section_range(g, sec, lo, hi);
    lv_scale_section_set_style(sec, LV_PART_INDICATOR, ticks);
    lv_scale_section_set_style(sec, LV_PART_ITEMS, ticks);
    lv_scale_section_set_style(sec, LV_PART_MAIN, main);
}

static void build_scale_card(void) {
    s_s_card = oe_ui_card_create(s_ui, s_scroll, 320, 286);
    if (!s_s_card) return;
    oe_ui_set_layout(s_ui, s_s_card, OE_UI_LAYOUT_FLEX_COL, OE_UI_ALIGN_CENTER, OE_UI_ALIGN_CENTER, 6);
    oe_ui_obj_t *title = oe_ui_label_create(s_ui, s_s_card, "SCALE + NEEDLE");
    if (title) { oe_ui_set_size(s_ui, title, 290, 20); title->style.text_color = s_ui->theme.primary; }
    s_s_gauge = lv_scale_create(s_s_card);
    if (s_s_gauge) {
        lv_obj_set_size(s_s_gauge, 160, 160);
        lv_scale_set_mode(s_s_gauge, LV_SCALE_MODE_ROUND_INNER);
        lv_scale_set_total_tick_count(s_s_gauge, 21);
        lv_scale_set_major_tick_every(s_s_gauge, 5);
        lv_scale_set_label_show(s_s_gauge, true);
        lv_obj_set_style_length(s_s_gauge, 10, LV_PART_INDICATOR);
        lv_obj_set_style_length(s_s_gauge, 5, LV_PART_ITEMS);
        lv_obj_set_style_arc_width(s_s_gauge, 3, LV_PART_MAIN);
        s_section(s_s_gauge, 0, 60, &s_s_green, &s_s_green_m, 0x22C55E);
        s_section(s_s_gauge, 60, 85, &s_s_amber, &s_s_amber_m, 0xF59E0B);
        s_section(s_s_gauge, 85, 100, &s_s_red, &s_s_red_m, 0xEF4444);
        s_s_needle = lv_line_create(s_s_gauge);
        if (s_s_needle) {
            lv_obj_set_style_line_width(s_s_needle, 4, 0);
            lv_obj_set_style_line_color(s_s_needle, lv_color_hex(0x38BDF8), 0);
            lv_scale_set_line_needle_value(s_s_gauge, s_s_needle, 62, 0); // Points are scale-relative
        }
    }
    oe_ui_obj_t *row = oe_ui_card_create(s_ui, s_s_card, 292, 46);
    if (row) {
        row->style.has_bg = false;
        row->style.border_width = 0;
        oe_ui_set_padding(s_ui, row, 0, 0);
        oe_ui_set_layout(s_ui, row, OE_UI_LAYOUT_FLEX_ROW, OE_UI_ALIGN_SPACE_BETWEEN, OE_UI_ALIGN_CENTER, 6);
        lv_obj_t *lin = lv_scale_create(row);
        if (lin) {
            lv_obj_set_size(lin, 180, 36);
            lv_scale_set_label_show(lin, true);
            lv_scale_set_total_tick_count(lin, 11);
            lv_scale_set_major_tick_every(lin, 5);
        }
        oe_ui_obj_t *sweep = oe_ui_button_create(s_ui, row, "SWEEP", 84, 40);
        if (sweep) oe_ui_set_event_cb(sweep, on_btn_s_sweep, NULL);
    }
    s_s_status = oe_ui_label_create(s_ui, s_s_card, "TAP SWEEP");
    if (s_s_status) {
        oe_ui_set_size(s_ui, s_s_status, 290, 20);
        s_s_status->style.text_color = s_ui->theme.text_muted;
    }
}

static void ui_kit_build(void) {
    if (s_ui_built) return;
    s_ui = (oe_ui_ctx_t *)heap_caps_calloc(1, sizeof(oe_ui_ctx_t), MALLOC_CAP_SPIRAM);
    if (!s_ui) return;
    s_ui_built = true;

    oe_ui_ctx_init(s_ui, OE_DISP_W, OE_DISP_H);
    oe_lvgl_bind_ctx(s_ui); // Subjects/binders ride the ctx frame, delete and value hooks
    // Dither is off by default (as in oe_ui); the switch, style dropdown and BOOT button turn it on
    oe_ui_set_global_dither(s_ui, OE_UI_DITHER_NONE);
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

    s_sw_dither = oe_ui_switch_create(s_ui, row_dith, false);
    oe_ui_set_event_cb(s_sw_dither, on_switch_dither, NULL);

    s_dd_style = oe_ui_dropdown_create(s_ui, s_card1, 292, 38,
                                       "BAYER GRADIENT\nBAYER HALFTONE\nSOLID SMOOTH\nHIGH CONTRAST");
    oe_ui_dropdown_set_selected(s_ui, s_dd_style, 2); // SOLID SMOOTH: matches the dither-off default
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

    // --- Card 8: Gradients + style transitions (Phase 1 M5) ---
    build_grad_card();

    // --- Card 9: Spinner, LED, line (Phase 2 M1) ---
    build_widgets_card();

    // --- Card 10: Images + image button (Phase 2 M2) ---
    build_images_card();

    // --- Card 11: Scale + needle (Phase 2 M3) ---
    build_scale_card();

    // --- Card 12: Roller (Phase 2 M4) ---
    build_roller_card();

    // --- Card 13: List, menu, msgbox (Phase 2 M5) ---
    build_composites_card();

    // --- Card 14: Tabview, tileview (Phase 2 M6) ---
    build_tabs_card();

    // --- Card 15: Button matrix, spinbox, table (Phase 2 M7) ---
    build_grid_card();

    // --- Second screen for animated screen loads (Phase 1 M6) ---
    build_detail_screen();

    // --- Floating Toast, Modal & Built-in QWERTY Keyboard Overlays ---
    s_toast = oe_ui_toast_create(s_ui, s_scr);

    s_modal = oe_ui_modal_create(s_ui, s_scr, "OE_UI MODAL", 276, 168);
    oe_ui_obj_t *m_msg = oe_ui_label_create(s_ui, s_modal, "TRAPS BACKGROUND HITS");
    if (m_msg) { // Pool exhausted (CONFIG_OE_UI_MAX_OBJECTS): skip, never crash
        oe_ui_set_size(s_ui, m_msg, 240, 24);
        m_msg->style.text_color = s_ui->theme.text_muted;
    }
    oe_ui_obj_t *m_ok = oe_ui_button_create(s_ui, s_modal, "DISMISS", 136, 42);
    if (m_ok) {
        m_ok->style.bg_color = s_ui->theme.success;
        oe_ui_set_event_cb(m_ok, on_btn_close_modal, NULL);
    }

    s_kb = oe_ui_keyboard_create(s_ui, s_scr);
    tr_set(0); // After the keyboard exists, so it follows the language too

    oe_ui_screen_load(s_ui, s_scr);
    int used = 0;
    for (int i = 0; i < OE_UI_MAX_OBJECTS; i++) used += s_ui->pool[i].in_use ? 1 : 0;
    ESP_LOGI("ui_kit", "object pool: %d / %d in use", used, OE_UI_MAX_OBJECTS);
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
    demo_draw_chrome(s, &g_demo_ui_kit, sys->demo_index, sys->demo_count, "26 PRIMITIVES + DITHER");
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

    // Phase 1 M6: an animated screen load owns the frame (a prep band or one composite push)
    if (oe_ui_screen_trans_busy(s_ui)) {
        uint8_t st0 = s_ui->scr_trans.state;
        int64_t t0  = esp_timer_get_time();
        oe_ui_scr_step_t st = oe_ui_screen_trans_step(s_ui, s, s_scr_back.px ? &s_scr_back : NULL, sys->now_us);
        int64_t dt = esp_timer_get_time() - t0;
        if (st != OE_UI_SCR_STEP_IDLE) {
            if (st0 == OE_UI_SCR_RUN) {
                s_scr_run_n++;
                s_scr_run_sum += dt;
                if (dt > s_scr_run_max) s_scr_run_max = dt;
            } else {
                s_scr_prep_n++;
                if (dt > s_scr_prep_max) s_scr_prep_max = dt;
            }
            if (st == OE_UI_SCR_STEP_DONE) {
                const int i = (s_scr_step - 1 + SCR_SEQ_N) % SCR_SEQ_N;
                ESP_LOGI("ui_kit", "[SCR] %-11s prep %d frames max %.2f ms | run %d frames avg %.2f max %.2f ms",
                         k_scr_seq[i].name, s_scr_prep_n, s_scr_prep_max / 1000.0f, s_scr_run_n,
                         s_scr_run_n ? (s_scr_run_sum / s_scr_run_n) / 1000.0f : 0.0f, s_scr_run_max / 1000.0f);
                oe_ui_invalidate_all(s_ui); // Can't swap main's surface: repaint the front in bands
            }
            return true;
        }
    }

    const oe_touch_sample_t *eff_tp = touch_for_demo ? tp : NULL;
    // M6: time the tileview swipe composite frames (SM-17) and log each swipe
    static int s_sw_n = 0, s_sw_prep = 0;
    static int64_t s_sw_sum = 0, s_sw_max = 0, s_sw_prep_max = 0;
    const uint8_t sw0 = s_ui->swipe.phase;
    const int64_t t_sw = esp_timer_get_time();
    bool drew = oe_ui_step_and_render(s_ui, s, eff_tp, sys->now_us, sys->dt_s);
    if (sw0 != OE_UI_SWIPE_NONE) {
        const int64_t dt = esp_timer_get_time() - t_sw;
        if (sw0 == OE_UI_SWIPE_RUN || sw0 == OE_UI_SWIPE_DONE) {
            s_sw_n++;
            s_sw_sum += dt;
            if (dt > s_sw_max) s_sw_max = dt;
        } else if (sw0 == OE_UI_SWIPE_PREP) {
            s_sw_prep++;
            if (dt > s_sw_prep_max) s_sw_prep_max = dt;
        }
        if (s_ui->swipe.phase == OE_UI_SWIPE_NONE) {
            ESP_LOGI("ui_kit", "[TILE] swipe: prep %d frames max %.2f ms | composite %d frames avg %.2f max %.2f ms",
                     s_sw_prep, s_sw_prep_max / 1000.0f, s_sw_n, s_sw_n ? (s_sw_sum / s_sw_n) / 1000.0f : 0.0f,
                     s_sw_max / 1000.0f);
            s_sw_n = s_sw_prep = 0;
            s_sw_sum = s_sw_max = s_sw_prep_max = 0;
        }
    }
    // A swipe / wake capture needs the whole frame now, not the next band (prep is unbudgeted)
    if (oe_co5300_stream_capture_armed() && oe_ui_render_pending(s_ui)) {
        oe_ui_render_complete(s_ui, s);
        drew = true;
    }

    // Restore header/footer chrome inside every freshly repainted region that overlaps it.
    // Full repaints arrive as horizontal bands over several frames (oe_ui_render_budgeted),
    // so this runs per region, clipped, instead of once per full frame.
    if (drew && s_ui->active_keyboard == NULL && s_ui->active_screen != s_tiles) { // TILES is full screen
        for (int i = 0; i < s->dirty.count || (s->dirty.full && i == 0); i++) {
            oe_gfx_rect_t r = s->dirty.full
                ? oe_gfx_rect_t{ 0, 0, (int16_t)(OE_DISP_W - 1), (int16_t)(OE_DISP_H - 1) }
                : s->dirty.rects[i];
            if (r.y0 < 64 || r.y1 > 416) {
                demo_draw_chrome_clipped(s, &g_demo_ui_kit, sys->demo_index, sys->demo_count,
                                         "26 PRIMITIVES + DITHER", &r);
            }
        }
    }
    return drew;
}

static void ui_kit_on_exit(void) {
    if (!s_ui || !oe_ui_screen_trans_busy(s_ui)) return;
    oe_ui_obj_t *target = (s_ui->scr_trans.has_pend && s_ui->scr_trans.pend && s_ui->scr_trans.pend->in_use)
                              ? s_ui->scr_trans.pend
                              : s_ui->scr_trans.to;
    memset(&s_ui->scr_trans, 0, sizeof(s_ui->scr_trans));
    if (target && target->in_use) {
        oe_ui_screen_load(s_ui, target);
    }
}

const oe_demo_t g_demo_ui_kit = {
    .id              = "oe-ui-kit",
    .title           = "OE_UI PRIMITIVES",
    .family          = "Bare-Metal LVGL-Alt",
    .hint            = "SCROLL / DROPDOWN / TYPE",
    .init            = ui_kit_init,
    .on_enter        = ui_kit_on_enter,
    .on_exit         = ui_kit_on_exit,
    .on_boot_btn     = ui_kit_on_boot,
    .step_and_render = ui_kit_step,
    .needs_imu       = false,
};
