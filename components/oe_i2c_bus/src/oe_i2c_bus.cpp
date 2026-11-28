// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#include "oe_i2c_bus.h"

#include <string.h>
#include <stdlib.h>
#include <sys/time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_attr.h"
#include "hal/gpio_ll.h"
#include "soc/gpio_struct.h"
#include <atomic>
#include "oe_btn_fsm.h"

static const char *TAG = "oe_i2c_bus";

#if defined(OE_BOARD_I2C0_SDA) && (OE_BOARD_I2C0_SDA >= 0)
static constexpr gpio_num_t PIN_I2C_SDA = (gpio_num_t)OE_BOARD_I2C0_SDA;
#else
static constexpr gpio_num_t PIN_I2C_SDA = GPIO_NUM_15;
#endif
#if defined(OE_BOARD_I2C0_SCL) && (OE_BOARD_I2C0_SCL >= 0)
static constexpr gpio_num_t PIN_I2C_SCL = (gpio_num_t)OE_BOARD_I2C0_SCL;
#else
static constexpr gpio_num_t PIN_I2C_SCL = GPIO_NUM_14;
#endif
static constexpr uint8_t    ADDR_TCA    = 0x20;
static constexpr uint8_t    ADDR_AXP    = 0x34;
static constexpr uint8_t    ADDR_RTC    = 0x51;

enum bus_state_t { BUS_UNINIT = 0, BUS_READY };
static bus_state_t             s_state     = BUS_UNINIT;
static oe_board_info_t         s_info      = {};
static SemaphoreHandle_t       s_mutex     = NULL;
static i2c_master_bus_handle_t s_bus       = NULL;
static i2c_master_dev_handle_t s_axp_dev   = NULL;
static i2c_master_dev_handle_t s_rtc_dev   = NULL;
static i2c_master_dev_handle_t s_tca_dev   = NULL;
static bool                    s_prev_boot = false;
static bool                    s_prev_pwr  = false;

// Button wake ISRs: debounce FSM SM-15 (oe_btn_fsm.h). RELEASED arms only the press-direction
// edge (latches at once); PRESSED arms only the release direction and timestamps its edges; the
// task-side poll releases after the pin reads released with no edge for 30 ms. No decision is
// taken from a level read during contact bounce (that lost presses and stuck the FSM "down").
typedef struct {
    oe_btn_fsm_t fsm;
    int          pin;
    bool         active_high;
} btn_hw_t;
static btn_hw_t                s_boot_hw = {};
static btn_hw_t                s_pwr_hw  = {};
static portMUX_TYPE            s_btn_mux = portMUX_INITIALIZER_UNLOCKED;
static oe_btn_isr_cb_t         s_btn_cb       = NULL;
static void                   *s_btn_cb_ctx   = NULL;
static bool                    s_btn_isr_on   = false;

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
        oe_btn_fsm_press_edge(&b->fsm, now); // The edge itself proves the press: latch now
        gpio_ll_set_intr_type(&GPIO, b->pin, btn_release_type(b));
    } else {
        oe_btn_fsm_release_edge(&b->fsm, now); // Bounce or release: only timestamped
    }
    portEXIT_CRITICAL_ISR(&s_btn_mux);
    if (s_btn_cb) s_btn_cb(s_btn_cb_ctx); // Wake the loop (press, or to poll the release)
}

