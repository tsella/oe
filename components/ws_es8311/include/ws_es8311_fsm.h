#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

// Explicit Audio Codec & PA Power State Machine (SM-4)
typedef enum {
    WS_AUD_ST_UNINIT = 0,
    WS_AUD_ST_IDLE_MUTED,
    WS_AUD_ST_PLAYING,
} ws_audio_state_t;

typedef struct {
    bool (*codec_unmute)(int vol_pct, void *ctx);
    bool (*codec_mute)(void *ctx);
    void (*set_pa)(bool high, void *ctx);
    bool (*write_silence)(void *ctx);
} ws_audio_ops_t;

typedef struct {
    ws_audio_state_t state;
    bool             pa_high;
    uint32_t         unmute_fail_count;
    uint32_t         i2s_error_teardowns;
} ws_audio_fsm_t;

static inline void ws_audio_fsm_init(ws_audio_fsm_t *fsm) {
    memset(fsm, 0, sizeof(*fsm));
    fsm->state   = WS_AUD_ST_UNINIT;
    fsm->pa_high = false;
}

// INV-A4: Idempotent transition UNINIT -> IDLE_MUTED
static inline bool ws_audio_fsm_mark_ready(ws_audio_fsm_t *fsm) {
    if (!fsm) return false;
    if (fsm->state != WS_AUD_ST_UNINIT) return false; // Already initialized
    fsm->state   = WS_AUD_ST_IDLE_MUTED;
    fsm->pa_high = false;
    return true;
}

// INV-A1 & INV-A2: Require codec unmute + volume I2C write to SUCCEED before asserting PA_CTRL HIGH.
static inline bool ws_audio_fsm_begin_play(ws_audio_fsm_t *fsm,
                                           int vol_pct,
                                           const ws_audio_ops_t *ops,
                                           void *ctx) {
    if (!fsm || !ops || fsm->state != WS_AUD_ST_IDLE_MUTED) return false;

    if (!ops->codec_unmute || !ops->codec_unmute(vol_pct, ctx)) {
        fsm->unmute_fail_count++;
        // INV-A1: PA_CTRL stays strictly LOW!
        if (ops->set_pa) ops->set_pa(false, ctx);
        fsm->pa_high = false;
        fsm->state   = WS_AUD_ST_IDLE_MUTED;
        return false;
    }

    fsm->state   = WS_AUD_ST_PLAYING;
    fsm->pa_high = true;
    if (ops->set_pa) ops->set_pa(true, ctx);
    return true;
}

// INV-A1 & INV-A3: Guaranteed pop-free teardown (silence -> codec mute -> PA LOW -> IDLE_MUTED),
// executed unconditionally on both normal completion and mid-stream I2S errors.
static inline void ws_audio_fsm_end_play(ws_audio_fsm_t *fsm,
                                         bool had_i2s_error,
                                         const ws_audio_ops_t *ops,
                                         void *ctx) {
    if (!fsm || !ops) return;
    if (fsm->state != WS_AUD_ST_PLAYING) {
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
    fsm->state   = WS_AUD_ST_IDLE_MUTED;
}

#ifdef __cplusplus
}
#endif
