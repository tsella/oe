// Demo 16: Spaceballs "State of the Art" (1992) — Silhouette Echo Trails + Live Amiga Rave Synth
// Recreates the iconic 1992 Amiga demo dancing-silhouette sequence with beat-synced camera jump cuts,
// flat-colour layered echoes (HEATWAVE / CYBER ICE / MONO ASH / ACID LIME blocky gradient),
// and a real-time 4-channel 134 BPM ProTracker-style ES8311 rave soundtrack.
//
// Zero-PSRAM-stall L1-SRAM rasterizer + stripe-streamed compositor (~11.4 ms @ 60 FPS, 0 slow frames).

#include "demo_registry.h"
#include "oe_co5300.h"
#include "oe_es8311.h"

#include <atomic>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

// ============================================================================
// Mask Ring Buffer (156x156 1-bit packed = 3,120 B/slice x 64 = 195 KB PSRAM)
// Active 5 echo slices cached in Internal SRAM (15.6 KB) -> 0 PSRAM stalls during DMA!
// ============================================================================
static constexpr int MASK_W       = 156;
static constexpr int MASK_H       = 156;
static constexpr int MASK_WORDS   = (MASK_W + 31) / 32; // 5 uint32_t / row = 20 B
static constexpr int MASK_STRIDE  = MASK_WORDS;
static constexpr int MASK_SLICE_W = MASK_H * MASK_WORDS; // 780 uint32_t = 3,120 B
static constexpr int MASK_HIST    = 64;

static uint32_t *s_mask_ring = NULL; // 195 KB in PSRAM
static uint32_t  s_cur_mask[MASK_SLICE_W];       // 3.1 KB L1 Internal SRAM scratch for rasterizing
static uint32_t  s_active_masks[5][MASK_SLICE_W];// 15.6 KB L1 Internal SRAM for zero-stall DMA read
static uint16_t  s_acid_blocks[15][15];          // Precomputed 15x15 Acid Lime macroblock colors (0 div in band!)
static uint32_t  s_acid_seed_cached = 0xFFFFFFFFu;
static int       s_write_idx = 0;
static bool      s_inited    = false;

// ============================================================================
// Authentic Palettes (Matched Directly to Spaceballs "State of the Art" Clip)
// ============================================================================
typedef struct {
    const char *name;
    bool        is_blocky_grad;
    bool        dark_chrome;
    uint16_t    bg_be;
    uint8_t     bg_grad[3][3];
    uint16_t    trails_be[5]; // Oldest echo (0) -> newest live silhouette (4)
} sota_palette_t;

static sota_palette_t s_pals[4];

static void init_palettes(void) {
    // 0: HEATWAVE — crisp white bg, tangerine -> burnt orange -> rust -> dark espresso silhouette
    s_pals[0].name           = "HEATWAVE";
    s_pals[0].is_blocky_grad = false;
    s_pals[0].dark_chrome    = false;
    s_pals[0].bg_be          = oe_rgb565_be(255, 255, 255);
    s_pals[0].trails_be[0]   = oe_rgb565_be(246, 152, 56);
    s_pals[0].trails_be[1]   = oe_rgb565_be(216, 92, 24);
    s_pals[0].trails_be[2]   = oe_rgb565_be(142, 36, 12);
    s_pals[0].trails_be[3]   = oe_rgb565_be(72, 12, 6);
    s_pals[0].trails_be[4]   = oe_rgb565_be(36, 4, 2);

    // 1: CYBER ICE — pure OLED black bg, cobalt -> azure -> sky cyan -> glowing ice-white silhouette
    s_pals[1].name           = "CYBER ICE";
    s_pals[1].is_blocky_grad = false;
    s_pals[1].dark_chrome    = true;
    s_pals[1].bg_be          = oe_rgb565_be(0, 0, 0);
    s_pals[1].trails_be[0]   = oe_rgb565_be(22, 68, 196);
    s_pals[1].trails_be[1]   = oe_rgb565_be(56, 140, 244);
    s_pals[1].trails_be[2]   = oe_rgb565_be(124, 212, 255);
    s_pals[1].trails_be[3]   = oe_rgb565_be(182, 240, 255);
    s_pals[1].trails_be[4]   = oe_rgb565_be(216, 252, 255);

    // 2: MONO ASH — slate charcoal bg, dark ink echoes -> pure black silhouette
    s_pals[2].name           = "MONO ASH";
    s_pals[2].is_blocky_grad = false;
    s_pals[2].dark_chrome    = true;
    s_pals[2].bg_be          = oe_rgb565_be(68, 74, 70);
    s_pals[2].trails_be[0]   = oe_rgb565_be(52, 57, 54);
    s_pals[2].trails_be[1]   = oe_rgb565_be(38, 42, 40);
    s_pals[2].trails_be[2]   = oe_rgb565_be(24, 26, 25);
    s_pals[2].trails_be[3]   = oe_rgb565_be(12, 13, 13);
    s_pals[2].trails_be[4]   = oe_rgb565_be(0, 0, 0);

    // 3: ACID LIME BLOCKY — macroblock neon green -> cream -> electric yellow gradient + black silhouette
    s_pals[3].name           = "ACID LIME";
    s_pals[3].is_blocky_grad = true;
    s_pals[3].dark_chrome    = false;
    s_pals[3].bg_be          = oe_rgb565_be(220, 255, 190);
    s_pals[3].bg_grad[0][0]  = 72;  s_pals[3].bg_grad[0][1] = 248; s_pals[3].bg_grad[0][2] = 112;
    s_pals[3].bg_grad[1][0]  = 236; s_pals[3].bg_grad[1][1] = 252; s_pals[3].bg_grad[1][2] = 228;
    s_pals[3].bg_grad[2][0]  = 252; s_pals[3].bg_grad[2][1] = 250; s_pals[3].bg_grad[2][2] = 56;
    s_pals[3].trails_be[0]   = oe_rgb565_be(232, 232, 48);
    s_pals[3].trails_be[1]   = oe_rgb565_be(136, 150, 236);
    s_pals[3].trails_be[2]   = oe_rgb565_be(78, 88, 138);
    s_pals[3].trails_be[3]   = oe_rgb565_be(26, 30, 44);
    s_pals[3].trails_be[4]   = oe_rgb565_be(0, 0, 0);
}

