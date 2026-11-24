#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"
#include "ws_wifi_fsm.h"

#ifdef __cplusplus
extern "C" {
#endif

#define WS_WIFI_MAX_KNOWN_APS 8

typedef struct {
    char ssid[33];
    char pass[65];
} ws_wifi_cred_t;

typedef struct {
    ws_wifi_state_t state;
    bool            connected;
    bool            sleeping;
    bool            ntp_synced;
    int             rssi;
    char            ip_str[32];
    char            active_ssid[33];
} ws_wifi_status_t;

typedef void (*ws_wifi_scan_cb_t)(const char *newline_ssids, int unique_count, void *user_ctx);
typedef void (*ws_wifi_event_cb_t)(const ws_wifi_status_t *status, void *user_ctx);

typedef struct {
    const char        *initial_ssid;   // Optional initial SSID (may be NULL/empty)
    const char        *initial_pass;   // Optional initial WPA2-PSK password
    const char        *ntp_server_0;   // Defaults to "pool.ntp.org"
    const char        *ntp_server_1;   // Defaults to "time.google.com"
    ws_wifi_event_cb_t on_status;      // Optional callback on status transitions
    ws_wifi_scan_cb_t  on_scan_done;   // Optional callback when manual scan completes
    void              *user_ctx;
} ws_wifi_init_cfg_t;

// Idempotent Wi-Fi STA + SNTP + 6h battery sleep + auto-roam init.
esp_err_t ws_wifi_init(const ws_wifi_init_cfg_t *cfg);

// Add/promote credentials in the 8-entry MRU known-network table (RAM + optional NVS persistence).
void ws_wifi_remember_network(const char *ssid, const char *pass);

// Switch active credentials and trigger an immediate reconnect.
void ws_wifi_connect_credentials(const char *ssid, const char *pass);

// Wake radio from 6h battery sleep (rolls back safely with 30s retry on esp_wifi_start failure).
void ws_wifi_wake(void);

// Start a non-blocking manual AP scan (atomically guarded against double-spawn, INV-W1).
bool ws_wifi_start_manual_scan(void);

// Periodic housekeeping (call every ~1s with current USB/charging power state from ws_pmic_read_status).
void ws_wifi_poll_power_and_rssi(bool ext_power_active);

// Thread-safe snapshot of current Wi-Fi state.
void ws_wifi_get_status(ws_wifi_status_t *out);

#ifdef __cplusplus
}
#endif