// Task context: release once stable, re-arm the press edge, take a latched press
static bool btn_poll_take(btn_hw_t *b) {
    portENTER_CRITICAL(&s_btn_mux);
    const bool down = btn_level_down(b);
    const uint32_t now = (uint32_t)esp_timer_get_time();
    if (oe_btn_fsm_poll(&b->fsm, down, now)) {
        gpio_ll_set_intr_type(&GPIO, b->pin, btn_press_type(b));
        // Pressed again between the level read and the re-arm: its edge came too early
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

static oe_pmic_status_t        s_last_pmic      = { 0, 0, false, false, false };
static oe_pmic_telemetry_t     s_last_telemetry = { 0, 0, 0, 0.0f, 0, false, false, false };

// Howard Hinnant pure-integer UTC epoch conversion (zero global TZ env mutation!)
static int64_t utc_to_epoch(int y, int m, int d, int hh, int mm, int ss) {
    y -= (m <= 2);
    int era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153u * (unsigned)(m + (m > 2 ? -3 : 9)) + 2u) / 5u + (unsigned)d - 1u;
    unsigned doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
    int64_t days = (int64_t)era * 146097LL + (int64_t)doe - 719468LL;
    return days * 86400LL + (int64_t)hh * 3600LL + (int64_t)mm * 60LL + (int64_t)ss;
}

static esp_err_t write_reg(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t val) {
    if (!dev) return ESP_FAIL;
    uint8_t buf[2] = { reg, val };
    return i2c_master_transmit(dev, buf, 2, 40);
}

static esp_err_t read_regs(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t *out, size_t len) {
    if (!dev) return ESP_FAIL;
    return i2c_master_transmit_receive(dev, &reg, 1, out, len, 40);
}

esp_err_t oe_i2c_bus_init(oe_board_info_t *out_info) {
    if (s_state == BUS_READY) {
        if (out_info) *out_info = s_info;
        return ESP_OK;
    }

    if (!s_mutex) s_mutex = xSemaphoreCreateMutex();
    if (!s_mutex) return ESP_ERR_NO_MEM;

    // Configure BOOT button (GPIO 0, active low)
    gpio_config_t boot_cfg = {};
    boot_cfg.pin_bit_mask = (1ULL << GPIO_NUM_0);
    boot_cfg.mode = GPIO_MODE_INPUT;
    boot_cfg.pull_up_en = GPIO_PULLUP_ENABLE;
    gpio_config(&boot_cfg);

    i2c_master_bus_config_t bus_cfg = {};
    bus_cfg.i2c_port = I2C_NUM_0;
    bus_cfg.sda_io_num = PIN_I2C_SDA;
    bus_cfg.scl_io_num = PIN_I2C_SCL;
    bus_cfg.clk_source = I2C_CLK_SRC_DEFAULT;
    bus_cfg.glitch_ignore_cnt = 7;
    bus_cfg.flags.enable_internal_pullup = true;

    esp_err_t ret = i2c_new_master_bus(&bus_cfg, &s_bus);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "i2c_new_master_bus failed: %s", esp_err_to_name(ret));
        return ret;
    }

    // INV-B1: Power AXP2101 3.3V peripheral rails FIRST before scanning/probing downstream ICs
    i2c_device_config_t axp_cfg = {};
    axp_cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    axp_cfg.device_address  = ADDR_AXP;
    axp_cfg.scl_speed_hz    = 400000;
    if (i2c_master_bus_add_device(s_bus, &axp_cfg, &s_axp_dev) == ESP_OK) {
        uint8_t ldo_en = 0;
        if (read_regs(s_axp_dev, 0x90, &ldo_en, 1) == ESP_OK) {
            write_reg(s_axp_dev, 0x92, 0x1C); // ALDO1 = 3.3V
            write_reg(s_axp_dev, 0x93, 0x1C); // ALDO2 = 3.3V
            write_reg(s_axp_dev, 0x90, ldo_en | 0x0F);
            write_reg(s_axp_dev, 0x30, 0x3F); // ADC channels on
            write_reg(s_axp_dev, 0x68, 0x01); // Fuel gauge / batt detect
            vTaskDelay(pdMS_TO_TICKS(25));
            ESP_LOGI(TAG, "AXP2101 ready (LDO0=0x%02X -> 0x%02X)", ldo_en, ldo_en | 0x0F);
        }
    }

    // INV-B2: Probe TCA9554 (0x20) & PCF85063 (0x51) to lock immutable board variant pinout
    memset(&s_info, 0, sizeof(s_info));
    char found[128] = "";
    for (uint8_t a = 0x08; a < 0x78; a++) {
        if (i2c_master_probe(s_bus, a, 15) == ESP_OK) {
            char tmp[8];
            snprintf(tmp, sizeof(tmp), "0x%02X ", a);
            strncat(found, tmp, sizeof(found) - strlen(found) - 1);
            if (a == ADDR_TCA) s_info.has_tca9554  = true;
            if (a == ADDR_RTC) s_info.has_pcf85063 = true;
        }
    }
    s_info.lcd_rst_gpio  = s_info.has_tca9554 ? GPIO_NUM_39 : GPIO_NUM_1;
    s_info.tp_rst_gpio   = s_info.has_tca9554 ? GPIO_NUM_40 : GPIO_NUM_2;
    s_info.i2s_mclk_gpio = s_info.has_tca9554 ? GPIO_NUM_42 : GPIO_NUM_16;
    ESP_LOGI(TAG, "I2C scan: [ %s] -> %s", found, s_info.has_tca9554 ? "1.75 (bare)" : "1.75C (cased)");

    // Attach PCF85063 RTC if present and restore UTC system clock
    if (s_info.has_pcf85063) {
        i2c_device_config_t rtc_cfg = {};
        rtc_cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
        rtc_cfg.device_address  = ADDR_RTC;
        rtc_cfg.scl_speed_hz    = 400000;
        if (i2c_master_bus_add_device(s_bus, &rtc_cfg, &s_rtc_dev) == ESP_OK) {
            uint8_t regs[7] = {0};
            if (read_regs(s_rtc_dev, 0x04, regs, 7) == ESP_OK) {
                auto bcd = [](uint8_t v) -> int { return ((v >> 4) * 10) + (v & 0x0F); };
                int sec  = bcd(regs[0] & 0x7F);
                int min  = bcd(regs[1] & 0x7F);
                int hour = bcd(regs[2] & 0x3F);
                int mday = bcd(regs[3] & 0x3F);
                int mon  = bcd(regs[5] & 0x1F) - 1;
                int year = bcd(regs[6]) + 100;
                if (year >= 125 && mon >= 0 && mon < 12 && mday >= 1 && mday <= 31) {
                    time_t t = (time_t)utc_to_epoch(year + 1900, mon + 1, mday, hour, min, sec);
                    struct timeval tv = { .tv_sec = t, .tv_usec = 0 };
                    settimeofday(&tv, NULL);
                }
            }
        }
    }

    // Configure PWR button (TCA9554 EXIO4 on -1.75 or GPIO 3 active-high on -1.75C)
    if (s_info.has_tca9554) {
        i2c_device_config_t tca_cfg = {};
        tca_cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
        tca_cfg.device_address  = ADDR_TCA;
        tca_cfg.scl_speed_hz    = 400000;
        if (i2c_master_bus_add_device(s_bus, &tca_cfg, &s_tca_dev) == ESP_OK) {
            uint8_t cfg = 0x78;
            read_regs(s_tca_dev, 0x03, &cfg, 1);
            write_reg(s_tca_dev, 0x03, cfg | 0x78);
        }
    } else {
        gpio_config_t pwr_cfg = {};
        pwr_cfg.pin_bit_mask = (1ULL << GPIO_NUM_3);
        pwr_cfg.mode = GPIO_MODE_INPUT;
        gpio_config(&pwr_cfg);
        s_prev_pwr = (gpio_get_level(GPIO_NUM_3) == 1);
    }

    s_state = BUS_READY;
    if (out_info) *out_info = s_info;
    return ESP_OK;
}

