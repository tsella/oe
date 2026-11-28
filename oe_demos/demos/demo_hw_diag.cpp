// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Demo 21: Hardware Testing & Status Console (g_demo_hw_diag, serial ']')
// Interactive 5-tab live diagnostics & self-test page exercising every hardware driver:
//   Tab 0 [SYS]  : Board variant, Wake reason, Heap/PSRAM, AXP2101 telemetry, PMIC IRQ, RTC, Chime
//   Tab 1 [IMU]  : QMI8658 6-axis live bars, die temp, Raise/Tap/Shake gesture FSM, FIFO test
//   Tab 2 [AUD]  : ES7210 dual-mic capture toggle, Q15 RMS/Peak/VAD meter, Gain, Beep
//   Tab 3 [WIFI] : Live Wi-Fi status, AP Scan + SSID picker, on-screen QWERTY password & Connect
//   Tab 4 [IO]   : NimBLE BLE 5.0 ADV toggle, MicroSD atomic R/W test, TCA9554 & safe expansion GPIOs
// Circular safe-area layout (x=88..378, y=68..392) so zero characters clip on the 466x466 round AMOLED.

#include "demo_registry.h"
#include "oe_ui.h"
#include "oe_co5300.h"
#include "oe_i2c_bus.h"
#include "oe_axp2101.h"
#include "oe_pcf85063.h"
#include "oe_tca9554.h"
#include "oe_btn.h"
#include "oe_pmic_fsm.h"
#include "oe_qmi8658.h"
#include "oe_qmi8658_fsm.h"
#include "oe_power.h"
#include "oe_es8311.h"
#include "oe_es7210.h"
#include "oe_wifi.h"
#include "oe_ble.h"
#include "oe_sd.h"
#include "oe_ext_io.h"

#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"
#include "freertos/task.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static EXT_RAM_BSS_ATTR oe_ui_ctx_t s_ctx;
static bool    s_ready        = false;
static bool    s_first_frame  = false;
static int     s_tab          = 0; // 0=SYS, 1=IMU, 2=AUD, 3=WIFI, 4=IO
static int64_t s_last_poll_us = 0;

// Subsystem state
static oe_batt_health_fsm_t s_batt_fsm;
static oe_imu_gesture_fsm_t s_gest_fsm;
static oe_imu_gesture_t     s_last_gest     = OE_IMU_GESTURE_NONE;
static uint32_t             s_gest_hits     = 0;
static bool                 s_mic_inited    = false;
static bool                 s_mic_capturing = false;
static int                  s_mic_gain_idx  = 2; // 24 dB
static const float          k_mic_gains[4]  = { 0.0f, 12.0f, 24.0f, 33.0f };
static bool                 s_ble_inited    = false;
static EXT_RAM_BSS_ATTR int16_t s_beep_pcm[1600];
static bool                 s_beep_ready    = false;

// Thread-safe Wi-Fi scan handoff from Wi-Fi task -> main UI loop
static portMUX_TYPE s_scan_mux = portMUX_INITIALIZER_UNLOCKED;
static char         s_scan_ssids[8][33];
static int          s_scan_count   = 0;
static int          s_scan_idx     = 0;
static bool         s_scan_updated = false;

static char s_sys_msg[40]  = "Tap PMIC / RTC / SPK";
static char s_imu_msg[40]  = "Tilt, tap or shake";
static char s_aud_msg[40]  = "Tap MIC ON (ES7210)";
static char s_wifi_msg[40] = "Tap SCAN or type SSID";
static char s_io_msg[40]   = "Tap BLE or SD TEST";

// UI handles
static oe_ui_obj_t *s_scr         = NULL;
static oe_ui_obj_t *s_tab_btns[5] = {};
static oe_ui_obj_t *s_panels[5]   = {};
static oe_ui_obj_t *s_kb          = NULL;

// Tab 0 (SYS)
static oe_ui_obj_t *s_sys_board   = NULL;
static oe_ui_obj_t *s_sys_mem     = NULL;
static oe_ui_obj_t *s_sys_batt    = NULL;
static oe_ui_obj_t *s_sys_rails   = NULL;
static oe_ui_obj_t *s_sys_status  = NULL;

// Tab 1 (IMU)
static oe_ui_obj_t *s_imu_vals    = NULL;
static oe_ui_obj_t *s_imu_bar_x   = NULL;
static oe_ui_obj_t *s_imu_bar_y   = NULL;
static oe_ui_obj_t *s_imu_bar_z   = NULL;
static oe_ui_obj_t *s_imu_gest    = NULL;
static oe_ui_obj_t *s_imu_status  = NULL;

// Tab 2 (AUD)
static oe_ui_obj_t *s_aud_state    = NULL;
static oe_ui_obj_t *s_aud_bar      = NULL;
static oe_ui_obj_t *s_aud_vad      = NULL;
static oe_ui_obj_t *s_aud_mic_btn  = NULL;
static oe_ui_obj_t *s_aud_gain_btn = NULL;
static oe_ui_obj_t *s_aud_status   = NULL;

// Tab 3 (WIFI)
static oe_ui_obj_t *s_wifi_state  = NULL;
static oe_ui_obj_t *s_wifi_ssid   = NULL;
static oe_ui_obj_t *s_wifi_pass   = NULL;
static oe_ui_obj_t *s_wifi_status = NULL;

