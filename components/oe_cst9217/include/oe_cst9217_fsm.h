// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

// Explicit Touch Controller State Machine (SM-3)
typedef enum {
    OE_TP_ST_IDLE = 0,
    OE_TP_ST_PRESSED,
    OE_TP_ST_DEBOUNCE_HOLD,
    OE_TP_ST_RECOVERING,
} oe_touch_state_enum_t;

typedef enum {
    OE_TP_READ_PRESSED = 0,   // Valid 0xAB frame with points > 0 && status == 0x06
    OE_TP_READ_RELEASED,      // Valid 0xAB frame with points == 0 (or non-down status)
    OE_TP_READ_BUS_BUSY,      // Shared I2C mutex timeout (NOT a touch chip fault)
    OE_TP_READ_I2C_ERR,       // Genuine I2C NACK / bus error / invalid frame
    OE_TP_READ_NO_PACKET,     // Chip ACKed cleanly but has no new report (data[6] != 0xAB):
                              // a stationary held finger. NOT contention, NOT a release.
} oe_touch_read_res_t;

typedef struct {
    bool     pressed;
    bool     just_pressed;
    bool     just_released;
    int16_t  x;
    int16_t  y;
    int16_t  start_x;
    int16_t  start_y;
    int16_t  dx;
    int16_t  dy;
    float    vx;              // px/sec
    float    vy;              // px/sec
    uint32_t i2c_us;
} oe_touch_sample_t;

typedef struct {
    int16_t x;
    int16_t y;
    int64_t t_us;
} oe_touch_vel_point_t;

#define OE_TP_DEBOUNCE_US          45000LL   // 45 ms hold across I2C contention
#define OE_TP_NO_PACKET_STUCK_US   5000000LL // Safety release if no report at all for 5 s while held
#define OE_TP_LIFT_PAUSE_ZERO_US   70000LL   // Zero flick velocity if paused > 70 ms before lift
#define OE_TP_ERR_RESET_THRESH     5         // 5 consecutive genuine I2C errors -> TP_RST recovery
#define OE_TP_VEL_HIST_CAP         5

typedef struct {
    oe_touch_state_enum_t state;
    int16_t  cur_x;
    int16_t  cur_y;
    int16_t  start_x;
    int16_t  start_y;
    int64_t  last_touch_us;
    float    vx;
    float    vy;
    oe_touch_vel_point_t hist[OE_TP_VEL_HIST_CAP];
    int      hist_cnt;
    int      consec_i2c_errors;
    uint32_t recovery_count;
} oe_touch_fsm_t;

static inline void oe_touch_fsm_init(oe_touch_fsm_t *fsm) {
    memset(fsm, 0, sizeof(*fsm));
    fsm->state = OE_TP_ST_IDLE;
    fsm->cur_x = 233;
    fsm->cur_y = 233;
    fsm->start_x = 233;
    fsm->start_y = 233;
}

// Fast-path output when no I2C read was needed this frame (0 I2C traffic when idle).
// INV-T1: IDLE frames ALWAYS report vx == 0, vy == 0, dx == 0, dy == 0.
static inline void oe_touch_fsm_idle_frame(const oe_touch_fsm_t *fsm, oe_touch_sample_t *out) {
    memset(out, 0, sizeof(*out));
    bool is_down = (fsm->state == OE_TP_ST_PRESSED || fsm->state == OE_TP_ST_DEBOUNCE_HOLD);
    out->pressed = is_down;
    out->x       = fsm->cur_x;
    out->y       = fsm->cur_y;
    out->start_x = fsm->start_x;
    out->start_y = fsm->start_y;
    out->vx      = is_down ? fsm->vx : 0.0f;
    out->vy      = is_down ? fsm->vy : 0.0f;
    out->i2c_us  = 0;
}

