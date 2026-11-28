// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Benchmark build "oe_native": the same 7 benchmark scenes written directly against the
// native oe_ui API (no oe_lvgl_compat, no LVGL headers) on the oe_* drivers.
#include "oe_ui.h"
#include "oe_ui_props.h"
#include "oe_co5300.h"
#include "oe_i2c_bus.h"
#include "oe_axp2101.h"
#include "oe_tca9554.h"

#include <stdio.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"

static SemaphoreHandle_t s_lock;
static oe_ui_ctx_t      *s_ui;
static oe_gfx_surface_t  s_front_buf, s_back_buf;
static oe_gfx_surface_t *s_front = &s_front_buf;
static oe_gfx_surface_t *s_back  = &s_back_buf;

// ---------------------------------------------------------------------------
// Stats (same counters & [BENCH] format as bench/common/bench_scenes.cpp)
// ---------------------------------------------------------------------------
static bool     s_rec = false;
static uint32_t s_frames, s_slow, s_max_us;
static uint64_t s_sum_us, s_px, s_handler_us, s_push_us, s_rects;
static uint32_t s_push_px;
static bool     s_pushed;

static void stats_reset(void) {
    s_rec = false;
    s_frames = s_slow = s_max_us = 0;
    s_sum_us = s_px = s_handler_us = s_push_us = s_rects = 0;
}

// Linker-wrapped panel pushes (see main/CMakeLists.txt)
extern "C" {
uint32_t __real_oe_co5300_push_rect(const uint16_t *, int, int, int, int);
uint32_t __real_oe_co5300_push_circle_full(const uint16_t *);
uint32_t __real_oe_co5300_push_circle_compose(const oe_co5300_layers_t *);
uint32_t __real_oe_co5300_push_circle_crossfade(const uint16_t *, const uint16_t *, uint32_t, uint32_t);
static int64_t s_t;
static uint32_t note(uint32_t px) {
    s_pushed = true;
    s_push_px += px;
    if (s_rec) {
        s_push_us += (uint32_t)(esp_timer_get_time() - s_t);
        s_rects += 1;
    }
    return px;
}
uint32_t __wrap_oe_co5300_push_rect(const uint16_t *fb, int x0, int y0, int x1, int y1) {
    s_t = esp_timer_get_time();
    return note(__real_oe_co5300_push_rect(fb, x0, y0, x1, y1));
}
uint32_t __wrap_oe_co5300_push_circle_full(const uint16_t *fb) {
    s_t = esp_timer_get_time();
    return note(__real_oe_co5300_push_circle_full(fb));
}
uint32_t __wrap_oe_co5300_push_circle_compose(const oe_co5300_layers_t *l) {
    s_t = esp_timer_get_time();
    return note(__real_oe_co5300_push_circle_compose(l));
}
uint32_t __wrap_oe_co5300_push_circle_crossfade(const uint16_t *a, const uint16_t *b, uint32_t al, uint32_t m) {
    s_t = esp_timer_get_time();
    return note(__real_oe_co5300_push_circle_crossfade(a, b, al, m));
}
}

static bool lock(void) { return xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE; }
static void unlock(void) { xSemaphoreGive(s_lock); }

// ---------------------------------------------------------------------------
// UI — identical geometry, colors, fonts and widgets as bench_scenes.cpp
// ---------------------------------------------------------------------------
static oe_ui_obj_t *s_main, *s_alt, *s_list;
static oe_ui_obj_t *s_counter, *s_slider, *s_arc, *s_bar, *s_list_body;

static oe_ui_obj_t *mk_label(oe_ui_obj_t *parent, const char *txt, const oe_bm_font_t *font, int x, int y) {
    oe_ui_obj_t *l = oe_ui_label_create(s_ui, parent, txt);
    oe_ui_prop_text_font(s_ui, l, font);
    oe_ui_prop_text_color(s_ui, l, OE_UI_PART_MAIN, oe_ui_hex(0xFFFFFF));
    oe_ui_set_pos(s_ui, l, (int16_t)x, (int16_t)y);
    return l;
}

