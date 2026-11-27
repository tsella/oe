// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Demo 7: LCARS / Arwes Circular Ops HUD — Real ESP32-S3 Hardware Telemetry
// Optimized for < 4 ms live telemetry refresh (dirty-rect only!):
// - Static orbital arcs, recessed cards & LCARS command pads drawn ONCE on on_enter() (or theme toggle)
// - Live 4 Hz updates dirty-rect ONLY the power/RF numbers and the 308x86 sparkline box (~2.5 ms total!)

#include "demo_registry.h"
#include "oe_es8311.h"
#include <stdio.h>
#include <math.h>

static constexpr int SPARK_N = 48;
static float   s_spark[SPARK_N];
static int     s_spark_head   = 0;
static int64_t s_last_upd_us  = 0;
static int     s_alert_mode   = 0;
static bool    s_static_dirty = true;
static bool    s_cmd_dirty    = false;
static char    s_cmd_feedback[32] = "SYS NOMINAL";

static void play_lcars_beep(float f0, float f1) {
    static EXT_RAM_BSS_ATTR int16_t beep_pcm[720];
    const float sr = 16000.0f;
    for (int i = 0; i < 720; i++) {
        float freq = (i < 360) ? f0 : f1;
        float env = (i < 32) ? ((float)i / 32.0f) : ((i > 620) ? (float)(720 - i) / 100.0f : 1.0f);
        beep_pcm[i] = (int16_t)(sinf(6.2831853f * freq * (float)i / sr) * env * 14000.0f);
    }
    oe_es8311_play_pcm_mono(beep_pcm, 720, 68);
}

static void draw_lcars_telemetry_only(oe_gfx_surface_t *s, const demo_sys_ctx_t *sys) {
    oe_rgb_t c_bg = oe_rgb_hex(0x0B1120);

    // 1. Power & RF values (tiny dirty rects inside top cards)
    oe_gfx_fill_rect(s, 78, 118, 138, 42, c_bg);
    char b1[24], b2[24];
    snprintf(b1, sizeof(b1), "%d%%", sys->pmic.batt_percent);
    snprintf(b2, sizeof(b2), "%dmV %s", sys->pmic.batt_mv,
             sys->pmic.charging ? "CHG" : (sys->pmic.usb_plugged ? "USB" : "BAT"));
    oe_gfx_draw_text_centered(s, &oe_font_ui_26, 147, 118, b1, oe_rgb_hex(0xF8FAFC));
    oe_gfx_draw_text_centered(s, &oe_font_ui_15, 147, 144, b2, oe_rgb_hex(0x94A3B8));

    oe_gfx_fill_rect(s, 250, 118, 138, 42, c_bg);
    const char *wst = sys->wifi.connected ? "ONLINE" : (sys->wifi.sleeping ? "SLEEP" : "IDLE");
    snprintf(b2, sizeof(b2), "RSSI %ddBm", sys->wifi.rssi);
    oe_gfx_draw_text_centered(s, &oe_font_ui_26, 319, 118, wst, oe_rgb_hex(0xF8FAFC));
    oe_gfx_draw_text_centered(s, &oe_font_ui_15, 319, 144, sys->wifi.connected ? b2 : "QSPI 80MHz", oe_rgb_hex(0x94A3B8));

    // 2. Center sparkline interior (310x86 dirty rect -> ~1.6 ms QSPI!)
    oe_gfx_fill_rect(s, 76, 186, 314, 88, c_bg);
    char fhdr[48];
    snprintf(fhdr, sizeof(fhdr), "FRAME %.1fms  AVG %.1fms  SLOW %lu",
             sys->last_frame_ms, sys->avg_frame_ms, (unsigned long)sys->slow_frames);
    oe_gfx_draw_text_centered(s, &oe_font_ui_15, 233, 188, fhdr, oe_rgb_hex(0xE2E8F0));

    uint16_t *fb = s->px;
    const int gx0 = 84, gy_base = 270, gh = 54;
    demo_hline_be(fb, gx0, gx0 + SPARK_N * 6, gy_base - gh, oe_rgb565_be(127, 29, 29));
    uint16_t ok_be   = oe_rgb565_be(52, 211, 153);
    uint16_t warn_be = oe_rgb565_be(251, 191, 36);
    uint16_t bad_be  = oe_rgb565_be(239, 68, 68);
    for (int i = 0; i < SPARK_N; i++) {
        int idx = (s_spark_head + i) % SPARK_N;
        float ms = s_spark[idx];
        if (ms < 0.2f) ms = 0.2f;
        if (ms > 18.0f) ms = 18.0f;
        int bh = (int)((ms / 16.0f) * (float)gh);
        if (bh > gh) bh = gh;
        uint16_t col = (ms > 15.8f) ? bad_be : ((ms > 13.0f) ? warn_be : ok_be);
        int bx = gx0 + i * 6;
        for (int y = gy_base - bh; y <= gy_base; y++) {
            demo_hline_be(fb, bx, bx + 3, y, col);
        }
    }
    oe_gfx_mark_dirty(s, 76, 186, 390, 274);
}

