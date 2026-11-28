// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#pragma once

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// ============================================================================
// oe_xml_bc — Compact Header-Only Bytecode Expression Evaluator (Phase 5)
//
// Zero heap allocation, zero undefined behavior (64-bit intermediate math for
// add/sub/mul, safe div/mod by 0 and INT32_MIN / -1), fixed 16-slot stack,
// bounded to OE_XML_BC_MAX_OPS (64) instructions per evaluation.
// ============================================================================

#define OE_XML_BC_STACK_MAX 16u
#define OE_XML_BC_MAX_OPS   64u

typedef enum {
    OE_BC_HALT = 0,
    OE_BC_PUSH_INT, // Followed by 4-byte little-endian int32_t immediate
    OE_BC_LOAD_VAR, // Followed by 1-byte uint8_t variable index
    OE_BC_ADD,      // a + b (64-bit intermediate, truncated to int32_t)
    OE_BC_SUB,      // a - b (64-bit intermediate, truncated to int32_t)
    OE_BC_MUL,      // a * b (64-bit intermediate, truncated to int32_t)
    OE_BC_DIV,      // a / b (b == 0 -> 0; INT32_MIN / -1 -> INT32_MIN)
    OE_BC_MOD,      // a % b (b == 0 -> 0; INT32_MIN % -1 -> 0)
    OE_BC_EQ,       // (a == b) ? 1 : 0
    OE_BC_NE,       // (a != b) ? 1 : 0
    OE_BC_LT,       // (a <  b) ? 1 : 0
    OE_BC_LE,       // (a <= b) ? 1 : 0
    OE_BC_GT,       // (a >  b) ? 1 : 0
    OE_BC_GE,       // (a >= b) ? 1 : 0
    OE_BC_AND,      // (a != 0 && b != 0) ? 1 : 0
    OE_BC_OR,       // (a != 0 || b != 0) ? 1 : 0
    OE_BC_NOT,      // (a == 0) ? 1 : 0
    OE_BC_SELECT,   // pops false_v, true_v, cond -> cond ? true_v : false_v
    OE_BC_NEG,      // -a (64-bit intermediate, truncated to int32_t)
    OE_BC_ABS,      // |a| (INT32_MIN saturates to INT32_MAX, zero UB)
    OE_BC_MIN,      // (a < b) ? a : b
    OE_BC_MAX,      // (a > b) ? a : b
} oe_xml_bc_op_t;

typedef enum {
    OE_XML_BC_OK = 0,
    OE_XML_BC_ERR_NULL_ARG,
    OE_XML_BC_ERR_TRUNCATED,
    OE_XML_BC_ERR_STACK_OVERFLOW,
    OE_XML_BC_ERR_STACK_UNDERFLOW,
    OE_XML_BC_ERR_BAD_OPCODE,
    OE_XML_BC_ERR_STEP_LIMIT,
    OE_XML_BC_ERR_VAR_OOB,
    OE_XML_BC_ERR_EMPTY_STACK,
} oe_xml_bc_err_t;

