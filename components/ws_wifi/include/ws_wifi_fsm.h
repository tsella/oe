#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

// Explicit Wi-Fi Station, Sleep, Manual Scan & Auto-Roam State Machine (SM-1)
typedef enum {
    WS_WIFI_ST_UNINIT = 0,
    WS_WIFI_ST_STOPPED_SLEEP,
    WS_WIFI_ST_STARTING,
    WS_WIFI_ST_CONNECTING,
    WS_WIFI_ST_CONNECTED,
    WS_WIFI_ST_BACKOFF,
    WS_WIFI_ST_SCANNING_MANUAL,
    WS_WIFI_ST_SCANNING_ROAM,
} ws_wifi_state_t;

typedef enum {
    WS_WIFI_EV_INIT_OK = 0,
    WS_WIFI_EV_STA_START,
    WS_WIFI_EV_GOT_IP,
    WS_WIFI_EV_DISCONNECTED,
    WS_WIFI_EV_BACKOFF_TIMER,
    WS_WIFI_EV_SLEEP_TIMER,
    WS_WIFI_EV_WAKE_OK,
    WS_WIFI_EV_WAKE_FAIL,
    WS_WIFI_EV_USER_SCAN,
    WS_WIFI_EV_SCAN_DONE,
    WS_WIFI_EV_MANUAL_RECONNECT,
} ws_wifi_event_t;

// Action flags returned by ws_wifi_fsm_handle()
enum {
    WS_WIFI_ACT_NONE                    = 0,
    WS_WIFI_ACT_CONNECT                 = (1u << 0),
    WS_WIFI_ACT_STOP_RADIO              = (1u << 1),
    WS_WIFI_ACT_START_RADIO             = (1u << 2),
    WS_WIFI_ACT_ARM_BACKOFF             = (1u << 3),
    WS_WIFI_ACT_CANCEL_BACKOFF          = (1u << 4),
    WS_WIFI_ACT_ARM_WAKE_6H             = (1u << 5),
    WS_WIFI_ACT_ARM_WAKE_RETRY_30S      = (1u << 6),
    WS_WIFI_ACT_CANCEL_WAKE             = (1u << 7),
    WS_WIFI_ACT_SPAWN_MANUAL_SCAN       = (1u << 8),
    WS_WIFI_ACT_SPAWN_ROAM_SCAN         = (1u << 9),
    WS_WIFI_ACT_RESTART_SNTP            = (1u << 10),
    WS_WIFI_ACT_APPLY_NEW_CREDS_CONNECT = (1u << 11),
};

typedef struct {
    bool is_no_ap_found;
    bool has_known_aps;
    bool has_ssid;
    bool ext_power;
    bool matched_new_ap;
    bool still_connected;
    bool wake_start_ok;
} ws_wifi_ev_params_t;

typedef struct {
    uint32_t actions;
    uint32_t backoff_ms;
} ws_wifi_step_result_t;

typedef struct {
    ws_wifi_state_t state;
    uint8_t         fail_count;
    uint8_t         backoff_step; // indexes [1500, 3000, 6000, 12000, 30000, 60000]
    uint32_t        duplicate_sta_starts_ignored;
    uint32_t        rejected_concurrent_scans;
    uint32_t        late_got_ip_ignored;
} ws_wifi_fsm_t;

static inline void ws_wifi_fsm_init(ws_wifi_fsm_t *fsm) {
    memset(fsm, 0, sizeof(*fsm));
    fsm->state = WS_WIFI_ST_UNINIT;
}

// INV-W2: Single enum makes is_connected() && is_sleeping() structurally impossible.
static inline bool ws_wifi_fsm_is_connected(const ws_wifi_fsm_t *fsm) {
    return fsm && fsm->state == WS_WIFI_ST_CONNECTED;
}

static inline bool ws_wifi_fsm_is_sleeping(const ws_wifi_fsm_t *fsm) {
    return fsm && fsm->state == WS_WIFI_ST_STOPPED_SLEEP;
}

static inline bool ws_wifi_fsm_is_scanning(const ws_wifi_fsm_t *fsm) {
    return fsm && (fsm->state == WS_WIFI_ST_SCANNING_MANUAL ||
                   fsm->state == WS_WIFI_ST_SCANNING_ROAM);
}

