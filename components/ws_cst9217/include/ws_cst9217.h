#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"
#include "driver/gpio.h"
#include "ws_cst9217_fsm.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint16_t chip_type;
    uint16_t project_id;
    uint16_t res_x;
    uint16_t res_y;
} ws_cst9217_info_t;

// Idempotent init of CST9217 @ 0x5A on shared I2C_NUM_0 (requires ws_i2c_bus_init first).
esp_err_t ws_cst9217_init(gpio_num_t rst_gpio, ws_cst9217_info_t *out_info);

// Returns true if an IRQ edge arrived or TP_INT (GPIO 11) is currently asserted LOW.
bool ws_cst9217_has_pending_irq(void);

// Poll touch state (0 I2C traffic when idle and TP_INT is HIGH).
void ws_cst9217_poll(ws_touch_sample_t *out);

ws_touch_state_enum_t ws_cst9217_get_state(void);
uint32_t ws_cst9217_get_recovery_count(void);

#ifdef __cplusplus
}
#endif