// Tab 4 (IO)
static oe_ui_obj_t *s_io_ble      = NULL;
static oe_ui_obj_t *s_io_sd       = NULL;
static oe_ui_obj_t *s_io_ext      = NULL;
static oe_ui_obj_t *s_io_tca      = NULL;
static oe_ui_obj_t *s_io_status   = NULL;

static const oe_gfx_rect_t k_bot_chrome = { 0, 416, (int16_t)(OE_DISP_W - 1), (int16_t)(OE_DISP_H - 1) };

static void set_lbl(oe_ui_obj_t *o, const char *txt) {
    if (!o || !txt) return;
    if (strcmp(o->data.text, txt) != 0) {
        snprintf(o->data.text, sizeof(o->data.text), "%s", txt);
        oe_ui_invalidate(&s_ctx, o);
    }
}

static const char *wake_reason_str(oe_wake_reason_t r) {
    switch (r) {
        case OE_WAKE_COLD_BOOT: return "COLD";
        case OE_WAKE_BUTTON:    return "BTN";
        case OE_WAKE_TOUCH:     return "TOUCH";
        case OE_WAKE_TIMER:     return "TMR";
        default:                return "OTH";
    }
}

void demo_hw_diag_on_wifi_scan(const char *newline_ssids, int unique_count, void *user_ctx) {
    (void)user_ctx;
    portENTER_CRITICAL(&s_scan_mux);
    s_scan_count = 0;
    s_scan_idx   = 0;
    if (newline_ssids && unique_count > 0) {
        const char *p = newline_ssids;
        while (*p && s_scan_count < 8) {
            const char *nl = strchr(p, '\n');
            size_t len = nl ? (size_t)(nl - p) : strlen(p);
            if (len > 0) {
                if (len > 32) len = 32;
                memcpy(s_scan_ssids[s_scan_count], p, len);
                s_scan_ssids[s_scan_count][len] = '\0';
                s_scan_count++;
            }
            if (!nl) break;
            p = nl + 1;
        }
    }
    s_scan_updated = true;
    portEXIT_CRITICAL(&s_scan_mux);
}

static void select_tab(int idx) {
    if (idx < 0 || idx > 4) return;
    if (s_kb) oe_ui_keyboard_close(&s_ctx, s_kb);
    s_tab = idx;
    for (int i = 0; i < 5; i++) {
        if (s_panels[i]) oe_ui_set_visible(&s_ctx, s_panels[i], i == s_tab);
        if (s_tab_btns[i]) {
            s_tab_btns[i]->style.bg_color   = (i == s_tab) ? oe_ui_hex(0x36D1DC) : oe_ui_hex(0x161E2E);
            s_tab_btns[i]->style.text_color = (i == s_tab) ? oe_ui_hex(0x060A10) : oe_ui_hex(0x94A3B8);
            oe_ui_invalidate(&s_ctx, s_tab_btns[i]);
        }
    }
    s_last_poll_us = 0;
}

// ---- Callbacks ----
static void cb_tab(const oe_ui_event_t *ev) {
    if (ev && ev->code == OE_UI_EV_CLICKED) select_tab((int)(intptr_t)ev->user_data);
}

static void cb_sys_pmic_irq(const oe_ui_event_t *ev) {
    if (!ev || ev->code != OE_UI_EV_CLICKED) return;
    oe_pmic_irq_events_t irq = {};
    esp_err_t err = oe_pmic_poll_irq(&irq);
    if (err != ESP_OK) {
        snprintf(s_sys_msg, sizeof(s_sys_msg), "IRQ err: %s", esp_err_to_name(err));
    } else {
        snprintf(s_sys_msg, sizeof(s_sys_msg), "USB:%d/%d PWR:%d CHG:%d LO:%d",
                 (int)irq.vbus_insert, (int)irq.vbus_remove,
                 (int)irq.pwr_short, (int)irq.chg_done, (int)irq.batt_low);
    }
    set_lbl(s_sys_status, s_sys_msg);
}

static void cb_sys_rtc(const oe_ui_event_t *ev) {
    if (!ev || ev->code != OE_UI_EV_CLICKED) return;
    const oe_board_info_t *bi = oe_board_get_info();
    if (!bi || !bi->has_pcf85063) {
        snprintf(s_sys_msg, sizeof(s_sys_msg), "RTC: N/A on -1.75C");
    } else {
        bool af = false, tf = false;
        oe_rtc_poll_irq(&af, &tf);
        time_t now = time(NULL);
        struct tm t = {};
        gmtime_r(&now, &t);
        snprintf(s_sys_msg, sizeof(s_sys_msg), "RTC %02d:%02d:%02d af=%d tf=%d",
                 t.tm_hour, t.tm_min, t.tm_sec, (int)af, (int)tf);
    }
    set_lbl(s_sys_status, s_sys_msg);
}

