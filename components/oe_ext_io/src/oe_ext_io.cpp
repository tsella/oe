// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#include "oe_ext_io.h"
#include "oe_i2c_bus.h"

#include <atomic>
#include "driver/ledc.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

static const char *TAG = "oe_ext_io";

static std::atomic<bool> s_uart_init{false};
static std::atomic<bool> s_uart_closing{false};
static StaticSemaphore_t s_mutex_buf;
static SemaphoreHandle_t s_mutex          = nullptr;
static StaticSemaphore_t s_uart_rx_mutex_buf;
static SemaphoreHandle_t s_uart_rx_mutex  = nullptr;
static StaticSemaphore_t s_uart_tx_mutex_buf;
static SemaphoreHandle_t s_uart_tx_mutex  = nullptr;
static portMUX_TYPE      s_mutex_init_mux = portMUX_INITIALIZER_UNLOCKED;

typedef struct {
    int            gpio;
    ledc_timer_t   timer;
    ledc_channel_t channel;
    bool           active;
} ext_pwm_slot_t;

// Reserve LEDC timers/channels 1..3 (leaving timer/channel 0 untouched).
static ext_pwm_slot_t s_pwm_slots[3] = {
    { OE_EXT_GPIO_16, LEDC_TIMER_1, LEDC_CHANNEL_1, false },
    { OE_EXT_GPIO_17, LEDC_TIMER_2, LEDC_CHANNEL_2, false },
    { OE_EXT_GPIO_18, LEDC_TIMER_3, LEDC_CHANNEL_3, false },
};

static void ensure_mutexes(void) {
    if (!s_mutex || !s_uart_rx_mutex || !s_uart_tx_mutex) {
        portENTER_CRITICAL(&s_mutex_init_mux);
        if (!s_mutex)         s_mutex         = xSemaphoreCreateMutexStatic(&s_mutex_buf);
        if (!s_uart_rx_mutex) s_uart_rx_mutex = xSemaphoreCreateMutexStatic(&s_uart_rx_mutex_buf);
        if (!s_uart_tx_mutex) s_uart_tx_mutex = xSemaphoreCreateMutexStatic(&s_uart_tx_mutex_buf);
        portEXIT_CRITICAL(&s_mutex_init_mux);
    }
}

static bool ext_lock(void) {
    ensure_mutexes();
    if (!s_mutex) return false;
    return xSemaphoreTake(s_mutex, portMAX_DELAY) == pdTRUE;
}

static void ext_unlock(void) {
    if (s_mutex) {
        xSemaphoreGive(s_mutex);
    }
}

static bool uart_rx_lock(void) {
    ensure_mutexes();
    if (!s_uart_rx_mutex) return false;
    return xSemaphoreTake(s_uart_rx_mutex, portMAX_DELAY) == pdTRUE;
}

static void uart_rx_unlock(void) {
    if (s_uart_rx_mutex) {
        xSemaphoreGive(s_uart_rx_mutex);
    }
}

static bool uart_tx_lock(void) {
    ensure_mutexes();
    if (!s_uart_tx_mutex) return false;
    return xSemaphoreTake(s_uart_tx_mutex, portMAX_DELAY) == pdTRUE;
}

static void uart_tx_unlock(void) {
    if (s_uart_tx_mutex) {
        xSemaphoreGive(s_uart_tx_mutex);
    }
}

static bool uart_lock_both(void) {
    if (!uart_rx_lock()) return false;
    if (!uart_tx_lock()) {
        uart_rx_unlock();
        return false;
    }
    return true;
}

static void uart_unlock_both(void) {
    uart_tx_unlock();
    uart_rx_unlock();
}

static ext_pwm_slot_t *find_pwm_slot(int gpio) {
    for (size_t i = 0; i < sizeof(s_pwm_slots) / sizeof(s_pwm_slots[0]); ++i) {
        if (s_pwm_slots[i].gpio == gpio) {
            return &s_pwm_slots[i];
        }
    }
    return nullptr;
}

static void stop_pwm_slot_locked(int gpio) {
    ext_pwm_slot_t *slot = find_pwm_slot(gpio);
    if (slot && slot->active) {
        (void)ledc_stop(LEDC_LOW_SPEED_MODE, slot->channel, 0);
        // Return pin to high-Z and revoke LEDC's esp_gpio_reserve() bit
        (void)gpio_reset_pin((gpio_num_t)gpio);
        slot->active = false;
    }
}

