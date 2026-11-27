// Demo 21: Hardware Testing & Status Console (g_demo_hw_diag, serial ']')
// Interactive 4-tab live diagnostics & self-test page exercising every hardware driver:
//   Tab 0 [SYS]   : Board variant (-1.75 / -1.75C), Wake reason, Heap/PSRAM, AXP2101 telemetry,
//                   Battery health FSM, PMIC IRQ poll, PCF85063 RTC status, ES8311 Chime test
//   Tab 1 [IMU]   : QMI8658 6-axis live bars, die temp, Raise/Tap/Shake gesture FSM, FIFO test
//   Tab 2 [AUDIO] : ES7210 4-ch dual-mic + AEC capture toggle, Q15 RMS/Peak/VAD meter, Gain, Beep
//   Tab 3 [IO]    : Wi-Fi status/RSSI, BLE (oe_ble) adv toggle, MicroSD atomic R/W test,
//                   TCA9554 input mask & safe expansion GPIOs (oe_ext_io)
// Zero internal DRAM .bss for UI context (EXT_RAM_BSS_ATTR oe_ui_ctx_t).

#include "demo_registry.h"
#include "oe_ui.h"
#include "oe_co5300.h"
#include "oe_i2c_bus.h"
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
#include "esp_log.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static EXT_RAM_BSS_ATTR oe_ui_ctx_t s_ctx;
static bool s_ready       = false;
static bool s_first_frame = false;

static int  s_tab         = 0; // 0=SYS, 1=IMU, 2=AUDIO, 3=IO
static int64_t s_last_poll_us = 0;

// Subsystem runtime state
static oe_batt_health_fsm_t s_batt_fsm;
static oe_imu_gesture_fsm_t s_gest_fsm;
static oe_imu_gesture_t     s_last_gest      = OE_IMU_GESTURE_NONE;
static uint32_t             s_gest_hits      = 0;
static bool                 s_mic_inited     = false;
static bool                 s_mic_capturing  = false;
static int                  s_mic_gain_idx   = 2; // 24 dB
static const float          k_mic_gains[4]   = { 0.0f, 12.0f, 24.0f, 33.0f };
static bool                 s_ble_inited     = false;
static bool                 s_ble_adv        = false;

static char s_sys_msg[64]   = "Tap buttons to test PMIC / RTC / SPK";
static char s_imu_msg[64]   = "Tilt, tap or shake to test gestures";
static char s_aud_msg[64]   = "Tap MIC ON to probe ES7210 @ 0x40";
static char s_io_msg[64]    = "Tap BLE or SD TEST to probe IO";

// UI handles
static oe_ui_obj_t *s_scr          = NULL;
static oe_ui_obj_t *s_tab_btns[4]  = {};
static oe_ui_obj_t *s_panels[4]    = {};

// Tab 0 (SYS)
static oe_ui_obj_t *s_sys_board    = NULL;
static oe_ui_obj_t *s_sys_mem      = NULL;
static oe_ui_obj_t *s_sys_batt     = NULL;
static oe_ui_obj_t *s_sys_rails    = NULL;
static oe_ui_obj_t *s_sys_status   = NULL;

// Tab 1 (IMU)
static oe_ui_obj_t *s_imu_vals     = NULL;
static oe_ui_obj_t *s_imu_bar_x    = NULL;
static oe_ui_obj_t *s_imu_bar_y    = NULL;
static oe_ui_obj_t *s_imu_bar_z    = NULL;
static oe_ui_obj_t *s_imu_gest     = NULL;
static oe_ui_obj_t *s_imu_status   = NULL;

// Tab 2 (AUDIO)
static oe_ui_obj_t *s_aud_state    = NULL;
static oe_ui_obj_t *s_aud_bar      = NULL;
static oe_ui_obj_t *s_aud_vad      = NULL;
static oe_ui_obj_t *s_aud_mic_btn  = NULL;
static oe_ui_obj_t *s_aud_gain_btn = NULL;
static oe_ui_obj_t *s_aud_status   = NULL;

// Tab 3 (IO)
static oe_ui_obj_t *s_io_wifi      = NULL;
static oe_ui_obj_t *s_io_ble       = NULL;
static oe_ui_obj_t *s_io_sd        = NULL;
static oe_ui_obj_t *s_io_ext       = NULL;
static oe_ui_obj_t *s_io_status    = NULL;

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
        case OE_WAKE_TIMER:     return "TIMER";
        default:                return "OTHER";
    }
}

