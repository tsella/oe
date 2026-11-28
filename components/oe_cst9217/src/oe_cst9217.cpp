// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#include "oe_cst9217.h"
#include "oe_disp.h"
#include "oe_i2c_bus.h"

#include <atomic>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "driver/i2c_master.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_timer.h"

static const char *TAG = "oe_cst9217";

static oe_cst9217_cfg_t s_cfg = OE_CST9217_CFG_WAVESHARE_AMOLED_175(GPIO_NUM_NC); // P2-2
static constexpr uint8_t    ADDR_CST9217      = 0x5A;
static constexpr uint16_t   REG_TP_DATA       = 0xD000;
static constexpr uint16_t   REG_TP_CMD_MODE   = 0xD101;
static constexpr uint16_t   REG_TP_SLEEP      = 0xD105;
static constexpr uint16_t   REG_TP_LP_GESTURE = 0xD106;
static constexpr uint16_t   REG_TP_NORMAL     = 0xD109;
static constexpr uint16_t   REG_TP_RESOLUTION = 0xD1F8;
static constexpr uint16_t   REG_TP_CHECKCODE  = 0xD1FC;
static constexpr uint16_t   REG_TP_PROJECT_ID = 0xD204;
static constexpr uint8_t    CST9217_ACK       = 0xAB;

static std::atomic<bool>       s_initialized{false};
static std::atomic<bool>       s_sleeping{false};
static bool                    s_lp_gesture        = false;
static StaticSemaphore_t       s_tp_mutex_buf;
static SemaphoreHandle_t       s_tp_mutex          = NULL;
static i2c_master_dev_handle_t s_tp_dev            = NULL;
static gpio_num_t              s_tp_rst            = GPIO_NUM_NC;
static oe_cst9217_info_t       s_info              = {};
static oe_touch_fsm_t          s_fsm               = {};
static oe_touch_mt_t           s_mt                = {};
static uint16_t                s_prev_pinch_px     = 0;
static uint8_t                 s_primary_id        = 0xFFu;
static uint8_t                 s_boot_sanity_polls = 0;
static int64_t                 s_last_poll_us      = 0;

// INV-T4: Atomic ISR flags prevent edge loss across dual-core Xtensa LX7.
static std::atomic<bool>         s_tp_irq_flag{false};
static std::atomic<bool>         s_irq_ever_fired{false};
static std::atomic<TaskHandle_t> s_notify_task{NULL};
// Lock-free idle fast path: packed (x | (y << 16)) updated under s_tp_mutex when state == IDLE
static std::atomic<bool>         s_idle_fast_ok{false};
static std::atomic<uint32_t>     s_idle_cur_xy{(233u) | (233u << 16)};
static std::atomic<uint32_t>     s_idle_start_xy{(233u) | (233u << 16)};

static inline void sync_idle_fast_locked(void) {
    uint32_t cxy = (uint32_t)(uint16_t)s_fsm.cur_x   | ((uint32_t)(uint16_t)s_fsm.cur_y   << 16);
    uint32_t sxy = (uint32_t)(uint16_t)s_fsm.start_x | ((uint32_t)(uint16_t)s_fsm.start_y << 16);
    s_idle_cur_xy.store(cxy, std::memory_order_relaxed);
    s_idle_start_xy.store(sxy, std::memory_order_relaxed);
    bool ok = (s_fsm.state == OE_TP_ST_IDLE) &&
              (s_irq_ever_fired.load(std::memory_order_relaxed) || s_boot_sanity_polls >= 2u);
    s_idle_fast_ok.store(ok, std::memory_order_release);
}

static void IRAM_ATTR tp_int_isr_handler(void *arg) {
    (void)arg;
    s_tp_irq_flag.store(true, std::memory_order_release);
    s_irq_ever_fired.store(true, std::memory_order_relaxed);
    TaskHandle_t t = s_notify_task.load(std::memory_order_relaxed);
    if (t) {
        BaseType_t hpw = pdFALSE;
        vTaskNotifyGiveFromISR(t, &hpw);
        if (hpw) portYIELD_FROM_ISR();
    }
}

void oe_cst9217_set_notify_task(void *freertos_task_handle) {
    s_notify_task.store((TaskHandle_t)freertos_task_handle, std::memory_order_release);
}