static adc_oneshot_unit_handle_t s_adc2          = nullptr;
static adc_cali_handle_t         s_adc2_cali     = nullptr;
static uint8_t                   s_adc2_cfg_mask = 0;

static bool gpio_to_adc2_ch(int gpio, adc_channel_t *out_ch) {
    if (gpio == (int)OE_EXT_GPIO_16) { *out_ch = ADC_CHANNEL_5; return true; }
    if (gpio == (int)OE_EXT_GPIO_17) { *out_ch = ADC_CHANNEL_6; return true; }
    if (gpio == (int)OE_EXT_GPIO_18) { *out_ch = ADC_CHANNEL_7; return true; }
    return false;
}

static void clear_adc2_cfg_locked(int gpio) {
    adc_channel_t ch = ADC_CHANNEL_6;
    if (!gpio_to_adc2_ch(gpio, &ch)) return;
    const uint8_t bit = (uint8_t)(1u << (unsigned)ch);
    if (s_adc2_cfg_mask & bit) {
        s_adc2_cfg_mask &= (uint8_t)~bit;
        if (s_adc2_cfg_mask == 0 && s_adc2 != nullptr) {
            if (s_adc2_cali != nullptr) {
#if ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
                (void)adc_cali_delete_scheme_curve_fitting(s_adc2_cali);
#endif
                s_adc2_cali = nullptr;
            }
            (void)adc_oneshot_del_unit(s_adc2);
            s_adc2 = nullptr;
        }
        // Release adc_oneshot GPIO reservation and return pin to clean state
        (void)gpio_reset_pin((gpio_num_t)gpio);
    }
}

bool oe_ext_gpio_is_safe(int gpio) {
    if (gpio == (int)OE_EXT_GPIO_17 || gpio == (int)OE_EXT_GPIO_18) {
        return true;
    }
    if (gpio == (int)OE_EXT_GPIO_16) {
        // GPIO 16 is I2S_MCLK on Waveshare -1.75C (has_tca9554 == false).
        // Only safe on bare -1.75 (has_tca9554 == true).
        const oe_board_info_t *info = oe_board_get_info();
        return (info != nullptr) && info->has_tca9554;
    }
    return false;
}

// --- UART0 on 8-Pin Header (TX=43, RX=44) ---

esp_err_t oe_ext_uart_init(int baud_rate, int rx_buf_size, int tx_buf_size) {
    if (baud_rate <= 0) return ESP_ERR_INVALID_ARG;
    if (rx_buf_size < 256) rx_buf_size = 256;
    if (rx_buf_size > 16384) rx_buf_size = 16384;
    if (tx_buf_size < 0) tx_buf_size = 0;
    if (tx_buf_size > 16384) tx_buf_size = 16384;

    if (!uart_lock_both()) return ESP_ERR_NO_MEM;
    if (s_uart_init.load(std::memory_order_acquire)) {
        uart_unlock_both();
        return ESP_ERR_INVALID_STATE;
    }

    uart_config_t cfg = {};
    cfg.baud_rate     = baud_rate;
    cfg.data_bits     = UART_DATA_8_BITS;
    cfg.parity        = UART_PARITY_DISABLE;
    cfg.stop_bits     = UART_STOP_BITS_1;
    cfg.flow_ctrl     = UART_HW_FLOWCTRL_DISABLE;
    cfg.source_clk    = UART_SCLK_DEFAULT;

    // Configure baud/framing and pins BEFORE installing the UART ISR/ringbuffers
    esp_err_t err = uart_param_config(OE_EXT_UART_PORT, &cfg);
    if (err == ESP_OK) {
        err = uart_set_pin(OE_EXT_UART_PORT, OE_EXT_UART_TX_GPIO, OE_EXT_UART_RX_GPIO,
                           UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "UART0 config/pin failed: %s", esp_err_to_name(err));
        uart_unlock_both();
        return err;
    }

    err = uart_driver_install(OE_EXT_UART_PORT, rx_buf_size, tx_buf_size, 0, nullptr, 0);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "uart_driver_install failed: %s", esp_err_to_name(err));
        uart_unlock_both();
        return err;
    }

    s_uart_closing.store(false, std::memory_order_release);
    s_uart_init.store(true, std::memory_order_release);
    ESP_LOGI(TAG, "UART0 initialized on TX=%d RX=%d @ %d bps",
             (int)OE_EXT_UART_TX_GPIO, (int)OE_EXT_UART_RX_GPIO, baud_rate);
    uart_unlock_both();
    return ESP_OK;
}

