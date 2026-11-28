// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#include "oe_btn.h"

#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "hal/gpio_ll.h"
#include "soc/gpio_struct.h"

typedef struct {
    oe_btn_fsm_t fsm;
    int          pin;
    bool         active_high;
} btn_hw_t;

typedef struct {
    bool     prev_down;
    bool     release_timing;
    uint32_t release_start_us;
} btn_poll_debounce_t;

static constexpr uint32_t PWR_EXT_CACHE_TTL_US = 5000u; // 5 ms TTL coalesces rapid expander I2C polls

static oe_btn_cfg_t        s_cfg            = { -1, false, -1, true, NULL };
static bool                s_inited         = false;
static btn_hw_t            s_boot_hw        = {};
static btn_hw_t            s_pwr_hw         = {};
static oe_btn_gesture_t    s_boot_gest      = {};
static oe_btn_gesture_t    s_pwr_gest       = {};
static btn_poll_debounce_t s_boot_poll      = {};
static btn_poll_debounce_t s_pwr_poll       = {};
static bool                s_pwr_ext_valid  = false;
static bool                s_pwr_ext_val    = false;
static uint32_t            s_pwr_ext_ts_us  = 0;
static portMUX_TYPE        s_btn_mux        = portMUX_INITIALIZER_UNLOCKED;
static oe_btn_isr_cb_t     s_btn_cb         = NULL;
static void               *s_btn_cb_ctx     = NULL;
static bool                s_btn_isr_on     = false;

static inline gpio_int_type_t btn_press_type(const btn_hw_t *b) {
    return b->active_high ? GPIO_INTR_POSEDGE : GPIO_INTR_NEGEDGE;
}
static inline gpio_int_type_t btn_release_type(const btn_hw_t *b) {
    return b->active_high ? GPIO_INTR_NEGEDGE : GPIO_INTR_POSEDGE;
}
static inline bool btn_level_down(const btn_hw_t *b) {
    int lvl = gpio_get_level((gpio_num_t)b->pin);
    return b->active_high ? (lvl != 0) : (lvl == 0);
}

// Coalesce s_cfg.pwr_ext_read() across back-to-back edge / is_down / poll_event calls on bare -1.75
static bool read_pwr_ext_cached(bool *out_down) {
    if (!s_cfg.pwr_ext_read || !out_down) return false;
    const uint32_t now = (uint32_t)esp_timer_get_time();
    portENTER_CRITICAL(&s_btn_mux);
    if (s_pwr_ext_valid && (uint32_t)(now - s_pwr_ext_ts_us) < PWR_EXT_CACHE_TTL_US) {
        *out_down = s_pwr_ext_val;
        portEXIT_CRITICAL(&s_btn_mux);
        return true;
    }
    portEXIT_CRITICAL(&s_btn_mux);

    bool down = false;
    if (!s_cfg.pwr_ext_read(&down)) {
        return false;
    }
    const uint32_t done_us = (uint32_t)esp_timer_get_time();
    portENTER_CRITICAL(&s_btn_mux);
    s_pwr_ext_val   = down;
    s_pwr_ext_ts_us = done_us;
    s_pwr_ext_valid = true;
    portEXIT_CRITICAL(&s_btn_mux);
    *out_down = down;
    return true;
}

// Non-ISR polled edge detector with zero-latency press and 30 ms quiet-up release debounce
static bool poll_debounced_edge(btn_poll_debounce_t *d, bool down, uint32_t now_us) {
    bool edge = false;
    portENTER_CRITICAL(&s_btn_mux);
    if (!d->prev_down) {
        if (down) {
            d->prev_down      = true;
            d->release_timing = false;
            edge              = true;
        }
    } else {
        if (down) {
            d->release_timing = false;
        } else if (!d->release_timing) {
            d->release_timing   = true;
            d->release_start_us = now_us;
        } else if ((uint32_t)(now_us - d->release_start_us) >= OE_BTN_RELEASE_DEBOUNCE_US) {
            d->prev_down      = false;
            d->release_timing = false;
        }
    }
    portEXIT_CRITICAL(&s_btn_mux);
    return edge;
}

