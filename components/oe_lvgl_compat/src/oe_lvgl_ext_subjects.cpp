// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// LVGL Pro parity Phase 1 M2 — subjects, observers & widget data binding (LVGL 9 API names).
// Clean-room implementation on top of oe_ui; see docs/LVGL_PRO_PHASE1.md §1A and SM-10 in
// docs/STATE_MACHINES.md (INV-S1..INV-S4).

#include "oe_lvgl_compat.h"

#if defined(OE_LVGL_EXT_SUBJECTS) && OE_LVGL_EXT_SUBJECTS

#include <atomic>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__has_include)
#if __has_include("esp_heap_caps.h")
#include "esp_heap_caps.h"
#define OE_SUBJ_HAVE_HEAP_CAPS 1
#endif
#endif

typedef enum : uint8_t {
    K_USER = 0,
    K_LABEL,
    K_SLIDER,
    K_ARC,
    K_BAR,
    K_DROPDOWN,
    K_ROLLER,
    K_CHECKED,
    K_FLAG,
    K_STATE,
} obs_kind_t;

typedef enum : uint8_t { CMP_EQ = 0, CMP_NE, CMP_GT, CMP_GE, CMP_LT, CMP_LE } obs_cmp_t;

struct lv_observer_t {
    lv_subject_t    *subject;
    lv_observer_cb_t cb;
    lv_obj_t        *target;     // Bound widget (NULL for plain observers)
    void            *user_data;  // User data, or the printf format for label binders
    int32_t          ref;        // Flag/state binders: reference value
    uint16_t         next;       // Next observer of the same subject (pool index + 1)
    uint16_t         bits;       // Flag/state binders: LV_OBJ_FLAG_* / LV_STATE_* mask
    uint8_t          kind;       // obs_kind_t
    uint8_t          cmp;        // obs_cmp_t
    uint8_t          in_use;
    uint8_t          dead;       // Removed during a delivery; unlinked by the next sweep
    uint8_t          in_cb;      // Callback running (INV-S4 re-entrancy guard)
};

#define OE_SUBJECT_FLUSH_MAX_DEPTH 8
typedef struct {
    lv_subject_t **items;
    uint8_t        count;
} flush_frame_t;

static lv_observer_t *s_obs = NULL;            // PSRAM pool, allocated once
static lv_subject_t  *s_pending[OE_LVGL_SUBJECT_PENDING_MAX];
static uint8_t        s_pending_n   = 0;
static flush_frame_t  s_flush_frames[OE_SUBJECT_FLUSH_MAX_DEPTH];
static uint8_t        s_flush_depth = 0;       // Active flush_pending() stack depth (R2-P0-2, R2-P1-10)
static int            s_depth       = 0;       // Nested deliveries in progress
static bool           s_need_sweep  = false;
static int64_t        s_now_us      = 0;

// ---------------------------------------------------------------------------
// Cross-task set queue: bounded lock-free MPSC ring (Vyukov). `seq` is stored relative to the
// cell index so a zero-initialised array is already a valid empty queue — producers may run
// before the UI binds a context, and the queue is never re-initialised under them.
// Lives in internal DRAM (~16 B/cell): S32C1I atomics are not supported on PSRAM.
// ---------------------------------------------------------------------------
typedef struct {
    std::atomic<uint32_t> seq_rel;
    lv_subject_t         *subject;
    uint8_t               type;
    lv_subject_value_t    v;
} async_cell_t;

static_assert((OE_LVGL_SUBJECT_ASYNC_DEPTH & (OE_LVGL_SUBJECT_ASYNC_DEPTH - 1)) == 0,
              "OE_LVGL_SUBJECT_ASYNC_DEPTH must be a power of two");
static async_cell_t          s_q[OE_LVGL_SUBJECT_ASYNC_DEPTH];
static std::atomic<uint32_t> s_q_head{0};      // Producers (CAS)
static uint32_t              s_q_tail = 0;     // UI task only
static std::atomic<uint32_t> s_q_dropped{0};

