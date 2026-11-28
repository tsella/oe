// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#pragma once

// Header-only pure C/C++20 BLE 5.0 LE State Machine for Optimi Embedded (oe_ble).
// Zero ESP-IDF dependencies — compiles standalone in host unit tests with -Wall -Wextra -Werror.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OE_BLE_MTU_MIN                 23u
#define OE_BLE_MTU_MAX                 517u
#define OE_BLE_ATT_OVERHEAD            3u
#define OE_BLE_CONN_HANDLE_NONE        0xFFFFu
#define OE_BLE_CONGESTION_RETRY_MIN_US 20000ULL

typedef enum {
    OE_BLE_ST_UNINIT = 0,
    OE_BLE_ST_IDLE,
    OE_BLE_ST_ADVERTISING,
    OE_BLE_ST_CONNECTED,
    OE_BLE_ST_SCANNING,
    OE_BLE_ST_SLEEPING,
    OE_BLE_ST_FAULT,
} oe_ble_state_t;

typedef enum {
    OE_BLE_PWR_PERF = 0,     // Conn 15-30 ms, latency 0, adv 40 ms
    OE_BLE_PWR_BALANCED = 1, // Conn 45-90 ms, latency 2, adv 150 ms
    OE_BLE_PWR_SAVER = 2,    // Conn 120-240 ms, latency 4, adv 500 ms
} oe_ble_pwr_profile_t;

typedef enum {
    OE_BLE_EV_INIT_OK = 0,
    OE_BLE_EV_DEINIT,
    OE_BLE_EV_START_ADV,
    OE_BLE_EV_STOP_ADV,
    OE_BLE_EV_START_SCAN,
    OE_BLE_EV_STOP_SCAN,
    OE_BLE_EV_SCAN_COMPLETE,
    OE_BLE_EV_CONNECTED,
    OE_BLE_EV_DISCONNECTED,
    OE_BLE_EV_MTU_UPDATED,
    OE_BLE_EV_SET_PROFILE,
    OE_BLE_EV_SLEEP_ENTER,
    OE_BLE_EV_SLEEP_EXIT,
    OE_BLE_EV_FAULT,
    OE_BLE_EV_RECOVER,
} oe_ble_event_t;

// Action bitmask returned by oe_ble_fsm_handle().
enum {
    OE_BLE_ACT_NONE              = 0u,
    OE_BLE_ACT_START_ADV         = (1u << 0),
    OE_BLE_ACT_STOP_ADV          = (1u << 1),
    OE_BLE_ACT_RESTART_ADV       = (1u << 2),
    OE_BLE_ACT_START_SCAN        = (1u << 3),
    OE_BLE_ACT_STOP_SCAN         = (1u << 4),
    OE_BLE_ACT_DISCONNECT        = (1u << 5),
    OE_BLE_ACT_APPLY_CONN_PARAMS = (1u << 6),
};

// Link & advertising parameters in both milliseconds and BLE spec units
// (conn interval: 1.25 ms/unit, adv interval: 0.625 ms/unit, supervision timeout: 10 ms/unit).
typedef struct {
    uint16_t conn_itvl_min_ms;
    uint16_t conn_itvl_max_ms;
    uint16_t conn_itvl_min_units;
    uint16_t conn_itvl_max_units;
    uint16_t conn_latency;
    uint16_t supervision_timeout_ms;
    uint16_t supervision_timeout_units;
    uint16_t adv_itvl_ms;
    uint16_t adv_itvl_units;
    uint32_t min_notify_interval_us;
} oe_ble_link_params_t;

typedef struct {
    uint16_t             conn_handle;
    uint16_t             mtu;
    oe_ble_pwr_profile_t profile;
} oe_ble_ev_params_t;

typedef struct {
    uint32_t actions;
    bool     transitioned;
} oe_ble_step_result_t;