static esp_err_t cst_read_reg(uint16_t reg, uint8_t *out, size_t len) {
    if (!s_tp_dev) return ESP_FAIL;
    uint8_t addr[2] = { (uint8_t)(reg >> 8), (uint8_t)(reg & 0xFF) };
    return i2c_master_transmit_receive(s_tp_dev, addr, 2, out, len, 20);
}

static esp_err_t cst_write_reg(uint16_t reg, const uint8_t *data, size_t len) {
    if (!s_tp_dev) return ESP_FAIL;
    uint8_t buf[8];
    if (len > 6) len = 6;
    buf[0] = (uint8_t)(reg >> 8);
    buf[1] = (uint8_t)(reg & 0xFF);
    if (len > 0 && data) memcpy(buf + 2, data, len);
    return i2c_master_transmit(s_tp_dev, buf, 2 + len, 20);
}

static void cst_hw_reset(void) {
    if (s_tp_rst == GPIO_NUM_NC) return;
    gpio_set_level(s_tp_rst, 0);
    vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(s_tp_rst, 1);
    vTaskDelay(pdMS_TO_TICKS(60));
}

esp_err_t oe_cst9217_init(gpio_num_t rst_gpio, oe_cst9217_info_t *out_info) {
    oe_cst9217_cfg_t cfg = OE_CST9217_CFG_WAVESHARE_AMOLED_175(rst_gpio);
    return oe_cst9217_init_cfg(&cfg, out_info);
}