static void IRAM_ATTR btn_isr(void *arg) {
    btn_hw_t *b = (arg != NULL) ? &s_pwr_hw : &s_boot_hw;
    oe_btn_isr_cb_t cb = NULL;
    void *cb_ctx = NULL;
    bool fired = false;

    portENTER_CRITICAL_ISR(&s_btn_mux);
    const uint32_t now = (uint32_t)esp_timer_get_time();
    if (b->fsm.state == OE_BTN_RELEASED) {
        if (oe_btn_fsm_press_edge(&b->fsm, now)) {
            gpio_ll_set_intr_type(&GPIO, b->pin, btn_release_type(b));
            fired  = true;
            cb     = s_btn_cb;
            cb_ctx = s_btn_cb_ctx;
        }
    } else {
        oe_btn_fsm_release_edge(&b->fsm, now);
    }
    portEXIT_CRITICAL_ISR(&s_btn_mux);

    if (fired && cb) {
        cb(cb_ctx);
    }
}

static bool btn_poll_take(btn_hw_t *b) {
    portENTER_CRITICAL(&s_btn_mux);
    const bool down = btn_level_down(b);
    const uint32_t now = (uint32_t)esp_timer_get_time();
    if (oe_btn_fsm_poll(&b->fsm, down, now)) {
        gpio_ll_set_intr_type(&GPIO, b->pin, btn_press_type(b));
        if (btn_level_down(b)) {
            oe_btn_fsm_press_edge(&b->fsm, now);
            gpio_ll_set_intr_type(&GPIO, b->pin, btn_release_type(b));
        }
    }
    bool pressed = oe_btn_fsm_take(&b->fsm);
    portEXIT_CRITICAL(&s_btn_mux);
    return pressed;
}

static void btn_resync(btn_hw_t *b) {
    portENTER_CRITICAL(&s_btn_mux);
    const uint32_t now = (uint32_t)esp_timer_get_time();
    oe_btn_state_t st = oe_btn_fsm_resync(&b->fsm, btn_level_down(b), now);
    gpio_ll_set_intr_type(&GPIO, b->pin, st == OE_BTN_PRESSED ? btn_release_type(b) : btn_press_type(b));
    portEXIT_CRITICAL(&s_btn_mux);
}