int oe_ext_uart_write(const void *data, size_t len) {
    if (!data || len == 0) return 0;
    if (!uart_tx_lock()) return -1;
    int n = (s_uart_init.load(std::memory_order_acquire) &&
             !s_uart_closing.load(std::memory_order_acquire))
                ? uart_write_bytes(OE_EXT_UART_PORT, data, len)
                : -1;
    uart_tx_unlock();
    return n;
}

int oe_ext_uart_read(void *dst, size_t max_len, uint32_t timeout_ms) {
    if (!dst || max_len == 0) return 0;

    if (timeout_ms == 0) {
        if (!uart_rx_lock()) return -1;
        int n = (s_uart_init.load(std::memory_order_acquire) &&
                 !s_uart_closing.load(std::memory_order_acquire))
                    ? uart_read_bytes(OE_EXT_UART_PORT, dst, max_len, 0)
                    : -1;
        uart_rx_unlock();
        return n;
    }

    // Chunk waits into <= 50 ms slices so oe_ext_uart_deinit() never blocks on long timeouts
    uint8_t *out    = (uint8_t *)dst;
    size_t   total  = 0;
    uint32_t rem_ms = timeout_ms;

    for (;;) {
        if (s_uart_closing.load(std::memory_order_acquire)) {
            return (total > 0) ? (int)total : -1;
        }
        if (!uart_rx_lock()) {
            return (total > 0) ? (int)total : -1;
        }
        if (!s_uart_init.load(std::memory_order_acquire) ||
            s_uart_closing.load(std::memory_order_acquire)) {
            uart_rx_unlock();
            return (total > 0) ? (int)total : -1;
        }

        const uint32_t slice_ms = (rem_ms > 50u) ? 50u : rem_ms;
        TickType_t ticks = pdMS_TO_TICKS(slice_ms);
        if (ticks == 0 && slice_ms > 0) ticks = 1;

        int got = uart_read_bytes(OE_EXT_UART_PORT, out + total, max_len - total, ticks);
        uart_rx_unlock();

        if (got < 0) {
            return (total > 0) ? (int)total : -1;
        }
        total += (size_t)got;
        if (total >= max_len || rem_ms <= slice_ms) {
            break;
        }
        rem_ms -= slice_ms;
    }
    return (int)total;
}

