// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#include "oe_xml_rt.h"

#if defined(OE_XML_RUNTIME) && OE_XML_RUNTIME

#include <limits.h>
#include <string.h>

#if defined(ESP_PLATFORM)
#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#else
#include <atomic>
#endif
#ifndef EXT_RAM_BSS_ATTR
#define EXT_RAM_BSS_ATTR
#endif

// ============================================================================
// Streaming SAX-style `oe` XML Loader — Zero malloc, Zero DOM
// ============================================================================

namespace {

constexpr size_t kMaxTagLen     = 24;
constexpr size_t kMaxAttrName   = 24;
constexpr size_t kMaxAttrVal    = 256;
constexpr size_t kMaxTokenName  = 24;
constexpr size_t kMaxTokenVal   = 64;
constexpr size_t kMaxAttrsPerEl = 24;

enum class TagKind : uint8_t {
    Unknown = 0,
    OeProject,
    Panel,
    Theme,
    Value,
    Page,
    Box,
    Label,
    Button,
    Switch,
    Checkbox,
    Slider,
    Arc,
    Bar,
    Roller,
    Chart,
    Spinner,
    Led,
    Dropdown,
    TextInput,
    // Recognized non-widget oe-project metadata / sub-elements (safely skipped)
    MetaSkip,
};

struct TokenEntry {
    char name[kMaxTokenName];
    char val[kMaxTokenVal];
};

struct AttrKV {
    char     name[kMaxAttrName];
    char     val[kMaxAttrVal];
    uint16_t line;
    uint16_t col;
};

struct StackFrame {
    char         tag[kMaxTagLen];
    TagKind      kind;
    oe_ui_obj_t *obj;
    bool         skipping; // True when inside a non-target <page> or skipped metadata element
};

struct Parser {
    oe_ui_ctx_t *ctx;
    const char  *buf;
    size_t       len;
    size_t       pos;
    uint32_t     line;
    uint32_t     col;

    const char  *target_page;
    char         project_start[kMaxAttrVal];

    TokenEntry   tokens[OE_XML_RT_MAX_TOKENS];
    uint8_t      token_count;

    StackFrame   stack[OE_XML_RT_MAX_DEPTH];
    uint8_t      depth;

    oe_ui_obj_t *root_screen;
    uint16_t     objects_created;
    uint32_t     elements_seen;
    bool         page_loaded;

    oe_xml_rt_err_t err;
    uint16_t        err_line;
    uint16_t        err_col;
};

// Scratch workspace in PSRAM (eliminates ~6.1 KB stack frame in oe_xml_rt_load_page/parse_document)
struct XmlRtScratch {
    Parser parser;
    AttrKV attrs[kMaxAttrsPerEl];
};

EXT_RAM_BSS_ATTR XmlRtScratch s_scratch;

#if defined(ESP_PLATFORM)
static portMUX_TYPE      s_xml_rt_init_mux = portMUX_INITIALIZER_UNLOCKED;
static StaticSemaphore_t s_xml_rt_mtx_buf;
static SemaphoreHandle_t s_xml_rt_mtx = nullptr;

struct XmlRtLockGuard {
    bool locked = false;
    XmlRtLockGuard() {
        SemaphoreHandle_t m = s_xml_rt_mtx;
        if (!m) {
            portENTER_CRITICAL(&s_xml_rt_init_mux);
            if (!s_xml_rt_mtx) {
                s_xml_rt_mtx = xSemaphoreCreateMutexStatic(&s_xml_rt_mtx_buf);
            }
            m = s_xml_rt_mtx;
            portEXIT_CRITICAL(&s_xml_rt_init_mux);
        }
        if (m && xSemaphoreTake(m, 0) == pdTRUE) {
            locked = true;
        }
    }
    ~XmlRtLockGuard() {
        if (locked && s_xml_rt_mtx) {
            xSemaphoreGive(s_xml_rt_mtx);
        }
    }
};
#else
static std::atomic<bool> s_xml_rt_busy{false};

struct XmlRtLockGuard {
    bool locked = false;
    XmlRtLockGuard() {
        locked = !s_xml_rt_busy.exchange(true, std::memory_order_acquire);
    }
    ~XmlRtLockGuard() {
        if (locked) {
            s_xml_rt_busy.store(false, std::memory_order_release);
        }
    }
};
#endif

static inline uint16_t clamp_u16(uint32_t v) {
    return (v > 65535u) ? (uint16_t)65535u : (uint16_t)v;
}

static inline void set_err(Parser *p, oe_xml_rt_err_t e, uint32_t line, uint32_t col) {
    if (p->err == OE_XML_RT_OK) {
        p->err      = e;
        p->err_line = clamp_u16(line);
        p->err_col  = clamp_u16(col);
    }
}

static inline void set_err_here(Parser *p, oe_xml_rt_err_t e) {
    set_err(p, e, p->line, p->col);
}

static inline bool is_ws(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

static inline bool is_name_start(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
}

static inline bool is_name_char(char c) {
    return is_name_start(c) || (c >= '0' && c <= '9') || c == '-' || c == '.' || c == ':';
}

// Validate one UTF-8 character starting at buf[pos], returning its byte length (1..4) or 0 on error.
static size_t utf8_char_len(const char *buf, size_t len, size_t pos) {
    if (pos >= len) return 0;
    uint8_t b0 = (uint8_t)buf[pos];
    if (b0 == 0x00u) return 0; // Embedded NUL is invalid in XML
    if (b0 < 0x80u) return 1;
    if ((b0 & 0xE0u) == 0xC0u) {
        if (len - pos < 2u) return 0;
        uint8_t b1 = (uint8_t)buf[pos + 1u];
        if ((b1 & 0xC0u) != 0x80u) return 0;
        uint32_t cp = ((uint32_t)(b0 & 0x1Fu) << 6u) | (uint32_t)(b1 & 0x3Fu);
        if (cp < 0x80u) return 0; // Overlong
        return 2;
    }
    if ((b0 & 0xF0u) == 0xE0u) {
        if (len - pos < 3u) return 0;
        uint8_t b1 = (uint8_t)buf[pos + 1u];
        uint8_t b2 = (uint8_t)buf[pos + 2u];
        if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u) return 0;
        uint32_t cp = ((uint32_t)(b0 & 0x0Fu) << 12u) |
                      ((uint32_t)(b1 & 0x3Fu) << 6u) |
                      (uint32_t)(b2 & 0x3Fu);
        if (cp < 0x800u) return 0;                   // Overlong
        if (cp >= 0xD800u && cp <= 0xDFFFu) return 0; // UTF-16 surrogate
        return 3;
    }
    if ((b0 & 0xF8u) == 0xF0u) {
        if (len - pos < 4u) return 0;
        uint8_t b1 = (uint8_t)buf[pos + 1u];
        uint8_t b2 = (uint8_t)buf[pos + 2u];
        uint8_t b3 = (uint8_t)buf[pos + 3u];
        if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u || (b3 & 0xC0u) != 0x80u) return 0;
        uint32_t cp = ((uint32_t)(b0 & 0x07u) << 18u) |
                      ((uint32_t)(b1 & 0x3Fu) << 12u) |
                      ((uint32_t)(b2 & 0x3Fu) << 6u) |
                      (uint32_t)(b3 & 0x3Fu);
        if (cp < 0x10000u || cp > 0x10FFFFu) return 0;
        return 4;
    }
    return 0;
}

// Advance one UTF-8 character, updating line/col. Returns false on invalid UTF-8 or EOF.
static bool advance_char(Parser *p) {
    if (p->pos >= p->len) return false;
    size_t clen = utf8_char_len(p->buf, p->len, p->pos);
    if (clen == 0u) {
        set_err_here(p, OE_XML_RT_ERR_BAD_UTF8);
        return false;
    }
    char c = p->buf[p->pos];
    p->pos += clen;
    if (c == '\n') {
        p->line++;
        p->col = 1u;
    } else {
        p->col++;
    }
    return true;
}

static bool skip_ws(Parser *p) {
    while (p->pos < p->len && is_ws(p->buf[p->pos])) {
        if (!advance_char(p)) return false;
    }
    return true;
}

static bool starts_with(const Parser *p, const char *lit) {
    size_t n = strlen(lit);
    if (p->len - p->pos < n) return false;
    return memcmp(p->buf + p->pos, lit, n) == 0;
}

static bool append_utf8(char *dst, size_t cap, size_t *out_len, uint32_t cp, bool *overflow = nullptr) {
    if (overflow) *overflow = false;
    uint8_t tmp[4];
    size_t  n = 0;
    if (cp == 0u || (cp >= 0xD800u && cp <= 0xDFFFu) || cp > 0x10FFFFu) {
        return false;
    }
    if (cp < 0x80u) {
        tmp[0] = (uint8_t)cp;
        n      = 1;
    } else if (cp < 0x800u) {
        tmp[0] = (uint8_t)(0xC0u | (cp >> 6u));
        tmp[1] = (uint8_t)(0x80u | (cp & 0x3Fu));
        n      = 2;
    } else if (cp < 0x10000u) {
        tmp[0] = (uint8_t)(0xE0u | (cp >> 12u));
        tmp[1] = (uint8_t)(0x80u | ((cp >> 6u) & 0x3Fu));
        tmp[2] = (uint8_t)(0x80u | (cp & 0x3Fu));
        n      = 3;
    } else {
        tmp[0] = (uint8_t)(0xF0u | (cp >> 18u));
        tmp[1] = (uint8_t)(0x80u | ((cp >> 12u) & 0x3Fu));
        tmp[2] = (uint8_t)(0x80u | ((cp >> 6u) & 0x3Fu));
        tmp[3] = (uint8_t)(0x80u | (cp & 0x3Fu));
        n      = 4;
    }
    if (*out_len + n >= cap) {
        if (overflow) *overflow = true;
        return false;
    }
    memcpy(dst + *out_len, tmp, n);
    *out_len += n;
    return true;
}