static bool async_push(lv_subject_t *subject, uint8_t type, lv_subject_value_t v) {
    if (!subject) return false;
    const uint32_t mask = OE_LVGL_SUBJECT_ASYNC_DEPTH - 1;
    uint32_t pos = s_q_head.load(std::memory_order_relaxed);
    async_cell_t *cell;
    for (;;) {
        cell = &s_q[pos & mask];
        uint32_t seq = cell->seq_rel.load(std::memory_order_acquire) + (pos & mask);
        int32_t dif = (int32_t)(seq - pos);
        if (dif == 0) {
            if (s_q_head.compare_exchange_weak(pos, pos + 1, std::memory_order_relaxed)) break;
        } else if (dif < 0) {
            s_q_dropped.fetch_add(1, std::memory_order_relaxed);
            return false; // Full
        } else {
            pos = s_q_head.load(std::memory_order_relaxed);
        }
    }
    cell->subject = subject;
    cell->type    = type;
    cell->v       = v;
    cell->seq_rel.store(pos + 1 - (pos & mask), std::memory_order_release);
    return true;
}

static bool async_pop(lv_subject_t **subject, uint8_t *type, lv_subject_value_t *v) {
    const uint32_t mask = OE_LVGL_SUBJECT_ASYNC_DEPTH - 1;
    uint32_t pos = s_q_tail;
    async_cell_t *cell = &s_q[pos & mask];
    uint32_t seq = cell->seq_rel.load(std::memory_order_acquire) + (pos & mask);
    if ((int32_t)(seq - (pos + 1)) < 0) return false; // Empty
    *subject = cell->subject;
    *type    = cell->type;
    *v       = cell->v;
    cell->seq_rel.store(pos + OE_LVGL_SUBJECT_ASYNC_DEPTH - (pos & mask), std::memory_order_release);
    s_q_tail = pos + 1;
    return true;
}

// ---------------------------------------------------------------------------
// Pool helpers
// ---------------------------------------------------------------------------
static inline lv_observer_t *obs_at(uint16_t link) {
    return (s_obs && link && link <= OE_LVGL_MAX_OBSERVERS) ? &s_obs[link - 1] : NULL;
}
static inline uint16_t obs_link(const lv_observer_t *o) { return (uint16_t)(o - s_obs + 1); }

// A link is valid only if it points at a live pool entry owned by `subject` (guards against
// subjects that outlived an oe_lvgl_bind_ctx() pool reset).
static inline lv_observer_t *obs_valid(const lv_subject_t *subject, uint16_t link) {
    lv_observer_t *o = obs_at(link);
    return (o && o->in_use && o->subject == subject) ? o : NULL;
}

static void obs_unlink(lv_observer_t *o) {
    lv_subject_t *subj = o->subject;
    uint16_t me = obs_link(o);
    if (subj) {
        if (subj->obs_head == me) {
            subj->obs_head = o->next;
        } else {
            for (lv_observer_t *p = obs_valid(subj, subj->obs_head); p; p = obs_valid(subj, p->next)) {
                if (p->next == me) { p->next = o->next; break; }
            }
        }
    }
    memset(o, 0, sizeof(*o));
}

static void obs_sweep(void) {
    s_need_sweep = false;
    for (uint16_t i = 0; i < OE_LVGL_MAX_OBSERVERS; i++) {
        if (s_obs[i].in_use && s_obs[i].dead) obs_unlink(&s_obs[i]);
    }
}

static void obs_release(lv_observer_t *o) {
    if (!o || !o->in_use) return;
    if (s_depth > 0) {
        // A delivery may be walking this list: keep the link, drop the callback and target
        o->dead   = 1;
        o->cb     = NULL;
        o->target = NULL;
        s_need_sweep = true;
    } else {
        obs_unlink(o);
    }
}

// ---------------------------------------------------------------------------
// Delivery
// ---------------------------------------------------------------------------
static bool pending_contains(const lv_subject_t *subject) {
    for (uint8_t i = 0; i < s_pending_n; i++) {
        if (s_pending[i] == subject) return true;
    }
    return false;
}

static void flush_pending(void);
static void deliver(lv_subject_t *subject);

static void mark_dirty(lv_subject_t *subject) {
    if (subject->pending && pending_contains(subject)) return;
    if (s_pending_n >= OE_LVGL_SUBJECT_PENDING_MAX) {
        if (s_flush_depth < OE_SUBJECT_FLUSH_MAX_DEPTH) {
            flush_pending(); // Ring full: deliver early (bounded recursion, R2-P0-2)
        }
        if (s_pending_n >= OE_LVGL_SUBJECT_PENDING_MAX) {
            // Still full after bounded flush (or max recursion depth reached): never write OOB.
            if (!subject->notifying && s_flush_depth < OE_SUBJECT_FLUSH_MAX_DEPTH) {
                deliver(subject);
            }
            return;
        }
    }
    subject->pending = 1;
    s_pending[s_pending_n++] = subject;
}