static void cb_chime(const oe_ui_event_t *ev) {
    if (!ev || ev->code != OE_UI_EV_CLICKED) return;
    if (!s_beep_ready) {
        // Synthesize a non-blocking 100 ms two-tone chime (880 Hz -> 1320 Hz @ 16 kHz)
        constexpr float kTwoPi = 6.2831853f;
        for (int i = 0; i < 1600; ++i) {
            float freq = (i < 800) ? 880.0f : 1320.0f;
            float local = (i < 800) ? (float)i : (float)(i - 800);
            float env = 1.0f - (local / 800.0f);
            float s = sinf(kTwoPi * freq * ((float)i / 16000.0f)) * env * 18000.0f;
            s_beep_pcm[i] = (int16_t)s;
        }
        s_beep_ready = true;
    }
    esp_err_t err = oe_es8311_async_pcm(s_beep_pcm, 1600, 72);
    const char *msg = (err == ESP_OK) ? "Speaker chime OK!" : "Audio busy/err";
    if ((int)(intptr_t)ev->user_data == 0) {
        snprintf(s_sys_msg, sizeof(s_sys_msg), "%s", msg);
        set_lbl(s_sys_status, s_sys_msg);
    } else {
        snprintf(s_aud_msg, sizeof(s_aud_msg), "%s", msg);
        set_lbl(s_aud_status, s_aud_msg);
    }
}

static void cb_imu_fifo(const oe_ui_event_t *ev) {
    if (!ev || ev->code != OE_UI_EV_CLICKED) return;
    esp_err_t err = oe_qmi8658_fifo_enable(16);
    if (err != ESP_OK) {
        snprintf(s_imu_msg, sizeof(s_imu_msg), "FIFO err: %s", esp_err_to_name(err));
    } else {
        // Allow ~6 samples to accumulate at 250 Hz before draining FIFO
        vTaskDelay(pdMS_TO_TICKS(25));
        oe_imu_raw_sample_t buf[16];
        size_t got = 0;
        esp_err_t rerr = oe_qmi8658_fifo_read(buf, 16, &got);
        oe_qmi8658_fifo_disable();
        if (rerr != ESP_OK) {
            snprintf(s_imu_msg, sizeof(s_imu_msg), "FIFO rd: %s", esp_err_to_name(rerr));
        } else {
            snprintf(s_imu_msg, sizeof(s_imu_msg), "FIFO OK (%u smp)", (unsigned)got);
        }
    }
    set_lbl(s_imu_status, s_imu_msg);
}

static void cb_imu_reset(const oe_ui_event_t *ev) {
    if (!ev || ev->code != OE_UI_EV_CLICKED) return;
    oe_imu_gesture_fsm_init(&s_gest_fsm);
    s_last_gest = OE_IMU_GESTURE_NONE;
    s_gest_hits = 0;
    snprintf(s_imu_msg, sizeof(s_imu_msg), "Counters reset");
    set_lbl(s_imu_status, s_imu_msg);
}

static char s_ble_name[20] = "BT_OE_0000";
static uint16_t s_ble_aud_seq = 0;

// Lightweight Core 0 capture callback: when a paired BLE peer subscribes to the
// Audio/Mic GATT stream (6e400004-...), decimate 16 kHz mic PCM 2:1 -> 8 kHz mono
// and push [uint16_t seq, uint16_t rate_hz, int16_t pcm...] over BLE notifications.
static void cb_mic_ble_stream(const int16_t *pcm, size_t frames, int channels,
                              const oe_mic_meter_t *meter, void *user_ctx) {
    (void)meter;
    (void)user_ctx;
    if (!pcm || frames < 2 || channels < 1 || !oe_ble_is_audio_subscribed()) return;

    uint16_t mtu = oe_ble_get_mtu();
    size_t max_bytes = (mtu > 7u) ? (size_t)(mtu - 3u) : 20u;
    if (max_bytes > 244u) max_bytes = 244u;
    size_t max_samples = (max_bytes - 4u) / sizeof(int16_t);
    size_t out_samples = frames / 2u;
    if (out_samples > max_samples) out_samples = max_samples;
    if (out_samples == 0u) return;

    uint8_t pkt[244];
    uint16_t seq = s_ble_aud_seq++;
    uint16_t rate_hz = 8000u;
    pkt[0] = (uint8_t)(seq & 0xFFu);
    pkt[1] = (uint8_t)(seq >> 8);
    pkt[2] = (uint8_t)(rate_hz & 0xFFu);
    pkt[3] = (uint8_t)(rate_hz >> 8);
    int16_t *dst = (int16_t *)(pkt + 4);
    for (size_t i = 0; i < out_samples; ++i) {
        int32_t s0 = pcm[(i * 2u) * (size_t)channels];
        int32_t s1 = pcm[(i * 2u + 1u) * (size_t)channels];
        dst[i] = (int16_t)((s0 + s1) >> 1);
    }
    (void)oe_ble_notify_audio(pkt, 4u + out_samples * sizeof(int16_t));
}

static void cb_mic_toggle(const oe_ui_event_t *ev) {
    if (!ev || ev->code != OE_UI_EV_CLICKED) return;
    if (!s_mic_inited) {
        esp_err_t err = oe_es7210_init();
        if (err != ESP_OK) {
            snprintf(s_aud_msg, sizeof(s_aud_msg), "ES7210: %s", esp_err_to_name(err));
            set_lbl(s_aud_status, s_aud_msg);
            return;
        }
        oe_es7210_set_gain_db(OE_MIC_CH1_MASK | OE_MIC_CH2_MASK, k_mic_gains[s_mic_gain_idx]);
        s_mic_inited = true;
    }
    if (!s_mic_capturing) {
        esp_err_t err = oe_es7210_start_capture(cb_mic_ble_stream, NULL);
        if (err == ESP_OK) {
            s_mic_capturing = true;
            set_lbl(s_aud_mic_btn, "STOP");
            snprintf(s_aud_msg, sizeof(s_aud_msg), "Mic ON @ 16kHz");
        } else {
            snprintf(s_aud_msg, sizeof(s_aud_msg), "Cap err: %s", esp_err_to_name(err));
        }
    } else {
        oe_es7210_stop_capture();
        s_mic_capturing = false;
        set_lbl(s_aud_mic_btn, "MIC ON");
        snprintf(s_aud_msg, sizeof(s_aud_msg), "ES7210 STANDBY");
    }
    set_lbl(s_aud_status, s_aud_msg);
}

