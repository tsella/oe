// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Shared benchmark scenes, written once against the LVGL v8 API. Compiles unchanged with
// LVGL 8.4 and with oe_lvgl_compat. Every per-frame change is driven by one lv_anim "ticker"
// (values 0..1000 over 1 s, repeating), so all three stacks advance at their own frame rate
// with the same code path.
#include "bench.h"
#include "lvgl.h"

#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"

// ---------------------------------------------------------------------------
// Stats
// ---------------------------------------------------------------------------
// Written by the LVGL task, read by the runner after taking the port lock (a full barrier)
static bool     s_rec = false;
static uint32_t s_frames, s_slow, s_max_us;
static uint64_t s_sum_us, s_px, s_handler_us, s_push_us, s_rects;

extern "C" void bench_frame(uint32_t us, uint32_t px) {
    if (!s_rec) return;
    s_frames++;
    s_sum_us += us;
    s_px += px;
    if (us > s_max_us) s_max_us = us;
    if (us > 16000) s_slow++;
}

extern "C" void bench_push_time(uint32_t us) {
    if (s_rec) s_push_us += us;
}

extern "C" void bench_push_rects(uint32_t n) {
    if (s_rec) s_rects += n;
}

extern "C" void bench_handler_time(uint32_t us) {
    if (s_rec) s_handler_us += us;
}

static void stats_reset(void) {
    s_rec = false;
    s_frames = s_slow = s_max_us = 0;
    s_sum_us = s_px = s_handler_us = s_push_us = s_rects = 0;
}

// ---------------------------------------------------------------------------
// UI
// ---------------------------------------------------------------------------
static lv_obj_t *s_main, *s_alt, *s_list;
static lv_obj_t *s_counter, *s_slider, *s_arc, *s_bar, *s_list_body;

static lv_obj_t *mk_label(lv_obj_t *parent, const char *txt, const lv_font_t *font, int x, int y) {
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_pos(l, x, y);
    return l;
}

