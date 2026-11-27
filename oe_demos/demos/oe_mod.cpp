// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Lightweight 4-channel Amiga ProTracker (.MOD "M.K.") Player & Paula Mixer
#include "oe_mod.h"
#include <string.h>

// Standard ProTracker period table (finetune 0, C-1..B-3 = 36 notes)
static const uint16_t k_pt_periods[36] = {
    856, 808, 762, 720, 678, 640, 604, 570, 538, 508, 480, 453,
    428, 404, 381, 360, 339, 320, 302, 285, 269, 254, 240, 226,
    214, 202, 190, 180, 170, 160, 151, 143, 135, 127, 120, 113
};

// 32-entry sine table (0..255) for 4xy vibrato
static const uint8_t k_vib_sine[32] = {
      0,  24,  49,  74,  97, 120, 141, 161,
    180, 197, 212, 224, 235, 244, 250, 253,
    255, 253, 250, 244, 235, 224, 212, 197,
    180, 161, 141, 120,  97,  74,  49,  24
};

static inline uint16_t rd_be16(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static inline uint32_t period_to_inc_q16(const oe_mod_player_t *p, uint16_t period) {
    if (period < 54) period = 54;
    // Fast 32-bit divide using precomputed paula_div = (3546895ULL << 16) / out_sr
    return p->paula_div / (uint32_t)period;
}

static uint16_t arpeggio_period(uint16_t base_period, uint8_t semitones) {
    if (semitones == 0 || base_period == 0) return base_period;
    int best = 0;
    int best_d = 99999;
    for (int i = 0; i < 36; i++) {
        int d = (int)k_pt_periods[i] - (int)base_period;
        if (d < 0) d = -d;
        if (d < best_d) {
            best_d = d;
            best = i;
        }
    }
    int idx = best + (int)semitones;
    if (idx > 35) idx = 35;
    return k_pt_periods[idx];
}

static void mod_update_tick_len(oe_mod_player_t *p) {
    uint32_t bpm = p->bpm ? p->bpm : 125;
    p->tick_samples = (p->sample_rate * 5u) / (2u * bpm);
    if (p->tick_samples < 64u) p->tick_samples = 64u;
}

bool oe_mod_load(oe_mod_player_t *p, const uint8_t *data, size_t size, uint32_t sample_rate) {
    if (!p || !data || size < 1084u || sample_rate < 4000u) return false;
    memset(p, 0, sizeof(*p));

    // Validate 4-channel ProTracker magic at offset 1080
    const uint8_t *tag = data + 1080;
    bool ok_tag = (memcmp(tag, "M.K.", 4) == 0 || memcmp(tag, "M!K!", 4) == 0 ||
                   memcmp(tag, "4CHN", 4) == 0 || memcmp(tag, "FLT4", 4) == 0);
    if (!ok_tag) return false;

    p->mod_data    = data;
    p->mod_size    = size;
    p->sample_rate = sample_rate;
    p->paula_div   = (uint32_t)((3546895ULL << 16) / (uint64_t)sample_rate);
    p->song_len    = data[950];
    if (p->song_len == 0 || p->song_len > 128) p->song_len = 1;
    p->order       = data + 952;

    uint8_t max_pat = 0;
    for (int i = 0; i < 128; i++) {
        if (p->order[i] > max_pat) max_pat = p->order[i];
    }
    if (max_pat >= 128) return false;
    p->num_patterns = (uint16_t)(max_pat + 1);
    if (p->num_patterns == 0) return false;
    p->patterns     = data + 1084;

    size_t pat_bytes = (size_t)p->num_patterns * 1024u;
    size_t smp_off   = 1084u + pat_bytes;
    if (smp_off > size) return false;

    for (int i = 0; i < 31; i++) {
        const uint8_t *sh = data + 20 + i * 30;
        uint32_t len_b  = (uint32_t)rd_be16(sh + 22) * 2u;
        int8_t   ft     = (int8_t)(sh[24] & 0x0F);
        if (ft >= 8) ft -= 16;
        uint8_t  vol    = sh[25];
        if (vol > 64) vol = 64;
        uint32_t lstart = (uint32_t)rd_be16(sh + 26) * 2u;
        uint32_t llen   = (uint32_t)rd_be16(sh + 28) * 2u;

        if (len_b > 0) {
            if (len_b > size - smp_off) break;
            uint32_t eff_len = (len_b > 65535u) ? 65535u : len_b;
            oe_mod_sample_t *s = &p->samples[i];
            s->data       = (const int8_t *)(data + smp_off);
            s->length     = eff_len;
            s->volume     = vol;
            s->finetune   = ft;
            if (llen > 2u && lstart + llen <= eff_len) {
                s->loop_start = lstart;
                s->loop_len   = llen;
            } else {
                s->loop_start = 0;
                s->loop_len   = 0;
            }
            smp_off += len_b;
        }
    }

    p->loaded = true;
    oe_mod_reset(p);
    return true;
}

void oe_mod_reset(oe_mod_player_t *p) {
    if (!p || !p->loaded) return;
    memset(p->ch, 0, sizeof(p->ch));
    p->speed          = 6;
    p->bpm            = 125;
    p->order_pos      = 0;
    p->row            = 0;
    p->tick           = 0;
    p->sample_in_tick = 0;
    p->lp_state       = 0;
    p->total_rows     = 0;
    p->energy         = 128;
    mod_update_tick_len(p);
}

static void mod_process_row(oe_mod_player_t *p) {
    uint8_t pat_idx = p->order[p->order_pos];
    if (pat_idx >= p->num_patterns) pat_idx = 0;
    const uint8_t *row_ptr = p->patterns + (size_t)pat_idx * 1024u + (size_t)p->row * 16u;

    int jump_order = -1;
    int break_row  = -1;

    for (int c = 0; c < 4; c++) {
        const uint8_t *cell = row_ptr + c * 4;
        uint8_t  smp = (uint8_t)((cell[0] & 0xF0) | (cell[2] >> 4));
        uint16_t per = (uint16_t)(((uint16_t)(cell[0] & 0x0F) << 8) | cell[1]);
        uint8_t  eff = (uint8_t)(cell[2] & 0x0F);
        uint8_t  prm = cell[3];

        oe_mod_chan_t *ch = &p->ch[c];
        ch->effect = eff;
        ch->param  = prm;

        if (smp >= 1 && smp <= 31) {
            ch->sample_idx = smp;
            ch->volume     = p->samples[smp - 1].volume;
        }

        if (per > 0) {
            if (eff == 0x3) {
                ch->target_period = per;
            } else {
                ch->period  = per;
                ch->pos_q16 = (eff == 0x9) ? ((uint32_t)prm << 24) : 0u;
                ch->vib_pos = 0;
                if (ch->sample_idx >= 1 && p->samples[ch->sample_idx - 1].data) {
                    ch->active  = true;
                    ch->inc_q16 = period_to_inc_q16(p, ch->period);
                }
            }
        }

        // Tick-0 effects
        switch (eff) {
            case 0x3:
                if (prm) ch->porta_speed = prm;
                break;
            case 0x4:
                if (prm >> 4)   ch->vib_speed = (uint8_t)(prm >> 4);
                if (prm & 0x0F) ch->vib_depth = (uint8_t)(prm & 0x0F);
                break;
            case 0xB:
                jump_order = prm;
                break;
            case 0xC:
                ch->volume = (prm > 64) ? 64 : prm;
                break;
            case 0xD:
                break_row = (int)((prm >> 4) * 10 + (prm & 0x0F));
                if (break_row > 63) break_row = 0;
                break;
            case 0xF:
                if (prm > 0) {
                    if (prm < 32) {
                        p->speed = prm;
                    } else {
                        p->bpm = prm;
                        mod_update_tick_len(p);
                    }
                }
                break;
            default:
                break;
        }
    }

    p->total_rows++;
    if (jump_order >= 0) {
        p->order_pos = (uint8_t)(jump_order % p->song_len);
        p->row       = (uint8_t)(break_row >= 0 ? break_row : 0);
    } else if (break_row >= 0) {
        p->order_pos = (uint8_t)((p->order_pos + 1) % p->song_len);
        p->row       = (uint8_t)break_row;
    } else {
        p->row++;
        if (p->row >= 64) {
            p->row       = 0;
            p->order_pos = (uint8_t)((p->order_pos + 1) % p->song_len);
        }
    }
}

static void mod_process_tick_effects(oe_mod_player_t *p) {
    for (int c = 0; c < 4; c++) {
        oe_mod_chan_t *ch = &p->ch[c];
        if (!ch->active || ch->period == 0) continue;
        uint16_t eff_per = ch->period;

        switch (ch->effect) {
            case 0x0: // Arpeggio
                if (ch->param) {
                    uint8_t step = (uint8_t)(p->tick % 3);
                    uint8_t semi = (step == 1) ? (uint8_t)(ch->param >> 4)
                                 : (step == 2) ? (uint8_t)(ch->param & 0x0F) : 0;
                    eff_per = arpeggio_period(ch->period, semi);
                }
                break;
            case 0x1: // Portamento up
                ch->period = (ch->period > ch->param + 113) ? (uint16_t)(ch->period - ch->param) : 113;
                eff_per = ch->period;
                break;
            case 0x2: // Portamento down
                ch->period = (uint16_t)(ch->period + ch->param);
                if (ch->period > 856) ch->period = 856;
                eff_per = ch->period;
                break;
            case 0x3: // Tone portamento
                if (ch->target_period) {
                    if (ch->period < ch->target_period) {
                        ch->period = (uint16_t)(ch->period + ch->porta_speed);
                        if (ch->period > ch->target_period) ch->period = ch->target_period;
                    } else if (ch->period > ch->target_period) {
                        ch->period = (ch->period > ch->porta_speed) ? (uint16_t)(ch->period - ch->porta_speed) : ch->target_period;
                        if (ch->period < ch->target_period) ch->period = ch->target_period;
                    }
                    eff_per = ch->period;
                }
                break;
            case 0x4: { // Vibrato
                uint8_t idx = (uint8_t)(ch->vib_pos & 31);
                int delta = ((int)k_vib_sine[idx] * (int)ch->vib_depth) >> 7;
                if (ch->vib_pos & 32) delta = -delta;
                int np = (int)ch->period + delta;
                if (np < 113) np = 113; else if (np > 856) np = 856;
                eff_per = (uint16_t)np;
                ch->vib_pos = (uint8_t)((ch->vib_pos + ch->vib_speed) & 63);
                break;
            }
            case 0xA: { // Volume slide
                uint8_t up = (uint8_t)(ch->param >> 4);
                uint8_t dn = (uint8_t)(ch->param & 0x0F);
                int v = (int)ch->volume + (int)up - (int)dn;
                if (v < 0) v = 0; else if (v > 64) v = 64;
                ch->volume = (uint8_t)v;
                break;
            }
            case 0xE: // Extended E9x retrig
                if ((ch->param >> 4) == 0x9) {
                    uint8_t rt = (uint8_t)(ch->param & 0x0F);
                    if (rt > 0 && (p->tick % rt) == 0) {
                        ch->pos_q16 = 0;
                    }
                }
                break;
            default:
                break;
        }
        ch->inc_q16 = period_to_inc_q16(p, eff_per);
    }
}

void oe_mod_render_i16(oe_mod_player_t *p, int16_t *out, size_t count) {
    if (!p || !p->loaded || !out) {
        if (out) memset(out, 0, count * sizeof(int16_t));
        return;
    }

    uint64_t abs_sum = 0;
    for (size_t i = 0; i < count; i++) {
        if (p->sample_in_tick == 0) {
            if (p->tick == 0) {
                mod_process_row(p);
            } else {
                mod_process_tick_effects(p);
            }
        }

        // Mix 4 Amiga Paula channels with linear interpolation
        int32_t mix = 0;
        for (int c = 0; c < 4; c++) {
            oe_mod_chan_t *ch = &p->ch[c];
            if (!ch->active || ch->sample_idx == 0) continue;
            const oe_mod_sample_t *s = &p->samples[ch->sample_idx - 1];
            if (!s->data || s->length == 0) {
                ch->active = false;
                continue;
            }
            uint32_t idx = ch->pos_q16 >> 16;
            if (idx >= s->length) {
                if (s->loop_len > 2u) {
                    uint32_t over = idx - s->loop_start;
                    idx = s->loop_start + (over % s->loop_len);
                    ch->pos_q16 = (idx << 16) | (ch->pos_q16 & 0xFFFFu);
                } else {
                    ch->active = false;
                    continue;
                }
            }
            uint32_t next_idx = idx + 1u;
            if (next_idx >= s->length) {
                next_idx = (s->loop_len > 2u) ? s->loop_start : idx;
            }
            int32_t s0   = s->data[idx];
            int32_t s1   = s->data[next_idx];
            int32_t frac = (int32_t)((ch->pos_q16 >> 8) & 0xFFu);
            int32_t smp  = s0 + (((s1 - s0) * frac) >> 8);
            mix += smp * (int32_t)ch->volume; // max per channel: +/- 128*64 = +/- 8192

            ch->pos_q16 += ch->inc_q16;
            if (s->loop_len > 2u) {
                uint32_t lend = s->loop_start + s->loop_len;
                uint32_t cur  = ch->pos_q16 >> 16;
                if (cur >= lend) {
                    uint32_t wrapped = s->loop_start + ((cur - s->loop_start) % s->loop_len);
                    ch->pos_q16 = (wrapped << 16) | (ch->pos_q16 & 0xFFFFu);
                }
            }
        }

        // Warm Amiga A500 Paula 1-pole LPF (alpha ~ 0.62 @ 22 kHz) + headroom gain
        int32_t scaled = (mix * 3) >> 1; // 4 channels * 8192 -> soft-clipped into int16
        p->lp_state += ((scaled - p->lp_state) * 160) >> 8;
        int32_t y = p->lp_state;
        if (y > 30000)       y = 30000 + ((y - 30000) >> 2);
        else if (y < -30000) y = -30000 + ((y + 30000) >> 2);
        if (y > 32767)       y = 32767;
        else if (y < -32768) y = -32768;

        out[i] = (int16_t)y;
        abs_sum += (uint32_t)(y < 0 ? -y : y);

        p->sample_in_tick++;
        if (p->sample_in_tick >= p->tick_samples) {
            p->sample_in_tick = 0;
            p->tick++;
            if (p->tick >= p->speed) {
                p->tick = 0;
            }
        }
    }

    if (count > 0) {
        uint32_t avg = (uint32_t)(abs_sum / count);
        uint32_t e = (avg * 255u) / 10000u;
        if (e > 255u) e = 255u;
        p->energy = (uint8_t)e;
    }
}