static void select_tab(int idx) {
    if (idx < 0 || idx > 3) return;
    s_tab = idx;
    for (int i = 0; i < 4; i++) {
        if (s_panels[i]) oe_ui_set_visible(&s_ctx, s_panels[i], i == s_tab);
        if (s_tab_btns[i]) {
            s_tab_btns[i]->style.bg_color   = (i == s_tab) ? oe_ui_hex(0x36D1DC) : oe_ui_hex(0x161E2E);
            s_tab_btns[i]->style.text_color = (i == s_tab) ? oe_ui_hex(0x060A10) : oe_ui_hex(0x94A3B8);
            oe_ui_invalidate(&s_ctx, s_tab_btns[i]);
        }
    }
    s_last_poll_us = 0; // Force immediate refresh
}

// ---- Button Callbacks ----
static void cb_tab(const oe_ui_event_t *ev) {
    if (ev && ev->code == OE_UI_EV_CLICKED) select_tab((int)(intptr_t)ev->user_data);
}

static void cb_sys_pmic_irq(const oe_ui_event_t *ev) {
    if (!ev || ev->code != OE_UI_EV_CLICKED) return;
    oe_pmic_irq_events_t irq = {};
    esp_err_t err = oe_pmic_poll_irq(&irq);
    if (err != ESP_OK) {
        snprintf(s_sys_msg, sizeof(s_sys_msg), "PMIC IRQ err: %s", esp_err_to_name(err));
    } else {
        snprintf(s_sys_msg, sizeof(s_sys_msg), "IRQ: USB+%d/-%d PWR:%d CHG:%d LOW:%d OT:%d",
                 (int)irq.vbus_insert, (int)irq.vbus_remove, (int)irq.pwr_short,
                 (int)irq.chg_done, (int)irq.batt_low, (int)irq.over_temp);
    }
    set_lbl(s_sys_status, s_sys_msg);
}

static void cb_sys_rtc(const oe_ui_event_t *ev) {
    if (!ev || ev->code != OE_UI_EV_CLICKED) return;
    const oe_board_info_t *bi = oe_board_get_info();
    if (!bi || !bi->has_pcf85063) {
        snprintf(s_sys_msg, sizeof(s_sys_msg), "RTC: N/A on -1.75C (sys clock ok)");
    } else {
        bool af = false, tf = false;
        esp_err_t err = oe_rtc_poll_irq(&af, &tf);
        time_t now = time(NULL);
        struct tm t = {};
        gmtime_r(&now, &t);
        snprintf(s_sys_msg, sizeof(s_sys_msg), "RTC %02d:%02d:%02d UTC (af=%d tf=%d e=%d)",
                 t.tm_hour, t.tm_min, t.tm_sec, (int)af, (int)tf, (int)err);
    }
    set_lbl(s_sys_status, s_sys_msg);
}

static void cb_chime(const oe_ui_event_t *ev) {
    if (!ev || ev->code != OE_UI_EV_CLICKED) return;
    esp_err_t err = oe_es8311_play_chime(72);
    const char *msg = (err == ESP_OK) ? "ES8311 Chime OK!" : "ES8311 busy/err";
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
        oe_imu_raw_sample_t buf[16];
        size_t got = 0;
        oe_qmi8658_fifo_read(buf, 16, &got);
        oe_qmi8658_fifo_disable();
        snprintf(s_imu_msg, sizeof(s_imu_msg), "FIFO OK: read %u samples", (unsigned)got);
    }
    set_lbl(s_imu_status, s_imu_msg);
}

static void cb_imu_reset(const oe_ui_event_t *ev) {
    if (!ev || ev->code != OE_UI_EV_CLICKED) return;
    oe_imu_gesture_fsm_init(&s_gest_fsm);
    s_last_gest = OE_IMU_GESTURE_NONE;
    s_gest_hits = 0;
    snprintf(s_imu_msg, sizeof(s_imu_msg), "Gesture counters reset");
    set_lbl(s_imu_status, s_imu_msg);
}