static void deliver(lv_subject_t *subject) {
    if (subject->notifying) {           // INV-S4: an observer set its own subject; re-deliver
        mark_dirty(subject);            // once this pass finishes instead of recursing
        return;
    }
    subject->pending   = 0;
    subject->notifying = 1;
    s_depth++;

    // Observers added during this delivery are appended after `last` and not visited now
    // (their add already ran them once).
    uint16_t last = 0;
    for (lv_observer_t *o = obs_valid(subject, subject->obs_head); o; o = obs_valid(subject, o->next)) {
        last = obs_link(o);
    }
    for (lv_observer_t *o = obs_valid(subject, subject->obs_head); o;) {
        uint16_t me   = obs_link(o);
        uint16_t next = o->next;
        if (!o->dead && o->cb && !o->in_cb) {
            o->in_cb = 1;
            o->cb(o, subject);
            o->in_cb = 0;
        }
        if (me == last) break;
        o = obs_valid(subject, next);
    }

    subject->notifying = 0;
    if (--s_depth == 0 && s_need_sweep) obs_sweep();
}

static bool value_eq(uint8_t type, const lv_subject_value_t *a, const lv_subject_value_t *b) {
    switch (type) {
        case LV_SUBJECT_TYPE_INT:     return a->num == b->num;
        case LV_SUBJECT_TYPE_FLOAT:   return a->float_v == b->float_v;
        case LV_SUBJECT_TYPE_POINTER: return a->pointer == b->pointer;
        case LV_SUBJECT_TYPE_COLOR:   return memcmp(&a->color, &b->color, sizeof(a->color)) == 0;
        default:                      return false;
    }
}

// Net change since observers last saw the subject (a value set and set back within one frame
// delivers nothing, INV-S1). Strings without a previous buffer always deliver.
static bool changed_since_delivery(const lv_subject_t *s) {
    if (s->type == LV_SUBJECT_TYPE_STRING) {
        return !(s->prev_str_buf && s->str_buf && strcmp(s->prev_str_buf, s->str_buf) == 0);
    }
    return !value_eq(s->type, &s->value, &s->prev_value);
}

static void flush_pending(void) {
    if (s_pending_n == 0 || s_flush_depth >= OE_SUBJECT_FLUSH_MAX_DEPTH) return;
    // Copy out first: observers may queue further sets while we deliver
    lv_subject_t *batch[OE_LVGL_SUBJECT_PENDING_MAX];
    uint8_t n = s_pending_n;
    memcpy(batch, s_pending, n * sizeof(batch[0]));
    s_pending_n = 0;
    s_flush_frames[s_flush_depth].items = batch;
    s_flush_frames[s_flush_depth].count = n;
    s_flush_depth++;
    for (uint8_t i = 0; i < n; i++) {
        lv_subject_t *s = batch[i];
        if (!s || !s->pending) continue; // Nullified by lv_subject_deinit() (R2-P1-10) or already delivered
        if (changed_since_delivery(s)) {
            deliver(s);
        } else {
            s->pending = 0;
        }
    }
    s_flush_depth--;
}

static void set_value(lv_subject_t *subject, uint8_t type, lv_subject_value_t v) {
    if (!subject || subject->type != type) return;
    if (value_eq(type, &subject->value, &v)) return;          // INV-S1
    if (!subject->pending) subject->prev_value = subject->value; // What observers last saw
    subject->value = v;
    mark_dirty(subject);
}

// ---------------------------------------------------------------------------
// Subjects
// ---------------------------------------------------------------------------
static void subject_init(lv_subject_t *subject, uint8_t type) {
    memset(subject, 0, sizeof(*subject));
    subject->type = type;
}

void lv_subject_init_int(lv_subject_t *subject, int32_t value) {
    if (!subject) return;
    subject_init(subject, LV_SUBJECT_TYPE_INT);
    subject->value.num = subject->prev_value.num = value;
}

