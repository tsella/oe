// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#pragma once
// Button debounce FSM (SM-15). Portable (no ESP-IDF): the ISR and task glue in oe_i2c_bus.cpp
// drive it, and the host suite tests it (T87).
//
// Contact bounce makes the pin level unreliable for a few ms around each transition, so the FSM
// never decides from a level read taken at an edge:
//   RELEASED: only the PRESS edge interrupt is armed (falling for active-low BOOT). That edge
//             proves the line moved, so the press is latched at once (no added latency) and the
//             FSM moves to PRESSED. Re-arm: the RELEASE edge interrupt.
//   PRESSED:  every release-direction edge only records its time (bounces included). The task
//             polls the pin: once it reads released AND no edge has arrived for the debounce
//             window, the button is released: back to RELEASED, PRESS edge re-armed.
// So press bounces can never report a second press, release bounces never report one, and a
// level read mid-bounce can neither swallow a press nor leave the FSM stuck "down".

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OE_BTN_RELEASE_DEBOUNCE_US 30000u

typedef enum {
    OE_BTN_RELEASED = 0,
    OE_BTN_PRESSED  = 1,
} oe_btn_state_t;

typedef struct {
    volatile uint8_t  state;        // oe_btn_state_t
    volatile uint8_t  latched;      // A press not yet consumed by the task
    volatile uint32_t last_edge_us; // Last edge seen while PRESSED (wraps; unsigned deltas)
} oe_btn_fsm_t;

// Press-direction edge (ISR). Returns true if this is a new press (latched): switch the pin's
// interrupt to the release direction. Ignored while PRESSED (it is bounce).
static inline bool oe_btn_fsm_press_edge(oe_btn_fsm_t *b, uint32_t now_us) {
    b->last_edge_us = now_us;
    if (b->state != OE_BTN_RELEASED) return false;
    b->state   = OE_BTN_PRESSED;
    b->latched = 1;
    return true;
}

// Release-direction edge (ISR): only timestamps it; release is decided by the poll
static inline void oe_btn_fsm_release_edge(oe_btn_fsm_t *b, uint32_t now_us) {
    b->last_edge_us = now_us;
}

// Task-context poll with the current pin level. Returns true when the button has just been
// released (stable for the debounce window): re-arm the press-direction interrupt.
static inline bool oe_btn_fsm_poll(oe_btn_fsm_t *b, bool level_down, uint32_t now_us) {
    if (b->state != OE_BTN_PRESSED || level_down) return false;
    if ((uint32_t)(now_us - b->last_edge_us) < OE_BTN_RELEASE_DEBOUNCE_US) return false;
    b->state = OE_BTN_RELEASED;
    return true;
}

// Consume a latched press (task context). Exactly once per press.
static inline bool oe_btn_fsm_take(oe_btn_fsm_t *b) {
    if (!b->latched) return false;
    b->latched = 0;
    return true;
}

// Resync to the pin without reporting (boot, wake from light sleep: the waking press is
// consumed by the wake itself). Returns the state to arm for.
static inline oe_btn_state_t oe_btn_fsm_resync(oe_btn_fsm_t *b, bool level_down, uint32_t now_us) {
    b->state        = level_down ? OE_BTN_PRESSED : OE_BTN_RELEASED;
    b->latched      = 0;
    b->last_edge_us = now_us;
    return (oe_btn_state_t)b->state;
}

// ---- High-Level Button Gesture State Machine (click / double-click / long-press / release) ----
#define OE_BTN_DEFAULT_LONG_PRESS_US  800000u
#define OE_BTN_DEFAULT_DBL_CLICK_US   350000u

typedef enum {
    OE_BTN_EV_NONE = 0,
    OE_BTN_EV_CLICK,        // Single short click (emitted after double-click window elapses)
    OE_BTN_EV_DOUBLE_CLICK, // Second press within double-click window
    OE_BTN_EV_LONG_PRESS,   // Held >= long_press_us (emitted once while still held)
    OE_BTN_EV_RELEASE,      // Released after a long press
} oe_btn_event_t;

