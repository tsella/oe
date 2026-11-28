// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"
#include "oe_hal.h"
#include "oe_wifi_fsm.h"

#ifdef __cplusplus
extern "C" {
#endif

#define OE_WIFI_MAX_KNOWN_APS 8

typedef struct {
    char ssid[33];
    char pass[65];
} oe_wifi_cred_t;

typedef struct {
    oe_wifi_state_t state;
    bool            connected;
    bool            sleeping;
    bool            ntp_synced;
    int             rssi;
    char            ip_str[32];
    char            active_ssid[33];
} oe_wifi_status_t;

typedef void (*oe_wifi_scan_cb_t)(const char *newline_ssids, int unique_count, void *user_ctx);
typedef void (*oe_wifi_event_cb_t)(const oe_wifi_status_t *status, void *user_ctx);
typedef void (*oe_wifi_time_sync_cb_t)(int64_t epoch_sec, void *user_ctx);

typedef struct {
    const char            *initial_ssid;   // Optional initial SSID (may be NULL/empty)
    const char            *initial_pass;   // Optional initial WPA2-PSK password
    const char            *ntp_server_0;   // Defaults to "pool.ntp.org"
    const char            *ntp_server_1;   // Defaults to "time.google.com"
    oe_wifi_event_cb_t     on_status;      // Optional callback on status transitions
    oe_wifi_scan_cb_t      on_scan_done;   // Optional callback when manual scan completes
    oe_wifi_time_sync_cb_t on_time_sync;   // Optional callback on SNTP sync (e.g. save to RTC)
    void                  *user_ctx;
    oe_radio_rf_cfg_t      rf;             // Board RF limits (0 -> default 52 qdBm / HT20)
} oe_wifi_init_cfg_t;

// Idempotent Wi-Fi STA + SNTP + 6h battery sleep + auto-roam init.
esp_err_t oe_wifi_init(const oe_wifi_init_cfg_t *cfg);

// Add/promote credentials in the 8-entry MRU known-network table (RAM + optional NVS persistence).
void oe_wifi_remember_network(const char *ssid, const char *pass);

// Switch active credentials and trigger an immediate reconnect.
void oe_wifi_connect_credentials(const char *ssid, const char *pass);

// Wake radio from 6h battery sleep (rolls back safely with 30s retry on esp_wifi_start failure).
void oe_wifi_wake(void);

// Start a non-blocking manual AP scan (atomically guarded against double-spawn, INV-W1).
bool oe_wifi_start_manual_scan(void);

// Periodic housekeeping (call every ~1s with current USB/charging power state from oe_pmic_read_status).
void oe_wifi_poll_power_and_rssi(bool ext_power_active);

// Thread-safe snapshot of current Wi-Fi state.
void oe_wifi_get_status(oe_wifi_status_t *out);

// Modem power-save mode (returns ESP_ERR_NOT_SUPPORTED for PS_NONE when SW coex is enabled).
esp_err_t         oe_wifi_set_ps_mode(oe_wifi_ps_mode_t mode);
oe_wifi_ps_mode_t oe_wifi_get_ps_mode(void);

// Explicit STA disconnect / immediate radio sleep.
esp_err_t oe_wifi_disconnect(void);
esp_err_t oe_wifi_sleep_now(void);

// SoftAP mode (runs in APSTA alongside STA; pass == NULL/"" creates an open AP).
esp_err_t oe_wifi_softap_start(const char *ssid, const char *pass, uint8_t channel);
esp_err_t oe_wifi_softap_stop(void);
bool      oe_wifi_softap_is_active(void);
int       oe_wifi_softap_client_count(void);

// ESP-NOW peer-to-peer (peer_mac == NULL broadcasts to FF:FF:FF:FF:FF:FF; max 250 B).
typedef void (*oe_wifi_espnow_rx_cb_t)(const uint8_t src_mac[6], const uint8_t *data, size_t len, void *ctx);
esp_err_t oe_wifi_espnow_init(oe_wifi_espnow_rx_cb_t rx_cb, void *ctx);
esp_err_t oe_wifi_espnow_send(const uint8_t *peer_mac_or_null, const void *data, size_t len);
esp_err_t oe_wifi_espnow_deinit(void);
bool      oe_wifi_espnow_is_active(void);

#ifdef __cplusplus
}
#endif