const oe_board_info_t *oe_board_get_info(void) { return &s_info; }
i2c_master_bus_handle_t oe_i2c_get_bus(void) { return s_bus; }

bool oe_i2c_lock(uint32_t timeout_ms) {
    if (!s_mutex) return false;
    return xSemaphoreTake(s_mutex, pdMS_TO_TICKS(timeout_ms)) == pdTRUE;
}

void oe_i2c_unlock(void) {
    if (s_mutex) xSemaphoreGive(s_mutex);
}

esp_err_t oe_i2c_bus_recover(void) {
    if (!s_bus) return ESP_ERR_INVALID_STATE;
    if (!oe_i2c_lock(100)) return ESP_ERR_TIMEOUT;
    esp_err_t err = i2c_master_bus_reset(s_bus);
    oe_i2c_unlock();
    return err;
}

void oe_pmic_read_status(oe_pmic_status_t *out) {
    if (!out) return;
    // Code Review P0-5 + P2: Copy cached s_last_pmic under oe_i2c_lock() so callers never
    // observe a torn struct or fabricated usb_plugged=true / 85%.
    if (!oe_i2c_lock(30)) {
        memset(out, 0, sizeof(*out));
        return;
    }
    *out = s_last_pmic;
    if (!s_axp_dev) {
        oe_i2c_unlock();
        return;
    }
    uint8_t st0 = 0, st1 = 0, soc = 0;
    if (read_regs(s_axp_dev, 0x00, &st0, 1) == ESP_OK &&
        read_regs(s_axp_dev, 0x01, &st1, 1) == ESP_OK &&
        read_regs(s_axp_dev, 0xA4, &soc, 1) == ESP_OK) {
        oe_pmic_status_t cur = s_last_pmic;
        cur.usb_plugged = ((st0 & 0x20) != 0) || ((st0 & 0x01) != 0);
        cur.charging    = (((st1 >> 5) & 0x03) == 1);
        uint8_t vbuf[2] = {0};
        if (read_regs(s_axp_dev, 0x34, vbuf, 2) == ESP_OK) {
            cur.batt_mv = ((vbuf[0] & 0x3F) << 8) | vbuf[1];
        }
        if (soc <= 100 && (st0 & 0x08)) {
            cur.batt_percent = (int)soc;
        } else if (cur.batt_mv >= 3200 && cur.batt_mv <= 4300) {
            int est = (cur.batt_mv - 3300) * 100 / 850;
            cur.batt_percent = est < 0 ? 0 : (est > 100 ? 100 : est);
        }
        cur.valid   = true;
        s_last_pmic = cur;
        *out        = cur;
    }
    oe_i2c_unlock();
}

