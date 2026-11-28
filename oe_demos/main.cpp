// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#include <stdio.h>
#include <string.h>
#include <math.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "hal/usb_serial_jtag_ll.h"

#include "oe_board.h"
#include "oe_gfx_geom.h"
#include "oe_i2c_bus.h"
#include "oe_axp2101.h"
#include "oe_pcf85063.h"
#include "oe_btn.h"
#include "oe_co5300.h"
#include "oe_cst9217.h"
#include "oe_qmi8658.h"
#include "oe_power.h"
#include "oe_gfx.h"
#include "oe_es8311.h"
#include "oe_ble.h"
#include "oe_wifi.h"

#include "demos/demo_registry.h"
#include "sdkconfig.h"
#ifdef CONFIG_OE_ENABLE_SERIAL_DEV_CMDS
#include "video_rec.h"
#endif
#include "oe_shader_vm.h"

// Live USB-Serial/JTAG hot-reloaded GLSL VM shader ('U' + uint16_t len + .oesh blob)
static EXT_RAM_BSS_ATTR oe_shvm_prog_t s_live_vm_prog;
static EXT_RAM_BSS_ATTR uint32_t       s_live_vm_pal32[256];
static bool                            s_live_vm_active = false;
#ifdef CONFIG_OE_ENABLE_SERIAL_DEV_CMDS
static bool                            s_live_vm_pal_ready = false;

static void live_vm_handle_upload(void) {
    uint8_t hdr[2];
    if (!vrec_read_exact(hdr, 2, 1500)) {
        const char *e = "\n<<<SHVM_ERR>>>\n";
        vrec_write_all((const uint8_t *)e, strlen(e));
        return;
    }
    uint16_t len = (uint16_t)hdr[0] | ((uint16_t)hdr[1] << 8);
    if (len == 0) {
        s_live_vm_active = false;
        const char *ok = "\n<<<SHVM_OK>>>\n";
        vrec_write_all((const uint8_t *)ok, strlen(ok));
        return;
    }
    if (len > OE_SHVM_MAX_BLOB) {
        const char *e = "\n<<<SHVM_ERR>>>\n";
        vrec_write_all((const uint8_t *)e, strlen(e));
        return;
    }
    uint8_t blob[OE_SHVM_MAX_BLOB];
    oe_shvm_prog_t tmp;
    if (!vrec_read_exact(blob, len, 2000) || !oe_shader_vm_load(&tmp, blob, len)) {
        const char *e = "\n<<<SHVM_ERR>>>\n";
        vrec_write_all((const uint8_t *)e, strlen(e));
        return;
    }
    s_live_vm_prog = tmp;
    if (!s_live_vm_pal_ready) {
        oe_shader_build_cosine_palette(s_live_vm_pal32,
                                       0.50f, 0.50f, 0.50f,
                                       0.50f, 0.50f, 0.50f,
                                       1.00f, 1.00f, 1.00f,
                                       0.00f, 0.33f, 0.67f);
        s_live_vm_pal_ready = true;
    }
    s_live_vm_active = true;
    const char *ok = "\n<<<SHVM_OK>>>\n";
    vrec_write_all((const uint8_t *)ok, strlen(ok));
}
#endif // CONFIG_OE_ENABLE_SERIAL_DEV_CMDS

static bool live_vm_step_render(oe_gfx_surface_t *s, const oe_touch_sample_t *tp,
                                bool touch_for_demo, const demo_sys_ctx_t *sys) {
    (void)s; (void)touch_for_demo;
    oe_shader_t vm_sh = oe_shader_vm_make_shader("glsl-vm", &s_live_vm_prog);
    oe_shader_uniforms_t u = {};
    u.u_time       = (float)sys->now_us * 1e-6f;
    u.u_time_i     = (int16_t)(u.u_time * 64.0f);
    u.u_touch_gx   = tp ? (int16_t)(tp->x >> 1) : 0;
    u.u_touch_gy   = tp ? (int16_t)(tp->y >> 1) : 0;
    u.u_touch_down = tp ? tp->pressed : false;
    u.u_imu_x      = sys->imu.tilt_x;
    u.u_imu_y      = sys->imu.tilt_y;
    u.u_imu_shake  = sys->imu.shake;
    u.u_pal32      = s_live_vm_pal32;
    u.u_user       = &s_live_vm_prog;
    oe_shader_render_stream(&vm_sh, &u, NULL);
    return true;
}

