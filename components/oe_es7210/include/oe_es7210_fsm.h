// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

// ES7210 channel bitmasks (Waveshare 1.75 / 1.75C wiring)
#define OE_MIC_CH1_MASK  (1u << 0) // MIC1: Left / primary onboard microphone
#define OE_MIC_CH2_MASK  (1u << 1) // MIC2: Right / secondary onboard microphone
#define OE_MIC_CH3_MASK  (1u << 2) // MIC3: Hardware AEC speaker reference loopback
#define OE_MIC_CH4_MASK  (1u << 3) // MIC4: Unused / grounded
#define OE_MIC_CH_ALL    (OE_MIC_CH1_MASK | OE_MIC_CH2_MASK | OE_MIC_CH3_MASK | OE_MIC_CH4_MASK)

// Explicit ES7210 Microphone Capture State Machine
typedef enum {
    OE_MIC_ST_UNINIT = 0,
    OE_MIC_ST_STANDBY,
    OE_MIC_ST_CAPTURING,
    OE_MIC_ST_MUTED,
    OE_MIC_ST_FAULT,
} oe_mic_state_t;

// Capture bus framing mode
typedef enum {
    OE_MIC_MODE_STEREO_2CH = 0, // MIC1 + MIC2 (2 slots/frame, 16-bit Philips I2S)
    OE_MIC_MODE_AEC_TDM_4CH,    // MIC1 + MIC2 + AEC_REF + CH4 (4 slots/frame, TDM)
} oe_mic_mode_t;

static inline int oe_mic_mode_channels(oe_mic_mode_t mode) {
    return (mode == OE_MIC_MODE_AEC_TDM_4CH) ? 4 : 2;
}

// Exact ES7210 PGA gain register encoder (regs 0x43..0x46).
// Maps 0.0 .. 37.5 dB to the 15 discrete ES7210 gain steps (0x00..0x0E) with bit 4 (0x10)
// PGA-enable set:
//   0x00=0dB, 0x01=3dB, ..., 0x0B=33dB (3.0 dB steps),
//   0x0C=34.5dB, 0x0D=36dB, 0x0E=37.5dB (1.5 dB steps).
static inline uint8_t oe_es7210_gain_db_to_reg(float db) {
    static const float k_gain_table[15] = {
        0.0f,  3.0f,  6.0f,  9.0f, 12.0f, 15.0f, 18.0f, 21.0f,
       24.0f, 27.0f, 30.0f, 33.0f, 34.5f, 36.0f, 37.5f
    };
    if (db <= 0.0f)  return (uint8_t)(0x10u | 0x00u);
    if (db >= 37.5f) return (uint8_t)(0x10u | 0x0Eu);

    uint8_t best_idx = 0;
    float best_diff = 1e9f;
    for (uint8_t i = 0; i < 15u; i++) {
        float diff = db - k_gain_table[i];
        if (diff < 0.0f) diff = -diff;
        if (diff < best_diff) {
            best_diff = diff;
            best_idx  = i;
        }
    }
    return (uint8_t)(0x10u | best_idx);
}

static inline float oe_es7210_reg_to_gain_db(uint8_t reg) {
    static const float k_gain_table[15] = {
        0.0f,  3.0f,  6.0f,  9.0f, 12.0f, 15.0f, 18.0f, 21.0f,
       24.0f, 27.0f, 30.0f, 33.0f, 34.5f, 36.0f, 37.5f
    };
    uint8_t code = (uint8_t)(reg & 0x0Fu);
    if (code > 0x0Eu) code = 0x0Eu;
    return k_gain_table[code];
}

// ES7210 Register 0x16 (ALC_SEL) bitmask encoder:
//   ALC12_SEL[1:0]: bit 1 = CH1 (Left), bit 0 = CH2 (Right)
//   ALC34_SEL[3:2]: bit 3 = CH3 (Left), bit 2 = CH4 (Right)
static inline uint8_t oe_es7210_alc_sel_mask(uint8_t ch_mask) {
    uint8_t bits = 0;
    if (ch_mask & OE_MIC_CH1_MASK) bits |= 0x02u;
    if (ch_mask & OE_MIC_CH2_MASK) bits |= 0x01u;
    if (ch_mask & OE_MIC_CH3_MASK) bits |= 0x08u;
    if (ch_mask & OE_MIC_CH4_MASK) bits |= 0x04u;
    return bits;
}

