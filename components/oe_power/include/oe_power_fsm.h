// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#pragma once

// ============================================================================
// oe_power_fsm.h — Portable Explicit Battery Saver & Sleep State Machine (SM-9)
// 100% host-testable (zero ESP-IDF dependencies).
// ============================================================================

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    OE_PWR_PROFILE_PERFORMANCE = 0, // 60 FPS, max brightness, no auto-dim/sleep
    OE_PWR_PROFILE_BALANCED    = 1, // 60 FPS active, auto-dim & sleep, on-demand IMU gating
    OE_PWR_PROFILE_SAVER       = 2, // 30 FPS cap, dimmed active OLED, fast sleep, IMU/Wi-Fi gating
} oe_pwr_profile_t;

typedef enum {
    OE_PWR_ST_ACTIVE = 0,
    OE_PWR_ST_DIMMED,
    OE_PWR_ST_SLEEPING,
} oe_pwr_state_t;

typedef struct {
    oe_pwr_profile_t default_profile;
    uint8_t          active_brightness; // e.g. 215
    uint8_t          saver_brightness;  // e.g. 145
    uint8_t          dim_brightness;    // e.g. 32
    uint32_t         dim_timeout_s;     // e.g. 20s (Balanced); Saver uses 60% of this
    uint32_t         sleep_timeout_s;   // e.g. 45s (Balanced); Saver uses 55% of this
    uint8_t          saver_fps_cap;     // e.g. 30 Hz
    bool             gate_imu_idle;     // Standby QMI8658 on non-IMU demos
    bool             light_sleep_batt;  // Allow esp_light_sleep_start() when !usb_plugged
} oe_pwr_cfg_t;

typedef struct {
    oe_pwr_cfg_t     cfg;
    oe_pwr_profile_t profile;
    oe_pwr_state_t   state;
    int64_t          last_activity_us;
    bool             user_brightness_set;
    uint8_t          user_brightness;
    uint8_t          target_brightness;
    uint32_t         target_frame_us;   // 16000 (60 Hz), 33333 (30 Hz), 50000 (20 Hz dimmed)
    bool             want_display_sleep;
    bool             want_imu_active;
    bool             allow_cpu_light_sleep;
    bool             force_wifi_sleep;
} oe_pwr_fsm_t;

typedef struct {
    bool state_changed;
    bool brightness_changed;
    bool display_sleep_changed;
    bool imu_gate_changed;
} oe_pwr_actions_t;

static inline void oe_pwr_fsm_init(oe_pwr_fsm_t *f, const oe_pwr_cfg_t *cfg, int64_t now_us) {
    if (!f || !cfg) return;
    f->cfg                 = *cfg;
    f->profile             = cfg->default_profile;
    f->state               = OE_PWR_ST_ACTIVE;
    f->last_activity_us    = now_us;
    f->user_brightness_set = false;
    f->user_brightness     = cfg->active_brightness;
    f->target_brightness   = (f->profile == OE_PWR_PROFILE_SAVER) ? cfg->saver_brightness : cfg->active_brightness;
    f->target_frame_us     = (f->profile == OE_PWR_PROFILE_SAVER && cfg->saver_fps_cap > 0)
                                 ? (1000000u / cfg->saver_fps_cap) : 16000u;
    f->want_display_sleep  = false;
    f->want_imu_active     = true;
    f->allow_cpu_light_sleep = false;
    f->force_wifi_sleep    = (f->profile == OE_PWR_PROFILE_SAVER);
}

static inline void oe_pwr_fsm_activity(oe_pwr_fsm_t *f, int64_t now_us) {
    if (!f) return;
    f->last_activity_us = now_us;
}

static inline void oe_pwr_fsm_set_user_brightness(oe_pwr_fsm_t *f, uint8_t level) {
    if (!f) return;
    f->user_brightness     = level;
    f->user_brightness_set = true;
}

static inline void oe_pwr_fsm_set_profile(oe_pwr_fsm_t *f, oe_pwr_profile_t p, int64_t now_us) {
    if (!f) return;
    if ((unsigned)p > (unsigned)OE_PWR_PROFILE_SAVER) p = OE_PWR_PROFILE_PERFORMANCE;
    f->profile             = p;
    f->user_brightness_set = false;
    f->last_activity_us    = now_us;
    f->force_wifi_sleep    = (f->profile == OE_PWR_PROFILE_SAVER) ||
                             (f->state == OE_PWR_ST_SLEEPING && f->allow_cpu_light_sleep);
}

static inline void oe_pwr_fsm_force_sleep(oe_pwr_fsm_t *f, int64_t now_us) {
    if (!f) return;
    // Push last_activity_us far enough back so next step enters SLEEPING cleanly (unless PERFORMANCE)
    f->last_activity_us = now_us - (int64_t)(f->cfg.sleep_timeout_s + 5u) * 1000000LL;
}