// Parse &...; entity starting right after '&'
static bool parse_entity(Parser *p, char *dst, size_t cap, size_t *out_len,
                         uint32_t amp_line, uint32_t amp_col) {
    size_t start = p->pos;
    size_t end   = start;
    while (end < p->len && p->buf[end] != ';') {
        if (end - start > 10u) {
            set_err(p, OE_XML_RT_ERR_BAD_ENTITY, amp_line, amp_col);
            return false;
        }
        char c = p->buf[end];
        if (c == '<' || c == '&' || is_ws(c) || c == '"' || c == '\'') {
            set_err(p, OE_XML_RT_ERR_BAD_ENTITY, amp_line, amp_col);
            return false;
        }
        end++;
    }
    if (end >= p->len || end == start) {
        set_err(p, OE_XML_RT_ERR_BAD_ENTITY, amp_line, amp_col);
        return false;
    }

    const char *ent  = p->buf + start;
    size_t      elen = end - start;
    uint32_t    cp   = 0;

    if (ent[0] == '#') {
        if (elen < 2u) {
            set_err(p, OE_XML_RT_ERR_BAD_ENTITY, amp_line, amp_col);
            return false;
        }
        if (ent[1] == 'x' || ent[1] == 'X') {
            if (elen < 3u) {
                set_err(p, OE_XML_RT_ERR_BAD_ENTITY, amp_line, amp_col);
                return false;
            }
            for (size_t i = 2u; i < elen; ++i) {
                char c = ent[i];
                uint32_t d = 0;
                if (c >= '0' && c <= '9') d = (uint32_t)(c - '0');
                else if (c >= 'a' && c <= 'f') d = (uint32_t)(c - 'a' + 10);
                else if (c >= 'A' && c <= 'F') d = (uint32_t)(c - 'A' + 10);
                else {
                    set_err(p, OE_XML_RT_ERR_BAD_ENTITY, amp_line, amp_col);
                    return false;
                }
                if (cp > 0x10FFFFu) {
                    set_err(p, OE_XML_RT_ERR_BAD_ENTITY, amp_line, amp_col);
                    return false;
                }
                cp = (cp << 4u) | d;
            }
        } else {
            for (size_t i = 1u; i < elen; ++i) {
                char c = ent[i];
                if (c < '0' || c > '9') {
                    set_err(p, OE_XML_RT_ERR_BAD_ENTITY, amp_line, amp_col);
                    return false;
                }
                if (cp > 0x10FFFFu) {
                    set_err(p, OE_XML_RT_ERR_BAD_ENTITY, amp_line, amp_col);
                    return false;
                }
                cp = cp * 10u + (uint32_t)(c - '0');
            }
        }
        bool ov = false;
        if (!append_utf8(dst, cap, out_len, cp, &ov)) {
            set_err(p, ov ? OE_XML_RT_ERR_BAD_VALUE : OE_XML_RT_ERR_BAD_ENTITY, amp_line, amp_col);
            return false;
        }
    } else if (elen == 3u && memcmp(ent, "amp", 3) == 0) {
        bool ov = false;
        if (!append_utf8(dst, cap, out_len, '&', &ov)) {
            set_err(p, OE_XML_RT_ERR_BAD_VALUE, amp_line, amp_col);
            return false;
        }
    } else if (elen == 2u && memcmp(ent, "lt", 2) == 0) {
        bool ov = false;
        if (!append_utf8(dst, cap, out_len, '<', &ov)) {
            set_err(p, OE_XML_RT_ERR_BAD_VALUE, amp_line, amp_col);
            return false;
        }
    } else if (elen == 2u && memcmp(ent, "gt", 2) == 0) {
        bool ov = false;
        if (!append_utf8(dst, cap, out_len, '>', &ov)) {
            set_err(p, OE_XML_RT_ERR_BAD_VALUE, amp_line, amp_col);
            return false;
        }
    } else if (elen == 4u && memcmp(ent, "quot", 4) == 0) {
        bool ov = false;
        if (!append_utf8(dst, cap, out_len, '"', &ov)) {
            set_err(p, OE_XML_RT_ERR_BAD_VALUE, amp_line, amp_col);
            return false;
        }
    } else if (elen == 4u && memcmp(ent, "apos", 4) == 0) {
        bool ov = false;
        if (!append_utf8(dst, cap, out_len, '\'', &ov)) {
            set_err(p, OE_XML_RT_ERR_BAD_VALUE, amp_line, amp_col);
            return false;
        }
    } else {
        set_err(p, OE_XML_RT_ERR_BAD_ENTITY, amp_line, amp_col);
        return false;
    }

    // Advance past entity + ';'
    size_t advance_n = elen + 1u;
    p->pos += advance_n;
    p->col += (uint32_t)advance_n;
    return true;
}

static bool parse_name(Parser *p, char *out, size_t cap) {
    if (p->pos >= p->len) {
        set_err_here(p, OE_XML_RT_ERR_TRUNCATED);
        return false;
    }
    if (!is_name_start(p->buf[p->pos])) {
        set_err_here(p, OE_XML_RT_ERR_SYNTAX);
        return false;
    }
    size_t n = 0;
    while (p->pos < p->len && is_name_char(p->buf[p->pos])) {
        if (n + 1u >= cap) {
            set_err_here(p, OE_XML_RT_ERR_BAD_VALUE);
            return false;
        }
        out[n++] = p->buf[p->pos];
        p->pos++;
        p->col++;
    }
    out[n] = '\0';
    return true;
}

static bool parse_attr_value(Parser *p, char *out, size_t cap) {
    if (p->pos >= p->len) {
        set_err_here(p, OE_XML_RT_ERR_TRUNCATED);
        return false;
    }
    char quote = p->buf[p->pos];
    if (quote != '"' && quote != '\'') {
        set_err_here(p, OE_XML_RT_ERR_SYNTAX);
        return false;
    }
    uint32_t q_line = p->line;
    uint32_t q_col  = p->col;
    p->pos++;
    p->col++;

    size_t out_len = 0;
    while (p->pos < p->len) {
        char c = p->buf[p->pos];
        if (c == quote) {
            p->pos++;
            p->col++;
            out[out_len] = '\0';
            return true;
        }
        if (c == '<') {
            set_err_here(p, OE_XML_RT_ERR_SYNTAX);
            return false;
        }
        if (c == '&') {
            uint32_t al = p->line;
            uint32_t ac = p->col;
            p->pos++;
            p->col++;
            if (!parse_entity(p, out, cap, &out_len, al, ac)) {
                return false;
            }
            continue;
        }
        if (c == '\r' || c == '\n' || c == '\t') {
            // XML 1.0 §3.3.3 attribute-value normalization: literal CR/LF/CRLF/TAB -> ' '
            if (out_len + 1u >= cap) {
                set_err_here(p, OE_XML_RT_ERR_BAD_VALUE);
                return false;
            }
            out[out_len++] = ' ';
            if (c == '\r') {
                p->pos += (p->pos + 1u < p->len && p->buf[p->pos + 1u] == '\n') ? 2u : 1u;
                p->line++;
                p->col = 1u;
            } else if (c == '\n') {
                p->pos++;
                p->line++;
                p->col = 1u;
            } else {
                p->pos++;
                p->col++;
            }
            continue;
        }
        size_t clen = utf8_char_len(p->buf, p->len, p->pos);
        if (clen == 0u) {
            set_err_here(p, OE_XML_RT_ERR_BAD_UTF8);
            return false;
        }
        if (out_len + clen >= cap) {
            set_err_here(p, OE_XML_RT_ERR_BAD_VALUE);
            return false;
        }
        memcpy(out + out_len, p->buf + p->pos, clen);
        out_len += clen;
        p->pos += clen;
        p->col++;
    }

    set_err(p, OE_XML_RT_ERR_UNCLOSED_QUOTE, q_line, q_col);
    return false;
}

static bool skip_comment(Parser *p) {
    // Assumes starts_with(p, "<!--")
    uint32_t c_line = p->line;
    uint32_t c_col  = p->col;
    p->pos += 4u;
    p->col += 4u;

    while (p->pos < p->len) {
        if (starts_with(p, "-->")) {
            p->pos += 3u;
            p->col += 3u;
            return true;
        }
        if (starts_with(p, "--")) {
            set_err_here(p, OE_XML_RT_ERR_SYNTAX);
            return false;
        }
        if (!advance_char(p)) return false;
    }

    set_err(p, OE_XML_RT_ERR_UNTERMINATED_COMMENT, c_line, c_col);
    return false;
}

