// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#include "oe_shader_vm.h"

#include <string.h>

#ifdef ESP_PLATFORM
#include "esp_attr.h"
#define SHVM_IRAM IRAM_ATTR
#define SHVM_EXT_BSS EXT_RAM_BSS_ATTR
#else
#define SHVM_IRAM
#define SHVM_EXT_BSS
#endif

// Row-vector register file: 16 regs x 234 cells x 2 B = 7,488 B.
// Placed in EXT_RAM_BSS_ATTR (0 bytes internal DRAM!) — stays 100% resident in
// ESP32-S3's 64 KB L1 DCache across all scanlines of a frame!
static SHVM_EXT_BSS int16_t s_regs[OE_SHVM_MAX_REGS][OE_SHVM_MAX_ROW_W];

static inline int16_t clamp_i16(int32_t v) {
    if (v > 32767) return 32767;
    if (v < -32768) return -32768;
    return (int16_t)v;
}

static inline uint16_t rd_u16_le(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

bool oe_shader_vm_load(oe_shvm_prog_t *out, const uint8_t *blob, size_t len) {
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    if (!blob || len < 16u) return false;
    if (blob[0] != OE_SHVM_MAGIC_0 || blob[1] != OE_SHVM_MAGIC_1 ||
        blob[2] != OE_SHVM_MAGIC_2 || blob[3] != OE_SHVM_MAGIC_3) {
        return false;
    }
    if (blob[4] != OE_SHVM_VERSION) return false;

    const uint8_t  scale      = blob[5];
    const uint8_t  num_regs   = blob[6];
    const uint8_t  num_consts = blob[7];
    const uint16_t num_insns  = rd_u16_le(blob + 8);
    const uint8_t  out_mode   = blob[10];
    const uint8_t  out_r0     = blob[11];
    const uint8_t  out_r1     = blob[12];
    const uint8_t  out_r2     = blob[13];

    if (scale < 2u || scale > 4u) return false;
    if (num_regs < 2u || num_regs > OE_SHVM_MAX_REGS) return false;
    if (num_consts > OE_SHVM_MAX_CONSTS) return false;
    if (num_insns > OE_SHVM_MAX_INSNS) return false;
    if (out_mode > OE_SHVM_OUT_RGB) return false;
    if (out_r0 >= num_regs) return false;
    if (out_mode == OE_SHVM_OUT_RGB && (out_r1 >= num_regs || out_r2 >= num_regs)) return false;

    const size_t need = 16u + (size_t)num_consts * 2u + (size_t)num_insns * 4u;
    if (len < need) return false;

    const uint8_t *cp = blob + 16u;
    for (uint8_t i = 0; i < num_consts; i++) {
        out->consts[i] = (int16_t)rd_u16_le(cp + (size_t)i * 2u);
    }

    const uint8_t *ip = cp + (size_t)num_consts * 2u;
    for (uint16_t i = 0; i < num_insns; i++) {
        const uint8_t op  = ip[(size_t)i * 4u + 0u];
        const uint8_t dst = ip[(size_t)i * 4u + 1u];
        const uint8_t a   = ip[(size_t)i * 4u + 2u];
        const uint8_t b   = ip[(size_t)i * 4u + 3u];
        if (op >= OE_SHVM_OP_COUNT) return false;
        if (op != OE_SHVM_OP_NOP && dst >= num_regs) return false;

        switch (op) {
            case OE_SHVM_OP_NOP:
                break;
            case OE_SHVM_OP_LOAD_CONST:
                if (a >= num_consts) return false;
                break;
            case OE_SHVM_OP_LOAD_UNI:
                if (a >= OE_SHVM_UNI_COUNT) return false;
                break;
            case OE_SHVM_OP_MOV:
            case OE_SHVM_OP_NEG:
            case OE_SHVM_OP_ABS:
            case OE_SHVM_OP_FRACT:
            case OE_SHVM_OP_FLOOR:
            case OE_SHVM_OP_CLAMP01:
            case OE_SHVM_OP_SIN:
            case OE_SHVM_OP_COS:
            case OE_SHVM_OP_SMOOTH01:
                if (a >= num_regs) return false;
                break;
            case OE_SHVM_OP_ADDC:
            case OE_SHVM_OP_MULC:
                if (a >= num_regs || b >= num_consts) return false;
                break;
            case OE_SHVM_OP_ADD:
            case OE_SHVM_OP_SUB:
            case OE_SHVM_OP_MUL:
            case OE_SHVM_OP_DIV:
            case OE_SHVM_OP_MIN:
            case OE_SHVM_OP_MAX:
            case OE_SHVM_OP_LEN:
            case OE_SHVM_OP_ATAN2:
            case OE_SHVM_OP_STEP:
            case OE_SHVM_OP_MIX:
                if (a >= num_regs || b >= num_regs) return false;
                break;
            default:
                return false;
        }
        out->insns[i] = { op, dst, a, b };
    }

    out->scale      = scale;
    out->num_regs   = num_regs;
    out->num_consts = num_consts;
    out->num_insns  = num_insns;
    out->out_mode   = out_mode;
    out->out_r0     = out_r0;
    out->out_r1     = out_r1;
    out->out_r2     = out_r2;
    out->valid      = true;
    return true;
}

void SHVM_IRAM oe_shader_vm_eval_row(uint32_t *__restrict dst_pairs,
                                     int gx0, int count, int gy,
                                     const oe_shader_uniforms_t *u) {
    if (!dst_pairs || count <= 0 || !u || !u->u_user) return;
    const oe_shvm_prog_t *prog = (const oe_shvm_prog_t *)u->u_user;
    if (!prog->valid) return;

    const int n = (count > (int)OE_SHVM_MAX_ROW_W) ? (int)OE_SHVM_MAX_ROW_W : count;
    const int scale = (prog->scale >= 2u && prog->scale <= 4u) ? (int)prog->scale : 3;
    const int grid = (OE_DISP_W + scale - 1) / scale; // 233, 156, or 117
    const int half = grid >> 1;

    // Step in Q16.16 so u spans [-256..+256] cleanly across the circular display
    const int32_t step_q16 = (512 << 16) / (grid > 1 ? grid : 1);
    int32_t u_q16 = ((gx0 - half) * step_q16);
    const int16_t v_q8 = clamp_i16(((gy - half) * step_q16) >> 16);

    int16_t *r0 = s_regs[0];
    int16_t *r1 = s_regs[1];
    for (int i = 0; i < n; i++) {
        r0[i] = (int16_t)(u_q16 >> 16);
        r1[i] = v_q8;
        u_q16 += step_q16;
    }
    for (int r = 2; r < (int)prog->num_regs; r++) {
        memset(s_regs[r], 0, (size_t)n * sizeof(int16_t));
    }

    // Precompute scalar Q8 uniforms once per row
    int16_t uni[OE_SHVM_UNI_COUNT];
    // Wrap u_time modulo 128s into [0..32767] Q8 so trig/fract stay smooth forever
    int32_t t_q8 = (int32_t)(u->u_time * 256.0f);
    uni[OE_SHVM_UNI_TIME]       = (int16_t)(t_q8 & 0x7FFF);
    const int32_t half_gx = (OE_SHADER_GRID_W > 1) ? (OE_SHADER_GRID_W / 2) : 1;
    const int32_t half_gy = (OE_SHADER_GRID_H > 1) ? (OE_SHADER_GRID_H / 2) : 1;
    uni[OE_SHVM_UNI_TOUCH_X]    = clamp_i16((((int32_t)u->u_touch_gx - half_gx) * 256) / half_gx);
    uni[OE_SHVM_UNI_TOUCH_Y]    = clamp_i16((((int32_t)u->u_touch_gy - half_gy) * 256) / half_gy);
    uni[OE_SHVM_UNI_TOUCH_DOWN] = u->u_touch_down ? 256 : 0;
    uni[OE_SHVM_UNI_IMU_X]      = clamp_i16((int32_t)(u->u_imu_x * 256.0f));
    uni[OE_SHVM_UNI_IMU_Y]      = clamp_i16((int32_t)(u->u_imu_y * 256.0f));

    // Execute bytecode ONCE per scanline over all `n` cells
    const oe_shvm_insn_t *insns = prog->insns;
    const int16_t *consts = prog->consts;
    const uint16_t n_insns = prog->num_insns;

    for (uint16_t pc = 0; pc < n_insns; pc++) {
        const oe_shvm_insn_t ins = insns[pc];
        int16_t *d = s_regs[ins.dst];
        switch (ins.op) {
            case OE_SHVM_OP_NOP:
                break;
            case OE_SHVM_OP_LOAD_CONST: {
                const int16_t c = consts[ins.a];
                for (int i = 0; i < n; i++) d[i] = c;
                break;
            }
            case OE_SHVM_OP_LOAD_UNI: {
                const int16_t v = uni[ins.a];
                for (int i = 0; i < n; i++) d[i] = v;
                break;
            }
            case OE_SHVM_OP_MOV: {
                const int16_t *a = s_regs[ins.a];
                if (d != a) memcpy(d, a, (size_t)n * sizeof(int16_t));
                break;
            }
            case OE_SHVM_OP_ADD: {
                const int16_t *a = s_regs[ins.a];
                const int16_t *b = s_regs[ins.b];
                for (int i = 0; i < n; i++) d[i] = (int16_t)(a[i] + b[i]);
                break;
            }
            case OE_SHVM_OP_SUB: {
                const int16_t *a = s_regs[ins.a];
                const int16_t *b = s_regs[ins.b];
                for (int i = 0; i < n; i++) d[i] = (int16_t)(a[i] - b[i]);
                break;
            }
            case OE_SHVM_OP_MUL: {
                const int16_t *a = s_regs[ins.a];
                const int16_t *b = s_regs[ins.b];
                for (int i = 0; i < n; i++) d[i] = (int16_t)(((int32_t)a[i] * b[i]) >> 8);
                break;
            }
            case OE_SHVM_OP_DIV: {
                const int16_t *a = s_regs[ins.a];
                const int16_t *b = s_regs[ins.b];
                for (int i = 0; i < n; i++) {
                    int32_t bv = b[i];
                    if (bv == 0) bv = 1;
                    d[i] = clamp_i16(((int32_t)a[i] * 256) / bv);
                }
                break;
            }
            case OE_SHVM_OP_ADDC: {
                const int16_t *a = s_regs[ins.a];
                const int16_t c = consts[ins.b];
                for (int i = 0; i < n; i++) d[i] = (int16_t)(a[i] + c);
                break;
            }
            case OE_SHVM_OP_MULC: {
                const int16_t *a = s_regs[ins.a];
                const int32_t c = consts[ins.b];
                for (int i = 0; i < n; i++) d[i] = (int16_t)(((int32_t)a[i] * c) >> 8);
                break;
            }
            case OE_SHVM_OP_NEG: {
                const int16_t *a = s_regs[ins.a];
                for (int i = 0; i < n; i++) d[i] = (int16_t)(-a[i]);
                break;
            }
            case OE_SHVM_OP_ABS: {
                const int16_t *a = s_regs[ins.a];
                for (int i = 0; i < n; i++) {
                    int32_t v = a[i];
                    d[i] = clamp_i16(v < 0 ? -v : v);
                }
                break;
            }
            case OE_SHVM_OP_FRACT: {
                const int16_t *a = s_regs[ins.a];
                for (int i = 0; i < n; i++) d[i] = (int16_t)(a[i] & 255);
                break;
            }
            case OE_SHVM_OP_FLOOR: {
                const int16_t *a = s_regs[ins.a];
                for (int i = 0; i < n; i++) d[i] = (int16_t)(a[i] & ~255);
                break;
            }
            case OE_SHVM_OP_MIN: {
                const int16_t *a = s_regs[ins.a];
                const int16_t *b = s_regs[ins.b];
                for (int i = 0; i < n; i++) d[i] = (a[i] < b[i]) ? a[i] : b[i];
                break;
            }
            case OE_SHVM_OP_MAX: {
                const int16_t *a = s_regs[ins.a];
                const int16_t *b = s_regs[ins.b];
                for (int i = 0; i < n; i++) d[i] = (a[i] > b[i]) ? a[i] : b[i];
                break;
            }
            case OE_SHVM_OP_CLAMP01: {
                const int16_t *a = s_regs[ins.a];
                for (int i = 0; i < n; i++) {
                    int16_t v = a[i];
                    d[i] = (v < 0) ? 0 : ((v > 256) ? 256 : v);
                }
                break;
            }
            case OE_SHVM_OP_SIN: {
                const int16_t *a = s_regs[ins.a];
                // Q8 radians -> 0..255 LUT index: 256 / (2*pi) ~= 40.7437 (~41/256 * Q8 = (x*41)>>8)
                for (int i = 0; i < n; i++) {
                    d[i] = (int16_t)(g_oe_sh_sin[((int32_t)a[i] * 41) >> 8 & 255] << 1);
                }
                break;
            }
            case OE_SHVM_OP_COS: {
                const int16_t *a = s_regs[ins.a];
                for (int i = 0; i < n; i++) {
                    d[i] = (int16_t)(g_oe_sh_sin[((((int32_t)a[i] * 41) >> 8) + 64) & 255] << 1);
                }
                break;
            }
            case OE_SHVM_OP_LEN: {
                const int16_t *a = s_regs[ins.a];
                const int16_t *b = s_regs[ins.b];
                for (int i = 0; i < n; i++) d[i] = clamp_i16(oe_sh_dist(a[i], b[i]));
                break;
            }
            case OE_SHVM_OP_ATAN2: {
                const int16_t *a = s_regs[ins.a];
                const int16_t *b = s_regs[ins.b];
                // oe_sh_atan2 returns [0..255] -> Q8 [0..2*pi] (2*pi*256 ~= 1608)
                for (int i = 0; i < n; i++) {
                    d[i] = (int16_t)(((int32_t)oe_sh_atan2(a[i], b[i]) * 1608) >> 8);
                }
                break;
            }
            case OE_SHVM_OP_STEP: {
                const int16_t *a = s_regs[ins.a];
                const int16_t *b = s_regs[ins.b];
                for (int i = 0; i < n; i++) d[i] = (b[i] >= a[i]) ? 256 : 0;
                break;
            }
            case OE_SHVM_OP_SMOOTH01: {
                const int16_t *a = s_regs[ins.a];
                for (int i = 0; i < n; i++) {
                    int32_t t = a[i];
                    if (t <= 0) d[i] = 0;
                    else if (t >= 256) d[i] = 256;
                    else d[i] = (int16_t)((t * t * (768 - 2 * t)) >> 16);
                }
                break;
            }
            case OE_SHVM_OP_MIX: {
                // d = mix(d, b, t=a)
                const int16_t *t = s_regs[ins.a];
                const int16_t *b = s_regs[ins.b];
                for (int i = 0; i < n; i++) {
                    d[i] = (int16_t)(d[i] + (((int32_t)(b[i] - d[i]) * t[i]) >> 8));
                }
                break;
            }
            default:
                break;
        }
    }

    // Emit packed 32-bit RGB565-BE pixel pairs
    if (prog->out_mode == OE_SHVM_OUT_PALETTE && u->u_pal32) {
        const uint32_t *__restrict pal = u->u_pal32;
        const int16_t *idx = s_regs[prog->out_r0];
        for (int i = 0; i < n; i++) {
            dst_pairs[i] = pal[idx[i] & 255];
        }
    } else {
        const int16_t *rr = s_regs[prog->out_r0];
        const int16_t *rg = s_regs[prog->out_r1];
        const int16_t *rb = s_regs[prog->out_r2];
        for (int i = 0; i < n; i++) {
            int r = rr[i]; if (r < 0) r = 0; else if (r > 255) r = 255;
            int g = rg[i]; if (g < 0) g = 0; else if (g > 255) g = 255;
            int b = rb[i]; if (b < 0) b = 0; else if (b > 255) b = 255;
            uint16_t c = (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
            uint16_t be = (uint16_t)((c >> 8) | (c << 8));
            dst_pairs[i] = ((uint32_t)be << 16) | be;
        }
    }
}
