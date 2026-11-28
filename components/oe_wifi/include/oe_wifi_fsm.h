// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

// Explicit Wi-Fi Station, Sleep, Manual Scan & Auto-Roam State Machine (SM-1)
typedef enum {
    OE_WIFI_ST_UNINIT = 0,
    OE_WIFI_ST_STOPPED_SLEEP,
    OE_WIFI_ST_STARTING,
    OE_WIFI_ST_CONNECTING,
    OE_WIFI_ST_CONNECTED,
    OE_WIFI_ST_BACKOFF,
    OE_WIFI_ST_SCANNING_MANUAL,
    OE_WIFI_ST_SCANNING_ROAM,
} oe_wifi_state_t;

typedef enum {
    OE_WIFI_EV_INIT_OK = 0,
    OE_WIFI_EV_STA_START,
    OE_WIFI_EV_GOT_IP,
    OE_WIFI_EV_DISCONNECTED,
    OE_WIFI_EV_BACKOFF_TIMER,
    OE_WIFI_EV_SLEEP_TIMER,
    OE_WIFI_EV_WAKE_OK,
    OE_WIFI_EV_WAKE_FAIL,
    OE_WIFI_EV_USER_SCAN,
    OE_WIFI_EV_SCAN_DONE,
    OE_WIFI_EV_MANUAL_RECONNECT,
    OE_WIFI_EV_WAKE_BEGIN,
    OE_WIFI_EV_USER_DISCONNECT,
    OE_WIFI_EV_FORCE_SLEEP,
} oe_wifi_event_t;

// Action flags returned by oe_wifi_fsm_handle()
enum {
    OE_WIFI_ACT_NONE                    = 0,
    OE_WIFI_ACT_CONNECT                 = (1u << 0),
    OE_WIFI_ACT_STOP_RADIO              = (1u << 1),
    OE_WIFI_ACT_START_RADIO             = (1u << 2),
    OE_WIFI_ACT_ARM_BACKOFF             = (1u << 3),
    OE_WIFI_ACT_CANCEL_BACKOFF          = (1u << 4),
    OE_WIFI_ACT_ARM_WAKE_6H             = (1u << 5),
    OE_WIFI_ACT_ARM_WAKE_RETRY_30S      = (1u << 6),
    OE_WIFI_ACT_CANCEL_WAKE             = (1u << 7),
    OE_WIFI_ACT_SPAWN_MANUAL_SCAN       = (1u << 8),
    OE_WIFI_ACT_SPAWN_ROAM_SCAN         = (1u << 9),
    OE_WIFI_ACT_RESTART_SNTP            = (1u << 10),
    OE_WIFI_ACT_APPLY_NEW_CREDS_CONNECT = (1u << 11),
    OE_WIFI_ACT_DISCONNECT              = (1u << 12),
};

typedef struct {
    bool is_no_ap_found;
    bool has_known_aps;
    bool has_ssid;
    bool ext_power;
    bool matched_new_ap;
    bool still_connected;
    bool wake_start_ok;
    bool keep_radio_on;
} oe_wifi_ev_params_t;

typedef struct {
    uint32_t actions;
    uint32_t backoff_ms;
} oe_wifi_step_result_t;

typedef struct {
    oe_wifi_state_t state;
    uint8_t         fail_count;
    uint8_t         backoff_step; // indexes [1500, 3000, 6000, 12000, 30000, 60000]
    bool            pending_reconnect;
    bool            was_sleeping_before_scan;
    bool            manual_disconnected;
    uint32_t        duplicate_sta_starts_ignored;
    uint32_t        rejected_concurrent_scans;
    uint32_t        late_got_ip_ignored;
} oe_wifi_fsm_t;

static inline void oe_wifi_fsm_init(oe_wifi_fsm_t *fsm) {
    memset(fsm, 0, sizeof(*fsm));
    fsm->state = OE_WIFI_ST_UNINIT;
}

// INV-W2: Single enum makes is_connected() && is_sleeping() structurally impossible.
static inline bool oe_wifi_fsm_is_connected(const oe_wifi_fsm_t *fsm) {
    return fsm && fsm->state == OE_WIFI_ST_CONNECTED;
}

static inline bool oe_wifi_fsm_is_sleeping(const oe_wifi_fsm_t *fsm) {
    return fsm && fsm->state == OE_WIFI_ST_STOPPED_SLEEP;
}

static inline bool oe_wifi_fsm_is_scanning(const oe_wifi_fsm_t *fsm) {
    return fsm && (fsm->state == OE_WIFI_ST_SCANNING_MANUAL ||
                   fsm->state == OE_WIFI_ST_SCANNING_ROAM);
}

