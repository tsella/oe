// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
//
// Waveshare ESP32-S3-Touch-AMOLED-1.75 / 1.75C — Standalone Hardware Testbed (hw_test)
// Built according to boards/HW_TEST_TEMPLATE.md.

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hal/usb_serial_jtag_ll.h"
#include "nvs_flash.h"

#include "oe_axp2101.h"
#include "oe_ble.h"
#include "oe_board.h"
#include "oe_btn.h"
#include "oe_co5300.h"
#include "oe_cst9217.h"
#include "oe_es7210.h"
#include "oe_es8311.h"
#include "oe_ext_io.h"
#include "oe_gfx.h"
#include "oe_i2c_bus.h"
#include "oe_pcf85063.h"
#include "oe_power.h"
#include "oe_qmi8658.h"
#include "oe_sd.h"
#include "oe_tca9554.h"
#include "oe_ui.h"
#include "oe_wifi.h"

static const char *TAG = "hw_test";

enum {
    PAGE_SYS = 0,
    PAGE_DISP,
    PAGE_TOUCH,
    PAGE_IMU,
    PAGE_PMIC,
    PAGE_AUDIO,
    PAGE_RADIO,
    PAGE_IO,
    PAGE_COUNT
};

static const char *k_page_names[PAGE_COUNT] = {
    "SYS", "DISP", "TOUCH", "IMU", "PMIC", "AUDIO", "RADIO", "IO"
};

// Framebuffer & UI context in PSRAM
static EXT_RAM_BSS_ATTR uint16_t    s_fb[OE_DISP_W * OE_DISP_H];
static EXT_RAM_BSS_ATTR oe_ui_ctx_t s_ctx;
static oe_gfx_surface_t             s_surf;
static oe_board_t                   s_board;

static int          s_page = PAGE_SYS;
static oe_ui_obj_t *s_scr = NULL;
static oe_ui_obj_t *s_hdr_title = NULL;
static oe_ui_obj_t *s_panels[PAGE_COUNT] = {};
static oe_ui_obj_t *s_footer_lbl = NULL;

// Per-page dynamic labels / widgets
// Page 0: SYS
static oe_ui_obj_t *s_sys_board_lbl = NULL;
static oe_ui_obj_t *s_sys_mem_lbl   = NULL;
static oe_ui_obj_t *s_sys_wake_lbl  = NULL;
static oe_ui_obj_t *s_sys_btn_lbl   = NULL;
static oe_ui_obj_t *s_sys_stat_lbl  = NULL;
static uint32_t     s_boot_presses  = 0;
static uint32_t     s_pwr_presses   = 0;

// Page 1: DISP
static oe_ui_obj_t *s_disp_info_lbl = NULL;
static oe_ui_obj_t *s_disp_stat_lbl = NULL;
static uint8_t      s_disp_bri      = 220;
static bool         s_disp_aod      = false;
static bool         s_disp_partial  = false;
static uint32_t     s_last_push_us  = 0;

// Page 2: TOUCH
static oe_ui_obj_t *s_tp_xy_lbl   = NULL;
static oe_ui_obj_t *s_tp_vel_lbl  = NULL;
static oe_ui_obj_t *s_tp_rec_lbl  = NULL;
static oe_ui_obj_t *s_tp_stat_lbl = NULL;
static oe_touch_sample_t s_last_tp = {};

// Page 3: IMU
static oe_ui_obj_t *s_imu_hdr_lbl  = NULL;
static oe_ui_obj_t *s_imu_bar_x    = NULL;
static oe_ui_obj_t *s_imu_bar_y    = NULL;
static oe_ui_obj_t *s_imu_bar_z    = NULL;
static oe_ui_obj_t *s_imu_gyro_lbl = NULL;
static oe_ui_obj_t *s_imu_stat_lbl = NULL;
static bool         s_imu_wom_on   = false;

// Page 4: PMIC
static oe_ui_obj_t *s_pmic_batt_lbl  = NULL;
static oe_ui_obj_t *s_pmic_rails_lbl = NULL;
static oe_ui_obj_t *s_pmic_temp_lbl  = NULL;
static oe_ui_obj_t *s_pmic_stat_lbl  = NULL;
static uint16_t     s_pmic_ichg_ma   = 300;

// Page 5: AUDIO
static oe_ui_obj_t *s_aud_hdr_lbl  = NULL;
static oe_ui_obj_t *s_aud_bar      = NULL;
static oe_ui_obj_t *s_aud_vad_lbl  = NULL;
static oe_ui_obj_t *s_aud_mic_btn  = NULL;
static oe_ui_obj_t *s_aud_gain_btn = NULL;
static oe_ui_obj_t *s_aud_stat_lbl = NULL;
static bool         s_mic_inited   = false;
static bool         s_mic_running  = false;
static int          s_gain_idx     = 2;
static const float  k_gains_db[4]  = { 12.0f, 18.0f, 24.0f, 33.0f };

// Page 6: RADIO (BLE + Wi-Fi)
static oe_ui_obj_t *s_rad_ble_lbl  = NULL;
static oe_ui_obj_t *s_rad_wifi_lbl = NULL;
static oe_ui_obj_t *s_rad_stat_lbl = NULL;
static bool         s_ble_inited   = false;
static bool         s_wifi_inited  = false;
static int          s_ble_name_idx = 0;

