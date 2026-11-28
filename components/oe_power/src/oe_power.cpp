// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#include "oe_power.h"
#include "oe_disp.h"

#include "driver/gpio.h"
#include "driver/rtc_io.h"
#include "esp_log.h"
#include "esp_pm.h"
#include "esp_sleep.h"
#include "esp_timer.h"
#include "sdkconfig.h"

static const char *TAG = "oe_power";

static oe_pwr_fsm_t   s_fsm           = {};
static bool           s_inited        = false;
static bool           s_lsleep_warned = false;
static oe_power_ops_t s_ops           = {
    .set_imu_active       = NULL,
    .is_imu_active        = NULL,
    .rearm_btn_isr        = NULL,
    .prepare_deep_sleep   = NULL,
    .wake_tp_int_gpio     = -1,
    .wake_boot_gpio       = -1,
    .wake_pwr_gpio        = -1,
    .wake_pwr_active_high = true,
};
#ifdef CONFIG_PM_ENABLE
static esp_pm_lock_handle_t s_cpu_lock = NULL;
static bool                 s_cpu_hi   = false;
#endif

static void (*s_sleep_hooks[4])(void) = {};

void oe_power_set_ops(const oe_power_ops_t *ops) {
    if (ops) s_ops = *ops;
}

bool oe_power_add_sleep_hook(void (*fn)(void)) {
    if (!fn) return false;
    for (int i = 0; i < 4; i++) {
        if (s_sleep_hooks[i] == fn) return true;
        if (!s_sleep_hooks[i]) { s_sleep_hooks[i] = fn; return true; }
    }
    return false;
}

static oe_pwr_cfg_t default_kconfig_cfg(void) {
    oe_pwr_cfg_t c = {};
#ifdef CONFIG_OE_POWER_PROFILE_DEFAULT
    c.default_profile = (oe_pwr_profile_t)CONFIG_OE_POWER_PROFILE_DEFAULT;
#else
    c.default_profile = OE_PWR_PROFILE_PERFORMANCE;
#endif
#ifdef CONFIG_OE_POWER_ACTIVE_BRIGHTNESS
    c.active_brightness = (uint8_t)CONFIG_OE_POWER_ACTIVE_BRIGHTNESS;
#else
    c.active_brightness = 215;
#endif
#ifdef CONFIG_OE_POWER_SAVER_BRIGHTNESS
    c.saver_brightness = (uint8_t)CONFIG_OE_POWER_SAVER_BRIGHTNESS;
#else
    c.saver_brightness = 145;
#endif
#ifdef CONFIG_OE_POWER_DIM_BRIGHTNESS
    c.dim_brightness = (uint8_t)CONFIG_OE_POWER_DIM_BRIGHTNESS;
#else
    c.dim_brightness = 32;
#endif
#ifdef CONFIG_OE_POWER_DIM_TIMEOUT_S
    c.dim_timeout_s = (uint32_t)CONFIG_OE_POWER_DIM_TIMEOUT_S;
#else
    c.dim_timeout_s = 20;
#endif
#ifdef CONFIG_OE_POWER_SLEEP_TIMEOUT_S
    c.sleep_timeout_s = (uint32_t)CONFIG_OE_POWER_SLEEP_TIMEOUT_S;
#else
    c.sleep_timeout_s = 45;
#endif
#ifdef CONFIG_OE_POWER_SAVER_FPS_CAP
    c.saver_fps_cap = (uint8_t)CONFIG_OE_POWER_SAVER_FPS_CAP;
#else
    c.saver_fps_cap = 30;
#endif
#ifdef CONFIG_OE_POWER_GATE_IMU_IDLE
    c.gate_imu_idle = true;
#else
    c.gate_imu_idle = false;
#endif
#ifdef CONFIG_OE_POWER_LIGHT_SLEEP_ON_BATTERY
    c.light_sleep_batt = true;
#else
    c.light_sleep_batt = false;
#endif
    return c;
}