void lv_subject_init_float(lv_subject_t *subject, float value) {
    if (!subject) return;
    subject_init(subject, LV_SUBJECT_TYPE_FLOAT);
    subject->value.float_v = subject->prev_value.float_v = value;
}

void lv_subject_init_pointer(lv_subject_t *subject, const void *value) {
    if (!subject) return;
    subject_init(subject, LV_SUBJECT_TYPE_POINTER);
    subject->value.pointer = subject->prev_value.pointer = value;
}

void lv_subject_init_color(lv_subject_t *subject, lv_color_t value) {
    if (!subject) return;
    subject_init(subject, LV_SUBJECT_TYPE_COLOR);
    subject->value.color = subject->prev_value.color = value;
}

static void copy_str(char *dst, size_t size, const char *src) {
    if (!dst || size == 0) return;
    size_t n = src ? strlen(src) : 0;
    if (n >= size) n = size - 1;
    if (n) memcpy(dst, src, n);
    dst[n] = '\0';
}

void lv_subject_init_string(lv_subject_t *subject, char *buf, char *prev_buf, size_t size, const char *value) {
    if (!subject || !buf || size == 0) return;
    subject_init(subject, LV_SUBJECT_TYPE_STRING);
    subject->str_buf      = buf;
    subject->prev_str_buf = prev_buf;
    subject->size         = (uint32_t)size;
    subject->value.pointer = buf;
    copy_str(buf, size, value);
    if (prev_buf) copy_str(prev_buf, size, value);
}

void lv_subject_deinit(lv_subject_t *subject) {
    if (!subject) return;
    if (s_obs) {
        for (uint16_t i = 0; i < OE_LVGL_MAX_OBSERVERS; i++) {
            if (s_obs[i].in_use && s_obs[i].subject == subject) {
                obs_release(&s_obs[i]);
                if (!s_obs[i].in_use) continue;
                s_obs[i].subject = NULL; // Dead but still linked: detach from the dying subject
            }
        }
    }
    // Never leave a dangling pointer in the pending ring or any in-flight flush_pending() batch (R2-P1-10)
    uint8_t out = 0;
    for (uint8_t i = 0; i < s_pending_n; i++) {
        if (s_pending[i] != subject) s_pending[out++] = s_pending[i];
    }
    s_pending_n = out;
    for (uint8_t f = 0; f < s_flush_depth; f++) {
        for (uint8_t i = 0; i < s_flush_frames[f].count; i++) {
            if (s_flush_frames[f].items[i] == subject) s_flush_frames[f].items[i] = NULL;
        }
    }
    subject->obs_head = 0;
    subject->pending  = 0;
}

void lv_subject_set_int(lv_subject_t *subject, int32_t value) {
    lv_subject_value_t v = {};
    v.num = value;
    set_value(subject, LV_SUBJECT_TYPE_INT, v);
}

void lv_subject_set_float(lv_subject_t *subject, float value) {
    lv_subject_value_t v = {};
    v.float_v = value;
    set_value(subject, LV_SUBJECT_TYPE_FLOAT, v);
}

void lv_subject_set_pointer(lv_subject_t *subject, const void *value) {
    lv_subject_value_t v = {};
    v.pointer = value;
    set_value(subject, LV_SUBJECT_TYPE_POINTER, v);
}

void lv_subject_set_color(lv_subject_t *subject, lv_color_t value) {
    lv_subject_value_t v = {};
    v.color = value;
    set_value(subject, LV_SUBJECT_TYPE_COLOR, v);
}

void lv_subject_copy_string(lv_subject_t *subject, const char *value) {
    if (!subject || subject->type != LV_SUBJECT_TYPE_STRING || !subject->str_buf || subject->size == 0) return;
    const char *v = value ? value : "";
    size_t n = strlen(v);
    if (n > subject->size - 1) n = subject->size - 1;
    if (strncmp(subject->str_buf, v, n) == 0 && subject->str_buf[n] == '\0') {
        return; // INV-S1: compare only the prefix that will actually fit (R2-P2-19)
    }
    if (!subject->pending && subject->prev_str_buf) {
        copy_str(subject->prev_str_buf, subject->size, subject->str_buf);
    }
    copy_str(subject->str_buf, subject->size, v);
    mark_dirty(subject);
}