static oe_ui_obj_t *mk_card(oe_ui_obj_t *parent, int x, int y, int w, int h, uint32_t color) {
    oe_ui_obj_t *c = oe_ui_card_create(s_ui, parent, (int16_t)w, (int16_t)h);
    oe_ui_set_pos(s_ui, c, (int16_t)x, (int16_t)y);
    oe_ui_prop_bg_color(s_ui, c, OE_UI_PART_MAIN, 0, oe_ui_hex(color));
    oe_ui_prop_bg_opa(s_ui, c, 255);
    oe_ui_prop_radius(s_ui, c, 16);
    oe_ui_prop_border_width(s_ui, c, 1);
    oe_ui_prop_border_color(s_ui, c, oe_ui_hex(0x334155));
    oe_ui_prop_pad_all(s_ui, c, 0);
    return c;
}

static oe_ui_obj_t *mk_screen(uint32_t bg) {
    oe_ui_obj_t *s = oe_ui_screen_create(s_ui);
    oe_ui_prop_bg_color(s_ui, s, OE_UI_PART_MAIN, 0, oe_ui_hex(bg));
    oe_ui_prop_bg_opa(s_ui, s, 255);
    return s;
}

static void mk_button(oe_ui_obj_t *parent, const char *txt, int x, int y) {
    oe_ui_obj_t *b = oe_ui_button_create(s_ui, parent, txt, 130, 48);
    oe_ui_set_pos(s_ui, b, (int16_t)x, (int16_t)y);
    oe_ui_prop_text_font(s_ui, b, &oe_font_ui_20);
}

static void build_ui(void) {
    // Main screen: a card with a title and a counter, slider, arc, bar and two buttons
    s_main = mk_screen(0x000000);
    oe_ui_obj_t *card = mk_card(s_main, 83, 40, 300, 110, 0x0F172A);
    mk_label(card, "UI BENCHMARK", &oe_font_ui_26, 20, 14);
    s_counter = mk_label(card, "FRAME 0", &oe_font_ui_20, 20, 62);

    s_arc = oe_ui_arc_create(s_ui, s_main, 150, 0, 100, 40);
    oe_ui_set_pos(s_ui, s_arc, 158, 160);

    s_slider = oe_ui_slider_create(s_ui, s_main, 300, 0, 100, 40);
    oe_ui_set_size(s_ui, s_slider, 300, 16);
    oe_ui_set_pos(s_ui, s_slider, 83, 330);

    s_bar = oe_ui_bar_create(s_ui, s_main, 300, 14, 0, 100, 40);
    oe_ui_set_pos(s_ui, s_bar, 83, 362);

    mk_button(s_main, "START", 95, 392);
    mk_button(s_main, "STOP", 241, 392);

    // Second screen for screen loads
    s_alt = mk_screen(0x1E3A8A);
    oe_ui_obj_t *c2 = mk_card(s_alt, 83, 120, 300, 226, 0x172554);
    mk_label(c2, "SECOND SCREEN", &oe_font_ui_26, 24, 24);
    mk_label(c2, "Loaded with an animation", &oe_font_ui_20, 24, 72);
    mk_button(s_alt, "BACK", 168, 370);

    // List screen: a tall body of 20 rows that the scroll scene moves
    s_list = mk_screen(0x000000);
    s_list_body = oe_ui_card_create(s_ui, s_list, 380, 20 * 76 + 40);
    oe_ui_set_pos(s_ui, s_list_body, 43, 0);
    oe_ui_prop_bg_opa(s_ui, s_list_body, 0);
    oe_ui_prop_border_width(s_ui, s_list_body, 0);
    oe_ui_prop_pad_all(s_ui, s_list_body, 0);
    for (int i = 0; i < 20; i++) {
        oe_ui_obj_t *row = mk_card(s_list_body, 0, 20 + i * 76, 380, 64, (i & 1) ? 0x111827 : 0x1F2937);
        char buf[24];
        snprintf(buf, sizeof(buf), "LIST ITEM %d", i + 1);
        mk_label(row, buf, &oe_font_ui_20, 24, 20);
    }

    oe_ui_screen_load(s_ui, s_main);
}

// ---------------------------------------------------------------------------
// Scenes
// ---------------------------------------------------------------------------
typedef void (*step_fn_t)(uint32_t n);