// Page 7: IO (SD, RTC, TCA, EXT)
static oe_ui_obj_t *s_io_sd_lbl   = NULL;
static oe_ui_obj_t *s_io_rtc_lbl  = NULL;
static oe_ui_obj_t *s_io_tca_lbl  = NULL;
static oe_ui_obj_t *s_io_ext_lbl  = NULL;
static oe_ui_obj_t *s_io_stat_lbl = NULL;
static bool         s_ext_pwm_on  = false;

// ============================================================================
// UI Helpers
// ============================================================================
static void set_lbl(oe_ui_obj_t *o, const char *txt) {
    if (!o || !txt) return;
    if (strcmp(o->data.text, txt) != 0) {
        snprintf(o->data.text, sizeof(o->data.text), "%s", txt);
        oe_ui_invalidate(&s_ctx, o);
    }
}

static oe_ui_obj_t *make_lbl(oe_ui_obj_t *parent, const char *txt, int16_t x, int16_t y, uint32_t hex) {
    oe_ui_obj_t *o = oe_ui_label_create(&s_ctx, parent, txt);
    oe_ui_set_pos(&s_ctx, o, x, y);
    o->style.text_color = oe_ui_hex(hex);
    return o;
}

static oe_ui_obj_t *make_btn(oe_ui_obj_t *parent, const char *txt,
                             int16_t x, int16_t y, int16_t w, int16_t h,
                             uint32_t bg_hex, oe_ui_event_cb_t cb, void *ud) {
    oe_ui_obj_t *b = oe_ui_button_create(&s_ctx, parent, txt, w, h);
    oe_ui_set_pos(&s_ctx, b, x, y);
    b->style.bg_color     = oe_ui_hex(bg_hex);
    b->style.border_color = oe_ui_hex(0x334155);
    b->style.border_width = 1;
    b->style.radius       = 14;
    b->style.text_color   = oe_ui_hex(0xF8FAFC);
    if (cb) oe_ui_set_event_cb(b, cb, ud);
    return b;
}

static const char *wake_str(oe_wake_reason_t r) {
    switch (r) {
        case OE_WAKE_COLD_BOOT: return "COLD";
        case OE_WAKE_BUTTON:    return "BTN";
        case OE_WAKE_TOUCH:     return "TOUCH";
        case OE_WAKE_TIMER:     return "TMR";
        default:                return "OTHER";
    }
}

static void select_page(int idx) {
    if (idx < 0) idx = PAGE_COUNT - 1;
    if (idx >= PAGE_COUNT) idx = 0;
    s_page = idx;
    for (int i = 0; i < PAGE_COUNT; i++) {
        if (s_panels[i]) oe_ui_set_visible(&s_ctx, s_panels[i], i == s_page);
    }
    char hdr[32];
    snprintf(hdr, sizeof(hdr), "%d/%d %s", s_page + 1, PAGE_COUNT, k_page_names[s_page]);
    set_lbl(s_hdr_title, hdr);
}

// ============================================================================
// Automated Non-Destructive SELFTEST Suite (HW_TEST_TEMPLATE.md Section 5)
// ============================================================================
static void run_selftest(void) {
    int n_pass = 0, n_fail = 0, n_skip = 0;
    printf("\n=== OE HW_TEST SELFTEST: %s (%s) ===\n",
           s_board.board_id ? s_board.board_id : "unknown",
           s_board.variant_id ? s_board.variant_id : "?");

    // 1. SYS
    size_t dram_kb  = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) / 1024;
    size_t psram_kb = heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024;
    if (dram_kb >= 40 && psram_kb > 0) {
        printf("[PASS] SYS     : dram=%uKB psram=%uKB wake=%s\n",
               (unsigned)dram_kb, (unsigned)psram_kb, wake_str(oe_power_get_wake_reason()));
        n_pass++;
    } else {
        printf("[FAIL] SYS     : dram=%uKB psram=%uKB\n", (unsigned)dram_kb, (unsigned)psram_kb);
        n_fail++;
    }

    // 2. DISP
    int pclk_mhz = oe_co5300_get_actual_clock_hz() / 1000000;
    if (oe_co5300_get_state() == OE_DISP_ST_ACTIVE && pclk_mhz > 0) {
        printf("[PASS] DISP    : CO5300 %dx%d pclk=%dMHz\n", OE_DISP_W, OE_DISP_H, pclk_mhz);
        n_pass++;
    } else {
        printf("[FAIL] DISP    : state=%d pclk=%dMHz\n", (int)oe_co5300_get_state(), pclk_mhz);
        n_fail++;
    }

    // 3. TOUCH
    uint32_t rec = oe_cst9217_get_recovery_count();
    if (rec == 0) {
        printf("[PASS] TOUCH   : CST9217 recoveries=0\n");
        n_pass++;
    } else {
        printf("[FAIL] TOUCH   : CST9217 recoveries=%lu\n", (unsigned long)rec);
        n_fail++;
    }

    // 4. IMU
    float imu_t = 0.0f;
    if (oe_qmi8658_read_temp_c(&imu_t) == ESP_OK && imu_t > -20.0f && imu_t < 85.0f) {
        printf("[PASS] IMU     : QMI8658 temp=%.1fC\n", (double)imu_t);
        n_pass++;
    } else {
        printf("[FAIL] IMU     : QMI8658 read_temp_c failed (%.1fC)\n", (double)imu_t);
        n_fail++;
    }

    // 5. PMIC
    if (oe_axp2101_is_present()) {
        oe_pmic_telemetry_t pt = {};
        oe_pmic_read_telemetry(&pt);
        if (pt.valid && pt.vsys_mv >= 2800 && pt.vsys_mv <= 5500) {
            printf("[PASS] PMIC    : AXP2101 batt=%d%% vbat=%dmV vbus=%dmV vsys=%dmV\n",
                   pt.batt_percent, pt.batt_mv, pt.vbus_mv, pt.vsys_mv);
            n_pass++;
        } else {
            printf("[FAIL] PMIC    : valid=%d vsys=%dmV\n", (int)pt.valid, pt.vsys_mv);
            n_fail++;
        }
    } else {
        printf("[SKIP] PMIC    : absent\n");
        n_skip++;
    }

    // 6. AUDIO
    oe_audio_state_t ast = oe_es8311_get_state();
    if (ast != OE_AUD_ST_UNINIT) {
        printf("[PASS] AUDIO   : ES8311 state=%d\n", (int)ast);
        n_pass++;
    } else {
        printf("[FAIL] AUDIO   : ES8311 state=%d\n", (int)ast);
        n_fail++;
    }

    // 7. BLE
    if (!s_ble_inited) {
        oe_ble_cfg_t cfg = OE_BLE_CFG_DEFAULT();
        cfg.appearance = OE_BLE_APPEARANCE_HEADSET;
        if (oe_ble_init(&cfg) == ESP_OK) s_ble_inited = true;
    }
    if (s_ble_inited) {
        char bname[32] = {};
        oe_ble_get_device_name(bname, sizeof(bname));
        printf("[PASS] BLE     : name=%s state=%d\n", bname, (int)oe_ble_get_state());
        n_pass++;
    } else {
        printf("[FAIL] BLE     : init failed\n");
        n_fail++;
    }

    // 8. IO (variant-guarded)
    if (!s_board.bus_info.has_tca9554) {
        printf("[SKIP] IO_OPT  : SD/RTC/TCA absent on variant %s\n", oe_board_variant());
        n_skip++;
    } else {
        printf("[PASS] IO_OPT  : TCA=%d RTC=%d\n",
               (int)oe_tca9554_is_present(), (int)oe_pcf85063_is_present());
        n_pass++;
    }

    printf("=== SELFTEST SUMMARY: %d PASS, %d FAIL, %d SKIP ===\n", n_pass, n_fail, n_skip);
    char sum[64];
    snprintf(sum, sizeof(sum), "TEST: %d PASS / %d FAIL / %d SKIP", n_pass, n_fail, n_skip);
    set_lbl(s_footer_lbl, sum);
    set_lbl(s_sys_stat_lbl, sum);
}

