#include <stdio.h>
#include <string.h>
#include <math.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "esp_log.h"
#include "esp_timer.h"

#include "ws_i2c_bus.h"
#include "ws_co5300.h"
#include "ws_cst9217.h"
#include "ws_gfx.h"
#include "ws_es8311.h"
#include "ws_wifi.h"

static const char *TAG = "ws_optimi";

// Baseline 60 FPS benchmark & hardware self-test app:
// - Initializes all 6 hardened bare-metal drivers (zero LVGL, zero Arduino_GFX, zero BSP)
// - Renders an anti-aliased round HUD with rolling FPS/second counter & interactive touch dot
// - Draws ZERO frames when idle (0 SPI bytes, 0 I2C traffic when untouched)
// - Logs any frame > 16.00 ms as [SLOW_FRAME]
// - Tap BOOT button to test direct ES8311 Westminster chime; tap PWR button to toggle panel sleep

static ws_gfx_surface_t s_fb = {};

static void draw_static_hud(ws_gfx_surface_t *s, const ws_board_info_t *binfo, int pclk_mhz) {
    ws_gfx_clear(s, ws_rgb(0, 0, 0));
    // Subtle outer AMOLED bezel ring
    ws_gfx_draw_ring_aa(s, 233.0f, 233.0f, 224.0f, 4.0f, ws_rgb_hex(0x1D283A));
    ws_gfx_draw_text_centered(s, &ws_font_ui_26, 233, 84, "WS-OPTIMI", ws_rgb_hex(0x38BDF8));

    char sub[48];
    snprintf(sub, sizeof(sub), "%s  QSPI %dMHz",
             binfo->has_tca9554 ? "1.75 BARE" : "1.75C CASED", pclk_mhz);
    ws_gfx_draw_text_centered(s, &ws_font_ui_15, 233, 120, sub, ws_rgb_hex(0x94A3B8));
    ws_gfx_draw_text_centered(s, &ws_font_ui_15, 233, 358, "TOUCH TO DRAG  |  BOOT=CHIME", ws_rgb_hex(0x64748B));
}