static lv_obj_t *mk_card(lv_obj_t *parent, int x, int y, int w, int h, uint32_t color) {
    lv_obj_t *c = lv_obj_create(parent);
    lv_obj_set_pos(c, x, y);
    lv_obj_set_size(c, w, h);
    lv_obj_set_style_bg_color(c, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(c, 16, 0);
    lv_obj_set_style_border_width(c, 1, 0);
    lv_obj_set_style_border_color(c, lv_color_hex(0x334155), 0);
    lv_obj_set_style_pad_all(c, 0, 0);
    lv_obj_clear_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    return c;
}

static lv_obj_t *mk_screen(uint32_t bg) {
    lv_obj_t *s = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(s, lv_color_hex(bg), 0);
    lv_obj_set_style_bg_opa(s, LV_OPA_COVER, 0);
    lv_obj_clear_flag(s, LV_OBJ_FLAG_SCROLLABLE);
    return s;
}

static void mk_button(lv_obj_t *parent, const char *txt, int x, int y) {
    lv_obj_t *b = lv_btn_create(parent);
    lv_obj_set_pos(b, x, y);
    lv_obj_set_size(b, 130, 48);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_font(l, &lv_font_montserrat_20, 0);
    lv_obj_center(l);
}

extern "C" void bench_build_ui(void) {
    // Main screen: a card with a title and a counter, slider, arc, bar and two buttons
    s_main = mk_screen(0x000000);
    lv_obj_t *card = mk_card(s_main, 83, 40, 300, 110, 0x0F172A);
    mk_label(card, "UI BENCHMARK", &lv_font_montserrat_24, 20, 14);
    s_counter = mk_label(card, "FRAME 0", &lv_font_montserrat_20, 20, 62);

    s_arc = lv_arc_create(s_main);
    lv_obj_set_size(s_arc, 150, 150);
    lv_obj_set_pos(s_arc, 158, 160);
    lv_arc_set_range(s_arc, 0, 100);
    lv_arc_set_value(s_arc, 40);

    s_slider = lv_slider_create(s_main);
    lv_obj_set_size(s_slider, 300, 16);
    lv_obj_set_pos(s_slider, 83, 330);
    lv_slider_set_value(s_slider, 40, LV_ANIM_OFF);

    s_bar = lv_bar_create(s_main);
    lv_obj_set_size(s_bar, 300, 14);
    lv_obj_set_pos(s_bar, 83, 362);
    lv_bar_set_value(s_bar, 40, LV_ANIM_OFF);

    mk_button(s_main, "START", 95, 392);
    mk_button(s_main, "STOP", 241, 392);

    // Second screen for screen loads
    s_alt = mk_screen(0x1E3A8A);
    lv_obj_t *c2 = mk_card(s_alt, 83, 120, 300, 226, 0x172554);
    mk_label(c2, "SECOND SCREEN", &lv_font_montserrat_24, 24, 24);
    mk_label(c2, "Loaded with an animation", &lv_font_montserrat_20, 24, 72);
    mk_button(s_alt, "BACK", 168, 370);

    // List screen: a tall body of 20 rows that the scroll scene moves
    s_list = mk_screen(0x000000);
    s_list_body = lv_obj_create(s_list);
    lv_obj_set_pos(s_list_body, 43, 0);
    lv_obj_set_size(s_list_body, 380, 20 * 76 + 40);
    lv_obj_set_style_bg_opa(s_list_body, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_list_body, 0, 0);
    lv_obj_set_style_pad_all(s_list_body, 0, 0);
    lv_obj_clear_flag(s_list_body, LV_OBJ_FLAG_SCROLLABLE);
    for (int i = 0; i < 20; i++) {
        lv_obj_t *row = mk_card(s_list_body, 0, 20 + i * 76, 380, 64, (i & 1) ? 0x111827 : 0x1F2937);
        char buf[24];
        snprintf(buf, sizeof(buf), "LIST ITEM %d", i + 1);
        mk_label(row, buf, &lv_font_montserrat_20, 24, 20);
    }

    lv_scr_load(s_main);
}

// ---------------------------------------------------------------------------
// Scenes
// ---------------------------------------------------------------------------
typedef void (*step_fn_t)(uint32_t n);

static uint32_t s_n = 0;    // Ticker calls in this scene
static bool     s_on_alt = false;
static int64_t  s_last_load_us = 0;

static void step_label(uint32_t n) { lv_label_set_text_fmt(s_counter, "FRAME %u", (unsigned)n); }

static void step_widgets(uint32_t n) {
    int v = (int)(n % 100);
    if ((n / 100) & 1) v = 99 - v; // Triangle wave
    lv_slider_set_value(s_slider, v, LV_ANIM_OFF);
    lv_arc_set_value(s_arc, v);
    lv_bar_set_value(s_bar, 99 - v, LV_ANIM_OFF);
}

static void step_full(uint32_t n) {
    uint32_t k = n % 64;
    lv_obj_set_style_bg_color(s_main, lv_color_hex((k << 18) | ((63 - k) << 2) | (k << 10)), 0);
}

static void step_scroll(uint32_t n) {
    const int range = 20 * 76 + 40 - 466;
    int p = (int)((n * 6) % (2 * range));
    if (p > range) p = 2 * range - p;
    lv_obj_set_y(s_list_body, -p);
}

static void load_every(lv_scr_load_anim_t anim) {
    int64_t now = esp_timer_get_time();
    if (now - s_last_load_us < 600000) return; // 400 ms transition + 200 ms on the new screen
    s_last_load_us = now;
    s_on_alt = !s_on_alt;
    lv_scr_load_anim(s_on_alt ? s_alt : s_main, anim, 400, 0, false);
}
static void step_move(uint32_t) { load_every(LV_SCR_LOAD_ANIM_MOVE_LEFT); }
static void step_fade(uint32_t) { load_every(LV_SCR_LOAD_ANIM_FADE_ON); }

typedef struct {
    const char *name;
    const char *what;
    lv_obj_t  **screen;
    step_fn_t   step; // NULL = idle (no ticker)
} scene_t;

static const scene_t k_scenes[] = {
    { "idle",       "static screen, nothing changes",              &s_main, NULL },
    { "label",      "one label's text every frame",                &s_main, step_label },
    { "widgets",    "slider + arc + bar values every frame",       &s_main, step_widgets },
    { "fullscreen", "screen bg colour every frame (full redraw)",  &s_main, step_full },
    { "scroll",     "20-row list moved 6 px per frame",            &s_list, step_scroll },
    { "move",       "lv_scr_load_anim MOVE_LEFT 400 ms, repeated", &s_main, step_move },
    { "fade",       "lv_scr_load_anim FADE_ON 400 ms, repeated",   &s_main, step_fade },
};
static const int SCENES = sizeof(k_scenes) / sizeof(k_scenes[0]);
static const scene_t *s_cur = NULL;
static int s_ticker_var = 0;

static void ticker_exec(void *var, int32_t v) {
    (void)var;
    (void)v;
    if (s_cur && s_cur->step) s_cur->step(s_n++);
}

static void ticker_start(void) {
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, &s_ticker_var);
    lv_anim_set_exec_cb(&a, ticker_exec);
    lv_anim_set_values(&a, 0, 1000);
    lv_anim_set_time(&a, 1000);
    lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
    lv_anim_start(&a);
}