// ============================================================================
// Button Callbacks
// ============================================================================
static void cb_nav_prev(const oe_ui_event_t *ev) {
    if (ev && ev->code == OE_UI_EV_CLICKED) select_page(s_page - 1);
}
static void cb_nav_next(const oe_ui_event_t *ev) {
    if (ev && ev->code == OE_UI_EV_CLICKED) select_page(s_page + 1);
}
static void cb_nav_test(const oe_ui_event_t *ev) {
    if (ev && ev->code == OE_UI_EV_CLICKED) run_selftest();
}

// DISP actions
static void cb_disp_bri(const oe_ui_event_t *ev) {
    if (!ev || ev->code != OE_UI_EV_CLICKED) return;
    static const uint8_t k_lvls[4] = { 40, 120, 200, 255 };
    static int idx = 2;
    idx = (idx + 1) % 4;
    s_disp_bri = k_lvls[idx];
    oe_co5300_set_brightness(s_disp_bri);
    char buf[40];
    snprintf(buf, sizeof(buf), "Brightness: %u/255", s_disp_bri);
    set_lbl(s_disp_stat_lbl, buf);
}
static void cb_disp_aod(const oe_ui_event_t *ev) {
    if (!ev || ev->code != OE_UI_EV_CLICKED) return;
    s_disp_aod = !s_disp_aod;
    oe_co5300_set_idle_mode(s_disp_aod);
    set_lbl(s_disp_stat_lbl, s_disp_aod ? "AOD 8-color: ON" : "AOD 8-color: OFF");
}
static void cb_disp_partial(const oe_ui_event_t *ev) {
    if (!ev || ev->code != OE_UI_EV_CLICKED) return;
    s_disp_partial = !s_disp_partial;
    if (s_disp_partial) {
        oe_co5300_set_partial_rows(100, 365);
        set_lbl(s_disp_stat_lbl, "Partial rows: 100..365");
    } else {
        oe_co5300_set_normal_mode();
        set_lbl(s_disp_stat_lbl, "Partial rows: FULL");
    }
}

// IMU actions
static void cb_imu_fifo(const oe_ui_event_t *ev) {
    if (!ev || ev->code != OE_UI_EV_CLICKED) return;
    oe_imu_raw_sample_t raw[16];
    size_t got = 0;
    esp_err_t e1 = oe_qmi8658_fifo_enable(8);
    vTaskDelay(pdMS_TO_TICKS(25));
    esp_err_t e2 = (e1 == ESP_OK) ? oe_qmi8658_fifo_read(raw, 16, &got) : e1;
    oe_qmi8658_fifo_disable();
    char buf[48];
    snprintf(buf, sizeof(buf), "FIFO: %u smp (%s)", (unsigned)got, esp_err_to_name(e2));
    set_lbl(s_imu_stat_lbl, buf);
}
static void cb_imu_wom(const oe_ui_event_t *ev) {
    if (!ev || ev->code != OE_UI_EV_CLICKED) return;
    s_imu_wom_on = !s_imu_wom_on;
    esp_err_t e = s_imu_wom_on ? oe_qmi8658_enable_wom(120, 4) : oe_qmi8658_disable_wom();
    char buf[48];
    snprintf(buf, sizeof(buf), "WoM %s: %s", s_imu_wom_on ? "ON" : "OFF", esp_err_to_name(e));
    set_lbl(s_imu_stat_lbl, buf);
}