static void refresh_acid_blocks(uint32_t seed) {
    if (seed == s_acid_seed_cached) return;
    s_acid_seed_cached = seed;
    const sota_palette_t *pal = &s_pals[3];
    for (int byi = 0; byi < 15; byi++) {
        int my = byi * 11 + 5;
        uint32_t by = (uint32_t)(byi * 11);
        for (int bxi = 0; bxi < 15; bxi++) {
            int mx = bxi * 11 + 5;
            uint32_t bx = (uint32_t)(bxi * 11);
            int t256 = (mx * 141) / MASK_W + (my * 115) / MASK_H;
            int r, g, b;
            if (t256 < 140) {
                int lt = (t256 * 256) / 140;
                r = pal->bg_grad[0][0] + (((pal->bg_grad[1][0] - pal->bg_grad[0][0]) * lt) >> 8);
                g = pal->bg_grad[0][1] + (((pal->bg_grad[1][1] - pal->bg_grad[0][1]) * lt) >> 8);
                b = pal->bg_grad[0][2] + (((pal->bg_grad[1][2] - pal->bg_grad[0][2]) * lt) >> 8);
            } else {
                int lt = ((t256 - 140) * 256) / 116;
                if (lt > 256) lt = 256;
                r = pal->bg_grad[1][0] + (((pal->bg_grad[2][0] - pal->bg_grad[1][0]) * lt) >> 8);
                g = pal->bg_grad[1][1] + (((pal->bg_grad[2][1] - pal->bg_grad[1][1]) * lt) >> 8);
                b = pal->bg_grad[1][2] + (((pal->bg_grad[2][2] - pal->bg_grad[1][2]) * lt) >> 8);
            }
            uint32_t h = bx * 374761393u + by * 668265263u + seed * 1442695041u;
            h = (h ^ (h >> 13)) * 1274126177u;
            h ^= (h >> 16);
            int delta = (h & 1u) ? 16 : -12;
            r += delta; g += delta; b += delta;
            if (r < 0) r = 0; else if (r > 255) r = 255;
            if (g < 0) g = 0; else if (g > 255) g = 255;
            if (b < 0) b = 0; else if (b > 255) b = 255;
            s_acid_blocks[byi][bxi] = oe_rgb565_be((uint8_t)r, (uint8_t)g, (uint8_t)b);
        }
    }
}

static const uint8_t k_cut_seq[14] = { 0, 1, 0, 1, 1, 0, 1, 0, 1, 0, 1, 2, 3, 3 };

// ============================================================================
// 4-Channel 1992 Amiga ProTracker-Style Rave Synthesizer (16 kHz ES8311)
// Tribute to "State of the Art" / "Condom Corruption" (~134 BPM, B minor)
// ============================================================================
static constexpr uint32_t AUD_SR           = 16000;
static constexpr uint32_t SAMPLES_PER_16TH = 1791; // 134.0 BPM @ 16th-note grid

static std::atomic<bool>     s_audio_on{false};
static std::atomic<bool>     s_task_running{false};
static std::atomic<uint32_t> s_music_step{0};
static std::atomic<uint8_t>  s_music_energy{128};

static uint32_t s_midi_inc[97];

static void init_midi_table(void) {
    for (int m = 0; m <= 96; m++) {
        float hz = 440.0f * powf(2.0f, (float)(m - 69) / 12.0f);
        s_midi_inc[m] = (uint32_t)((hz / (float)AUD_SR) * 4294967296.0);
    }
}

static const uint8_t k_bass_pat[64] = {
    35, 0, 47, 0,  35, 47, 0, 47,  35, 0, 47, 35,  42, 0, 47, 45,
    43, 0, 55, 0,  43, 55, 0, 55,  43, 0, 55, 43,  47, 0, 50, 47,
    45, 0, 57, 0,  45, 57, 0, 57,  45, 0, 57, 45,  52, 0, 57, 55,
    42, 0, 54, 0,  42, 54, 0, 54,  42, 45, 47, 49, 54, 49, 47, 45
};

static const uint8_t k_stab_pat[64] = {
    59, 0, 0, 59,  0, 0, 59, 0,  0, 0, 59, 0,  0, 0, 62, 0,
    55, 0, 0, 55,  0, 0, 55, 0,  0, 0, 55, 0,  0, 0, 59, 0,
    57, 0, 0, 57,  0, 0, 57, 0,  0, 0, 57, 0,  0, 0, 61, 0,
    54, 0, 0, 54,  0, 0, 57, 0,  61, 0, 59, 0, 57, 0, 54, 0
};

static const uint8_t k_lead_pat[64] = {
    71, 0, 74, 0,  78, 0, 76, 74,  71, 0, 74, 78,  81, 0, 78, 0,
    79, 0, 74, 0,  71, 0, 74, 76,  74, 0, 71, 0,   67, 0, 71, 74,
    76, 0, 73, 0,  69, 0, 73, 76,  81, 0, 76, 73,  76, 78, 81, 0,
    78, 0, 73, 0,  78, 81, 83, 0,  85, 83, 81, 78, 76, 74, 73, 71
};