void oe_pmic_read_telemetry(oe_pmic_telemetry_t *out) {
    if (!out) return;
    if (!oe_i2c_lock(30)) {
        memset(out, 0, sizeof(*out));
        return;
    }
    *out = s_last_telemetry;
    if (!s_axp_dev) {
        oe_i2c_unlock();
        return;
    }

    uint8_t st0 = 0, st1 = 0, soc = 0;
    uint8_t adc[10] = {0}; // 0x34..0x3D: VBAT, TS, VBUS, VSYS, TDIE
    if (read_regs(s_axp_dev, 0x00, &st0, 1) == ESP_OK &&
        read_regs(s_axp_dev, 0x01, &st1, 1) == ESP_OK &&
        read_regs(s_axp_dev, 0xA4, &soc, 1) == ESP_OK &&
        read_regs(s_axp_dev, 0x34, adc, sizeof(adc)) == ESP_OK) {
        oe_pmic_telemetry_t cur = s_last_telemetry;
        cur.usb_plugged = ((st0 & 0x20) != 0) || ((st0 & 0x01) != 0);
        cur.charging    = (((st1 >> 5) & 0x03) == 1);
        cur.batt_mv     = ((adc[0] & 0x3F) << 8) | adc[1];
        cur.vbus_mv     = ((adc[4] & 0x3F) << 8) | adc[5];
        cur.vsys_mv     = ((adc[6] & 0x3F) << 8) | adc[7];
        uint16_t tdie   = (uint16_t)(((adc[8] & 0x3F) << 8) | adc[9]);
        cur.die_temp_c  = 22.0f + (7274.0f - (float)tdie) / 20.0f;

        if (soc <= 100 && (st0 & 0x08)) {
            cur.batt_percent = (int)soc;
        } else if (cur.batt_mv >= 3200 && cur.batt_mv <= 4300) {
            int est = (cur.batt_mv - 3300) * 100 / 850;
            cur.batt_percent = est < 0 ? 0 : (est > 100 ? 100 : est);
        }
        cur.valid        = true;
        s_last_telemetry = cur;

        s_last_pmic.batt_percent = cur.batt_percent;
        s_last_pmic.batt_mv      = cur.batt_mv;
        s_last_pmic.usb_plugged  = cur.usb_plugged;
        s_last_pmic.charging     = cur.charging;
        s_last_pmic.valid        = true;

        *out = cur;
    }
    oe_i2c_unlock();
}