typedef struct {
    oe_ble_state_t       state;
    oe_ble_state_t       pre_sleep_state;
    oe_ble_pwr_profile_t profile;
    oe_ble_link_params_t link_params;
    uint16_t             conn_handle;
    uint16_t             mtu;
    bool                 auto_readvertise;
    bool                 notify_subscribed;
    bool                 has_notified;
    bool                 tx_congested;
    uint64_t             last_notify_us;
    uint32_t             min_notify_interval_us;
    uint32_t             tx_count;
    uint32_t             rx_count;
    uint32_t             drop_count;
    uint64_t             tx_bytes;
    uint64_t             rx_bytes;
    uint32_t             connect_count;
    uint32_t             disconnect_count;
    uint32_t             fault_count;
    uint32_t             invalid_transitions;
} oe_ble_fsm_t;

static inline uint16_t oe_ble_fsm_clamp_mtu(uint16_t mtu) {
    if (mtu < OE_BLE_MTU_MIN) return OE_BLE_MTU_MIN;
    if (mtu > OE_BLE_MTU_MAX) return OE_BLE_MTU_MAX;
    return mtu;
}

static inline oe_ble_link_params_t oe_ble_fsm_params_for_profile(oe_ble_pwr_profile_t profile) {
    oe_ble_link_params_t p;
    switch (profile) {
        case OE_BLE_PWR_PERF:
            p.conn_itvl_min_ms          = 15u;
            p.conn_itvl_max_ms          = 30u;
            p.conn_itvl_min_units       = 12u;   // 15 / 1.25
            p.conn_itvl_max_units       = 24u;   // 30 / 1.25
            p.conn_latency              = 0u;
            p.supervision_timeout_ms    = 4000u;
            p.supervision_timeout_units = 400u;  // 4000 / 10
            p.adv_itvl_ms               = 40u;
            p.adv_itvl_units            = 64u;   // 40 / 0.625
            p.min_notify_interval_us    = 10000u; // 100 Hz max
            break;

        case OE_BLE_PWR_SAVER:
            p.conn_itvl_min_ms          = 120u;
            p.conn_itvl_max_ms          = 240u;
            p.conn_itvl_min_units       = 96u;   // 120 / 1.25
            p.conn_itvl_max_units       = 192u;  // 240 / 1.25
            p.conn_latency              = 4u;
            p.supervision_timeout_ms    = 6000u;
            p.supervision_timeout_units = 600u;  // 6000 / 10
            p.adv_itvl_ms               = 500u;
            p.adv_itvl_units            = 800u;  // 500 / 0.625
            p.min_notify_interval_us    = 100000u; // 10 Hz max
            break;

        case OE_BLE_PWR_BALANCED:
        default:
            p.conn_itvl_min_ms          = 45u;
            p.conn_itvl_max_ms          = 90u;
            p.conn_itvl_min_units       = 36u;   // 45 / 1.25
            p.conn_itvl_max_units       = 72u;   // 90 / 1.25
            p.conn_latency              = 2u;
            p.supervision_timeout_ms    = 4000u;
            p.supervision_timeout_units = 400u;  // 4000 / 10
            p.adv_itvl_ms               = 150u;
            p.adv_itvl_units            = 240u;  // 150 / 0.625
            p.min_notify_interval_us    = 33333u; // ~30 Hz max
            break;
    }
    return p;
}

static inline void oe_ble_fsm_init(oe_ble_fsm_t *fsm,
                                   oe_ble_pwr_profile_t profile,
                                   bool auto_readvertise) {
    if (!fsm) return;
    memset(fsm, 0, sizeof(*fsm));
    fsm->state                  = OE_BLE_ST_UNINIT;
    fsm->pre_sleep_state        = OE_BLE_ST_IDLE;
    fsm->profile                = profile;
    fsm->link_params            = oe_ble_fsm_params_for_profile(profile);
    fsm->conn_handle            = OE_BLE_CONN_HANDLE_NONE;
    fsm->mtu                    = OE_BLE_MTU_MIN;
    fsm->auto_readvertise       = auto_readvertise;
    fsm->min_notify_interval_us = fsm->link_params.min_notify_interval_us;
}