typedef struct {
    bool     down;
    bool     long_fired;
    bool     pending_click;
    bool     suppress_release_click;
    bool     has_released;
    bool     last_release_suppressed;
    uint32_t press_us;
    uint32_t release_us;
    uint32_t hold_us;
    uint32_t long_press_us;
    uint32_t dbl_click_us;
} oe_btn_gesture_t;

static inline void oe_btn_gesture_init(oe_btn_gesture_t *g, uint32_t long_press_us, uint32_t dbl_click_us) {
    if (!g) return;
    g->down                    = false;
    g->long_fired              = false;
    g->pending_click           = false;
    g->suppress_release_click  = false;
    g->has_released            = false;
    g->last_release_suppressed = false;
    g->press_us                = 0;
    g->release_us              = 0;
    g->hold_us                 = 0;
    g->long_press_us           = long_press_us ? long_press_us : OE_BTN_DEFAULT_LONG_PRESS_US;
    g->dbl_click_us            = dbl_click_us  ? dbl_click_us  : OE_BTN_DEFAULT_DBL_CLICK_US;
}

// Advance gesture FSM with current debounced `down` level and monotonic microsecond clock.
static inline oe_btn_event_t oe_btn_gesture_update(oe_btn_gesture_t *g, bool down, uint32_t now_us) {
    if (!g) return OE_BTN_EV_NONE;
    if (down && !g->down) {
        // Rising press edge: guard against contact bounce (<30 ms) on ALL prior releases
        if (g->has_released && (uint32_t)(now_us - g->release_us) < OE_BTN_RELEASE_DEBOUNCE_US) {
            g->down                   = true;
            g->pending_click          = false;
            g->suppress_release_click = g->last_release_suppressed;
            return OE_BTN_EV_NONE;
        }
        if (g->pending_click && (uint32_t)(now_us - g->release_us) <= g->dbl_click_us) {
            g->down                   = true;
            g->long_fired             = false;
            g->press_us               = now_us;
            g->hold_us                = 0;
            g->pending_click          = false;
            g->suppress_release_click = true;
            return OE_BTN_EV_DOUBLE_CLICK;
        }
        g->down                   = true;
        g->long_fired             = false;
        g->press_us               = now_us;
        g->hold_us                = 0;
        g->pending_click          = false;
        g->suppress_release_click = false;
        return OE_BTN_EV_NONE;
    }
    if (down && g->down) {
        // Held down
        g->hold_us = (uint32_t)(now_us - g->press_us);
        if (!g->long_fired && !g->suppress_release_click && g->hold_us >= g->long_press_us) {
            g->long_fired             = true;
            g->suppress_release_click = true;
            return OE_BTN_EV_LONG_PRESS;
        }
        return OE_BTN_EV_NONE;
    }
    if (!down && g->down) {
        // Falling release edge
        g->down                    = false;
        g->hold_us                 = (uint32_t)(now_us - g->press_us);
        g->release_us              = now_us;
        g->has_released            = true;
        g->last_release_suppressed = g->suppress_release_click;
        if (g->long_fired) {
            g->long_fired             = false;
            g->suppress_release_click = false;
            return OE_BTN_EV_RELEASE;
        }
        if (g->suppress_release_click) {
            g->suppress_release_click = false;
            return OE_BTN_EV_NONE;
        }
        g->pending_click = true;
        return OE_BTN_EV_NONE;
    }
    // Released: expire pending single click once double-click window passes
    if (g->pending_click && (uint32_t)(now_us - g->release_us) >= g->dbl_click_us) {
        g->pending_click = false;
        return OE_BTN_EV_CLICK;
    }
    return OE_BTN_EV_NONE;
}

#ifdef __cplusplus
}
#endif
