// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Demo 3: Voyager 1 Live Telemetry — Mechanical Rolling Digits (Dirty-Rect Only!)
// Inspired by webdev.teknium.io:
//   - Family 04: NumberFlow — Voyager 1 live telemetry (#number-flow-voyager)
//   - Family 17: Odometer / Solari split-flap rolling counters (#odometer-mechanical)

#include "demo_registry.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

static constexpr double VOYAGER_BASE_KM = 24841920000.0; // ~166 AU
static constexpr double VOYAGER_KM_PER_S = 16.9995;
static constexpr double KM_PER_MI        = 1.609344;
static constexpr double KM_PER_AU        = 149597870.7;
static constexpr double C_KM_PER_S       = 299792.458;

static double  s_dist_km   = VOYAGER_BASE_KM;
static int     s_unit      = 0; // 0=KM, 1=MI, 2=AU
static int     s_warp_idx  = 0; // 1x, 100x, 10000x
static const double k_warps[3] = { 1.0, 100.0, 10000.0 };

static char    s_prev_main[24] = "";
static char    s_curr_main[24] = "";
static char    s_prev_lt[24]   = "";
static char    s_curr_lt[24]   = "";
static int64_t s_roll_start_us = 0;
static bool    s_rolling       = false;
static int64_t s_last_tick_us  = 0;
static bool    s_need_full     = true;

static void format_telemetry(char *main_out, size_t mlen, char *lt_out, size_t llen) {
    if (s_unit == 0) {
        // Millions of km + remainder formatted as 11 digits cleanly fitting 466px circle
        unsigned long long km = (unsigned long long)s_dist_km;
        snprintf(main_out, mlen, "%llu", km / 100ULL); // x100 km display (or last 9 digits)
        unsigned long long hi = km / 1000000ULL;
        unsigned long long lo = km % 1000000ULL;
        snprintf(main_out, mlen, "%05llu.%03llu", hi, lo / 1000ULL);
    } else if (s_unit == 1) {
        double mi = s_dist_km / KM_PER_MI;
        unsigned long long m = (unsigned long long)mi;
        snprintf(main_out, mlen, "%05llu.%03llu", m / 1000000ULL, (m % 1000000ULL) / 1000ULL);
    } else {
        double au = s_dist_km / KM_PER_AU;
        snprintf(main_out, mlen, "%07.4f", au);
    }

    int total_s = (int)(s_dist_km / C_KM_PER_S);
    int hh = total_s / 3600;
    int mm = (total_s % 3600) / 60;
    int ss = total_s % 60;
    snprintf(lt_out, llen, "%02d:%02d:%02d", hh, mm, ss);
}

static void draw_static_voyager(oe_gfx_surface_t *s, const demo_sys_ctx_t *sys) {
    oe_gfx_clear(s, oe_rgb(0, 0, 0));

    // Concentric deep-space orbital rings
    oe_gfx_draw_ring_aa(s, 233.0f, 233.0f, 218.0f, 2.5f, oe_rgb_hex(0x1E293B));
    oe_gfx_draw_arc_aa(s, 233.0f, 233.0f, 218.0f, 4.0f, -65.0f, 65.0f, oe_rgb_hex(0xF59E0B), true);
    oe_gfx_draw_arc_aa(s, 233.0f, 233.0f, 204.0f, 2.0f, 120.0f, 240.0f, oe_rgb_hex(0x38BDF8), true);

    static const char *k_unit_lbl[3] = { "MILLION KM FROM EARTH", "MILLION MI FROM EARTH", "ASTRONOMICAL UNITS (AU)" };
    oe_gfx_draw_text_centered(s, &oe_font_ui_15, 233, 126, k_unit_lbl[s_unit], oe_rgb_hex(0x94A3B8));

    // Recessed telemetry pill behind rolling digits
    oe_gfx_fill_rounded_rect_aa(s, 46, 154, 374, 82, 22, oe_rgb_hex(0x0B1220), oe_rgb_hex(0x1E293B), true);

    // Light-time & warp status cards
    oe_gfx_fill_rounded_rect_aa(s, 68, 254, 156, 78, 18, oe_rgb_hex(0x0B1220), oe_rgb_hex(0x1E293B), true);
    oe_gfx_fill_rounded_rect_aa(s, 242, 254, 156, 78, 18, oe_rgb_hex(0x0B1220), oe_rgb_hex(0x1E293B), true);

    oe_gfx_draw_text_centered(s, &oe_font_ui_15, 146, 266, "ONE-WAY LIGHT", oe_rgb_hex(0x64748B));
    oe_gfx_draw_text_centered(s, &oe_font_ui_15, 320, 266, "TIME WARP", oe_rgb_hex(0x64748B));

    static const char *k_warp_str[3] = { "1x REAL", "100x", "10,000x" };
    oe_gfx_draw_text_centered(s, &oe_font_ui_26, 320, 290, k_warp_str[s_warp_idx], oe_rgb_hex(0xF59E0B));

    oe_gfx_draw_text_centered(s, &oe_font_ui_15, 233, 354, "VELOCITY  16.9995 KM/S", oe_rgb_hex(0x38BDF8));

    format_telemetry(s_curr_main, sizeof(s_curr_main), s_curr_lt, sizeof(s_curr_lt));
    strlcpy(s_prev_main, s_curr_main, sizeof(s_prev_main));
    strlcpy(s_prev_lt, s_curr_lt, sizeof(s_prev_lt));

    int wm = oe_gfx_text_width(&oe_font_num_44, s_curr_main);
    oe_gfx_draw_rolling_digits(s, &oe_font_num_44, 233 - (wm >> 1), 170,
                               s_prev_main, s_curr_main, 1.0f,
                               oe_rgb_hex(0xF8FAFC), oe_rgb_hex(0x0B1220), true);

    int wl = oe_gfx_text_width(&oe_font_ui_26, s_curr_lt);
    oe_gfx_draw_rolling_digits(s, &oe_font_ui_26, 146 - (wl >> 1), 290,
                               s_prev_lt, s_curr_lt, 1.0f,
                               oe_rgb_hex(0x38BDF8), oe_rgb_hex(0x0B1220), true);

    demo_draw_chrome(s, &g_demo_voyager, sys->demo_index, sys->demo_count, NULL);
    oe_gfx_mark_full(s);
    s_need_full = false;
    s_rolling   = false;
}