static inline const char *oe_ble_fsm_state_str(oe_ble_state_t st) {
    switch (st) {
        case OE_BLE_ST_UNINIT:      return "UNINIT";
        case OE_BLE_ST_IDLE:        return "IDLE";
        case OE_BLE_ST_ADVERTISING: return "ADVERTISING";
        case OE_BLE_ST_CONNECTED:   return "CONNECTED";
        case OE_BLE_ST_SCANNING:    return "SCANNING";
        case OE_BLE_ST_SLEEPING:    return "SLEEPING";
        case OE_BLE_ST_FAULT:       return "FAULT";
    }
    return "UNKNOWN";
}

static inline bool oe_ble_fsm_is_connected(const oe_ble_fsm_t *fsm) {
    return fsm && fsm->state == OE_BLE_ST_CONNECTED;
}

static inline bool oe_ble_fsm_is_advertising(const oe_ble_fsm_t *fsm) {
    return fsm && fsm->state == OE_BLE_ST_ADVERTISING;
}

static inline bool oe_ble_fsm_is_scanning(const oe_ble_fsm_t *fsm) {
    return fsm && fsm->state == OE_BLE_ST_SCANNING;
}

static inline bool oe_ble_fsm_is_sleeping(const oe_ble_fsm_t *fsm) {
    return fsm && fsm->state == OE_BLE_ST_SLEEPING;
}

static inline uint16_t oe_ble_fsm_max_payload(const oe_ble_fsm_t *fsm) {
    if (!fsm || fsm->mtu <= OE_BLE_ATT_OVERHEAD) return 0u;
    return (uint16_t)(fsm->mtu - OE_BLE_ATT_OVERHEAD);
}

static inline void oe_ble_fsm_set_notify_subscribed(oe_ble_fsm_t *fsm, bool subscribed) {
    if (!fsm) return;
    fsm->notify_subscribed = subscribed;
    if (!subscribed) {
        fsm->tx_congested = false;
    }
}

static inline void oe_ble_fsm_set_congested(oe_ble_fsm_t *fsm, bool congested) {
    if (!fsm) return;
    fsm->tx_congested = congested;
}

// Rate-limiting & self-healing backpressure gate for GATT notifications.
// Note: NimBLE only emits BLE_GAP_EVENT_NOTIFY_TX when ble_gatts_notify_custom() succeeds,
// so tx_congested set on ENOMEM must self-heal after max(min_notify_interval_us, 20 ms).
static inline bool oe_ble_fsm_can_notify(const oe_ble_fsm_t *fsm, uint64_t now_us) {
    if (!fsm) return false;
    if (fsm->state != OE_BLE_ST_CONNECTED) return false;
    if (!fsm->notify_subscribed) return false;
    if (fsm->tx_congested) {
        if (!fsm->has_notified || now_us < fsm->last_notify_us) return false;
        uint64_t retry_us = (uint64_t)fsm->min_notify_interval_us;
        if (retry_us < OE_BLE_CONGESTION_RETRY_MIN_US) {
            retry_us = OE_BLE_CONGESTION_RETRY_MIN_US;
        }
        if ((now_us - fsm->last_notify_us) < retry_us) {
            return false;
        }
    }
    if (fsm->has_notified) {
        if (now_us < fsm->last_notify_us) return false;
        if ((now_us - fsm->last_notify_us) < (uint64_t)fsm->min_notify_interval_us) {
            return false;
        }
    }
    return true;
}

static inline void oe_ble_fsm_record_tx(oe_ble_fsm_t *fsm,
                                        uint64_t now_us,
                                        size_t bytes,
                                        bool ok) {
    if (!fsm) return;
    if (ok) {
        fsm->tx_count++;
        fsm->tx_bytes      += (uint64_t)bytes;
        fsm->last_notify_us = now_us;
        fsm->has_notified   = true;
    } else {
        fsm->drop_count++;
        if (!fsm->has_notified && fsm->tx_congested) {
            fsm->last_notify_us = now_us;
            fsm->has_notified   = true;
        }
    }
}

static inline void oe_ble_fsm_record_drop(oe_ble_fsm_t *fsm) {
    if (!fsm) return;
    fsm->drop_count++;
}

static inline void oe_ble_fsm_record_rx(oe_ble_fsm_t *fsm, size_t bytes) {
    if (!fsm) return;
    fsm->rx_count++;
    fsm->rx_bytes += (uint64_t)bytes;
}

