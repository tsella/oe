// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "oe_ble_fsm.h"
#include "oe_ble_caps.h"

#ifdef __cplusplus
extern "C" {
#endif

// Standard Bluetooth SIG Battery Service & Level Characteristic UUIDs
#define OE_BLE_UUID16_BATTERY_SVC   0x180Fu
#define OE_BLE_UUID16_BATTERY_LVL   0x2A19u

// Standard Bluetooth SIG GAP Appearance values (Assigned Numbers)
#define OE_BLE_APPEARANCE_UNKNOWN        0x0000u
#define OE_BLE_APPEARANCE_GENERIC_AUDIO  0x0840u
#define OE_BLE_APPEARANCE_MICROPHONE     0x0841u
#define OE_BLE_APPEARANCE_HEADSET        0x0842u

// Custom Optimi Telemetry / Control / Audio Stream 128-bit UUIDs (little-endian for NimBLE):
// Service:    6e400001-b5a3-f393-e0a9-e50e24dcca9e
// RX Char:    6e400002-b5a3-f393-e0a9-e50e24dcca9e (Write + WriteNoRsp, host -> device)
// TX Char:    6e400003-b5a3-f393-e0a9-e50e24dcca9e (Read + Notify, device -> host)
// Audio Char: 6e400004-b5a3-f393-e0a9-e50e24dcca9e (Read + Notify, encrypted pairing, mic PCM stream)
#define OE_BLE_UUID128_OPTIMI_SVC_BYTES \
    0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0, \
    0x93, 0xf3, 0xa3, 0xb5, 0x01, 0x00, 0x40, 0x6e

#define OE_BLE_UUID128_OPTIMI_RX_BYTES \
    0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0, \
    0x93, 0xf3, 0xa3, 0xb5, 0x02, 0x00, 0x40, 0x6e

#define OE_BLE_UUID128_OPTIMI_TX_BYTES \
    0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0, \
    0x93, 0xf3, 0xa3, 0xb5, 0x03, 0x00, 0x40, 0x6e

#define OE_BLE_UUID128_OPTIMI_AUDIO_BYTES \
    0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0, \
    0x93, 0xf3, 0xa3, 0xb5, 0x04, 0x00, 0x40, 0x6e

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
    uint16_t             appearance;    // GAP Appearance (0 = omit, e.g. OE_BLE_APPEARANCE_HEADSET)
} oe_ble_cfg_t;

#define OE_BLE_CFG_DEFAULT() { \
    NULL,                      \
    OE_BLE_PWR_BALANCED,       \
    0,                         \
    NULL,                      \
    NULL,                      \
    NULL,                      \
    NULL,                      \
    OE_BLE_APPEARANCE_HEADSET  \
}

// Format "<prefix><LAST4_BT_MAC_HEX>" (e.g. "BT_OE_DDBA") into out.
esp_err_t oe_ble_format_mac_name(const char *prefix, char *out, size_t out_len);

// Set or update the BLE advertised GAP identifier at runtime (1..31 bytes).
// Updates the GAP Device Name characteristic and refreshes advertising live if active.
esp_err_t oe_ble_set_device_name(const char *name);

// Copy the active BLE advertised GAP identifier into out.
esp_err_t oe_ble_get_device_name(char *out, size_t out_len);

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

// True iff a paired/connected peer is currently subscribed to the Audio/Mic stream characteristic.
bool oe_ble_is_audio_subscribed(void);

// Zero-heap-alloc GATT notification on the Audio/Mic stream characteristic (6e400004-...).
// Safe to call from Core 0 audio capture worker (no NVS/flash access).
esp_err_t oe_ble_notify_audio(const uint8_t *data, size_t len);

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

// ============================================================================
// Optional Capabilities API (all disabled by default via Kconfig; see docs/BLE_CAPABILITIES.md)
// Every API below compiles unconditionally and returns ESP_ERR_NOT_SUPPORTED
// when its Kconfig flag is disabled.
// ============================================================================

// Returns bitmask of OE_BLE_CAP_* flags enabled at compile time.
uint32_t oe_ble_get_capabilities(void);