// Step the touch state machine with the outcome of an I2C poll.
// Sets *out_need_hw_reset = true when 5 consecutive genuine I2C errors occur (INV-T3).
static inline void oe_touch_fsm_step(oe_touch_fsm_t *fsm,
                                     oe_touch_read_res_t read_res,
                                     int16_t nx, int16_t ny,
                                     int64_t now_us,
                                     oe_touch_sample_t *out,
                                     bool *out_need_hw_reset) {
    memset(out, 0, sizeof(*out));
    if (out_need_hw_reset) *out_need_hw_reset = false;

    const bool was_down = (fsm->state == OE_TP_ST_PRESSED || fsm->state == OE_TP_ST_DEBOUNCE_HOLD);

    if (read_res == OE_TP_READ_PRESSED) {
        fsm->consec_i2c_errors = 0;
        fsm->last_touch_us = now_us;

        if (!was_down) {
            fsm->state   = OE_TP_ST_PRESSED;
            fsm->start_x = nx;
            fsm->start_y = ny;
            fsm->cur_x   = nx;
            fsm->cur_y   = ny;
            fsm->hist_cnt = 1;
            fsm->hist[0].x = nx;
            fsm->hist[0].y = ny;
            fsm->hist[0].t_us = now_us;
            fsm->vx = 0.0f;
            fsm->vy = 0.0f;
            out->just_pressed = true;
        } else {
            int16_t prev_x = fsm->cur_x;
            int16_t prev_y = fsm->cur_y;
            fsm->state = OE_TP_ST_PRESSED;
            fsm->cur_x = nx;
            fsm->cur_y = ny;
            out->dx = (int16_t)(nx - prev_x);
            out->dy = (int16_t)(ny - prev_y);

            if (fsm->hist_cnt < OE_TP_VEL_HIST_CAP) {
                fsm->hist[fsm->hist_cnt].x    = nx;
                fsm->hist[fsm->hist_cnt].y    = ny;
                fsm->hist[fsm->hist_cnt].t_us = now_us;
                fsm->hist_cnt++;
            } else {
                memmove(&fsm->hist[0], &fsm->hist[1],
                        (OE_TP_VEL_HIST_CAP - 1) * sizeof(oe_touch_vel_point_t));
                fsm->hist[OE_TP_VEL_HIST_CAP - 1].x    = nx;
                fsm->hist[OE_TP_VEL_HIST_CAP - 1].y    = ny;
                fsm->hist[OE_TP_VEL_HIST_CAP - 1].t_us = now_us;
            }
            if (fsm->hist_cnt >= 2) {
                int oldest = 0;
                while (oldest < fsm->hist_cnt - 2 && (now_us - fsm->hist[oldest].t_us) > 80000LL) {
                    oldest++;
                }
                int64_t dt_us = now_us - fsm->hist[oldest].t_us;
                if (dt_us >= 4000LL) {
                    float inst_vx = (float)(nx - fsm->hist[oldest].x) * 1000000.0f / (float)dt_us;
                    float inst_vy = (float)(ny - fsm->hist[oldest].y) * 1000000.0f / (float)dt_us;
                    fsm->vx = fsm->vx * 0.35f + inst_vx * 0.65f;
                    fsm->vy = fsm->vy * 0.35f + inst_vy * 0.65f;
                }
            }
        }

        out->pressed = true;
        out->x       = fsm->cur_x;
        out->y       = fsm->cur_y;
        out->start_x = fsm->start_x;
        out->start_y = fsm->start_y;
        out->vx      = fsm->vx;
        out->vy      = fsm->vy;
        return;
    }

    if (read_res == OE_TP_READ_RELEASED) {
        fsm->consec_i2c_errors = 0;
        fsm->state = OE_TP_ST_IDLE;
        float rel_vx = 0.0f;
        float rel_vy = 0.0f;
        if (was_down) {
            out->just_released = true;
            // If finger paused > 70 ms before lift, zero velocity so we don't accidentally flick
            if (fsm->hist_cnt >= 1 && (now_us - fsm->hist[fsm->hist_cnt - 1].t_us) <= OE_TP_LIFT_PAUSE_ZERO_US) {
                rel_vx = fsm->vx;
                rel_vy = fsm->vy;
            }
        }
        // INV-T1: Emit final flick velocity ONCE on just_released, then zero stored velocity!
        fsm->vx = 0.0f;
        fsm->vy = 0.0f;
        fsm->hist_cnt = 0;

        out->pressed = false;
        out->x       = fsm->cur_x;
        out->y       = fsm->cur_y;
        out->start_x = fsm->start_x;
        out->start_y = fsm->start_y;
        out->vx      = rel_vx;
        out->vy      = rel_vy;
        return;
    }

    if (read_res == OE_TP_READ_NO_PACKET) {
        // INV-T5 (Code Review P1-3): a motionless held finger produces no new report packets.
        // Keep PRESSED at the last position (zero motion) so long-press (550 ms) still fires;
        // the explicit points==0 release frame ends the touch. 5 s safety timeout guards a lost
        // release frame.
        fsm->consec_i2c_errors = 0;
        if (was_down && (now_us - fsm->last_touch_us < OE_TP_NO_PACKET_STUCK_US)) {
            fsm->state   = OE_TP_ST_PRESSED;
            fsm->vx      = 0.0f;
            fsm->vy      = 0.0f;
            out->pressed = true;
            out->x       = fsm->cur_x;
            out->y       = fsm->cur_y;
            out->start_x = fsm->start_x;
            out->start_y = fsm->start_y;
            return;
        }
        fsm->state    = OE_TP_ST_IDLE;
        fsm->vx       = 0.0f;
        fsm->vy       = 0.0f;
        fsm->hist_cnt = 0;
        out->just_released = was_down;
        out->pressed = false;
        out->x       = fsm->cur_x;
        out->y       = fsm->cur_y;
        out->start_x = fsm->start_x;
        out->start_y = fsm->start_y;
        return;
    }

    if (read_res == OE_TP_READ_BUS_BUSY) {
        // INV-T2: Shared I2C mutex contention is NOT a hardware fault.
        if (was_down && (now_us - fsm->last_touch_us < OE_TP_DEBOUNCE_US)) {
            fsm->state   = OE_TP_ST_DEBOUNCE_HOLD;
            out->pressed = true;
            out->x       = fsm->cur_x;
            out->y       = fsm->cur_y;
            out->start_x = fsm->start_x;
            out->start_y = fsm->start_y;
            out->vx      = fsm->vx;
            out->vy      = fsm->vy;
            return;
        }
        // Debounce window expired -> release cleanly with zero velocity
        fsm->state    = OE_TP_ST_IDLE;
        fsm->vx       = 0.0f;
        fsm->vy       = 0.0f;
        fsm->hist_cnt = 0;
        out->just_released = was_down;
        out->pressed = false;
        out->x       = fsm->cur_x;
        out->y       = fsm->cur_y;
        out->start_x = fsm->start_x;
        out->start_y = fsm->start_y;
        return;
    }

    // OE_TP_READ_I2C_ERR: Genuine I2C NACK / bus error / invalid ACK byte
    fsm->consec_i2c_errors++;
    if (fsm->consec_i2c_errors >= OE_TP_ERR_RESET_THRESH) {
        // INV-T3: Escalate to RECOVERING -> hardware TP_RST -> IDLE
        fsm->state = OE_TP_ST_RECOVERING;
        if (out_need_hw_reset) *out_need_hw_reset = true;
        fsm->recovery_count++;
        fsm->consec_i2c_errors = 0;
        fsm->state    = OE_TP_ST_IDLE;
        fsm->vx       = 0.0f;
        fsm->vy       = 0.0f;
        fsm->hist_cnt = 0;
        out->just_released = was_down;
        out->pressed = false;
        out->x       = fsm->cur_x;
        out->y       = fsm->cur_y;
        out->start_x = fsm->start_x;
        out->start_y = fsm->start_y;
        return;
    }

    // Below recovery threshold: hold briefly if finger was down within debounce window
    if (was_down && (now_us - fsm->last_touch_us < OE_TP_DEBOUNCE_US)) {
        fsm->state   = OE_TP_ST_DEBOUNCE_HOLD;
        out->pressed = true;
        out->x       = fsm->cur_x;
        out->y       = fsm->cur_y;
        out->start_x = fsm->start_x;
        out->start_y = fsm->start_y;
        out->vx      = fsm->vx;
        out->vy      = fsm->vy;
        return;
    }

    fsm->state    = OE_TP_ST_IDLE;
    fsm->vx       = 0.0f;
    fsm->vy       = 0.0f;
    fsm->hist_cnt = 0;
    out->just_released = was_down;
    out->pressed = false;
    out->x       = fsm->cur_x;
    out->y       = fsm->cur_y;
    out->start_x = fsm->start_x;
    out->start_y = fsm->start_y;
}