esp_err_t oe_cst9217_init_cfg(const oe_cst9217_cfg_t *cfg, oe_cst9217_info_t *out_info) {
    if (!cfg) return ESP_ERR_INVALID_ARG;
    const gpio_num_t rst_gpio = cfg->rst_gpio;
    if (!GPIO_IS_VALID_GPIO(cfg->int_gpio)) return ESP_ERR_INVALID_ARG;
    if (rst_gpio != GPIO_NUM_NC && !GPIO_IS_VALID_OUTPUT_GPIO(rst_gpio)) return ESP_ERR_INVALID_ARG;
    if (s_initialized.load(std::memory_order_acquire)) {
        if (out_info) *out_info = s_info;
        return ESP_OK;
    }

    i2c_master_bus_handle_t bus = oe_i2c_get_bus();
    if (!bus) {
        ESP_LOGE(TAG, "oe_i2c_bus_init() must be called before oe_cst9217_init()");
        return ESP_ERR_INVALID_STATE;
    }

    if (!s_tp_mutex) {
        s_tp_mutex = xSemaphoreCreateMutexStatic(&s_tp_mutex_buf);
        if (!s_tp_mutex) return ESP_ERR_NO_MEM;
    }

    s_cfg               = *cfg;
    s_tp_rst            = rst_gpio;
    s_lp_gesture        = false;
    s_primary_id        = 0xFFu;
    s_boot_sanity_polls = 0;
    oe_touch_fsm_init(&s_fsm);

    // 1. Configure TP_RST and TP_INT (GPIO 11, falling edge)
    if (s_tp_rst != GPIO_NUM_NC) {
        gpio_config_t rst_cfg = {};
        rst_cfg.pin_bit_mask = (1ULL << s_tp_rst);
        rst_cfg.mode         = GPIO_MODE_OUTPUT;
        gpio_config(&rst_cfg);
    }

    gpio_config_t int_cfg = {};
    int_cfg.pin_bit_mask = (1ULL << s_cfg.int_gpio);
    int_cfg.mode         = GPIO_MODE_INPUT;
    int_cfg.pull_up_en   = GPIO_PULLUP_ENABLE;
    int_cfg.intr_type    = GPIO_INTR_NEGEDGE;
    gpio_config(&int_cfg);

    esp_err_t isr_err = gpio_install_isr_service(0);
    if (isr_err != ESP_OK && isr_err != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "gpio_install_isr_service: %s", esp_err_to_name(isr_err));
    }
    gpio_isr_handler_add(s_cfg.int_gpio, tp_int_isr_handler, NULL);

    // 2. Hardware reset CST9217
    cst_hw_reset();

    // 3. Attach CST9217 (0x5A) and query datasheet registers (never hold oe_i2c_lock across vTaskDelay!)
    i2c_device_config_t tp_cfg = {};
    tp_cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    tp_cfg.device_address  = ADDR_CST9217;
    tp_cfg.scl_speed_hz    = 400000;
    esp_err_t ret = i2c_master_bus_add_device(bus, &tp_cfg, &s_tp_dev);
    if (ret != ESP_OK) {
        gpio_isr_handler_remove(s_cfg.int_gpio);
        ESP_LOGE(TAG, "Failed to add CST9217 device: %s", esp_err_to_name(ret));
        return ret;
    }

    if (!oe_i2c_lock(500)) {
        i2c_master_bus_rm_device(s_tp_dev);
        s_tp_dev = NULL;
        gpio_isr_handler_remove(s_cfg.int_gpio);
        return ESP_ERR_TIMEOUT;
    }
    esp_err_t probe_cmd = cst_write_reg(REG_TP_CMD_MODE, NULL, 0);
    oe_i2c_unlock();

    vTaskDelay(pdMS_TO_TICKS(10)); // Q-I2C-SHARED: unlocked during CST9217 command-mode settle

    if (!oe_i2c_lock(500)) {
        i2c_master_bus_rm_device(s_tp_dev);
        s_tp_dev = NULL;
        gpio_isr_handler_remove(s_cfg.int_gpio);
        return ESP_ERR_TIMEOUT;
    }

    uint8_t buf[4] = {0};
    esp_err_t probe_chk = cst_read_reg(REG_TP_CHECKCODE, buf, 4);
    if (probe_chk == ESP_OK) {
        ESP_LOGI(TAG, "CST9217 checkcode: 0x%02X%02X%02X%02X", buf[0], buf[1], buf[2], buf[3]);
    }
    if (probe_cmd != ESP_OK && probe_chk != ESP_OK) {
        i2c_master_bus_rm_device(s_tp_dev);
        s_tp_dev = NULL;
        oe_i2c_unlock();
        gpio_isr_handler_remove(s_cfg.int_gpio);
        ESP_LOGW(TAG, "CST9217 not responding at 0x5A (cmd=%s chk=%s)",
                 esp_err_to_name(probe_cmd), esp_err_to_name(probe_chk));
        return ESP_ERR_NOT_FOUND;
    }
    if (cst_read_reg(REG_TP_RESOLUTION, buf, 4) == ESP_OK) {
        s_info.res_x = (uint16_t)((buf[1] << 8) | buf[0]);
        s_info.res_y = (uint16_t)((buf[3] << 8) | buf[2]);
    }
    if (cst_read_reg(REG_TP_PROJECT_ID, buf, 4) == ESP_OK) {
        s_info.project_id = (uint16_t)((buf[1] << 8) | buf[0]);
        s_info.chip_type  = (uint16_t)((buf[3] << 8) | buf[2]);
    }
    uint8_t dummy = 0;
    cst_write_reg(REG_TP_NORMAL, &dummy, 0);
    oe_i2c_unlock();

    vTaskDelay(pdMS_TO_TICKS(10)); // Q-I2C-SHARED: unlocked during normal-mode settle

    s_sleeping.store(false, std::memory_order_release);
    s_initialized.store(true, std::memory_order_release);
    ESP_LOGI(TAG, "CST9217 ready @ 0x5A (chip=0x%04X proj=0x%04X res=%ux%u RST=GPIO%d INT=GPIO%d)",
             s_info.chip_type, s_info.project_id, s_info.res_x, s_info.res_y,
             (int)s_tp_rst, (int)s_cfg.int_gpio);

    if (out_info) *out_info = s_info;
    return ESP_OK;
}

bool oe_cst9217_has_pending_irq(void) {
    if (!s_initialized.load(std::memory_order_acquire) || s_sleeping.load(std::memory_order_acquire)) {
        return false;
    }
    return s_tp_irq_flag.load(std::memory_order_acquire) || (gpio_get_level(s_cfg.int_gpio) == 0);
}

