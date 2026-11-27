// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Benchmark build "stock": the shared LVGL scenes on the Waveshare BSP (CO5300 via esp_lcd,
// 40 MHz QSPI) + esp_lvgl_port + LVGL 8.4, set up as ws-millim v0.1.0 did: one 40-line internal
// DMA strip, async esp_lcd flush, even-aligned rounder.
#include "bench.h"
#include "bench_lvgl8_hooks.h"
#include "lvgl.h"
#include "bsp/esp-bsp.h"
#include "esp_lvgl_port.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static void (*s_orig_flush)(lv_disp_drv_t *, const lv_area_t *, lv_color_t *);

static void flush_count(lv_disp_drv_t *drv, const lv_area_t *area, lv_color_t *map) {
    bench_count_flush(area);
    s_orig_flush(drv, area, map);
}

extern "C" uint32_t __real_lv_timer_handler(void);
extern "C" uint32_t __wrap_lv_timer_handler(void) {
    int64_t t0 = esp_timer_get_time();
    uint32_t r = __real_lv_timer_handler();
    bench_handler_time((uint32_t)(esp_timer_get_time() - t0));
    return r;
}

static bool lock(void) { return lvgl_port_lock(0); }
static void unlock(void) { lvgl_port_unlock(); }

static void bench_task(void *) {
    static const bench_port_t port = { "stock", "LVGL 8.4 + esp_lvgl_port (40-line SRAM strip)",
                                       "Waveshare BSP esp_lcd 40 MHz QSPI", lock, unlock };
    vTaskDelay(pdMS_TO_TICKS(1500));
    bench_run(&port);
    vTaskDelete(NULL);
}

extern "C" void app_main(void) {
    const lvgl_port_cfg_t lvgl_cfg = ESP_LVGL_PORT_INIT_CONFIG();
    ESP_ERROR_CHECK(lvgl_port_init(&lvgl_cfg));

    esp_lcd_panel_handle_t panel = NULL;
    esp_lcd_panel_io_handle_t io = NULL;
    bsp_display_config_t bsp_cfg = {};
    ESP_ERROR_CHECK(bsp_display_new(&bsp_cfg, &panel, &io));

    lvgl_port_display_cfg_t cfg = {};
    cfg.io_handle         = io;
    cfg.panel_handle      = panel;
    cfg.buffer_size       = 466 * 40;
    cfg.double_buffer     = false;
    cfg.hres              = 466;
    cfg.vres              = 466;
    cfg.flags.buff_dma    = true;
    cfg.flags.buff_spiram = false;
    lv_disp_t *disp = lvgl_port_add_disp(&cfg);
    if (!disp) abort();
    disp->driver->rounder_cb = bench_rounder_even;
    s_orig_flush = disp->driver->flush_cb;
    disp->driver->flush_cb = flush_count;
    bsp_display_brightness_set(80);

    lvgl_port_lock(0);
    bench_hook_refr(disp);
    bench_build_ui();
    lvgl_port_unlock();
    xTaskCreatePinnedToCore(bench_task, "bench", 6144, NULL, 4, NULL, 0);
}