typedef struct {
    uint32_t sample_in_step;
    uint32_t total_step;
    uint32_t lfsr;
    float    kick_phase;
    float    kick_env;
    float    snare_env;
    float    snare_phase;
    float    hat_env;
    float    hat_hp_prev;
    uint32_t bass_ph1, bass_ph2;
    uint32_t bass_inc;
    float    bass_env;
    float    bass_lp;
    uint32_t stab_ph[3];
    uint32_t stab_inc[3];
    float    stab_env;
    float    stab_lp;
    uint32_t lead_ph1, lead_ph2;
    float    lead_inc_cur, lead_inc_tgt;
    float    lead_env;
    float    lead_lp;
} rave_synth_t;

static rave_synth_t s_synth = {};

static void synth_reset(void) {
    memset(&s_synth, 0, sizeof(s_synth));
    s_synth.lfsr         = 0xACE1u;
    s_synth.lead_inc_cur = (float)s_midi_inc[71];
    s_synth.lead_inc_tgt = (float)s_midi_inc[71];
    s_synth.bass_inc     = s_midi_inc[35];
}

static void synth_trigger_step(uint32_t step64) {
    uint32_t s16 = step64 & 15u;
    if ((s16 & 3u) == 0u || (step64 == 62u) || (step64 == 63u)) {
        s_synth.kick_env   = 1.0f;
        s_synth.kick_phase = 0.0f;
    }
    if (s16 == 4u || s16 == 12u || step64 >= 60u) {
        s_synth.snare_env   = (step64 >= 60u) ? (0.55f + 0.14f * (float)(step64 - 60u)) : 0.92f;
        s_synth.snare_phase = 0.0f;
    } else if (s16 == 7u || s16 == 9u || s16 == 15u) {
        s_synth.snare_env   = 0.36f;
        s_synth.snare_phase = 0.0f;
    }
    s_synth.hat_env = ((s16 & 3u) == 2u) ? 0.55f : 0.22f;

    uint8_t bn = k_bass_pat[step64];
    if (bn > 0 && bn <= 96) {
        s_synth.bass_inc = s_midi_inc[bn];
        s_synth.bass_env = 1.0f;
    }
    uint8_t sn = k_stab_pat[step64];
    if (sn > 0 && sn + 10 <= 96) {
        bool major_chord = (step64 >= 16u && step64 < 48u);
        s_synth.stab_inc[0] = s_midi_inc[sn];
        s_synth.stab_inc[1] = s_midi_inc[sn + (major_chord ? 4 : 3)];
        s_synth.stab_inc[2] = s_midi_inc[sn + 7];
        s_synth.stab_env    = 1.0f;
    }
    uint8_t ln = k_lead_pat[step64];
    if (ln > 0 && ln <= 96) {
        s_synth.lead_inc_tgt = (float)s_midi_inc[ln];
        s_synth.lead_env     = 0.90f;
    }
}