typedef struct {
    bool     pressed;
    uint8_t  id;
    int16_t  x;
    int16_t  y;
    uint8_t  pressure;
} oe_touch_point_t;

typedef struct {
    uint8_t          count;          // 0, 1, or 2 simultaneous fingers
    bool             palm_covered;   // True when palm/cover flag is reported
    oe_touch_point_t pts[2];
    uint16_t         pinch_dist_px;  // Distance between pts[0] and pts[1] when count == 2
    int16_t          pinch_delta_px; // Change in pinch_dist_px vs previous 2-finger frame
} oe_touch_mt_t;

static inline uint16_t oe_cst9217_isqrt32(uint32_t v) {
    if (v == 0u) return 0u;
    uint32_t res = 0u;
    int shift = (30 - (__builtin_clz(v) & ~1));
    uint32_t bit = 1u << shift;
    while (bit != 0u) {
        if (v >= res + bit) {
            v -= res + bit;
            res = (res >> 1) + bit;
        } else {
            res >>= 1;
        }
        bit >>= 2;
    }
    return (uint16_t)res;
}

// Pure CST9217 12-byte multi-touch frame decoder (host-testable, zero ESP-IDF deps).
// Caller supplies raw[12] read from 0xD000; returns true if ACK byte (raw[6] == 0xAB) is valid.
// Coordinates in out->pts[] are raw sensor coordinates; driver maps rotation afterwards.
static inline bool oe_cst9217_decode_raw_frame(const uint8_t raw[12], oe_touch_mt_t *out) {
    if (!raw || !out) return false;
    memset(out, 0, sizeof(*out));
    if (raw[6] != 0xABu) return false;

    out->palm_covered = ((raw[5] & 0x80u) != 0u);
    uint8_t n = (uint8_t)(raw[5] & 0x7Fu);
    if (n > 2u) n = 2u;

    uint8_t valid = 0u;
    if (n >= 1u && (raw[0] & 0x0Fu) == 0x06u) {
        out->pts[valid].pressed  = true;
        out->pts[valid].id       = (uint8_t)(raw[0] >> 4);
        out->pts[valid].x        = (int16_t)(((uint16_t)raw[1] << 4) | (raw[3] >> 4));
        out->pts[valid].y        = (int16_t)(((uint16_t)raw[2] << 4) | (raw[3] & 0x0Fu));
        out->pts[valid].pressure = raw[4];
        valid++;
    }
    // Check slot 1 whenever valid < n (including when Finger 0 lifted first and n == 1, leaving
    // the surviving finger in slot 1 raw[7..11] with status 0x06).
    if (n >= 1u && valid < n && (raw[7] & 0x0Fu) == 0x06u) {
        out->pts[valid].pressed  = true;
        out->pts[valid].id       = (uint8_t)(raw[7] >> 4);
        out->pts[valid].x        = (int16_t)(((uint16_t)raw[8] << 4) | (raw[10] >> 4));
        out->pts[valid].y        = (int16_t)(((uint16_t)raw[9] << 4) | (raw[10] & 0x0Fu));
        out->pts[valid].pressure = raw[11];
        valid++;
    }
    out->count = valid;
    if (valid == 2u) {
        int32_t dx = (int32_t)out->pts[1].x - (int32_t)out->pts[0].x;
        int32_t dy = (int32_t)out->pts[1].y - (int32_t)out->pts[0].y;
        out->pinch_dist_px = oe_cst9217_isqrt32((uint32_t)(dx * dx + dy * dy));
    }
    return true;
}

#ifdef __cplusplus
}
#endif