int32_t lv_subject_get_int(const lv_subject_t *s)          { return s ? s->value.num : 0; }
int32_t lv_subject_get_previous_int(const lv_subject_t *s) { return s ? s->prev_value.num : 0; }
float   lv_subject_get_float(const lv_subject_t *s)          { return s ? s->value.float_v : 0.0f; }
float   lv_subject_get_previous_float(const lv_subject_t *s) { return s ? s->prev_value.float_v : 0.0f; }
const void *lv_subject_get_pointer(const lv_subject_t *s)          { return s ? s->value.pointer : NULL; }
const void *lv_subject_get_previous_pointer(const lv_subject_t *s) { return s ? s->prev_value.pointer : NULL; }
lv_color_t lv_subject_get_color(const lv_subject_t *s) {
    lv_color_t c = {};
    return s ? s->value.color : c;
}
lv_color_t lv_subject_get_previous_color(const lv_subject_t *s) {
    lv_color_t c = {};
    return s ? s->prev_value.color : c;
}
const char *lv_subject_get_string(const lv_subject_t *s) {
    return (s && s->type == LV_SUBJECT_TYPE_STRING) ? s->str_buf : NULL;
}
const char *lv_subject_get_previous_string(const lv_subject_t *s) {
    return (s && s->type == LV_SUBJECT_TYPE_STRING) ? s->prev_str_buf : NULL;
}

void lv_subject_notify(lv_subject_t *subject) {
    if (!subject || !s_obs) return;
    deliver(subject);
}

bool lv_subject_set_int_async(lv_subject_t *subject, int32_t value) {
    lv_subject_value_t v = {};
    v.num = value;
    return async_push(subject, LV_SUBJECT_TYPE_INT, v);
}
bool lv_subject_set_float_async(lv_subject_t *subject, float value) {
    lv_subject_value_t v = {};
    v.float_v = value;
    return async_push(subject, LV_SUBJECT_TYPE_FLOAT, v);
}
bool lv_subject_set_pointer_async(lv_subject_t *subject, const void *value) {
    lv_subject_value_t v = {};
    v.pointer = value;
    return async_push(subject, LV_SUBJECT_TYPE_POINTER, v);
}
bool lv_subject_set_color_async(lv_subject_t *subject, lv_color_t value) {
    lv_subject_value_t v = {};
    v.color = value;
    return async_push(subject, LV_SUBJECT_TYPE_COLOR, v);
}

// ---------------------------------------------------------------------------
// Observers
// ---------------------------------------------------------------------------
static lv_observer_t *obs_add(lv_subject_t *subject, lv_observer_cb_t cb, lv_obj_t *obj, void *user_data,
                              uint8_t kind, uint8_t cmp, uint16_t bits, int32_t ref) {
    if (!s_obs || !subject || !cb || subject->type == LV_SUBJECT_TYPE_INVALID) return NULL;
    lv_observer_t *o = NULL;
    for (uint16_t i = 0; i < OE_LVGL_MAX_OBSERVERS; i++) {
        if (!s_obs[i].in_use) { o = &s_obs[i]; break; }
    }
    if (!o) return NULL; // Pool exhausted (raise CONFIG_OE_LVGL_MAX_OBSERVERS)

    o->in_use    = 1;
    o->subject   = subject;
    o->cb        = cb;
    o->target    = obj;
    o->user_data = user_data;
    o->kind      = kind;
    o->cmp       = cmp;
    o->bits      = bits;
    o->ref       = ref;
    o->next      = 0;

    // Append (notification order = registration order); repair a stale head after a pool reset
    lv_observer_t *tail = obs_valid(subject, subject->obs_head);
    if (!tail || tail == o) {
        subject->obs_head = obs_link(o);
    } else {
        while (true) {
            lv_observer_t *n = obs_valid(subject, tail->next);
            if (!n || n == o) break;
            tail = n;
        }
        tail->next = obs_link(o);
    }

    // LVGL 9: the callback runs once immediately so the target starts in sync (R2-P1-14: guard with s_depth)
    s_depth++;
    o->in_cb = 1;
    cb(o, subject);
    o->in_cb = 0;
    if (--s_depth == 0 && s_need_sweep) obs_sweep();
    return (!o->dead && o->in_use) ? o : NULL;
}

