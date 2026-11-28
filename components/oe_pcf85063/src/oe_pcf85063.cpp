// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#include "oe_pcf85063.h"
#include "oe_i2c_bus.h"

#include <sys/time.h>

static i2c_master_dev_handle_t s_rtc_dev = NULL;
static bool                    s_present = false;

// Howard Hinnant pure-integer UTC epoch conversion (zero global TZ env mutation)
static int64_t utc_to_epoch(int y, int m, int d, int hh, int mm, int ss) {
    y -= (m <= 2);
    int era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153u * (unsigned)(m + (m > 2 ? -3 : 9)) + 2u) / 5u + (unsigned)d - 1u;
    unsigned doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
    int64_t days = (int64_t)era * 146097LL + (int64_t)doe - 719468LL;
    return days * 86400LL + (int64_t)hh * 3600LL + (int64_t)mm * 60LL + (int64_t)ss;
}

esp_err_t oe_pcf85063_init(uint8_t i2c_addr) {
    if (s_present) return ESP_OK;
    i2c_master_bus_handle_t bus = oe_i2c_get_bus();
    if (!bus) return ESP_ERR_INVALID_STATE;
    if (!oe_i2c_lock(500)) return ESP_ERR_TIMEOUT;

    if (i2c_master_probe(bus, i2c_addr, 15) != ESP_OK) {
        oe_i2c_unlock();
        return ESP_ERR_NOT_FOUND;
    }

    i2c_device_config_t rtc_cfg = {};
    rtc_cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    rtc_cfg.device_address  = i2c_addr;
    rtc_cfg.scl_speed_hz    = 400000;
    esp_err_t err = i2c_master_bus_add_device(bus, &rtc_cfg, &s_rtc_dev);
    if (err != ESP_OK) {
        oe_i2c_unlock();
        return err;
    }

    uint8_t regs[7] = {0};
    if (oe_i2c_read_regs(s_rtc_dev, 0x04, regs, 7) == ESP_OK) {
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
    s_present = true;
    oe_i2c_unlock();
    return ESP_OK;
}

bool oe_pcf85063_is_present(void) { return s_present; }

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
        (uint8_t)(bcd(sec)  & 0x7Fu),
        (uint8_t)(bcd(min)  & 0x7Fu),
        (uint8_t)(bcd(hour) & 0x3Fu),
        0x80u,
        0x80u,
    };
    esp_err_t err = i2c_master_transmit(s_rtc_dev, buf, sizeof(buf), 40);
    if (err == ESP_OK) {
        uint8_t ctrl2 = 0;
        err = oe_i2c_read_regs(s_rtc_dev, 0x01, &ctrl2, 1);
        if (err == ESP_OK) {
            ctrl2 = (uint8_t)((ctrl2 & ~0x40u) | 0x80u);
            err = oe_i2c_write_reg(s_rtc_dev, 0x01, ctrl2);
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
        err = oe_i2c_read_regs(s_rtc_dev, 0x01, &ctrl2, 1);
        if (err == ESP_OK) {
            ctrl2 = (uint8_t)(ctrl2 & ~(0x80u | 0x40u));
            err = oe_i2c_write_reg(s_rtc_dev, 0x01, ctrl2);
        }
    }
    oe_i2c_unlock();
    return err;
}

esp_err_t oe_rtc_set_timer(uint8_t seconds) {
    if (!s_rtc_dev) return ESP_ERR_NOT_SUPPORTED;
    if (!oe_i2c_lock(50)) return ESP_ERR_TIMEOUT;

    esp_err_t err = oe_i2c_write_reg(s_rtc_dev, 0x11, 0x00u);
    if (err == ESP_OK) {
        uint8_t ctrl2 = 0;
        if (oe_i2c_read_regs(s_rtc_dev, 0x01, &ctrl2, 1) == ESP_OK) {
            oe_i2c_write_reg(s_rtc_dev, 0x01, (uint8_t)(ctrl2 & ~0x08u));
        }
        err = oe_i2c_write_reg(s_rtc_dev, 0x10, seconds);
        if (err == ESP_OK && seconds > 0u) {
            err = oe_i2c_write_reg(s_rtc_dev, 0x11, 0x16u);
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
    esp_err_t err = oe_i2c_read_regs(s_rtc_dev, 0x01, &ctrl2, 1);
    if (err == ESP_OK) {
        bool af = (ctrl2 & 0x40u) != 0u;
        bool tf = (ctrl2 & 0x08u) != 0u;
        if (af || tf) {
            uint8_t next = (uint8_t)(ctrl2 | 0x40u | 0x08u);
            if (af) next &= (uint8_t)~0x40u;
            if (tf) next &= (uint8_t)~0x08u;
            oe_i2c_write_reg(s_rtc_dev, 0x01, next);
        }
        if (alarm_fired) *alarm_fired = af;
        if (timer_fired) *timer_fired = tf;
    }
    oe_i2c_unlock();
    return err;
}

esp_err_t oe_rtc_set_offset(int8_t steps, bool course_mode) {
    if (!s_rtc_dev) return ESP_ERR_NOT_SUPPORTED;
    if (!oe_i2c_lock(50)) return ESP_ERR_TIMEOUT;
    esp_err_t err = oe_i2c_write_reg(s_rtc_dev, 0x02, oe_pcf85063_offset_encode(steps, course_mode));
    oe_i2c_unlock();
    return err;
}

esp_err_t oe_rtc_get_offset(int8_t *out_steps, bool *out_course_mode) {
    if (!out_steps) return ESP_ERR_INVALID_ARG;
    if (!s_rtc_dev) return ESP_ERR_NOT_SUPPORTED;
    if (!oe_i2c_lock(50)) return ESP_ERR_TIMEOUT;
    uint8_t reg = 0;
    esp_err_t err = oe_i2c_read_regs(s_rtc_dev, 0x02, &reg, 1);
    oe_i2c_unlock();
    if (err == ESP_OK) *out_steps = oe_pcf85063_offset_decode(reg, out_course_mode);
    return err;
}

esp_err_t oe_rtc_write_ram(uint8_t val) {
    if (!s_rtc_dev) return ESP_ERR_NOT_SUPPORTED;
    if (!oe_i2c_lock(50)) return ESP_ERR_TIMEOUT;
    esp_err_t err = oe_i2c_write_reg(s_rtc_dev, 0x03, val);
    oe_i2c_unlock();
    return err;
}

esp_err_t oe_rtc_read_ram(uint8_t *out_val) {
    if (!out_val) return ESP_ERR_INVALID_ARG;
    if (!s_rtc_dev) return ESP_ERR_NOT_SUPPORTED;
    if (!oe_i2c_lock(50)) return ESP_ERR_TIMEOUT;
    esp_err_t err = oe_i2c_read_regs(s_rtc_dev, 0x03, out_val, 1);
    oe_i2c_unlock();
    return err;
}

esp_err_t oe_rtc_set_clkout(oe_rtc_clkout_t freq) {
    if (!s_rtc_dev) return ESP_ERR_NOT_SUPPORTED;
    if (!oe_i2c_lock(50)) return ESP_ERR_TIMEOUT;
    uint8_t ctrl2 = 0;
    esp_err_t err = oe_i2c_read_regs(s_rtc_dev, 0x01, &ctrl2, 1);
    if (err == ESP_OK) {
        err = oe_i2c_write_reg(s_rtc_dev, 0x01, oe_pcf85063_ctrl2_with_clkout(ctrl2, freq));
    }
    oe_i2c_unlock();
    return err;
}