static const oe_demo_t s_live_vm_demo = {
    .id              = "glsl-vm",
    .title           = "GLSL VM",
    .family          = "vm",
    .hint            = "live",
    .init            = NULL,
    .on_enter        = NULL,
    .on_exit         = NULL,
    .on_boot_btn     = NULL,
    .step_and_render = live_vm_step_render,
    .needs_imu       = false,
};

static const char *TAG = "oe_optimi";

// Dual PSRAM framebuffers enable zero-copy 10.35 ms horizontal carousel swipe transitions
static oe_gfx_surface_t s_fb_cur  = {};
static oe_gfx_surface_t s_fb_next = {};

static int   s_cur_idx         = 0;
static bool  s_sliding         = false;
static int   s_slide_target    = 0;
static int   s_slide_dir       = 1; // +1 = next (slide left), -1 = prev (slide right)
static int64_t s_slide_t0_us   = 0;
static constexpr float SLIDE_DUR_US = 220000.0f;

// Conflict-free touch ownership: top/bottom bezel controls carousel; central canvas belongs 100% to demo
static bool s_touch_is_nav = false;

// Code Review P2-5: 1 Hz PMIC (AXP2101 I2C) + Wi-Fi housekeeping runs on a low-priority Core 1
// task so its I2C / Wi-Fi mutex stalls can never land inside a render frame. The render loop
// only copies the latest snapshot (~100 B under a spinlock).
static portMUX_TYPE     s_tel_mux  = portMUX_INITIALIZER_UNLOCKED;
static oe_pmic_status_t s_tel_pmic = {};
static oe_wifi_status_t s_tel_wifi = {};
static uint32_t         s_tel_seq  = 0;

