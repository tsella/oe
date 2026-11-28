// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// SM-17: Board Bring-Up Finite State Machine (portable, header-only, host-tested)
//
// Invariants:
//   INV-BD1: No peripheral driver or variant probe may run before RAILS_UP.
//   INV-BD2: Variant is latched exactly once in VARIANT_LATCHED and is immutable thereafter.
//   INV-BD3: oe_board_fsm_init / repeated ready calls are idempotent.
//   INV-BD4: Missing optional hardware clears its capability bit and transitions DEGRADED -> READY.
//   INV-BD5: Missing required hardware transitions to FAILED with a named error code.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    OE_BOARD_ST_UNINIT          = 0,
    OE_BOARD_ST_BUS_UP          = 1,
    OE_BOARD_ST_RAILS_UP        = 2,
    OE_BOARD_ST_VARIANT_LATCHED = 3,
    OE_BOARD_ST_DRIVERS_UP      = 4,
    OE_BOARD_ST_DEGRADED        = 5,
    OE_BOARD_ST_READY           = 6,
    OE_BOARD_ST_FAILED          = 7,
} oe_board_state_t;

typedef enum {
    OE_BOARD_ERR_NONE           = 0,
    OE_BOARD_ERR_ORDER          = 1, // INV-BD1: step called out of order
    OE_BOARD_ERR_BUS            = 2,
    OE_BOARD_ERR_PMIC_REQUIRED  = 3,
    OE_BOARD_ERR_DRIVER_REQ     = 4, // INV-BD5: required driver failed
} oe_board_err_t;

// Board capability bitmask (compile-time & runtime)
enum {
    OE_CAP_TOUCH    = 1u << 0,
    OE_CAP_IMU      = 1u << 1,
    OE_CAP_AUDIO_OUT= 1u << 2,
    OE_CAP_AUDIO_IN = 1u << 3,
    OE_CAP_RTC      = 1u << 4,
    OE_CAP_PMIC     = 1u << 5,
    OE_CAP_WIFI     = 1u << 6,
    OE_CAP_BTN_BOOT = 1u << 7,
    OE_CAP_BTN_PWR  = 1u << 8,
    OE_CAP_ROUND    = 1u << 9,
    OE_CAP_SD       = 1u << 10,
};

typedef struct {
    oe_board_state_t state;
    oe_board_err_t   last_err;
    bool             variant_latched;
    int              variant_idx;
    uint32_t         caps;
    uint32_t         missing_optional;
} oe_board_fsm_t;

static inline void oe_board_fsm_init(oe_board_fsm_t *f, uint32_t initial_caps) {
    f->state            = OE_BOARD_ST_UNINIT;
    f->last_err         = OE_BOARD_ERR_NONE;
    f->variant_latched  = false;
    f->variant_idx      = -1;
    f->caps             = initial_caps;
    f->missing_optional = 0;
}

static inline bool oe_board_fsm_bus_ready(oe_board_fsm_t *f, bool ok) {
    if (f->state == OE_BOARD_ST_READY) return true; // INV-BD3 idempotent
    if (f->state != OE_BOARD_ST_UNINIT) { f->last_err = OE_BOARD_ERR_ORDER; return false; }
    if (!ok) { f->state = OE_BOARD_ST_FAILED; f->last_err = OE_BOARD_ERR_BUS; return false; }
    f->state = OE_BOARD_ST_BUS_UP;
    return true;
}

static inline bool oe_board_fsm_rails_ready(oe_board_fsm_t *f, bool ok, bool pmic_required) {
    if (f->state == OE_BOARD_ST_READY) return true; // INV-BD3
    if (f->state != OE_BOARD_ST_BUS_UP) { f->last_err = OE_BOARD_ERR_ORDER; return false; }
    if (!ok) {
        if (pmic_required) {
            f->state = OE_BOARD_ST_FAILED;
            f->last_err = OE_BOARD_ERR_PMIC_REQUIRED;
            return false;
        }
        f->caps &= ~OE_CAP_PMIC;
        f->missing_optional |= OE_CAP_PMIC;
    }
    f->state = OE_BOARD_ST_RAILS_UP;
    return true;
}

static inline bool oe_board_fsm_latch_variant(oe_board_fsm_t *f, int variant_idx) {
    if (f->state == OE_BOARD_ST_READY) return true; // INV-BD3
    if (f->variant_latched) return true;            // INV-BD2: immutable once latched
    if (f->state != OE_BOARD_ST_RAILS_UP) {         // INV-BD1: never probe before RAILS_UP
        f->last_err = OE_BOARD_ERR_ORDER;
        return false;
    }
    f->variant_idx     = variant_idx;
    f->variant_latched = true;
    f->state           = OE_BOARD_ST_VARIANT_LATCHED;
    return true;
}

static inline bool oe_board_fsm_driver_result(oe_board_fsm_t *f, uint32_t cap_bit, bool ok, bool required) {
    if (f->state != OE_BOARD_ST_VARIANT_LATCHED &&
        f->state != OE_BOARD_ST_DRIVERS_UP &&
        f->state != OE_BOARD_ST_DEGRADED &&
        f->state != OE_BOARD_ST_READY) {
        f->last_err = OE_BOARD_ERR_ORDER;
        return false;
    }
    if (!ok) {
        if (required) { // INV-BD5
            f->state = OE_BOARD_ST_FAILED;
            f->last_err = OE_BOARD_ERR_DRIVER_REQ;
            return false;
        }
        // INV-BD4: optional part missing -> clear cap bit, degrade cleanly
        f->caps &= ~cap_bit;
        f->missing_optional |= cap_bit;
        if (f->state != OE_BOARD_ST_READY) f->state = OE_BOARD_ST_DEGRADED;
        return true;
    }
    if (f->state == OE_BOARD_ST_VARIANT_LATCHED) f->state = OE_BOARD_ST_DRIVERS_UP;
    return true;
}

static inline bool oe_board_fsm_finish(oe_board_fsm_t *f) {
    if (f->state == OE_BOARD_ST_READY) return true; // INV-BD3
    if (f->state != OE_BOARD_ST_VARIANT_LATCHED &&
        f->state != OE_BOARD_ST_DRIVERS_UP &&
        f->state != OE_BOARD_ST_DEGRADED) {
        f->last_err = OE_BOARD_ERR_ORDER;
        return false;
    }
    f->state = OE_BOARD_ST_READY;
    return true;
}

#ifdef __cplusplus
}
#endif