void oe_cst9217_poll(oe_touch_sample_t *out) {
    if (!out) return;
    if (!s_initialized.load(std::memory_order_acquire) ||
        s_sleeping.load(std::memory_order_acquire) ||
        !s_tp_mutex) {
        memset(out, 0, sizeof(*out));
        return;
    }

    // Lock-free idle fast path (<1 us): when state == IDLE, boot sanity polls have completed,
    // and neither ISR flag nor TP_INT is asserted, emit the idle sample with zero mutex overhead!
    if (s_idle_fast_ok.load(std::memory_order_acquire) &&
        !s_tp_irq_flag.load(std::memory_order_acquire) &&
        gpio_get_level(s_cfg.int_gpio) != 0) {
        memset(out, 0, sizeof(*out));
        uint32_t cxy = s_idle_cur_xy.load(std::memory_order_relaxed);
        uint32_t sxy = s_idle_start_xy.load(std::memory_order_relaxed);
        out->x       = (int16_t)(cxy & 0xFFFFu);
        out->y       = (int16_t)(cxy >> 16);
        out->start_x = (int16_t)(sxy & 0xFFFFu);
        out->start_y = (int16_t)(sxy >> 16);
        return;
    }

    if (xSemaphoreTake(s_tp_mutex, pdMS_TO_TICKS(20)) != pdTRUE) {
        memset(out, 0, sizeof(*out));
        return;
    }
    if (s_sleeping.load(std::memory_order_relaxed)) {
        memset(out, 0, sizeof(*out));
        xSemaphoreGive(s_tp_mutex);
        return;
    }

    int64_t now_us = esp_timer_get_time();
    bool is_down   = (s_fsm.state == OE_TP_ST_PRESSED || s_fsm.state == OE_TP_ST_DEBOUNCE_HOLD);
    bool irq_fired = s_tp_irq_flag.load(std::memory_order_acquire);
    bool int_low   = (gpio_get_level(s_cfg.int_gpio) == 0);

    // In LP gesture mode (0xD106), CST9217 sleeps its I2C slave until TP_INT asserts low
    if (s_lp_gesture && !irq_fired && !int_low) {
        s_mt.pinch_delta_px = 0;
        oe_touch_fsm_idle_frame(&s_fsm, out);
        xSemaphoreGive(s_tp_mutex);
        return;
    }

    bool should_read = irq_fired || int_low ||
                       (is_down && (now_us - s_last_poll_us >= 10000LL)) ||
                       (!s_irq_ever_fired.load(std::memory_order_relaxed) &&
                        s_boot_sanity_polls < 2u &&
                        (now_us - s_last_poll_us >= 25000LL));

    if (!should_read) {
        s_mt.pinch_delta_px = 0;
        oe_touch_fsm_idle_frame(&s_fsm, out);
        xSemaphoreGive(s_tp_mutex);
        return;
    }

    // INV-T4: Atomically clear IRQ flag BEFORE reading I2C so an edge arriving mid-read is preserved.
    s_tp_irq_flag.exchange(false, std::memory_order_acq_rel);

    uint8_t data[12] = {0};
    int64_t t0 = esp_timer_get_time();
    oe_touch_read_res_t read_res = OE_TP_READ_BUS_BUSY;
    int16_t nx = s_fsm.cur_x;
    int16_t ny = s_fsm.cur_y;
    bool switched_finger_id = false;

    if (oe_i2c_lock(15)) {
        s_last_poll_us = now_us;
        if (s_boot_sanity_polls < 2u) s_boot_sanity_polls++;

        esp_err_t err = cst_read_reg(REG_TP_DATA, data, sizeof(data));
        if (err == ESP_OK && data[6] == CST9217_ACK) {
            s_lp_gesture = false;
            uint8_t ack_byte = CST9217_ACK;
            cst_write_reg(REG_TP_DATA, &ack_byte, 1);

            oe_touch_mt_t mt = {};
            oe_cst9217_decode_raw_frame(data, &mt);
#ifndef OE_DISP_ROTATION
#define OE_DISP_ROTATION 0
#endif
            for (uint8_t i = 0; i < mt.count; i++) {
                int mx = mt.pts[i].x, my = mt.pts[i].y;
                oe_touch_map_rotation(mt.pts[i].x, mt.pts[i].y, s_cfg.max_x + 1, s_cfg.max_y + 1,
                                      OE_DISP_ROTATION, s_cfg.rotate_180, &mx, &my);
                mt.pts[i].x = (int16_t)mx;
                mt.pts[i].y = (int16_t)my;
            }
            if (mt.count == 2u) {
                int32_t pdx = (int32_t)mt.pts[1].x - (int32_t)mt.pts[0].x;
                int32_t pdy = (int32_t)mt.pts[1].y - (int32_t)mt.pts[0].y;
                mt.pinch_dist_px = oe_cst9217_isqrt32((uint32_t)(pdx * pdx + pdy * pdy));
                mt.pinch_delta_px = (s_prev_pinch_px > 0)
                                        ? (int16_t)((int32_t)mt.pinch_dist_px - (int32_t)s_prev_pinch_px)
                                        : 0;
                s_prev_pinch_px = mt.pinch_dist_px;
            } else {
                mt.pinch_dist_px  = 0;
                mt.pinch_delta_px = 0;
                s_prev_pinch_px   = 0;
            }
            s_mt = mt;

            if (mt.count > 0u) {
                uint8_t chosen = 0u;
                if (is_down && s_primary_id != 0xFFu) {
                    bool matched = false;
                    for (uint8_t i = 0; i < mt.count; i++) {
                        if (mt.pts[i].id == s_primary_id) {
                            chosen  = i;
                            matched = true;
                            break;
                        }
                    }
                    if (!matched) {
                        switched_finger_id = true;
                    }
                }
                s_primary_id = mt.pts[chosen].id;
                nx = mt.pts[chosen].x;
                ny = mt.pts[chosen].y;
                read_res = OE_TP_READ_PRESSED;
            } else {
                s_primary_id = 0xFFu;
                read_res = OE_TP_READ_RELEASED;
            }
        } else if (err == ESP_OK) {
            s_mt.pinch_delta_px = 0;
            read_res = is_down ? OE_TP_READ_NO_PACKET : OE_TP_READ_RELEASED;
        } else {
            read_res = OE_TP_READ_I2C_ERR;
        }
        oe_i2c_unlock();
    } else {
        // Re-arm unread falling-edge flag so a quick tap during I2C bus contention is never lost!
        if (irq_fired) {
            s_tp_irq_flag.store(true, std::memory_order_release);
        }
        read_res = OE_TP_READ_BUS_BUSY;
    }

    uint32_t i2c_us = (uint32_t)(esp_timer_get_time() - t0);

    // Re-anchor primary tracking smoothly if Finger 0 lifted while Finger 1 remained down
    if (switched_finger_id && is_down) {
        s_fsm.cur_x    = nx;
        s_fsm.cur_y    = ny;
        s_fsm.start_x  = nx;
        s_fsm.start_y  = ny;
        s_fsm.vx       = 0.0f;
        s_fsm.vy       = 0.0f;
        s_fsm.hist_cnt = 1;
        s_fsm.hist[0]  = { nx, ny, now_us };
    }

    bool need_hw_reset = false;
    oe_touch_fsm_step(&s_fsm, read_res, nx, ny, now_us, out, &need_hw_reset);
    out->i2c_us = i2c_us;
    if (s_fsm.state == OE_TP_ST_IDLE) {
        memset(&s_mt, 0, sizeof(s_mt));
        s_prev_pinch_px = 0;
        s_primary_id    = 0xFFu;
    }

    if (need_hw_reset) {
        ESP_LOGW(TAG, "CST9217 ESD/wedge recovery #%lu: pulsing TP_RST (GPIO %d)",
                 (unsigned long)s_fsm.recovery_count, (int)s_tp_rst);
        cst_hw_reset();
        if (oe_i2c_lock(100)) {
            uint8_t dummy = 0;
            cst_write_reg(REG_TP_NORMAL, &dummy, 0);
            oe_i2c_unlock();
        }
        s_lp_gesture = false;
        s_tp_irq_flag.store(false, std::memory_order_release);
    }

    sync_idle_fast_locked();
    xSemaphoreGive(s_tp_mutex);
}