esp_err_t oe_power_init(void) {
    if (s_inited) return ESP_OK;
    oe_pwr_cfg_t cfg = default_kconfig_cfg();
    oe_pwr_fsm_init(&s_fsm, &cfg, esp_timer_get_time());
    s_inited  = true;

#ifdef CONFIG_PM_ENABLE
    // Roadmap 2.1: Auto DFS 240 MHz <-> 80 MHz on idle (APB stays 80 MHz -> QSPI & USB-JTAG rock-solid)
    esp_pm_config_t pm_cfg = {};
    pm_cfg.max_freq_mhz       = 240;
    pm_cfg.min_freq_mhz       = 80;
    pm_cfg.light_sleep_enable = false; // Battery light sleep handled explicitly by INV-P3
    esp_err_t pm_err = esp_pm_configure(&pm_cfg);
    if (pm_err != ESP_OK) {
        ESP_LOGW(TAG, "esp_pm_configure DFS skipped: %s", esp_err_to_name(pm_err));
    }
    if (!s_cpu_lock) {
        if (esp_pm_lock_create(ESP_PM_CPU_FREQ_MAX, 0, "oe_render", &s_cpu_lock) == ESP_OK) {
            oe_power_set_cpu_boost(true);
        }
    }
#endif

    oe_disp_set_brightness(s_fsm.target_brightness);
    ESP_LOGI(TAG, "Power Manager ready: profile=%s active_br=%u saver_br=%u dim=%lus sleep=%lus cap=%uHz imu_gate=%d dfs=%d",
             oe_pwr_profile_name(s_fsm.profile),
             cfg.active_brightness, cfg.saver_brightness,
             (unsigned long)cfg.dim_timeout_s, (unsigned long)cfg.sleep_timeout_s,
             cfg.saver_fps_cap, (int)cfg.gate_imu_idle,
#ifdef CONFIG_PM_ENABLE
             1
#else
             0
#endif
             );
    return ESP_OK;
}

void oe_power_set_profile(oe_pwr_profile_t profile) {
    if (!s_inited) oe_power_init();
    oe_pwr_fsm_set_profile(&s_fsm, profile, esp_timer_get_time());
    ESP_LOGI(TAG, "Runtime power profile -> %s", oe_pwr_profile_name(s_fsm.profile));
}

oe_pwr_profile_t oe_power_get_profile(void) {
    return s_inited ? s_fsm.profile : OE_PWR_PROFILE_PERFORMANCE;
}

oe_pwr_state_t oe_power_get_state(void) {
    return s_inited ? s_fsm.state : OE_PWR_ST_ACTIVE;
}

void oe_power_set_user_brightness(uint8_t level) {
    if (!s_inited) oe_power_init();
    oe_pwr_fsm_set_user_brightness(&s_fsm, level);
    if (s_fsm.state == OE_PWR_ST_ACTIVE && s_fsm.target_brightness != level) {
        s_fsm.target_brightness = level;
        oe_disp_set_brightness(level);
    }
}

void oe_power_notify_activity(void) {
    if (!s_inited) return;
    oe_pwr_fsm_activity(&s_fsm, esp_timer_get_time());
}

void oe_power_sleep_now(void) {
    if (!s_inited) return;
    if (s_fsm.profile == OE_PWR_PROFILE_PERFORMANCE) {
        // Auto-step to BALANCED so manual "Sleep Now" always works cleanly
        s_fsm.profile = OE_PWR_PROFILE_BALANCED;
    }
    oe_pwr_fsm_force_sleep(&s_fsm, esp_timer_get_time());
}

bool oe_power_is_sleeping(void) {
    return s_inited && (s_fsm.state == OE_PWR_ST_SLEEPING);
}

bool oe_power_is_imu_enabled(void) {
    return s_inited ? s_fsm.want_imu_active : true;
}

bool oe_power_wants_wifi_sleep(void) {
    return s_inited ? s_fsm.force_wifi_sleep : false;
}

void oe_power_set_cpu_boost(bool high_240mhz) {
#ifdef CONFIG_PM_ENABLE
    if (!s_cpu_lock || high_240mhz == s_cpu_hi) return;
    if (high_240mhz) esp_pm_lock_acquire(s_cpu_lock);
    else             esp_pm_lock_release(s_cpu_lock);
    s_cpu_hi = high_240mhz;
#else
    (void)high_240mhz;
#endif
}