static void cb_mic_gain(const oe_ui_event_t *ev) {
    if (!ev || ev->code != OE_UI_EV_CLICKED) return;
    s_mic_gain_idx = (s_mic_gain_idx + 1) % 4;
    char gbuf[20];
    snprintf(gbuf, sizeof(gbuf), "%d dB", (int)k_mic_gains[s_mic_gain_idx]);
    set_lbl(s_aud_gain_btn, gbuf);
    if (s_mic_inited) {
        oe_es7210_set_gain_db(OE_MIC_CH1_MASK | OE_MIC_CH2_MASK, k_mic_gains[s_mic_gain_idx]);
    }
    snprintf(s_aud_msg, sizeof(s_aud_msg), "Mic gain -> %d dB", (int)k_mic_gains[s_mic_gain_idx]);
    set_lbl(s_aud_status, s_aud_msg);
}

static void cb_open_kb(const oe_ui_event_t *ev) {
    if (!ev || ev->code != OE_UI_EV_CLICKED || !s_kb || !ev->target) return;
    oe_ui_keyboard_open(&s_ctx, s_kb, ev->target);
}

static void cb_wifi_scan(const oe_ui_event_t *ev) {
    if (!ev || ev->code != OE_UI_EV_CLICKED) return;
    if (oe_wifi_start_manual_scan()) {
        snprintf(s_wifi_msg, sizeof(s_wifi_msg), "Scanning APs...");
    } else {
        snprintf(s_wifi_msg, sizeof(s_wifi_msg), "Scan busy");
    }
    set_lbl(s_wifi_status, s_wifi_msg);
}

static void cb_wifi_next_ap(const oe_ui_event_t *ev) {
    if (!ev || ev->code != OE_UI_EV_CLICKED) return;
    portENTER_CRITICAL(&s_scan_mux);
    if (s_scan_count > 0) {
        s_scan_idx = (s_scan_idx + 1) % s_scan_count;
        char chosen[33];
        memcpy(chosen, s_scan_ssids[s_scan_idx], sizeof(chosen));
        int idx = s_scan_idx, cnt = s_scan_count;
        portEXIT_CRITICAL(&s_scan_mux);
        oe_ui_text_input_set_text(&s_ctx, s_wifi_ssid, chosen);
        snprintf(s_wifi_msg, sizeof(s_wifi_msg), "AP %d/%d selected", idx + 1, cnt);
        set_lbl(s_wifi_status, s_wifi_msg);
    } else {
        portEXIT_CRITICAL(&s_scan_mux);
        snprintf(s_wifi_msg, sizeof(s_wifi_msg), "Tap SCAN first");
        set_lbl(s_wifi_status, s_wifi_msg);
    }
}

static void cb_wifi_join(const oe_ui_event_t *ev) {
    if (!ev || ev->code != OE_UI_EV_CLICKED) return;
    if (s_kb) oe_ui_keyboard_close(&s_ctx, s_kb);
    const char *ssid = oe_ui_text_input_get_text(s_wifi_ssid);
    const char *pass = oe_ui_text_input_get_text(s_wifi_pass);
    if (!ssid || !ssid[0]) {
        snprintf(s_wifi_msg, sizeof(s_wifi_msg), "Enter or scan SSID");
        set_lbl(s_wifi_status, s_wifi_msg);
        return;
    }
    oe_wifi_connect_credentials(ssid, pass ? pass : "");
    if (s_wifi_pass) {
        memset(s_wifi_pass->data.text, 0, sizeof(s_wifi_pass->data.text));
        oe_ui_text_input_set_text(&s_ctx, s_wifi_pass, "");
    }
    snprintf(s_wifi_msg, sizeof(s_wifi_msg), "Joining %.18s...", ssid);
    set_lbl(s_wifi_status, s_wifi_msg);
}

