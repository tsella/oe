// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#pragma once

// ============================================================================
// oe_shader_vm.h — Row-Vectorized Fixed-Point GLSL Bytecode VM for ESP32-S3
// ============================================================================
// Instead of per-pixel opcode dispatch (~35 cycles/op on Xtensa -fno-jump-tables),
// every instruction operates on an entire scanline register vector r[reg][0..w-1]
// in L1 DRAM (Q8.8 fixed-point: 1.0 == 256). Dispatch overhead drops ~156x,
// hitting 60 FPS (11-14 ms) at 3x3 (156x156) with <5 ms live hot-reload over USB!

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "oe_shader.h"

#ifdef __cplusplus
extern "C" {
#endif

#define OE_SHVM_MAGIC_0      'O'
#define OE_SHVM_MAGIC_1      'E'
#define OE_SHVM_MAGIC_2      'S'
#define OE_SHVM_MAGIC_3      'H'
#define OE_SHVM_VERSION      1u

#define OE_SHVM_MAX_REGS     16u
#define OE_SHVM_MAX_CONSTS   32u
#define OE_SHVM_MAX_INSNS    128u
#define OE_SHVM_MAX_ROW_W    (((OE_DISP_W + 1u) / 2u) + 1u) // Covers scale=2, 3, 4 for any board width
#define OE_SHVM_MAX_BLOB     (16u + OE_SHVM_MAX_CONSTS * 2u + OE_SHVM_MAX_INSNS * 4u)

typedef enum {
    OE_SHVM_OUT_PALETTE = 0, // dst_pairs[i] = u->u_pal32[r[out_r0][i] & 255]
    OE_SHVM_OUT_RGB     = 1, // Pack r[out_r0], r[out_r1], r[out_r2] (Q8 0..256) to RGB565-BE pair
} oe_shvm_out_mode_t;

typedef enum {
    OE_SHVM_UNI_TIME       = 0, // Q8 seconds (wrapped smoothly every 128s)
    OE_SHVM_UNI_TOUCH_X    = 1, // Q8 [-256..+256]
    OE_SHVM_UNI_TOUCH_Y    = 2, // Q8 [-256..+256]
    OE_SHVM_UNI_TOUCH_DOWN = 3, // Q8 0 or 256
    OE_SHVM_UNI_IMU_X      = 4, // Q8 [-256..+256]
    OE_SHVM_UNI_IMU_Y      = 5, // Q8 [-256..+256]
    OE_SHVM_UNI_COUNT      = 6,
} oe_shvm_uni_t;

typedef enum {
    OE_SHVM_OP_NOP = 0,
    OE_SHVM_OP_LOAD_CONST,  // r[dst] = consts[a]
    OE_SHVM_OP_LOAD_UNI,    // r[dst] = uniform[a]
    OE_SHVM_OP_MOV,         // r[dst] = r[a]
    OE_SHVM_OP_ADD,         // r[dst] = r[a] + r[b]
    OE_SHVM_OP_SUB,         // r[dst] = r[a] - r[b]
    OE_SHVM_OP_MUL,         // r[dst] = (r[a] * r[b]) >> 8
    OE_SHVM_OP_DIV,         // r[dst] = (r[a] << 8) / safe(r[b])
    OE_SHVM_OP_ADDC,        // r[dst] = r[a] + consts[b]
    OE_SHVM_OP_MULC,        // r[dst] = (r[a] * consts[b]) >> 8
    OE_SHVM_OP_NEG,         // r[dst] = -r[a]
    OE_SHVM_OP_ABS,         // r[dst] = |r[a]|
    OE_SHVM_OP_FRACT,       // r[dst] = r[a] & 255
    OE_SHVM_OP_FLOOR,       // r[dst] = r[a] & ~255
    OE_SHVM_OP_MIN,         // r[dst] = min(r[a], r[b])
    OE_SHVM_OP_MAX,         // r[dst] = max(r[a], r[b])
    OE_SHVM_OP_CLAMP01,     // r[dst] = clamp(r[a], 0, 256)
    OE_SHVM_OP_SIN,         // r[dst] = sin(r[a] rad) in Q8 [-254..+254]
    OE_SHVM_OP_COS,         // r[dst] = cos(r[a] rad) in Q8 [-254..+254]
    OE_SHVM_OP_LEN,         // r[dst] = length(r[a], r[b]) via oe_sh_dist
    OE_SHVM_OP_ATAN2,       // r[dst] = atan2(r[a], r[b]) in Q8 [0..1608] (~0..2*pi)
    OE_SHVM_OP_STEP,        // r[dst] = (r[b] >= r[a]) ? 256 : 0
    OE_SHVM_OP_SMOOTH01,    // r[dst] = smoothstep(0, 1, r[a])
    OE_SHVM_OP_MIX,         // r[dst] = mix(r[dst], r[b], r[a])  (t = r[a], 3-op in 4 bytes)
    OE_SHVM_OP_COUNT,
} oe_shvm_op_t;

typedef struct {
    uint8_t op;
    uint8_t dst;
    uint8_t a;
    uint8_t b;
} oe_shvm_insn_t;

typedef struct {
    bool           valid;
    uint8_t        scale;      // 2, 3, or 4
    uint8_t        num_regs;
    uint8_t        num_consts;
    uint16_t       num_insns;
    uint8_t        out_mode;   // oe_shvm_out_mode_t
    uint8_t        out_r0;
    uint8_t        out_r1;
    uint8_t        out_r2;
    int16_t        consts[OE_SHVM_MAX_CONSTS];
    oe_shvm_insn_t insns[OE_SHVM_MAX_INSNS];
} oe_shvm_prog_t;

// Validate and decode a serialized .oesh bytecode blob into `out`.
// Rejects any out-of-bounds register, constant, opcode, or truncated input safely.
bool oe_shader_vm_load(oe_shvm_prog_t *out, const uint8_t *blob, size_t len);

// oe_shader_row_fn_t callback: pass `u->u_user = (const oe_shvm_prog_t *)prog`.
void oe_shader_vm_eval_row(uint32_t *dst_pairs,
                           int gx0, int count, int gy,
                           const oe_shader_uniforms_t *u);

// Populate an oe_shader_t descriptor bound to `prog` (using prog->scale).
static inline oe_shader_t oe_shader_vm_make_shader(const char *name, const oe_shvm_prog_t *prog) {
    oe_shader_t sh = {
        name ? name : "glsl-vm",
        (prog && prog->valid) ? prog->scale : (uint8_t)3,
        oe_shader_vm_eval_row
    };
    return sh;
}

#ifdef __cplusplus
}
#endif
