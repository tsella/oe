// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#include "oe_power.h"
#include "oe_co5300.h"
#include "oe_qmi8658.h"
#include "oe_i2c_bus.h"
#include "oe_es7210.h"
#include "oe_ble.h"

#include "driver/gpio.h"
#include "driver/rtc_io.h"
#include "esp_log.h"
#include "esp_pm.h"
#include "esp_sleep.h"
#include "esp_timer.h"
#include "sdkconfig.h"

static const char *TAG = "oe_power";

static oe_pwr_fsm_t s_fsm             = {};
static bool         s_inited          = false;
static bool         s_lsleep_warned   = false;
#ifdef CONFIG_PM_ENABLE
static esp_pm_lock_handle_t s_cpu_lock = NULL;
static bool                 s_cpu_hi   = false;
#endif

// Hardware wake GPIOs on Waveshare ESP32-S3-Touch-AMOLED-1.75 / 1.75C
static constexpr gpio_num_t WAKE_TP_INT_GPIO = GPIO_NUM_11; // Active Low (RTC GPIO 11)
static constexpr gpio_num_t WAKE_BOOT_GPIO   = GPIO_NUM_0;  // Active Low (RTC GPIO 0)
static constexpr gpio_num_t WAKE_PWR_GPIO    = GPIO_NUM_3;  // Active High on -1.75C (RTC GPIO 3)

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

    oe_co5300_set_brightness(s_fsm.target_brightness);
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
        oe_co5300_set_brightness(level);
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

    // Re-assert the IMU gate until the chip actually acknowledges it (a failed CTRL7 write under
    // I2C contention leaves oe_qmi8658's state unchanged, so this retries on the next tick).
    if (act.imu_gate_changed || oe_qmi8658_is_active() != s_fsm.want_imu_active) {
        oe_qmi8658_set_active(s_fsm.want_imu_active);
    }

    if (act.display_sleep_changed) {
        if (s_fsm.want_display_sleep) {
            s_lsleep_warned = false;
            ESP_LOGI(TAG, "Entering %s (usb=%d, cpu_light_sleep=%d)",
                     oe_pwr_state_name(s_fsm.state), (int)usb_plugged,
                     (int)s_fsm.allow_cpu_light_sleep);
            oe_co5300_set_sleep(true);
        } else {
            oe_co5300_set_sleep(false);
            oe_co5300_set_brightness(s_fsm.target_brightness);
            ESP_LOGI(TAG, "Woke display -> %s (brightness=%u)",
                     oe_pwr_state_name(s_fsm.state), s_fsm.target_brightness);
        }
    } else if (act.brightness_changed && !s_fsm.want_display_sleep) {
        oe_co5300_set_brightness(s_fsm.target_brightness);
    }

    if (act.state_changed) {
        if (s_fsm.state == OE_PWR_ST_DIMMED) {
            if (s_fsm.profile == OE_PWR_PROFILE_SAVER) {
                oe_co5300_set_idle_mode(true); // Roadmap 2.4: CO5300 0x39 IDMON low-power AOD
            }
            ESP_LOGI(TAG, "Inactivity -> DIMMED (brightness=%u, 20 Hz, aod=%d)",
                     s_fsm.target_brightness, (int)(s_fsm.profile == OE_PWR_PROFILE_SAVER));
        } else if (s_fsm.state == OE_PWR_ST_ACTIVE) {
            oe_co5300_set_idle_mode(false); // Restore full 16.7M color immediately on wake
        }
    }

    // Battery-only ESP32-S3 Light Sleep (~1.5-3 mA) with instant Touch/BOOT wake (INV-P3 + Code Review P0-2)
    if (s_fsm.state == OE_PWR_ST_SLEEPING && s_fsm.allow_cpu_light_sleep) {
        gpio_wakeup_enable(WAKE_TP_INT_GPIO, GPIO_INTR_LOW_LEVEL);
        gpio_wakeup_enable(WAKE_BOOT_GPIO, GPIO_INTR_LOW_LEVEL);
        esp_sleep_enable_gpio_wakeup();
        esp_err_t slp_err = esp_light_sleep_start();
        // Always disable GPIO wakeup and restore TP_INT NEGEDGE ISR before continuing!
        gpio_wakeup_disable(WAKE_TP_INT_GPIO);
        gpio_wakeup_disable(WAKE_BOOT_GPIO);
        gpio_set_intr_type(WAKE_TP_INT_GPIO, GPIO_INTR_NEGEDGE);
        oe_btn_rearm_isr(); // BOOT/PWR edge ISRs (P2-5) were overridden by GPIO wake levels

        if (slp_err == ESP_OK) {
            oe_pwr_fsm_activity(&s_fsm, esp_timer_get_time());
            oe_pwr_fsm_step(&s_fsm, esp_timer_get_time(), usb_plugged, demo_needs_imu);
            if (s_fsm.want_imu_active) oe_qmi8658_set_active(true);
            oe_co5300_set_sleep(false);
            oe_co5300_set_brightness(s_fsm.target_brightness);
            ESP_LOGI(TAG, "Woke from Light Sleep via GPIO!");
            return true;
        }
        if (!s_lsleep_warned) {
            ESP_LOGW(TAG, "esp_light_sleep_start skipped (%s); staying in 80MHz tickless sleep",
                     esp_err_to_name(slp_err));
            s_lsleep_warned = true;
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
            return OE_WAKE_BUTTON; // PWR (GPIO 3 on -1.75C)
        case ESP_SLEEP_WAKEUP_EXT1: {
            uint64_t mask = esp_sleep_get_ext1_wakeup_status();
            if (mask & (1ULL << WAKE_TP_INT_GPIO)) return OE_WAKE_TOUCH;
            if (mask & (1ULL << WAKE_BOOT_GPIO))   return OE_WAKE_BUTTON;
            if (mask & (1ULL << WAKE_PWR_GPIO))    return OE_WAKE_BUTTON;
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
    oe_co5300_set_sleep(true);

    // Stop active audio capture and BLE radio before deep sleep (P0-8)
    if (oe_es7210_get_state() != OE_MIC_ST_UNINIT) {
        (void)oe_es7210_set_standby(true);
    }
    if (oe_ble_get_state() != OE_BLE_ST_UNINIT) {
        (void)oe_ble_sleep(true);
    }

    // QMI_INT1 has no RTC GPIO wake path on Waveshare 1.75 / 1.75C; always enter <15uA standby
    if (c.enable_imu_wom) {
        ESP_LOGW(TAG, "QMI8658 WoM ignored for deep sleep (no RTC GPIO path for QMI_INT1); entering IMU standby");
    }
    oe_qmi8658_set_active(false);

    // Clear any prior wake configuration and arm requested ESP32-S3 RTC wake sources
    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);

    const oe_board_info_t *bi = oe_board_get_info();
    const bool pwr_gpio_valid = (bi && !bi->has_tca9554);

    uint64_t ext1_low_mask = 0;
    if (c.wake_on_boot)  ext1_low_mask |= (1ULL << WAKE_BOOT_GPIO);
    if (c.wake_on_touch) ext1_low_mask |= (1ULL << WAKE_TP_INT_GPIO);

    const bool arm_pwr   = c.wake_on_pwr && pwr_gpio_valid;
    const bool arm_timer = (c.timer_wake_s > 0u);

    // Guarantee at least one valid wake source on this board variant (fallback to BOOT button)
    if (ext1_low_mask == 0 && !arm_pwr && !arm_timer) {
        ESP_LOGW(TAG, "No valid deep-sleep wake source armed for this board; falling back to BOOT (GPIO 0)");
        c.wake_on_boot = true;
        ext1_low_mask |= (1ULL << WAKE_BOOT_GPIO);
    }

    if (ext1_low_mask != 0) {
        if (ext1_low_mask & (1ULL << WAKE_BOOT_GPIO)) {
            rtc_gpio_pullup_en(WAKE_BOOT_GPIO);
            rtc_gpio_pulldown_dis(WAKE_BOOT_GPIO);
        }
        if (ext1_low_mask & (1ULL << WAKE_TP_INT_GPIO)) {
            rtc_gpio_pullup_en(WAKE_TP_INT_GPIO);
            rtc_gpio_pulldown_dis(WAKE_TP_INT_GPIO);
        }
        esp_sleep_enable_ext1_wakeup_io(ext1_low_mask, ESP_EXT1_WAKEUP_ANY_LOW);
    }

    // On -1.75C, PWR button is direct Active-High on RTC GPIO 3 (arm via EXT0 alongside EXT1)
    if (arm_pwr) {
        rtc_gpio_pulldown_en(WAKE_PWR_GPIO);
        rtc_gpio_pullup_dis(WAKE_PWR_GPIO);
        esp_sleep_enable_ext0_wakeup(WAKE_PWR_GPIO, 1);
    }

    if (arm_timer) {
        esp_sleep_enable_timer_wakeup((uint64_t)c.timer_wake_s * 1000000ULL);
    }

    ESP_LOGI(TAG, "Entering Deep Sleep (boot=%d touch=%d pwr=%d timer=%lus)",
             (int)((ext1_low_mask & (1ULL << WAKE_BOOT_GPIO)) != 0),
             (int)((ext1_low_mask & (1ULL << WAKE_TP_INT_GPIO)) != 0),
             (int)arm_pwr, (unsigned long)c.timer_wake_s);
    esp_deep_sleep_start();
}