static void voyager_init(void) {}

static void voyager_on_enter(oe_gfx_surface_t *s, const demo_sys_ctx_t *sys) {
    s_last_tick_us = sys->now_us;
    s_need_full    = true;
    draw_static_voyager(s, sys);
}

static void voyager_on_boot(void) {
    s_warp_idx  = (s_warp_idx + 1) % 3;
    s_need_full = true;
}

static bool voyager_step(oe_gfx_surface_t *s, const oe_touch_sample_t *tp,
                         bool touch_for_demo, const demo_sys_ctx_t *sys) {
    if (touch_for_demo && tp->just_released) {
        if (abs(tp->x - tp->start_x) < 12 && abs(tp->y - tp->start_y) < 12) {
            if (tp->x > 233 && tp->y >= 245 && tp->y <= 345) {
                s_warp_idx = (s_warp_idx + 1) % 3;
            } else {
                s_unit = (s_unit + 1) % 3;
            }
            s_need_full = true;
        } else if (abs(tp->y - tp->start_y) > 36) {
            // Vertical swipe changes time warp
            if (tp->y < tp->start_y && s_warp_idx < 2) s_warp_idx++;
            else if (tp->y > tp->start_y && s_warp_idx > 0) s_warp_idx--;
            s_need_full = true;
        }
    }

    if (s_need_full) {
        draw_static_voyager(s, sys);
        return true;
    }

    // Advance telemetry every 500 ms -> triggers crisp 240 ms mechanical rolling digit snap
    if (sys->now_us - s_last_tick_us >= 500000LL) {
        double dt_s = (double)(sys->now_us - s_last_tick_us) / 1000000.0;
        s_last_tick_us = sys->now_us;
        // Scale delta by warp so digits visibly roll even in 1x mode
        double eff_warp = (s_warp_idx == 0) ? 120.0 : (k_warps[s_warp_idx] * 20.0);
        s_dist_km += VOYAGER_KM_PER_S * dt_s * eff_warp;

        char next_main[24], next_lt[24];
        format_telemetry(next_main, sizeof(next_main), next_lt, sizeof(next_lt));
        if (strcmp(next_main, s_curr_main) != 0 || strcmp(next_lt, s_curr_lt) != 0) {
            strlcpy(s_prev_main, s_curr_main, sizeof(s_prev_main));
            strlcpy(s_curr_main, next_main, sizeof(s_curr_main));
            strlcpy(s_prev_lt, s_curr_lt, sizeof(s_prev_lt));
            strlcpy(s_curr_lt, next_lt, sizeof(s_curr_lt));
            s_roll_start_us = sys->now_us;
            s_rolling = true;
        }
    }

    if (!s_rolling) {
        return false; // 0-frame idle law! Zero SPI bytes pushed between ticks!
    }

    float prog = (float)(sys->now_us - s_roll_start_us) / 240000.0f;
    if (prog >= 1.0f) {
        prog = 1.0f;
        s_rolling = false;
    }

    int wm = oe_gfx_text_width(&oe_font_num_44, s_curr_main);
    oe_gfx_draw_rolling_digits(s, &oe_font_num_44, 233 - (wm >> 1), 170,
                               s_prev_main, s_curr_main, prog,
                               oe_rgb_hex(0xF8FAFC), oe_rgb_hex(0x0B1220), false);

    int wl = oe_gfx_text_width(&oe_font_ui_26, s_curr_lt);
    oe_gfx_draw_rolling_digits(s, &oe_font_ui_26, 146 - (wl >> 1), 290,
                               s_prev_lt, s_curr_lt, prog,
                               oe_rgb_hex(0x38BDF8), oe_rgb_hex(0x0B1220), false);

    return oe_gfx_is_dirty(s);
}

const oe_demo_t g_demo_voyager = {
    .id              = "numberflow-voyager",
    .title           = "VOYAGER 1 LIVE",
    .family          = "04 NumberFlow + 17 Odometer",
    .hint            = "TAP UNIT  |  SWIPE UP WARP",
    .init            = voyager_init,
    .on_enter        = voyager_on_enter,
    .on_exit         = NULL,
    .on_boot_btn     = voyager_on_boot,
    .step_and_render = voyager_step,
    .needs_imu       = false,
};