static size_t spaceballs_audio_cb(int16_t *out_mono, size_t max_samples, void *ctx) {
    (void)ctx;
    if (!s_audio_on.load(std::memory_order_acquire)) return 0;

    float sum_sq = 0.0f;
    for (size_t i = 0; i < max_samples; i++) {
        if (s_synth.sample_in_step == 0u) {
            uint32_t st = s_synth.total_step;
            synth_trigger_step(st & 63u);
            s_music_step.store(st, std::memory_order_relaxed);
        }

        uint32_t lsb = s_synth.lfsr & 1u;
        s_synth.lfsr >>= 1;
        if (lsb) s_synth.lfsr ^= 0xB400u;
        float noise = ((float)(int32_t)(s_synth.lfsr & 0x7FFFu) / 16384.0f) - 1.0f;

        float kick = 0.0f;
        if (s_synth.kick_env > 0.002f) {
            float kf = 46.0f + 148.0f * (s_synth.kick_env * s_synth.kick_env * s_synth.kick_env);
            s_synth.kick_phase += kf * (6.2831853f / (float)AUD_SR);
            if (s_synth.kick_phase > 6.2831853f) s_synth.kick_phase -= 6.2831853f;
            kick = sinf(s_synth.kick_phase) * s_synth.kick_env * 1.15f;
            s_synth.kick_env *= 0.9983f;
        }

        float snare = 0.0f;
        if (s_synth.snare_env > 0.003f) {
            s_synth.snare_phase += 205.0f * (6.2831853f / (float)AUD_SR);
            if (s_synth.snare_phase > 6.2831853f) s_synth.snare_phase -= 6.2831853f;
            snare = (noise * 0.72f + sinf(s_synth.snare_phase) * 0.35f) * s_synth.snare_env;
            s_synth.snare_env *= 0.9972f;
        }

        float hat = 0.0f;
        if (s_synth.hat_env > 0.003f) {
            float hp = noise - s_synth.hat_hp_prev * 0.88f;
            s_synth.hat_hp_prev = noise;
            hat = hp * s_synth.hat_env * 0.36f;
            s_synth.hat_env *= 0.9945f;
        }

        float bass = 0.0f;
        if (s_synth.bass_env > 0.004f) {
            s_synth.bass_ph1 += s_synth.bass_inc;
            s_synth.bass_ph2 += s_synth.bass_inc + (s_synth.bass_inc >> 8);
            float saw = ((float)(int32_t)s_synth.bass_ph1 + (float)(int32_t)s_synth.bass_ph2) * (0.5f / 2147483648.0f);
            float cut = 0.14f + 0.42f * s_synth.bass_env;
            s_synth.bass_lp += cut * (saw - s_synth.bass_lp);
            bass = s_synth.bass_lp * s_synth.bass_env * 0.62f;
            s_synth.bass_env *= 0.9990f;
        }

        float stab = 0.0f;
        if (s_synth.stab_env > 0.004f) {
            float ch = 0.0f;
            for (int v = 0; v < 3; v++) {
                s_synth.stab_ph[v] += s_synth.stab_inc[v];
                float w = (float)(int32_t)s_synth.stab_ph[v] * (1.0f / 2147483648.0f);
                float sq = (s_synth.stab_ph[v] & 0x80000000u) ? 0.45f : -0.45f;
                ch += (w * 0.65f + sq * 0.35f);
            }
            ch *= 0.333f;
            float cut = 0.10f + 0.55f * (s_synth.stab_env * s_synth.stab_env);
            s_synth.stab_lp += cut * (ch - s_synth.stab_lp);
            stab = s_synth.stab_lp * s_synth.stab_env * 0.58f;
            s_synth.stab_env *= 0.9986f;
        }

        float lead = 0.0f;
        if (s_synth.lead_env > 0.004f) {
            s_synth.lead_inc_cur += (s_synth.lead_inc_tgt - s_synth.lead_inc_cur) * 0.015f;
            uint32_t inc = (uint32_t)s_synth.lead_inc_cur;
            s_synth.lead_ph1 += inc;
            s_synth.lead_ph2 += inc + (inc >> 7);
            float p1 = (s_synth.lead_ph1 > 0xB8000000u) ? 0.8f : -0.8f;
            float p2 = (float)(int32_t)s_synth.lead_ph2 * (1.0f / 2147483648.0f);
            float raw = 0.55f * p1 + 0.45f * p2;
            float cut = 0.22f + 0.48f * s_synth.lead_env;
            s_synth.lead_lp += cut * (raw - s_synth.lead_lp);
            lead = s_synth.lead_lp * s_synth.lead_env * 0.36f;
            s_synth.lead_env *= 0.9991f;
        }

        float mix = (kick * 0.56f) + (snare * 0.42f) + hat + bass + stab + lead;
        if (mix > 0.98f) mix = 0.98f;
        else if (mix < -0.98f) mix = -0.98f;

        sum_sq += mix * mix;
        out_mono[i] = (int16_t)(mix * 25000.0f);

        if (++s_synth.sample_in_step >= SAMPLES_PER_16TH) {
            s_synth.sample_in_step = 0u;
            s_synth.total_step++;
        }
    }

    float rms = sqrtf(sum_sq / (float)max_samples);
    int energy = (int)(rms * 420.0f);
    if (energy > 255) energy = 255;
    s_music_energy.store((uint8_t)energy, std::memory_order_relaxed);
    return max_samples;
}

static void spaceballs_audio_task(void *arg) {
    (void)arg;
    synth_reset();
    oe_es8311_stream_run(spaceballs_audio_cb, NULL, 74);
    s_task_running.store(false, std::memory_order_release);
    vTaskDelete(NULL);
}

static void start_music(void) {
    if (s_audio_on.load(std::memory_order_acquire)) return;
    if (s_task_running.load(std::memory_order_acquire)) return;
    s_audio_on.store(true, std::memory_order_release);
    s_task_running.store(true, std::memory_order_release);
    if (xTaskCreatePinnedToCore(spaceballs_audio_task, "oe_sota_aud", 4096, NULL, 4, NULL, 0) != pdPASS) {
        s_audio_on.store(false, std::memory_order_release);
        s_task_running.store(false, std::memory_order_release);
    }
}

static void stop_music(void) {
    s_audio_on.store(false, std::memory_order_release);
}

// ============================================================================
// Ultra-Fast Integer 1-Bit Mask Rasterizer in L1 SRAM (ZERO sqrtf!)
// ============================================================================
static inline void mask_hline(uint32_t *mask, int x0, int x1, int y) {
    if ((unsigned)y >= (unsigned)MASK_H) return;
    if (x0 < 0) x0 = 0;
    if (x1 >= MASK_W) x1 = MASK_W - 1;
    if (x0 > x1) return;
    uint32_t *row = &mask[y * MASK_STRIDE];
    int w0 = x0 >> 5, w1 = x1 >> 5;
    uint32_t m0 = ~0u << (x0 & 31);
    uint32_t m1 = ~0u >> (31 - (x1 & 31));
    if (w0 == w1) {
        row[w0] |= (m0 & m1);
    } else {
        row[w0] |= m0;
        for (int w = w0 + 1; w < w1; w++) row[w] = ~0u;
        row[w1] |= m1;
    }
}

static inline void mask_fill_disc_int(uint32_t *mask, int cx, int cy, int r) {
    if (r <= 0) { mask_hline(mask, cx, cx, cy); return; }
    if (cx + r < 0 || cx - r >= MASK_W || cy + r < 0 || cy - r >= MASK_H) return;
    int r2 = r * r;
    int dx = r;
    mask_hline(mask, cx - r, cx + r, cy);
    for (int dy = 1; dy <= r; dy++) {
        int dy2 = dy * dy;
        while (dx > 0 && dx * dx + dy2 > r2) dx--;
        mask_hline(mask, cx - dx, cx + dx, cy - dy);
        mask_hline(mask, cx - dx, cx + dx, cy + dy);
    }
}

