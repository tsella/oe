// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#pragma once

// ============================================================================
// oe_text_bidi.h — Zero-Heap UTF-8, Bidirectional (RTL) Visual Reordering &
// Arabic Contextual Shaping Engine (100% Portable / Host-Testable)
// ============================================================================

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    OE_TEXT_DIR_AUTO = 0, // Detect from first strong directional char (UAX #9 P2/P3)
    OE_TEXT_DIR_LTR  = 1, // Force Left-to-Right paragraph direction
    OE_TEXT_DIR_RTL  = 2, // Force Right-to-Left paragraph direction
} oe_text_dir_t;

// Decode next UTF-8 codepoint from *pp and advance *pp. Returns 0 at NUL terminator.
static inline uint32_t oe_utf8_decode_next(const char **pp) {
    if (!pp || !*pp) return 0;
    const uint8_t *p = (const uint8_t *)(*pp);
    uint8_t c0 = p[0];
    if (c0 == 0) return 0;
    if (c0 < 0x80u) {
        *pp = (const char *)(p + 1);
        return c0;
    }
    if ((c0 & 0xE0u) == 0xC0u && (p[1] & 0xC0u) == 0x80u) {
        uint32_t cp = ((uint32_t)(c0 & 0x1Fu) << 6) | (uint32_t)(p[1] & 0x3Fu);
        *pp = (const char *)(p + 2);
        return cp;
    }
    if ((c0 & 0xF0u) == 0xE0u && (p[1] & 0xC0u) == 0x80u && (p[2] & 0xC0u) == 0x80u) {
        uint32_t cp = ((uint32_t)(c0 & 0x0Fu) << 12) |
                      ((uint32_t)(p[1] & 0x3Fu) << 6) |
                      (uint32_t)(p[2] & 0x3Fu);
        *pp = (const char *)(p + 3);
        return cp;
    }
    if ((c0 & 0xF8u) == 0xF0u && (p[1] & 0xC0u) == 0x80u &&
        (p[2] & 0xC0u) == 0x80u && (p[3] & 0xC0u) == 0x80u) {
        uint32_t cp = ((uint32_t)(c0 & 0x07u) << 18) |
                      ((uint32_t)(p[1] & 0x3Fu) << 12) |
                      ((uint32_t)(p[2] & 0x3Fu) << 6) |
                      (uint32_t)(p[3] & 0x3Fu);
        *pp = (const char *)(p + 4);
        return cp;
    }
    // Invalid byte: advance 1 byte and return replacement '?'
    *pp = (const char *)(p + 1);
    return '?';
}

// Safely append a UTF-8 string/character to `dst` ONLY if the entire sequence fits.
static inline bool oe_utf8_append(char *dst, size_t dst_cap, const char *utf8_str) {
    if (!dst || !utf8_str || dst_cap == 0) return false;
    size_t cur_len = strlen(dst);
    size_t add_len = strlen(utf8_str);
    if (add_len == 0 || cur_len + add_len >= dst_cap) return false;
    memcpy(dst + cur_len, utf8_str, add_len + 1);
    return true;
}

// Remove the entire last UTF-8 codepoint (1..4 bytes) from `buf`.
static inline bool oe_utf8_pop_back(char *buf) {
    if (!buf) return false;
    size_t len = strlen(buf);
    if (len == 0) return false;
    size_t i = len - 1;
    // Skip trailing UTF-8 continuation bytes (10xxxxxx)
    while (i > 0 && (((uint8_t)buf[i] & 0xC0u) == 0x80u)) {
        i--;
    }
    buf[i] = '\0';
    return true;
}

// Count Unicode codepoints in a UTF-8 string (e.g., for password '*' masking).
static inline size_t oe_utf8_char_count(const char *s) {
    if (!s) return 0;
    size_t cnt = 0;
    const char *p = s;
    while (oe_utf8_decode_next(&p) != 0) cnt++;
    return cnt;
}

static inline bool oe_cp_is_rtl(uint32_t cp) {
    return (cp >= 0x0590u && cp <= 0x05FFu) || // Hebrew
           (cp >= 0x0600u && cp <= 0x06FFu) || // Arabic
           (cp >= 0x0750u && cp <= 0x077Fu) || // Arabic Supplement
           (cp >= 0xFB50u && cp <= 0xFDFFu) || // Arabic Presentation Forms-A
           (cp >= 0xFE70u && cp <= 0xFEFFu);   // Arabic Presentation Forms-B
}