static inline void oe_ble_fsm_clear_link(oe_ble_fsm_t *fsm) {
    fsm->conn_handle       = OE_BLE_CONN_HANDLE_NONE;
    fsm->mtu               = OE_BLE_MTU_MIN;
    fsm->notify_subscribed = false;
    fsm->has_notified      = false;
    fsm->tx_congested      = false;
}

static inline oe_ble_step_result_t oe_ble_fsm_handle(oe_ble_fsm_t *fsm,
                                                     oe_ble_event_t ev,
                                                     const oe_ble_ev_params_t *p_in) {
    oe_ble_step_result_t out = { OE_BLE_ACT_NONE, false };
    oe_ble_ev_params_t p     = { OE_BLE_CONN_HANDLE_NONE, OE_BLE_MTU_MIN, OE_BLE_PWR_BALANCED };
    if (p_in) p = *p_in;
    if (!fsm) return out;

    const oe_ble_state_t prev = fsm->state;

    switch (ev) {
        case OE_BLE_EV_INIT_OK:
            if (fsm->state == OE_BLE_ST_UNINIT) {
                oe_ble_fsm_clear_link(fsm);
                fsm->state = OE_BLE_ST_IDLE;
            } else {
                fsm->invalid_transitions++;
            }
            break;

        case OE_BLE_EV_DEINIT:
            if (fsm->state == OE_BLE_ST_ADVERTISING) {
                out.actions |= OE_BLE_ACT_STOP_ADV;
            } else if (fsm->state == OE_BLE_ST_SCANNING) {
                out.actions |= OE_BLE_ACT_STOP_SCAN;
            } else if (fsm->state == OE_BLE_ST_CONNECTED) {
                out.actions |= OE_BLE_ACT_DISCONNECT;
            }
            oe_ble_fsm_clear_link(fsm);
            fsm->state = OE_BLE_ST_UNINIT;
            break;

        case OE_BLE_EV_START_ADV:
            if (fsm->state == OE_BLE_ST_IDLE) {
                fsm->state   = OE_BLE_ST_ADVERTISING;
                out.actions |= OE_BLE_ACT_START_ADV;
            } else if (fsm->state == OE_BLE_ST_ADVERTISING) {
                // Idempotent no-op
            } else {
                fsm->invalid_transitions++;
            }
            break;

        case OE_BLE_EV_STOP_ADV:
            if (fsm->state == OE_BLE_ST_ADVERTISING) {
                fsm->state   = OE_BLE_ST_IDLE;
                out.actions |= OE_BLE_ACT_STOP_ADV;
            } else if (fsm->state == OE_BLE_ST_IDLE) {
                // Idempotent no-op
            } else {
                fsm->invalid_transitions++;
            }
            break;

        case OE_BLE_EV_START_SCAN:
            if (fsm->state == OE_BLE_ST_IDLE) {
                fsm->state   = OE_BLE_ST_SCANNING;
                out.actions |= OE_BLE_ACT_START_SCAN;
            } else if (fsm->state == OE_BLE_ST_ADVERTISING) {
                fsm->state   = OE_BLE_ST_SCANNING;
                out.actions |= OE_BLE_ACT_STOP_ADV | OE_BLE_ACT_START_SCAN;
            } else {
                fsm->invalid_transitions++;
            }
            break;

        case OE_BLE_EV_STOP_SCAN:
            if (fsm->state == OE_BLE_ST_SCANNING) {
                fsm->state   = OE_BLE_ST_IDLE;
                out.actions |= OE_BLE_ACT_STOP_SCAN;
            } else if (fsm->state == OE_BLE_ST_IDLE) {
                // Idempotent no-op
            } else {
                fsm->invalid_transitions++;
            }
            break;

        case OE_BLE_EV_SCAN_COMPLETE:
            if (fsm->state == OE_BLE_ST_SCANNING) {
                fsm->state = OE_BLE_ST_IDLE;
            }
            break;

        case OE_BLE_EV_CONNECTED:
            if (fsm->state == OE_BLE_ST_ADVERTISING ||
                fsm->state == OE_BLE_ST_IDLE ||
                fsm->state == OE_BLE_ST_SCANNING) {
                if (fsm->state == OE_BLE_ST_SCANNING) {
                    out.actions |= OE_BLE_ACT_STOP_SCAN;
                }
                oe_ble_fsm_clear_link(fsm);
                fsm->conn_handle = p.conn_handle;
                fsm->state       = OE_BLE_ST_CONNECTED;
                fsm->connect_count++;
                out.actions |= OE_BLE_ACT_APPLY_CONN_PARAMS;
            } else {
                fsm->invalid_transitions++;
            }
            break;

        case OE_BLE_EV_DISCONNECTED:
            if (fsm->state == OE_BLE_ST_CONNECTED) {
                oe_ble_fsm_clear_link(fsm);
                fsm->disconnect_count++;
                if (fsm->auto_readvertise) {
                    fsm->state   = OE_BLE_ST_ADVERTISING;
                    out.actions |= OE_BLE_ACT_START_ADV;
                } else {
                    fsm->state = OE_BLE_ST_IDLE;
                }
            }
            break;

        case OE_BLE_EV_MTU_UPDATED:
            if (fsm->state == OE_BLE_ST_CONNECTED) {
                fsm->mtu = oe_ble_fsm_clamp_mtu(p.mtu);
            } else {
                fsm->invalid_transitions++;
            }
            break;

        case OE_BLE_EV_SET_PROFILE: {
            fsm->profile                = p.profile;
            fsm->link_params            = oe_ble_fsm_params_for_profile(p.profile);
            fsm->min_notify_interval_us = fsm->link_params.min_notify_interval_us;
            if (fsm->state == OE_BLE_ST_CONNECTED) {
                out.actions |= OE_BLE_ACT_APPLY_CONN_PARAMS;
            } else if (fsm->state == OE_BLE_ST_ADVERTISING) {
                out.actions |= OE_BLE_ACT_RESTART_ADV;
            }
            break;
        }

        case OE_BLE_EV_SLEEP_ENTER:
            if (fsm->state == OE_BLE_ST_UNINIT || fsm->state == OE_BLE_ST_FAULT) {
                fsm->invalid_transitions++;
                break;
            }
            if (fsm->state == OE_BLE_ST_SLEEPING) {
                break;
            }
            fsm->pre_sleep_state = fsm->state;
            if (fsm->state == OE_BLE_ST_ADVERTISING) {
                out.actions |= OE_BLE_ACT_STOP_ADV;
            } else if (fsm->state == OE_BLE_ST_SCANNING) {
                out.actions |= OE_BLE_ACT_STOP_SCAN;
            } else if (fsm->state == OE_BLE_ST_CONNECTED) {
                out.actions |= OE_BLE_ACT_DISCONNECT;
                oe_ble_fsm_clear_link(fsm);
            }
            fsm->state = OE_BLE_ST_SLEEPING;
            break;

        case OE_BLE_EV_SLEEP_EXIT:
            if (fsm->state == OE_BLE_ST_SLEEPING) {
                if (fsm->pre_sleep_state == OE_BLE_ST_ADVERTISING && fsm->auto_readvertise) {
                    fsm->state   = OE_BLE_ST_ADVERTISING;
                    out.actions |= OE_BLE_ACT_START_ADV;
                } else {
                    fsm->state = OE_BLE_ST_IDLE;
                }
            } else {
                fsm->invalid_transitions++;
            }
            break;

        case OE_BLE_EV_FAULT:
            if (fsm->state != OE_BLE_ST_UNINIT) {
                oe_ble_fsm_clear_link(fsm);
                fsm->fault_count++;
                fsm->state = OE_BLE_ST_FAULT;
            }
            break;

        case OE_BLE_EV_RECOVER:
            if (fsm->state == OE_BLE_ST_FAULT) {
                oe_ble_fsm_clear_link(fsm);
                fsm->state = OE_BLE_ST_IDLE;
            } else {
                fsm->invalid_transitions++;
            }
            break;
    }

    out.transitioned = (fsm->state != prev);
    return out;
}

#ifdef __cplusplus
}
#endif
