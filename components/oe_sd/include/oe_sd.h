// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "driver/gpio.h"
#include "esp_err.h"
#include "oe_sd_fsm.h"

#ifdef __cplusplus
extern "C" {
#endif

// Bare Waveshare ESP32-S3-Touch-AMOLED-1.75 MicroSD pin defaults.
// NEVER touch these GPIOs on the cased -1.75C variant (GPIO 1=LCD_RST, 2=TP_RST, 3=PWR).
#define OE_SD_MOUNT_POINT "/sdcard"
#define OE_SD_PIN_CMD     GPIO_NUM_1
#define OE_SD_PIN_CLK     GPIO_NUM_2
#define OE_SD_PIN_D0      GPIO_NUM_3
#define OE_SD_PIN_CS      GPIO_NUM_41

typedef enum {
    OE_SD_BUS_NONE = 0,
    OE_SD_BUS_SDMMC_1BIT,
    OE_SD_BUS_SPI,
} oe_sd_bus_mode_t;

typedef struct {
    oe_sd_state_t    state;
    oe_sd_bus_mode_t bus_mode;
    char             card_name[16];
    uint32_t         clock_khz;
    uint64_t         total_mb;
    uint64_t         free_mb;
    uint64_t         total_kb;
    uint64_t         free_kb;
    uint64_t         read_bytes;
    uint64_t         write_bytes;
    uint32_t         read_ops;
    uint32_t         write_ops;
    uint32_t         total_errors;
} oe_sd_info_t;

// Mount the MicroSD card at OE_SD_MOUNT_POINT ("/sdcard").
// Hardware guard: on Waveshare -1.75C (has_tca9554 == false), refuses immediately with
// ESP_ERR_NOT_SUPPORTED without touching any GPIO.
// On bare -1.75: tries 1-bit SDMMC @ 40 MHz, falls back to 1-bit SDMMC @ 20 MHz,
// then falls back to SDSPI (SPI3_HOST) if SDMMC fails.
esp_err_t oe_sd_mount(void);

// Unmount the MicroSD card and release SDMMC / SPI bus resources.
esp_err_t oe_sd_unmount(void);

// True iff the card is currently mounted.
bool oe_sd_is_mounted(void);

// Populate card & filesystem telemetry (refreshes FATFS capacity via esp_vfs_fat_info).
esp_err_t oe_sd_get_info(oe_sd_info_t *out);

// Atomically write a file relative to OE_SD_MOUNT_POINT: writes to "<path>.tmp",
// flushes + fsyncs, then renames into place. Rejects absolute paths and ".." traversal.
esp_err_t oe_sd_write_file_atomic(const char *rel_path, const void *data, size_t len);

// Read a file relative to OE_SD_MOUNT_POINT into dst (up to max_len bytes).
// Rejects absolute paths and ".." traversal. Sets *out_len (if non-NULL) to bytes read.
esp_err_t oe_sd_read_file(const char *rel_path, void *dst, size_t max_len, size_t *out_len);

// Recover from OE_SD_ST_FAULT (unmounts any stale VFS handle and transitions to UNMOUNTED).
esp_err_t oe_sd_recover(void);

// Read-only view of the internal FSM state and counters.
const oe_sd_fsm_t *oe_sd_get_fsm(void);

#ifdef __cplusplus
}
#endif