static void cb_ble_toggle(const oe_ui_event_t *ev) {
    if (!ev || ev->code != OE_UI_EV_CLICKED) return;
    if (!s_ble_inited) {
        if (oe_ble_format_mac_name("BT_OE_", s_ble_name, sizeof(s_ble_name)) != ESP_OK) {
            snprintf(s_ble_name, sizeof(s_ble_name), "BT_OE_0000");
        }
        oe_ble_cfg_t cfg = OE_BLE_CFG_DEFAULT();
        cfg.device_name   = s_ble_name;
        cfg.power_profile = OE_BLE_PWR_PERF;
        cfg.appearance    = OE_BLE_APPEARANCE_HEADSET;
        esp_err_t err = oe_ble_init(&cfg);
        if (err != ESP_OK) {
            snprintf(s_io_msg, sizeof(s_io_msg), "BLE: %s", esp_err_to_name(err));
            set_lbl(s_io_status, s_io_msg);
            return;
        }
        s_ble_inited = true;
    }
    oe_ble_state_t st = oe_ble_get_state();
    if (st == OE_BLE_ST_CONNECTED) {
        esp_err_t err = oe_ble_disconnect();
        snprintf(s_io_msg, sizeof(s_io_msg), "BLE disc: %s", esp_err_to_name(err));
    } else if (st == OE_BLE_ST_ADVERTISING) {
        esp_err_t err = oe_ble_stop_advertising();
        if (err == ESP_OK) {
            snprintf(s_io_msg, sizeof(s_io_msg), "BLE ADV stopped");
        } else {
            snprintf(s_io_msg, sizeof(s_io_msg), "BLE stop: %s", esp_err_to_name(err));
        }
    } else {
        esp_err_t err = oe_ble_start_advertising();
        if (err == ESP_OK) {
            snprintf(s_io_msg, sizeof(s_io_msg), "ADV: %s (Mic)", s_ble_name);
        } else {
            snprintf(s_io_msg, sizeof(s_io_msg), "BLE ADV: %s", esp_err_to_name(err));
        }
    }
    set_lbl(s_io_status, s_io_msg);
}

static void cb_sd_test(const oe_ui_event_t *ev) {
    if (!ev || ev->code != OE_UI_EV_CLICKED) return;
    esp_err_t err = oe_sd_is_mounted() ? ESP_OK : oe_sd_mount();
    if (err == ESP_ERR_NOT_SUPPORTED) {
        snprintf(s_io_msg, sizeof(s_io_msg), "SD: N/A (-1.75C)");
    } else if (err != ESP_OK) {
        snprintf(s_io_msg, sizeof(s_io_msg), "SD: %s", esp_err_to_name(err));
    } else {
        const char *payload = "oe_hw_diag_ok";
        char rbuf[32] = {};
        size_t rlen = 0;
        esp_err_t werr = oe_sd_write_file_atomic("oe_diag.txt", payload, strlen(payload));
        esp_err_t rerr = (werr == ESP_OK) ? oe_sd_read_file("oe_diag.txt", rbuf, sizeof(rbuf) - 1, &rlen) : werr;
        if (rerr == ESP_OK && strcmp(rbuf, payload) == 0) {
            snprintf(s_io_msg, sizeof(s_io_msg), "SD PASS: atomic R/W");
        } else {
            snprintf(s_io_msg, sizeof(s_io_msg), "SD err: %s", esp_err_to_name(rerr));
        }
    }
    set_lbl(s_io_status, s_io_msg);
}

// ---- UI Construction (Circular Safe Area: x=88..378, y=68..392) ----
static oe_ui_obj_t *make_btn(oe_ui_obj_t *parent, const char *txt, int16_t x, int16_t y, int16_t w, int16_t h,
                             uint32_t bg_hex, oe_ui_event_cb_t cb, void *user) {
    oe_ui_obj_t *b = oe_ui_button_create(&s_ctx, parent, txt, w, h);
    if (!b) return NULL;
    oe_ui_set_pos(&s_ctx, b, x, y);
    b->style.bg_color   = oe_ui_hex(bg_hex);
    b->style.text_color = oe_ui_hex(0xF8FAFC);
    b->style.radius     = 14;
    b->style.font       = &oe_font_ui_15;
    oe_ui_set_event_cb(b, cb, user);
    return b;
}

static oe_ui_obj_t *make_lbl(oe_ui_obj_t *parent, const char *txt, int16_t x, int16_t y, uint32_t col_hex) {
    oe_ui_obj_t *l = oe_ui_label_create(&s_ctx, parent, txt);
    if (!l) return NULL;
    oe_ui_set_pos(&s_ctx, l, x, y);
    l->style.text_color = oe_ui_hex(col_hex);
    l->style.font       = &oe_font_ui_15;
    return l;
}