oe_touch_state_enum_t oe_cst9217_get_state(void) {
    if (!s_tp_mutex) return s_fsm.state;
    oe_touch_state_enum_t st = OE_TP_ST_IDLE;
    if (xSemaphoreTake(s_tp_mutex, pdMS_TO_TICKS(20)) == pdTRUE) {
        st = s_fsm.state;
        xSemaphoreGive(s_tp_mutex);
    }
    return st;
}

uint32_t oe_cst9217_get_recovery_count(void) {
    if (!s_tp_mutex) return s_fsm.recovery_count;
    uint32_t rc = 0;
    if (xSemaphoreTake(s_tp_mutex, pdMS_TO_TICKS(20)) == pdTRUE) {
        rc = s_fsm.recovery_count;
        xSemaphoreGive(s_tp_mutex);
    }
    return rc;
}

void oe_cst9217_get_multitouch(oe_touch_mt_t *out) {
    if (!out) return;
    if (!s_tp_mutex) {
        memset(out, 0, sizeof(*out));
        return;
    }
    if (xSemaphoreTake(s_tp_mutex, pdMS_TO_TICKS(20)) == pdTRUE) {
        *out = s_mt;
        xSemaphoreGive(s_tp_mutex);
    } else {
        memset(out, 0, sizeof(*out));
    }
}

