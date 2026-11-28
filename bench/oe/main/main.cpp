// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Benchmark build "oe": the shared LVGL scenes through oe_lvgl_compat + oe_ui on the oe_* drivers.
#include "bench.h"
#include "lvgl.h"
#include "oe_ui.h"
#include "oe_co5300.h"
#include "oe_i2c_bus.h"
#include "oe_axp2101.h"
#include "oe_tca9554.h"

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"

static SemaphoreHandle_t s_lock;
static oe_gfx_surface_t  s_front, s_back;
static uint32_t          s_push_px;
static bool              s_pushed;

// Linker-wrapped panel pushes (see main/CMakeLists.txt)
extern "C" {
uint32_t __real_oe_co5300_push_rect(const uint16_t *, int, int, int, int);
uint32_t __real_oe_co5300_push_circle_full(const uint16_t *);
uint32_t __real_oe_co5300_push_circle_compose(const oe_co5300_layers_t *);
uint32_t __real_oe_co5300_push_circle_crossfade(const uint16_t *, const uint16_t *, uint32_t, uint32_t);
static int64_t s_t;
static uint32_t note(uint32_t px) {
    s_pushed = true; s_push_px += px;
    bench_push_time((uint32_t)(esp_timer_get_time() - s_t)); bench_push_rects(1);
    return px;
}
uint32_t __wrap_oe_co5300_push_rect(const uint16_t *fb, int x0, int y0, int x1, int y1) {
    s_t = esp_timer_get_time();
    return note(__real_oe_co5300_push_rect(fb, x0, y0, x1, y1));
}
uint32_t __wrap_oe_co5300_push_circle_full(const uint16_t *fb) { s_t = esp_timer_get_time(); return note(__real_oe_co5300_push_circle_full(fb)); }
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
static uint32_t ms_clock(void) { return (uint32_t)(esp_timer_get_time() / 1000); }

static void lvgl_task(void *) {
    const int64_t period_us = 16000;
    int64_t next = esp_timer_get_time();
    for (;;) {
        lock();
        s_pushed  = false;
        s_push_px = 0;
        int64_t t0 = esp_timer_get_time();
        uint32_t wait = lv_timer_handler(); // Render + flush; pushes are synchronous (DMA done on return)
        uint32_t us = (uint32_t)(esp_timer_get_time() - t0);
        bench_handler_time(us);
        if (s_pushed) bench_frame(us, s_push_px);
        unlock();
        // Frame-start pacing at 60 Hz while busy; idle sleeps a whole period (no input in the bench)
        next += period_us;
        int64_t now = esp_timer_get_time();
        if (wait == LV_NO_TIMER_READY || next < now) next = now + (wait == LV_NO_TIMER_READY ? period_us : 0);
        int64_t sl = next - now;
        vTaskDelay(sl >= 1000 ? pdMS_TO_TICKS(sl / 1000) : 1);
    }
}

static void bench_task(void *) {
    static const bench_port_t port = { "oe", "oe_lvgl_compat + oe_ui", "oe_co5300 80 MHz QSPI", lock, unlock };
    vTaskDelay(pdMS_TO_TICKS(1500));
    bench_run(&port);
    vTaskDelete(NULL);
}

extern "C" void app_main(void) {
    ESP_ERROR_CHECK(oe_i2c_bus_open(GPIO_NUM_15, GPIO_NUM_14));
    ESP_ERROR_CHECK(oe_axp2101_init(0x34));
    gpio_num_t lcd_rst = (oe_tca9554_init(0x20, 0x78) == ESP_OK) ? GPIO_NUM_39 : GPIO_NUM_1;
    ESP_ERROR_CHECK(oe_co5300_init(lcd_rst, 80));
    oe_co5300_set_brightness(200);
    if (!oe_gfx_surface_alloc(&s_front) || !oe_gfx_surface_alloc(&s_back)) abort();

    oe_ui_ctx_t *ui = (oe_ui_ctx_t *)heap_caps_calloc(1, sizeof(oe_ui_ctx_t), MALLOC_CAP_SPIRAM);
    if (!ui) abort();
    oe_ui_ctx_init(ui, OE_DISP_W, OE_DISP_H);
    oe_lvgl_bind_ctx(ui);
    oe_lvgl_bind_display(&s_front, &s_back);
    lv_tick_set_cb(ms_clock);

    s_lock = xSemaphoreCreateMutex();
    bench_build_ui();
    xTaskCreatePinnedToCore(lvgl_task, "lvgl", 8192, NULL, 5, NULL, 1);
    xTaskCreatePinnedToCore(bench_task, "bench", 6144, NULL, 4, NULL, 0);
}