// INV-W5: Exponential backoff schedule capped at 60 s
static inline uint32_t ws_wifi_fsm_next_backoff_ms(ws_wifi_fsm_t *fsm) {
    static const uint32_t k_schedule[6] = { 1500, 3000, 6000, 12000, 30000, 60000 };
    uint8_t idx = (fsm->backoff_step < 6) ? fsm->backoff_step : 5;
    uint32_t delay = k_schedule[idx];
    if (fsm->backoff_step < 5) fsm->backoff_step++;
    return delay;
}

static inline ws_wifi_step_result_t ws_wifi_fsm_handle(ws_wifi_fsm_t *fsm,
                                                       ws_wifi_event_t ev,
                                                       const ws_wifi_ev_params_t *p_in) {
    ws_wifi_step_result_t out = { WS_WIFI_ACT_NONE, 0 };
    ws_wifi_ev_params_t p = { false, false, false, false, false, false, false };
    if (p_in) p = *p_in;
    if (!fsm) return out;

    switch (ev) {
        case WS_WIFI_EV_INIT_OK:
            if (fsm->state == WS_WIFI_ST_UNINIT) {
                fsm->state        = WS_WIFI_ST_STARTING;
                fsm->fail_count   = 0;
                fsm->backoff_step = 0;
                out.actions |= WS_WIFI_ACT_START_RADIO;
            }
            break;

        case WS_WIFI_EV_STA_START:
            // INV-W4: Only issue esp_wifi_connect() on transition STARTING -> CONNECTING.
            if (fsm->state == WS_WIFI_ST_STARTING) {
                if (p.has_ssid) {
                    fsm->state = WS_WIFI_ST_CONNECTING;
                    out.actions |= WS_WIFI_ACT_CONNECT;
                } else {
                    fsm->state = WS_WIFI_ST_BACKOFF;
                }
            } else if (fsm->state == WS_WIFI_ST_CONNECTING) {
                fsm->duplicate_sta_starts_ignored++;
            }
            break;

        case WS_WIFI_EV_GOT_IP:
            // INV-W2: Ignore late GOT_IP if radio has already entered STOPPED_SLEEP!
            if (fsm->state == WS_WIFI_ST_STOPPED_SLEEP || fsm->state == WS_WIFI_ST_UNINIT) {
                fsm->late_got_ip_ignored++;
                break;
            }
            fsm->state        = WS_WIFI_ST_CONNECTED;
            fsm->fail_count   = 0;
            fsm->backoff_step = 0;
            out.actions |= WS_WIFI_ACT_CANCEL_BACKOFF | WS_WIFI_ACT_RESTART_SNTP;
            break;

        case WS_WIFI_EV_DISCONNECTED:
            // Ignore disconnects while sleeping, uninit, or actively scanning
            if (fsm->state == WS_WIFI_ST_STOPPED_SLEEP ||
                fsm->state == WS_WIFI_ST_UNINIT ||
                ws_wifi_fsm_is_scanning(fsm)) {
                break;
            }
            fsm->fail_count++;
            if ((p.is_no_ap_found || fsm->fail_count >= 2) && p.has_known_aps) {
                // INV-W1: Atomically claim SCANNING_ROAM before spawning roam task!
                fsm->fail_count = 0;
                fsm->state      = WS_WIFI_ST_SCANNING_ROAM;
                out.actions |= WS_WIFI_ACT_CANCEL_BACKOFF | WS_WIFI_ACT_SPAWN_ROAM_SCAN;
            } else if (p.has_ssid) {
                // INV-W5: Exponential backoff instead of fixed 1.5s/2s battery drain loop
                fsm->state     = WS_WIFI_ST_BACKOFF;
                out.backoff_ms = ws_wifi_fsm_next_backoff_ms(fsm);
                out.actions   |= WS_WIFI_ACT_ARM_BACKOFF;
            } else {
                fsm->state = WS_WIFI_ST_BACKOFF;
            }
            break;

        case WS_WIFI_EV_BACKOFF_TIMER:
            if (fsm->state == WS_WIFI_ST_BACKOFF && p.has_ssid) {
                fsm->state = WS_WIFI_ST_CONNECTING;
                out.actions |= WS_WIFI_ACT_CONNECT;
            }
            break;

        case WS_WIFI_EV_SLEEP_TIMER:
            // Only sleep when on battery and not scanning or uninit
            if (p.ext_power || fsm->state == WS_WIFI_ST_UNINIT ||
                fsm->state == WS_WIFI_ST_STOPPED_SLEEP || ws_wifi_fsm_is_scanning(fsm)) {
                break;
            }
            // INV-W2: Single atomic transition to STOPPED_SLEEP
            fsm->state = WS_WIFI_ST_STOPPED_SLEEP;
            out.actions |= WS_WIFI_ACT_CANCEL_BACKOFF | WS_WIFI_ACT_STOP_RADIO | WS_WIFI_ACT_ARM_WAKE_6H;
            break;

        case WS_WIFI_EV_WAKE_OK:
            if (fsm->state == WS_WIFI_ST_STOPPED_SLEEP) {
                fsm->state        = WS_WIFI_ST_STARTING;
                fsm->fail_count   = 0;
                fsm->backoff_step = 0;
                out.actions |= WS_WIFI_ACT_CANCEL_WAKE;
            }
            break;

        case WS_WIFI_EV_WAKE_FAIL:
            // INV-W3: Roll back cleanly to STOPPED_SLEEP and arm 30s retry wake timer!
            if (fsm->state == WS_WIFI_ST_STOPPED_SLEEP || fsm->state == WS_WIFI_ST_STARTING) {
                fsm->state = WS_WIFI_ST_STOPPED_SLEEP;
                out.actions |= WS_WIFI_ACT_ARM_WAKE_RETRY_30S;
            }
            break;

        case WS_WIFI_EV_USER_SCAN:
            if (fsm->state == WS_WIFI_ST_UNINIT) break;
            if (ws_wifi_fsm_is_scanning(fsm)) {
                // INV-W1: Reject concurrent scan attempt!
                fsm->rejected_concurrent_scans++;
                break;
            }
            if (fsm->state == WS_WIFI_ST_STOPPED_SLEEP) {
                out.actions |= WS_WIFI_ACT_CANCEL_WAKE | WS_WIFI_ACT_START_RADIO;
            }
            fsm->state = WS_WIFI_ST_SCANNING_MANUAL;
            out.actions |= WS_WIFI_ACT_CANCEL_BACKOFF | WS_WIFI_ACT_SPAWN_MANUAL_SCAN;
            break;

        case WS_WIFI_EV_SCAN_DONE:
            if (!ws_wifi_fsm_is_scanning(fsm)) break;
            if (p.matched_new_ap) {
                fsm->state        = WS_WIFI_ST_CONNECTING;
                fsm->fail_count   = 0;
                fsm->backoff_step = 0;
                out.actions |= WS_WIFI_ACT_APPLY_NEW_CREDS_CONNECT;
            } else if (p.still_connected) {
                fsm->state = WS_WIFI_ST_CONNECTED;
            } else if (p.has_ssid) {
                fsm->state     = WS_WIFI_ST_BACKOFF;
                out.backoff_ms = ws_wifi_fsm_next_backoff_ms(fsm);
                out.actions   |= WS_WIFI_ACT_ARM_BACKOFF;
            } else {
                fsm->state = WS_WIFI_ST_BACKOFF;
            }
            break;

        case WS_WIFI_EV_MANUAL_RECONNECT:
            if (fsm->state == WS_WIFI_ST_UNINIT) break;
            fsm->fail_count   = 0;
            fsm->backoff_step = 0;
            out.actions |= WS_WIFI_ACT_CANCEL_BACKOFF | WS_WIFI_ACT_CANCEL_WAKE;
            if (fsm->state == WS_WIFI_ST_STOPPED_SLEEP) {
                if (p.wake_start_ok) {
                    fsm->state = WS_WIFI_ST_STARTING;
                } else {
                    // INV-W3
                    fsm->state = WS_WIFI_ST_STOPPED_SLEEP;
                    out.actions |= WS_WIFI_ACT_ARM_WAKE_RETRY_30S;
                }
            } else if (p.has_ssid) {
                fsm->state = WS_WIFI_ST_CONNECTING;
                out.actions |= WS_WIFI_ACT_APPLY_NEW_CREDS_CONNECT;
            } else {
                fsm->state = WS_WIFI_ST_BACKOFF;
            }
            break;
    }

    return out;
}

#ifdef __cplusplus
}
#endif
