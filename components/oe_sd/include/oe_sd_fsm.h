// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#pragma once
// MicroSD card lifecycle & fault-tracking FSM.
// Pure portable C/C++20 header (zero ESP-IDF includes) for deterministic host testing.

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OE_SD_DEFAULT_FAULT_THRESHOLD 3u

typedef enum {
    OE_SD_ST_UNINIT = 0,
    OE_SD_ST_UNSUPPORTED, // Board variant has no SD slot (e.g., Waveshare -1.75C)
    OE_SD_ST_UNMOUNTED,
    OE_SD_ST_MOUNTED,
    OE_SD_ST_FAULT,
} oe_sd_state_t;

typedef struct {
    oe_sd_state_t state;
    bool          board_has_sd_slot;
    uint8_t       fault_threshold;
    uint8_t       consecutive_errors;
    uint32_t      total_errors;
    uint32_t      mount_count;
    uint32_t      unmount_count;
    uint32_t      fault_count;
    uint32_t      recovery_count;
    uint32_t      rejected_ops;
    uint64_t      total_kb;
    uint64_t      free_kb;
    uint64_t      read_bytes;
    uint64_t      write_bytes;
    uint32_t      read_ops;
    uint32_t      write_ops;
} oe_sd_fsm_t;

static inline const char *oe_sd_fsm_state_str(oe_sd_state_t st) {
    switch (st) {
        case OE_SD_ST_UNINIT:      return "UNINIT";
        case OE_SD_ST_UNSUPPORTED: return "UNSUPPORTED";
        case OE_SD_ST_UNMOUNTED:   return "UNMOUNTED";
        case OE_SD_ST_MOUNTED:     return "MOUNTED";
        case OE_SD_ST_FAULT:       return "FAULT";
        default:                   return "UNKNOWN";
    }
}

// Initialize FSM with hardware variant capability guard.
// When board_has_sd_slot == false (-1.75C), transitions directly to OE_SD_ST_UNSUPPORTED
// and refuses all mount/IO transitions.
static inline void oe_sd_fsm_init(oe_sd_fsm_t *fsm, bool board_has_sd_slot) {
    if (!fsm) return;
    memset(fsm, 0, sizeof(*fsm));
    fsm->board_has_sd_slot = board_has_sd_slot;
    fsm->fault_threshold   = OE_SD_DEFAULT_FAULT_THRESHOLD;
    fsm->state             = board_has_sd_slot ? OE_SD_ST_UNMOUNTED : OE_SD_ST_UNSUPPORTED;
}

static inline void oe_sd_fsm_set_fault_threshold(oe_sd_fsm_t *fsm, uint8_t threshold) {
    if (!fsm) return;
    fsm->fault_threshold = (threshold == 0u) ? 1u : threshold;
}

static inline bool oe_sd_fsm_is_supported(const oe_sd_fsm_t *fsm) {
    return fsm && fsm->board_has_sd_slot && fsm->state != OE_SD_ST_UNSUPPORTED &&
           fsm->state != OE_SD_ST_UNINIT;
}

static inline bool oe_sd_fsm_is_mounted(const oe_sd_fsm_t *fsm) {
    return fsm && fsm->state == OE_SD_ST_MOUNTED;
}

static inline bool oe_sd_fsm_can_mount(const oe_sd_fsm_t *fsm) {
    return fsm && fsm->board_has_sd_slot && fsm->state == OE_SD_ST_UNMOUNTED;
}

// Record a successful mount. Refused in UNINIT, UNSUPPORTED, or FAULT (must recover first).
static inline bool oe_sd_fsm_on_mount_ok(oe_sd_fsm_t *fsm, uint64_t total_kb, uint64_t free_kb) {
    if (!fsm) return false;
    if (!fsm->board_has_sd_slot || fsm->state == OE_SD_ST_UNSUPPORTED ||
        fsm->state == OE_SD_ST_UNINIT || fsm->state == OE_SD_ST_FAULT) {
        fsm->rejected_ops++;
        return false;
    }
    if (fsm->state == OE_SD_ST_UNMOUNTED) {
        fsm->state = OE_SD_ST_MOUNTED;
        fsm->mount_count++;
    }
    fsm->consecutive_errors = 0;
    fsm->total_kb           = total_kb;
    fsm->free_kb            = free_kb;
    return true;
}

