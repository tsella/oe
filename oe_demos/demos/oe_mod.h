// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#pragma once
// Lightweight 4-channel Amiga ProTracker (.MOD "M.K.") Player & Paula Mixer
// Standard 31-sample ProTracker binary format, zero heap allocation, Q16.16 resampling,
// authentic Amiga PAL Paula clock (3,546,895 Hz) and warm A500 low-pass output.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const int8_t *data;
    uint32_t      length;      // bytes
    uint32_t      loop_start;  // bytes
    uint32_t      loop_len;    // bytes (> 2 means looped)
    uint8_t       volume;      // 0..64
    int8_t        finetune;    // -8..+7
} oe_mod_sample_t;

typedef struct {
    uint8_t  sample_idx;       // 1..31 (0 = none)
    uint16_t period;           // Amiga period (e.g. 428 = C-2)
    uint16_t target_period;    // for 3xx tone portamento
    uint8_t  volume;           // 0..64
    uint8_t  effect;
    uint8_t  param;
    uint8_t  porta_speed;
    uint8_t  vib_pos;
    uint8_t  vib_speed;
    uint8_t  vib_depth;
    uint32_t pos_q16;          // Q16.16 sample playback offset
    uint32_t inc_q16;          // Q16.16 phase increment per output sample
    bool     active;
} oe_mod_chan_t;

typedef struct {
    const uint8_t  *mod_data;
    size_t          mod_size;
    uint32_t        sample_rate;
    uint32_t        paula_div; // precomputed (3546895ULL << 16) / sample_rate -> fast 32-bit div!
    uint8_t         song_len;
    uint16_t        num_patterns;
    const uint8_t  *order;     // [128]
    const uint8_t  *patterns;  // [num_patterns * 1024]
    oe_mod_sample_t samples[31];
    oe_mod_chan_t   ch[4];

    uint8_t         speed;     // ticks per row (default 6)
    uint8_t         bpm;       // beats per minute (default 125)
    uint8_t         order_pos; // 0..song_len-1
    uint8_t         row;       // 0..63
    uint8_t         tick;      // 0..speed-1
    uint32_t        tick_samples;
    uint32_t        sample_in_tick;
    int32_t         lp_state;  // Amiga A500 warm 1-pole LPF state (Q15)
    uint32_t        total_rows;
    uint8_t         energy;    // 0..255 beat/RMS energy for visual sync
    bool            loaded;
} oe_mod_player_t;

// Parse a standard 4-channel ProTracker .MOD ("M.K." / "M!K!" / "4CHN") in-place (zero malloc).
bool oe_mod_load(oe_mod_player_t *p, const uint8_t *data, size_t size, uint32_t sample_rate);

// Reset playback to order 0, row 0.
void oe_mod_reset(oe_mod_player_t *p);

// Render `count` mono 16-bit signed PCM samples into `out`.
void oe_mod_render_i16(oe_mod_player_t *p, int16_t *out, size_t count);

#ifdef __cplusplus
}
#endif