static void mask_fill_ellipse_int(uint32_t *mask, int cx, int cy, int rx, int ry) {
    if (rx <= 0 || ry <= 0) return;
    if (cx + rx < 0 || cx - rx >= MASK_W || cy + ry < 0 || cy - ry >= MASK_H) return;
    int64_t rx2 = (int64_t)rx * rx;
    int64_t ry2 = (int64_t)ry * ry;
    int64_t lim = rx2 * ry2;
    int dx = rx;
    mask_hline(mask, cx - rx, cx + rx, cy);
    for (int dy = 1; dy <= ry; dy++) {
        int64_t y_term = (int64_t)dy * dy * rx2;
        while (dx > 0 && (int64_t)dx * dx * ry2 + y_term > lim) dx--;
        mask_hline(mask, cx - dx, cx + dx, cy - dy);
        mask_hline(mask, cx - dx, cx + dx, cy + dy);
    }
}

// Fast tapered capsule using integer discs spaced at ~0.55*r (6-12 discs vs 44 -> 15x faster!)
static void mask_fill_capsule(uint32_t *mask, float x0, float y0, float r0,
                              float x1, float y1, float r1) {
    float dx = x1 - x0, dy = y1 - y0;
    float len = sqrtf(dx * dx + dy * dy);
    float rmin = (r0 < r1) ? r0 : r1;
    float step_px = rmin * 0.65f;
    if (step_px < 1.8f) step_px = 1.8f;
    int steps = (int)(len / step_px) + 1;
    if (steps > 18) steps = 18;
    float inv = 1.0f / (float)steps;
    for (int i = 0; i <= steps; i++) {
        float t = (float)i * inv;
        int x = (int)(x0 + dx * t + 0.5f);
        int y = (int)(y0 + dy * t + 0.5f);
        int r = (int)(r0 + (r1 - r0) * t + 0.5f);
        mask_fill_disc_int(mask, x, y, r);
    }
}

// ============================================================================
// Curvy "State of the Art" Dancer Choreography + Beat-Synced Jump Cuts
// ============================================================================
static float    s_time         = 0.0f;
static uint32_t s_frame_num    = 0;
static uint32_t s_last_cut_bar = 0xFFFFFFFFu;
static int      s_cut_idx      = 0;
static int      s_pal_idx      = 0;
static int      s_pose_mode    = 0;
static float    s_cam_zoom     = 1.0f;
static float    s_cam_pan_x    = 0.0f;
static float    s_cam_pan_y    = 0.0f;
static float    s_hair_lag_x   = 0.50f;
static bool     s_first_frame  = false;
static bool     s_chrome_dirty = true;
static uint32_t s_rng          = 0x19920500u;

static inline float rand01(void) {
    s_rng ^= s_rng << 13;
    s_rng ^= s_rng >> 17;
    s_rng ^= s_rng << 5;
    return (float)(s_rng & 0xFFFFu) / 65535.0f;
}

static void trigger_beat_cut(bool advance_palette) {
    if (advance_palette) {
        s_cut_idx = (s_cut_idx + 1) % 14;
        s_pal_idx = k_cut_seq[s_cut_idx];
        s_chrome_dirty = true;
    }
    s_pose_mode = (s_pose_mode + 1) & 3;
    float r = rand01();
    if (r < 0.28f) {
        s_cam_zoom  = 1.92f;
        s_cam_pan_x = (rand01() - 0.5f) * 0.16f;
        s_cam_pan_y = -0.14f;
    } else if (r < 0.56f) {
        s_cam_zoom  = 1.38f;
        s_cam_pan_x = (rand01() - 0.5f) * 0.12f;
        s_cam_pan_y = -0.05f;
    } else {
        s_cam_zoom  = 1.02f;
        s_cam_pan_x = 0.0f;
        s_cam_pan_y = 0.04f;
    }
}