static void build_ui(void) {
    oe_ui_ctx_init(&s_ctx, OE_DISP_W, OE_DISP_H);
    s_scr = oe_ui_screen_create(&s_ctx);
    s_scr->style.bg_color = oe_ui_hex(0x060A10);

    // 5 compact tab pills inside upper chord (5 * 54 + 4 * 4 = 286px, x=90..376)
    static const char *k_tabs[5] = { "SYS", "IMU", "AUD", "WIFI", "IO" };
    for (int i = 0; i < 5; i++) {
        int16_t bx = (int16_t)(90 + i * 58);
        s_tab_btns[i] = make_btn(s_scr, k_tabs[i], bx, 68, 54, 30, 0x161E2E, cb_tab, (void *)(intptr_t)i);
        if (s_tab_btns[i]) s_tab_btns[i]->style.radius = 15;
    }

    // 5 swappable content panels centered strictly inside the circular safe ring (w=292, h=276)
    for (int i = 0; i < 5; i++) {
        s_panels[i] = oe_ui_card_create(&s_ctx, s_scr, 292, 276);
        oe_ui_set_pos(&s_ctx, s_panels[i], 87, 108);
        s_panels[i]->style.bg_color     = oe_ui_hex(0x0D1320);
        s_panels[i]->style.border_color = oe_ui_hex(0x1E293B);
        s_panels[i]->style.border_width = 1;
        s_panels[i]->style.radius       = 22;
    }

    // ---- Tab 0: SYS ----
    s_sys_board  = make_lbl(s_panels[0], "Board: ...", 14, 14, 0x36D1DC);
    s_sys_mem    = make_lbl(s_panels[0], "RAM: ...",   14, 42, 0xCBD5E1);
    s_sys_batt   = make_lbl(s_panels[0], "Batt: ...",  14, 70, 0x4ADE80);
    s_sys_rails  = make_lbl(s_panels[0], "VBUS: ...",  14, 98, 0x94A3B8);
    make_btn(s_panels[0], "PMIC",  14,  140, 84, 38, 0x1E293B, cb_sys_pmic_irq, NULL);
    make_btn(s_panels[0], "RTC",   104, 140, 84, 38, 0x1E293B, cb_sys_rtc, NULL);
    make_btn(s_panels[0], "CHIME", 194, 140, 84, 38, 0x0F766E, cb_chime, (void *)0);
    s_sys_status = make_lbl(s_panels[0], s_sys_msg, 14, 198, 0xF59E0B);

    // ---- Tab 1: IMU ----
    s_imu_vals = make_lbl(s_panels[1], "QMI8658: ...", 14, 14, 0x36D1DC);
    make_lbl(s_panels[1], "AX", 14, 42, 0x94A3B8);
    s_imu_bar_x = oe_ui_bar_create(&s_ctx, s_panels[1], 224, 14, -200, 200, 0);
    oe_ui_set_pos(&s_ctx, s_imu_bar_x, 52, 44);
    s_imu_bar_x->style.accent_color = oe_ui_hex(0x36D1DC);

    make_lbl(s_panels[1], "AY", 14, 68, 0x94A3B8);
    s_imu_bar_y = oe_ui_bar_create(&s_ctx, s_panels[1], 224, 14, -200, 200, 0);
    oe_ui_set_pos(&s_ctx, s_imu_bar_y, 52, 70);
    s_imu_bar_y->style.accent_color = oe_ui_hex(0x4ADE80);

    make_lbl(s_panels[1], "AZ", 14, 94, 0x94A3B8);
    s_imu_bar_z = oe_ui_bar_create(&s_ctx, s_panels[1], 224, 14, -200, 200, 100);
    oe_ui_set_pos(&s_ctx, s_imu_bar_z, 52, 96);
    s_imu_bar_z->style.accent_color = oe_ui_hex(0xF59E0B);

    s_imu_gest = make_lbl(s_panels[1], "Gest: NONE (0)", 14, 124, 0xE2E8F0);
    make_btn(s_panels[1], "FIFO",  14,  158, 128, 38, 0x1E293B, cb_imu_fifo, NULL);
    make_btn(s_panels[1], "RESET", 150, 158, 128, 38, 0x1E293B, cb_imu_reset, NULL);
    s_imu_status = make_lbl(s_panels[1], s_imu_msg, 14, 210, 0xF59E0B);

    // ---- Tab 2: AUD ----
    s_aud_state = make_lbl(s_panels[2], "ES7210: IDLE", 14, 14, 0x36D1DC);
    make_lbl(s_panels[2], "MIC RMS", 14, 46, 0x94A3B8);
    s_aud_bar = oe_ui_bar_create(&s_ctx, s_panels[2], 264, 20, 0, 100, 0);
    oe_ui_set_pos(&s_ctx, s_aud_bar, 14, 70);
    s_aud_bar->style.accent_color = oe_ui_hex(0x4ADE80);
    s_aud_vad = make_lbl(s_panels[2], "VAD: quiet · Pk 0", 14, 104, 0xCBD5E1);
    s_aud_mic_btn  = make_btn(s_panels[2], "MIC ON", 14,  144, 84, 38, 0x0F766E, cb_mic_toggle, NULL);
    s_aud_gain_btn = make_btn(s_panels[2], "24 dB",  104, 144, 84, 38, 0x1E293B, cb_mic_gain, NULL);
    make_btn(s_panels[2],                  "BEEP",   194, 144, 84, 38, 0x7C3AED, cb_chime, (void *)1);
    s_aud_status = make_lbl(s_panels[2], s_aud_msg, 14, 198, 0xF59E0B);

    // ---- Tab 3: WIFI (Interactive Scan + SSID + Password + Keyboard + Join) ----
    s_wifi_state = make_lbl(s_panels[3], "WiFi: ...", 14, 12, 0x36D1DC);
    s_wifi_ssid = oe_ui_text_input_create(&s_ctx, s_panels[3], 264, 36, "SSID (tap/SCAN)");
    oe_ui_set_pos(&s_ctx, s_wifi_ssid, 14, 42);
    oe_ui_set_event_cb(s_wifi_ssid, cb_open_kb, NULL);

    s_wifi_pass = oe_ui_text_input_create(&s_ctx, s_panels[3], 264, 36, "Password");
    oe_ui_set_pos(&s_ctx, s_wifi_pass, 14, 88);
    oe_ui_text_input_set_password(&s_ctx, s_wifi_pass, true);
    oe_ui_set_event_cb(s_wifi_pass, cb_open_kb, NULL);

    make_btn(s_panels[3], "SCAN", 14,  136, 84, 38, 0x1E293B, cb_wifi_scan, NULL);
    make_btn(s_panels[3], "NEXT", 104, 136, 84, 38, 0x1E293B, cb_wifi_next_ap, NULL);
    make_btn(s_panels[3], "JOIN", 194, 136, 84, 38, 0x0F766E, cb_wifi_join, NULL);
    s_wifi_status = make_lbl(s_panels[3], s_wifi_msg, 14, 192, 0xF59E0B);

    // ---- Tab 4: IO (BLE, MicroSD, Expansion) ----
    s_io_ble = make_lbl(s_panels[4], "BLE: ...",  14, 14, 0xA78BFA);
    s_io_sd  = make_lbl(s_panels[4], "SD: ...",   14, 42, 0x4ADE80);
    s_io_tca = make_lbl(s_panels[4], "TCA: ...",  14, 70, 0x94A3B8);
    s_io_ext = make_lbl(s_panels[4], "GPIO: ...", 14, 98, 0xCBD5E1);
    make_btn(s_panels[4], "BLE ADV", 14,  140, 128, 38, 0x4C1D95, cb_ble_toggle, NULL);
    make_btn(s_panels[4], "SD TEST", 150, 140, 128, 38, 0x0F766E, cb_sd_test, NULL);
    s_io_status = make_lbl(s_panels[4], s_io_msg, 14, 198, 0xF59E0B);

    // Shared on-screen QWERTY keyboard overlay (closed until SSID or Password tapped)
    s_kb = oe_ui_keyboard_create(&s_ctx, s_scr);

    oe_ui_screen_load(&s_ctx, s_scr);
    select_tab(s_tab);
}