// Wi-Fi modem power-save selector
typedef enum {
    OE_WIFI_PS_NONE      = 0, // Lowest latency (disallowed when BLE/Wi-Fi SW coex is enabled)
    OE_WIFI_PS_MIN_MODEM = 1, // Balanced DTIM modem sleep (required for Wi-Fi+BLE coex)
    OE_WIFI_PS_MAX_MODEM = 2, // Deepest modem sleep between beacons
} oe_wifi_ps_mode_t;

// Pure SoftAP parameter validator (SSID 1..32, pass 0 or 8..64, channel 1..13).
static inline bool oe_wifi_validate_softap(const char *ssid, const char *pass, uint8_t ch) {
    if (!ssid || ssid[0] == '\0') return false;
    size_t slen = strlen(ssid);
    if (slen > 32u) return false;
    if (pass && pass[0] != '\0') {
        size_t plen = strlen(pass);
        if (plen < 8u || plen > 64u) return false;
    }
    if (ch < 1u || ch > 13u) return false;
    return true;
}

// Pure ESP-NOW v1 payload bounds validator (1..250 bytes).
static inline bool oe_wifi_espnow_payload_ok(size_t len) {
    return len >= 1u && len <= 250u;
}

// INV-W5: Exponential backoff schedule capped at 60 s
static inline uint32_t oe_wifi_fsm_next_backoff_ms(oe_wifi_fsm_t *fsm) {
    static const uint32_t k_schedule[6] = { 1500, 3000, 6000, 12000, 30000, 60000 };
    uint8_t idx = (fsm->backoff_step < 6) ? fsm->backoff_step : 5;
    uint32_t delay = k_schedule[idx];
    if (fsm->backoff_step < 5) fsm->backoff_step++;
    return delay;
}