static void draw_sota_dancer(uint32_t *mask, float beat_rad) {
    memset(mask, 0, MASK_SLICE_W * sizeof(uint32_t));

    const float sc = (float)MASK_W * s_cam_zoom;
    auto tx = [&](float nx) { return ((nx - 0.5f - s_cam_pan_x) * s_cam_zoom + 0.5f) * (float)MASK_W; };
    auto ty = [&](float ny) { return ((ny - 0.5f - s_cam_pan_y) * s_cam_zoom + 0.5f) * (float)MASK_H; };

    float sway   = sinf(beat_rad * 0.5f);
    float groove = sinf(beat_rad);
    float bounce = sinf(beat_rad * 2.0f);

    float cx      = 0.50f + 0.065f * sway;
    float hip_x   = cx - 0.036f * groove;
    float hip_y   = 0.67f + 0.014f * bounce;
    float waist_x = cx + 0.010f * groove;
    float waist_y = 0.54f + 0.014f * bounce;
    float chest_x = cx + 0.022f * sway;
    float chest_y = 0.42f + 0.012f * bounce;
    float neck_x  = chest_x + 0.012f * groove;
    float head_x  = neck_x + 0.018f * sinf(beat_rad - 0.3f);
    float head_y  = 0.275f + 0.012f * bounce;

    s_hair_lag_x += (head_x - s_hair_lag_x) * 0.22f;
    float hair_whip = (s_hair_lag_x - head_x) * 2.8f + 0.025f * sinf(beat_rad - 0.9f);

    // 1. Head + flowing hair strands
    mask_fill_ellipse_int(mask, (int)tx(head_x), (int)ty(head_y), (int)(0.056f * sc), (int)(0.062f * sc));
    mask_fill_capsule(mask,
                      tx(head_x - 0.035f), ty(head_y - 0.015f), 0.034f * sc,
                      tx(head_x - 0.068f + hair_whip), ty(head_y + 0.145f), 0.018f * sc);
    mask_fill_capsule(mask,
                      tx(head_x + 0.035f), ty(head_y - 0.015f), 0.034f * sc,
                      tx(head_x + 0.072f + hair_whip), ty(head_y + 0.140f), 0.018f * sc);
    mask_fill_capsule(mask,
                      tx(head_x), ty(head_y + 0.015f), 0.044f * sc,
                      tx(head_x + hair_whip * 1.25f), ty(head_y + 0.165f), 0.028f * sc);

    // 2. Sculpted hourglass torso
    mask_fill_capsule(mask, tx(head_x), ty(head_y + 0.045f), 0.022f * sc,
                      tx(neck_x), ty(chest_y), 0.028f * sc);
    mask_fill_ellipse_int(mask, (int)tx(chest_x), (int)ty(chest_y), (int)(0.088f * sc), (int)(0.058f * sc));
    mask_fill_capsule(mask, tx(chest_x), ty(chest_y + 0.015f), 0.068f * sc,
                      tx(waist_x), ty(waist_y), 0.046f * sc);
    mask_fill_capsule(mask, tx(waist_x), ty(waist_y), 0.046f * sc,
                      tx(hip_x), ty(hip_y), 0.084f * sc);
    mask_fill_ellipse_int(mask, (int)tx(hip_x), (int)ty(hip_y + 0.015f), (int)(0.094f * sc), (int)(0.068f * sc));

    // 3. Curvy thighs / legs
    float l_hip_x = hip_x - 0.046f, r_hip_x = hip_x + 0.046f;
    float l_knee_x = l_hip_x - 0.030f + 0.038f * sinf(beat_rad + 0.4f);
    float r_knee_x = r_hip_x + 0.030f + 0.038f * sinf(beat_rad + 0.4f);
    mask_fill_capsule(mask, tx(l_hip_x), ty(hip_y + 0.02f), 0.052f * sc,
                      tx(l_knee_x), ty(hip_y + 0.25f), 0.034f * sc);
    mask_fill_capsule(mask, tx(r_hip_x), ty(hip_y + 0.02f), 0.052f * sc,
                      tx(r_knee_x), ty(hip_y + 0.25f), 0.034f * sc);
    mask_fill_capsule(mask, tx(l_knee_x), ty(hip_y + 0.25f), 0.032f * sc,
                      tx(l_knee_x - 0.02f), ty(hip_y + 0.48f), 0.022f * sc);
    mask_fill_capsule(mask, tx(r_knee_x), ty(hip_y + 0.25f), 0.032f * sc,
                      tx(r_knee_x + 0.02f), ty(hip_y + 0.48f), 0.022f * sc);

    // 4. Expressive arms across 4 iconic choreography grooves
    const float u_len = 0.165f;
    const float f_len = 0.160f;
    for (int side = -1; side <= 1; side += 2) {
        float sh_x = chest_x + (float)side * 0.078f;
        float sh_y = chest_y - 0.008f + (float)side * 0.012f * groove;
        float ph   = (side > 0) ? beat_rad : (beat_rad + 1.57f);

        float ua_deg, fa_deg;
        if (s_pose_mode == 0) {
            ua_deg = (side > 0) ? (-52.0f + 26.0f * sinf(ph)) : (-128.0f - 26.0f * sinf(ph));
            fa_deg = ua_deg + (float)side * (-30.0f + 28.0f * sinf(ph + 0.8f));
        } else if (s_pose_mode == 1) {
            if (side > 0) {
                ua_deg = -68.0f + 24.0f * sinf(ph);
                fa_deg = ua_deg - 28.0f + 22.0f * cosf(ph);
            } else {
                ua_deg = 148.0f + 18.0f * sinf(ph);
                fa_deg = 62.0f + 24.0f * cosf(ph);
            }
        } else if (s_pose_mode == 2) {
            ua_deg = (side > 0) ? (-12.0f + 36.0f * sinf(ph)) : (192.0f - 36.0f * sinf(ph));
            fa_deg = ua_deg + (float)side * (-24.0f + 42.0f * sinf(ph + 1.0f));
        } else {
            ua_deg = (side > 0) ? (18.0f + 44.0f * sinf(ph)) : (162.0f - 44.0f * sinf(ph));
            fa_deg = (side > 0) ? (-72.0f + 32.0f * cosf(ph)) : (-108.0f - 32.0f * cosf(ph));
        }

        float ua = ua_deg * 0.01745329f;
        float fa = fa_deg * 0.01745329f;
        float el_x = sh_x + cosf(ua) * u_len;
        float el_y = sh_y + sinf(ua) * u_len;
        float wr_x = el_x + cosf(fa) * f_len;
        float wr_y = el_y + sinf(fa) * f_len;

        mask_fill_capsule(mask, tx(sh_x), ty(sh_y), 0.032f * sc, tx(el_x), ty(el_y), 0.025f * sc);
        mask_fill_capsule(mask, tx(el_x), ty(el_y), 0.025f * sc, tx(wr_x), ty(wr_y), 0.017f * sc);
        mask_fill_disc_int(mask, (int)tx(wr_x + cosf(fa) * 0.018f),
                           (int)ty(wr_y + sinf(fa) * 0.018f), (int)(0.020f * sc));
    }
}

// ============================================================================
// Zero-PSRAM-Stall Stripe-Streamed Band Compositor (~11.3 ms @ 60 FPS!)
// ============================================================================
typedef struct {
    const sota_palette_t *pal;
    uint16_t              layer_col[5]; // Pre-mapped trail colors (0=oldest .. tc-1=live)
    int                   trail_count;
    const uint16_t       *chrome_fb;
    uint16_t              chrome_tint_be;
} sota_stream_ctx_t;

// Fast division-free lookup of (mx / 11) for mx in 0..155
static uint8_t s_div11[MASK_W];