lv_observer_t *lv_subject_add_observer(lv_subject_t *subject, lv_observer_cb_t cb, void *user_data) {
    return obs_add(subject, cb, NULL, user_data, K_USER, CMP_EQ, 0, 0);
}

lv_observer_t *lv_subject_add_observer_obj(lv_subject_t *subject, lv_observer_cb_t cb, lv_obj_t *obj, void *user_data) {
    return obs_add(subject, cb, obj, user_data, K_USER, CMP_EQ, 0, 0);
}

void lv_observer_remove(lv_observer_t *observer) {
    if (!s_obs || !observer) return;
    if (observer < s_obs || observer >= s_obs + OE_LVGL_MAX_OBSERVERS) return;
    obs_release(observer);
}

void lv_obj_remove_from_subject(lv_obj_t *obj, lv_subject_t *subject) {
    if (!s_obs || !obj) return;
    for (uint16_t i = 0; i < OE_LVGL_MAX_OBSERVERS; i++) {
        lv_observer_t *o = &s_obs[i];
        if (o->in_use && !o->dead && o->target == obj && (!subject || o->subject == subject)) obs_release(o);
    }
}

lv_obj_t *lv_observer_get_target_obj(lv_observer_t *observer) { return observer ? observer->target : NULL; }
void *lv_observer_get_user_data(const lv_observer_t *observer) { return observer ? observer->user_data : NULL; }

uint32_t oe_lvgl_observer_count(void) {
    uint32_t n = 0;
    if (s_obs) {
        for (uint16_t i = 0; i < OE_LVGL_MAX_OBSERVERS; i++) n += (s_obs[i].in_use && !s_obs[i].dead) ? 1u : 0u;
    }
    return n;
}

uint32_t oe_lvgl_subject_async_dropped(void) { return s_q_dropped.load(std::memory_order_relaxed); }

// ---------------------------------------------------------------------------
// Binders
// ---------------------------------------------------------------------------
static int32_t subject_as_int(const lv_subject_t *s) {
    if (s->type == LV_SUBJECT_TYPE_FLOAT) return (int32_t)lroundf(s->value.float_v);
    return s->value.num;
}

static bool cmp_true(uint8_t cmp, int32_t v, int32_t ref) {
    switch (cmp) {
        case CMP_EQ: return v == ref;
        case CMP_NE: return v != ref;
        case CMP_GT: return v > ref;
        case CMP_GE: return v >= ref;
        case CMP_LT: return v < ref;
        case CMP_LE: return v <= ref;
        default:     return false;
    }
}

#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat-nonliteral"
#endif
static void label_text(const lv_observer_t *o, const lv_subject_t *s, char *buf, size_t n) {
    const char *fmt = (const char *)o->user_data;
    switch (s->type) {
        case LV_SUBJECT_TYPE_INT:
            snprintf(buf, n, fmt ? fmt : "%d", (int)s->value.num);
            break;
        case LV_SUBJECT_TYPE_FLOAT:
            snprintf(buf, n, fmt ? fmt : "%0.1f", (double)s->value.float_v);
            break;
        case LV_SUBJECT_TYPE_STRING:
        case LV_SUBJECT_TYPE_POINTER: {
            const char *str = (s->type == LV_SUBJECT_TYPE_STRING) ? s->str_buf : (const char *)s->value.pointer;
            if (fmt) snprintf(buf, n, fmt, str ? str : "");
            else copy_str(buf, n, str);
            break;
        }
        default:
            buf[0] = '\0';
            break;
    }
}
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