bool oe_power_tick(bool usb_plugged, bool demo_needs_imu, uint32_t *out_frame_budget_us) {
    if (!s_inited) oe_power_init();

    int64_t now_us = esp_timer_get_time();
    oe_pwr_state_t before_st = s_fsm.state;
    oe_pwr_actions_t act = oe_pwr_fsm_step(&s_fsm, now_us, usb_plugged, demo_needs_imu);

    if (out_frame_budget_us) *out_frame_budget_us = s_fsm.target_frame_us;

    // Re-assert the IMU gate until the chip actually acknowledges it
    if (s_ops.set_imu_active &&
        (act.imu_gate_changed || (s_ops.is_imu_active && s_ops.is_imu_active() != s_fsm.want_imu_active))) {
        s_ops.set_imu_active(s_fsm.want_imu_active);
    }

    if (act.display_sleep_changed) {
        if (s_fsm.want_display_sleep) {
            s_lsleep_warned = false;
            ESP_LOGI(TAG, "Entering %s (usb=%d, cpu_light_sleep=%d)",
                     oe_pwr_state_name(s_fsm.state), (int)usb_plugged,
                     (int)s_fsm.allow_cpu_light_sleep);
            oe_disp_set_sleep(true);
        } else {
            oe_disp_set_sleep(false);
            oe_disp_set_brightness(s_fsm.target_brightness);
            ESP_LOGI(TAG, "Woke display -> %s (brightness=%u)",
                     oe_pwr_state_name(s_fsm.state), s_fsm.target_brightness);
        }
    } else if (act.brightness_changed && !s_fsm.want_display_sleep) {
        oe_disp_set_brightness(s_fsm.target_brightness);
    }

    if (act.state_changed) {
        const oe_disp_info_t *di = oe_disp_get_info();
        const bool has_aod = di ? di->has_aod_idle : false;
        if (s_fsm.state == OE_PWR_ST_DIMMED) {
            if (s_fsm.profile == OE_PWR_PROFILE_SAVER && has_aod) {
                oe_disp_set_idle_mode(true);
            }
            ESP_LOGI(TAG, "Inactivity -> DIMMED (brightness=%u, 20 Hz, aod=%d)",
                     s_fsm.target_brightness, (int)(s_fsm.profile == OE_PWR_PROFILE_SAVER && has_aod));
        } else if (s_fsm.state == OE_PWR_ST_ACTIVE && has_aod) {
            oe_disp_set_idle_mode(false);
        }
    }

    // Battery-only ESP32-S3 Light Sleep (~1.5-3 mA) with board-configured wake GPIOs (INV-P3)
    if (s_fsm.state == OE_PWR_ST_SLEEPING && s_fsm.allow_cpu_light_sleep) {
        bool any_wake = false;
        if (s_ops.wake_tp_int_gpio >= 0) {
            gpio_wakeup_enable((gpio_num_t)s_ops.wake_tp_int_gpio, GPIO_INTR_LOW_LEVEL);
            any_wake = true;
        }
        if (s_ops.wake_boot_gpio >= 0) {
            gpio_wakeup_enable((gpio_num_t)s_ops.wake_boot_gpio, GPIO_INTR_LOW_LEVEL);
            any_wake = true;
        }
        if (any_wake) {
            esp_sleep_enable_gpio_wakeup();
            esp_err_t slp_err = esp_light_sleep_start();
            if (s_ops.wake_tp_int_gpio >= 0) {
                gpio_wakeup_disable((gpio_num_t)s_ops.wake_tp_int_gpio);
                gpio_set_intr_type((gpio_num_t)s_ops.wake_tp_int_gpio, GPIO_INTR_NEGEDGE);
            }
            if (s_ops.wake_boot_gpio >= 0) {
                gpio_wakeup_disable((gpio_num_t)s_ops.wake_boot_gpio);
            }
            if (s_ops.rearm_btn_isr) s_ops.rearm_btn_isr();

            if (slp_err == ESP_OK) {
                oe_pwr_fsm_activity(&s_fsm, esp_timer_get_time());
                oe_pwr_fsm_step(&s_fsm, esp_timer_get_time(), usb_plugged, demo_needs_imu);
                if (s_fsm.want_imu_active && s_ops.set_imu_active) s_ops.set_imu_active(true);
                oe_disp_set_sleep(false);
                oe_disp_set_brightness(s_fsm.target_brightness);
                ESP_LOGI(TAG, "Woke from Light Sleep via GPIO!");
                return true;
            }
            if (!s_lsleep_warned) {
                ESP_LOGW(TAG, "esp_light_sleep_start skipped (%s); staying in 80MHz tickless sleep",
                         esp_err_to_name(slp_err));
                s_lsleep_warned = true;
            }
        }
    }

    return (before_st == OE_PWR_ST_SLEEPING && s_fsm.state != OE_PWR_ST_SLEEPING);
}