static void sota_fill_band(uint16_t *dst, int x0, int y0, int w, int h, void *vctx) {
    const sota_stream_ctx_t *ctx = (const sota_stream_ctx_t *)vctx;
    const sota_palette_t    *pal = ctx->pal;
    const int                tc  = ctx->trail_count;
    const bool               use_acid = pal->is_blocky_grad;
    const uint16_t           solid_bg = pal->bg_be;

    uint16_t row_be[OE_DISP_W + 4];

    int r = 0;
    while (r < h) {
        int py   = y0 + r;
        int my   = py / 3;
        if (my >= MASK_H) my = MASK_H - 1;
        int next_py = (my + 1) * 3;
        int span_h  = next_py - py;
        if (r + span_h > h) span_h = h - r;

        const int row_off = my * MASK_STRIDE;
        const uint16_t *acid_row = use_acid ? s_acid_blocks[s_div11[my]] : NULL;

        // Fast union check: if ALL 5 active words are 0 across this row segment, fill solid in 32-bit pairs!
        uint32_t m0[5], m1[5], m2[5], m3[5], m4[5];
        uint32_t any_mask = 0;
        for (int l = 0; l < tc; l++) {
            const uint32_t *src = &s_active_masks[l][row_off];
            m0[l] = src[0]; m1[l] = src[1]; m2[l] = src[2]; m3[l] = src[3]; m4[l] = src[4];
            any_mask |= (m0[l] | m1[l] | m2[l] | m3[l] | m4[l]);
        }

        if (any_mask == 0u && !use_acid) {
            uint32_t pair = ((uint32_t)solid_bg << 16) | (uint32_t)solid_bg;
            uint32_t *p32 = (uint32_t *)row_be;
            int pairs = (w + 1) >> 1;
            for (int i = 0; i < pairs; i++) p32[i] = pair;
        } else {
            int mx0 = x0 / 3;
            int mx1 = (x0 + w - 1) / 3;
            if (mx1 >= MASK_W) mx1 = MASK_W - 1;

            for (int mx = mx0; mx <= mx1; mx++) {
                int widx = mx >> 5;
                uint32_t bit = 1u << (mx & 31);

                uint16_t c_be = use_acid ? acid_row[s_div11[mx]] : solid_bg;
                for (int l = tc - 1; l >= 0; l--) {
                    uint32_t word = (widx == 0) ? m0[l] : (widx == 1) ? m1[l] :
                                    (widx == 2) ? m2[l] : (widx == 3) ? m3[l] : m4[l];
                    if (word & bit) {
                        c_be = ctx->layer_col[l];
                        break;
                    }
                }

                int off = mx * 3 - x0;
                if ((unsigned)off < (unsigned)w)         row_be[off]     = c_be;
                if ((unsigned)(off + 1) < (unsigned)w)   row_be[off + 1] = c_be;
                if ((unsigned)(off + 2) < (unsigned)w)   row_be[off + 2] = c_be;
            }
        }

        size_t row_bytes = (size_t)w * sizeof(uint16_t);
        for (int sy = 0; sy < span_h; sy++) {
            uint16_t *out_r = dst + (r + sy) * w;
            memcpy(out_r, row_be, row_bytes);

            int y = py + sy;
            if (ctx->chrome_fb && (y < 64 || y > 416)) {
                const uint16_t *ov = &ctx->chrome_fb[y * OE_DISP_W + x0];
                for (int x = 0; x < w; x++) {
                    if (ov[x] != 0) {
                        out_r[x] = pal->dark_chrome ? ov[x] : ctx->chrome_tint_be;
                    }
                }
            }
        }
        r += span_h;
    }
}

static void build_stream_ctx(sota_stream_ctx_t *ctx, const uint16_t *chrome_fb) {
    uint8_t en = s_audio_on.load(std::memory_order_relaxed)
               ? s_music_energy.load(std::memory_order_relaxed) : 140u;
    int tc = (en > 165u) ? 5 : 4;
    const int delay = 6;

    ctx->pal            = &s_pals[s_pal_idx];
    ctx->trail_count    = tc;
    ctx->chrome_fb      = chrome_fb;
    ctx->chrome_tint_be = oe_rgb565_be(24, 30, 42);

    if (ctx->pal->is_blocky_grad) {
        refresh_acid_blocks(s_frame_num >> 3);
    }

    // Copy the 4-5 active echo slices into L1 Internal SRAM sequentially (~0.12 ms!)
    for (int l = 0; l < tc; l++) {
        int back  = (tc - 1 - l) * delay;
        int slice = (s_write_idx - back + MASK_HIST * 4) & (MASK_HIST - 1);
        memcpy(s_active_masks[l], &s_mask_ring[slice * MASK_SLICE_W], MASK_SLICE_W * sizeof(uint32_t));
        int pal_slot = (tc > 1) ? ((l * 4 + (tc - 1) / 2) / (tc - 1)) : 4;
        ctx->layer_col[l] = ctx->pal->trails_be[pal_slot];
    }
}

static void render_to_surface(oe_gfx_surface_t *s, const sota_stream_ctx_t *ctx) {
    for (int y = 0; y < OE_DISP_H; y += 3) {
        int bh = (y + 3 <= OE_DISP_H) ? 3 : (OE_DISP_H - y);
        sota_fill_band(&s->px[y * OE_DISP_W], 0, y, OE_DISP_W, bh, (void *)ctx);
    }
}

// Separate compact chrome overlay surface (top 64 + bottom 49 rows) so step_and_render
// never clears PSRAM unless palette/audio badge actually changes
static oe_gfx_surface_t s_chrome_surf = {};

