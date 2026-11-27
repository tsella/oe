// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "oe_ble_fsm.h"

#ifdef __cplusplus
extern "C" {
#endif

// Standard Bluetooth SIG Battery Service & Level Characteristic UUIDs
#define OE_BLE_UUID16_BATTERY_SVC   0x180Fu
#define OE_BLE_UUID16_BATTERY_LVL   0x2A19u

// Custom Optimi Telemetry / Control 128-bit UUIDs (little-endian byte order for NimBLE):
// Service: 6e400001-b5a3-f393-e0a9-e50e24dcca9e
// TX Char: 6e400003-b5a3-f393-e0a9-e50e24dcca9e (Read + Notify, device -> host)
// RX Char: 6e400002-b5a3-f393-e0a9-e50e24dcca9e (Write + WriteNoRsp, host -> device)
#define OE_BLE_UUID128_OPTIMI_SVC_BYTES \
    0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0, \
    0x93, 0xf3, 0xa3, 0xb5, 0x01, 0x00, 0x40, 0x6e

#define OE_BLE_UUID128_OPTIMI_RX_BYTES \
    0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0, \
    0x93, 0xf3, 0xa3, 0xb5, 0x02, 0x00, 0x40, 0x6e

#define OE_BLE_UUID128_OPTIMI_TX_BYTES \
    0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0, \
    0x93, 0xf3, 0xa3, 0xb5, 0x03, 0x00, 0x40, 0x6e

typedef struct {
    uint8_t addr[6];
    uint8_t addr_type;
    int8_t  rssi;
    char    name[32];
} oe_ble_scan_result_t;

typedef void (*oe_ble_rx_cb_t)(const uint8_t *data, size_t len, void *user_ctx);
typedef void (*oe_ble_conn_cb_t)(bool connected, uint16_t conn_handle, uint16_t mtu, void *user_ctx);
typedef void (*oe_ble_scan_cb_t)(const oe_ble_scan_result_t *result, void *user_ctx);

typedef struct {
    const char          *device_name;   // GAP name (NULL/empty -> Kconfig default "Optimi-1.75C")
    oe_ble_pwr_profile_t power_profile; // Perf / Balanced / Saver
    int8_t               tx_power_dbm;  // -24..+20 dBm (quantized to nearest ESP32-S3 step)
    oe_ble_rx_cb_t       rx_cb;         // Optional callback on GATT RX write
    oe_ble_conn_cb_t     conn_cb;       // Optional callback on connect/disconnect
    oe_ble_scan_cb_t     scan_cb;       // Optional callback on GAP scan discovery
    void                *user_ctx;      // Opaque pointer forwarded to all callbacks
} oe_ble_cfg_t;

#define OE_BLE_CFG_DEFAULT() { \
    "Optimi-1.75C",            \
    OE_BLE_PWR_BALANCED,       \
    0,                         \
    NULL,                      \
    NULL,                      \
    NULL,                      \
    NULL                       \
}

// Idempotent NimBLE host + GATT services init (pinned to Core 0).
// Returns ESP_ERR_NOT_SUPPORTED when CONFIG_BT_ENABLED/CONFIG_BT_NIMBLE_ENABLED are disabled.
esp_err_t oe_ble_init(const oe_ble_cfg_t *cfg);

// Idempotent clean shutdown of NimBLE host task and radio controller.
esp_err_t oe_ble_deinit(void);

// Start/stop connectable undirected advertising using the active power profile interval.
esp_err_t oe_ble_start_advertising(void);
esp_err_t oe_ble_stop_advertising(void);

// Start/stop GAP discovery scan (duration_ms == 0 scans indefinitely until stopped).
esp_err_t oe_ble_start_scan(uint32_t duration_ms, bool active);
esp_err_t oe_ble_stop_scan(void);

// Zero-heap-alloc GATT notification on the custom Optimi telemetry TX characteristic.
// Enforces MTU limit and FSM rate-limiting / backpressure.
esp_err_t oe_ble_notify(const uint8_t *data, size_t len);

// Update standard Battery Service (0x180F / 0x2A19) level (clamped 0..100) and notify if subscribed.
esp_err_t oe_ble_update_battery(uint8_t percent);

// Dynamically switch power profile: updates connection parameters when connected
// or restarts advertising with the new interval when advertising.
esp_err_t oe_ble_set_power_profile(oe_ble_pwr_profile_t profile);

// Terminate active BLE connection (if any).
esp_err_t oe_ble_disconnect(void);

// Thread-safe state and link queries.
oe_ble_state_t oe_ble_get_state(void);
uint16_t       oe_ble_get_mtu(void);
esp_err_t      oe_ble_get_rssi(int8_t *out_rssi);

// Enter (enter=true) or exit (enter=false) radio sleep (stops adv/scan/conn and idles radio).
esp_err_t oe_ble_sleep(bool enter);

#ifdef __cplusplus
}
#endif