static void binder_cb(lv_observer_t *o, lv_subject_t *s) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    lv_obj_t *obj = o->target;
    if (!ctx || !obj || !obj->in_use) return;
    switch (o->kind) {
        case K_LABEL: {
            char buf[OE_UI_TEXT_MAX];
            label_text(o, s, buf, sizeof(buf));
            if (obj->type == OE_UI_TYPE_ROLLER) oe_ui_roller_set_text(ctx, obj, buf, s_now_us);
            else oe_ui_label_set_text(ctx, obj, buf);
            break;
        }
        case K_SLIDER:
        case K_ARC:
            oe_ui_slider_set_value(ctx, obj, subject_as_int(s));
            break;
        case K_BAR:
            oe_ui_bar_set_value(ctx, obj, subject_as_int(s), false);
            break;
        case K_DROPDOWN: {
            int32_t v = subject_as_int(s);
            if (v >= 0 && v <= 255) oe_ui_dropdown_set_selected(ctx, obj, (uint8_t)v);
            break;
        }
        case K_ROLLER: { // Through the ops table: binding does not pull the picker code in
            int32_t v = subject_as_int(s);
            if (v >= 0 && oe_ui_picker_ops && obj->type == OE_UI_TYPE_PICKER && v != obj->data.value)
                oe_ui_picker_ops->set_selected(ctx, obj, (uint32_t)v, false);
            break;
        }
        case K_CHECKED: {
            bool want = subject_as_int(s) != 0;
            if (want != oe_ui_switch_is_checked(obj)) oe_ui_switch_set_checked(ctx, obj, want, true);
            break;
        }
        case K_FLAG: {
            bool cond = cmp_true(o->cmp, subject_as_int(s), o->ref);
            if (o->bits & LV_OBJ_FLAG_HIDDEN) {
                oe_ui_set_visible(ctx, obj, !cond); // No-op (no invalidation) when unchanged
            }
            uint16_t rest = (uint16_t)(o->bits & ~LV_OBJ_FLAG_HIDDEN);
            if (rest && (((obj->flags & rest) == rest) != cond)) {
                if (cond) obj->flags |= rest;
                else obj->flags &= (uint16_t)~rest;
                oe_ui_invalidate(ctx, obj);
            }
            break;
        }
        case K_STATE: {
            bool cond = cmp_true(o->cmp, subject_as_int(s), o->ref);
            if (lv_obj_has_state(obj, o->bits) != cond) {
                if (cond) lv_obj_add_state(obj, o->bits);
                else lv_obj_clear_state(obj, o->bits);
            }
            break;
        }
        default:
            break;
    }
}

static lv_observer_t *bind(lv_obj_t *obj, lv_subject_t *subject, uint8_t kind, void *user,
                           uint8_t cmp, uint16_t bits, int32_t ref) {
    if (!obj) return NULL;
    return obs_add(subject, binder_cb, obj, user, kind, cmp, bits, ref);
}

lv_observer_t *lv_label_bind_text(lv_obj_t *obj, lv_subject_t *subject, const char *fmt) {
    return bind(obj, subject, K_LABEL, (void *)fmt, CMP_EQ, 0, 0);
}
lv_observer_t *lv_slider_bind_value(lv_obj_t *obj, lv_subject_t *subject)   { return bind(obj, subject, K_SLIDER, NULL, CMP_EQ, 0, 0); }
lv_observer_t *lv_arc_bind_value(lv_obj_t *obj, lv_subject_t *subject)      { return bind(obj, subject, K_ARC, NULL, CMP_EQ, 0, 0); }
lv_observer_t *lv_bar_bind_value(lv_obj_t *obj, lv_subject_t *subject)      { return bind(obj, subject, K_BAR, NULL, CMP_EQ, 0, 0); }
lv_observer_t *lv_dropdown_bind_value(lv_obj_t *obj, lv_subject_t *subject) { return bind(obj, subject, K_DROPDOWN, NULL, CMP_EQ, 0, 0); }
lv_observer_t *lv_roller_bind_value(lv_obj_t *obj, lv_subject_t *subject) { return bind(obj, subject, K_ROLLER, NULL, CMP_EQ, 0, 0); }
lv_observer_t *lv_obj_bind_checked(lv_obj_t *obj, lv_subject_t *subject)    { return bind(obj, subject, K_CHECKED, NULL, CMP_EQ, 0, 0); }

#define OE_BIND_CMP(NAME, KIND, CMP)                                                                   \
    lv_observer_t *NAME(lv_obj_t *obj, lv_subject_t *subject, uint16_t bits, int32_t ref_value) {      \
        return bind(obj, subject, KIND, NULL, CMP, bits, ref_value);                                   \
    }