esp_err_t oe_ext_uart_deinit(void) {
    if (!s_uart_init.load(std::memory_order_acquire)) {
        return ESP_ERR_INVALID_STATE;
    }
    s_uart_closing.store(true, std::memory_order_release);
    if (!uart_lock_both()) {
        s_uart_closing.store(false, std::memory_order_release);
        return ESP_ERR_NO_MEM;
    }
    if (!s_uart_init.load(std::memory_order_acquire)) {
        s_uart_closing.store(false, std::memory_order_release);
        uart_unlock_both();
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = uart_driver_delete(OE_EXT_UART_PORT);
    s_uart_init.store(false, std::memory_order_release);
    s_uart_closing.store(false, std::memory_order_release);
    uart_unlock_both();
    return err;
}

bool oe_ext_uart_is_initialized(void) {
    return s_uart_init.load(std::memory_order_acquire);
}

// --- Safe Expansion Header GPIO ---

esp_err_t oe_ext_gpio_config_in(int gpio, bool pull_up, bool pull_down) {
    if (!oe_ext_gpio_is_safe(gpio)) {
        ESP_LOGW(TAG, "Refusing GPIO %d config_in (unsafe on this board variant)", gpio);
        return ESP_ERR_INVALID_ARG;
    }
    if (!ext_lock()) return ESP_ERR_NO_MEM;
    stop_pwm_slot_locked(gpio);
    clear_adc2_cfg_locked(gpio);

    gpio_config_t cfg = {};
    cfg.pin_bit_mask  = (1ULL << (uint32_t)gpio);
    cfg.mode          = GPIO_MODE_INPUT;
    cfg.pull_up_en    = pull_up ? GPIO_PULLUP_ENABLE : GPIO_PULLUP_DISABLE;
    cfg.pull_down_en  = pull_down ? GPIO_PULLDOWN_ENABLE : GPIO_PULLDOWN_DISABLE;
    cfg.intr_type     = GPIO_INTR_DISABLE;

    esp_err_t err = gpio_config(&cfg);
    ext_unlock();
    return err;
}

esp_err_t oe_ext_gpio_config_out(int gpio, int initial_level) {
    if (!oe_ext_gpio_is_safe(gpio)) {
        ESP_LOGW(TAG, "Refusing GPIO %d config_out (unsafe on this board variant)", gpio);
        return ESP_ERR_INVALID_ARG;
    }
    if (!ext_lock()) return ESP_ERR_NO_MEM;
    stop_pwm_slot_locked(gpio);
    clear_adc2_cfg_locked(gpio);

    // Pre-load output latch before enabling the output driver to prevent a startup glitch
    (void)gpio_set_level((gpio_num_t)gpio, initial_level ? 1 : 0);

    gpio_config_t cfg = {};
    cfg.pin_bit_mask  = (1ULL << (uint32_t)gpio);
    cfg.mode          = GPIO_MODE_INPUT_OUTPUT; // Keep input buffer enabled so oe_ext_gpio_read() reads back output
    cfg.pull_up_en    = GPIO_PULLUP_DISABLE;
    cfg.pull_down_en  = GPIO_PULLDOWN_DISABLE;
    cfg.intr_type     = GPIO_INTR_DISABLE;

    esp_err_t err = gpio_config(&cfg);
    ext_unlock();
    return err;
}

esp_err_t oe_ext_gpio_write(int gpio, int level) {
    if (!oe_ext_gpio_is_safe(gpio)) {
        return ESP_ERR_INVALID_ARG;
    }
    return gpio_set_level((gpio_num_t)gpio, level ? 1 : 0);
}

int oe_ext_gpio_read(int gpio) {
    if (!oe_ext_gpio_is_safe(gpio)) {
        return -1;
    }
    return gpio_get_level((gpio_num_t)gpio);
}

// --- Safe Expansion Header LEDC PWM ---

esp_err_t oe_ext_pwm_init(int gpio, uint32_t freq_hz) {
    if (!oe_ext_gpio_is_safe(gpio) || freq_hz == 0) {
        ESP_LOGW(TAG, "Refusing PWM init on GPIO %d @ %u Hz", gpio, (unsigned)freq_hz);
        return ESP_ERR_INVALID_ARG;
    }
    if (!ext_lock()) return ESP_ERR_NO_MEM;

    ext_pwm_slot_t *slot = find_pwm_slot(gpio);
    if (!slot) {
        ext_unlock();
        return ESP_ERR_NOT_FOUND;
    }
    stop_pwm_slot_locked(gpio);
    clear_adc2_cfg_locked(gpio);

    ledc_timer_config_t tcfg = {};
    tcfg.speed_mode          = LEDC_LOW_SPEED_MODE;
    tcfg.duty_resolution     = LEDC_TIMER_10_BIT;
    tcfg.timer_num           = slot->timer;
    tcfg.freq_hz             = freq_hz;
    tcfg.clk_cfg             = LEDC_AUTO_CLK;

    esp_err_t err = ledc_timer_config(&tcfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "ledc_timer_config(GPIO %d, %u Hz) failed: %s",
                 gpio, (unsigned)freq_hz, esp_err_to_name(err));
        ext_unlock();
        return err;
    }

    ledc_channel_config_t ccfg = {};
    ccfg.gpio_num              = gpio;
    ccfg.speed_mode            = LEDC_LOW_SPEED_MODE;
    ccfg.channel               = slot->channel;
    ccfg.intr_type             = LEDC_INTR_DISABLE;
    ccfg.timer_sel             = slot->timer;
    ccfg.duty                  = 0;
    ccfg.hpoint                = 0;

    err = ledc_channel_config(&ccfg);
    if (err == ESP_OK) {
        slot->active = true;
    }
    ext_unlock();
    return err;
}