extern "C" void app_main(void) {
    // 1. NVS (required by Wi-Fi PHY calibration)
    esp_err_t nvs_err = nvs_flash_init();
    if (nvs_err == ESP_ERR_NVS_NO_FREE_PAGES || nvs_err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        nvs_err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(nvs_err);

    // 2. Shared I2C Bus + AXP2101 PMIC rails + board variant auto-detect
    ws_board_info_t binfo = {};
    ESP_ERROR_CHECK(ws_i2c_bus_init(&binfo));

    // 3. CO5300 80 MHz QSPI Display + 2x32KB ping-pong DMA
    ESP_ERROR_CHECK(ws_co5300_init(binfo.lcd_rst_gpio, 80));
    ws_co5300_set_brightness(210);

    // 4. CST9217 Capacitive Touch Controller
    ws_cst9217_info_t tp_info = {};
    ESP_ERROR_CHECK(ws_cst9217_init(binfo.tp_rst_gpio, &tp_info));

    // 5. Direct I2S_NUM_0 + ES8311 Audio Codec (MCLK auto-selected from board variant)
    ESP_ERROR_CHECK(ws_es8311_init(75));

    // 6. Wi-Fi FSM (no hardcoded credentials; ready for app-supplied credentials or scan)
    ws_wifi_init_cfg_t wcfg = {};
    ESP_ERROR_CHECK(ws_wifi_init(&wcfg));

    // 7. Allocate PSRAM big-endian RGB565 framebuffer
    if (!ws_gfx_surface_alloc(&s_fb)) {
        ESP_LOGE(TAG, "Failed to allocate PSRAM framebuffer!");
        return;
    }

    int pclk_mhz = ws_co5300_get_actual_clock_hz() / 1000000;
    draw_static_hud(&s_fb, &binfo, pclk_mhz);
    int rects = 0;
    int64_t t_boot0 = esp_timer_get_time();
    uint32_t boot_px = ws_gfx_flush(&s_fb, &rects);
    int64_t t_boot1 = esp_timer_get_time();
    ESP_LOGI(TAG, "Initial full-circle push: %.2f ms (%lu px, %d bands)",
             (t_boot1 - t_boot0) / 1000.0f, (unsigned long)boot_px, rects);

    char prev_sec_str[8] = "00";
    char curr_sec_str[8] = "00";
    int  last_sec        = -1;
    int64_t roll_start   = 0;
    bool rolling         = false;
    bool panel_sleeping  = false;

    int prev_dot_x = -1, prev_dot_y = -1;
    int64_t last_pmic_us = 0;

    uint32_t drawn_frames = 0;
    uint32_t slow_frames  = 0;
    double   sum_frame_ms = 0.0;
    float    max_frame_ms = 0.0f;
    int64_t  last_stat_us = esp_timer_get_time();

    while (true) {
        int64_t f_start = esp_timer_get_time();

        // Physical buttons
        if (ws_btn_boot_edge()) {
            ws_es8311_play_chime(75);
        }
        if (ws_btn_pwr_edge()) {
            panel_sleeping = !panel_sleeping;
            ws_co5300_set_sleep(panel_sleeping);
        }

        // Poll touch (0 I2C traffic when untouched)
        ws_touch_sample_t tp = {};
        ws_cst9217_poll(&tp);

        // Periodic PMIC + Wi-Fi power housekeeping every 1 s
        if (f_start - last_pmic_us >= 1000000LL) {
            last_pmic_us = f_start;
            ws_pmic_status_t pmic = {};
            ws_pmic_read_status(&pmic);
            ws_wifi_poll_power_and_rssi(pmic.usb_plugged || pmic.charging);
        }

        // Update 1 Hz rolling uptime counter (dirty-rect only!)
        int sec = (int)((f_start / 1000000LL) % 60LL);
        if (sec != last_sec) {
            strlcpy(prev_sec_str, curr_sec_str, sizeof(prev_sec_str));
            snprintf(curr_sec_str, sizeof(curr_sec_str), "%02d", sec);
            last_sec   = sec;
            roll_start = f_start;
            rolling    = true;
        }

        if (!panel_sleeping) {
            if (rolling) {
                float prog = (float)(f_start - roll_start) / 260000.0f;
                if (prog >= 1.0f) {
                    prog = 1.0f;
                    rolling = false;
                }
                int w = ws_gfx_text_width(&ws_font_num_86, curr_sec_str);
                ws_gfx_draw_rolling_digits(&s_fb, &ws_font_num_86, 233 - (w >> 1), 178,
                                           prev_sec_str, curr_sec_str, prog,
                                           ws_rgb(248, 250, 252), ws_rgb(0, 0, 0), false);
            }

            if (tp.pressed) {
                if (prev_dot_x >= 0) {
                    ws_gfx_fill_circle_aa(&s_fb, (float)prev_dot_x, (float)prev_dot_y, 13.0f, ws_rgb(0, 0, 0));
                }
                ws_gfx_fill_circle_aa(&s_fb, (float)tp.x, (float)tp.y, 11.0f, ws_rgb_hex(0x22C55E));
                prev_dot_x = tp.x;
                prev_dot_y = tp.y;
            } else if (tp.just_released && prev_dot_x >= 0) {
                ws_gfx_fill_circle_aa(&s_fb, (float)prev_dot_x, (float)prev_dot_y, 13.0f, ws_rgb(0, 0, 0));
                prev_dot_x = -1;
                prev_dot_y = -1;
            }

            // 0-frame idle law: only push if dirty rects exist!
            if (ws_gfx_is_dirty(&s_fb)) {
                int r_cnt = 0;
                uint32_t px = ws_gfx_flush(&s_fb, &r_cnt);
                float frame_ms = (float)(esp_timer_get_time() - f_start) / 1000.0f;
                drawn_frames++;
                sum_frame_ms += frame_ms;
                if (frame_ms > max_frame_ms) max_frame_ms = frame_ms;
                if (frame_ms > 16.0f) {
                    slow_frames++;
                    ESP_LOGW(TAG, "[SLOW_FRAME] %.2f ms (%lu px, %d rects)",
                             frame_ms, (unsigned long)px, r_cnt);
                }
            }
        }

        if (f_start - last_stat_us >= 5000000LL) {
            last_stat_us = f_start;
            float avg = drawn_frames ? (float)(sum_frame_ms / drawn_frames) : 0.0f;
            ESP_LOGI(TAG, "Perf 5s: drawn=%lu avg=%.2fms max=%.2fms slow(>16ms)=%lu",
                     (unsigned long)drawn_frames, avg, max_frame_ms, (unsigned long)slow_frames);
            drawn_frames = 0;
            slow_frames  = 0;
            sum_frame_ms = 0.0;
            max_frame_ms = 0.0f;
        }

        int64_t elapsed_us = esp_timer_get_time() - f_start;
        if (elapsed_us < 15000LL) {
            vTaskDelay(pdMS_TO_TICKS(rolling || tp.pressed ? 1 : 8));
        }
    }
}