oe_wake_reason_t oe_power_get_wake_reason(void) {
    esp_sleep_wakeup_cause_t cause = esp_sleep_get_wakeup_cause();
    switch (cause) {
        case ESP_SLEEP_WAKEUP_UNDEFINED:
            return OE_WAKE_COLD_BOOT;
        case ESP_SLEEP_WAKEUP_TIMER:
            return OE_WAKE_TIMER;
        case ESP_SLEEP_WAKEUP_EXT0:
            return OE_WAKE_BUTTON;
        case ESP_SLEEP_WAKEUP_EXT1: {
            uint64_t mask = esp_sleep_get_ext1_wakeup_status();
            if (s_ops.wake_tp_int_gpio >= 0 && (mask & (1ULL << s_ops.wake_tp_int_gpio))) return OE_WAKE_TOUCH;
            if (s_ops.wake_boot_gpio >= 0   && (mask & (1ULL << s_ops.wake_boot_gpio)))   return OE_WAKE_BUTTON;
            if (s_ops.wake_pwr_gpio >= 0    && (mask & (1ULL << s_ops.wake_pwr_gpio)))    return OE_WAKE_BUTTON;
            return OE_WAKE_OTHER;
        }
        default:
            return OE_WAKE_OTHER;
    }
}

void oe_power_enter_deep_sleep(const oe_deep_sleep_cfg_t *cfg) {
    oe_deep_sleep_cfg_t c = {};
    if (cfg) {
        c = *cfg;
    } else {
        c.wake_on_boot = true;
    }

    // Put display to sleep first
    oe_disp_set_sleep(true);

    // Stop board-registered peripherals (audio, BLE, etc.) before deep sleep
    if (s_ops.prepare_deep_sleep) s_ops.prepare_deep_sleep();
    for (int i = 0; i < 4; i++) {
        if (s_sleep_hooks[i]) s_sleep_hooks[i]();
    }
    if (s_ops.set_imu_active) s_ops.set_imu_active(false);

    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);

    uint64_t ext1_low_mask = 0;
    if (c.wake_on_boot  && s_ops.wake_boot_gpio >= 0)   ext1_low_mask |= (1ULL << s_ops.wake_boot_gpio);
    if (c.wake_on_touch && s_ops.wake_tp_int_gpio >= 0) ext1_low_mask |= (1ULL << s_ops.wake_tp_int_gpio);

    const bool arm_pwr   = c.wake_on_pwr && (s_ops.wake_pwr_gpio >= 0);
    const bool arm_timer = (c.timer_wake_s > 0u);

    if (ext1_low_mask == 0 && !arm_pwr && !arm_timer && s_ops.wake_boot_gpio >= 0) {
        ESP_LOGW(TAG, "No valid deep-sleep wake source armed; falling back to BOOT GPIO %d", s_ops.wake_boot_gpio);
        ext1_low_mask |= (1ULL << s_ops.wake_boot_gpio);
    }

    if (ext1_low_mask != 0) {
        if (s_ops.wake_boot_gpio >= 0 && (ext1_low_mask & (1ULL << s_ops.wake_boot_gpio))) {
            rtc_gpio_pullup_en((gpio_num_t)s_ops.wake_boot_gpio);
            rtc_gpio_pulldown_dis((gpio_num_t)s_ops.wake_boot_gpio);
        }
        if (s_ops.wake_tp_int_gpio >= 0 && (ext1_low_mask & (1ULL << s_ops.wake_tp_int_gpio))) {
            rtc_gpio_pullup_en((gpio_num_t)s_ops.wake_tp_int_gpio);
            rtc_gpio_pulldown_dis((gpio_num_t)s_ops.wake_tp_int_gpio);
        }
        esp_sleep_enable_ext1_wakeup_io(ext1_low_mask, ESP_EXT1_WAKEUP_ANY_LOW);
    }

    if (arm_pwr) {
        gpio_num_t pwr = (gpio_num_t)s_ops.wake_pwr_gpio;
        if (s_ops.wake_pwr_active_high) {
            rtc_gpio_pulldown_en(pwr);
            rtc_gpio_pullup_dis(pwr);
            esp_sleep_enable_ext0_wakeup(pwr, 1);
        } else {
            rtc_gpio_pullup_en(pwr);
            rtc_gpio_pulldown_dis(pwr);
            esp_sleep_enable_ext0_wakeup(pwr, 0);
        }
    }

    if (arm_timer) {
        esp_sleep_enable_timer_wakeup((uint64_t)c.timer_wake_s * 1000000ULL);
    }

    ESP_LOGI(TAG, "Entering Deep Sleep (ext1=0x%llx pwr=%d timer=%lus)",
             (unsigned long long)ext1_low_mask, (int)arm_pwr, (unsigned long)c.timer_wake_s);
    esp_deep_sleep_start();
}