esp_err_t oe_ext_pwm_set_duty(int gpio, uint32_t duty_0_1023) {
    if (!oe_ext_gpio_is_safe(gpio)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!ext_lock()) return ESP_ERR_NO_MEM;

    ext_pwm_slot_t *slot = find_pwm_slot(gpio);
    if (!slot || !slot->active) {
        ext_unlock();
        return ESP_ERR_INVALID_STATE;
    }

    // Map >= 1023 (OE_EXT_PWM_MAX_DUTY) to 1024 (1u << 10) for glitch-free 100% DC high
    const uint32_t hw_duty = (duty_0_1023 >= OE_EXT_PWM_MAX_DUTY) ? (1u << 10) : duty_0_1023;
    esp_err_t err = ledc_set_duty(LEDC_LOW_SPEED_MODE, slot->channel, hw_duty);
    if (err == ESP_OK) {
        err = ledc_update_duty(LEDC_LOW_SPEED_MODE, slot->channel);
    }
    ext_unlock();
    return err;
}

esp_err_t oe_ext_pwm_deinit(int gpio) {
    if (!oe_ext_gpio_is_safe(gpio)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!ext_lock()) return ESP_ERR_NO_MEM;

    ext_pwm_slot_t *slot = find_pwm_slot(gpio);
    if (!slot || !slot->active) {
        ext_unlock();
        return ESP_ERR_INVALID_STATE;
    }

    esp_err_t err = ledc_stop(LEDC_LOW_SPEED_MODE, slot->channel, 0);
    (void)gpio_reset_pin((gpio_num_t)gpio);
    slot->active  = false;
    ext_unlock();
    return err;
}

// --- Safe Expansion Header Analog Read (ESP32-S3 ADC2: GPIO 16=CH5, 17=CH6, 18=CH7) ---
esp_err_t oe_ext_adc_read_mv(int gpio, int *out_mv) {
    if (!out_mv) return ESP_ERR_INVALID_ARG;
    *out_mv = 0;
    adc_channel_t ch = ADC_CHANNEL_6;
    if (!oe_ext_gpio_is_safe(gpio) || !gpio_to_adc2_ch(gpio, &ch)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!ext_lock()) return ESP_ERR_NO_MEM;
    stop_pwm_slot_locked(gpio);

    esp_err_t err = ESP_OK;
    if (!s_adc2) {
        adc_oneshot_unit_init_cfg_t ucfg = {};
        ucfg.unit_id = ADC_UNIT_2;
        err = adc_oneshot_new_unit(&ucfg, &s_adc2);
        if (err == ESP_OK) {
#if ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
            adc_cali_curve_fitting_config_t ccfg = {};
            ccfg.unit_id  = ADC_UNIT_2;
            ccfg.atten    = ADC_ATTEN_DB_12;
            ccfg.bitwidth = ADC_BITWIDTH_12;
            if (adc_cali_create_scheme_curve_fitting(&ccfg, &s_adc2_cali) != ESP_OK) {
                s_adc2_cali = nullptr;
            }
#endif
        }
    }
    if (err == ESP_OK) {
        const uint8_t bit = (uint8_t)(1u << (unsigned)ch);
        if (!(s_adc2_cfg_mask & bit)) {
            adc_oneshot_chan_cfg_t chcfg = {};
            chcfg.atten    = ADC_ATTEN_DB_12;
            chcfg.bitwidth = ADC_BITWIDTH_12;
            err = adc_oneshot_config_channel(s_adc2, ch, &chcfg);
            if (err == ESP_OK) s_adc2_cfg_mask |= bit;
        }
    }
    int raw = 0;
    if (err == ESP_OK) {
        // Retry up to 5 times on ESP_ERR_TIMEOUT during transient Wi-Fi/BLE RF ADC2 arbitration
        for (int attempt = 0; attempt < 5; ++attempt) {
            err = adc_oneshot_read(s_adc2, ch, &raw);
            if (err != ESP_ERR_TIMEOUT) {
                break;
            }
            if (attempt < 2) {
                esp_rom_delay_us(250);
            } else if (attempt < 4) {
                vTaskDelay(1);
            }
        }
    }
    if (err == ESP_OK) {
        int mv = 0;
        if (s_adc2_cali && adc_cali_raw_to_voltage(s_adc2_cali, raw, &mv) == ESP_OK) {
            *out_mv = mv;
        } else {
            *out_mv = (raw * 3300) / 4095;
        }
    }
    ext_unlock();
    return err;
}