static bool skip_xml_decl(Parser *p) {
    // Only allow <?xml ... ?>
    uint32_t pi_line = p->line;
    uint32_t pi_col  = p->col;
    if (!starts_with(p, "<?xml")) {
        set_err(p, OE_XML_RT_ERR_FORBIDDEN, pi_line, pi_col);
        return false;
    }
    p->pos += 5u;
    p->col += 5u;
    if (p->pos < p->len && !is_ws(p->buf[p->pos]) && p->buf[p->pos] != '?') {
        set_err(p, OE_XML_RT_ERR_FORBIDDEN, pi_line, pi_col);
        return false;
    }
    while (p->pos < p->len) {
        if (starts_with(p, "?>")) {
            p->pos += 2u;
            p->col += 2u;
            return true;
        }
        if (!advance_char(p)) return false;
    }
    set_err(p, OE_XML_RT_ERR_TRUNCATED, pi_line, pi_col);
    return false;
}

// ============================================================================
// Value Parsers & Token Resolution
// ============================================================================

static void copy_utf8_safe(char *dst, size_t cap, const char *src) {
    if (!dst || cap == 0u) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t n = strlen(src);
    if (n >= cap) {
        n = cap - 1u;
        if (((uint8_t)src[n] & 0xC0u) == 0x80u) {
            while (n > 0u && ((uint8_t)src[n - 1u] & 0xC0u) == 0x80u) --n;
            if (n > 0u && (uint8_t)src[n - 1u] >= 0xC0u) --n;
        }
    }
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static bool is_valid_token_name(const char *s) {
    if (!s || !is_name_start(s[0])) return false;
    size_t n = 1u;
    while (s[n] != '\0') {
        if (n >= kMaxTokenName - 1u || !is_name_char(s[n])) return false;
        ++n;
    }
    return true;
}

static bool is_expr_str(const char *s) {
    if (!s || s[0] != '{') return false;
    size_t n = strlen(s);
    return n >= 3u && s[n - 1u] == '}';
}

static void unescape_pipe_options(const char *raw, char *dst, size_t cap) {
    if (!dst || cap == 0u) return;
    size_t j = 0u;
    if (raw) {
        size_t i = 0u;
        for (; raw[i] != '\0' && j + 1u < cap; ++i) {
            if (raw[i] == '\\' && raw[i + 1u] == '|') {
                dst[j++] = '|';
                ++i;
            } else if (raw[i] == '|') {
                dst[j++] = '\n';
            } else {
                dst[j++] = raw[i];
            }
        }
        if (raw[i] != '\0' && ((uint8_t)raw[i] & 0xC0u) == 0x80u) {
            while (j > 0u && ((uint8_t)dst[j - 1u] & 0xC0u) == 0x80u) --j;
            if (j > 0u && (uint8_t)dst[j - 1u] >= 0xC0u) --j;
        }
    }
    dst[j] = '\0';
}

static const char *resolve_token(const Parser *p, const char *raw, bool *ok) {
    *ok = true;
    if (!raw || raw[0] != '$') return raw;
    const char *key = raw + 1;
    if (key[0] == '\0') {
        *ok = false;
        return nullptr;
    }
    for (uint8_t i = 0; i < p->token_count; ++i) {
        if (strcmp(p->tokens[i].name, key) == 0) {
            return p->tokens[i].val;
        }
    }
    *ok = false;
    return nullptr;
}

static bool parse_i32(const char *s, int32_t *out) {
    if (!s || !s[0]) return false;
    size_t i   = 0;
    bool   neg = false;
    if (s[i] == '-') {
        neg = true;
        i++;
    } else if (s[i] == '+') {
        i++;
    }
    if (s[i] < '0' || s[i] > '9') return false;

    int64_t acc = 0;
    while (s[i] != '\0') {
        if (s[i] < '0' || s[i] > '9') return false;
        acc = acc * 10 + (int64_t)(s[i] - '0');
        if (!neg && acc > (int64_t)INT32_MAX) return false;
        if (neg && -acc < (int64_t)INT32_MIN) return false;
        i++;
    }
    *out = neg ? (int32_t)(-acc) : (int32_t)acc;
    return true;
}

static bool parse_i16(const char *s, int16_t *out) {
    int32_t v = 0;
    if (!parse_i32(s, &v)) return false;
    if (v < INT16_MIN || v > INT16_MAX) return false;
    *out = (int16_t)v;
    return true;
}

static int hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static bool parse_color(const char *s, oe_ui_color_t *out) {
    if (!s || s[0] != '#') return false;
    size_t n = strlen(s + 1);
    if (n == 3u) {
        int r = hex_nibble(s[1]);
        int g = hex_nibble(s[2]);
        int b = hex_nibble(s[3]);
        if (r < 0 || g < 0 || b < 0) return false;
        *out = oe_ui_rgb((uint8_t)(r * 17), (uint8_t)(g * 17), (uint8_t)(b * 17));
        return true;
    }
    if (n == 6u) {
        int r1 = hex_nibble(s[1]), r0 = hex_nibble(s[2]);
        int g1 = hex_nibble(s[3]), g0 = hex_nibble(s[4]);
        int b1 = hex_nibble(s[5]), b0 = hex_nibble(s[6]);
        if (r1 < 0 || r0 < 0 || g1 < 0 || g0 < 0 || b1 < 0 || b0 < 0) return false;
        *out = oe_ui_rgb((uint8_t)((r1 << 4) | r0),
                         (uint8_t)((g1 << 4) | g0),
                         (uint8_t)((b1 << 4) | b0));
        return true;
    }
    return false;
}

static bool parse_bool(const char *s, bool *out) {
    if (!s) return false;
    if (strcmp(s, "true") == 0 || strcmp(s, "1") == 0) {
        *out = true;
        return true;
    }
    if (strcmp(s, "false") == 0 || strcmp(s, "0") == 0) {
        *out = false;
        return true;
    }
    return false;
}

static const oe_bm_font_t *resolve_font(const char *s, bool *ok) {
    *ok = true;
    if (!s || !s[0]) {
        *ok = false;
        return nullptr;
    }
    if (strcmp(s, "mono") == 0 || strcmp(s, "mono15") == 0) return &oe_font_mono_15;
    if (strcmp(s, "serif") == 0 || strcmp(s, "serif16") == 0) return &oe_font_serif_16;
    if (strcmp(s, "pixel") == 0 || strcmp(s, "pixel14") == 0) return &oe_font_pixel_14;

    int32_t sz = 0;
    if (!parse_i32(s, &sz) || sz <= 0) {
        *ok = false;
        return nullptr;
    }
    if (sz <= 14) return &oe_font_pixel_14;
    if (sz <= 16) return &oe_font_ui_15;
    if (sz <= 20) return &oe_font_ui_20;
    if (sz <= 28) return &oe_font_ui_26;
    if (sz <= 48) return &oe_font_num_44;
    return &oe_font_num_86;
}

static TagKind classify_tag(const char *name) {
    if (strcmp(name, "oe-project") == 0) return TagKind::OeProject;
    if (strcmp(name, "panel") == 0) return TagKind::Panel;
    if (strcmp(name, "theme") == 0) return TagKind::Theme;
    if (strcmp(name, "value") == 0) return TagKind::Value;
    if (strcmp(name, "page") == 0) return TagKind::Page;
    if (strcmp(name, "box") == 0) return TagKind::Box;
    if (strcmp(name, "label") == 0) return TagKind::Label;
    if (strcmp(name, "button") == 0) return TagKind::Button;
    if (strcmp(name, "switch") == 0) return TagKind::Switch;
    if (strcmp(name, "checkbox") == 0) return TagKind::Checkbox;
    if (strcmp(name, "slider") == 0) return TagKind::Slider;
    if (strcmp(name, "arc") == 0) return TagKind::Arc;
    if (strcmp(name, "bar") == 0) return TagKind::Bar;
    if (strcmp(name, "roller") == 0) return TagKind::Roller;
    if (strcmp(name, "chart") == 0) return TagKind::Chart;
    if (strcmp(name, "spinner") == 0) return TagKind::Spinner;
    if (strcmp(name, "led") == 0) return TagKind::Led;
    if (strcmp(name, "dropdown") == 0) return TagKind::Dropdown;
    if (strcmp(name, "text-input") == 0 || strcmp(name, "textarea") == 0) return TagKind::TextInput;

    // Known non-widget oe-project metadata / sub-elements
    if (strcmp(name, "look") == 0 || strcmp(name, "state-var") == 0 ||
        strcmp(name, "asset") == 0 || strcmp(name, "strings") == 0 ||
        strcmp(name, "s") == 0 || strcmp(name, "motion") == 0 ||
        strcmp(name, "step") == 0 || strcmp(name, "on") == 0 ||
        strcmp(name, "series") == 0 || strcmp(name, "fade") == 0 ||
        strcmp(name, "part-def") == 0 || strcmp(name, "input") == 0 ||
        strcmp(name, "flavor") == 0 || strcmp(name, "build") == 0 ||
        strcmp(name, "hole") == 0 || strcmp(name, "msgbox") == 0 ||
        strcmp(name, "msgbox-button") == 0 || strcmp(name, "include") == 0 ||
        strcmp(name, "use") == 0) {
        return TagKind::MetaSkip;
    }
    return TagKind::Unknown;
}

static const AttrKV *find_attr(const AttrKV *attrs, uint8_t count, const char *name) {
    for (uint8_t i = 0; i < count; ++i) {
        if (strcmp(attrs[i].name, name) == 0) return &attrs[i];
    }
    return nullptr;
}

// Resolve a size attribute: pixels, "N%" of parent_dim, or "content".
static bool parse_size_attr(const char *val, int16_t parent_dim, int16_t *out, bool *is_content) {
    *is_content = false;
    if (strcmp(val, "content") == 0) {
        *is_content = true;
        return true;
    }
    size_t n = strlen(val);
    if (n >= 2u && val[n - 1u] == '%') {
        char tmp[16];
        if (n - 1u >= sizeof(tmp)) return false;
        memcpy(tmp, val, n - 1u);
        tmp[n - 1u] = '\0';
        int32_t pct = 0;
        if (!parse_i32(tmp, &pct) || pct < 0 || pct > 1000) return false;
        int64_t px = ((int64_t)parent_dim * (int64_t)pct) / 100;
        if (px < 0) px = 0;
        if (px > INT16_MAX) px = INT16_MAX;
        *out = (int16_t)px;
        return true;
    }
    int16_t px = 0;
    if (!parse_i16(val, &px) || px < 0) return false;
    *out = px;
    return true;
}

static bool parse_anchor(const char *v, int16_t pw, int16_t ph, int16_t ow, int16_t oh,
                         int16_t *ax, int16_t *ay) {
    if (strcmp(v, "center") == 0) {
        *ax = (int16_t)((pw - ow) / 2);
        *ay = (int16_t)((ph - oh) / 2);
        return true;
    }
    if (strcmp(v, "top-left") == 0) {
        *ax = 0;
        *ay = 0;
        return true;
    }
    if (strcmp(v, "top-mid") == 0) {
        *ax = (int16_t)((pw - ow) / 2);
        *ay = 0;
        return true;
    }
    if (strcmp(v, "top-right") == 0) {
        *ax = (int16_t)(pw - ow);
        *ay = 0;
        return true;
    }
    if (strcmp(v, "left-mid") == 0) {
        *ax = 0;
        *ay = (int16_t)((ph - oh) / 2);
        return true;
    }
    if (strcmp(v, "right-mid") == 0) {
        *ax = (int16_t)(pw - ow);
        *ay = (int16_t)((ph - oh) / 2);
        return true;
    }
    if (strcmp(v, "bottom-left") == 0) {
        *ax = 0;
        *ay = (int16_t)(ph - oh);
        return true;
    }
    if (strcmp(v, "bottom-mid") == 0) {
        *ax = (int16_t)((pw - ow) / 2);
        *ay = (int16_t)(ph - oh);
        return true;
    }
    if (strcmp(v, "bottom-right") == 0) {
        *ax = (int16_t)(pw - ow);
        *ay = (int16_t)(ph - oh);
        return true;
    }
    return false;
}

// Apply common geometry, flex layout, and styling attributes to `obj` in a single pass.
static bool apply_common_attrs(Parser *p, oe_ui_obj_t *obj, oe_ui_obj_t *parent,
                               const AttrKV *attrs, uint8_t count) {
    int16_t parent_w = parent ? parent->w : p->ctx->dirty.width;
    int16_t parent_h = parent ? parent->h : p->ctx->dirty.height;

    const AttrKV *a_w     = nullptr;
    const AttrKV *a_h     = nullptr;
    const AttrKV *a_x     = nullptr;
    const AttrKV *a_y     = nullptr;
    const AttrKV *a_align = nullptr;
    const AttrKV *a_flow  = nullptr;
    const AttrKV *a_main  = nullptr;
    const AttrKV *a_cross = nullptr;
    const AttrKV *a_gap   = nullptr;

    bool    style_dirty         = false;
    bool    has_explicit_bg_opa = false;
    int32_t explicit_bg_opa     = 255;

    for (uint8_t i = 0; i < count; ++i) {
        const AttrKV *a = &attrs[i];
        switch (a->name[0]) {
            case 'w':
                if (a->name[1] == '\0') a_w = a;
                break;
            case 'h':
                if (a->name[1] == '\0') {
                    a_h = a;
                } else if (strcmp(a->name, "hidden") == 0) {
                    bool ok = true;
                    const char *v = resolve_token(p, a->val, &ok);
                    bool hid = false;
                    if (!ok || !parse_bool(v, &hid)) {
                        set_err(p, OE_XML_RT_ERR_BAD_VALUE, a->line, a->col);
                        return false;
                    }
                    oe_ui_set_visible(p->ctx, obj, !hid);
                }
                break;
            case 'x':
                if (a->name[1] == '\0') a_x = a;
                break;
            case 'y':
                if (a->name[1] == '\0') a_y = a;
                break;
            case 'a':
                if (strcmp(a->name, "align") == 0) a_align = a;
                break;
            case 'f':
                if (strcmp(a->name, "flow") == 0) {
                    a_flow = a;
                } else if (strcmp(a->name, "font") == 0) {
                    bool ok = true;
                    const char *v = resolve_token(p, a->val, &ok);
                    const oe_bm_font_t *f = ok ? resolve_font(v, &ok) : nullptr;
                    if (!ok || !f) {
                        set_err(p, OE_XML_RT_ERR_BAD_VALUE, a->line, a->col);
                        return false;
                    }
                    obj->style.font = f;
                    style_dirty = true;
                }
                break;
            case 'm':
                if (strcmp(a->name, "main") == 0) a_main = a;
                break;
            case 'c':
                if (strcmp(a->name, "cross") == 0) a_cross = a;
                break;
            case 'g':
                if (strcmp(a->name, "gap") == 0) a_gap = a;
                break;
            case 'b':
                if (strcmp(a->name, "bg") == 0) {
                    bool ok = true;
                    const char *v = resolve_token(p, a->val, &ok);
                    oe_ui_color_t c;
                    if (!ok || (!is_expr_str(v) && !parse_color(v, &c))) {
                        set_err(p, OE_XML_RT_ERR_BAD_VALUE, a->line, a->col);
                        return false;
                    }
                    if (!is_expr_str(v)) {
                        obj->style.bg_color = c;
                        if (!has_explicit_bg_opa || explicit_bg_opa > 0) {
                            obj->style.has_bg = true;
                        }
                        style_dirty = true;
                    }
                } else if (strcmp(a->name, "bg-opa") == 0) {
                    bool ok = true;
                    const char *v = resolve_token(p, a->val, &ok);
                    int32_t opa = 0;
                    if (!ok || !parse_i32(v, &opa) || opa < 0 || opa > 255) {
                        set_err(p, OE_XML_RT_ERR_BAD_VALUE, a->line, a->col);
                        return false;
                    }
                    obj->style.opacity  = (uint8_t)opa;
                    obj->style.has_bg   = (opa > 0);
                    has_explicit_bg_opa = true;
                    explicit_bg_opa     = opa;
                    style_dirty = true;
                } else if (strcmp(a->name, "border") == 0) {
                    bool ok = true;
                    const char *v = resolve_token(p, a->val, &ok);
                    int32_t bw = 0;
                    if (!ok || !parse_i32(v, &bw) || bw < 0 || bw > 255) {
                        set_err(p, OE_XML_RT_ERR_BAD_VALUE, a->line, a->col);
                        return false;
                    }
                    obj->style.border_width = (uint8_t)bw;
                    style_dirty = true;
                } else if (strcmp(a->name, "border-color") == 0) {
                    bool ok = true;
                    const char *v = resolve_token(p, a->val, &ok);
                    oe_ui_color_t c;
                    if (!ok || (!is_expr_str(v) && !parse_color(v, &c))) {
                        set_err(p, OE_XML_RT_ERR_BAD_VALUE, a->line, a->col);
                        return false;
                    }
                    if (!is_expr_str(v)) {
                        obj->style.border_color = c;
                        style_dirty = true;
                    }
                }
                break;
            case 't':
                if (strcmp(a->name, "text-color") == 0) {
                    bool ok = true;
                    const char *v = resolve_token(p, a->val, &ok);
                    oe_ui_color_t c;
                    if (!ok || (!is_expr_str(v) && !parse_color(v, &c))) {
                        set_err(p, OE_XML_RT_ERR_BAD_VALUE, a->line, a->col);
                        return false;
                    }
                    if (!is_expr_str(v)) {
                        obj->style.text_color = c;
                        style_dirty = true;
                    }
                } else if (strcmp(a->name, "text-align") == 0) {
                    bool ok = true;
                    const char *v = resolve_token(p, a->val, &ok);
                    if (!ok) {
                        set_err(p, OE_XML_RT_ERR_BAD_VALUE, a->line, a->col);
                        return false;
                    }
                    if (strcmp(v, "left") == 0) obj->style.text_align = OE_UI_TEXT_LEFT;
                    else if (strcmp(v, "center") == 0) obj->style.text_align = OE_UI_TEXT_CENTER;
                    else if (strcmp(v, "right") == 0) obj->style.text_align = OE_UI_TEXT_RIGHT;
                    else if (strcmp(v, "auto") == 0) obj->style.text_align = OE_UI_TEXT_AUTO;
                    else {
                        set_err(p, OE_XML_RT_ERR_BAD_VALUE, a->line, a->col);
                        return false;
                    }
                    style_dirty = true;
                }
                break;
            case 'r':
                if (strcmp(a->name, "radius") == 0) {
                    bool ok = true;
                    const char *v = resolve_token(p, a->val, &ok);
                    int32_t r = 0;
                    if (!ok || !parse_i32(v, &r) || r < 0 || r > 255) {
                        set_err(p, OE_XML_RT_ERR_BAD_VALUE, a->line, a->col);
                        return false;
                    }
                    obj->style.radius = (uint8_t)r;
                    style_dirty = true;
                }
                break;
            case 'p':
                if (strcmp(a->name, "pad") == 0) {
                    bool ok = true;
                    const char *v = resolve_token(p, a->val, &ok);
                    int32_t pad = 0;
                    if (!ok || !parse_i32(v, &pad) || pad < 0 || pad > 127) {
                        set_err(p, OE_XML_RT_ERR_BAD_VALUE, a->line, a->col);
                        return false;
                    }
                    oe_ui_set_padding(p->ctx, obj, (int8_t)pad, (int8_t)pad);
                }
                break;
            case 'i':
            case 'k':
            case 's':
                if (strcmp(a->name, "indicator.bg") == 0 ||
                    strcmp(a->name, "knob.bg") == 0 ||
                    strcmp(a->name, "selected.bg") == 0) {
                    bool ok = true;
                    const char *v = resolve_token(p, a->val, &ok);
                    oe_ui_color_t c;
                    if (!ok || (!is_expr_str(v) && !parse_color(v, &c))) {
                        set_err(p, OE_XML_RT_ERR_BAD_VALUE, a->line, a->col);
                        return false;
                    }
                    if (!is_expr_str(v)) {
                        obj->style.accent_color = c;
                        style_dirty = true;
                    }
                }
                break;
            default:
                break;
        }
    }

    // 1. Size first (so align / x="center" / y="center" use the final w/h)
    bool has_w = false, has_h = false;
    int16_t new_w = obj->w;
    int16_t new_h = obj->h;

    if (a_w) {
        bool ok = true;
        const char *v = resolve_token(p, a_w->val, &ok);
        bool is_content = false;
        if (!ok || !parse_size_attr(v, parent_w, &new_w, &is_content)) {
            set_err(p, OE_XML_RT_ERR_BAD_VALUE, a_w->line, a_w->col);
            return false;
        }
        if (!is_content) has_w = true;
    }
    if (a_h) {
        bool ok = true;
        const char *v = resolve_token(p, a_h->val, &ok);
        bool is_content = false;
        if (!ok || !parse_size_attr(v, parent_h, &new_h, &is_content)) {
            set_err(p, OE_XML_RT_ERR_BAD_VALUE, a_h->line, a_h->col);
            return false;
        }
        if (!is_content) has_h = true;
    }
    if (has_w || has_h) {
        oe_ui_set_size(p->ctx, obj, new_w, new_h);
    }

    // 2. Position & Anchor (align, x, y)
    if (a_align) {
        bool ok = true;
        const char *av = resolve_token(p, a_align->val, &ok);
        int16_t ax = 0, ay = 0;
        if (!ok || !parse_anchor(av, parent_w, parent_h, obj->w, obj->h, &ax, &ay)) {
            set_err(p, OE_XML_RT_ERR_BAD_VALUE, a_align->line, a_align->col);
            return false;
        }
        int16_t x_ofs = 0, y_ofs = 0;
        if (a_x) {
            const char *xv = resolve_token(p, a_x->val, &ok);
            if (!ok || (strcmp(xv, "center") != 0 && !parse_i16(xv, &x_ofs))) {
                set_err(p, OE_XML_RT_ERR_BAD_VALUE, a_x->line, a_x->col);
                return false;
            }
        }
        if (a_y) {
            const char *yv = resolve_token(p, a_y->val, &ok);
            if (!ok || (strcmp(yv, "center") != 0 && !parse_i16(yv, &y_ofs))) {
                set_err(p, OE_XML_RT_ERR_BAD_VALUE, a_y->line, a_y->col);
                return false;
            }
        }
        oe_ui_set_pos(p->ctx, obj, (int16_t)(ax + x_ofs), (int16_t)(ay + y_ofs));
    } else if (a_x || a_y) {
        int16_t new_x = obj->x;
        int16_t new_y = obj->y;
        if (a_x) {
            bool ok = true;
            const char *v = resolve_token(p, a_x->val, &ok);
            if (!ok) {
                set_err(p, OE_XML_RT_ERR_BAD_VALUE, a_x->line, a_x->col);
                return false;
            }
            if (strcmp(v, "center") == 0) {
                new_x = (int16_t)((parent_w - obj->w) / 2);
            } else if (!parse_i16(v, &new_x)) {
                set_err(p, OE_XML_RT_ERR_BAD_VALUE, a_x->line, a_x->col);
                return false;
            }
        }
        if (a_y) {
            bool ok = true;
            const char *v = resolve_token(p, a_y->val, &ok);
            if (!ok) {
                set_err(p, OE_XML_RT_ERR_BAD_VALUE, a_y->line, a_y->col);
                return false;
            }
            if (strcmp(v, "center") == 0) {
                new_y = (int16_t)((parent_h - obj->h) / 2);
            } else if (!parse_i16(v, &new_y)) {
                set_err(p, OE_XML_RT_ERR_BAD_VALUE, a_y->line, a_y->col);
                return false;
            }
        }
        oe_ui_set_pos(p->ctx, obj, new_x, new_y);
    }

    // 3. Flex layout (flow, main, cross, gap)
    if (a_flow || a_main || a_cross || a_gap) {
        oe_ui_layout_t layout  = obj->layout;
        oe_ui_align_t  main_a  = obj->align_main;
        oe_ui_align_t  cross_a = obj->align_cross;
        int8_t         gap     = obj->style.gap;

        if (a_flow) {
            bool ok = true;
            const char *v = resolve_token(p, a_flow->val, &ok);
            if (!ok) {
                set_err(p, OE_XML_RT_ERR_BAD_VALUE, a_flow->line, a_flow->col);
                return false;
            }
            if (strcmp(v, "row") == 0) layout = OE_UI_LAYOUT_FLEX_ROW;
            else if (strcmp(v, "column") == 0 || strcmp(v, "col") == 0) layout = OE_UI_LAYOUT_FLEX_COL;
            else if (strcmp(v, "none") == 0) layout = OE_UI_LAYOUT_NONE;
            else {
                set_err(p, OE_XML_RT_ERR_BAD_VALUE, a_flow->line, a_flow->col);
                return false;
            }
        }
        if (a_main) {
            bool ok = true;
            const char *v = resolve_token(p, a_main->val, &ok);
            if (!ok) {
                set_err(p, OE_XML_RT_ERR_BAD_VALUE, a_main->line, a_main->col);
                return false;
            }
            if (strcmp(v, "start") == 0) main_a = OE_UI_ALIGN_START;
            else if (strcmp(v, "center") == 0) main_a = OE_UI_ALIGN_CENTER;
            else if (strcmp(v, "end") == 0) main_a = OE_UI_ALIGN_END;
            else if (strcmp(v, "between") == 0 || strcmp(v, "space-between") == 0 ||
                     strcmp(v, "around") == 0 || strcmp(v, "evenly") == 0) {
                main_a = OE_UI_ALIGN_SPACE_BETWEEN;
            } else {
                set_err(p, OE_XML_RT_ERR_BAD_VALUE, a_main->line, a_main->col);
                return false;
            }
        }
        if (a_cross) {
            bool ok = true;
            const char *v = resolve_token(p, a_cross->val, &ok);
            if (!ok) {
                set_err(p, OE_XML_RT_ERR_BAD_VALUE, a_cross->line, a_cross->col);
                return false;
            }
            if (strcmp(v, "start") == 0) cross_a = OE_UI_ALIGN_START;
            else if (strcmp(v, "center") == 0) cross_a = OE_UI_ALIGN_CENTER;
            else if (strcmp(v, "end") == 0) cross_a = OE_UI_ALIGN_END;
            else {
                set_err(p, OE_XML_RT_ERR_BAD_VALUE, a_cross->line, a_cross->col);
                return false;
            }
        }
        if (a_gap) {
            bool ok = true;
            const char *v = resolve_token(p, a_gap->val, &ok);
            int32_t g = 0;
            if (!ok || !parse_i32(v, &g) || g < 0 || g > 127) {
                set_err(p, OE_XML_RT_ERR_BAD_VALUE, a_gap->line, a_gap->col);
                return false;
            }
            gap = (int8_t)g;
        }
        oe_ui_set_layout(p->ctx, obj, layout, main_a, cross_a, gap);
    }

    if (style_dirty) {
        oe_ui_invalidate(p->ctx, obj);
    }
    return true;
}

static bool get_int_attr(Parser *p, const AttrKV *attrs, uint8_t count,
                         const char *name, int32_t def_val, int32_t *out, bool *present = nullptr,
                         bool allow_expr = false) {
    if (present) *present = false;
    const AttrKV *a = find_attr(attrs, count, name);
    if (!a) {
        *out = def_val;
        return true;
    }
    bool ok = true;
    const char *v = resolve_token(p, a->val, &ok);
    if (ok && allow_expr && is_expr_str(v)) {
        *out = def_val;
        return true;
    }
    if (!ok || !parse_i32(v, out)) {
        set_err(p, OE_XML_RT_ERR_BAD_VALUE, a->line, a->col);
        return false;
    }
    if (present) *present = true;
    return true;
}

static bool get_bool_attr(Parser *p, const AttrKV *attrs, uint8_t count,
                          const char *name, bool def_val, bool *out, bool *present = nullptr,
                          bool allow_expr = false) {
    if (present) *present = false;
    const AttrKV *a = find_attr(attrs, count, name);
    if (!a) {
        *out = def_val;
        return true;
    }
    bool ok = true;
    const char *v = resolve_token(p, a->val, &ok);
    if (ok && allow_expr && is_expr_str(v)) {
        *out = def_val;
        return true;
    }
    if (!ok || !parse_bool(v, out)) {
        set_err(p, OE_XML_RT_ERR_BAD_VALUE, a->line, a->col);
        return false;
    }
    if (present) *present = true;
    return true;
}

static const char *get_str_attr(Parser *p, const AttrKV *attrs, uint8_t count,
                                const char *name, const char *def_val, bool *ok_out) {
    *ok_out = true;
    const AttrKV *a = find_attr(attrs, count, name);
    if (!a) return def_val;
    bool ok = true;
    const char *v = resolve_token(p, a->val, &ok);
    if (!ok) {
        set_err(p, OE_XML_RT_ERR_BAD_VALUE, a->line, a->col);
        *ok_out = false;
        return nullptr;
    }
    return v;
}

static oe_ui_obj_t *current_parent_obj(const Parser *p) {
    for (int i = (int)p->depth - 1; i >= 0; --i) {
        if (p->stack[i].obj != nullptr) {
            return p->stack[i].obj;
        }
    }
    return nullptr;
}

static bool is_currently_skipping(const Parser *p) {
    return (p->depth > 0u) && p->stack[p->depth - 1u].skipping;
}

static bool handle_open_element(Parser *p, const char *tag, const AttrKV *attrs, uint8_t attr_count,
                                bool self_closing, uint32_t tag_line, uint32_t tag_col) {
    if (p->depth >= OE_XML_RT_MAX_DEPTH) {
        set_err(p, OE_XML_RT_ERR_DEPTH_OVERFLOW, tag_line, tag_col);
        return false;
    }

    TagKind kind = classify_tag(tag);
    if (kind == TagKind::Unknown) {
        set_err(p, OE_XML_RT_ERR_UNKNOWN_TAG, tag_line, tag_col);
        return false;
    }

    bool skipping = is_currently_skipping(p);
    oe_ui_obj_t *created = nullptr;

    if (!skipping) {
        switch (kind) {
            case TagKind::OeProject: {
                if (const AttrKV *a = find_attr(attrs, attr_count, "start")) {
                    copy_utf8_safe(p->project_start, sizeof(p->project_start), a->val);
                }
                break;
            }

            case TagKind::Panel:
            case TagKind::Theme:
                break;

            case TagKind::MetaSkip:
                skipping = true;
                break;

            case TagKind::Value: {
                const AttrKV *an = find_attr(attrs, attr_count, "name");
                const AttrKV *av = find_attr(attrs, attr_count, "v");
                if (!an || !av || !is_valid_token_name(an->val)) {
                    set_err(p, OE_XML_RT_ERR_BAD_VALUE, an ? an->line : tag_line, an ? an->col : tag_col);
                    return false;
                }
                if (const AttrKV *at = find_attr(attrs, attr_count, "type")) {
                    if (strcmp(at->val, "color") == 0) {
                        oe_ui_color_t dummy;
                        if (!parse_color(av->val, &dummy)) {
                            set_err(p, OE_XML_RT_ERR_BAD_VALUE, av->line, av->col);
                            return false;
                        }
                    } else if (strcmp(at->val, "int") == 0) {
                        int32_t dummy = 0;
                        if (!parse_i32(av->val, &dummy)) {
                            set_err(p, OE_XML_RT_ERR_BAD_VALUE, av->line, av->col);
                            return false;
                        }
                    } else if (strcmp(at->val, "string") != 0) {
                        set_err(p, OE_XML_RT_ERR_BAD_VALUE, at->line, at->col);
                        return false;
                    }
                }
                // Update existing token or append new one
                TokenEntry *slot = nullptr;
                for (uint8_t i = 0; i < p->token_count; ++i) {
                    if (strcmp(p->tokens[i].name, an->val) == 0) {
                        slot = &p->tokens[i];
                        break;
                    }
                }
                if (!slot) {
                    if (p->token_count >= OE_XML_RT_MAX_TOKENS) {
                        set_err(p, OE_XML_RT_ERR_TOKEN_OVERFLOW, tag_line, tag_col);
                        return false;
                    }
                    slot = &p->tokens[p->token_count++];
                }
                copy_utf8_safe(slot->name, sizeof(slot->name), an->val);
                copy_utf8_safe(slot->val, sizeof(slot->val), av->val);
                break;
            }

            case TagKind::Page: {
                const char *want = p->target_page ? p->target_page
                                                  : (p->project_start[0] ? p->project_start : nullptr);
                const AttrKV *an = find_attr(attrs, attr_count, "name");
                bool match = false;
                if (!p->page_loaded) {
                    if (!want) {
                        match = true;
                    } else if (an && strcmp(an->val, want) == 0) {
                        match = true;
                    }
                }
                if (!match) {
                    skipping = true;
                    break;
                }
                created = oe_ui_screen_create(p->ctx);
                if (!created) {
                    set_err(p, OE_XML_RT_ERR_POOL_FULL, tag_line, tag_col);
                    return false;
                }
                p->root_screen = created;
                p->page_loaded = true;
                p->objects_created++;
                if (!apply_common_attrs(p, created, nullptr, attrs, attr_count)) {
                    return false;
                }
                break;
            }

            default: {
                // Widget elements require a parent screen/container
                oe_ui_obj_t *parent = current_parent_obj(p);
                if (!parent) {
                    set_err(p, OE_XML_RT_ERR_SYNTAX, tag_line, tag_col);
                    return false;
                }

                switch (kind) {
                    case TagKind::Box:
                        created = oe_ui_card_create(p->ctx, parent, 100, 100);
                        break;

                    case TagKind::Label: {
                        bool ok = true;
                        const char *txt = get_str_attr(p, attrs, attr_count, "text", "", &ok);
                        if (!ok) return false;
                        created = oe_ui_label_create(p->ctx, parent, txt);
                        break;
                    }

                    case TagKind::Button: {
                        bool ok = true;
                        const char *txt = get_str_attr(p, attrs, attr_count, "text", "", &ok);
                        if (!ok) return false;
                        created = oe_ui_button_create(p->ctx, parent, txt, 120, 44);
                        break;
                    }

                    case TagKind::Switch: {
                        bool chk = false;
                        if (!get_bool_attr(p, attrs, attr_count, "checked", false, &chk)) return false;
                        created = oe_ui_switch_create(p->ctx, parent, chk);
                        break;
                    }

                    case TagKind::Checkbox: {
                        bool ok = true;
                        const char *txt = get_str_attr(p, attrs, attr_count, "text", "", &ok);
                        if (!ok) return false;
                        bool chk = false;
                        if (!get_bool_attr(p, attrs, attr_count, "checked", false, &chk)) return false;
                        created = oe_ui_checkbox_create(p->ctx, parent, txt, chk);
                        break;
                    }

                    case TagKind::Slider: {
                        int32_t mn = 0, mx = 100, val = 0;
                        if (!get_int_attr(p, attrs, attr_count, "min", 0, &mn)) return false;
                        if (!get_int_attr(p, attrs, attr_count, "max", 100, &mx)) return false;
                        if (!get_int_attr(p, attrs, attr_count, "value", mn, &val, nullptr, true)) return false;
                        created = oe_ui_slider_create(p->ctx, parent, 180, mn, mx, val);
                        break;
                    }

                    case TagKind::Arc: {
                        int32_t mn = 0, mx = 100, val = 0;
                        if (!get_int_attr(p, attrs, attr_count, "min", 0, &mn)) return false;
                        if (!get_int_attr(p, attrs, attr_count, "max", 100, &mx)) return false;
                        if (!get_int_attr(p, attrs, attr_count, "value", mn, &val, nullptr, true)) return false;
                        created = oe_ui_arc_create(p->ctx, parent, 120, mn, mx, val);
                        break;
                    }

                    case TagKind::Bar: {
                        int32_t mn = 0, mx = 100, val = 0;
                        if (!get_int_attr(p, attrs, attr_count, "min", 0, &mn)) return false;
                        if (!get_int_attr(p, attrs, attr_count, "max", 100, &mx)) return false;
                        if (!get_int_attr(p, attrs, attr_count, "value", mn, &val, nullptr, true)) return false;
                        created = oe_ui_bar_create(p->ctx, parent, 160, 16, mn, mx, val);
                        break;
                    }

                    case TagKind::Roller: {
                        bool inf = false;
                        bool has_inf = false;
                        if (!get_bool_attr(p, attrs, attr_count, "infinite", false, &inf, &has_inf)) return false;
                        bool ok = true;
                        const char *raw_opts = get_str_attr(p, attrs, attr_count, "options", nullptr, &ok);
                        if (!ok) return false;
                        created = oe_ui_picker_create(p->ctx, parent);
                        if (created) {
                            if (raw_opts != nullptr) {
                                char opts_buf[kMaxAttrVal];
                                unescape_pipe_options(raw_opts, opts_buf, sizeof(opts_buf));
                                (void)oe_ui_picker_set_options(p->ctx, created, opts_buf, inf);
                            } else if (has_inf) {
                                (void)oe_ui_picker_set_options(p->ctx, created, "Option 1\nOption 2\nOption 3", inf);
                            }
                            int32_t rows = 3;
                            bool has_rows = false;
                            if (!get_int_attr(p, attrs, attr_count, "rows", 3, &rows, &has_rows)) return false;
                            if (has_rows) {
                                if (rows < 1 || rows > 255) {
                                    const AttrKV *ar = find_attr(attrs, attr_count, "rows");
                                    set_err(p, OE_XML_RT_ERR_BAD_VALUE, ar->line, ar->col);
                                    return false;
                                }
                                oe_ui_picker_set_visible_rows(p->ctx, created, (uint8_t)rows);
                            }
                            int32_t sel = 0;
                            bool has_sel = false;
                            const char *sel_attr = "selected";
                            if (!get_int_attr(p, attrs, attr_count, "selected", 0, &sel, &has_sel, true)) return false;
                            if (!has_sel) {
                                sel_attr = "value";
                                if (!get_int_attr(p, attrs, attr_count, "value", 0, &sel, &has_sel, true)) return false;
                            }
                            if (has_sel) {
                                uint32_t cnt = oe_ui_picker_get_count(created);
                                if (sel < 0 || (cnt > 0u && (uint32_t)sel >= cnt)) {
                                    const AttrKV *as = find_attr(attrs, attr_count, sel_attr);
                                    set_err(p, OE_XML_RT_ERR_BAD_VALUE, as->line, as->col);
                                    return false;
                                }
                                oe_ui_picker_set_selected(p->ctx, created, (uint32_t)sel, false);
                            }
                        }
                        break;
                    }

                    case TagKind::Chart: {
                        int32_t mn = 0, mx = 100;
                        if (!get_int_attr(p, attrs, attr_count, "min", 0, &mn)) return false;
                        if (!get_int_attr(p, attrs, attr_count, "max", 100, &mx)) return false;
                        created = oe_ui_chart_create(p->ctx, parent, 180, 90, (float)mn, (float)mx);
                        break;
                    }

                    case TagKind::Spinner: {
                        created = oe_ui_spinner_create(p->ctx, parent, 48);
                        if (created) {
                            int32_t ms = 1000, sweep = 60;
                            bool has_ms = false, has_sw = false;
                            if (!get_int_attr(p, attrs, attr_count, "ms", 1000, &ms, &has_ms)) return false;
                            if (!get_int_attr(p, attrs, attr_count, "sweep", 60, &sweep, &has_sw)) return false;
                            if (has_ms && (ms < 100 || ms > 60000)) {
                                const AttrKV *am = find_attr(attrs, attr_count, "ms");
                                set_err(p, OE_XML_RT_ERR_BAD_VALUE, am->line, am->col);
                                return false;
                            }
                            if (has_sw && (sweep < 10 || sweep > 350)) {
                                const AttrKV *as = find_attr(attrs, attr_count, "sweep");
                                set_err(p, OE_XML_RT_ERR_BAD_VALUE, as->line, as->col);
                                return false;
                            }
                            if (has_ms || has_sw) {
                                oe_ui_spinner_set_anim_params(p->ctx, created, (uint32_t)ms, (uint32_t)sweep);
                            }
                        }
                        break;
                    }

                    case TagKind::Led: {
                        created = oe_ui_led_create(p->ctx, parent, 20);
                        if (created) {
                            if (const AttrKV *ac = find_attr(attrs, attr_count, "color")) {
                                bool ok = true;
                                const char *v = resolve_token(p, ac->val, &ok);
                                oe_ui_color_t c;
                                if (!ok || !parse_color(v, &c)) {
                                    set_err(p, OE_XML_RT_ERR_BAD_VALUE, ac->line, ac->col);
                                    return false;
                                }
                                created->style.accent_color = c;
                            }
                            int32_t br = 255;
                            bool has_br = false;
                            if (!get_int_attr(p, attrs, attr_count, "brightness", 255, &br, &has_br, true)) return false;
                            if (has_br) {
                                if (br < 0 || br > 255) {
                                    const AttrKV *ab = find_attr(attrs, attr_count, "brightness");
                                    set_err(p, OE_XML_RT_ERR_BAD_VALUE, ab->line, ab->col);
                                    return false;
                                }
                                oe_ui_led_set_brightness(p->ctx, created, (uint8_t)br);
                            } else {
                                bool on = true;
                                bool has_on = false;
                                if (!get_bool_attr(p, attrs, attr_count, "on", true, &on, &has_on, true)) return false;
                                if (has_on) {
                                    oe_ui_led_set_brightness(p->ctx, created,
                                                             on ? OE_UI_LED_BRIGHT_MAX : OE_UI_LED_BRIGHT_MIN);
                                }
                            }
                        }
                        break;
                    }

                    case TagKind::Dropdown: {
                        bool ok = true;
                        const char *raw_opts = get_str_attr(p, attrs, attr_count, "options", "", &ok);
                        if (!ok) return false;
                        // Convert unescaped '|' separators to '\n' and '\|' to '|'
                        char opts_buf[kMaxAttrVal];
                        unescape_pipe_options(raw_opts, opts_buf, sizeof(opts_buf));
                        created = oe_ui_dropdown_create(p->ctx, parent, 160, 40, opts_buf);
                        if (created) {
                            int32_t sel = 0;
                            bool has_sel = false;
                            const char *sel_attr = "selected";
                            if (!get_int_attr(p, attrs, attr_count, "selected", 0, &sel, &has_sel, true)) return false;
                            if (!has_sel) {
                                sel_attr = "value";
                                if (!get_int_attr(p, attrs, attr_count, "value", 0, &sel, &has_sel, true)) return false;
                            }
                            if (has_sel) {
                                if (sel < 0 || sel >= (int32_t)created->data.dd_count) {
                                    const AttrKV *as = find_attr(attrs, attr_count, sel_attr);
                                    set_err(p, OE_XML_RT_ERR_BAD_VALUE, as->line, as->col);
                                    return false;
                                }
                                oe_ui_dropdown_set_selected(p->ctx, created, (uint8_t)sel);
                            }
                        }
                        break;
                    }

                    case TagKind::TextInput: {
                        bool ok = true;
                        const char *ph = get_str_attr(p, attrs, attr_count, "placeholder", "", &ok);
                        if (!ok) return false;
                        created = oe_ui_text_input_create(p->ctx, parent, 180, 40, ph);
                        if (created) {
                            const char *txt = get_str_attr(p, attrs, attr_count, "text", nullptr, &ok);
                            if (!ok) return false;
                            if (txt) {
                                oe_ui_text_input_set_text(p->ctx, created, txt);
                            }
                            bool pw = false;
                            bool has_pw = false;
                            if (!get_bool_attr(p, attrs, attr_count, "password", false, &pw, &has_pw)) return false;
                            if (has_pw) {
                                oe_ui_text_input_set_password(p->ctx, created, pw);
                            }
                        }
                        break;
                    }

                    default:
                        break;
                }

                if (!created) {
                    set_err(p, OE_XML_RT_ERR_POOL_FULL, tag_line, tag_col);
                    return false;
                }
                p->objects_created++;
                if (!apply_common_attrs(p, created, parent, attrs, attr_count)) {
                    return false;
                }
                break;
            }
        }
    }

    if (!self_closing) {
        StackFrame *f = &p->stack[p->depth++];
        size_t tn = strlen(tag);
        if (tn >= kMaxTagLen) tn = kMaxTagLen - 1u;
        memcpy(f->tag, tag, tn);
        f->tag[tn]  = '\0';
        f->kind     = kind;
        f->obj      = created;
        f->skipping = skipping;
    }

    return true;
}

static bool handle_close_element(Parser *p, const char *tag, uint32_t tag_line, uint32_t tag_col) {
    if (p->depth == 0u) {
        set_err(p, OE_XML_RT_ERR_UNMATCHED_CLOSE, tag_line, tag_col);
        return false;
    }
    const StackFrame *top = &p->stack[p->depth - 1u];
    if (strcmp(top->tag, tag) != 0) {
        set_err(p, OE_XML_RT_ERR_UNMATCHED_CLOSE, tag_line, tag_col);
        return false;
    }
    p->depth--;
    return true;
}

static bool parse_document(Parser *p) {
    // Strip optional UTF-8 BOM (EF BB BF)
    if (p->len >= 3u &&
        (uint8_t)p->buf[0] == 0xEFu &&
        (uint8_t)p->buf[1] == 0xBBu &&
        (uint8_t)p->buf[2] == 0xBFu) {
        p->pos += 3u;
    }

    bool saw_root = false;

    while (p->pos < p->len) {
        // Consume text / whitespace between tags (validating UTF-8 and entities)
        while (p->pos < p->len && p->buf[p->pos] != '<') {
            char c = p->buf[p->pos];
            if (c == '&') {
                uint32_t al = p->line;
                uint32_t ac = p->col;
                p->pos++;
                p->col++;
                char   dummy[8];
                size_t dlen = 0;
                if (!parse_entity(p, dummy, sizeof(dummy), &dlen, al, ac)) {
                    return false;
                }
                continue;
            }
            if (c == ']' && starts_with(p, "]]>")) {
                set_err_here(p, OE_XML_RT_ERR_SYNTAX);
                return false;
            }
            if (!advance_char(p)) return false;
        }

        if (p->pos >= p->len) break;

        // At '<'
        uint32_t lt_line = p->line;
        uint32_t lt_col  = p->col;

        if (starts_with(p, "<!--")) {
            if (!skip_comment(p)) return false;
            continue;
        }
        if (starts_with(p, "<?")) {
            if (saw_root) {
                set_err(p, OE_XML_RT_ERR_FORBIDDEN, lt_line, lt_col);
                return false;
            }
            if (!skip_xml_decl(p)) return false;
            continue;
        }
        if (starts_with(p, "<!")) {
            set_err(p, OE_XML_RT_ERR_FORBIDDEN, lt_line, lt_col);
            return false;
        }

        // Advance past '<'
        p->pos++;
        p->col++;
        if (p->pos >= p->len) {
            set_err(p, OE_XML_RT_ERR_TRUNCATED, lt_line, lt_col);
            return false;
        }

        // Closing tag: </name>
        if (p->buf[p->pos] == '/') {
            p->pos++;
            p->col++;
            char close_tag[kMaxTagLen];
            if (!parse_name(p, close_tag, sizeof(close_tag))) return false;
            if (!skip_ws(p)) return false;
            if (p->pos >= p->len) {
                set_err(p, OE_XML_RT_ERR_TRUNCATED, lt_line, lt_col);
                return false;
            }
            if (p->buf[p->pos] != '>') {
                set_err_here(p, OE_XML_RT_ERR_SYNTAX);
                return false;
            }
            p->pos++;
            p->col++;
            if (!handle_close_element(p, close_tag, lt_line, lt_col)) return false;
            continue;
        }

        // Opening or self-closing tag: <name attr="val" ... [/]>
        if (p->depth == 0u && saw_root) {
            set_err(p, OE_XML_RT_ERR_SYNTAX, lt_line, lt_col);
            return false;
        }
        if (++p->elements_seen > OE_XML_RT_MAX_ELEMENTS) {
            set_err(p, OE_XML_RT_ERR_BAD_VALUE, lt_line, lt_col);
            return false;
        }
        saw_root = true;
        char open_tag[kMaxTagLen];
        if (!parse_name(p, open_tag, sizeof(open_tag))) return false;

        AttrKV *attrs        = s_scratch.attrs;
        uint8_t attr_count   = 0;
        bool    self_closing = false;

        while (true) {
            bool had_ws = (p->pos < p->len && is_ws(p->buf[p->pos]));
            if (!skip_ws(p)) return false;
            if (p->pos >= p->len) {
                set_err(p, OE_XML_RT_ERR_TRUNCATED, lt_line, lt_col);
                return false;
            }
            if (p->buf[p->pos] == '>') {
                p->pos++;
                p->col++;
                break;
            }
            if (p->buf[p->pos] == '/') {
                p->pos++;
                p->col++;
                if (p->pos >= p->len) {
                    set_err(p, OE_XML_RT_ERR_TRUNCATED, lt_line, lt_col);
                    return false;
                }
                if (p->buf[p->pos] != '>') {
                    set_err_here(p, OE_XML_RT_ERR_SYNTAX);
                    return false;
                }
                p->pos++;
                p->col++;
                self_closing = true;
                break;
            }
            if (!had_ws) {
                set_err_here(p, OE_XML_RT_ERR_SYNTAX);
                return false;
            }

            uint32_t al = p->line;
            uint32_t ac = p->col;
            char aname[kMaxAttrName];
            if (!parse_name(p, aname, sizeof(aname))) return false;
            if (!skip_ws(p)) return false;
            if (p->pos >= p->len) {
                set_err(p, OE_XML_RT_ERR_TRUNCATED, al, ac);
                return false;
            }
            if (p->buf[p->pos] != '=') {
                set_err_here(p, OE_XML_RT_ERR_SYNTAX);
                return false;
            }
            p->pos++;
            p->col++;
            if (!skip_ws(p)) return false;

            if (find_attr(attrs, attr_count, aname) != nullptr) {
                set_err(p, OE_XML_RT_ERR_SYNTAX, al, ac);
                return false;
            }
            if (attr_count >= kMaxAttrsPerEl) {
                set_err(p, OE_XML_RT_ERR_BAD_VALUE, al, ac);
                return false;
            }
            AttrKV *dst = &attrs[attr_count];
            if (!parse_attr_value(p, dst->val, sizeof(dst->val))) return false;
            memcpy(dst->name, aname, sizeof(dst->name));
            dst->line = clamp_u16(al);
            dst->col  = clamp_u16(ac);
            attr_count++;
        }

        if (!handle_open_element(p, open_tag, attrs, attr_count, self_closing, lt_line, lt_col)) {
            return false;
        }
    }

    if (!saw_root) {
        set_err_here(p, OE_XML_RT_ERR_EMPTY);
        return false;
    }
    if (p->depth != 0u) {
        set_err_here(p, OE_XML_RT_ERR_TRUNCATED);
        return false;
    }
    if (!p->root_screen) {
        set_err_here(p, OE_XML_RT_ERR_BAD_VALUE);
        return false;
    }
    return true;
}

} // namespace

