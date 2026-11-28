// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Benchmark build "lvgl_oe": LVGL 8.4 on the oe_* drivers. LVGL renders into a 40-line internal
// SRAM strip (as in the stock build); flush_cb streams the strip through oe_co5300's 80 MHz
// ping-pong DMA.
#include "bench.h"
#include "bench_lvgl8_hooks.h"
#include "lvgl.h"
#include "oe_co5300.h"
#include "oe_i2c_bus.h"
#include "oe_axp2101.h"
#include "oe_tca9554.h"

#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"

static SemaphoreHandle_t s_lock;
static lv_disp_draw_buf_t s_draw_buf;
static lv_disp_drv_t      s_drv;

typedef struct { const lv_color_t *map; lv_area_t a; } strip_t;

static void copy_rows(uint16_t *dst, int x0, int y0, int w, int h, void *ctx) {
    const strip_t *s = (const strip_t *)ctx;
    const int aw = s->a.x2 - s->a.x1 + 1;
    const uint16_t *src = (const uint16_t *)s->map + (size_t)(y0 - s->a.y1) * aw + (x0 - s->a.x1);
    for (int r = 0; r < h; r++) {
        memcpy(dst, src, (size_t)w * 2);
        dst += w;
        src += aw;
    }
}

static void flush_cb(lv_disp_drv_t *drv, const lv_area_t *area, lv_color_t *map) {
    strip_t s = { map, *area };
    int64_t t0 = esp_timer_get_time();
    oe_co5300_push_rect_stream(area->x1, area->y1, area->x2, area->y2, copy_rows, &s); // Synchronous
    bench_push_time((uint32_t)(esp_timer_get_time() - t0));
    bench_push_rects(1);
    bench_count_flush(area);
    lv_disp_flush_ready(drv);
}

static bool lock(void) { return xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE; }
static void unlock(void) { xSemaphoreGive(s_lock); }

static void lvgl_task(void *) {
    for (;;) {
        lock();
        int64_t t0 = esp_timer_get_time();
        uint32_t wait = lv_timer_handler();
        bench_handler_time((uint32_t)(esp_timer_get_time() - t0));
        unlock();
        if (wait < 1) wait = 1;
        if (wait > 16) wait = 16;
        vTaskDelay(pdMS_TO_TICKS(wait));
    }
}

static void bench_task(void *) {
    static const bench_port_t port = { "lvgl_oe", "LVGL 8.4 (40-line SRAM strip)", "oe_co5300 80 MHz QSPI",
                                       lock, unlock };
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

    lv_init();
    const esp_timer_create_args_t tick_args = { [](void *) { lv_tick_inc(1); }, NULL, ESP_TIMER_TASK, "lv_tick", false };
    esp_timer_handle_t tick;
    ESP_ERROR_CHECK(esp_timer_create(&tick_args, &tick));
    ESP_ERROR_CHECK(esp_timer_start_periodic(tick, 1000));
    const size_t n = 466 * 40;
    lv_color_t *buf = (lv_color_t *)heap_caps_malloc(n * sizeof(lv_color_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    if (!buf) abort();
    lv_disp_draw_buf_init(&s_draw_buf, buf, NULL, n);
    lv_disp_drv_init(&s_drv);
    s_drv.hor_res    = 466;
    s_drv.ver_res    = 466;
    s_drv.flush_cb   = flush_cb;
    s_drv.rounder_cb = bench_rounder_even;
    s_drv.draw_buf   = &s_draw_buf;
    lv_disp_t *disp = lv_disp_drv_register(&s_drv);
    bench_hook_refr(disp);

    s_lock = xSemaphoreCreateMutex();
    bench_build_ui();
    xTaskCreatePinnedToCore(lvgl_task, "lvgl", 8192, NULL, 5, NULL, 1);
    xTaskCreatePinnedToCore(bench_task, "bench", 6144, NULL, 4, NULL, 0);
}
