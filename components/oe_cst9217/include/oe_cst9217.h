#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"
#include "driver/gpio.h"
#include "oe_cst9217_fsm.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint16_t chip_type;
    uint16_t project_id;
    uint16_t res_x;
    uint16_t res_y;
} oe_cst9217_info_t;

// Idempotent init of CST9217 @ 0x5A on shared I2C_NUM_0 (requires oe_i2c_bus_init first).
esp_err_t oe_cst9217_init(gpio_num_t rst_gpio, oe_cst9217_info_t *out_info);

// Returns true if an IRQ edge arrived or TP_INT (GPIO 11) is currently asserted LOW.
bool oe_cst9217_has_pending_irq(void);

// Roadmap 2.2: Register a FreeRTOS TaskHandle_t to wake via vTaskNotifyGiveFromISR()
// on TP_INT (GPIO 11) falling edge (eliminates 8 ms idle polling loops).
void oe_cst9217_set_notify_task(void *freertos_task_handle);

// Poll touch state (0 I2C traffic when idle and TP_INT is HIGH).
void oe_cst9217_poll(oe_touch_sample_t *out);

oe_touch_state_enum_t oe_cst9217_get_state(void);
uint32_t oe_cst9217_get_recovery_count(void);

#ifdef __cplusplus
}
#endif