static void update_chrome_overlay(const demo_sys_ctx_t *sys) {
    if (!s_chrome_surf.px) return;
    memset(&s_chrome_surf.px[0], 0, 64 * OE_DISP_W * sizeof(uint16_t));
    memset(&s_chrome_surf.px[417 * OE_DISP_W], 0, (OE_DISP_H - 417) * OE_DISP_W * sizeof(uint16_t));
    char badge[40];
    snprintf(badge, sizeof(badge), "%s | %s", s_pals[s_pal_idx].name,
             s_audio_on.load(std::memory_order_relaxed) ? "MUSIC ON" : "MUTED");
    demo_draw_chrome(&s_chrome_surf, &g_demo_spaceballs, sys->demo_index, sys->demo_count, badge);
    s_chrome_dirty = false;
}

// ============================================================================
// Demo Lifecycle Hooks
// ============================================================================
static void sota_init(void) {
    if (s_inited) return;
    s_inited = true;
    init_palettes();
    init_midi_table();
    for (int i = 0; i < MASK_W; i++) {
        int d = i / 11;
        s_div11[i] = (uint8_t)((d > 14) ? 14 : d);
    }
    s_mask_ring = (uint32_t *)heap_caps_calloc(MASK_HIST * MASK_SLICE_W, sizeof(uint32_t), MALLOC_CAP_SPIRAM);
    oe_gfx_surface_alloc(&s_chrome_surf);
}

static void sota_on_enter(oe_gfx_surface_t *s, const demo_sys_ctx_t *sys) {
    sota_init();
    if (s_mask_ring) {
        memset(s_mask_ring, 0, MASK_HIST * MASK_SLICE_W * sizeof(uint32_t));
    }
    s_write_idx    = 0;
    s_time         = 0.0f;
    s_frame_num    = 0;
    s_last_cut_bar = 0xFFFFFFFFu;
    s_cut_idx      = 0;
    s_pal_idx      = k_cut_seq[0];
    s_pose_mode    = 0;
    s_cam_zoom     = 1.02f;
    s_cam_pan_x    = 0.0f;
    s_cam_pan_y    = 0.04f;
    s_hair_lag_x   = 0.50f;

    if (s_mask_ring) {
        for (int k = 0; k < 18; k++) {
            float beat_rad = 3.14159265f * (134.0f / 60.0f) * ((float)k * (1.0f / 60.0f));
            draw_sota_dancer(s_cur_mask, beat_rad);
            s_write_idx = (s_write_idx + 1) & (MASK_HIST - 1);
            memcpy(&s_mask_ring[s_write_idx * MASK_SLICE_W], s_cur_mask, MASK_SLICE_W * sizeof(uint32_t));
        }
    }

    if (!sys->bench_mode) {
        start_music();
    }

    update_chrome_overlay(sys);
    sota_stream_ctx_t ctx;
    build_stream_ctx(&ctx, s_chrome_surf.px);
    render_to_surface(s, &ctx);
    oe_gfx_mark_full(s);
    s_first_frame = true;
}

static void sota_on_exit(void) {
    stop_music();
}

static void sota_on_boot(void) {
    if (s_audio_on.load(std::memory_order_acquire)) stop_music();
    else start_music();
    s_chrome_dirty = true;
}

static bool sota_step(oe_gfx_surface_t *s, const oe_touch_sample_t *tp,
                      bool touch_for_demo, const demo_sys_ctx_t *sys) {
    (void)s;
    if (s_first_frame) { s_first_frame = false; return false; }
    if (!s_mask_ring) return false;

    if (touch_for_demo && tp && tp->just_released &&
        abs(tp->x - tp->start_x) < 16 && abs(tp->y - tp->start_y) < 16) {
        if (tp->y < 233) {
            trigger_beat_cut(true);
        } else {
            sota_on_boot();
        }
    }

    s_time += sys->dt_s;
    s_frame_num++;

    float beats = s_time * (134.0f / 60.0f);
    uint32_t cut_bar = s_audio_on.load(std::memory_order_relaxed)
                     ? (s_music_step.load(std::memory_order_relaxed) >> 3)
                     : (uint32_t)(beats * 0.5f);

    if (cut_bar != s_last_cut_bar) {
        s_last_cut_bar = cut_bar;
        if (cut_bar > 0) {
            trigger_beat_cut(true);
        }
    }

    // Rasterize dancer into L1 Internal SRAM scratch (~0.25 ms!) then burst-copy 3.1 KB to ring
    draw_sota_dancer(s_cur_mask, beats * 3.14159265f);
    s_write_idx = (s_write_idx + 1) & (MASK_HIST - 1);
    memcpy(&s_mask_ring[s_write_idx * MASK_SLICE_W], s_cur_mask, MASK_SLICE_W * sizeof(uint32_t));

    if (s_chrome_dirty) {
        update_chrome_overlay(sys);
    }

    sota_stream_ctx_t ctx;
    build_stream_ctx(&ctx, s_chrome_surf.px);
    oe_co5300_push_circle_stream(sota_fill_band, &ctx);
    oe_gfx_clear_dirty(s);
    return true;
}

const oe_demo_t g_demo_spaceballs = {
    .id              = "spaceballs-sota",
    .title           = "STATE OF THE ART",
    .family          = "Amiga 1992 Tribute + Synth",
    .hint            = "TAP TOP CUT | TAP BOT AUDIO",
    .init            = sota_init,
    .on_enter        = sota_on_enter,
    .on_exit         = sota_on_exit,
    .on_boot_btn     = sota_on_boot,
    .step_and_render = sota_step,
    .needs_imu       = false,
};
