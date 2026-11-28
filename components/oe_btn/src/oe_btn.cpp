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

static oe_btn_cfg_t    s_cfg        = { -1, false, -1, true, NULL };
static bool            s_inited     = false;
static btn_hw_t        s_boot_hw    = {};
static btn_hw_t        s_pwr_hw     = {};
static oe_btn_gesture_t s_boot_gest = {};
static oe_btn_gesture_t s_pwr_gest  = {};
static bool            s_prev_boot  = false;
static bool            s_prev_pwr   = false;
static portMUX_TYPE    s_btn_mux    = portMUX_INITIALIZER_UNLOCKED;
static oe_btn_isr_cb_t s_btn_cb     = NULL;
static void           *s_btn_cb_ctx = NULL;
static bool            s_btn_isr_on = false;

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

static void IRAM_ATTR btn_isr(void *arg) {
    btn_hw_t *b = (arg != NULL) ? &s_pwr_hw : &s_boot_hw;
    portENTER_CRITICAL_ISR(&s_btn_mux);
    const uint32_t now = (uint32_t)esp_timer_get_time();
    if (b->fsm.state == OE_BTN_RELEASED) {
        oe_btn_fsm_press_edge(&b->fsm, now);
        gpio_ll_set_intr_type(&GPIO, b->pin, btn_release_type(b));
    } else {
        oe_btn_fsm_release_edge(&b->fsm, now);
    }
    portEXIT_CRITICAL_ISR(&s_btn_mux);
    if (s_btn_cb) s_btn_cb(s_btn_cb_ctx);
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
    s_cfg = *cfg;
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
        if (s_cfg.pwr_ext_read(&down)) s_prev_pwr = down;
    }
    oe_btn_gesture_init(&s_boot_gest, OE_BTN_DEFAULT_LONG_PRESS_US, OE_BTN_DEFAULT_DBL_CLICK_US);
    oe_btn_gesture_init(&s_pwr_gest,  OE_BTN_DEFAULT_LONG_PRESS_US, OE_BTN_DEFAULT_DBL_CLICK_US);
    s_boot_gest.down = s_prev_boot;
    s_pwr_gest.down  = s_prev_pwr;
    s_inited = true;
    return ESP_OK;
}

bool oe_btn_boot_edge(void) {
    if (!s_inited || s_cfg.boot_gpio < 0) return false;
    if (s_btn_isr_on) return btn_poll_take(&s_boot_hw);
    bool down = btn_level_down(&s_boot_hw);
    bool edge = (down && !s_prev_boot);
    s_prev_boot = down;
    return edge;
}

bool oe_btn_settling(void) {
    return s_btn_isr_on &&
           ((s_cfg.boot_gpio >= 0 && s_boot_hw.fsm.state == OE_BTN_PRESSED) ||
            (s_cfg.pwr_gpio >= 0  && s_pwr_hw.fsm.state == OE_BTN_PRESSED));
}

esp_err_t oe_btn_enable_wake_isr(oe_btn_isr_cb_t on_press, void *ctx) {
    if (!s_inited) return ESP_ERR_INVALID_STATE;
    s_btn_cb     = on_press;
    s_btn_cb_ctx = ctx;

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

    s_btn_isr_on = true;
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
        if (!s_cfg.pwr_ext_read(&down)) return false; // Ignore transient I2C contention
        bool edge = (down && !s_prev_pwr);
        s_prev_pwr = down;
        return edge;
    }
    if (s_cfg.pwr_gpio < 0) return false;
    if (s_btn_isr_on) return btn_poll_take(&s_pwr_hw);
    bool down = btn_level_down(&s_pwr_hw);
    bool edge = (down && !s_prev_pwr);
    s_prev_pwr = down;
    return edge;
}

bool oe_btn_boot_is_down(void) {
    if (!s_inited || s_cfg.boot_gpio < 0) return false;
    return btn_level_down(&s_boot_hw);
}

bool oe_btn_pwr_is_down(void) {
    if (!s_inited) return false;
    if (s_cfg.pwr_ext_read) {
        bool down = false;
        return s_cfg.pwr_ext_read(&down) ? down : s_pwr_gest.down;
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
        if (!s_cfg.pwr_ext_read(&down)) return OE_BTN_EV_NONE;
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