static inline oe_wifi_step_result_t oe_wifi_fsm_handle(oe_wifi_fsm_t *fsm,
                                                       oe_wifi_event_t ev,
                                                       const oe_wifi_ev_params_t *p_in) {
    oe_wifi_step_result_t out;
    oe_wifi_ev_params_t p;
    memset(&out, 0, sizeof(out));
    memset(&p, 0, sizeof(p));
    if (p_in) p = *p_in;
    if (!fsm) return out;

    switch (ev) {
        case OE_WIFI_EV_INIT_OK:
            if (fsm->state == OE_WIFI_ST_UNINIT) {
                fsm->state                    = OE_WIFI_ST_STARTING;
                fsm->fail_count               = 0;
                fsm->backoff_step             = 0;
                fsm->pending_reconnect        = false;
                fsm->was_sleeping_before_scan = false;
                fsm->manual_disconnected      = false;
                out.actions |= OE_WIFI_ACT_START_RADIO;
            }
            break;

        case OE_WIFI_EV_STA_START:
            // INV-W4: Only issue esp_wifi_connect() on transition STARTING -> CONNECTING.
            if (fsm->state == OE_WIFI_ST_STARTING) {
                if (p.has_ssid && !fsm->manual_disconnected) {
                    fsm->state = OE_WIFI_ST_CONNECTING;
                    out.actions |= OE_WIFI_ACT_CONNECT;
                } else {
                    fsm->state = OE_WIFI_ST_BACKOFF;
                }
            } else if (fsm->state == OE_WIFI_ST_CONNECTING) {
                fsm->duplicate_sta_starts_ignored++;
            }
            break;

        case OE_WIFI_EV_GOT_IP:
            // INV-W2: Ignore late GOT_IP if radio has already entered STOPPED_SLEEP!
            if (fsm->state == OE_WIFI_ST_STOPPED_SLEEP || fsm->state == OE_WIFI_ST_UNINIT) {
                fsm->late_got_ip_ignored++;
                break;
            }
            fsm->state               = OE_WIFI_ST_CONNECTED;
            fsm->fail_count          = 0;
            fsm->backoff_step        = 0;
            fsm->manual_disconnected = false;
            out.actions |= OE_WIFI_ACT_CANCEL_BACKOFF | OE_WIFI_ACT_RESTART_SNTP;
            break;

        case OE_WIFI_EV_DISCONNECTED:
            // Ignore disconnects while sleeping, uninit, or actively scanning
            if (fsm->state == OE_WIFI_ST_STOPPED_SLEEP ||
                fsm->state == OE_WIFI_ST_UNINIT ||
                oe_wifi_fsm_is_scanning(fsm)) {
                break;
            }
            if (fsm->manual_disconnected) {
                fsm->state = OE_WIFI_ST_BACKOFF;
                out.actions |= OE_WIFI_ACT_CANCEL_BACKOFF;
                break;
            }
            fsm->fail_count++;
            if ((p.is_no_ap_found || fsm->fail_count >= 2) && p.has_known_aps) {
                // INV-W1: Atomically claim SCANNING_ROAM before spawning roam task!
                fsm->fail_count               = 0;
                fsm->was_sleeping_before_scan = false;
                fsm->pending_reconnect        = false;
                fsm->state                    = OE_WIFI_ST_SCANNING_ROAM;
                out.actions |= OE_WIFI_ACT_CANCEL_BACKOFF | OE_WIFI_ACT_SPAWN_ROAM_SCAN;
            } else if (p.has_ssid) {
                // INV-W5: Exponential backoff instead of fixed 1.5s/2s battery drain loop
                fsm->state     = OE_WIFI_ST_BACKOFF;
                out.backoff_ms = oe_wifi_fsm_next_backoff_ms(fsm);
                out.actions   |= OE_WIFI_ACT_ARM_BACKOFF;
            } else {
                fsm->state = OE_WIFI_ST_BACKOFF;
            }
            break;

        case OE_WIFI_EV_BACKOFF_TIMER:
            if (fsm->state == OE_WIFI_ST_BACKOFF && p.has_ssid && !fsm->manual_disconnected) {
                fsm->state = OE_WIFI_ST_CONNECTING;
                out.actions |= OE_WIFI_ACT_CONNECT;
            }
            break;

        case OE_WIFI_EV_SLEEP_TIMER:
            // Only sleep when on battery and not scanning or uninit
            if (p.ext_power || p.keep_radio_on || fsm->state == OE_WIFI_ST_UNINIT ||
                fsm->state == OE_WIFI_ST_STOPPED_SLEEP || oe_wifi_fsm_is_scanning(fsm)) {
                break;
            }
            // INV-W2: Single atomic transition to STOPPED_SLEEP
            fsm->state = OE_WIFI_ST_STOPPED_SLEEP;
            out.actions |= OE_WIFI_ACT_CANCEL_BACKOFF | OE_WIFI_ACT_STOP_RADIO | OE_WIFI_ACT_ARM_WAKE_6H;
            break;

        case OE_WIFI_EV_FORCE_SLEEP:
            if (fsm->state == OE_WIFI_ST_UNINIT) break;
            fsm->pending_reconnect        = false;
            fsm->was_sleeping_before_scan = false;
            if (fsm->state != OE_WIFI_ST_STOPPED_SLEEP) {
                fsm->state = OE_WIFI_ST_STOPPED_SLEEP;
                out.actions |= OE_WIFI_ACT_CANCEL_BACKOFF | OE_WIFI_ACT_CANCEL_WAKE | OE_WIFI_ACT_STOP_RADIO;
            } else {
                out.actions |= OE_WIFI_ACT_CANCEL_BACKOFF | OE_WIFI_ACT_CANCEL_WAKE;
            }
            break;

        case OE_WIFI_EV_WAKE_BEGIN:
            if (fsm->state == OE_WIFI_ST_STOPPED_SLEEP) {
                fsm->state               = OE_WIFI_ST_STARTING;
                fsm->fail_count          = 0;
                fsm->backoff_step        = 0;
                fsm->manual_disconnected = false;
                out.actions |= OE_WIFI_ACT_CANCEL_WAKE;
            }
            break;

        case OE_WIFI_EV_WAKE_OK:
            fsm->manual_disconnected = false;
            if (fsm->state == OE_WIFI_ST_STOPPED_SLEEP) {
                fsm->state        = OE_WIFI_ST_STARTING;
                fsm->fail_count   = 0;
                fsm->backoff_step = 0;
                out.actions |= OE_WIFI_ACT_CANCEL_WAKE;
            }
            break;

        case OE_WIFI_EV_WAKE_FAIL:
            // INV-W3: Roll back cleanly to STOPPED_SLEEP and arm 30s retry wake timer!
            if (fsm->state == OE_WIFI_ST_STOPPED_SLEEP || fsm->state == OE_WIFI_ST_STARTING) {
                fsm->state = OE_WIFI_ST_STOPPED_SLEEP;
                out.actions |= OE_WIFI_ACT_ARM_WAKE_RETRY_30S;
            }
            break;

        case OE_WIFI_EV_USER_SCAN:
            if (fsm->state == OE_WIFI_ST_UNINIT) break;
            if (oe_wifi_fsm_is_scanning(fsm)) {
                // INV-W1: Reject concurrent scan attempt!
                fsm->rejected_concurrent_scans++;
                break;
            }
            fsm->was_sleeping_before_scan = (fsm->state == OE_WIFI_ST_STOPPED_SLEEP);
            fsm->pending_reconnect        = false;
            if (fsm->state == OE_WIFI_ST_STOPPED_SLEEP) {
                out.actions |= OE_WIFI_ACT_CANCEL_WAKE | OE_WIFI_ACT_START_RADIO;
            }
            fsm->state = OE_WIFI_ST_SCANNING_MANUAL;
            out.actions |= OE_WIFI_ACT_CANCEL_BACKOFF | OE_WIFI_ACT_SPAWN_MANUAL_SCAN;
            break;

        case OE_WIFI_EV_SCAN_DONE: {
            if (!oe_wifi_fsm_is_scanning(fsm)) break;
            bool return_to_sleep = fsm->was_sleeping_before_scan;
            bool reconnect_now   = fsm->pending_reconnect;
            fsm->was_sleeping_before_scan = false;
            fsm->pending_reconnect        = false;
            if (reconnect_now) {
                if (p.has_ssid) {
                    fsm->state               = OE_WIFI_ST_CONNECTING;
                    fsm->fail_count          = 0;
                    fsm->backoff_step        = 0;
                    fsm->manual_disconnected = false;
                    out.actions |= OE_WIFI_ACT_APPLY_NEW_CREDS_CONNECT;
                } else {
                    fsm->state = OE_WIFI_ST_BACKOFF;
                }
            } else if (p.matched_new_ap) {
                fsm->state        = OE_WIFI_ST_CONNECTING;
                fsm->fail_count   = 0;
                fsm->backoff_step = 0;
                out.actions |= OE_WIFI_ACT_APPLY_NEW_CREDS_CONNECT;
            } else if (p.still_connected) {
                fsm->state = OE_WIFI_ST_CONNECTED;
            } else if (return_to_sleep && !p.has_ssid && !p.keep_radio_on) {
                fsm->state = OE_WIFI_ST_STOPPED_SLEEP;
                out.actions |= OE_WIFI_ACT_STOP_RADIO | OE_WIFI_ACT_ARM_WAKE_6H;
            } else if (p.has_ssid && !fsm->manual_disconnected) {
                fsm->state     = OE_WIFI_ST_BACKOFF;
                out.backoff_ms = oe_wifi_fsm_next_backoff_ms(fsm);
                out.actions   |= OE_WIFI_ACT_ARM_BACKOFF;
            } else {
                fsm->state = OE_WIFI_ST_BACKOFF;
            }
            break;
        }

        case OE_WIFI_EV_MANUAL_RECONNECT:
            if (fsm->state == OE_WIFI_ST_UNINIT) break;
            fsm->fail_count          = 0;
            fsm->backoff_step        = 0;
            fsm->manual_disconnected = false;
            out.actions |= OE_WIFI_ACT_CANCEL_BACKOFF | OE_WIFI_ACT_CANCEL_WAKE;
            if (oe_wifi_fsm_is_scanning(fsm)) {
                fsm->pending_reconnect        = true;
                fsm->was_sleeping_before_scan = false;
            } else if (fsm->state == OE_WIFI_ST_STOPPED_SLEEP) {
                if (p.wake_start_ok) {
                    fsm->state = OE_WIFI_ST_STARTING;
                } else {
                    // INV-W3
                    fsm->state = OE_WIFI_ST_STOPPED_SLEEP;
                    out.actions |= OE_WIFI_ACT_ARM_WAKE_RETRY_30S;
                }
            } else if (fsm->state == OE_WIFI_ST_STARTING) {
                // Radio is currently starting; STA_START will connect with latest credentials
            } else if (p.has_ssid) {
                fsm->state = OE_WIFI_ST_CONNECTING;
                out.actions |= OE_WIFI_ACT_APPLY_NEW_CREDS_CONNECT;
            } else {
                fsm->state = OE_WIFI_ST_BACKOFF;
            }
            break;

        case OE_WIFI_EV_USER_DISCONNECT:
            if (fsm->state == OE_WIFI_ST_UNINIT) break;
            fsm->manual_disconnected = true;
            fsm->pending_reconnect   = false;
            fsm->fail_count          = 0;
            fsm->backoff_step        = 0;
            out.actions |= OE_WIFI_ACT_CANCEL_BACKOFF;
            if (fsm->state == OE_WIFI_ST_CONNECTED || fsm->state == OE_WIFI_ST_CONNECTING) {
                fsm->state = OE_WIFI_ST_BACKOFF;
                out.actions |= OE_WIFI_ACT_DISCONNECT;
            } else if (fsm->state == OE_WIFI_ST_BACKOFF) {
                fsm->state = OE_WIFI_ST_BACKOFF;
            }
            break;
    }

    return out;
}

#ifdef __cplusplus
}
#endif