static void draw_lcars_static(oe_gfx_surface_t *s, const demo_sys_ctx_t *sys) {
    demo_clear_circle_black(s);

    oe_rgb_t c_pri = s_alert_mode ? oe_rgb_hex(0xEF4444) : oe_rgb_hex(0xF59E0B);
    oe_rgb_t c_sec = s_alert_mode ? oe_rgb_hex(0xF97316) : oe_rgb_hex(0x38BDF8);
    oe_rgb_t c_ter = s_alert_mode ? oe_rgb_hex(0xFCA5A5) : oe_rgb_hex(0xC084FC);
    oe_rgb_t c_bg  = oe_rgb_hex(0x0B1120);

    // Crisp orbital LCARS brackets (drawn ONCE on enter / alert toggle!)
    oe_gfx_draw_arc_aa(s, 233.0f, 233.0f, 214.0f, 10.0f, -54.0f, 54.0f, c_pri, true);
    oe_gfx_draw_arc_aa(s, 233.0f, 233.0f, 214.0f, 10.0f, 126.0f, 222.0f, c_sec, true);

    oe_gfx_fill_rounded_rect_aa(s, 68, 92, 158, 72, 16, c_bg, c_pri, true);
    oe_gfx_fill_rounded_rect_aa(s, 240, 92, 158, 72, 16, c_bg, c_sec, true);
    oe_gfx_draw_text_centered(s, &oe_font_ui_15, 147, 100, "POWER CORE", c_pri);
    oe_gfx_draw_text_centered(s, &oe_font_ui_15, 319, 100, "SUBSPACE RF", c_sec);

    oe_gfx_fill_rounded_rect_aa(s, 64, 178, 338, 104, 18, c_bg, oe_rgb_hex(0x1E293B), true);

    oe_gfx_fill_rounded_rect_aa(s, 72, 298, 102, 46, 18, c_pri, c_pri, false);
    oe_gfx_fill_rounded_rect_aa(s, 182, 298, 102, 46, 18, c_sec, c_sec, false);
    oe_gfx_fill_rounded_rect_aa(s, 292, 298, 102, 46, 18, c_ter, c_ter, false);

    oe_gfx_draw_text_centered(s, &oe_font_ui_20, 123, 311, "PING", oe_rgb(0, 0, 0));
    oe_gfx_draw_text_centered(s, &oe_font_ui_20, 233, 311, "ALERT", oe_rgb(0, 0, 0));
    oe_gfx_draw_text_centered(s, &oe_font_ui_20, 343, 311, "SCAN", oe_rgb(0, 0, 0));

    oe_gfx_draw_text_centered(s, &oe_font_ui_15, 233, 360, s_cmd_feedback, c_pri);
    demo_draw_chrome(s, &g_demo_lcars_hud, sys->demo_index, sys->demo_count, "STARFLEET OPS TELEMETRY");

    draw_lcars_telemetry_only(s, sys);
    oe_gfx_mark_full(s);
    s_static_dirty = false;
    s_cmd_dirty    = false;
}