typedef void (*oe_ble_passkey_cb_t)(uint32_t passkey, bool confirm_needed, void *user_ctx);
typedef void (*oe_ble_alert_cb_t)(uint8_t alert_level, void *user_ctx);
typedef void (*oe_ble_cts_cb_t)(const oe_ble_cts_time_t *time, void *user_ctx);
typedef void (*oe_ble_wifi_prov_cb_t)(const char *ssid, const char *password, void *user_ctx);
typedef void (*oe_ble_ota_cb_t)(oe_ble_ota_ev_t ev, uint32_t offset, const uint8_t *data, size_t len, void *user_ctx);
typedef void (*oe_ble_ancs_cb_t)(const oe_ble_ancs_event_t *ev, void *user_ctx);
typedef void (*oe_ble_ams_cb_t)(uint8_t entity_id, uint8_t attr_id, const char *value, void *user_ctx);
typedef void (*oe_ble_gattc_notify_cb_t)(uint16_t attr_handle, const uint8_t *data, size_t len, void *user_ctx);

typedef struct {
    oe_ble_passkey_cb_t      passkey_cb;      // CONFIG_OE_BLE_PASSKEY_PAIRING
    oe_ble_alert_cb_t        alert_cb;        // CONFIG_OE_BLE_FIND_ME
    oe_ble_cts_cb_t          cts_cb;          // CONFIG_OE_BLE_CTS
    oe_ble_wifi_prov_cb_t    wifi_prov_cb;    // CONFIG_OE_BLE_WIFI_PROV
    oe_ble_ota_cb_t          ota_cb;          // CONFIG_OE_BLE_OTA
    oe_ble_ancs_cb_t         ancs_cb;         // CONFIG_OE_BLE_APPLE_ANCS
    oe_ble_ams_cb_t          ams_cb;          // CONFIG_OE_BLE_APPLE_AMS
    oe_ble_gattc_notify_cb_t gattc_notify_cb; // CONFIG_OE_BLE_GATT_CLIENT
    void                    *user_ctx;
} oe_ble_ext_cbs_t;

// Register callbacks for enabled optional capabilities.
esp_err_t oe_ble_set_ext_callbacks(const oe_ble_ext_cbs_t *cbs);

// CONFIG_OE_BLE_HID: Send HID reports (Report ID 1: keyboard, ID 2: media, ID 3: mouse).
esp_err_t oe_ble_hid_send_media(uint8_t media_mask);
esp_err_t oe_ble_hid_send_key(uint8_t modifier, uint8_t keycode);
esp_err_t oe_ble_hid_send_mouse(uint8_t buttons, int8_t dx, int8_t dy, int8_t wheel);

// CONFIG_OE_BLE_PASSKEY_PAIRING: Confirm or reject Numeric Comparison passkey prompt.
esp_err_t oe_ble_confirm_passkey(bool accept);

// CONFIG_OE_BLE_CTS: Set/notify Current Time (0x1805 / 0x2A2B).
esp_err_t oe_ble_cts_set_time(const oe_ble_cts_time_t *time);

// CONFIG_OE_BLE_PHY_2M_DLE / CONFIG_OE_BLE_PHY_CODED: Request BLE 5.0 PHY & DLE updates.
esp_err_t oe_ble_request_2m_dle(void);
esp_err_t oe_ble_request_coded_phy(bool s8_long_range);

// CONFIG_OE_BLE_APPLE_AMS / CONFIG_OE_BLE_APPLE_ANCS: Discover & control iOS services.
esp_err_t oe_ble_ams_discover(void);
esp_err_t oe_ble_ams_send_command(oe_ble_ams_cmd_t cmd);
esp_err_t oe_ble_ancs_discover(void);
esp_err_t oe_ble_ancs_perform_action(uint32_t uid, bool positive);

// CONFIG_OE_BLE_GATT_CLIENT: Central connect & raw GATT client operations.
esp_err_t oe_ble_connect(const uint8_t addr[6], uint8_t addr_type);
esp_err_t oe_ble_gattc_write(uint16_t attr_handle, const uint8_t *data, size_t len, bool with_rsp);

// CONFIG_OE_BLE_BEACON: Non-connectable iBeacon and BTHome v2 (Home Assistant) broadcasts.
esp_err_t oe_ble_beacon_start_ibeacon(const uint8_t uuid16_be[16], uint16_t major, uint16_t minor, int8_t tx_pwr_1m);
esp_err_t oe_ble_beacon_start_bthome(uint8_t batt_pct, int16_t temp_c_x100, uint8_t btn_event);

#ifdef __cplusplus
}
#endif