esp_err_t oe_btn_init(const oe_btn_cfg_t *cfg) {
    if (!cfg) return ESP_ERR_INVALID_ARG;

    bool was_isr_on = false;
    int old_boot = -1, old_pwr = -1;
    portENTER_CRITICAL(&s_btn_mux);
    was_isr_on      = s_btn_isr_on;
    old_boot        = s_cfg.boot_gpio;
    old_pwr         = s_cfg.pwr_gpio;
    s_btn_isr_on    = false;
    s_pwr_ext_valid = false;
    portEXIT_CRITICAL(&s_btn_mux);

    if (was_isr_on) {
        if (old_boot >= 0) (void)gpio_isr_handler_remove((gpio_num_t)old_boot);
        if (old_pwr >= 0)  (void)gpio_isr_handler_remove((gpio_num_t)old_pwr);
    }

    s_cfg = *cfg;
    bool s_prev_boot = false;
    bool s_prev_pwr  = false;

    if (s_cfg.boot_gpio >= 0) {
        gpio_config_t boot_cfg = {};
        boot_cfg.pin_bit_mask = (1ULL << s_cfg.boot_gpio);
        boot_cfg.mode         = GPIO_MODE_INPUT;
        boot_cfg.pull_up_en   = s_cfg.boot_active_high ? GPIO_PULLUP_DISABLE : GPIO_PULLUP_ENABLE;
        gpio_config(&boot_cfg);
        s_boot_hw.pin         = s_cfg.boot_gpio;
        s_boot_hw.active_high = s_cfg.boot_active_high;
        s_prev_boot           = btn_level_down(&s_boot_hw);
    }
    if (s_cfg.pwr_gpio >= 0) {
        gpio_config_t pwr_cfg = {};
        pwr_cfg.pin_bit_mask = (1ULL << s_cfg.pwr_gpio);
        pwr_cfg.mode         = GPIO_MODE_INPUT;
        pwr_cfg.pull_up_en   = s_cfg.pwr_active_high ? GPIO_PULLUP_DISABLE : GPIO_PULLUP_ENABLE;
        gpio_config(&pwr_cfg);
        s_pwr_hw.pin         = s_cfg.pwr_gpio;
        s_pwr_hw.active_high = s_cfg.pwr_active_high;
        s_prev_pwr           = btn_level_down(&s_pwr_hw);
    } else if (s_cfg.pwr_ext_read) {
        bool down = false;
        if (read_pwr_ext_cached(&down)) s_prev_pwr = down;
    }

    const uint32_t now = (uint32_t)esp_timer_get_time();
    oe_btn_gesture_init(&s_boot_gest, OE_BTN_DEFAULT_LONG_PRESS_US, OE_BTN_DEFAULT_DBL_CLICK_US);
    oe_btn_gesture_init(&s_pwr_gest,  OE_BTN_DEFAULT_LONG_PRESS_US, OE_BTN_DEFAULT_DBL_CLICK_US);
    s_boot_gest.down = s_prev_boot;
    if (s_prev_boot) {
        s_boot_gest.press_us               = now;
        s_boot_gest.suppress_release_click = true;
    }
    s_pwr_gest.down = s_prev_pwr;
    if (s_prev_pwr) {
        s_pwr_gest.press_us               = now;
        s_pwr_gest.suppress_release_click = true;
    }

    portENTER_CRITICAL(&s_btn_mux);
    s_boot_poll = { s_prev_boot, false, 0 };
    s_pwr_poll  = { s_prev_pwr,  false, 0 };
    s_inited    = true;
    portEXIT_CRITICAL(&s_btn_mux);
    return ESP_OK;
}

bool oe_btn_boot_edge(void) {
    if (!s_inited || s_cfg.boot_gpio < 0) return false;
    if (s_btn_isr_on) return btn_poll_take(&s_boot_hw);
    const bool down    = btn_level_down(&s_boot_hw);
    const uint32_t now = (uint32_t)esp_timer_get_time();
    return poll_debounced_edge(&s_boot_poll, down, now);
}

bool oe_btn_settling(void) {
    portENTER_CRITICAL(&s_btn_mux);
    bool settling = s_btn_isr_on &&
                    ((s_cfg.boot_gpio >= 0 && s_boot_hw.fsm.state == OE_BTN_PRESSED) ||
                     (s_cfg.pwr_gpio >= 0  && s_pwr_hw.fsm.state == OE_BTN_PRESSED));
    portEXIT_CRITICAL(&s_btn_mux);
    return settling;
}

esp_err_t oe_btn_enable_wake_isr(oe_btn_isr_cb_t on_press, void *ctx) {
    if (!s_inited) return ESP_ERR_INVALID_STATE;

    portENTER_CRITICAL(&s_btn_mux);
    s_btn_cb     = on_press;
    s_btn_cb_ctx = ctx;
    if (s_btn_isr_on) {
        portEXIT_CRITICAL(&s_btn_mux);
        oe_btn_rearm_isr();
        return ESP_OK;
    }
    portEXIT_CRITICAL(&s_btn_mux);

    bool boot_added = false;
    if (s_cfg.boot_gpio >= 0) {
        btn_resync(&s_boot_hw);
        esp_err_t err = gpio_isr_handler_add((gpio_num_t)s_cfg.boot_gpio, btn_isr, NULL);
        if (err == ESP_ERR_INVALID_STATE) {
            err = gpio_install_isr_service(0);
            if (err == ESP_OK) err = gpio_isr_handler_add((gpio_num_t)s_cfg.boot_gpio, btn_isr, NULL);
        }
        if (err != ESP_OK) return err;
        boot_added = true;
    }

    if (s_cfg.pwr_gpio >= 0) {
        btn_resync(&s_pwr_hw);
        esp_err_t err = gpio_isr_handler_add((gpio_num_t)s_cfg.pwr_gpio, btn_isr, (void *)1);
        if (err == ESP_ERR_INVALID_STATE) {
            err = gpio_install_isr_service(0);
            if (err == ESP_OK) err = gpio_isr_handler_add((gpio_num_t)s_cfg.pwr_gpio, btn_isr, (void *)1);
        }
        if (err != ESP_OK) {
            if (boot_added) gpio_isr_handler_remove((gpio_num_t)s_cfg.boot_gpio);
            return err;
        }
    }

    portENTER_CRITICAL(&s_btn_mux);
    s_btn_isr_on = true;
    portEXIT_CRITICAL(&s_btn_mux);
    return ESP_OK;
}