static void cb_mic_toggle(const oe_ui_event_t *ev) {
    if (!ev || ev->code != OE_UI_EV_CLICKED) return;
    if (!s_mic_inited) {
        esp_err_t err = oe_es7210_init();
        if (err == ESP_OK) oe_es7210_set_gain_db(0x07, k_mic_gains[s_mic_gain_idx]);
        if (err != ESP_OK) {
            snprintf(s_aud_msg, sizeof(s_aud_msg), "ES7210 init: %s", esp_err_to_name(err));
            set_lbl(s_aud_status, s_aud_msg);
            return;
        }
        s_mic_inited = true;
    }
    if (!s_mic_capturing) {
        esp_err_t err = oe_es7210_start_capture(NULL, NULL);
        if (err == ESP_OK) {
            s_mic_capturing = true;
            set_lbl(s_aud_mic_btn, "MIC STOP");
            snprintf(s_aud_msg, sizeof(s_aud_msg), "Capturing ES7210 @ 16kHz (Core 0)");
        } else {
            snprintf(s_aud_msg, sizeof(s_aud_msg), "Capture err: %s", esp_err_to_name(err));
        }
    } else {
        oe_es7210_stop_capture();
        s_mic_capturing = false;
        set_lbl(s_aud_mic_btn, "MIC ON");
        snprintf(s_aud_msg, sizeof(s_aud_msg), "ES7210 in low-power STANDBY");
    }
    set_lbl(s_aud_status, s_aud_msg);
}

static void cb_mic_gain(const oe_ui_event_t *ev) {
    if (!ev || ev->code != OE_UI_EV_CLICKED) return;
    s_mic_gain_idx = (s_mic_gain_idx + 1) % 4;
    char gbuf[24];
    snprintf(gbuf, sizeof(gbuf), "GAIN %ddB", (int)k_mic_gains[s_mic_gain_idx]);
    set_lbl(s_aud_gain_btn, gbuf);
    if (s_mic_inited) {
        oe_es7210_set_gain_db(0x07, k_mic_gains[s_mic_gain_idx]);
    }
    snprintf(s_aud_msg, sizeof(s_aud_msg), "Mic PGA gain -> %d dB", (int)k_mic_gains[s_mic_gain_idx]);
    set_lbl(s_aud_status, s_aud_msg);
}

static void cb_ble_toggle(const oe_ui_event_t *ev) {
    if (!ev || ev->code != OE_UI_EV_CLICKED) return;
    if (!s_ble_inited) {
        oe_ble_cfg_t cfg = OE_BLE_CFG_DEFAULT();
        esp_err_t err = oe_ble_init(&cfg);
        if (err == ESP_ERR_NOT_SUPPORTED) {
            snprintf(s_io_msg, sizeof(s_io_msg), "BLE: NimBLE off in sdkconfig");
            set_lbl(s_io_status, s_io_msg);
            return;
        }
        if (err != ESP_OK) {
            snprintf(s_io_msg, sizeof(s_io_msg), "BLE init err: %s", esp_err_to_name(err));
            set_lbl(s_io_status, s_io_msg);
            return;
        }
        s_ble_inited = true;
    }
    if (!s_ble_adv) {
        esp_err_t err = oe_ble_start_advertising();
        s_ble_adv = (err == ESP_OK);
        snprintf(s_io_msg, sizeof(s_io_msg), "BLE ADV: %s", esp_err_to_name(err));
    } else {
        oe_ble_stop_advertising();
        s_ble_adv = false;
        snprintf(s_io_msg, sizeof(s_io_msg), "BLE ADV stopped");
    }
    set_lbl(s_io_status, s_io_msg);
}

static void cb_sd_test(const oe_ui_event_t *ev) {
    if (!ev || ev->code != OE_UI_EV_CLICKED) return;
    esp_err_t err = oe_sd_is_mounted() ? ESP_OK : oe_sd_mount();
    if (err == ESP_ERR_NOT_SUPPORTED) {
        snprintf(s_io_msg, sizeof(s_io_msg), "SD: N/A on -1.75C (pins guarded)");
    } else if (err != ESP_OK) {
        snprintf(s_io_msg, sizeof(s_io_msg), "SD mount: %s", esp_err_to_name(err));
    } else {
        const char *payload = "oe_hw_diag_ok";
        char rbuf[32] = {};
        size_t rlen = 0;
        esp_err_t werr = oe_sd_write_file_atomic("oe_diag.txt", payload, strlen(payload));
        esp_err_t rerr = (werr == ESP_OK) ? oe_sd_read_file("oe_diag.txt", rbuf, sizeof(rbuf) - 1, &rlen) : werr;
        if (rerr == ESP_OK && strcmp(rbuf, payload) == 0) {
            snprintf(s_io_msg, sizeof(s_io_msg), "SD PASS: atomic R/W verified!");
        } else {
            snprintf(s_io_msg, sizeof(s_io_msg), "SD R/W err: %s", esp_err_to_name(rerr));
        }
    }
    set_lbl(s_io_status, s_io_msg);
}