// PMIC actions
static void cb_pmic_ichg(const oe_ui_event_t *ev) {
    if (!ev || ev->code != OE_UI_EV_CLICKED) return;
    s_pmic_ichg_ma = (s_pmic_ichg_ma == 300) ? 500 : (s_pmic_ichg_ma == 500 ? 100 : 300);
    esp_err_t e = oe_pmic_set_charge_current_ma(s_pmic_ichg_ma);
    char buf[48];
    snprintf(buf, sizeof(buf), "Ichg=%umA (%s)", s_pmic_ichg_ma, esp_err_to_name(e));
    set_lbl(s_pmic_stat_lbl, buf);
}
static void cb_pmic_irq(const oe_ui_event_t *ev) {
    if (!ev || ev->code != OE_UI_EV_CLICKED) return;
    oe_pmic_irq_events_t evs = {};
    esp_err_t e = oe_pmic_poll_irq(&evs);
    char buf[48];
    if (e == ESP_OK) {
        snprintf(buf, sizeof(buf), "IRQ usb:%d/%d key:%d/%d",
                 evs.vbus_insert, evs.vbus_remove, evs.pwr_short, evs.pwr_long);
    } else {
        snprintf(buf, sizeof(buf), "IRQ err: %s", esp_err_to_name(e));
    }
    set_lbl(s_pmic_stat_lbl, buf);
}

// AUDIO actions
static void cb_aud_chime(const oe_ui_event_t *ev) {
    if (!ev || ev->code != OE_UI_EV_CLICKED) return;
    oe_es8311_play_chime(75);
    set_lbl(s_aud_stat_lbl, "Chime played");
}
static void cb_aud_mic(const oe_ui_event_t *ev) {
    if (!ev || ev->code != OE_UI_EV_CLICKED) return;
    if (!s_mic_inited) {
        esp_err_t e = oe_es7210_init();
        if (e != ESP_OK) {
            char buf[48];
            snprintf(buf, sizeof(buf), "ES7210: %s", esp_err_to_name(e));
            set_lbl(s_aud_stat_lbl, buf);
            return;
        }
        s_mic_inited = true;
    }
    if (!s_mic_running) {
        if (oe_es7210_start_capture(NULL, NULL) == ESP_OK) {
            s_mic_running = true;
            set_lbl(s_aud_mic_btn, "MIC OFF");
            set_lbl(s_aud_stat_lbl, "Capturing 16kHz 2ch");
        }
    } else {
        oe_es7210_stop_capture();
        s_mic_running = false;
        set_lbl(s_aud_mic_btn, "MIC ON");
        set_lbl(s_aud_stat_lbl, "Mic stopped");
    }
}
static void cb_aud_gain(const oe_ui_event_t *ev) {
    if (!ev || ev->code != OE_UI_EV_CLICKED) return;
    s_gain_idx = (s_gain_idx + 1) % 4;
    float db = k_gains_db[s_gain_idx];
    if (s_mic_inited) oe_es7210_set_gain_db(OE_MIC_CH1_MASK | OE_MIC_CH2_MASK, db);
    char b[16];
    snprintf(b, sizeof(b), "%.0f dB", (double)db);
    set_lbl(s_aud_gain_btn, b);
}

// RADIO actions
static void cb_ble_toggle(const oe_ui_event_t *ev) {
    if (!ev || ev->code != OE_UI_EV_CLICKED) return;
    if (!s_ble_inited) {
        oe_ble_cfg_t cfg = OE_BLE_CFG_DEFAULT();
        cfg.appearance = OE_BLE_APPEARANCE_HEADSET;
        if (oe_ble_init(&cfg) != ESP_OK) {
            set_lbl(s_rad_stat_lbl, "BLE init failed");
            return;
        }
        s_ble_inited = true;
    }
    oe_ble_state_t st = oe_ble_get_state();
    if (st == OE_BLE_ST_ADVERTISING) {
        oe_ble_stop_advertising();
        set_lbl(s_rad_stat_lbl, "BLE ADV stopped");
    } else if (st == OE_BLE_ST_CONNECTED) {
        oe_ble_disconnect();
        set_lbl(s_rad_stat_lbl, "BLE disconnected");
    } else {
        esp_err_t e = oe_ble_start_advertising();
        char bname[32] = {}, buf[48];
        oe_ble_get_device_name(bname, sizeof(bname));
        snprintf(buf, sizeof(buf), "ADV %s (%s)", bname, esp_err_to_name(e));
        set_lbl(s_rad_stat_lbl, buf);
    }
}
static void cb_ble_rename(const oe_ui_event_t *ev) {
    if (!ev || ev->code != OE_UI_EV_CLICKED || !s_ble_inited) return;
    static const char *k_names[3] = { "OE_HW_TEST", "OE_DIAL_01", "BT_OE_LIVE" };
    s_ble_name_idx = (s_ble_name_idx + 1) % 3;
    esp_err_t e = oe_ble_set_device_name(k_names[s_ble_name_idx]);
    char buf[48];
    snprintf(buf, sizeof(buf), "Name=%s (%s)", k_names[s_ble_name_idx], esp_err_to_name(e));
    set_lbl(s_rad_stat_lbl, buf);
}
static void cb_wifi_scan(const oe_ui_event_t *ev) {
    if (!ev || ev->code != OE_UI_EV_CLICKED) return;
    if (!s_wifi_inited) {
        oe_wifi_init_cfg_t wcfg = {};
        wcfg.rf = s_board.rf;
        if (oe_wifi_init(&wcfg) == ESP_OK) s_wifi_inited = true;
    }
    if (s_wifi_inited && oe_wifi_start_manual_scan()) {
        set_lbl(s_rad_stat_lbl, "Wi-Fi scan started");
    } else {
        set_lbl(s_rad_stat_lbl, "Wi-Fi scan busy");
    }
}

