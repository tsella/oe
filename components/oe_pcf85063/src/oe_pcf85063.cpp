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
    i2c_master_bus_handle_t bus = oe_i2c_get_bus();
    if (!bus) return ESP_ERR_INVALID_STATE;
    if (!oe_i2c_lock(500)) return ESP_ERR_TIMEOUT;
    if (s_present) {
        oe_i2c_unlock();
        return ESP_OK;
    }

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
        s_rtc_dev = NULL;
        oe_i2c_unlock();
        return err;
    }

    uint8_t ctrl1 = 0;
    uint8_t regs[7] = {0};
    err = oe_i2c_read_regs(s_rtc_dev, 0x00, &ctrl1, 1);
    if (err == ESP_OK && (ctrl1 & 0x22u) != 0u) {
        // Clear STOP (bit 5) and 12_24 (bit 1) so RTC runs in 24-hour mode
        err = oe_i2c_write_reg(s_rtc_dev, 0x00, (uint8_t)(ctrl1 & ~0x22u));
    }
    if (err == ESP_OK) {
        err = oe_i2c_read_regs(s_rtc_dev, 0x04, regs, sizeof(regs));
    }
    if (err != ESP_OK) {
        i2c_master_bus_rm_device(s_rtc_dev);
        s_rtc_dev = NULL;
        oe_i2c_unlock();
        return err;
    }

    if ((regs[0] & 0x80u) == 0u) { // OS == 0: oscillator integrity valid
        auto valid_bcd = [](uint8_t v) -> bool {
            return ((v >> 4) <= 9u) && ((v & 0x0Fu) <= 9u);
        };
        uint8_t s_raw  = (uint8_t)(regs[0] & 0x7Fu);
        uint8_t m_raw  = (uint8_t)(regs[1] & 0x7Fu);
        uint8_t h_raw  = (uint8_t)(regs[2] & 0x3Fu);
        uint8_t d_raw  = (uint8_t)(regs[3] & 0x3Fu);
        uint8_t mo_raw = (uint8_t)(regs[5] & 0x1Fu);
        uint8_t y_raw  = regs[6];
        if (valid_bcd(s_raw) && valid_bcd(m_raw) && valid_bcd(h_raw) &&
            valid_bcd(d_raw) && valid_bcd(mo_raw) && valid_bcd(y_raw)) {
            auto bcd = [](uint8_t v) -> int { return ((v >> 4) * 10) + (v & 0x0F); };
            int sec  = bcd(s_raw);
            int min  = bcd(m_raw);
            int hour = bcd(h_raw);
            int mday = bcd(d_raw);
            int mon  = bcd(mo_raw) - 1;
            int year = bcd(y_raw) + 100;
            if (sec <= 59 && min <= 59 && hour <= 23 &&
                mday >= 1 && mday <= 31 && mon >= 0 && mon <= 11 && year >= 125) {
                time_t t = (time_t)utc_to_epoch(year + 1900, mon + 1, mday, hour, min, sec);
                struct timeval tv = { .tv_sec = t, .tv_usec = 0 };
                settimeofday(&tv, NULL);
            }
        }
    }
    s_present = true;
    oe_i2c_unlock();
    return ESP_OK;
}

bool oe_pcf85063_is_present(void) { return s_present; }

void oe_rtc_save_utc(time_t now_utc) {
    if (!s_rtc_dev) return;
    struct tm tm_utc = {};
    gmtime_r(&now_utc, &tm_utc);
    if (tm_utc.tm_year < 125 || tm_utc.tm_year > 199) return;
    if (!oe_i2c_lock(50)) return;
    auto bcd = [](int v) -> uint8_t { return (uint8_t)(((v / 10) << 4) | (v % 10)); };
    uint8_t buf[8] = {
        0x04,
        (uint8_t)(bcd(tm_utc.tm_sec) & 0x7Fu),
        bcd(tm_utc.tm_min),
        bcd(tm_utc.tm_hour),
        bcd(tm_utc.tm_mday),
        bcd(tm_utc.tm_wday),
        bcd(tm_utc.tm_mon + 1),
        bcd(tm_utc.tm_year - 100),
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
            // Preserve RW0C TF (bit 3 = 1) while clearing AF (bit 6 = 0) and enabling AIE (bit 7 = 1)
            ctrl2 = (uint8_t)(((ctrl2 | 0x08u) & ~0x40u) | 0x80u);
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
        if (err == ESP_OK && (ctrl2 & (0x80u | 0x40u)) != 0u) {
            ctrl2 = (uint8_t)((ctrl2 | 0x08u) & ~(0x80u | 0x40u));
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
        err = oe_i2c_read_regs(s_rtc_dev, 0x01, &ctrl2, 1);
        if (err == ESP_OK && (ctrl2 & 0x08u) != 0u) {
            // Preserve RW0C AF (bit 6 = 1) while clearing TF (bit 3 = 0)
            err = oe_i2c_write_reg(s_rtc_dev, 0x01, (uint8_t)((ctrl2 | 0x40u) & ~0x08u));
        }
        if (err == ESP_OK) {
            uint8_t tmr[3] = { 0x10u, seconds, (uint8_t)(seconds > 0u ? 0x16u : 0x00u) };
            err = i2c_master_transmit(s_rtc_dev, tmr, sizeof(tmr), 40);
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
            err = oe_i2c_write_reg(s_rtc_dev, 0x01, next);
        }
        if (err == ESP_OK) {
            if (alarm_fired) *alarm_fired = af;
            if (timer_fired) *timer_fired = tf;
        }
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
    if ((unsigned)freq > (unsigned)OE_RTC_CLKOUT_OFF) return ESP_ERR_INVALID_ARG;
    if (!s_rtc_dev) return ESP_ERR_NOT_SUPPORTED;
    if (!oe_i2c_lock(50)) return ESP_ERR_TIMEOUT;
    uint8_t ctrl2 = 0;
    esp_err_t err = oe_i2c_read_regs(s_rtc_dev, 0x01, &ctrl2, 1);
    if (err == ESP_OK && (ctrl2 & 0x07u) != ((uint8_t)freq & 0x07u)) {
        err = oe_i2c_write_reg(s_rtc_dev, 0x01, oe_pcf85063_ctrl2_with_clkout(ctrl2, freq));
    }
    oe_i2c_unlock();
    return err;
}