OE_BIND_CMP(lv_obj_bind_flag_if_eq, K_FLAG, CMP_EQ)
OE_BIND_CMP(lv_obj_bind_flag_if_not_eq, K_FLAG, CMP_NE)
OE_BIND_CMP(lv_obj_bind_flag_if_gt, K_FLAG, CMP_GT)
OE_BIND_CMP(lv_obj_bind_flag_if_ge, K_FLAG, CMP_GE)
OE_BIND_CMP(lv_obj_bind_flag_if_lt, K_FLAG, CMP_LT)
OE_BIND_CMP(lv_obj_bind_flag_if_le, K_FLAG, CMP_LE)
OE_BIND_CMP(lv_obj_bind_state_if_eq, K_STATE, CMP_EQ)
OE_BIND_CMP(lv_obj_bind_state_if_not_eq, K_STATE, CMP_NE)
OE_BIND_CMP(lv_obj_bind_state_if_gt, K_STATE, CMP_GT)
OE_BIND_CMP(lv_obj_bind_state_if_ge, K_STATE, CMP_GE)
OE_BIND_CMP(lv_obj_bind_state_if_lt, K_STATE, CMP_LT)
OE_BIND_CMP(lv_obj_bind_state_if_le, K_STATE, CMP_LE)
#undef OE_BIND_CMP

// ---------------------------------------------------------------------------
// Fan-out entry points (oe_lvgl_compat.cpp)
// ---------------------------------------------------------------------------
void oe_lvgl_subjects_reset(void) {
    if (!s_obs) {
        size_t bytes = sizeof(lv_observer_t) * OE_LVGL_MAX_OBSERVERS;
#if defined(OE_SUBJ_HAVE_HEAP_CAPS)
        s_obs = (lv_observer_t *)heap_caps_calloc(1, bytes, MALLOC_CAP_SPIRAM);
        if (!s_obs) s_obs = (lv_observer_t *)heap_caps_calloc(1, bytes, MALLOC_CAP_INTERNAL);
#else
        s_obs = (lv_observer_t *)calloc(1, bytes);
#endif
    } else {
        memset(s_obs, 0, sizeof(lv_observer_t) * OE_LVGL_MAX_OBSERVERS);
    }
    s_pending_n   = 0;
    s_flush_depth = 0;
    s_depth       = 0;
    s_need_sweep  = false;
    // Discard queued cross-task sets (consumer-side only; producers stay lock-free)
    lv_subject_t *subj;
    uint8_t type;
    lv_subject_value_t v;
    while (async_pop(&subj, &type, &v)) {}
    s_q_dropped.store(0, std::memory_order_relaxed);
}

bool oe_lvgl_subjects_on_frame(int64_t now_us) {
    s_now_us = now_us;
    if (!s_obs) return false;
    // INV-S3: cross-task sets become ordinary sets here, on the UI task
    lv_subject_t *subj;
    uint8_t type;
    lv_subject_value_t v;
    while (async_pop(&subj, &type, &v)) set_value(subj, type, v);

    // Observers may set further subjects; settle chains for a few passes, then leave the
    // remainder for the next frame (keeps a ping-ponging pair from stalling the frame).
    for (int pass = 0; pass < 4 && s_pending_n; pass++) flush_pending();
    return s_pending_n != 0;
}

void oe_lvgl_subjects_on_delete(const lv_obj_t *obj) {
    if (!s_obs || !obj) return;
    for (uint16_t i = 0; i < OE_LVGL_MAX_OBSERVERS; i++) {
        if (s_obs[i].in_use && s_obs[i].target == obj) obs_release(&s_obs[i]); // INV-S2
    }
}

void oe_lvgl_subjects_on_value(lv_obj_t *obj, int32_t value) {
    if (!s_obs || !obj) return;
    for (uint16_t i = 0; i < OE_LVGL_MAX_OBSERVERS; i++) {
        lv_observer_t *o = &s_obs[i];
        if (!o->in_use || o->dead || o->target != obj || !o->subject) continue;
        lv_subject_t *s = o->subject;
        int32_t v;
        switch (o->kind) {
            case K_SLIDER:
            case K_ARC:
            case K_DROPDOWN:
            case K_ROLLER:   v = value; break;
            case K_CHECKED:  v = value ? 1 : 0; break;
            default:         continue; // One-way binders ignore widget input
        }
        // The write is coalesced; the delivery that follows finds the widget already at this
        // value, so slider -> subject -> slider settles without a loop (INV-S4).
        if (s->type == LV_SUBJECT_TYPE_FLOAT) lv_subject_set_float(s, (float)v);
        else lv_subject_set_int(s, v);
    }
}

#endif // OE_LVGL_EXT_SUBJECTS