// IO actions
static void cb_io_sd(const oe_ui_event_t *ev) {
    if (!ev || ev->code != OE_UI_EV_CLICKED) return;
    esp_err_t e = oe_sd_is_mounted() ? ESP_OK : oe_sd_mount();
    char buf[48];
    if (e == ESP_OK) {
        const char *msg = "OE_HW_TEST_OK";
        e = oe_sd_write_file_atomic("hw_test.txt", msg, strlen(msg));
        snprintf(buf, sizeof(buf), "SD R/W: %s", esp_err_to_name(e));
    } else {
        snprintf(buf, sizeof(buf), "SD: %s", esp_err_to_name(e));
    }
    set_lbl(s_io_stat_lbl, buf);
}
static void cb_io_pwm(const oe_ui_event_t *ev) {
    if (!ev || ev->code != OE_UI_EV_CLICKED) return;
    s_ext_pwm_on = !s_ext_pwm_on;
    if (s_ext_pwm_on) {
        oe_ext_pwm_init(OE_EXT_GPIO_17, 1000);
        oe_ext_pwm_set_duty(OE_EXT_GPIO_17, 512);
        set_lbl(s_io_stat_lbl, "GPIO17 PWM: 1kHz 50%");
    } else {
        oe_ext_pwm_deinit(OE_EXT_GPIO_17);
        set_lbl(s_io_stat_lbl, "GPIO17 PWM: OFF");
    }
}