void oe_btn_rearm_isr(void) {
    if (!s_btn_isr_on) return;
    if (s_cfg.boot_gpio >= 0) btn_resync(&s_boot_hw);
    if (s_cfg.pwr_gpio >= 0)  btn_resync(&s_pwr_hw);
}

bool oe_btn_pwr_edge(void) {
    if (!s_inited) return false;
    if (s_cfg.pwr_ext_read) {
        bool down = false;
        if (!read_pwr_ext_cached(&down)) return false; // Ignore transient I2C contention
        const uint32_t now = (uint32_t)esp_timer_get_time();
        return poll_debounced_edge(&s_pwr_poll, down, now);
    }
    if (s_cfg.pwr_gpio < 0) return false;
    if (s_btn_isr_on) return btn_poll_take(&s_pwr_hw);
    const bool down    = btn_level_down(&s_pwr_hw);
    const uint32_t now = (uint32_t)esp_timer_get_time();
    return poll_debounced_edge(&s_pwr_poll, down, now);
}

bool oe_btn_boot_is_down(void) {
    if (!s_inited || s_cfg.boot_gpio < 0) return false;
    return btn_level_down(&s_boot_hw);
}

bool oe_btn_pwr_is_down(void) {
    if (!s_inited) return false;
    if (s_cfg.pwr_ext_read) {
        bool down = false;
        return read_pwr_ext_cached(&down) ? down : s_pwr_gest.down;
    }
    if (s_cfg.pwr_gpio < 0) return false;
    return btn_level_down(&s_pwr_hw);
}

oe_btn_event_t oe_btn_boot_poll_event(uint32_t *out_hold_ms) {
    if (out_hold_ms) *out_hold_ms = 0;
    if (!s_inited || s_cfg.boot_gpio < 0) return OE_BTN_EV_NONE;
    uint32_t now = (uint32_t)esp_timer_get_time();
    oe_btn_event_t ev = oe_btn_gesture_update(&s_boot_gest, btn_level_down(&s_boot_hw), now);
    if (out_hold_ms) *out_hold_ms = s_boot_gest.hold_us / 1000u;
    return ev;
}

oe_btn_event_t oe_btn_pwr_poll_event(uint32_t *out_hold_ms) {
    if (out_hold_ms) *out_hold_ms = 0;
    if (!s_inited) return OE_BTN_EV_NONE;
    bool down = false;
    if (s_cfg.pwr_ext_read) {
        if (!read_pwr_ext_cached(&down)) return OE_BTN_EV_NONE;
    } else if (s_cfg.pwr_gpio >= 0) {
        down = btn_level_down(&s_pwr_hw);
    } else {
        return OE_BTN_EV_NONE;
    }
    uint32_t now = (uint32_t)esp_timer_get_time();
    oe_btn_event_t ev = oe_btn_gesture_update(&s_pwr_gest, down, now);
    if (out_hold_ms) *out_hold_ms = s_pwr_gest.hold_us / 1000u;
    return ev;
}