static void poll_active_tab(int64_t now_us) {
    char buf[64];

    // Apply any completed Wi-Fi scan results safely on main thread
    bool got_scan = false;
    char first_ssid[33] = {};
    int  cnt = 0;
    portENTER_CRITICAL(&s_scan_mux);
    if (s_scan_updated) {
        s_scan_updated = false;
        got_scan = true;
        cnt = s_scan_count;
        if (cnt > 0) memcpy(first_ssid, s_scan_ssids[0], sizeof(first_ssid));
    }
    portEXIT_CRITICAL(&s_scan_mux);
    if (got_scan) {
        if (cnt > 0) {
            oe_ui_text_input_set_text(&s_ctx, s_wifi_ssid, first_ssid);
            snprintf(s_wifi_msg, sizeof(s_wifi_msg), "Found %d APs (NEXT)", cnt);
        } else {
            snprintf(s_wifi_msg, sizeof(s_wifi_msg), "No APs found");
        }
        set_lbl(s_wifi_status, s_wifi_msg);
    }

    if (s_tab == 0) {
        const oe_board_info_t *bi = oe_board_get_info();
        snprintf(buf, sizeof(buf), "%s · Wk:%s · M:%d",
                 (bi && bi->has_tca9554) ? "1.75" : "1.75C",
                 wake_reason_str(oe_power_get_wake_reason()),
                 bi ? (int)bi->i2s_mclk_gpio : -1);
        set_lbl(s_sys_board, buf);

        size_t dram_kb  = heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024;
        size_t psram_kb = heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024;
        snprintf(buf, sizeof(buf), "DRAM %uK · PS %uK", (unsigned)dram_kb, (unsigned)psram_kb);
        set_lbl(s_sys_mem, buf);

        oe_pmic_telemetry_t pm = {};
        oe_pmic_read_telemetry(&pm);
        oe_batt_health_t bh = oe_batt_health_fsm_step(&s_batt_fsm, pm.batt_percent, pm.die_temp_c, pm.valid);
        snprintf(buf, sizeof(buf), "Bat %d%% %dmV %s",
                 pm.batt_percent, pm.batt_mv,
                 pm.charging ? "CHG" : (pm.usb_plugged ? "USB" : oe_batt_health_name(bh)));
        set_lbl(s_sys_batt, buf);

        snprintf(buf, sizeof(buf), "USB %dmV · %.1fC", pm.vbus_mv, pm.die_temp_c);
        set_lbl(s_sys_rails, buf);
    } else if (s_tab == 1) {
        oe_imu_sample_t imu = {};
        bool ok = oe_qmi8658_read(&imu);
        float temp_c = 0.0f;
        bool tok = (oe_qmi8658_read_temp_c(&temp_c) == ESP_OK);
        if (ok) {
            oe_ui_bar_set_value(&s_ctx, s_imu_bar_x, (int32_t)(imu.ax * 100.0f), false);
            oe_ui_bar_set_value(&s_ctx, s_imu_bar_y, (int32_t)(imu.ay * 100.0f), false);
            oe_ui_bar_set_value(&s_ctx, s_imu_bar_z, (int32_t)(imu.az * 100.0f), false);
            oe_imu_gesture_t g = oe_imu_gesture_fsm_step(&s_gest_fsm, imu.ax, imu.ay, imu.az,
                                                         (uint32_t)(now_us / 1000));
            if (g != OE_IMU_GESTURE_NONE) {
                s_last_gest = g;
                s_gest_hits++;
            }
            snprintf(buf, sizeof(buf), "Gest: %s (%lu)",
                     oe_imu_gesture_name(s_last_gest), (unsigned long)s_gest_hits);
            set_lbl(s_imu_gest, buf);
            snprintf(buf, sizeof(buf), "IMU %.1fC · Shk %.2fg", tok ? temp_c : 0.0f, imu.shake);
        } else {
            snprintf(buf, sizeof(buf), "QMI8658 standby");
        }
        set_lbl(s_imu_vals, buf);
    } else if (s_tab == 2) {
        oe_mic_meter_t m = {};
        oe_es7210_get_meter(&m);
        snprintf(buf, sizeof(buf), "ES7210: %s (%lu)",
                 s_mic_capturing ? "ON" : (s_mic_inited ? "STBY" : "IDLE"),
                 (unsigned long)m.blocks_processed);
        set_lbl(s_aud_state, buf);
        int32_t pct = (int32_t)((uint32_t)m.rms * 100u / 12000u);
        if (pct > 100) pct = 100;
        oe_ui_bar_set_value(&s_ctx, s_aud_bar, pct, false);
        snprintf(buf, sizeof(buf), "VAD:%s RMS:%u Pk:%u",
                 m.vad_active ? "YES" : "no", (unsigned)m.rms, (unsigned)m.peak_abs);
        set_lbl(s_aud_vad, buf);
    } else if (s_tab == 3) {
        oe_wifi_status_t ws = {};
        oe_wifi_get_status(&ws);
        if (ws.connected) {
            snprintf(buf, sizeof(buf), "IP %s (%ddB)", ws.ip_str, ws.rssi);
        } else {
            snprintf(buf, sizeof(buf), "WiFi: %s", ws.sleeping ? "SLEEP" : "OFFLINE");
        }
        set_lbl(s_wifi_state, buf);
    } else if (s_tab == 4) {
        snprintf(buf, sizeof(buf), "BLE: %s (MTU %u)",
                 oe_ble_fsm_state_str(oe_ble_get_state()), (unsigned)oe_ble_get_mtu());
        set_lbl(s_io_ble, buf);

        oe_sd_info_t sdi = {};
        if (oe_sd_is_mounted() && oe_sd_get_info(&sdi) == ESP_OK) {
            snprintf(buf, sizeof(buf), "SD: %lu/%lu MB",
                     (unsigned long)sdi.free_mb, (unsigned long)sdi.total_mb);
        } else {
            const oe_board_info_t *bi = oe_board_get_info();
            snprintf(buf, sizeof(buf), "SD: %s",
                     (bi && bi->has_tca9554) ? "UNMOUNTED" : "N/A (-1.75C)");
        }
        set_lbl(s_io_sd, buf);

        uint8_t tca_mask = 0;
        if (oe_tca9554_read_all(&tca_mask) == ESP_OK) {
            snprintf(buf, sizeof(buf), "TCA9554: 0x%02X", tca_mask);
        } else {
            snprintf(buf, sizeof(buf), "TCA9554: N/A (-1.75C)");
        }
        set_lbl(s_io_tca, buf);

        snprintf(buf, sizeof(buf), "Safe GPIO: 17,18%s", oe_ext_gpio_is_safe(16) ? ",16" : "");
        set_lbl(s_io_ext, buf);
    }
}