esp_err_t oe_cst9217_set_sleep(bool sleep) {
    if (!s_initialized.load(std::memory_order_acquire) || !s_tp_dev || !s_tp_mutex) {
        return ESP_ERR_INVALID_STATE;
    }
    if (xSemaphoreTake(s_tp_mutex, pdMS_TO_TICKS(200)) != pdTRUE) return ESP_ERR_TIMEOUT;
    if (sleep == s_sleeping.load(std::memory_order_relaxed)) {
        xSemaphoreGive(s_tp_mutex);
        return ESP_OK;
    }

    esp_err_t err = ESP_OK;
    if (sleep) {
        // CST9217 in LP gesture mode (0xD106) NACKs I2C until woken via TP_RST
        if (s_lp_gesture) {
            cst_hw_reset();
            s_lp_gesture = false;
        }
        if (!oe_i2c_lock(100)) {
            xSemaphoreGive(s_tp_mutex);
            return ESP_ERR_TIMEOUT;
        }
        err = cst_write_reg(REG_TP_SLEEP, NULL, 0);
        oe_i2c_unlock();
        if (err == ESP_OK) {
            s_sleeping.store(true, std::memory_order_release);
            uint32_t rec = s_fsm.recovery_count;
            oe_touch_fsm_init(&s_fsm);
            s_fsm.recovery_count = rec;
            memset(&s_mt, 0, sizeof(s_mt));
            s_prev_pinch_px = 0;
            s_primary_id    = 0xFFu;
            sync_idle_fast_locked();
        }
    } else {
        cst_hw_reset();
        s_lp_gesture = false;
        if (oe_i2c_lock(150)) {
            err = cst_write_reg(REG_TP_NORMAL, NULL, 0);
            oe_i2c_unlock();
        } else {
            err = ESP_ERR_TIMEOUT;
        }
        // Hardware reset already woke the CST9217 controller; sync software state even if I2C was busy
        s_sleeping.store(false, std::memory_order_release);
        s_tp_irq_flag.store(false, std::memory_order_release);
        sync_idle_fast_locked();
    }
    xSemaphoreGive(s_tp_mutex);
    return err;
}

bool oe_cst9217_is_sleeping(void) {
    return s_sleeping.load(std::memory_order_acquire);
}

esp_err_t oe_cst9217_set_lp_gesture_mode(bool enable) {
    if (!s_initialized.load(std::memory_order_acquire) || !s_tp_dev || !s_tp_mutex) {
        return ESP_ERR_INVALID_STATE;
    }
    if (xSemaphoreTake(s_tp_mutex, pdMS_TO_TICKS(200)) != pdTRUE) return ESP_ERR_TIMEOUT;
    if (s_sleeping.load(std::memory_order_relaxed)) {
        xSemaphoreGive(s_tp_mutex);
        return ESP_ERR_INVALID_STATE;
    }
    if (enable == s_lp_gesture) {
        xSemaphoreGive(s_tp_mutex);
        return ESP_OK;
    }

    esp_err_t err = ESP_OK;
    if (enable) {
        if (!oe_i2c_lock(50)) {
            xSemaphoreGive(s_tp_mutex);
            return ESP_ERR_TIMEOUT;
        }
        err = cst_write_reg(REG_TP_LP_GESTURE, NULL, 0);
        oe_i2c_unlock();
        if (err == ESP_OK) {
            s_lp_gesture = true;
            s_tp_irq_flag.store(false, std::memory_order_release);
        }
    } else {
        // Exiting LP gesture mode (0xD106) requires pulsing TP_RST because CST9217's I2C slave sleeps in LP mode!
        cst_hw_reset();
        if (!oe_i2c_lock(100)) {
            s_lp_gesture = false;
            xSemaphoreGive(s_tp_mutex);
            return ESP_ERR_TIMEOUT;
        }
        err = cst_write_reg(REG_TP_NORMAL, NULL, 0);
        oe_i2c_unlock();
        s_lp_gesture = false;
        s_tp_irq_flag.store(false, std::memory_order_release);
    }
    xSemaphoreGive(s_tp_mutex);
    return err;
}