// ---- UI Construction ----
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

    // Top tab strip (y=68..100, inside circular chord)
    static const char *k_tabs[4] = { "SYS", "IMU", "AUD", "IO" };
    for (int i = 0; i < 4; i++) {
        int16_t bx = (int16_t)(89 + i * 74);
        s_tab_btns[i] = make_btn(s_scr, k_tabs[i], bx, 68, 68, 32, 0x161E2E, cb_tab, (void *)(intptr_t)i);
        if (s_tab_btns[i]) s_tab_btns[i]->style.radius = 16;
    }

    // 4 swappable content panels (x=68, y=108, w=330, h=298)
    for (int i = 0; i < 4; i++) {
        s_panels[i] = oe_ui_card_create(&s_ctx, s_scr, 330, 298);
        oe_ui_set_pos(&s_ctx, s_panels[i], 68, 108);
        s_panels[i]->style.bg_color     = oe_ui_hex(0x0D1320);
        s_panels[i]->style.border_color = oe_ui_hex(0x1E293B);
        s_panels[i]->style.border_width = 1;
        s_panels[i]->style.radius       = 22;
    }

    // ---- Tab 0: SYS ----
    s_sys_board  = make_lbl(s_panels[0], "Board: ...", 16, 16, 0x36D1DC);
    s_sys_mem    = make_lbl(s_panels[0], "RAM: ...",   16, 46, 0xCBD5E1);
    s_sys_batt   = make_lbl(s_panels[0], "Batt: ...",  16, 76, 0x4ADE80);
    s_sys_rails  = make_lbl(s_panels[0], "VBUS: ...",  16, 106, 0x94A3B8);
    make_btn(s_panels[0], "PMIC IRQ", 16,  148, 96, 40, 0x1E293B, cb_sys_pmic_irq, NULL);
    make_btn(s_panels[0], "RTC",      118, 148, 94, 40, 0x1E293B, cb_sys_rtc, NULL);
    make_btn(s_panels[0], "CHIME",    218, 148, 96, 40, 0x0F766E, cb_chime, (void *)0);
    s_sys_status = make_lbl(s_panels[0], s_sys_msg, 16, 212, 0xF59E0B);

    // ---- Tab 1: IMU ----
    s_imu_vals = make_lbl(s_panels[1], "QMI8658: ...", 16, 14, 0x36D1DC);
    make_lbl(s_panels[1], "AX", 16, 46, 0x94A3B8);
    s_imu_bar_x = oe_ui_bar_create(&s_ctx, s_panels[1], 246, 14, -200, 200, 0);
    oe_ui_set_pos(&s_ctx, s_imu_bar_x, 54, 48);
    s_imu_bar_x->style.accent_color = oe_ui_hex(0x36D1DC);

    make_lbl(s_panels[1], "AY", 16, 74, 0x94A3B8);
    s_imu_bar_y = oe_ui_bar_create(&s_ctx, s_panels[1], 246, 14, -200, 200, 0);
    oe_ui_set_pos(&s_ctx, s_imu_bar_y, 54, 76);
    s_imu_bar_y->style.accent_color = oe_ui_hex(0x4ADE80);

    make_lbl(s_panels[1], "AZ", 16, 102, 0x94A3B8);
    s_imu_bar_z = oe_ui_bar_create(&s_ctx, s_panels[1], 246, 14, -200, 200, 100);
    oe_ui_set_pos(&s_ctx, s_imu_bar_z, 54, 104);
    s_imu_bar_z->style.accent_color = oe_ui_hex(0xF59E0B);

    s_imu_gest = make_lbl(s_panels[1], "Gesture: NONE (0)", 16, 134, 0xE2E8F0);
    make_btn(s_panels[1], "FIFO TEST", 16,  168, 144, 40, 0x1E293B, cb_imu_fifo, NULL);
    make_btn(s_panels[1], "RESET CNT", 170, 168, 144, 40, 0x1E293B, cb_imu_reset, NULL);
    s_imu_status = make_lbl(s_panels[1], s_imu_msg, 16, 224, 0xF59E0B);

    // ---- Tab 2: AUDIO ----
    s_aud_state = make_lbl(s_panels[2], "ES7210: STANDBY", 16, 16, 0x36D1DC);
    make_lbl(s_panels[2], "MIC RMS", 16, 52, 0x94A3B8);
    s_aud_bar = oe_ui_bar_create(&s_ctx, s_panels[2], 298, 22, 0, 100, 0);
    oe_ui_set_pos(&s_ctx, s_aud_bar, 16, 78);
    s_aud_bar->style.accent_color = oe_ui_hex(0x4ADE80);
    s_aud_vad = make_lbl(s_panels[2], "VAD: IDLE · Peak 0", 16, 114, 0xCBD5E1);
    s_aud_mic_btn  = make_btn(s_panels[2], "MIC ON",   16,  154, 98, 42, 0x0F766E, cb_mic_toggle, NULL);
    s_aud_gain_btn = make_btn(s_panels[2], "GAIN 24dB",120, 154, 98, 42, 0x1E293B, cb_mic_gain, NULL);
    make_btn(s_panels[2],                  "BEEP",     224, 154, 90, 42, 0x7C3AED, cb_chime, (void *)1);
    s_aud_status = make_lbl(s_panels[2], s_aud_msg, 16, 214, 0xF59E0B);

    // ---- Tab 3: IO ----
    s_io_wifi = make_lbl(s_panels[3], "WiFi: ...", 16, 16, 0x36D1DC);
    s_io_ble  = make_lbl(s_panels[3], "BLE: ...",  16, 46, 0xA78BFA);
    s_io_sd   = make_lbl(s_panels[3], "SD: ...",   16, 76, 0x4ADE80);
    s_io_ext  = make_lbl(s_panels[3], "IO: ...",   16, 106, 0x94A3B8);
    make_btn(s_panels[3], "BLE ADV",  16,  148, 144, 42, 0x4C1D95, cb_ble_toggle, NULL);
    make_btn(s_panels[3], "SD TEST",  170, 148, 144, 42, 0x0F766E, cb_sd_test, NULL);
    s_io_status = make_lbl(s_panels[3], s_io_msg, 16, 210, 0xF59E0B);

    oe_ui_screen_load(&s_ctx, s_scr);
    select_tab(s_tab);
}