static void hw_diag_on_enter(oe_gfx_surface_t *s, const demo_sys_ctx_t *sys) {
    if (!s || !s->px) return;
    oe_batt_health_fsm_init(&s_batt_fsm);
    oe_imu_gesture_fsm_init(&s_gest_fsm);
    build_ui();
    poll_active_tab(sys->now_us);
    s_last_poll_us = sys->now_us;
    s_ready        = true;
    s_first_frame  = true;

    oe_ui_invalidate_all(&s_ctx);
    oe_ui_render(&s_ctx, s);
    demo_draw_chrome_clipped(s, &g_demo_hw_diag, sys->demo_index, sys->demo_count, NULL, NULL);
    oe_gfx_mark_full(s);
}

static void hw_diag_on_exit(void) {
    if (s_wifi_pass) {
        memset(s_wifi_pass->data.text, 0, sizeof(s_wifi_pass->data.text));
        oe_ui_text_input_set_text(&s_ctx, s_wifi_pass, "");
    }
    if (s_mic_capturing) {
        oe_es7210_stop_capture();
        s_mic_capturing = false;
    }
    s_ready = false;
}

static void hw_diag_on_boot(void) {
    if (!s_ready) return;
    select_tab((s_tab + 1) % 5);
}

static bool hw_diag_step(oe_gfx_surface_t *s, const oe_touch_sample_t *tp,
                         bool touch_for_demo, const demo_sys_ctx_t *sys) {
    if (!s_ready || !s || !s->px) return false;
    if (s_first_frame) {
        s_first_frame = false;
        return true;
    }

    if (touch_for_demo && tp) {
        oe_ui_process_input(&s_ctx, tp, sys->now_us);
    }

    const int64_t interval_us = (s_tab == 1 || s_tab == 2) ? 80000 : 250000;
    if ((sys->now_us - s_last_poll_us) >= interval_us) {
        s_last_poll_us = sys->now_us;
        poll_active_tab(sys->now_us);
    }

    if (oe_ui_render(&s_ctx, s)) {
        demo_draw_chrome_clipped(s, &g_demo_hw_diag, sys->demo_index, sys->demo_count, NULL, &k_bot_chrome);
        return true;
    }
    return false;
}

const oe_demo_t g_demo_hw_diag = {
    .id              = "hw-diag",
    .title           = "HW DIAG",
    .family          = "Hardware",
    .hint            = "BOOT: NEXT TAB",
    .init            = NULL,
    .on_enter        = hw_diag_on_enter,
    .on_exit         = hw_diag_on_exit,
    .on_boot_btn     = hw_diag_on_boot,
    .step_and_render = hw_diag_step,
    .needs_imu       = true,
};