esp_err_t oe_pmic_set_charge_current_ma(uint16_t ma) {
    if (ma > 500u) return ESP_ERR_INVALID_ARG; // Safe 3.7V LiPo ceiling
    if (!s_axp_dev) return ESP_ERR_INVALID_STATE;
    if (!oe_i2c_lock(30)) return ESP_ERR_TIMEOUT;
    uint8_t cur = 0;
    esp_err_t err = read_regs(s_axp_dev, 0x62, &cur, 1);
    if (err == ESP_OK) {
        uint8_t val = (uint8_t)((cur & 0xE0u) | (oe_axp2101_ichg_ma_to_reg(ma) & 0x1Fu));
        err = write_reg(s_axp_dev, 0x62, val);
    }
    oe_i2c_unlock();
    return err;
}

esp_err_t oe_pmic_set_charge_voltage_mv(uint16_t mv) {
    if (mv > 4200u) return ESP_ERR_INVALID_ARG; // Safe 3.7V LiPo ceiling (4.20V max)
    if (!s_axp_dev) return ESP_ERR_INVALID_STATE;
    if (!oe_i2c_lock(30)) return ESP_ERR_TIMEOUT;
    uint8_t cur = 0;
    esp_err_t err = read_regs(s_axp_dev, 0x64, &cur, 1);
    if (err == ESP_OK) {
        uint8_t val = (uint8_t)((cur & 0xF8u) | (oe_axp2101_vchg_mv_to_reg(mv) & 0x07u));
        err = write_reg(s_axp_dev, 0x64, val);
    }
    oe_i2c_unlock();
    return err;
}

esp_err_t oe_pmic_poll_irq(oe_pmic_irq_events_t *out) {
    if (!out) return ESP_ERR_INVALID_ARG;
    memset(out, 0, sizeof(*out));
    if (!s_axp_dev) return ESP_ERR_INVALID_STATE;
    if (!oe_i2c_lock(30)) return ESP_ERR_TIMEOUT;

    uint8_t st[3] = {0};
    esp_err_t err = read_regs(s_axp_dev, 0x48, st, sizeof(st));
    if (err == ESP_OK) {
        // Write-1-to-clear any latched IRQ status bits in 0x48..0x4A
        if (st[0] || st[1] || st[2]) {
            uint8_t clr[4] = { 0x48, st[0], st[1], st[2] };
            i2c_master_transmit(s_axp_dev, clr, sizeof(clr), 40);
        }
        *out = oe_axp2101_decode_irq(st[0], st[1], st[2]);
    }
    oe_i2c_unlock();
    return err;
}

esp_err_t oe_pmic_power_off(void) {
    if (!s_axp_dev) return ESP_ERR_INVALID_STATE;
    if (!oe_i2c_lock(50)) return ESP_ERR_TIMEOUT;
    uint8_t cfg = 0;
    esp_err_t err = read_regs(s_axp_dev, 0x10, &cfg, 1);
    if (err == ESP_OK) {
        err = write_reg(s_axp_dev, 0x10, (uint8_t)(cfg | 0x01u));
    }
    oe_i2c_unlock();
    return err;
}

