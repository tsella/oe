// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

// Explicit Audio Codec & PA Power State Machine (SM-4)
typedef enum {
    OE_AUD_ST_UNINIT = 0,
    OE_AUD_ST_IDLE_MUTED,
    OE_AUD_ST_PLAYING,
} oe_audio_state_t;

typedef struct {
    bool (*codec_unmute)(int vol_pct, void *ctx);
    bool (*codec_mute)(void *ctx);
    void (*set_pa)(bool high, void *ctx);
    bool (*write_silence)(void *ctx);
} oe_audio_ops_t;

typedef struct {
    oe_audio_state_t state;
    bool             pa_high;
    uint32_t         unmute_fail_count;
    uint32_t         i2s_error_teardowns;
} oe_audio_fsm_t;

static inline void oe_audio_fsm_init(oe_audio_fsm_t *fsm) {
    if (!fsm) return;
    memset(fsm, 0, sizeof(*fsm));
    fsm->state   = OE_AUD_ST_UNINIT;
    fsm->pa_high = false;
}

// Generation-counter preemption predicate (wraparound-safe via !=).
static inline bool oe_audio_gen_preempted(uint32_t current_gen, uint32_t my_gen) {
    return current_gen != my_gen;
}

// INV-A4: Idempotent transition UNINIT -> IDLE_MUTED
static inline bool oe_audio_fsm_mark_ready(oe_audio_fsm_t *fsm) {
    if (!fsm) return false;
    if (fsm->state != OE_AUD_ST_UNINIT) return false; // Already initialized
    fsm->state   = OE_AUD_ST_IDLE_MUTED;
    fsm->pa_high = false;
    return true;
}

// INV-A1 & INV-A2: Require codec unmute + volume I2C write to SUCCEED before asserting PA_CTRL HIGH.
static inline bool oe_audio_fsm_begin_play(oe_audio_fsm_t *fsm,
                                           int vol_pct,
                                           const oe_audio_ops_t *ops,
                                           void *ctx) {
    if (!fsm || !ops || fsm->state != OE_AUD_ST_IDLE_MUTED) return false;

    if (!ops->codec_unmute || !ops->codec_unmute(vol_pct, ctx)) {
        fsm->unmute_fail_count++;
        // INV-A1: PA_CTRL stays strictly LOW!
        if (ops->set_pa) ops->set_pa(false, ctx);
        fsm->pa_high = false;
        fsm->state   = OE_AUD_ST_IDLE_MUTED;
        return false;
    }

    fsm->state   = OE_AUD_ST_PLAYING;
    fsm->pa_high = true;
    if (ops->set_pa) ops->set_pa(true, ctx);
    return true;
}

// INV-A1 & INV-A3: Guaranteed pop-free teardown (silence -> codec mute -> PA LOW -> IDLE_MUTED),
// executed unconditionally on both normal completion and mid-stream I2S errors.
static inline void oe_audio_fsm_end_play(oe_audio_fsm_t *fsm,
                                         bool had_i2s_error,
                                         const oe_audio_ops_t *ops,
                                         void *ctx) {
    if (!fsm || !ops) return;
    if (fsm->state != OE_AUD_ST_PLAYING) {
        if (ops->set_pa) ops->set_pa(false, ctx);
        fsm->pa_high = false;
        return;
    }
    if (had_i2s_error) {
        fsm->i2s_error_teardowns++;
    }
    if (ops->write_silence) {
        ops->write_silence(ctx);
    }
    if (ops->codec_mute) {
        ops->codec_mute(ctx);
    }
    if (ops->set_pa) {
        ops->set_pa(false, ctx);
    }
    fsm->pa_high = false;
    fsm->state   = OE_AUD_ST_IDLE_MUTED;
}

// Pure ES8311 DAC volume percentage (0..100%) -> register 0x32 encoder (host-testable).
static inline uint8_t oe_es8311_vol_pct_to_reg(int vol_pct) {
    if (vol_pct <= 0)   return 0x00u;
    if (vol_pct > 100)  vol_pct = 100;
    return (uint8_t)(0x55 + (vol_pct * 138) / 100);
}

#ifdef __cplusplus
}
#endif