extern "C" {

oe_xml_rt_result_t oe_xml_rt_load_page(oe_ui_ctx_t *ctx,
                                       const char  *xml,
                                       size_t       len,
                                       const char  *page_name) {
    oe_xml_rt_result_t res;
    memset(&res, 0, sizeof(res));

    if (!ctx || !xml) {
        res.err  = OE_XML_RT_ERR_NULL_ARG;
        res.line = 1;
        res.col  = 1;
        return res;
    }
    if (len == 0u) {
        res.err  = OE_XML_RT_ERR_EMPTY;
        res.line = 1;
        res.col  = 1;
        return res;
    }
    if (len > OE_XML_RT_MAX_INPUT_BYTES) {
        res.err  = OE_XML_RT_ERR_BAD_VALUE;
        res.line = 1;
        res.col  = 1;
        return res;
    }

    XmlRtLockGuard lock;
    if (!lock.locked) {
        res.err  = OE_XML_RT_ERR_BAD_VALUE;
        res.line = 1;
        res.col  = 1;
        return res;
    }

    Parser &p          = s_scratch.parser;
    p.ctx              = ctx;
    p.buf              = xml;
    p.len              = len;
    p.pos              = 0u;
    p.line             = 1u;
    p.col              = 1u;
    p.target_page      = page_name;
    p.project_start[0] = '\0';
    p.token_count      = 0u;
    p.depth            = 0u;
    p.root_screen      = nullptr;
    p.objects_created  = 0u;
    p.elements_seen    = 0u;
    p.page_loaded      = false;
    p.err              = OE_XML_RT_OK;
    p.err_line         = 0u;
    p.err_col          = 0u;

    if (!parse_document(&p)) {
        if (p.root_screen) {
            oe_ui_obj_delete(ctx, p.root_screen);
        }
        res.err             = p.err;
        res.line            = p.err_line;
        res.col             = p.err_col;
        res.objects_created = 0;
        res.root_screen     = nullptr;
        return res;
    }

    if (p.root_screen) {
        if (ctx->active_screen == nullptr) {
            oe_ui_screen_load(ctx, p.root_screen);
        } else {
            oe_ui_obj_t       *prev_scr   = ctx->active_screen;
            oe_dirty_tracker_t prev_dirty = ctx->dirty;
            bool               prev_ld    = ctx->layout_dirty;
            ctx->active_screen            = p.root_screen;
            ctx->layout_dirty             = true;
            oe_ui_update_layout(ctx);
            ctx->active_screen            = prev_scr;
            ctx->dirty                    = prev_dirty;
            ctx->layout_dirty             = prev_ld;
            if (ctx->layout_dirty) {
                oe_ui_update_layout(ctx);
            }
        }
    }

    res.err             = OE_XML_RT_OK;
    res.line            = clamp_u16(p.line);
    res.col             = clamp_u16(p.col);
    res.objects_created = p.objects_created;
    res.root_screen     = p.root_screen;
    return res;
}

oe_xml_rt_result_t oe_xml_rt_load(oe_ui_ctx_t *ctx, const char *xml, size_t len) {
    return oe_xml_rt_load_page(ctx, xml, len, nullptr);
}

const char *oe_xml_rt_err_str(oe_xml_rt_err_t err) {
    switch (err) {
        case OE_XML_RT_OK:                       return "ok";
        case OE_XML_RT_ERR_NULL_ARG:             return "null argument";
        case OE_XML_RT_ERR_EMPTY:                return "empty input";
        case OE_XML_RT_ERR_TRUNCATED:            return "truncated tag or EOF";
        case OE_XML_RT_ERR_UNCLOSED_QUOTE:       return "unclosed quote";
        case OE_XML_RT_ERR_UNTERMINATED_COMMENT: return "unterminated comment";
        case OE_XML_RT_ERR_SYNTAX:               return "xml syntax error";
        case OE_XML_RT_ERR_DEPTH_OVERFLOW:       return "max nesting depth exceeded";
        case OE_XML_RT_ERR_UNMATCHED_CLOSE:      return "unmatched closing tag";
        case OE_XML_RT_ERR_UNKNOWN_TAG:          return "unknown tag";
        case OE_XML_RT_ERR_BAD_VALUE:            return "invalid attribute value";
        case OE_XML_RT_ERR_BAD_UTF8:             return "invalid utf-8 sequence";
        case OE_XML_RT_ERR_BAD_ENTITY:           return "invalid xml entity";
        case OE_XML_RT_ERR_POOL_FULL:            return "ui object pool full";
        case OE_XML_RT_ERR_TOKEN_OVERFLOW:       return "theme token table full";
        case OE_XML_RT_ERR_FORBIDDEN:            return "forbidden xml construct";
        default:                                 return "unknown error";
    }
}

} // extern "C"

#endif // OE_XML_RUNTIME