void oe_rtc_save_utc(time_t now_utc) {
    if (!s_rtc_dev || !oe_i2c_lock(50)) return;
    struct tm tm_utc;
    gmtime_r(&now_utc, &tm_utc);
    auto bcd = [](int v) -> uint8_t { return (uint8_t)(((v / 10) << 4) | (v % 10)); };
    uint8_t buf[8] = {
        0x04,
        bcd(tm_utc.tm_sec), bcd(tm_utc.tm_min), bcd(tm_utc.tm_hour),
        bcd(tm_utc.tm_mday), bcd(tm_utc.tm_wday), bcd(tm_utc.tm_mon + 1),
        bcd((tm_utc.tm_year + 1900) % 100),
    };
    i2c_master_transmit(s_rtc_dev, buf, sizeof(buf), 40);
    oe_i2c_unlock();
}

esp_err_t oe_rtc_set_alarm(int hour, int min, int sec) {
    if (hour < 0 || hour > 23 || min < 0 || min > 59 || sec < 0 || sec > 59) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!s_rtc_dev) return ESP_ERR_NOT_SUPPORTED;
    if (!oe_i2c_lock(50)) return ESP_ERR_TIMEOUT;

    auto bcd = [](int v) -> uint8_t { return (uint8_t)(((v / 10) << 4) | (v % 10)); };
    uint8_t buf[6] = {
        0x0B,
        (uint8_t)(bcd(sec)  & 0x7Fu), // AEN_S = 0 (enabled)
        (uint8_t)(bcd(min)  & 0x7Fu), // AEN_M = 0 (enabled)
        (uint8_t)(bcd(hour) & 0x3Fu), // AEN_H = 0 (enabled)
        0x80u,                        // Day alarm disabled
        0x80u,                        // Weekday alarm disabled
    };
    esp_err_t err = i2c_master_transmit(s_rtc_dev, buf, sizeof(buf), 40);
    if (err == ESP_OK) {
        uint8_t ctrl2 = 0;
        err = read_regs(s_rtc_dev, 0x01, &ctrl2, 1);
        if (err == ESP_OK) {
            ctrl2 = (uint8_t)((ctrl2 & ~0x40u) | 0x80u); // Clear AF, enable AIE (bit 7)
            err = write_reg(s_rtc_dev, 0x01, ctrl2);
        }
    }
    oe_i2c_unlock();
    return err;
}

esp_err_t oe_rtc_clear_alarm(void) {
    if (!s_rtc_dev) return ESP_ERR_NOT_SUPPORTED;
    if (!oe_i2c_lock(50)) return ESP_ERR_TIMEOUT;

    uint8_t dis[6] = { 0x0B, 0x80u, 0x80u, 0x80u, 0x80u, 0x80u };
    esp_err_t err = i2c_master_transmit(s_rtc_dev, dis, sizeof(dis), 40);
    if (err == ESP_OK) {
        uint8_t ctrl2 = 0;
        err = read_regs(s_rtc_dev, 0x01, &ctrl2, 1);
        if (err == ESP_OK) {
            ctrl2 = (uint8_t)(ctrl2 & ~(0x80u | 0x40u)); // Clear AIE & AF
            err = write_reg(s_rtc_dev, 0x01, ctrl2);
        }
    }
    oe_i2c_unlock();
    return err;
}

esp_err_t oe_rtc_set_timer(uint8_t seconds) {
    if (!s_rtc_dev) return ESP_ERR_NOT_SUPPORTED;
    if (!oe_i2c_lock(50)) return ESP_ERR_TIMEOUT;

    // Stop timer first and clear pending TF (bit 3) in CTRL2
    esp_err_t err = write_reg(s_rtc_dev, 0x11, 0x00u);
    if (err == ESP_OK) {
        uint8_t ctrl2 = 0;
        if (read_regs(s_rtc_dev, 0x01, &ctrl2, 1) == ESP_OK) {
            write_reg(s_rtc_dev, 0x01, (uint8_t)(ctrl2 & ~0x08u));
        }
        err = write_reg(s_rtc_dev, 0x10, seconds); // TIMER_VALUE
        if (err == ESP_OK && seconds > 0u) {
            // TIMER_MODE: TCF=10 (1 Hz, 0x10) | TE=1 (0x04) | TIE=1 (0x02)
            err = write_reg(s_rtc_dev, 0x11, 0x16u);
        }
    }
    oe_i2c_unlock();
    return err;
}