static inline oe_xml_bc_err_t oe_xml_bc_eval(const uint8_t *code,
                                             size_t         code_len,
                                             const int32_t *vars,
                                             size_t         var_count,
                                             int32_t       *out_val) {
    if (!code || !out_val || (var_count > 0u && !vars)) {
        return OE_XML_BC_ERR_NULL_ARG;
    }

    int32_t stack[OE_XML_BC_STACK_MAX];
    size_t  sp    = 0u;
    size_t  ip    = 0u;
    size_t  steps = 0u;

    for (;;) {
        if (ip >= code_len) {
            return OE_XML_BC_ERR_TRUNCATED;
        }
        uint8_t op = code[ip++];
        if (op == OE_BC_HALT) {
            if (sp == 0u) {
                return OE_XML_BC_ERR_EMPTY_STACK;
            }
            *out_val = stack[sp - 1u];
            return OE_XML_BC_OK;
        }
        if (steps >= OE_XML_BC_MAX_OPS) {
            return OE_XML_BC_ERR_STEP_LIMIT;
        }
        steps++;

        switch (op) {

            case OE_BC_PUSH_INT: {
                if (code_len - ip < 4u) {
                    return OE_XML_BC_ERR_TRUNCATED;
                }
                if (sp >= OE_XML_BC_STACK_MAX) {
                    return OE_XML_BC_ERR_STACK_OVERFLOW;
                }
                uint32_t u = ((uint32_t)code[ip]) |
                             ((uint32_t)code[ip + 1u] << 8u) |
                             ((uint32_t)code[ip + 2u] << 16u) |
                             ((uint32_t)code[ip + 3u] << 24u);
                ip += 4u;
                stack[sp++] = (int32_t)u;
                break;
            }

            case OE_BC_LOAD_VAR: {
                if (ip >= code_len) {
                    return OE_XML_BC_ERR_TRUNCATED;
                }
                if (sp >= OE_XML_BC_STACK_MAX) {
                    return OE_XML_BC_ERR_STACK_OVERFLOW;
                }
                uint8_t idx = code[ip++];
                if ((size_t)idx >= var_count) {
                    return OE_XML_BC_ERR_VAR_OOB;
                }
                stack[sp++] = vars[idx];
                break;
            }

            case OE_BC_ADD: {
                if (sp < 2u) return OE_XML_BC_ERR_STACK_UNDERFLOW;
                int64_t a = (int64_t)stack[sp - 2u];
                int64_t b = (int64_t)stack[sp - 1u];
                sp--;
                stack[sp - 1u] = (int32_t)(uint32_t)(a + b);
                break;
            }

            case OE_BC_SUB: {
                if (sp < 2u) return OE_XML_BC_ERR_STACK_UNDERFLOW;
                int64_t a = (int64_t)stack[sp - 2u];
                int64_t b = (int64_t)stack[sp - 1u];
                sp--;
                stack[sp - 1u] = (int32_t)(uint32_t)(a - b);
                break;
            }

            case OE_BC_MUL: {
                if (sp < 2u) return OE_XML_BC_ERR_STACK_UNDERFLOW;
                int64_t a = (int64_t)stack[sp - 2u];
                int64_t b = (int64_t)stack[sp - 1u];
                sp--;
                stack[sp - 1u] = (int32_t)(uint32_t)(a * b);
                break;
            }

            case OE_BC_DIV: {
                if (sp < 2u) return OE_XML_BC_ERR_STACK_UNDERFLOW;
                int32_t a = stack[sp - 2u];
                int32_t b = stack[sp - 1u];
                sp--;
                if (b == 0) {
                    stack[sp - 1u] = 0;
                } else if (a == INT32_MIN && b == -1) {
                    stack[sp - 1u] = INT32_MIN;
                } else {
                    stack[sp - 1u] = a / b;
                }
                break;
            }

            case OE_BC_MOD: {
                if (sp < 2u) return OE_XML_BC_ERR_STACK_UNDERFLOW;
                int32_t a = stack[sp - 2u];
                int32_t b = stack[sp - 1u];
                sp--;
                if (b == 0) {
                    stack[sp - 1u] = 0;
                } else if (a == INT32_MIN && b == -1) {
                    stack[sp - 1u] = 0;
                } else {
                    stack[sp - 1u] = a % b;
                }
                break;
            }

            case OE_BC_EQ:
                if (sp < 2u) return OE_XML_BC_ERR_STACK_UNDERFLOW;
                stack[sp - 2u] = (stack[sp - 2u] == stack[sp - 1u]) ? 1 : 0;
                sp--;
                break;

            case OE_BC_NE:
                if (sp < 2u) return OE_XML_BC_ERR_STACK_UNDERFLOW;
                stack[sp - 2u] = (stack[sp - 2u] != stack[sp - 1u]) ? 1 : 0;
                sp--;
                break;

            case OE_BC_LT:
                if (sp < 2u) return OE_XML_BC_ERR_STACK_UNDERFLOW;
                stack[sp - 2u] = (stack[sp - 2u] < stack[sp - 1u]) ? 1 : 0;
                sp--;
                break;

            case OE_BC_LE:
                if (sp < 2u) return OE_XML_BC_ERR_STACK_UNDERFLOW;
                stack[sp - 2u] = (stack[sp - 2u] <= stack[sp - 1u]) ? 1 : 0;
                sp--;
                break;

            case OE_BC_GT:
                if (sp < 2u) return OE_XML_BC_ERR_STACK_UNDERFLOW;
                stack[sp - 2u] = (stack[sp - 2u] > stack[sp - 1u]) ? 1 : 0;
                sp--;
                break;

            case OE_BC_GE:
                if (sp < 2u) return OE_XML_BC_ERR_STACK_UNDERFLOW;
                stack[sp - 2u] = (stack[sp - 2u] >= stack[sp - 1u]) ? 1 : 0;
                sp--;
                break;

            case OE_BC_AND:
                if (sp < 2u) return OE_XML_BC_ERR_STACK_UNDERFLOW;
                stack[sp - 2u] = (stack[sp - 2u] != 0 && stack[sp - 1u] != 0) ? 1 : 0;
                sp--;
                break;

            case OE_BC_OR:
                if (sp < 2u) return OE_XML_BC_ERR_STACK_UNDERFLOW;
                stack[sp - 2u] = (stack[sp - 2u] != 0 || stack[sp - 1u] != 0) ? 1 : 0;
                sp--;
                break;

            case OE_BC_NOT:
                if (sp < 1u) return OE_XML_BC_ERR_STACK_UNDERFLOW;
                stack[sp - 1u] = (stack[sp - 1u] == 0) ? 1 : 0;
                break;

            case OE_BC_SELECT: {
                if (sp < 3u) return OE_XML_BC_ERR_STACK_UNDERFLOW;
                int32_t cond    = stack[sp - 3u];
                int32_t true_v  = stack[sp - 2u];
                int32_t false_v = stack[sp - 1u];
                sp -= 2u;
                stack[sp - 1u] = (cond != 0) ? true_v : false_v;
                break;
            }

            case OE_BC_NEG: {
                if (sp < 1u) return OE_XML_BC_ERR_STACK_UNDERFLOW;
                int64_t v = -(int64_t)stack[sp - 1u];
                stack[sp - 1u] = (int32_t)(uint32_t)v;
                break;
            }

            case OE_BC_ABS: {
                if (sp < 1u) return OE_XML_BC_ERR_STACK_UNDERFLOW;
                int64_t v = (int64_t)stack[sp - 1u];
                if (v < 0) v = -v;
                if (v > INT32_MAX) v = INT32_MAX;
                stack[sp - 1u] = (int32_t)v;
                break;
            }

            case OE_BC_MIN:
                if (sp < 2u) return OE_XML_BC_ERR_STACK_UNDERFLOW;
                if (stack[sp - 1u] < stack[sp - 2u]) {
                    stack[sp - 2u] = stack[sp - 1u];
                }
                sp--;
                break;

            case OE_BC_MAX:
                if (sp < 2u) return OE_XML_BC_ERR_STACK_UNDERFLOW;
                if (stack[sp - 1u] > stack[sp - 2u]) {
                    stack[sp - 2u] = stack[sp - 1u];
                }
                sp--;
                break;

            default:
                return OE_XML_BC_ERR_BAD_OPCODE;
        }
    }

    return OE_XML_BC_ERR_STEP_LIMIT;
}