// ---- ES7210 State Machine ----
typedef struct {
    oe_mic_state_t state;
    oe_mic_mode_t  mode;
    uint8_t        enabled_ch_mask;
    uint8_t        gain_reg[4];
    bool           muted;
    bool           i2s_rx_enabled;
    uint32_t       frames_captured;
    uint32_t       i2s_error_count;
    uint32_t       i2c_error_count;
} oe_mic_fsm_t;

static inline void oe_mic_fsm_init(oe_mic_fsm_t *fsm) {
    if (!fsm) return;
    memset(fsm, 0, sizeof(*fsm));
    fsm->state = OE_MIC_ST_UNINIT;
    fsm->mode  = OE_MIC_MODE_STEREO_2CH;
}

// Idempotent transition UNINIT -> STANDBY
static inline bool oe_mic_fsm_mark_ready(oe_mic_fsm_t *fsm,
                                         oe_mic_mode_t mode,
                                         uint8_t enabled_ch_mask,
                                         uint8_t init_gain_reg) {
    if (!fsm || fsm->state != OE_MIC_ST_UNINIT) return false;
    fsm->state           = OE_MIC_ST_STANDBY;
    fsm->mode            = mode;
    fsm->enabled_ch_mask = (uint8_t)(enabled_ch_mask & OE_MIC_CH_ALL);
    for (int i = 0; i < 4; i++) {
        fsm->gain_reg[i] = (fsm->enabled_ch_mask & (1u << i)) ? init_gain_reg : 0x00u;
    }
    fsm->muted           = false;
    fsm->i2s_rx_enabled  = false;
    return true;
}

// STANDBY -> CAPTURING (or MUTED if muted flag was pre-armed)
static inline bool oe_mic_fsm_begin_capture(oe_mic_fsm_t *fsm) {
    if (!fsm || fsm->state != OE_MIC_ST_STANDBY) return false;
    fsm->i2s_rx_enabled = true;
    fsm->state          = fsm->muted ? OE_MIC_ST_MUTED : OE_MIC_ST_CAPTURING;
    return true;
}

// CAPTURING / MUTED -> STANDBY
static inline bool oe_mic_fsm_end_capture(oe_mic_fsm_t *fsm) {
    if (!fsm) return false;
    if (fsm->state != OE_MIC_ST_CAPTURING && fsm->state != OE_MIC_ST_MUTED) return false;
    fsm->i2s_rx_enabled = false;
    fsm->state          = OE_MIC_ST_STANDBY;
    return true;
}

// Toggle soft mute while capturing (CAPTURING <-> MUTED) or pre-arm while in STANDBY
static inline bool oe_mic_fsm_set_mute(oe_mic_fsm_t *fsm, bool mute) {
    if (!fsm) return false;
    if (fsm->state == OE_MIC_ST_UNINIT || fsm->state == OE_MIC_ST_FAULT) return false;
    fsm->muted = mute;
    if (fsm->state == OE_MIC_ST_CAPTURING && mute) {
        fsm->state = OE_MIC_ST_MUTED;
    } else if (fsm->state == OE_MIC_ST_MUTED && !mute) {
        fsm->state = OE_MIC_ST_CAPTURING;
    }
    return true;
}

static inline void oe_mic_fsm_mark_fault(oe_mic_fsm_t *fsm) {
    if (!fsm) return;
    fsm->i2s_rx_enabled = false;
    fsm->state          = OE_MIC_ST_FAULT;
}

static inline bool oe_mic_fsm_recover(oe_mic_fsm_t *fsm) {
    if (!fsm || fsm->state != OE_MIC_ST_FAULT) return false;
    fsm->i2s_rx_enabled = false;
    fsm->muted          = false;
    fsm->state          = OE_MIC_ST_STANDBY;
    return true;
}

// ---- Fixed-Point Integer Audio Analyzer & Adaptive VAD (zero floats) ----