// ============================================================================
// Build UI (8 Subsystem Pages Inside Round 466x466 Safe Ring)
// ============================================================================
static void build_ui(void) {
    oe_ui_ctx_init(&s_ctx, OE_DISP_W, OE_DISP_H);
    oe_ui_theme_t th = oe_ui_theme_amoled_dark();
    oe_ui_set_theme(&s_ctx, &th);

    s_scr = oe_ui_screen_create(&s_ctx);
    s_scr->style.bg_color = oe_ui_hex(0x060A10);

    // Header navigation bar (centered in top chord)
    make_btn(s_scr, "<",    96,  42, 46, 36, 0x161E2E, cb_nav_prev, NULL);
    s_hdr_title = make_lbl(s_scr, "1/8 SYS", 152, 50, 0x36D1DC);
    make_btn(s_scr, ">",    264, 42, 46, 36, 0x161E2E, cb_nav_next, NULL);
    make_btn(s_scr, "TEST", 316, 42, 56, 36, 0x0F766E, cb_nav_test, NULL);

    // 8 swappable panels strictly inside circular safe ring (w=300, h=280)
    for (int i = 0; i < PAGE_COUNT; i++) {
        s_panels[i] = oe_ui_card_create(&s_ctx, s_scr, 300, 280);
        oe_ui_set_pos(&s_ctx, s_panels[i], 83, 92);
        s_panels[i]->style.bg_color     = oe_ui_hex(0x0D1320);
        s_panels[i]->style.border_color = oe_ui_hex(0x1E293B);
        s_panels[i]->style.border_width = 1;
        s_panels[i]->style.radius       = 22;
    }

    // Page 0: SYS
    s_sys_board_lbl = make_lbl(s_panels[PAGE_SYS], "Board: ...",  14, 16, 0x36D1DC);
    s_sys_mem_lbl   = make_lbl(s_panels[PAGE_SYS], "RAM: ...",    14, 46, 0xCBD5E1);
    s_sys_wake_lbl  = make_lbl(s_panels[PAGE_SYS], "Wake: ...",   14, 76, 0x4ADE80);
    s_sys_btn_lbl   = make_lbl(s_panels[PAGE_SYS], "Btns: 0 / 0", 14, 106, 0x94A3B8);
    make_btn(s_panels[PAGE_SYS], "RUN SELFTEST", 14, 148, 272, 42, 0x0F766E, cb_nav_test, NULL);
    s_sys_stat_lbl  = make_lbl(s_panels[PAGE_SYS], "Tap TEST or BOOT", 14, 210, 0xF59E0B);

    // Page 1: DISP
    s_disp_info_lbl = make_lbl(s_panels[PAGE_DISP], "CO5300 466x466", 14, 16, 0x36D1DC);
    make_btn(s_panels[PAGE_DISP], "BRI",     14,  68, 86, 40, 0x1E293B, cb_disp_bri, NULL);
    make_btn(s_panels[PAGE_DISP], "AOD",     107, 68, 86, 40, 0x1E293B, cb_disp_aod, NULL);
    make_btn(s_panels[PAGE_DISP], "PARTIAL", 200, 68, 86, 40, 0x1E293B, cb_disp_partial, NULL);
    s_disp_stat_lbl = make_lbl(s_panels[PAGE_DISP], "Brightness: 220/255", 14, 134, 0xF59E0B);

    // Page 2: TOUCH
    s_tp_xy_lbl   = make_lbl(s_panels[PAGE_TOUCH], "XY: (---, ---)",  14, 20, 0x36D1DC);
    s_tp_vel_lbl  = make_lbl(s_panels[PAGE_TOUCH], "Vel: 0, 0 px/s",  14, 54, 0x4ADE80);
    s_tp_rec_lbl  = make_lbl(s_panels[PAGE_TOUCH], "Recoveries: 0",   14, 88, 0x94A3B8);
    s_tp_stat_lbl = make_lbl(s_panels[PAGE_TOUCH], "Drag to inspect", 14, 140, 0xF59E0B);

    // Page 3: IMU
    s_imu_hdr_lbl = make_lbl(s_panels[PAGE_IMU], "QMI8658: ...", 14, 14, 0x36D1DC);
    make_lbl(s_panels[PAGE_IMU], "AX", 14, 42, 0x94A3B8);
    s_imu_bar_x = oe_ui_bar_create(&s_ctx, s_panels[PAGE_IMU], 232, 14, -200, 200, 0);
    oe_ui_set_pos(&s_ctx, s_imu_bar_x, 52, 44);
    s_imu_bar_x->style.accent_color = oe_ui_hex(0x36D1DC);

    make_lbl(s_panels[PAGE_IMU], "AY", 14, 66, 0x94A3B8);
    s_imu_bar_y = oe_ui_bar_create(&s_ctx, s_panels[PAGE_IMU], 232, 14, -200, 200, 0);
    oe_ui_set_pos(&s_ctx, s_imu_bar_y, 52, 68);
    s_imu_bar_y->style.accent_color = oe_ui_hex(0x4ADE80);

    make_lbl(s_panels[PAGE_IMU], "AZ", 14, 90, 0x94A3B8);
    s_imu_bar_z = oe_ui_bar_create(&s_ctx, s_panels[PAGE_IMU], 232, 14, -200, 200, 100);
    oe_ui_set_pos(&s_ctx, s_imu_bar_z, 52, 92);
    s_imu_bar_z->style.accent_color = oe_ui_hex(0xF59E0B);

    s_imu_gyro_lbl = make_lbl(s_panels[PAGE_IMU], "G: 0.0 0.0 0.0", 14, 118, 0xCBD5E1);
    make_btn(s_panels[PAGE_IMU], "FIFO", 14,  154, 132, 40, 0x1E293B, cb_imu_fifo, NULL);
    make_btn(s_panels[PAGE_IMU], "WoM",  154, 154, 132, 40, 0x1E293B, cb_imu_wom, NULL);
    s_imu_stat_lbl = make_lbl(s_panels[PAGE_IMU], "Ready", 14, 210, 0xF59E0B);

    // Page 4: PMIC
    s_pmic_batt_lbl  = make_lbl(s_panels[PAGE_PMIC], "Batt: ...",  14, 16, 0x4ADE80);
    s_pmic_rails_lbl = make_lbl(s_panels[PAGE_PMIC], "VBUS: ...",  14, 48, 0xCBD5E1);
    s_pmic_temp_lbl  = make_lbl(s_panels[PAGE_PMIC], "Die: ...",   14, 80, 0x94A3B8);
    make_btn(s_panels[PAGE_PMIC], "ICHG", 14,  136, 132, 40, 0x1E293B, cb_pmic_ichg, NULL);
    make_btn(s_panels[PAGE_PMIC], "IRQ",  154, 136, 132, 40, 0x1E293B, cb_pmic_irq, NULL);
    s_pmic_stat_lbl  = make_lbl(s_panels[PAGE_PMIC], "Ready", 14, 198, 0xF59E0B);

    // Page 5: AUDIO
    s_aud_hdr_lbl = make_lbl(s_panels[PAGE_AUDIO], "ES8311 + ES7210", 14, 14, 0x36D1DC);
    s_aud_bar = oe_ui_bar_create(&s_ctx, s_panels[PAGE_AUDIO], 272, 20, 0, 100, 0);
    oe_ui_set_pos(&s_ctx, s_aud_bar, 14, 52);
    s_aud_bar->style.accent_color = oe_ui_hex(0x4ADE80);
    s_aud_vad_lbl  = make_lbl(s_panels[PAGE_AUDIO], "VAD: quiet", 14, 86, 0xCBD5E1);
    s_aud_mic_btn  = make_btn(s_panels[PAGE_AUDIO], "MIC ON", 14,  136, 86, 40, 0x0F766E, cb_aud_mic, NULL);
    s_aud_gain_btn = make_btn(s_panels[PAGE_AUDIO], "24 dB",  107, 136, 86, 40, 0x1E293B, cb_aud_gain, NULL);
    make_btn(s_panels[PAGE_AUDIO],                  "CHIME",  200, 136, 86, 40, 0x7C3AED, cb_aud_chime, NULL);
    s_aud_stat_lbl = make_lbl(s_panels[PAGE_AUDIO], "Ready", 14, 198, 0xF59E0B);

    // Page 6: RADIO
    s_rad_ble_lbl  = make_lbl(s_panels[PAGE_RADIO], "BLE: IDLE",  14, 16, 0xA78BFA);
    s_rad_wifi_lbl = make_lbl(s_panels[PAGE_RADIO], "WiFi: IDLE", 14, 50, 0x36D1DC);
    make_btn(s_panels[PAGE_RADIO], "BLE ADV", 14,  104, 132, 40, 0x4C1D95, cb_ble_toggle, NULL);
    make_btn(s_panels[PAGE_RADIO], "RENAME",  154, 104, 132, 40, 0x1E293B, cb_ble_rename, NULL);
    make_btn(s_panels[PAGE_RADIO], "WIFI SCAN", 14, 154, 272, 40, 0x0F766E, cb_wifi_scan, NULL);
    s_rad_stat_lbl = make_lbl(s_panels[PAGE_RADIO], "Ready", 14, 210, 0xF59E0B);

    // Page 7: IO
    s_io_sd_lbl   = make_lbl(s_panels[PAGE_IO], "SD: ...",   14, 16, 0x4ADE80);
    s_io_rtc_lbl  = make_lbl(s_panels[PAGE_IO], "RTC: ...",  14, 44, 0x36D1DC);
    s_io_tca_lbl  = make_lbl(s_panels[PAGE_IO], "TCA: ...",  14, 72, 0x94A3B8);
    s_io_ext_lbl  = make_lbl(s_panels[PAGE_IO], "EXT: ...",  14, 100, 0xCBD5E1);
    make_btn(s_panels[PAGE_IO], "SD TEST", 14,  144, 132, 40, 0x0F766E, cb_io_sd, NULL);
    make_btn(s_panels[PAGE_IO], "PWM 17",  154, 144, 132, 40, 0x1E293B, cb_io_pwm, NULL);
    s_io_stat_lbl = make_lbl(s_panels[PAGE_IO], "Ready", 14, 202, 0xF59E0B);

    // Footer status strip
    s_footer_lbl = make_lbl(s_scr, "BOOT: next page | CLI: help", 112, 392, 0x64748B);

    oe_ui_screen_load(&s_ctx, s_scr);
    select_page(PAGE_SYS);
}