// Optional compact encoder helpers (zero heap, bounds-checked)
static inline bool oe_xml_bc_emit_op(uint8_t *buf, size_t cap, size_t *pos, oe_xml_bc_op_t op) {
    if (!buf || !pos || *pos >= cap) return false;
    buf[(*pos)++] = (uint8_t)op;
    return true;
}

static inline bool oe_xml_bc_emit_int(uint8_t *buf, size_t cap, size_t *pos, int32_t val) {
    if (!buf || !pos || *pos > cap || cap - *pos < 5u) return false;
    uint32_t u = (uint32_t)val;
    buf[(*pos)++] = (uint8_t)OE_BC_PUSH_INT;
    buf[(*pos)++] = (uint8_t)(u & 0xFFu);
    buf[(*pos)++] = (uint8_t)((u >> 8u) & 0xFFu);
    buf[(*pos)++] = (uint8_t)((u >> 16u) & 0xFFu);
    buf[(*pos)++] = (uint8_t)((u >> 24u) & 0xFFu);
    return true;
}

static inline bool oe_xml_bc_emit_var(uint8_t *buf, size_t cap, size_t *pos, uint8_t var_idx) {
    if (!buf || !pos || *pos > cap || cap - *pos < 2u) return false;
    buf[(*pos)++] = (uint8_t)OE_BC_LOAD_VAR;
    buf[(*pos)++] = var_idx;
    return true;
}

#ifdef __cplusplus
}
#endif