static uint32_t s_n = 0;
static bool     s_on_alt = false;
static int64_t  s_last_load_us = 0;

static void step_label(uint32_t n) {
    oe_ui_label_set_text_fmt(s_ui, s_counter, "FRAME %u", (unsigned)n);
}

static void step_widgets(uint32_t n) {
    int v = (int)(n % 100);
    if ((n / 100) & 1) v = 99 - v;
    oe_ui_slider_set_value(s_ui, s_slider, v);
    oe_ui_arc_set_value(s_ui, s_arc, v);
    oe_ui_bar_set_value(s_ui, s_bar, 99 - v, false);
}

static void step_full(uint32_t n) {
    uint32_t k = n % 64;
    oe_ui_prop_bg_color(s_ui, s_main, OE_UI_PART_MAIN, 0,
                        oe_ui_hex((k << 18) | ((63 - k) << 2) | (k << 10)));
}

static void step_scroll(uint32_t n) {
    const int range = 20 * 76 + 40 - 466;
    int p = (int)((n * 6) % (2 * range));
    if (p > range) p = 2 * range - p;
    oe_ui_prop_y(s_ui, s_list_body, -p);
}

static void load_every(oe_ui_scr_anim_t anim) {
    int64_t now = esp_timer_get_time();
    if (now - s_last_load_us < 600000) return; // 400 ms transition + 200 ms on the new screen
    s_last_load_us = now;
    s_on_alt = !s_on_alt;
    oe_ui_screen_load_anim(s_ui, s_on_alt ? s_alt : s_main, anim, 400, 0, false);
}

static void step_move(uint32_t) { load_every(OE_UI_SCR_ANIM_MOVE_LEFT); }
static void step_fade(uint32_t) { load_every(OE_UI_SCR_ANIM_FADE_IN); }

typedef struct {
    const char   *name;
    oe_ui_obj_t **screen;
    step_fn_t     step; // NULL = idle
} scene_t;

static const scene_t k_scenes[] = {
    { "idle",       &s_main, NULL },
    { "label",      &s_main, step_label },
    { "widgets",    &s_main, step_widgets },
    { "fullscreen", &s_main, step_full },
    { "scroll",     &s_list, step_scroll },
    { "move",       &s_main, step_move },
    { "fade",       &s_main, step_fade },
};
static const int SCENES = sizeof(k_scenes) / sizeof(k_scenes[0]);
static const scene_t *s_cur = NULL;

// ---------------------------------------------------------------------------
// Native UI loop (mirrors bench/oe's 60 Hz frame-start pacing without LVGL)
// ---------------------------------------------------------------------------
static void ui_task(void *) {
    const int64_t period_us = 16000;
    int64_t next = esp_timer_get_time();
    int64_t last_us = next;
    for (;;) {
        lock();
        s_pushed  = false;
        s_push_px = 0;
        int64_t t0 = esp_timer_get_time();
        float dt_s = (float)(t0 - last_us) * 1e-6f;
        if (dt_s <= 0.0f || dt_s > 0.1f) dt_s = 0.016f;
        last_us = t0;

        bool busy = false;
        oe_ui_scr_step_t st = oe_ui_screen_trans_step(s_ui, s_front, s_back, t0);
        if (st != OE_UI_SCR_STEP_IDLE) {
            if (st == OE_UI_SCR_STEP_DONE) {
                oe_gfx_surface_t *tmp = s_front;
                s_front = s_back;
                s_back  = tmp;
                oe_ui_set_back_surface(s_ui, s_back);
            }
            busy = true;
        } else {
            if (s_cur && s_cur->step) {
                s_cur->step(s_n++);
                busy = true;
            }
            busy = oe_ui_step_and_render(s_ui, s_front, NULL, t0, dt_s) || busy;
            if (oe_gfx_is_dirty(s_front)) {
                int rects = 0;
                oe_gfx_flush(s_front, &rects);
            }
            busy = busy || oe_ui_screen_trans_busy(s_ui);
        }

        uint32_t us = (uint32_t)(esp_timer_get_time() - t0);
        if (s_rec) {
            s_handler_us += us;
            if (s_pushed) {
                s_frames++;
                s_sum_us += us;
                s_px += s_push_px;
                if (us > s_max_us) s_max_us = us;
                if (us > 16000) s_slow++;
            }
        }
        unlock();

        next += period_us;
        int64_t now = esp_timer_get_time();
        if (!busy || next < now) next = now + (!busy ? period_us : 0);
        int64_t sl = next - now;
        vTaskDelay(sl >= 1000 ? pdMS_TO_TICKS(sl / 1000) : 1);
    }
}