// Record a failed mount attempt. Returns true if the FSM entered OE_SD_ST_FAULT.
static inline bool oe_sd_fsm_on_mount_fail(oe_sd_fsm_t *fsm) {
    if (!fsm) return false;
    if (!fsm->board_has_sd_slot || fsm->state == OE_SD_ST_UNSUPPORTED ||
        fsm->state == OE_SD_ST_UNINIT) {
        fsm->rejected_ops++;
        return false;
    }
    if (fsm->consecutive_errors < 255u) {
        fsm->consecutive_errors++;
    }
    fsm->total_errors++;
    uint8_t thresh = (fsm->fault_threshold == 0u) ? OE_SD_DEFAULT_FAULT_THRESHOLD : fsm->fault_threshold;
    if (fsm->state != OE_SD_ST_FAULT && fsm->consecutive_errors >= thresh) {
        fsm->state    = OE_SD_ST_FAULT;
        fsm->total_kb = 0;
        fsm->free_kb  = 0;
        fsm->fault_count++;
        return true;
    }
    return fsm->state == OE_SD_ST_FAULT;
}

// Record a clean unmount. Only valid from OE_SD_ST_MOUNTED.
static inline bool oe_sd_fsm_on_unmount(oe_sd_fsm_t *fsm) {
    if (!fsm) return false;
    if (fsm->state != OE_SD_ST_MOUNTED) {
        fsm->rejected_ops++;
        return false;
    }
    fsm->state              = OE_SD_ST_UNMOUNTED;
    fsm->consecutive_errors = 0;
    fsm->total_kb           = 0;
    fsm->free_kb            = 0;
    fsm->unmount_count++;
    return true;
}

// Update tracked FATFS capacity while mounted.
static inline bool oe_sd_fsm_update_capacity(oe_sd_fsm_t *fsm, uint64_t total_kb, uint64_t free_kb) {
    if (!fsm || fsm->state != OE_SD_ST_MOUNTED) {
        if (fsm) fsm->rejected_ops++;
        return false;
    }
    fsm->total_kb = total_kb;
    fsm->free_kb  = free_kb;
    return true;
}

// Record a successful read operation while mounted. Resets consecutive error counter.
static inline bool oe_sd_fsm_on_read_ok(oe_sd_fsm_t *fsm, uint64_t bytes) {
    if (!fsm || fsm->state != OE_SD_ST_MOUNTED) {
        if (fsm) fsm->rejected_ops++;
        return false;
    }
    fsm->consecutive_errors = 0;
    fsm->read_bytes        += bytes;
    fsm->read_ops++;
    return true;
}

// Record a successful write operation while mounted. Resets consecutive error counter.
static inline bool oe_sd_fsm_on_write_ok(oe_sd_fsm_t *fsm, uint64_t bytes) {
    if (!fsm || fsm->state != OE_SD_ST_MOUNTED) {
        if (fsm) fsm->rejected_ops++;
        return false;
    }
    fsm->consecutive_errors = 0;
    fsm->write_bytes       += bytes;
    fsm->write_ops++;
    return true;
}

// Record a storage I/O error. Transitions to OE_SD_ST_FAULT once consecutive_errors >= fault_threshold.
// Returns true if the FSM is now in OE_SD_ST_FAULT.
static inline bool oe_sd_fsm_on_io_error(oe_sd_fsm_t *fsm) {
    if (!fsm) return false;
    if (!fsm->board_has_sd_slot || fsm->state == OE_SD_ST_UNSUPPORTED ||
        fsm->state == OE_SD_ST_UNINIT) {
        fsm->rejected_ops++;
        return false;
    }
    if (fsm->consecutive_errors < 255u) {
        fsm->consecutive_errors++;
    }
    fsm->total_errors++;
    uint8_t thresh = (fsm->fault_threshold == 0u) ? OE_SD_DEFAULT_FAULT_THRESHOLD : fsm->fault_threshold;
    if (fsm->state != OE_SD_ST_FAULT && fsm->consecutive_errors >= thresh) {
        fsm->state    = OE_SD_ST_FAULT;
        fsm->total_kb = 0;
        fsm->free_kb  = 0;
        fsm->fault_count++;
        return true;
    }
    return fsm->state == OE_SD_ST_FAULT;
}

// Recover from OE_SD_ST_FAULT back to OE_SD_ST_UNMOUNTED so a fresh mount may be attempted.
static inline bool oe_sd_fsm_recover(oe_sd_fsm_t *fsm) {
    if (!fsm) return false;
    if (!fsm->board_has_sd_slot || fsm->state != OE_SD_ST_FAULT) {
        fsm->rejected_ops++;
        return false;
    }
    fsm->state              = OE_SD_ST_UNMOUNTED;
    fsm->consecutive_errors = 0;
    fsm->total_kb           = 0;
    fsm->free_kb            = 0;
    fsm->recovery_count++;
    return true;
}

#ifdef __cplusplus
}
#endif