static void poll_active_tab(int64_t now_us) {
    char buf[96];
    if (s_tab == 0) {
        const oe_board_info_t *bi = oe_board_get_info();
        snprintf(buf, sizeof(buf), "%s · Wake:%s · MCLK:%d",
                 (bi && bi->has_tca9554) ? "1.75 BARE" : "1.75C CASED",
                 wake_reason_str(oe_power_get_wake_reason()),
                 bi ? (int)bi->i2s_mclk_gpio : -1);
        set_lbl(s_sys_board, buf);

        size_t dram_kb  = heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024;
        size_t psram_kb = heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024;
        snprintf(buf, sizeof(buf), "DRAM %uKB · PSRAM %uKB", (unsigned)dram_kb, (unsigned)psram_kb);
        set_lbl(s_sys_mem, buf);

        oe_pmic_telemetry_t pm = {};
        oe_pmic_read_telemetry(&pm);
        oe_batt_health_t bh = oe_batt_health_fsm_step(&s_batt_fsm, pm.batt_percent, pm.die_temp_c, pm.valid);
        snprintf(buf, sizeof(buf), "Batt %d%% %dmV [%s] %s",
                 pm.batt_percent, pm.batt_mv, oe_batt_health_name(bh),
                 pm.charging ? "CHG" : (pm.usb_plugged ? "USB" : "BAT"));
        set_lbl(s_sys_batt, buf);

        snprintf(buf, sizeof(buf), "VBUS %dmV · VSYS %dmV · %.1fC",
                 pm.vbus_mv, pm.vsys_mv, pm.die_temp_c);
        set_lbl(s_sys_rails, buf);
    } else if (s_tab == 1) {
        oe_imu_sample_t imu = {};
        bool ok = oe_qmi8658_read(&imu);
        float temp_c = 0.0f;
        bool tok = oe_qmi8658_read_temp_c(&temp_c);
        if (ok) {
            snprintf(buf, sizeof(buf), "IMU OK · %.1fC · Shk %.2fg", tok ? temp_c : 0.0f, imu.shake);
            oe_ui_bar_set_value(&s_ctx, s_imu_bar_x, (int32_t)(imu.ax * 100.0f), false);
            oe_ui_bar_set_value(&s_ctx, s_imu_bar_y, (int32_t)(imu.ay * 100.0f), false);
            oe_ui_bar_set_value(&s_ctx, s_imu_bar_z, (int32_t)(imu.az * 100.0f), false);
            oe_imu_gesture_t g = oe_imu_gesture_fsm_step(&s_gest_fsm, imu.ax, imu.ay, imu.az,
                                                         (uint32_t)(now_us / 1000));
            if (g != OE_IMU_GESTURE_NONE) {
                s_last_gest = g;
                s_gest_hits++;
            }
            snprintf(buf, sizeof(buf), "Gesture: %s (%lu)",
                     oe_imu_gesture_name(s_last_gest), (unsigned long)s_gest_hits);
            set_lbl(s_imu_gest, buf);
            snprintf(buf, sizeof(buf), "IMU OK · %.1fC · Shk %.2fg", tok ? temp_c : 0.0f, imu.shake);
        } else {
            snprintf(buf, sizeof(buf), "QMI8658 standby/absent");
        }
        set_lbl(s_imu_vals, buf);
    } else if (s_tab == 2) {
        oe_mic_meter_t m = {};
        oe_es7210_get_meter(&m);
        snprintf(buf, sizeof(buf), "ES7210: %s · Blocks %lu",
                 s_mic_capturing ? "CAPTURING" : (s_mic_inited ? "STANDBY" : "IDLE"),
                 (unsigned long)m.blocks_processed);
        set_lbl(s_aud_state, buf);
        int32_t pct = (int32_t)((uint32_t)m.rms * 100u / 16000u);
        if (pct > 100) pct = 100;
        oe_ui_bar_set_value(&s_ctx, s_aud_bar, pct, false);
        snprintf(buf, sizeof(buf), "VAD: %s · RMS %u · Peak %u",
                 m.vad_active ? "VOICE!" : "quiet", (unsigned)m.rms, (unsigned)m.peak_abs);
        set_lbl(s_aud_vad, buf);
    } else if (s_tab == 3) {
        oe_wifi_status_t ws = {};
        oe_wifi_get_status(&ws);
        snprintf(buf, sizeof(buf), "WiFi: %s %ddBm",
                 ws.connected ? ws.ip_str : (ws.sleeping ? "SLEEP" : "OFFLINE"), ws.rssi);
        set_lbl(s_io_wifi, buf);

        snprintf(buf, sizeof(buf), "BLE: %s · MTU %u",
                 oe_ble_fsm_state_str(oe_ble_get_state()), (unsigned)oe_ble_get_mtu());
        set_lbl(s_io_ble, buf);

        oe_sd_info_t sdi = {};
        if (oe_sd_is_mounted() && oe_sd_get_info(&sdi) == ESP_OK) {
            snprintf(buf, sizeof(buf), "SD: %s %lu/%luMB", sdi.card_name,
                     (unsigned long)sdi.free_mb, (unsigned long)sdi.total_mb);
        } else {
            const oe_board_info_t *bi = oe_board_get_info();
            snprintf(buf, sizeof(buf), "SD: %s",
                     (bi && bi->has_tca9554) ? "UNMOUNTED" : "N/A (-1.75C)");
        }
        set_lbl(s_io_sd, buf);

        uint8_t tca_mask = 0;
        if (oe_tca9554_read_all(&tca_mask) == ESP_OK) {
            snprintf(buf, sizeof(buf), "TCA:0x%02X · Safe GPIO:16,17,18", tca_mask);
        } else {
            snprintf(buf, sizeof(buf), "TCA:N/A · Safe GPIO:17,18%s",
                     oe_ext_gpio_is_safe(16) ? ",16" : "");
        }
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
    if (s_mic_capturing) {
        oe_es7210_stop_capture();
        s_mic_capturing = false;
    }
    s_ready = false;
}

static void hw_diag_on_boot(void) {
    if (!s_ready) return;
    select_tab((s_tab + 1) % 4);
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

    // Throttle hardware telemetry polling: 80 ms on IMU/AUDIO, 250 ms on SYS/IO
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