static constexpr int SCENE_MS  = 5000;
static constexpr int SETTLE_MS = 700;

static void bench_task(void *) {
    vTaskDelay(pdMS_TO_TICKS(1500));
    printf("[BENCH_START] oe_native | ui=oe_ui (native, no compat) | driver=oe_co5300 80 MHz QSPI | free internal %u B, PSRAM %u B\n",
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    printf("[BENCH_HDR] stack | scene | frames | fps | avg_ms | max_ms | slow>16 | kpx/frame | cpu%% | push_ms | rects/frame\n");

    for (int i = 0; i < SCENES; i++) {
        const scene_t *sc = &k_scenes[i];
        lock();
        s_cur = NULL;
        if (s_ui->active_screen != *sc->screen) oe_ui_screen_load(s_ui, *sc->screen);
        s_on_alt = false;
        s_last_load_us = 0;
        unlock();
        vTaskDelay(pdMS_TO_TICKS(SETTLE_MS));

        stats_reset();
        lock();
        s_n = 0;
        s_cur = sc;
        s_rec = true;
        int64_t t0 = esp_timer_get_time();
        unlock();
        vTaskDelay(pdMS_TO_TICKS(SCENE_MS));
        lock();
        s_rec = false;
        int64_t dt = esp_timer_get_time() - t0;
        s_cur = NULL;
        unlock();

        uint32_t f = s_frames;
        double secs = (double)dt / 1e6;
        printf("[BENCH] oe_native | %s | %u | %.1f | %.2f | %.2f | %u | %.1f | %.1f | %.2f | %.1f\n",
               sc->name, (unsigned)f, f / secs, f ? (double)s_sum_us / f / 1000.0 : 0.0,
               s_max_us / 1000.0, (unsigned)s_slow, f ? (double)s_px / f / 1000.0 : 0.0,
               100.0 * (double)s_handler_us / (double)dt, f ? (double)s_push_us / f / 1000.0 : 0.0,
               f ? (double)s_rects / f : 0.0);
    }

    lock();
    if (s_ui->active_screen != s_main) oe_ui_screen_load(s_ui, s_main);
    unlock();
    printf("[BENCH_DONE] oe_native | free internal %u B (min %u B)\n",
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
           (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
    vTaskDelete(NULL);
}

extern "C" void app_main(void) {
    ESP_ERROR_CHECK(oe_i2c_bus_open(GPIO_NUM_15, GPIO_NUM_14));
    ESP_ERROR_CHECK(oe_axp2101_init(0x34));
    gpio_num_t lcd_rst = (oe_tca9554_init(0x20, 0x78) == ESP_OK) ? GPIO_NUM_39 : GPIO_NUM_1;
    ESP_ERROR_CHECK(oe_co5300_init(lcd_rst, 80));
    oe_co5300_set_brightness(200);
    if (!oe_gfx_surface_alloc(s_front) || !oe_gfx_surface_alloc(s_back)) abort();

    s_ui = (oe_ui_ctx_t *)heap_caps_calloc(1, sizeof(oe_ui_ctx_t), MALLOC_CAP_SPIRAM);
    if (!s_ui) abort();
    oe_ui_ctx_init(s_ui, OE_DISP_W, OE_DISP_H);
    oe_ui_set_back_surface(s_ui, s_back);

    s_lock = xSemaphoreCreateMutex();
    build_ui();
    xTaskCreatePinnedToCore(ui_task, "oe_ui", 8192, NULL, 5, NULL, 1);
    xTaskCreatePinnedToCore(bench_task, "bench", 6144, NULL, 4, NULL, 0);
}