static void ticker_stop(void) { lv_anim_del(&s_ticker_var, ticker_exec); }

static constexpr int SCENE_MS  = 5000;
static constexpr int SETTLE_MS = 700;

extern "C" void bench_run(const bench_port_t *port) {
    printf("[BENCH_START] %s | ui=%s | driver=%s | free internal %u B, PSRAM %u B\n", port->name,
           port->ui, port->driver, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    printf("[BENCH_HDR] stack | scene | frames | fps | avg_ms | max_ms | slow>16 | kpx/frame | cpu%% | push_ms | rects/frame\n");
    for (int i = 0; i < SCENES; i++) {
        const scene_t *sc = &k_scenes[i];
        port->lock();
        ticker_stop();
        s_cur = NULL;
        if (lv_scr_act() != *sc->screen) lv_scr_load(*sc->screen);
        s_on_alt = false;
        s_last_load_us = 0;
        port->unlock();
        vTaskDelay(pdMS_TO_TICKS(SETTLE_MS)); // Let the screen switch fully paint

        stats_reset();
        port->lock();
        s_n = 0;
        s_cur = sc;
        if (sc->step) ticker_start();
        s_rec = true;
        int64_t t0 = esp_timer_get_time();
        port->unlock();
        vTaskDelay(pdMS_TO_TICKS(SCENE_MS));
        port->lock();
        s_rec = false;
        int64_t dt = esp_timer_get_time() - t0;
        ticker_stop();
        s_cur = NULL;
        port->unlock();

        uint32_t f = s_frames;
        double   secs = (double)dt / 1e6;
        printf("[BENCH] %s | %s | %u | %.1f | %.2f | %.2f | %u | %.1f | %.1f | %.2f | %.1f\n", port->name, sc->name,
               (unsigned)f, f / secs, f ? (double)s_sum_us / f / 1000.0 : 0.0, s_max_us / 1000.0,
               (unsigned)s_slow, f ? (double)s_px / f / 1000.0 : 0.0,
               100.0 * (double)s_handler_us / (double)dt, f ? (double)s_push_us / f / 1000.0 : 0.0,
               f ? (double)s_rects / f : 0.0);
    }
    // Return to the main screen if a load left us elsewhere
    port->lock();
    if (lv_scr_act() != s_main) lv_scr_load(s_main);
    port->unlock();
    printf("[BENCH_DONE] %s | free internal %u B (min %u B)\n", port->name,
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
           (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
}