static inline bool oe_cp_is_ltr_strong(uint32_t cp) {
    if ((cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z')) return true;
    if (cp >= 0x00C0u && cp <= 0x024Fu && cp != 0x00D7u && cp != 0x00F7u) return true; // Latin-Ext
    if (cp >= 0x0370u && cp <= 0x04FFu) return true; // Greek & Cyrillic
    return false;
}

static inline bool oe_cp_is_digit(uint32_t cp) {
    return (cp >= '0' && cp <= '9');
}

static inline bool oe_cp_is_ltr_or_num(uint32_t cp) {
    return oe_cp_is_ltr_strong(cp) || oe_cp_is_digit(cp);
}

static inline bool oe_cp_is_inline_sep(uint32_t cp) {
    return (cp == '.' || cp == ',' || cp == ':' || cp == '/' || cp == '-' || cp == '+' || cp == '_');
}

// Unicode UAX #9 P2/P3 first-strong-character direction detector.
static inline bool oe_text_detect_rtl(const char *utf8, bool default_rtl) {
    if (!utf8) return default_rtl;
    const char *p = utf8;
    uint32_t cp;
    while ((cp = oe_utf8_decode_next(&p)) != 0) {
        if (oe_cp_is_rtl(cp))        return true;
        if (oe_cp_is_ltr_strong(cp)) return false;
    }
    return default_rtl;
}

static inline uint32_t oe_bidi_mirror(uint32_t cp) {
    switch (cp) {
        case '(': return ')';
        case ')': return '(';
        case '[': return ']';
        case ']': return '[';
        case '{': return '}';
        case '}': return '{';
        case '<': return '>';
        case '>': return '<';
        default:  return cp;
    }
}

// ============================================================================
// Arabic Contextual Shaper (Isolated / Final / Initial / Medial + Lam-Alef)
// ============================================================================
typedef struct {
    uint16_t base;
    uint16_t iso;
    uint16_t fin;
    uint16_t ini; // 0 = right-joining only (does NOT connect to next/left char)
    uint16_t med;
} oe_arab_form_t;

static inline const oe_arab_form_t *oe_arab_lookup(uint32_t cp) {
    static const oe_arab_form_t k_tbl[] = {
        { 0x0621, 0xFE80, 0xFE80, 0x0000, 0x0000 }, // HAMZA (non-joining)
        { 0x0622, 0xFE81, 0xFE82, 0x0000, 0x0000 }, // ALEF MADDA
        { 0x0623, 0xFE83, 0xFE84, 0x0000, 0x0000 }, // ALEF HAMZA ABOVE
        { 0x0624, 0xFE85, 0xFE86, 0x0000, 0x0000 }, // WAW HAMZA
        { 0x0625, 0xFE87, 0xFE88, 0x0000, 0x0000 }, // ALEF HAMZA BELOW
        { 0x0626, 0xFE89, 0xFE8A, 0xFE8B, 0xFE8C }, // YEH HAMZA
        { 0x0627, 0xFE8D, 0xFE8E, 0x0000, 0x0000 }, // ALEF
        { 0x0628, 0xFE8F, 0xFE90, 0xFE91, 0xFE92 }, // BEH
        { 0x0629, 0xFE93, 0xFE94, 0x0000, 0x0000 }, // TEH MARBUTA
        { 0x062A, 0xFE95, 0xFE96, 0xFE97, 0xFE98 }, // TEH
        { 0x062B, 0xFE99, 0xFE9A, 0xFE9B, 0xFE9C }, // THEH
        { 0x062C, 0xFE9D, 0xFE9E, 0xFE9F, 0xFEA0 }, // JEEM
        { 0x062D, 0xFEA1, 0xFEA2, 0xFEA3, 0xFEA4 }, // HAH
        { 0x062E, 0xFEA5, 0xFEA6, 0xFEA7, 0xFEA8 }, // KHAH
        { 0x062F, 0xFEA9, 0xFEAA, 0x0000, 0x0000 }, // DAL
        { 0x0630, 0xFEAB, 0xFEAC, 0x0000, 0x0000 }, // THAL
        { 0x0631, 0xFEAD, 0xFEAE, 0x0000, 0x0000 }, // REH
        { 0x0632, 0xFEAF, 0xFEB0, 0x0000, 0x0000 }, // ZAIN
        { 0x0633, 0xFEB1, 0xFEB2, 0xFEB3, 0xFEB4 }, // SEEN
        { 0x0634, 0xFEB5, 0xFEB6, 0xFEB7, 0xFEB8 }, // SHEEN
        { 0x0635, 0xFEB9, 0xFEBA, 0xFEBB, 0xFEBC }, // SAD
        { 0x0636, 0xFEBD, 0xFEBE, 0xFEBF, 0xFEC0 }, // DAD
        { 0x0637, 0xFEC1, 0xFEC2, 0xFEC3, 0xFEC4 }, // TAH
        { 0x0638, 0xFEC5, 0xFEC6, 0xFEC7, 0xFEC8 }, // ZAH
        { 0x0639, 0xFEC9, 0xFECA, 0xFECB, 0xFECC }, // AIN
        { 0x063A, 0xFECD, 0xFECE, 0xFECF, 0xFED0 }, // GHAIN
        { 0x0641, 0xFED1, 0xFED2, 0xFED3, 0xFED4 }, // FEH
        { 0x0642, 0xFED5, 0xFED6, 0xFED7, 0xFED8 }, // QAF
        { 0x0643, 0xFED9, 0xFEDA, 0xFEDB, 0xFEDC }, // KAF
        { 0x0644, 0xFEDD, 0xFEDE, 0xFEDF, 0xFEE0 }, // LAM
        { 0x0645, 0xFEE1, 0xFEE2, 0xFEE3, 0xFEE4 }, // MEEM
        { 0x0646, 0xFEE5, 0xFEE6, 0xFEE7, 0xFEE8 }, // NOON
        { 0x0647, 0xFEE9, 0xFEEA, 0xFEEB, 0xFEEC }, // HEH
        { 0x0648, 0xFEED, 0xFEEE, 0x0000, 0x0000 }, // WAW
        { 0x0649, 0xFEEF, 0xFEF0, 0x0000, 0x0000 }, // ALEF MAKSURA
        { 0x064A, 0xFEF1, 0xFEF2, 0xFEF3, 0xFEF4 }, // YEH
    };
    if (cp < 0x0621u || cp > 0x064Au) return NULL;
    for (size_t i = 0; i < sizeof(k_tbl) / sizeof(k_tbl[0]); i++) {
        if (k_tbl[i].base == cp) return &k_tbl[i];
    }
    return NULL;
}

static inline int oe_arabic_shape_inplace(uint32_t *cps, int n) {
    uint32_t out[64] = {0};
    if (n <= 0) return 0;
    if (n > 64) n = 64;
    int out_n = 0;

    for (int i = 0; i < n; i++) {
        uint32_t cur = cps[i];
        const oe_arab_form_t *cf = oe_arab_lookup(cur);
        if (!cf) {
            out[out_n++] = cur;
            continue;
        }

        // Check if previous character joins forward (left in visual RTL)
        bool prev_joins = false;
        if (i > 0) {
            const oe_arab_form_t *pf = oe_arab_lookup(cps[i - 1]);
            if (pf && pf->ini != 0) prev_joins = true;
        }

        // Lam + Alef ligature check
        if (cur == 0x0644u && i + 1 < n) {
            uint32_t nxt = cps[i + 1];
            uint16_t lig = 0;
            if      (nxt == 0x0622u) lig = prev_joins ? 0xFEF6u : 0xFEF5u;
            else if (nxt == 0x0623u) lig = prev_joins ? 0xFEF8u : 0xFEF7u;
            else if (nxt == 0x0625u) lig = prev_joins ? 0xFEFAu : 0xFEF9u;
            else if (nxt == 0x0627u) lig = prev_joins ? 0xFEFCu : 0xFEFBu;
            if (lig != 0) {
                out[out_n++] = lig;
                i++; // Consume Alef
                continue;
            }
        }

        // Check if next character joins backward (right in visual RTL)
        bool next_joins = false;
        if (cf->ini != 0 && i + 1 < n) {
            const oe_arab_form_t *nf = oe_arab_lookup(cps[i + 1]);
            if (nf && nf->base != 0x0621u) next_joins = true;
        }

        if (prev_joins && next_joins && cf->med != 0)      out[out_n++] = cf->med;
        else if (next_joins && cf->ini != 0)               out[out_n++] = cf->ini;
        else if (prev_joins && cf->base != 0x0621u)        out[out_n++] = cf->fin;
        else                                               out[out_n++] = cf->iso;
    }

    memcpy(cps, out, (size_t)out_n * sizeof(uint32_t));
    return out_n;
}

static inline void oe_reverse_u32(uint32_t *a, int lo, int hi) {
    while (lo < hi) {
        uint32_t tmp = a[lo];
        a[lo] = a[hi];
        a[hi] = tmp;
        lo++;
        hi--;
    }
}

// Convert UTF-8 logical string into visually-ordered BMP codepoints ready for left-to-right glyph blitting.
// Handles pure ASCII with zero-overhead fast path, Arabic cursive shaping + Lam-Alef,
// Hebrew & Arabic RTL reordering, embedded LTR/digit runs, and bracket mirroring.
static inline int oe_bidi_to_visual(const char *utf8,
                                    oe_text_dir_t dir,
                                    uint16_t *out_cps,
                                    int max_cps,
                                    bool *out_is_rtl) {
    if (!utf8 || !out_cps || max_cps <= 0) {
        if (out_is_rtl) *out_is_rtl = (dir == OE_TEXT_DIR_RTL);
        return 0;
    }

    // Fast path for pure ASCII in AUTO/LTR mode (zero extra work!)
    if (dir != OE_TEXT_DIR_RTL) {
        bool ascii = true;
        int n = 0;
        const uint8_t *p = (const uint8_t *)utf8;
        while (p[n] && n < max_cps) {
            if (p[n] >= 0x80u) { ascii = false; break; }
            out_cps[n] = p[n];
            n++;
        }
        if (ascii) {
            if (out_is_rtl) *out_is_rtl = false;
            return n;
        }
    }

    uint32_t buf[64];
    int cap = (max_cps < 64) ? max_cps : 64;
    int n = 0;
    bool has_arab = false;
    bool has_rtl  = false;
    int  first_strong = 0; // +1 = LTR, -1 = RTL

    const char *p = utf8;
    uint32_t cp;
    while (n < cap && (cp = oe_utf8_decode_next(&p)) != 0) {
        if (cp >= 0x0600u && cp <= 0x06FFu) has_arab = true;
        if (oe_cp_is_rtl(cp)) {
            has_rtl = true;
            if (first_strong == 0) first_strong = -1;
        } else if (oe_cp_is_ltr_strong(cp)) {
            if (first_strong == 0) first_strong = 1;
        }
        buf[n++] = cp;
    }

    bool base_rtl = (dir == OE_TEXT_DIR_RTL) || (dir == OE_TEXT_DIR_AUTO && first_strong < 0);
    if (out_is_rtl) *out_is_rtl = base_rtl;

    if (has_arab) {
        n = oe_arabic_shape_inplace(buf, n);
    }

    if (base_rtl) {
        // Mirror brackets in RTL paragraph and reverse overall visual order
        for (int i = 0; i < n; i++) buf[i] = oe_bidi_mirror(buf[i]);
        oe_reverse_u32(buf, 0, n - 1);

        // Re-reverse contiguous LTR / European Number runs so "123" or "USB" reads LTR inside RTL!
        int i = 0;
        while (i < n) {
            if (oe_cp_is_ltr_or_num(buf[i])) {
                int start = i;
                int last_strong = i;
                i++;
                while (i < n) {
                    if (oe_cp_is_ltr_or_num(buf[i])) {
                        last_strong = i;
                        i++;
                    } else if ((buf[i] == ' ' || oe_cp_is_inline_sep(buf[i])) &&
                               i + 1 < n && oe_cp_is_ltr_or_num(buf[i + 1])) {
                        i++;
                    } else {
                        break;
                    }
                }
                if (last_strong > start) {
                    oe_reverse_u32(buf, start, last_strong);
                }
            } else {
                i++;
            }
        }
    } else if (has_rtl) {
        // LTR paragraph with embedded RTL words (e.g. "HI שלום 2026"): reverse each RTL run in place
        int i = 0;
        while (i < n) {
            if (oe_cp_is_rtl(buf[i])) {
                int start = i;
                int last_rtl = i;
                i++;
                while (i < n) {
                    if (oe_cp_is_rtl(buf[i])) {
                        last_rtl = i;
                        i++;
                    } else if (buf[i] == ' ' || oe_cp_is_inline_sep(buf[i])) {
                        // Look ahead to see if another RTL char follows
                        int k = i + 1;
                        while (k < n && buf[k] == ' ') k++;
                        if (k < n && oe_cp_is_rtl(buf[k])) {
                            i++;
                        } else {
                            break;
                        }
                    } else {
                        break;
                    }
                }
                if (last_rtl > start) {
                    for (int k = start; k <= last_rtl; k++) buf[k] = oe_bidi_mirror(buf[k]);
                    oe_reverse_u32(buf, start, last_rtl);
                }
            } else {
                i++;
            }
        }
    }

    for (int i = 0; i < n; i++) {
        out_cps[i] = (buf[i] <= 0xFFFFu) ? (uint16_t)buf[i] : (uint16_t)'?';
    }
    return n;
}

#ifdef __cplusplus
}
#endif