static void telemetry_task(void *arg) {
    (void)arg;
    for (;;) {
        oe_pmic_status_t pmic = {};
        oe_pmic_read_status(&pmic);
        if (pmic.valid) demo_ui_kit_set_battery_async(pmic.batt_percent); // Lock-free, any task
        bool allow_wifi = (pmic.usb_plugged || pmic.charging) &&
                          (oe_power_get_profile() != OE_PWR_PROFILE_SAVER);
        oe_wifi_poll_power_and_rssi(allow_wifi);
        oe_wifi_status_t wifi = {};
        oe_wifi_get_status(&wifi);
        taskENTER_CRITICAL(&s_tel_mux);
        s_tel_pmic = pmic;
        s_tel_wifi = wifi;
        s_tel_seq++;
        taskEXIT_CRITICAL(&s_tel_mux);
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

// Copy the latest telemetry snapshot if it changed since `*seen_seq`.
static void telemetry_fetch(demo_sys_ctx_t *sys, uint32_t *seen_seq) {
    taskENTER_CRITICAL(&s_tel_mux);
    if (s_tel_seq != *seen_seq) {
        sys->pmic = s_tel_pmic;
        sys->wifi = s_tel_wifi;
        *seen_seq = s_tel_seq;
    }
    taskEXIT_CRITICAL(&s_tel_mux);
}

// Serial-triggered automated all-demo (OE_DEMO_COUNT) 60 FPS benchmark sweep ('b' over USB-Serial/JTAG)
static bool    s_bench_active    = false;
static int     s_bench_stage     = 0;
static int64_t s_bench_stage_t0  = 0;

typedef struct {
    uint32_t frames;
    uint32_t slow_frames;
    double   sum_ms;
    float    max_ms;
} perf_bucket_t;

static perf_bucket_t s_cur_perf   = {};
static perf_bucket_t s_bench_perf[OE_DEMO_COUNT] = {};
static perf_bucket_t s_swipe_perf = {};

static inline void perf_record(perf_bucket_t *b, float ms) {
    b->frames++;
    b->sum_ms += ms;
    if (ms > b->max_ms) b->max_ms = ms;
    if (ms > 16.0f) b->slow_frames++;
}

// Render one frame of the current demo into s_fb_cur, teeing any streamed chunks into it.
// BOOT/PWR press ISR hook: wake the render loop (it may be blocked in ulTaskNotifyTake)
static void IRAM_ATTR btn_wake_isr(void *ctx) {
    BaseType_t woken = pdFALSE;
    vTaskNotifyGiveFromISR((TaskHandle_t)ctx, &woken);
    if (woken) portYIELD_FROM_ISR();
}

static void capture_live_frame(const demo_sys_ctx_t *sys) {
    oe_touch_sample_t empty_tp = {};
    oe_co5300_set_stream_capture(s_fb_cur.px);
    if (s_live_vm_active) {
        s_live_vm_demo.step_and_render(&s_fb_cur, &empty_tp, false, sys);
    } else {
        g_demos[s_cur_idx]->step_and_render(&s_fb_cur, &empty_tp, false, sys);
    }
    oe_co5300_set_stream_capture(NULL);
}

static void start_transition(int target_idx, int dir, const demo_sys_ctx_t *sys) {
    target_idx = ((target_idx % OE_DEMO_COUNT) + OE_DEMO_COUNT) % OE_DEMO_COUNT;
    if (target_idx == s_cur_idx || s_sliding) return;

    // Code Review P2-4: re-render the outgoing demo once with the stream tee armed so the swipe
    // slides out the exact live frame (stream demos never write their frames to PSRAM).
    // Transition prep is outside the measured frame budget (slide clock starts after prep).
    capture_live_frame(sys);
    s_live_vm_active = false;

    // Exit current demo cleanly (e.g., guaranteed pop-free ES8311 mute on Demo 8)
    if (g_demos[s_cur_idx]->on_exit) {
        g_demos[s_cur_idx]->on_exit();
    }

    // Prepare target demo's first frame into s_fb_next for zero-copy horizontal slide
    demo_sys_ctx_t next_sys = *sys;
    next_sys.demo_index = target_idx;
    if (g_demos[target_idx]->on_enter) {
        g_demos[target_idx]->on_enter(&s_fb_next, &next_sys);
    }
    oe_touch_sample_t empty_tp = {};
    g_demos[target_idx]->step_and_render(&s_fb_next, &empty_tp, false, &next_sys);

    s_slide_target = target_idx;
    s_slide_dir    = dir;
    s_slide_t0_us  = esp_timer_get_time(); // Start slide clock AFTER offscreen next-screen prep
    s_sliding      = true;
}

static int poll_serial_cmd(void) {
    if (!usb_serial_jtag_ll_rxfifo_data_available()) return -1;
    uint8_t ch = 0;
    return (usb_serial_jtag_ll_read_rxfifo(&ch, 1) == 1) ? (int)ch : -1;
}

static void bench_print_summary(void) {
    ESP_LOGI(TAG, "=== [BENCH_SUMMARY] %d-Demo Hardware Benchmark ===", OE_DEMO_COUNT);
    for (int i = 0; i < OE_DEMO_COUNT; i++) {
        const perf_bucket_t &b = s_bench_perf[i];
        float avg = b.frames ? (float)(b.sum_ms / b.frames) : 0.0f;
        ESP_LOGI(TAG, "  Demo %d %-22s: frames=%3lu avg=%5.2fms max=%5.2fms slow(>16ms)=%lu",
                 i + 1, g_demos[i]->id, (unsigned long)b.frames, avg, b.max_ms,
                 (unsigned long)b.slow_frames);
    }
    float savg = s_swipe_perf.frames ? (float)(s_swipe_perf.sum_ms / s_swipe_perf.frames) : 0.0f;
    ESP_LOGI(TAG, "  Swipe  %-22s: frames=%3lu avg=%5.2fms max=%5.2fms slow(>16ms)=%lu",
             "zero-copy-circle-swipe", (unsigned long)s_swipe_perf.frames, savg,
             s_swipe_perf.max_ms, (unsigned long)s_swipe_perf.slow_frames);
    ESP_LOGI(TAG, "=== [BENCH_DONE] ===");
}

extern "C" void app_main(void) {

    // 1. NVS
    esp_err_t nvs_err = nvs_flash_init();
    if (nvs_err == ESP_ERR_NVS_NO_FREE_PAGES || nvs_err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        nvs_err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(nvs_err);

    // 2. Multi-board bring-up via SM-17 (oe_board_init: bus -> rails -> variant -> drivers)
    oe_board_t board = {};
    ESP_ERROR_CHECK(oe_board_init(&board, OE_BOARD_INIT_ALL));
    oe_power_add_sleep_hook([]() {
        if (oe_ble_get_state() != OE_BLE_ST_UNINIT) (void)oe_ble_sleep(true);
    });
    oe_cst9217_set_notify_task(xTaskGetCurrentTaskHandle());
    // BOOT / PWR presses wake the idle/sleep loop instantly (no missed short taps)
    if (oe_btn_enable_wake_isr(btn_wake_isr, (void *)xTaskGetCurrentTaskHandle()) != ESP_OK) {
        ESP_LOGW(TAG, "Button wake ISRs unavailable; falling back to polling");
    }

#if !defined(OE_BOARD_HAS_WIFI) || OE_BOARD_HAS_WIFI
    oe_wifi_init_cfg_t wcfg = {};
    wcfg.on_scan_done = demo_hw_diag_on_wifi_scan;
    wcfg.on_time_sync = [](int64_t epoch_sec, void *) { oe_rtc_save_utc((time_t)epoch_sec); };
    wcfg.rf           = board.rf;
    ESP_ERROR_CHECK(oe_wifi_init(&wcfg));
#endif

    // 3. Allocate dual PSRAM surfaces + initialize all OE_DEMO_COUNT showcase demos
    if (!oe_gfx_surface_alloc(&s_fb_cur) || !oe_gfx_surface_alloc(&s_fb_next)) {
        ESP_LOGE(TAG, "Failed to allocate dual PSRAM framebuffers!");
        return;
    }

    demo_helpers_init();
    for (int i = 0; i < OE_DEMO_COUNT; i++) {
        if (g_demos[i]->init) g_demos[i]->init();
    }

    demo_sys_ctx_t sys = {};
    sys.now_us     = esp_timer_get_time();
    sys.dt_s       = 0.016f;
    sys.demo_index = 0;
    sys.demo_count = OE_DEMO_COUNT;
    oe_pmic_read_status(&sys.pmic);
    oe_wifi_get_status(&sys.wifi);
    oe_qmi8658_read(&sys.imu);

    // Boot directly onto Demo 9 (oe-ui-kit) or Demo 0? Start on Demo 0 (Bayer Globe)
    if (g_demos[0]->on_enter) g_demos[0]->on_enter(&s_fb_cur, &sys);
    oe_touch_sample_t init_tp = {};
    g_demos[0]->step_and_render(&s_fb_cur, &init_tp, false, &sys);
    int rects = 0;
    oe_gfx_flush(&s_fb_cur, &rects);

    ESP_LOGI(TAG, "optimi_embedded Gallery ready (%s): %d demos @ %d MHz (IMU=%s, cmds: n/p/0-9/a/c/b)",
             board.board_id ? board.board_id : "unknown", OE_DEMO_COUNT, OE_DISP_PCLK_MHZ,
             sys.imu.present ? "QMI8658" : "none");

    int64_t prev_us      = esp_timer_get_time();
    int64_t last_imu_us  = prev_us;
    uint32_t tel_seen    = 0;
    s_tel_pmic = sys.pmic;
    s_tel_wifi = sys.wifi;
    if (xTaskCreatePinnedToCoreWithCaps(telemetry_task, "oe_tel", 4096, NULL, tskIDLE_PRIORITY + 1, NULL, 1,
                                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        ESP_LOGE(TAG, "Failed to start telemetry task");
    }
    int64_t last_log_us  = prev_us;
    int     overrun_streak = 0;

    while (true) {
        int64_t f_start = esp_timer_get_time();
        sys.now_us      = f_start;
        sys.dt_s        = (float)(f_start - prev_us) / 1000000.0f;
        if (sys.dt_s < 0.001f) sys.dt_s = 0.001f;
        if (sys.dt_s > 0.050f) sys.dt_s = 0.050f;
        prev_us = f_start;
        sys.demo_index = s_cur_idx;
        sys.bench_mode = s_bench_active;

        // 1. Optional non-blocking USB-Serial control (n/p, 0-9/a/c/d/e/f/g/h, s=power profile, m=power status, i=imu, b=bench, !=BOOT)
        int cmd = poll_serial_cmd();
        if (cmd >= 0) oe_power_notify_activity();
        if (cmd == 'n' || cmd == 'N') {
            start_transition(s_cur_idx + 1, +1, &sys);
        } else if (cmd == 'p' || cmd == 'P') {
            start_transition(s_cur_idx - 1, -1, &sys);
        } else if (cmd >= '0' && cmd <= '9' && (cmd - '0') < OE_DEMO_COUNT) {
            int idx = cmd - '0';
            start_transition(idx, (idx >= s_cur_idx) ? +1 : -1, &sys);
        } else if ((cmd == 'a' || cmd == 'A') && 10 < OE_DEMO_COUNT) {
            start_transition(10, (10 >= s_cur_idx) ? +1 : -1, &sys);
        } else if ((cmd == 'c' || cmd == 'C') && 11 < OE_DEMO_COUNT) {
            start_transition(11, (11 >= s_cur_idx) ? +1 : -1, &sys);
        } else if ((cmd == 'd' || cmd == 'D') && 12 < OE_DEMO_COUNT) {
            start_transition(12, (12 >= s_cur_idx) ? +1 : -1, &sys);
        } else if ((cmd == 'e' || cmd == 'E') && 13 < OE_DEMO_COUNT) {
            start_transition(13, (13 >= s_cur_idx) ? +1 : -1, &sys);
        } else if ((cmd == 'f' || cmd == 'F') && 14 < OE_DEMO_COUNT) {
            start_transition(14, (14 >= s_cur_idx) ? +1 : -1, &sys);
        } else if ((cmd == 'g' || cmd == 'G') && 15 < OE_DEMO_COUNT) {
            start_transition(15, (15 >= s_cur_idx) ? +1 : -1, &sys);
        } else if ((cmd == 'h' || cmd == 'H') && 16 < OE_DEMO_COUNT) {
            start_transition(16, (16 >= s_cur_idx) ? +1 : -1, &sys);
        } else if ((cmd == 'j' || cmd == 'J') && 17 < OE_DEMO_COUNT) {
            start_transition(17, (17 >= s_cur_idx) ? +1 : -1, &sys);
        } else if (cmd == '/' && 18 < OE_DEMO_COUNT) {
            start_transition(18, (18 >= s_cur_idx) ? +1 : -1, &sys);
        } else if (cmd == '\\' && 19 < OE_DEMO_COUNT) {
            start_transition(19, (19 >= s_cur_idx) ? +1 : -1, &sys);
        } else if (cmd == ']' && 20 < OE_DEMO_COUNT) {
            start_transition(20, (20 >= s_cur_idx) ? +1 : -1, &sys);
        } else if (cmd == 's' || cmd == 'S') {
            oe_pwr_profile_t nxt = (oe_pwr_profile_t)(((int)oe_power_get_profile() + 1) % 3);
            oe_power_set_profile(nxt);
        } else if (cmd == 'm' || cmd == 'M') {
            ESP_LOGI(TAG, "[PWR] profile=%s state=%s imu_en=%d batt=%d%% (%dmV) usb=%d",
                     oe_pwr_profile_name(oe_power_get_profile()),
                     oe_pwr_state_name(oe_power_get_state()),
                     (int)oe_power_is_imu_enabled(),
                     sys.pmic.batt_percent, sys.pmic.batt_mv, (int)sys.pmic.usb_plugged);
        } else if ((cmd == 'l' || cmd == 'L') && g_demos[s_cur_idx] == &g_demo_ui_kit) {
            demo_ui_kit_play_easing_lab(); // Phase 1 M1 animation engine showcase
        } else if ((cmd == 't' || cmd == 'T') && g_demos[s_cur_idx] == &g_demo_ui_kit) {
            demo_ui_kit_play_timeline();   // Phase 1 M3 lv_anim_timeline_t showcase
        } else if ((cmd == 'r' || cmd == 'R') && g_demos[s_cur_idx] == &g_demo_ui_kit) {
            demo_ui_kit_next_language();   // Phase 1 M4 lv_translation_* showcase
        } else if ((cmd == 'k' || cmd == 'K') && g_demos[s_cur_idx] == &g_demo_ui_kit) {
            demo_ui_kit_cycle_backdrop();  // Phase 1 M5 gradient bench + backdrop cycle
            continue;                      // The bench is not a UI frame: don't time this iteration
        } else if ((cmd == 'w' || cmd == 'W') && g_demos[s_cur_idx] == &g_demo_ui_kit) {
            demo_ui_kit_next_screen_anim(); // Phase 1 M6 lv_screen_load_anim showcase
        } else if ((cmd == 'v' || cmd == 'V') && g_demos[s_cur_idx] == &g_demo_ui_kit) {
            demo_ui_kit_widgets_load();     // Phase 2 M1 spinner / LED / line card
        } else if ((cmd == 'x' || cmd == 'X') && g_demos[s_cur_idx] == &g_demo_ui_kit) {
            demo_ui_kit_images_spin();      // Phase 2 M2 image card
        } else if ((cmd == 'y' || cmd == 'Y') && g_demos[s_cur_idx] == &g_demo_ui_kit) {
            demo_ui_kit_scale_sweep();      // Phase 2 M3 scale card
        } else if ((cmd == 'o' || cmd == 'O') && g_demos[s_cur_idx] == &g_demo_ui_kit) {
            demo_ui_kit_roller_fling();     // Phase 2 M4 roller card
        } else if (cmd == 'u' && g_demos[s_cur_idx] == &g_demo_ui_kit) {
            demo_ui_kit_composites_step();  // Phase 2 M5 list / menu / msgbox card
        } else if (cmd == 'z' && g_demos[s_cur_idx] == &g_demo_ui_kit) {
            demo_ui_kit_tiles_step();       // Phase 2 M6 tabview / tileview + swipe composite
        } else if (cmd == ';' && g_demos[s_cur_idx] == &g_demo_ui_kit) {
            demo_ui_kit_grid_step();        // Phase 2 M7 button matrix / spinbox / table
        } else if (cmd == '[' && g_demos[s_cur_idx] == &g_demo_ui_kit) {
            demo_ui_kit_xml_step();         // Phase 3 screens generated from oe XML
        } else if ((cmd == 'q' || cmd == 'Q') && g_demos[s_cur_idx] == &g_demo_ui_kit) {
            demo_ui_kit_images_bench();     // Phase 2 M2 image painter timings
            continue;                       // Not a UI frame: don't time this iteration
        } else if (cmd == '!' && !s_sliding) {
            if (g_demos[s_cur_idx]->on_boot_btn) g_demos[s_cur_idx]->on_boot_btn(); // BOOT emulation
        } else if (cmd == '@' && g_demos[s_cur_idx] == &g_demo_dot_cube) {
            demo_dot_cube_print_stats();    // dot-cube project / stream split (burst-mode bench)
            continue;                       // Not a frame: don't time this iteration
        } else if (cmd == 'i' || cmd == 'I') {
            ESP_LOGI(TAG, "[IMU] present=%d screen_a=(%.2f, %.2f, %.2f)g tilt=(%.2f, %.2f) g=(%.2f, %.2f, %.2f)rad/s",
                     (int)sys.imu.present, sys.imu.ax, sys.imu.ay, sys.imu.az,
                     sys.imu.tilt_x, sys.imu.tilt_y, sys.imu.gx, sys.imu.gy, sys.imu.gz);
        } else if (cmd == 'b' || cmd == 'B') {
            oe_power_set_profile(OE_PWR_PROFILE_PERFORMANCE);
            memset(s_bench_perf, 0, sizeof(s_bench_perf));
            memset(&s_swipe_perf, 0, sizeof(s_swipe_perf));
            s_bench_active   = true;
            s_bench_stage    = 0;
            s_bench_stage_t0 = f_start;
            if (s_cur_idx != 0) start_transition(0, +1, &sys);
            ESP_LOGI(TAG, "[BENCH] Starting automated %d-demo 60 FPS sweep...", OE_DEMO_COUNT);
#ifdef CONFIG_OE_ENABLE_SERIAL_DEV_CMDS
        } else if (cmd == 'Z' && !s_sliding) {
            const oe_demo_t *rec_demo = s_live_vm_active ? &s_live_vm_demo : g_demos[s_cur_idx];
            vrec_run_session(rec_demo, &s_fb_cur, &s_fb_next, &sys);
            prev_us = esp_timer_get_time();
            continue;
        } else if (cmd == 'U' && !s_sliding) {
            live_vm_handle_upload();
            s_cur_perf = {};
            prev_us = esp_timer_get_time();
            continue;
#endif
        }

        // 2. Physical hardware buttons
        if (oe_btn_pwr_edge()) {
            bool was_asleep = oe_power_is_sleeping();
            oe_power_notify_activity();
            if (!was_asleep) start_transition(s_cur_idx + 1, +1, &sys);
        }
        if (oe_btn_boot_edge() && !s_sliding) {
            bool was_asleep = oe_power_is_sleeping();
            oe_power_notify_activity();
            if (!was_asleep && g_demos[s_cur_idx]->on_boot_btn) {
                g_demos[s_cur_idx]->on_boot_btn();
            }
        }

        // 3. PMIC & Wi-Fi housekeeping snapshot (polled at 1 Hz by the background oe_tel task)
        telemetry_fetch(&sys, &tel_seen);

        // 4. Touch poll (0 I2C traffic when untouched)
        oe_touch_sample_t tp = {};
        oe_cst9217_poll(&tp);
        bool woke_from_touch = false;
        if (tp.pressed || tp.just_pressed || tp.just_released) {
            if (oe_power_is_sleeping()) woke_from_touch = true;
            oe_power_notify_activity();
        }

        // 4b. Step oe_power Battery Saver FSM (dimming, screen sleep, IMU gating, FPS cap)
        uint32_t frame_budget_us = OE_BOARD_FRAME_BUDGET_US;
        bool woke = oe_power_tick(sys.pmic.usb_plugged, s_live_vm_active || g_demos[s_cur_idx]->needs_imu, &frame_budget_us);
        if (woke) {
            // P2-4: refresh s_fb_cur with a live frame first, so waking never flashes a stale
            // on_enter() snapshot from a stream demo
            capture_live_frame(&sys);
            oe_co5300_push_circle_full(s_fb_cur.px);
            oe_gfx_clear_dirty(&s_fb_cur);
        }
        if (oe_power_is_sleeping()) {
            oe_power_set_cpu_boost(false); // 80 MHz eco clock while display asleep
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(100));
            oe_power_set_cpu_boost(true);
            continue; // 0 CPU render, 0 SPI bytes while asleep!
        }
        if (woke_from_touch) {
            // Swallow the wake tap so it doesn't accidentally click a widget
            tp = {};
        }

        // 4c. On-demand 50 Hz QMI8658 IMU burst read (0 I2C traffic when gated off!)
        if (oe_power_is_imu_enabled() && (f_start - last_imu_us >= 20000LL)) {
            last_imu_us = f_start;
            oe_qmi8658_read(&sys.imu);
        }

        if (tp.just_pressed) {
            s_touch_is_nav = (tp.y < dg::px(74) || tp.y > (dg::H - dg::px(68)));
        }

        if (s_touch_is_nav && tp.just_released && !s_sliding) {
            int dx = tp.x - tp.start_x;
            if (demo_hit_prev_btn(tp.x, tp.y) || dx > 42) {
                start_transition(s_cur_idx - 1, -1, &sys);
            } else if (demo_hit_next_btn(tp.x, tp.y) || dx < -42) {
                start_transition(s_cur_idx + 1, +1, &sys);
            }
            s_touch_is_nav = false;
        } else if (!tp.pressed && !tp.just_released) {
            s_touch_is_nav = false;
        }

        // 5. Automated benchmark progression (1.5 s per demo)
        bool bench_report_due = false;
        if (s_bench_active && !s_sliding && (f_start - s_bench_stage_t0 >= 1500000LL)) {
            s_bench_stage++;
            if (s_bench_stage < OE_DEMO_COUNT) {
                s_bench_stage_t0 = f_start;
                start_transition(s_bench_stage, +1, &sys);
            } else {
                s_bench_active = false;
                // Printed after this frame is timed (step 7): ~22 log lines cost several ms
                // and used to land in the last demo's frame as a false [SLOW_FRAME].
                bench_report_due = true;
            }
        }

        // 6. Render either zero-copy swipe transition OR active demo frame
        bool drew = false;
        if (s_sliding) {
            int64_t sw_t0 = esp_timer_get_time();
            float t = (float)(sw_t0 - s_slide_t0_us) / SLIDE_DUR_US;
            if (t >= 1.0f) {
                t = 1.0f;
                // Swap framebuffers (zero memcpy!)
                oe_gfx_surface_t tmp = s_fb_cur;
                s_fb_cur  = s_fb_next;
                s_fb_next = tmp;
                s_cur_idx = s_slide_target;
                s_sliding = false;
                s_cur_perf = {};
                oe_co5300_push_circle_full(s_fb_cur.px);
                oe_gfx_clear_dirty(&s_fb_cur);
                if (s_bench_active) s_bench_stage_t0 = sw_t0;
            } else {
                float inv  = 1.0f - t;
                float ease = 1.0f - inv * inv * inv;
                int scroll = (int)(ease * (float)OE_DISP_W);
                if (s_slide_dir > 0) {
                    oe_co5300_push_circle_swipe(s_fb_cur.px, s_fb_next.px, scroll, OE_DISP_H, NULL);
                } else {
                    oe_co5300_push_circle_swipe(s_fb_next.px, s_fb_cur.px, OE_DISP_W - scroll, OE_DISP_H, NULL);
                }
            }
            drew = true;
            float ms = (float)(esp_timer_get_time() - sw_t0) / 1000.0f;
            sys.last_frame_ms = ms;
            perf_record(&s_swipe_perf, ms);
        } else if (s_live_vm_active) {
            live_vm_step_render(&s_fb_cur, &tp, true, &sys);
            drew = true;
            float ms = (float)(esp_timer_get_time() - f_start) / 1000.0f;
            sys.last_frame_ms = ms;
            perf_record(&s_cur_perf, ms);
            sys.avg_frame_ms = (float)(s_cur_perf.sum_ms / s_cur_perf.frames);
            sys.slow_frames  = s_cur_perf.slow_frames;
        } else {
            bool for_demo = !s_touch_is_nav;
            if (g_demos[s_cur_idx]->step_and_render(&s_fb_cur, &tp, for_demo, &sys)) {
                int64_t render_end = esp_timer_get_time();
                long push_px = 0; // Pixels this frame pushes (for [SLOW_FRAME] diagnosis)
                if (s_fb_cur.dirty.full) push_px = (long)OE_DISP_W * OE_DISP_H;
                else for (int i = 0; i < s_fb_cur.dirty.count; i++) {
                    const oe_gfx_rect_t &r = s_fb_cur.dirty.rects[i];
                    push_px += (long)(r.x1 - r.x0 + 1) * (r.y1 - r.y0 + 1);
                }
                int r_cnt = 0;
                oe_gfx_flush(&s_fb_cur, &r_cnt);
                drew = true;
                float ms = (float)(esp_timer_get_time() - f_start) / 1000.0f;
                sys.last_frame_ms = ms;
                perf_record(&s_cur_perf, ms);
                sys.avg_frame_ms = (float)(s_cur_perf.sum_ms / s_cur_perf.frames);
                sys.slow_frames  = s_cur_perf.slow_frames;
                if (s_bench_active) {
                    perf_record(&s_bench_perf[s_cur_idx], ms);
                }
                if (ms > 16.0f) {
                    ESP_LOGW(TAG, "[SLOW_FRAME] demo=%s %.2fms (rects=%d, %ld px; until push %.2fms)",
                             g_demos[s_cur_idx]->id, ms, r_cnt, push_px,
                             (float)(render_end - f_start) / 1000.0f);
                }
            }
        }

        // 7. Logging runs after the frame is timed so it never inflates a frame's ms
        if (bench_report_due) bench_print_summary();

        if (f_start - last_log_us >= 4000000LL) {
            last_log_us = f_start;
            float avg = s_cur_perf.frames ? (float)(s_cur_perf.sum_ms / s_cur_perf.frames) : 0.0f;
            ESP_LOGI(TAG, "Perf [%s]: drawn=%lu avg=%.2fms max=%.2fms slow(>16ms)=%lu",
                     g_demos[s_cur_idx]->id, (unsigned long)s_cur_perf.frames,
                     avg, s_cur_perf.max_ms, (unsigned long)s_cur_perf.slow_frames);
        }

        // Frame pacing: 60 Hz (Performance), 30 Hz (Battery Saver), 20 Hz (Dimmed),
        // or Roadmap 2.1 + 2.2: Drop CPU 240 MHz -> 80 MHz DFS & sleep until TP_INT IRQ (<15 us wake)!
        int64_t elapsed_us = esp_timer_get_time() - f_start;
        if (!drew) {
            overrun_streak = 0;
            oe_power_set_cpu_boost(false);
            // Idle: sleep until touch / a button / 100 ms; 10 ms while a button release is pending
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(oe_btn_settling() ? 10 : 100));
            oe_power_set_cpu_boost(true);
        } else if (elapsed_us < (int64_t)frame_budget_us - 500LL) {
            overrun_streak = 0;
            int ms_left = (int)(((int64_t)frame_budget_us - elapsed_us) / 1000LL);
            if (ms_left >= 2) vTaskDelay(pdMS_TO_TICKS(ms_left - 1));
            else taskYIELD();
        } else {
            if (++overrun_streak >= 4) {
                overrun_streak = 0;
                vTaskDelay(1); // Prevent IDLE0 TWDT starvation on sustained overrun frames
            }
        }
    }
}