esp_err_t oe_rtc_poll_irq(bool *alarm_fired, bool *timer_fired) {
    if (alarm_fired) *alarm_fired = false;
    if (timer_fired) *timer_fired = false;
    if (!s_rtc_dev) return ESP_ERR_NOT_SUPPORTED;
    if (!oe_i2c_lock(50)) return ESP_ERR_TIMEOUT;

    uint8_t ctrl2 = 0;
    esp_err_t err = read_regs(s_rtc_dev, 0x01, &ctrl2, 1);
    if (err == ESP_OK) {
        bool af = (ctrl2 & 0x40u) != 0u;
        bool tf = (ctrl2 & 0x08u) != 0u;
        if (af || tf) {
            // PCF85063A AF (bit 6) and TF (bit 3) are write-0-to-clear: keep unobserved bits as 1
            // so an interrupt arriving between read and write is never lost.
            uint8_t next = (uint8_t)(ctrl2 | 0x40u | 0x08u);
            if (af) next &= (uint8_t)~0x40u;
            if (tf) next &= (uint8_t)~0x08u;
            write_reg(s_rtc_dev, 0x01, next);
        }
        if (alarm_fired) *alarm_fired = af;
        if (timer_fired) *timer_fired = tf;
    }
    oe_i2c_unlock();
    return err;
}

esp_err_t oe_tca9554_set_dir(uint8_t pin, bool is_input) {
    if (pin > 7u) return ESP_ERR_INVALID_ARG;
    if (!s_tca_dev) return ESP_ERR_NOT_SUPPORTED;
    if (!oe_i2c_lock(30)) return ESP_ERR_TIMEOUT;

    uint8_t cfg = 0;
    esp_err_t err = read_regs(s_tca_dev, 0x03, &cfg, 1);
    if (err == ESP_OK) {
        uint8_t mask = (uint8_t)(1u << pin);
        cfg = is_input ? (uint8_t)(cfg | mask) : (uint8_t)(cfg & ~mask);
        err = write_reg(s_tca_dev, 0x03, cfg);
    }
    oe_i2c_unlock();
    return err;
}

esp_err_t oe_tca9554_write_pin(uint8_t pin, bool high) {
    if (pin > 7u) return ESP_ERR_INVALID_ARG;
    if (!s_tca_dev) return ESP_ERR_NOT_SUPPORTED;
    if (!oe_i2c_lock(30)) return ESP_ERR_TIMEOUT;

    uint8_t out_reg = 0;
    esp_err_t err = read_regs(s_tca_dev, 0x01, &out_reg, 1);
    if (err == ESP_OK) {
        uint8_t mask = (uint8_t)(1u << pin);
        out_reg = high ? (uint8_t)(out_reg | mask) : (uint8_t)(out_reg & ~mask);
        err = write_reg(s_tca_dev, 0x01, out_reg);
    }
    oe_i2c_unlock();
    return err;
}

esp_err_t oe_tca9554_read_pin(uint8_t pin, bool *out_high) {
    if (pin > 7u || !out_high) return ESP_ERR_INVALID_ARG;
    *out_high = false;
    if (!s_tca_dev) return ESP_ERR_NOT_SUPPORTED;
    if (!oe_i2c_lock(30)) return ESP_ERR_TIMEOUT;

    uint8_t in_reg = 0;
    esp_err_t err = read_regs(s_tca_dev, 0x00, &in_reg, 1);
    if (err == ESP_OK) {
        *out_high = ((in_reg >> pin) & 1u) != 0u;
    }
    oe_i2c_unlock();
    return err;
}