// Evaluate state transitions and desired hardware outputs (INV-P1..P5)
static inline oe_pwr_actions_t oe_pwr_fsm_step(oe_pwr_fsm_t *f,
                                               int64_t now_us,
                                               bool usb_plugged,
                                               bool demo_needs_imu) {
    oe_pwr_actions_t act = {};
    if (!f) return act;

    oe_pwr_state_t prev_st   = f->state;
    uint8_t        prev_br   = f->target_brightness;
    bool           prev_slp  = f->want_display_sleep;
    bool           prev_imu  = f->want_imu_active;

    int64_t idle_us = now_us - f->last_activity_us;
    if (idle_us < 0) idle_us = 0;

    // INV-P2: PERFORMANCE never auto-dims or auto-sleeps!
    if (f->profile == OE_PWR_PROFILE_PERFORMANCE) {
        f->state = OE_PWR_ST_ACTIVE;
    } else {
        uint64_t dim_s   = f->cfg.dim_timeout_s;
        uint64_t sleep_s = f->cfg.sleep_timeout_s;
        if (f->profile == OE_PWR_PROFILE_SAVER) {
            dim_s   = (dim_s * 60u) / 100u;
            sleep_s = (sleep_s * 55u) / 100u;
            if (dim_s < 5u) dim_s = 5u;
            if (sleep_s <= dim_s) sleep_s = dim_s + 5u;
        }
        int64_t dim_us   = (int64_t)dim_s * 1000000LL;
        int64_t sleep_us = (int64_t)sleep_s * 1000000LL;

        if (idle_us >= sleep_us)      f->state = OE_PWR_ST_SLEEPING;
        else if (idle_us >= dim_us)   f->state = OE_PWR_ST_DIMMED;
        else                          f->state = OE_PWR_ST_ACTIVE;
    }

    // Compute brightness, frame pacing, display sleep, IMU gating & CPU light-sleep guard
    if (f->state == OE_PWR_ST_SLEEPING) {
        f->want_display_sleep    = true;
        f->target_brightness     = 0;
        f->target_frame_us       = 50000u;
        f->want_imu_active       = false;
        // INV-P3: Never drop USB-Serial/JTAG via esp_light_sleep_start() while USB is plugged!
        f->allow_cpu_light_sleep = (!usb_plugged) && f->cfg.light_sleep_batt;
    } else if (f->state == OE_PWR_ST_DIMMED) {
        f->want_display_sleep    = false;
        f->target_brightness     = f->cfg.dim_brightness;
        f->target_frame_us       = 50000u; // 20 Hz when dimmed
        f->want_imu_active       = f->cfg.gate_imu_idle ? demo_needs_imu : true;
        f->allow_cpu_light_sleep = false;
    } else {
        f->want_display_sleep    = false;
        if (f->profile == OE_PWR_PROFILE_SAVER) {
            f->target_brightness = f->cfg.saver_brightness;
            uint8_t fps = f->cfg.saver_fps_cap ? f->cfg.saver_fps_cap : 30;
            f->target_frame_us   = 1000000u / fps;
        } else if (f->profile == OE_PWR_PROFILE_BALANCED && !usb_plugged) {
            // Subtle battery-aware brightness trim in Balanced mode
            uint8_t b = f->cfg.active_brightness;
            f->target_brightness = (b > 35) ? (uint8_t)(b - 35) : b;
            f->target_frame_us   = 16000u;
        } else {
            f->target_brightness = f->cfg.active_brightness;
            f->target_frame_us   = 16000u;
        }
        // Respect manual user brightness slider override inside FSM so brightness_changed
        // fires ONCE on change rather than every frame (Code Review P0-1).
        if (f->user_brightness_set) {
            f->target_brightness = f->user_brightness;
        }
        // INV-P4: On-demand IMU gating when profile != PERFORMANCE and gate_imu_idle is enabled
        bool gate = (f->profile != OE_PWR_PROFILE_PERFORMANCE) && f->cfg.gate_imu_idle;
        f->want_imu_active       = gate ? demo_needs_imu : true;
        f->allow_cpu_light_sleep = false;
    }

    f->force_wifi_sleep = (f->profile == OE_PWR_PROFILE_SAVER) ||
                          (f->state == OE_PWR_ST_SLEEPING && !usb_plugged);

    act.state_changed         = (f->state != prev_st);
    act.brightness_changed    = (!f->want_display_sleep && f->target_brightness != prev_br);
    act.display_sleep_changed = (f->want_display_sleep != prev_slp);
    act.imu_gate_changed      = (f->want_imu_active != prev_imu);
    return act;
}

static inline const char *oe_pwr_profile_name(oe_pwr_profile_t p) {
    switch (p) {
        case OE_PWR_PROFILE_PERFORMANCE: return "PERFORMANCE";
        case OE_PWR_PROFILE_BALANCED:    return "BALANCED";
        case OE_PWR_PROFILE_SAVER:       return "BATTERY SAVER";
        default:                         return "UNKNOWN";
    }
}

static inline const char *oe_pwr_state_name(oe_pwr_state_t s) {
    switch (s) {
        case OE_PWR_ST_ACTIVE:   return "ACTIVE";
        case OE_PWR_ST_DIMMED:   return "DIMMED";
        case OE_PWR_ST_SLEEPING: return "SLEEPING";
        default:                 return "UNKNOWN";
    }
}

#ifdef __cplusplus
}
#endif
