// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Board layer for Waveshare ESP32-S3-Touch-AMOLED-1.75 / 1.75C
// Implements SM-17 bring-up order (INV-BD1..INV-BD5) and exposes .rodata board/display metadata.

#include "oe_board.h"
#include "variants.inc"

#include "esp_log.h"
#include "oe_axp2101.h"
#include "oe_pcf85063.h"
#include "oe_tca9554.h"
#include "oe_btn.h"
#include "oe_co5300.h"
#include "oe_cst9217.h"
#include "oe_qmi8658.h"
#include "oe_es8311.h"
#include "oe_es7210.h"
#include "oe_power.h"

static const char *TAG = "oe_board";

static const oe_disp_info_t s_disp_info = {
    .board_id           = OE_BOARD_ID_STR,
    .width              = OE_DISP_W,
    .height             = OE_DISP_H,
    .shape              = OE_DISP_SHAPE_ROUND ? OE_SHAPE_ROUND : OE_SHAPE_RECT,
    .pixfmt             = (oe_pixfmt_t)OE_DISP_PIXFMT,
    .align_px           = OE_DISP_ALIGN_PX,
    .col_offset         = OE_DISP_COL_OFFSET,
    .row_offset         = OE_DISP_ROW_OFFSET,
    .rotation           = OE_DISP_ROTATION,
    .frame_budget_us    = OE_BOARD_FRAME_BUDGET_US,
    .default_brightness = 215,
    .has_hw_brightness  = (OE_DISP_HAS_HW_BRIGHTNESS != 0),
    .has_aod_idle       = true,
};

static oe_board_t s_board = {
    .board_id     = OE_BOARD_ID_STR,
    .variant_id   = NULL,
    .variant_name = NULL,
    .disp         = &s_disp_info,
    .bus_info     = { false, false, GPIO_NUM_NC, GPIO_NUM_NC, GPIO_NUM_NC, false },
    .rf           = {},
    .imu_mount    = {},
    .caps         = 0,
    .state        = OE_BOARD_ST_UNINIT,
};
static oe_board_fsm_t s_fsm         = {};
static uint32_t       s_inited_mask = 0;
static bool           s_base_inited = false;

const oe_disp_info_t *oe_disp_get_info(void) {
    return &s_disp_info;
}

const oe_board_t *oe_board_get(void) {
    return &s_board;
}

const char *oe_board_variant(void) {
    return s_board.variant_id ? s_board.variant_id : "unknown";
}