esp_err_t oe_tca9554_read_all(uint8_t *out_mask) {
    if (!out_mask) return ESP_ERR_INVALID_ARG;
    *out_mask = 0u;
    if (!s_tca_dev) return ESP_ERR_NOT_SUPPORTED;
    if (!oe_i2c_lock(30)) return ESP_ERR_TIMEOUT;

    uint8_t in_reg = 0;
    esp_err_t err = read_regs(s_tca_dev, 0x00, &in_reg, 1);
    if (err == ESP_OK) {
        *out_mask = in_reg;
    }
    oe_i2c_unlock();
    return err;
}

bool oe_btn_boot_edge(void) {
    if (s_btn_isr_on) return btn_poll_take(&s_boot_hw); // SM-15: the single source of presses
    bool down = (gpio_get_level(GPIO_NUM_0) == 0);
    bool edge = (down && !s_prev_boot);
    s_prev_boot = down;
    return edge;
}

bool oe_btn_settling(void) {
    return s_btn_isr_on && (s_boot_hw.fsm.state == OE_BTN_PRESSED ||
                            (!s_info.has_tca9554 && s_pwr_hw.fsm.state == OE_BTN_PRESSED));
}

esp_err_t oe_btn_enable_wake_isr(oe_btn_isr_cb_t on_press, void *ctx) {
    if (s_state != BUS_READY) return ESP_ERR_INVALID_STATE;
    s_btn_cb     = on_press;
    s_btn_cb_ctx = ctx;
    s_boot_hw.pin         = GPIO_NUM_0;
    s_boot_hw.active_high = false; // BOOT: active low
    btn_resync(&s_boot_hw);
    // Install the shared GPIO ISR service only if nobody did yet (oe_cst9217 usually has;
    // a second install succeeds but logs an error line).
    esp_err_t err = gpio_isr_handler_add(GPIO_NUM_0, btn_isr, NULL);
    if (err == ESP_ERR_INVALID_STATE) {
        err = gpio_install_isr_service(0);
        if (err == ESP_OK) err = gpio_isr_handler_add(GPIO_NUM_0, btn_isr, NULL);
    }
    if (err != ESP_OK) return err;
    if (!s_info.has_tca9554) {
        s_pwr_hw.pin         = GPIO_NUM_3;
        s_pwr_hw.active_high = true; // -1.75C PWR: active high
        btn_resync(&s_pwr_hw);
        err = gpio_isr_handler_add(GPIO_NUM_3, btn_isr, (void *)1);
        if (err != ESP_OK) {
            gpio_isr_handler_remove(GPIO_NUM_0);
            return err;
        }
    }
    s_btn_isr_on = true;
    return ESP_OK;
}

void oe_btn_rearm_isr(void) {
    if (!s_btn_isr_on) return;
    // Light sleep reprogrammed the pins as level wake sources and the waking press was consumed
    // by the wake: resync each FSM to its pin (a button still held reports nothing on release)
    btn_resync(&s_boot_hw);
    if (!s_info.has_tca9554) btn_resync(&s_pwr_hw);
}

bool oe_btn_pwr_edge(void) {
    bool triggered = false;
    if (s_tca_dev) {
        if (oe_i2c_lock(20)) {
            uint8_t in_reg = 0;
            if (read_regs(s_tca_dev, 0x00, &in_reg, 1) == ESP_OK) {
                bool down = ((in_reg & 0x10) != 0);
                if (down && !s_prev_pwr) triggered = true;
                s_prev_pwr = down;
            }
            oe_i2c_unlock();
        }
    } else {
        if (s_btn_isr_on) {
            triggered = btn_poll_take(&s_pwr_hw);
        } else {
            bool down = (gpio_get_level(GPIO_NUM_3) == 1);
            triggered = (down && !s_prev_pwr);
            s_prev_pwr = down;
        }
    }
    return triggered;
}