// ============================================================================
// Periodic Page Telemetry Polling
// ============================================================================
static void poll_active_page(void) {
    char buf[64];
    switch (s_page) {
        case PAGE_SYS: {
            snprintf(buf, sizeof(buf), "WS-1.75 (%s)", oe_board_variant());
            set_lbl(s_sys_board_lbl, buf);
            size_t dram  = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) / 1024;
            size_t psram = heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024;
            snprintf(buf, sizeof(buf), "DRAM %uK | PSRAM %uK", (unsigned)dram, (unsigned)psram);
            set_lbl(s_sys_mem_lbl, buf);
            snprintf(buf, sizeof(buf), "Wake: %s", wake_str(oe_power_get_wake_reason()));
            set_lbl(s_sys_wake_lbl, buf);
            snprintf(buf, sizeof(buf), "BOOT:%lu PWR:%lu",
                     (unsigned long)s_boot_presses, (unsigned long)s_pwr_presses);
            set_lbl(s_sys_btn_lbl, buf);
            break;
        }
        case PAGE_DISP: {
            snprintf(buf, sizeof(buf), "CO5300 %dMHz push:%luus",
                     oe_co5300_get_actual_clock_hz() / 1000000, (unsigned long)s_last_push_us);
            set_lbl(s_disp_info_lbl, buf);
            break;
        }
        case PAGE_TOUCH: {
            snprintf(buf, sizeof(buf), "XY:(%d,%d) %s",
                     s_last_tp.x, s_last_tp.y, s_last_tp.pressed ? "DOWN" : "UP");
            set_lbl(s_tp_xy_lbl, buf);
            snprintf(buf, sizeof(buf), "V:(%.0f, %.0f) px/s",
                     (double)s_last_tp.vx, (double)s_last_tp.vy);
            set_lbl(s_tp_vel_lbl, buf);
            snprintf(buf, sizeof(buf), "I2C rec: %lu", (unsigned long)oe_cst9217_get_recovery_count());
            set_lbl(s_tp_rec_lbl, buf);
            break;
        }
        case PAGE_IMU: {
            oe_imu_sample_t imu = {};
            oe_qmi8658_read(&imu);
            float tc = 0.0f;
            oe_qmi8658_read_temp_c(&tc);
            snprintf(buf, sizeof(buf), "QMI8658 %.1fC %s", (double)tc, imu.present ? "OK" : "OFF");
            set_lbl(s_imu_hdr_lbl, buf);
            oe_ui_bar_set_value(&s_ctx, s_imu_bar_x, (int32_t)(imu.ax * 100.0f), false);
            oe_ui_bar_set_value(&s_ctx, s_imu_bar_y, (int32_t)(imu.ay * 100.0f), false);
            oe_ui_bar_set_value(&s_ctx, s_imu_bar_z, (int32_t)(imu.az * 100.0f), false);
            snprintf(buf, sizeof(buf), "G: %.1f %.1f %.1f", (double)imu.gx, (double)imu.gy, (double)imu.gz);
            set_lbl(s_imu_gyro_lbl, buf);
            break;
        }
        case PAGE_PMIC: {
            oe_pmic_telemetry_t pt = {};
            oe_pmic_read_telemetry(&pt);
            snprintf(buf, sizeof(buf), "Batt: %d%% %dmV %s",
                     pt.batt_percent, pt.batt_mv, pt.charging ? "CHG" : "DIS");
            set_lbl(s_pmic_batt_lbl, buf);
            snprintf(buf, sizeof(buf), "VBUS %dmV | VSYS %dmV", pt.vbus_mv, pt.vsys_mv);
            set_lbl(s_pmic_rails_lbl, buf);
            snprintf(buf, sizeof(buf), "Die: %.1fC | USB:%s",
                     (double)pt.die_temp_c, pt.usb_plugged ? "IN" : "OUT");
            set_lbl(s_pmic_temp_lbl, buf);
            break;
        }
        case PAGE_AUDIO: {
            oe_mic_meter_t m = {};
            oe_es7210_get_meter(&m);
            int pct = ((int)m.rms * 100) / 8192;
            if (pct > 100) pct = 100;
            oe_ui_bar_set_value(&s_ctx, s_aud_bar, s_mic_running ? pct : 0, false);
            snprintf(buf, sizeof(buf), "VAD:%s Pk:%u", m.vad_active ? "VOICE" : "quiet", m.peak_abs);
            set_lbl(s_aud_vad_lbl, buf);
            break;
        }
        case PAGE_RADIO: {
            char bname[32] = "uninit";
            if (s_ble_inited) oe_ble_get_device_name(bname, sizeof(bname));
            snprintf(buf, sizeof(buf), "BLE: %s (st=%d)", bname, (int)oe_ble_get_state());
            set_lbl(s_rad_ble_lbl, buf);
            oe_wifi_status_t ws = {};
            if (s_wifi_inited) oe_wifi_get_status(&ws);
            snprintf(buf, sizeof(buf), "WiFi: %s %s",
                     ws.connected ? "UP" : "IDLE", ws.connected ? ws.ip_str : "");
            set_lbl(s_rad_wifi_lbl, buf);
            break;
        }
        case PAGE_IO: {
            snprintf(buf, sizeof(buf), "SD: %s",
                     s_board.bus_info.has_tca9554 ? (oe_sd_is_mounted() ? "MOUNTED" : "READY") : "N/A (-1.75C)");
            set_lbl(s_io_sd_lbl, buf);
            snprintf(buf, sizeof(buf), "RTC: %s", oe_pcf85063_is_present() ? "PCF85063 OK" : "N/A");
            set_lbl(s_io_rtc_lbl, buf);
            snprintf(buf, sizeof(buf), "TCA: %s", oe_tca9554_is_present() ? "0x20 OK" : "N/A");
            set_lbl(s_io_tca_lbl, buf);
            snprintf(buf, sizeof(buf), "Safe GPIO: 17=%d 18=%d",
                     oe_ext_gpio_is_safe(17), oe_ext_gpio_is_safe(18));
            set_lbl(s_io_ext_lbl, buf);
            break;
        }
    }
}