static void lcars_init(void) {
    for (int i = 0; i < SPARK_N; i++) s_spark[i] = 8.5f;
}

static void lcars_on_enter(oe_gfx_surface_t *s, const demo_sys_ctx_t *sys) {
    s_last_upd_us  = sys->now_us;
    s_static_dirty = false;
    strlcpy(s_cmd_feedback, "SYS NOMINAL", sizeof(s_cmd_feedback));
    draw_lcars_static(s, sys);
}

static void lcars_on_boot(void) {
    s_alert_mode ^= 1;
    strlcpy(s_cmd_feedback, s_alert_mode ? "CONDITION RED" : "CONDITION GREEN", sizeof(s_cmd_feedback));
    s_static_dirty = true;
}

static bool lcars_step(oe_gfx_surface_t *s, const oe_touch_sample_t *tp,
                       bool touch_for_demo, const demo_sys_ctx_t *sys) {
    if (sys->last_frame_ms > 0.05f) {
        s_spark[s_spark_head] = sys->last_frame_ms;
        s_spark_head = (s_spark_head + 1) % SPARK_N;
    }

    if (touch_for_demo && tp->just_released &&
        abs(tp->x - tp->start_x) < 14 && abs(tp->y - tp->start_y) < 14) {
        if (tp->y >= 292 && tp->y <= 350) {
            if (tp->x >= 68 && tp->x <= 176) {
                strlcpy(s_cmd_feedback, "ES8311 CHIRP ACK", sizeof(s_cmd_feedback));
                play_lcars_beep(880.0f, 1318.5f);
                s_cmd_dirty = true;
            } else if (tp->x >= 180 && tp->x <= 286) {
                s_alert_mode ^= 1;
                strlcpy(s_cmd_feedback, s_alert_mode ? "RED ALERT ENGAGED" : "ALL CLEAR", sizeof(s_cmd_feedback));
                play_lcars_beep(s_alert_mode ? 520.0f : 1040.0f, s_alert_mode ? 380.0f : 1560.0f);
                s_static_dirty = true;
            } else if (tp->x >= 290 && tp->x <= 398) {
                bool ok = oe_wifi_start_manual_scan();
                strlcpy(s_cmd_feedback, ok ? "RF SCAN LAUNCHED" : "RF SCAN BUSY", sizeof(s_cmd_feedback));
                s_cmd_dirty = true;
            }
        }
    }

    if (s_static_dirty) {
        draw_lcars_static(s, sys);
        return true;
    }

    if (s_cmd_dirty) {
        oe_rgb_t c_pri = s_alert_mode ? oe_rgb_hex(0xEF4444) : oe_rgb_hex(0xF59E0B);
        oe_gfx_fill_rect(s, 100, 356, 266, 22, oe_rgb(0, 0, 0));
        oe_gfx_draw_text_centered(s, &oe_font_ui_15, 233, 360, s_cmd_feedback, c_pri);
        s_cmd_dirty = false;
    }

    // Dirty-rect refresh at 4 Hz (0 SPI bytes on idle frames between ticks!)
    if (sys->now_us - s_last_upd_us >= 250000LL) {
        s_last_upd_us = sys->now_us;
        draw_lcars_telemetry_only(s, sys);
    }

    return oe_gfx_is_dirty(s);
}

const oe_demo_t g_demo_lcars_hud = {
    .id              = "lcars-arwes-hud",
    .title           = "LCARS OPS HUD",
    .family          = "13 LCARS + Arwes",
    .hint            = "TAP PADS  |  LIVE TELEMETRY",
    .init            = lcars_init,
    .on_enter        = lcars_on_enter,
    .on_exit         = NULL,
    .on_boot_btn     = lcars_on_boot,
    .step_and_render = lcars_step,
    .needs_imu       = false,
};