// Exact integer floor(sqrt(x)) for 64-bit unsigned inputs (zero floats).
// 32-bit fast path executes in ~15 32-bit ops for all real audio block energies.
static inline uint32_t oe_mic_isqrt64(uint64_t x) {
    if (x == 0u) return 0u;
    if (x <= 0xFFFFFFFFULL) {
        uint32_t op  = (uint32_t)x;
        uint32_t res = 0u;
        uint32_t one = 1u << (30u - ((uint32_t)__builtin_clz(op) & ~1u));
        while (one != 0u) {
            if (op >= res + one) {
                op -= res + one;
                res = (res >> 1) + one;
            } else {
                res >>= 1;
            }
            one >>= 2;
        }
        return res;
    }
    uint64_t op  = x;
    uint64_t res = 0u;
    uint64_t one = (uint64_t)1u << 62;
    while (one > op) {
        one >>= 2;
    }
    while (one != 0u) {
        if (op >= res + one) {
            op -= res + one;
            res = (res >> 1) + one;
        } else {
            res >>= 1;
        }
        one >>= 2;
    }
    return (uint32_t)res;
}

typedef struct {
    uint16_t peak_abs;         // Peak |sample| in last processed block (0..32768)
    uint16_t rms;              // Integer RMS of last processed block (0..32768)
    uint32_t ema_energy;       // Smoothed EMA of RMS in Q8 fixed-point (rms << 8)
    uint32_t noise_floor;      // Adaptive background noise floor in Q8 (rms << 8)
    uint16_t vad_margin;       // Minimum RMS delta above noise floor to trigger VAD
    uint16_t vad_hangover_cfg; // Hangover blocks held after energy drops below threshold
    uint16_t vad_hangover_cnt; // Remaining hangover blocks
    bool     vad_active;       // True when voice activity is detected (including hangover)
    uint32_t blocks_processed; // Total audio blocks analyzed
} oe_mic_meter_t;

static inline void oe_mic_meter_init(oe_mic_meter_t *m) {
    if (!m) return;
    memset(m, 0, sizeof(*m));
    m->noise_floor      = 128u << 8;
    m->vad_margin       = 220u;
    m->vad_hangover_cfg = 12u; // ~192 ms at 16 ms / 256-frame blocks
}

// Pure integer hot-loop analyzer: computes peak_abs, integer RMS, smoothed Q8 EMA energy,
// and adaptive-threshold Voice Activity Detection (VAD) with hangover frames.
static inline void oe_mic_meter_process(oe_mic_meter_t *m,
                                        const int16_t *pcm,
                                        size_t frames,
                                        int stride) {
    if (!m || !pcm || frames == 0 || stride <= 0) return;

    uint32_t peak   = 0u;
    uint64_t sum_sq = 0u;
    const size_t step = (size_t)stride;
    const int16_t *p  = pcm;

    size_t i = 0;
    for (; i + 3u < frames; i += 4u) {
        int32_t s0 = (int32_t)p[0];
        int32_t s1 = (int32_t)p[step];
        int32_t s2 = (int32_t)p[step * 2u];
        int32_t s3 = (int32_t)p[step * 3u];
        p += step * 4u;
        uint32_t a0 = (s0 < 0) ? (uint32_t)(-s0) : (uint32_t)s0;
        uint32_t a1 = (s1 < 0) ? (uint32_t)(-s1) : (uint32_t)s1;
        uint32_t a2 = (s2 < 0) ? (uint32_t)(-s2) : (uint32_t)s2;
        uint32_t a3 = (s3 < 0) ? (uint32_t)(-s3) : (uint32_t)s3;
        uint32_t m01 = (a0 > a1) ? a0 : a1;
        uint32_t m23 = (a2 > a3) ? a2 : a3;
        uint32_t m03 = (m01 > m23) ? m01 : m23;
        if (m03 > peak) peak = m03;
        sum_sq += (uint64_t)(a0 * a0) + (uint64_t)(a1 * a1) +
                  (uint64_t)(a2 * a2) + (uint64_t)(a3 * a3);
    }
    for (; i < frames; i++) {
        int32_t s = (int32_t)(*p);
        p += step;
        uint32_t a = (s < 0) ? (uint32_t)(-s) : (uint32_t)s;
        if (a > peak) peak = a;
        sum_sq += (uint64_t)(a * a);
    }

    uint64_t mean_sq = ((frames & (frames - 1u)) == 0u && frames <= 0xFFFFFFFFu)
                           ? (sum_sq >> __builtin_ctz((unsigned)frames))
                           : (sum_sq / (uint64_t)frames);
    uint32_t rms = oe_mic_isqrt64(mean_sq);
    m->peak_abs  = (peak > 32768u) ? 32768u : (uint16_t)peak;
    m->rms       = (rms  > 32768u) ? 32768u : (uint16_t)rms;

    uint32_t rms_q8 = rms << 8;
    if (m->blocks_processed == 0u) {
        m->ema_energy = rms_q8;
        if (rms_q8 < m->noise_floor) {
            m->noise_floor = rms_q8;
        }
    } else {
        // Exponential moving average with alpha = 1/4: ema = (3 * ema + rms_q8) / 4
        m->ema_energy = (m->ema_energy * 3u + rms_q8) >> 2;
    }

    // Adaptive threshold: max(noise_floor + vad_margin_q8, noise_floor * 1.5)
    uint32_t thresh_add = m->noise_floor + ((uint32_t)m->vad_margin << 8);
    uint32_t thresh_mul = m->noise_floor + (m->noise_floor >> 1);
    uint32_t thresh_q8  = (thresh_add > thresh_mul) ? thresh_add : thresh_mul;

    if (m->ema_energy > thresh_q8) {
        m->vad_active       = true;
        m->vad_hangover_cnt = m->vad_hangover_cfg;
        // Very slow upward drift (1/256) prevents permanent lock on sudden ambient step
        if (rms_q8 > m->noise_floor) {
            m->noise_floor += (rms_q8 - m->noise_floor) >> 8;
        }
    } else {
        if (m->vad_hangover_cnt > 0u) {
            m->vad_hangover_cnt--;
            m->vad_active = true;
        } else {
            m->vad_active = false;
        }
        // Asymmetric background tracker: fast drop (1/16), slow rise (1/64)
        if (rms_q8 < m->noise_floor) {
            m->noise_floor -= (m->noise_floor - rms_q8) >> 4;
        } else {
            m->noise_floor += (rms_q8 - m->noise_floor) >> 6;
        }
    }

    m->blocks_processed++;
}