esp_err_t oe_board_init(oe_board_t *out, uint32_t init_mask) {
    // INV-BD3: idempotent if all requested subsystems are already initialized
    if (s_base_inited && (init_mask & ~s_inited_mask) == 0) {
        if (out) *out = s_board;
        return ESP_OK;
    }

    if (!s_base_inited) {
        uint32_t initial_caps = 0;
#if OE_BOARD_HAS_TOUCH
        initial_caps |= OE_CAP_TOUCH;
#endif
#if OE_BOARD_HAS_IMU
        initial_caps |= OE_CAP_IMU;
#endif
#if OE_BOARD_HAS_AUDIO_OUT
        initial_caps |= OE_CAP_AUDIO_OUT;
#endif
#if OE_BOARD_HAS_AUDIO_IN
        initial_caps |= OE_CAP_AUDIO_IN;
#endif
#if OE_BOARD_HAS_RTC
        initial_caps |= OE_CAP_RTC;
#endif
#if OE_BOARD_HAS_PMIC
        initial_caps |= OE_CAP_PMIC;
#endif
#if OE_BOARD_HAS_SD
        initial_caps |= OE_CAP_SD;
#endif
#if OE_BOARD_HAS_WIFI
        initial_caps |= OE_CAP_WIFI;
#endif
#if OE_BOARD_HAS_BTN_BOOT
        initial_caps |= OE_CAP_BTN_BOOT;
#endif
#if OE_BOARD_HAS_BTN_PWR
        initial_caps |= OE_CAP_BTN_PWR;
#endif
#if OE_DISP_SHAPE_ROUND
        initial_caps |= OE_CAP_ROUND;
#endif

        oe_board_fsm_init(&s_fsm, initial_caps);
        s_board.board_id  = OE_BOARD_ID_STR;
        s_board.disp      = &s_disp_info;
        s_board.rf        = { .max_tx_power_qdbm = OE_BOARD_RF_MAX_TX_QDBM, .ht20 = (OE_BOARD_RF_HT20 != 0) };
        s_board.imu_mount = {
            .swap_xy  = (OE_BOARD_IMU_SWAP_XY != 0),
            .invert_x = (OE_BOARD_IMU_INVERT_X != 0),
            .invert_y = (OE_BOARD_IMU_INVERT_Y != 0),
            .invert_z = (OE_BOARD_IMU_INVERT_Z != 0),
        };

        // SM-17 Step 1: Open shared I2C_NUM_0 bus + mutex
        esp_err_t err = oe_i2c_bus_open((gpio_num_t)OE_BOARD_I2C0_SDA, (gpio_num_t)OE_BOARD_I2C0_SCL);
        if (!oe_board_fsm_bus_ready(&s_fsm, err == ESP_OK)) {
            s_board.state = s_fsm.state;
            return err != ESP_OK ? err : ESP_FAIL;
        }

        // SM-17 Step 2 (INV-BD1): Power AXP2101 3.3V peripheral rails FIRST before probing downstream ICs
        err = oe_axp2101_init(0x34);
        if (!oe_board_fsm_rails_ready(&s_fsm, err == ESP_OK, true)) {
            s_board.state = s_fsm.state;
            return err != ESP_OK ? err : ESP_FAIL;
        }

        // SM-17 Step 3 (INV-BD2): Probe TCA9554 (0x20) to latch immutable variant from variants.inc
        bool has_tca = (oe_tca9554_init(0x20, 0x78) == ESP_OK);
        bool has_rtc = (oe_pcf85063_init(0x51) == ESP_OK);
        int var_idx  = has_tca ? 1 : 0;
        oe_board_fsm_latch_variant(&s_fsm, var_idx);
        oe_board_fsm_driver_result(&s_fsm, OE_CAP_RTC, has_rtc, false);

        const oe_board_variant_pins_t &vp = k_board_variants[var_idx];
        s_board.variant_id              = vp.id;
        s_board.variant_name            = vp.name;
        s_board.bus_info.has_tca9554    = has_tca;
        s_board.bus_info.has_pcf85063   = has_rtc;
        s_board.bus_info.lcd_rst_gpio   = (gpio_num_t)vp.lcd_rst_gpio;
        s_board.bus_info.tp_rst_gpio    = (gpio_num_t)vp.tp_rst_gpio;
        s_board.bus_info.i2s_mclk_gpio  = (gpio_num_t)vp.i2s_mclk_gpio;
        s_board.bus_info.latched        = true;
        oe_board_set_info(&s_board.bus_info);

        // Configure physical BOOT + PWR buttons via oe_btn
        oe_btn_cfg_t bcfg = {};
        bcfg.boot_gpio        = 0;
        bcfg.boot_active_high = false;
        bcfg.pwr_gpio         = vp.pwr_btn_gpio;
        bcfg.pwr_active_high  = vp.pwr_btn_active_high;
        if (has_tca && vp.pwr_btn_gpio < 0) {
            bcfg.pwr_ext_read = [](bool *out_down) -> bool {
                return oe_tca9554_read_pin(OE_TCA_PWR_BTN, out_down) == ESP_OK;
            };
        }
        oe_btn_init(&bcfg);

        // Wire board wake GPIOs & peripheral ops immediately so oe_power_get_wake_reason() works early
        oe_power_ops_t pops = {};
        pops.set_imu_active       = oe_qmi8658_set_active;
        pops.is_imu_active        = oe_qmi8658_is_active;
        pops.rearm_btn_isr        = oe_btn_rearm_isr;
        pops.prepare_deep_sleep   = []() {
            oe_es8311_stop();
            if (oe_es7210_get_state() != OE_MIC_ST_UNINIT) {
                (void)oe_es7210_set_standby(true);
            }
        };
        pops.wake_tp_int_gpio     = 11;
        pops.wake_boot_gpio       = 0;
        pops.wake_pwr_gpio        = has_tca ? -1 : 3;
        pops.wake_pwr_active_high = true;
        pops.enable_imu_wom       = [](uint16_t mg) -> esp_err_t {
            return oe_qmi8658_enable_wom(mg, 4);
        };
        oe_power_set_ops(&pops);
        s_base_inited = true;
    }

    const uint32_t todo = init_mask & ~s_inited_mask;
    esp_err_t err = ESP_OK;

    // Display (required)
    if (todo & OE_BOARD_INIT_DISPLAY) {
        err = oe_co5300_init(s_board.bus_info.lcd_rst_gpio, OE_DISP_PCLK_MHZ);
        if (!oe_board_fsm_driver_result(&s_fsm, 0, err == ESP_OK, true)) {
            s_board.state = s_fsm.state;
            return err != ESP_OK ? err : ESP_ERR_INVALID_STATE;
        }
        if ((todo & OE_BOARD_INIT_POWER) == 0) {
            oe_co5300_set_brightness(s_disp_info.default_brightness);
        }
        s_inited_mask |= OE_BOARD_INIT_DISPLAY;
    }

    // Touch (required on this board)
    if (todo & OE_BOARD_INIT_TOUCH) {
        oe_cst9217_info_t tp_info = {};
        err = oe_cst9217_init(s_board.bus_info.tp_rst_gpio, &tp_info);
        if (!oe_board_fsm_driver_result(&s_fsm, OE_CAP_TOUCH, err == ESP_OK, true)) {
            s_board.state = s_fsm.state;
            return err != ESP_OK ? err : ESP_ERR_INVALID_STATE;
        }
        s_inited_mask |= OE_BOARD_INIT_TOUCH;
    }

    // IMU (optional: INV-BD4 degrades cleanly if absent)
    if (todo & OE_BOARD_INIT_IMU) {
        oe_qmi8658_set_mount(&s_board.imu_mount);
        bool imu_ok = false;
        oe_qmi8658_init(&imu_ok);
        oe_board_fsm_driver_result(&s_fsm, OE_CAP_IMU, imu_ok, false);
        s_inited_mask |= OE_BOARD_INIT_IMU;
    }

    // Power manager (optional degrade) — ops already wired in base init
    if (todo & OE_BOARD_INIT_POWER) {
        err = oe_power_init();
        oe_board_fsm_driver_result(&s_fsm, OE_CAP_PMIC, err == ESP_OK, false);
        s_inited_mask |= OE_BOARD_INIT_POWER;
    }

    // Audio codec (ES8311 + NS4150B)
    if (todo & OE_BOARD_INIT_AUDIO) {
        err = oe_es8311_init(72);
        oe_board_fsm_driver_result(&s_fsm, OE_CAP_AUDIO_OUT, err == ESP_OK, false);
        s_inited_mask |= OE_BOARD_INIT_AUDIO;
    }

    oe_board_fsm_finish(&s_fsm);
    s_board.caps  = s_fsm.caps;
    s_board.state = s_fsm.state;

    ESP_LOGI(TAG, "Board ready: %s [%s] %dx%d %s (caps=0x%04lx, budget=%luus)",
             s_board.board_id, s_board.variant_id,
             (int)s_disp_info.width, (int)s_disp_info.height,
             s_disp_info.shape == OE_SHAPE_ROUND ? "round" : "rect",
             (unsigned long)s_board.caps, (unsigned long)s_disp_info.frame_budget_us);

    if (out) *out = s_board;
    return ESP_OK;
}