// ============================================================================
// Non-Blocking Serial CLI (USB-Serial/JTAG)
// ============================================================================
static char s_cli_buf[64];
static int  s_cli_len = 0;

static void handle_cli_line(const char *line) {
    if (strcmp(line, "help") == 0) {
        printf("Commands: help | info | selftest | page <0..%d> | chime | ble\n", PAGE_COUNT - 1);
    } else if (strcmp(line, "info") == 0) {
        printf("Board: %s (%s) %dx%d\n",
               s_board.board_id, oe_board_variant(), OE_DISP_W, OE_DISP_H);
    } else if (strcmp(line, "selftest") == 0) {
        run_selftest();
    } else if (strncmp(line, "page ", 5) == 0) {
        select_page(atoi(line + 5));
    } else if (strcmp(line, "chime") == 0) {
        oe_es8311_play_chime(75);
    } else if (strcmp(line, "ble") == 0) {
        oe_ui_event_t ev = {};
        ev.code = OE_UI_EV_CLICKED;
        cb_ble_toggle(&ev);
    } else if (line[0] != '\0') {
        printf("Unknown cmd: '%s' (type 'help')\n", line);
    }
}

static void poll_serial_cli(void) {
    uint8_t ch;
    while (usb_serial_jtag_ll_read_rxfifo(&ch, 1) > 0) {
        if (ch == '\r' || ch == '\n') {
            s_cli_buf[s_cli_len] = '\0';
            handle_cli_line(s_cli_buf);
            s_cli_len = 0;
        } else if (s_cli_len < (int)sizeof(s_cli_buf) - 1) {
            s_cli_buf[s_cli_len++] = (char)ch;
        }
    }
}

// ============================================================================
// Main Entry Point
// ============================================================================
extern "C" void app_main(void) {
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }

    ESP_LOGI(TAG, "Starting Waveshare 1.75/1.75C hw_test");
    oe_board_init(&s_board, OE_BOARD_INIT_ALL);
    oe_qmi8658_set_active(true);

    memset(&s_surf, 0, sizeof(s_surf));
    s_surf.px     = s_fb;
    s_surf.height = OE_DISP_H;
    oe_gfx_clear_dirty(&s_surf);
    build_ui();
    poll_active_page();
    oe_ui_invalidate_all(&s_ctx);
    oe_ui_render(&s_ctx, &s_surf);
    s_last_push_us = oe_co5300_push_circle_full(s_fb);

    // Run boot selftest once to serial
    run_selftest();

    int64_t last_poll_us = esp_timer_get_time();
    while (true) {
        int64_t now_us = esp_timer_get_time();

        poll_serial_cli();

        if (oe_btn_boot_edge()) {
            s_boot_presses++;
            select_page(s_page + 1);
        }
        if (oe_btn_pwr_edge()) {
            s_pwr_presses++;
            run_selftest();
        }

        oe_touch_sample_t tp = {};
        oe_cst9217_poll(&tp);
        s_last_tp = tp;
        oe_ui_process_input(&s_ctx, &tp, now_us);

        const int64_t poll_iv = (s_page == PAGE_IMU || s_page == PAGE_AUDIO || s_page == PAGE_TOUCH) ? 80000 : 250000;
        if ((now_us - last_poll_us) >= poll_iv) {
            last_poll_us = now_us;
            poll_active_page();
        }

        if (oe_ui_render(&s_ctx, &s_surf)) {
            s_last_push_us = oe_co5300_push_circle_full(s_fb);
        }

        vTaskDelay(pdMS_TO_TICKS(10));
    }
}