// ---- Multi-Channel AEC De-Interleaver ----
// Separates interleaved 2-ch stereo (MIC1, MIC2) or 4-ch TDM (MIC1, MIC2, AEC_REF, CH4)
// PCM frames into individual mono channel buffers. Any output pointer may be NULL.
// Returns the number of frames processed (0 on invalid arguments).
static inline size_t oe_es7210_deinterleave_aec(const int16_t *interleaved,
                                                size_t frames,
                                                int channels,
                                                int16_t *out_mic1,
                                                int16_t *out_mic2,
                                                int16_t *out_aec_ref) {
    if (!interleaved || frames == 0 || (channels != 2 && channels != 4)) {
        return 0;
    }
    if (channels == 4) {
        if (out_mic1 && out_mic2 && out_aec_ref) {
            const int16_t *p = interleaved;
            for (size_t i = 0; i < frames; i++, p += 4) {
                out_mic1[i]    = p[0];
                out_mic2[i]    = p[1];
                out_aec_ref[i] = p[2];
            }
        } else {
            if (out_mic1) {
                const int16_t *p = interleaved;
                for (size_t i = 0; i < frames; i++, p += 4) {
                    out_mic1[i] = p[0];
                }
            }
            if (out_mic2) {
                const int16_t *p = interleaved + 1;
                for (size_t i = 0; i < frames; i++, p += 4) {
                    out_mic2[i] = p[0];
                }
            }
            if (out_aec_ref) {
                const int16_t *p = interleaved + 2;
                for (size_t i = 0; i < frames; i++, p += 4) {
                    out_aec_ref[i] = p[0];
                }
            }
        }
    } else {
        if (out_mic1 && out_mic2) {
            const int16_t *p = interleaved;
            for (size_t i = 0; i < frames; i++, p += 2) {
                out_mic1[i] = p[0];
                out_mic2[i] = p[1];
            }
        } else if (out_mic1) {
            const int16_t *p = interleaved;
            for (size_t i = 0; i < frames; i++, p += 2) {
                out_mic1[i] = p[0];
            }
        } else if (out_mic2) {
            const int16_t *p = interleaved + 1;
            for (size_t i = 0; i < frames; i++, p += 2) {
                out_mic2[i] = p[0];
            }
        }
        if (out_aec_ref) {
            memset(out_aec_ref, 0, frames * sizeof(int16_t));
        }
    }
    return frames;
}

#ifdef __cplusplus
}
#endif
