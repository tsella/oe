#pragma once

// ============================================================================
// oe_lvgl_compat.h — No-Frills Drop-In LVGL v8/v9 -> oe_ui Compatibility Layer
// ============================================================================
// Zero wrapper structs (lv_obj_t == oe_ui_obj_t), zero heap churn, full 0-frame
// idle and 4x4 Bayer dithering support. Port existing LVGL screens by swapping
// `#include "lvgl.h"` for `oe_lvgl_compat` with minimal or zero refactoring.

#include "oe_ui.h"
#if defined(ESP_PLATFORM)
#include "esp_attr.h"
#endif
// Per-object side tables are cold (touched on events / deletes only): keep them in PSRAM
// (CONFIG_SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY) so linking the compat layer costs ~0 B DRAM.
#ifndef EXT_RAM_BSS_ATTR
#define EXT_RAM_BSS_ATTR
#endif
#include "oe_gfx.h"
#include <stdarg.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

// ----------------------------------------------------------------------------
// 1. Core Types & Context Binding (Zero Indirection!)
// ----------------------------------------------------------------------------
typedef oe_ui_obj_t   lv_obj_t;
typedef oe_ui_color_t lv_color_t;
typedef oe_bm_font_t  lv_font_t;
typedef int16_t       lv_coord_t;
typedef uint8_t       lv_opa_t;
typedef uint32_t      lv_style_selector_t;

// Bind an existing PSRAM-allocated oe_ui_ctx_t (recommended on ESP32-S3), or
// call lv_init() to auto-initialize an internal context.
void         oe_lvgl_bind_ctx(oe_ui_ctx_t *ctx);
oe_ui_ctx_t *oe_lvgl_get_ctx(void);
void         lv_init(void);

// ----------------------------------------------------------------------------
// 1b. Tick & Frame Driver (LVGL Pro parity M1; implemented in oe_lvgl_display.cpp)
// ----------------------------------------------------------------------------
// LVGL-style main loop:  lv_tick_set_cb(my_ms_clock);  for (;;) { ms = lv_timer_handler(); sleep(ms); }
// `front` is the PSRAM surface flushed to the panel each frame; `back` (optional) is the
// offscreen surface used by animated screen loads (Phase 1E). Touch samples come from
// oe_lvgl_feed_touch() (e.g. oe_cst9217_poll output) and are consumed by the next frame.
typedef uint32_t (*lv_tick_get_cb_t)(void);
#define LV_NO_TIMER_READY 0xFFFFFFFFu
#define OE_LVGL_FRAME_PERIOD_MS 16u

void     oe_lvgl_bind_display(oe_gfx_surface_t *front, oe_gfx_surface_t *back);
oe_gfx_surface_t *oe_lvgl_get_back_surface(void);
// The surface lv_timer_handler renders into now (front and back swap after an animated screen load)
oe_gfx_surface_t *oe_lvgl_get_front_surface(void);
void     oe_lvgl_feed_touch(const oe_touch_sample_t *tp);
void     lv_tick_inc(uint32_t tick_period_ms);
void     lv_tick_set_cb(lv_tick_get_cb_t cb);
uint32_t lv_tick_get(void);
uint32_t lv_tick_elaps(uint32_t prev_tick);
// Runs one frame (hooks -> input -> anims -> render -> flush). Returns ms until the next call
// is needed: OE_LVGL_FRAME_PERIOD_MS while anything is animating/pending, LV_NO_TIMER_READY when
// fully idle (sleep until the next input event; 0 frames, 0 SPI bytes).
uint32_t lv_timer_handler(void);
static inline uint32_t lv_task_handler(void) { return lv_timer_handler(); } // LVGL v8 name

// ----------------------------------------------------------------------------
// 2. Colors, Opacity & Common Fonts
// ----------------------------------------------------------------------------
#define LV_OPA_TRANSP 0
#define LV_OPA_50     128
#define LV_OPA_COVER  255

static inline lv_color_t lv_color_hex(uint32_t c) { return oe_ui_hex(c); }
static inline bool       lv_color_eq(lv_color_t a, lv_color_t b) { return a.r == b.r && a.g == b.g && a.b == b.b; }
static inline uint32_t   lv_color_to_u32(lv_color_t c) { return 0xFF000000u | ((uint32_t)c.r << 16) | ((uint32_t)c.g << 8) | c.b; }
static inline lv_color_t lv_color_make(uint8_t r, uint8_t g, uint8_t b) { return oe_ui_rgb(r, g, b); }
static inline lv_color_t lv_color_white(void) { return oe_ui_rgb(255, 255, 255); }
static inline lv_color_t lv_color_black(void) { return oe_ui_rgb(0, 0, 0); }

// Drop-in aliases for standard LVGL Montserrat font names -> bundled 4-bit AA oe_fonts
#define lv_font_montserrat_12 oe_font_pixel_14
#define lv_font_montserrat_14 oe_font_ui_15
#define lv_font_montserrat_16 oe_font_ui_15
#define lv_font_montserrat_18 oe_font_ui_20
#define lv_font_montserrat_20 oe_font_ui_20
#define lv_font_montserrat_24 oe_font_ui_26
#define lv_font_montserrat_26 oe_font_ui_26
#define lv_font_montserrat_28 oe_font_ui_26
#define lv_font_montserrat_44 oe_font_num_44
#define lv_font_montserrat_48 oe_font_num_44

// ----------------------------------------------------------------------------
// 3. Enums (States, Flags, Parts, Alignment, Flex, Events)
// ----------------------------------------------------------------------------
typedef enum {
    LV_ANIM_OFF = 0,
    LV_ANIM_ON  = 1,
} lv_anim_enable_t;

#define LV_STATE_DEFAULT  ((uint32_t)OE_UI_STATE_DEFAULT)
#define LV_STATE_PRESSED  ((uint32_t)OE_UI_STATE_PRESSED)
#define LV_STATE_CHECKED  ((uint32_t)OE_UI_STATE_CHECKED)
#define LV_STATE_DISABLED ((uint32_t)OE_UI_STATE_DISABLED)
#define LV_STATE_FOCUSED  ((uint32_t)OE_UI_STATE_FOCUSED)

typedef uint32_t lv_part_t;
#define LV_PART_MAIN      0x000000u
#define LV_PART_INDICATOR 0x020000u
#define LV_PART_KNOB      0x030000u
#define LV_PART_SELECTED  0x040000u
#define LV_PART_ITEMS     0x050000u

enum {
    LV_OBJ_FLAG_HIDDEN     = OE_UI_FLAG_HIDDEN,
    LV_OBJ_FLAG_CLICKABLE  = OE_UI_FLAG_CLICKABLE,
    LV_OBJ_FLAG_SCROLLABLE = OE_UI_FLAG_CLIP_CHILD,
    LV_OBJ_FLAG_CHECKABLE  = OE_UI_FLAG_CHECKABLE,
};

typedef enum {
    LV_ALIGN_DEFAULT = 0,
    LV_ALIGN_TOP_LEFT,
    LV_ALIGN_TOP_MID,
    LV_ALIGN_TOP_RIGHT,
    LV_ALIGN_BOTTOM_LEFT,
    LV_ALIGN_BOTTOM_MID,
    LV_ALIGN_BOTTOM_RIGHT,
    LV_ALIGN_LEFT_MID,
    LV_ALIGN_RIGHT_MID,
    LV_ALIGN_CENTER,
} lv_align_t;

typedef enum {
    LV_TEXT_ALIGN_AUTO   = OE_UI_TEXT_AUTO,  // LVGL semantics: right-aligns RTL text
    LV_TEXT_ALIGN_LEFT   = OE_UI_TEXT_LEFT,
    LV_TEXT_ALIGN_CENTER = OE_UI_TEXT_CENTER,
    LV_TEXT_ALIGN_RIGHT  = OE_UI_TEXT_RIGHT,
} lv_text_align_t;

typedef enum {
    LV_FLEX_FLOW_ROW    = OE_UI_LAYOUT_FLEX_ROW,
    LV_FLEX_FLOW_COLUMN = OE_UI_LAYOUT_FLEX_COL,
} lv_flex_flow_t;

typedef enum {
    LV_FLEX_ALIGN_START         = OE_UI_ALIGN_START,
    LV_FLEX_ALIGN_CENTER        = OE_UI_ALIGN_CENTER,
    LV_FLEX_ALIGN_END           = OE_UI_ALIGN_END,
    LV_FLEX_ALIGN_SPACE_BETWEEN = OE_UI_ALIGN_SPACE_BETWEEN,
    LV_FLEX_ALIGN_SPACE_EVENLY  = OE_UI_ALIGN_SPACE_BETWEEN,
    LV_FLEX_ALIGN_SPACE_AROUND  = OE_UI_ALIGN_SPACE_BETWEEN,
} lv_flex_align_t;

typedef enum {
    LV_EVENT_ALL = 0,
    LV_EVENT_PRESSED,
    LV_EVENT_RELEASED,
    LV_EVENT_CLICKED,
    LV_EVENT_LONG_PRESSED,
    LV_EVENT_VALUE_CHANGED,
    LV_EVENT_SCROLL,
    LV_EVENT_READY,
    LV_EVENT_TRANSLATION_LANGUAGE_CHANGED, // param = new language name (const char *)
    LV_EVENT_SCREEN_UNLOAD_START,          // Animated screen loads (M6)
    LV_EVENT_SCREEN_LOAD_START,
    LV_EVENT_SCREEN_LOADED,
    LV_EVENT_SCREEN_UNLOADED,
} lv_event_code_t;

// oe_ui event code -> LVGL code (shared by the single-slot and multi-callback trampolines)
static inline lv_event_code_t oe_lvgl_map_event(oe_ui_event_code_t c) {
    switch (c) {
        case OE_UI_EV_PRESSED:             return LV_EVENT_PRESSED;
        case OE_UI_EV_RELEASED:            return LV_EVENT_RELEASED;
        case OE_UI_EV_CLICKED:             return LV_EVENT_CLICKED;
        case OE_UI_EV_LONG_PRESSED:        return LV_EVENT_LONG_PRESSED;
        case OE_UI_EV_VALUE_CHANGED:       return LV_EVENT_VALUE_CHANGED;
        case OE_UI_EV_SCROLL:              return LV_EVENT_SCROLL;
        case OE_UI_EV_SCREEN_UNLOAD_START: return LV_EVENT_SCREEN_UNLOAD_START;
        case OE_UI_EV_SCREEN_LOAD_START:   return LV_EVENT_SCREEN_LOAD_START;
        case OE_UI_EV_SCREEN_LOADED:       return LV_EVENT_SCREEN_LOADED;
        case OE_UI_EV_SCREEN_UNLOADED:     return LV_EVENT_SCREEN_UNLOADED;
        default:                           return LV_EVENT_ALL;
    }
}

typedef struct {
    lv_event_code_t code;
    lv_obj_t       *target;
    void           *user_data;
    int32_t         value;
    void           *param;     // lv_obj_send_event() payload (NULL for oe_ui input events)
    lv_obj_t       *current_target; // Object whose callback runs (NULL = target)
} lv_event_t;

typedef void (*lv_event_cb_t)(lv_event_t *e);

static inline lv_event_code_t lv_event_get_code(lv_event_t *e)      { return e ? e->code : LV_EVENT_ALL; }
static inline lv_obj_t       *lv_event_get_target(lv_event_t *e)    { return e ? e->target : NULL; }
static inline void           *lv_event_get_user_data(lv_event_t *e) { return e ? e->user_data : NULL; }
// Events go to the object they were sent to (no general bubbling). Shim-built widgets forward
// the few LVGL relies on (the menu's back button -> the menu) with the original target.
static inline lv_obj_t       *lv_event_get_current_target(lv_event_t *e) {
    return e ? (e->current_target ? e->current_target : e->target) : NULL;
}
static inline lv_obj_t       *lv_event_get_target_obj(lv_event_t *e)     { return e ? e->target : NULL; } // 9.1+
static inline void           *lv_event_get_param(lv_event_t *e)     { return e ? e->param : NULL; }

void lv_obj_add_event_cb(lv_obj_t *obj, lv_event_cb_t cb, lv_event_code_t filter, void *user_data);
// Deliver `code` to obj's registered callbacks (filter-matched), synchronously on the UI task.
// LVGL returns lv_result_t; the shim returns true when at least one callback ran.
bool lv_obj_send_event(lv_obj_t *obj, lv_event_code_t code, void *param);
static inline bool lv_event_send(lv_obj_t *obj, lv_event_code_t code, void *param) { // LVGL 8 name
    return lv_obj_send_event(obj, code, param);
}
// Internal handler for widgets the shim builds from parts (msgbox buttons, menu items, tab
// buttons): runs after the app's own callbacks, on every event the object receives, and never
// replaces them. One per object; NULL removes it. Cleared when the object is deleted.
typedef void (*oe_lvgl_internal_cb_t)(lv_obj_t *obj, lv_event_code_t code, void *arg);
void oe_lvgl_set_internal_cb(lv_obj_t *obj, oe_lvgl_internal_cb_t cb, void *arg);
void oe_lvgl_run_internal_cb(lv_obj_t *obj, lv_event_code_t code); // Called by the dispatchers
// Called for every deleted object before its slot is recycled (up to 6 listeners; false if full)
bool oe_lvgl_add_delete_listener(void (*fn)(lv_obj_t *obj));
// lv_obj_send_event to `obj` with lv_event_get_target() = `target` (an emulated bubble)
bool oe_lvgl_send_event_from(lv_obj_t *obj, lv_obj_t *target, lv_event_code_t code, void *param);

// ----------------------------------------------------------------------------
// 4. Screen & Base Object API
// ----------------------------------------------------------------------------
static inline lv_obj_t *lv_obj_create(lv_obj_t *parent) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx) return NULL;
    return parent ? oe_ui_card_create(ctx, parent, 120, 60) : oe_ui_screen_create(ctx);
}

static inline void lv_scr_load(lv_obj_t *scr) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && scr) oe_ui_screen_load(ctx, scr);
}
static inline void      lv_screen_load(lv_obj_t *scr) { lv_scr_load(scr); }
static inline lv_obj_t *lv_scr_act(void) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    return ctx ? ctx->active_screen : NULL;
}
static inline lv_obj_t *lv_screen_active(void) { return lv_scr_act(); }

// Animated screen loads (LVGL Pro parity M6). The frame driver (lv_timer_handler) needs a back
// surface (oe_lvgl_bind_display(front, back)); without one, loads are instant. Both screens are
// snapshots while the transition runs and input is ignored.
typedef enum {
    LV_SCREEN_LOAD_ANIM_NONE        = OE_UI_SCR_ANIM_NONE,
    LV_SCREEN_LOAD_ANIM_OVER_LEFT   = OE_UI_SCR_ANIM_OVER_LEFT,
    LV_SCREEN_LOAD_ANIM_OVER_RIGHT  = OE_UI_SCR_ANIM_OVER_RIGHT,
    LV_SCREEN_LOAD_ANIM_OVER_TOP    = OE_UI_SCR_ANIM_OVER_TOP,
    LV_SCREEN_LOAD_ANIM_OVER_BOTTOM = OE_UI_SCR_ANIM_OVER_BOTTOM,
    LV_SCREEN_LOAD_ANIM_MOVE_LEFT   = OE_UI_SCR_ANIM_MOVE_LEFT,
    LV_SCREEN_LOAD_ANIM_MOVE_RIGHT  = OE_UI_SCR_ANIM_MOVE_RIGHT,
    LV_SCREEN_LOAD_ANIM_MOVE_TOP    = OE_UI_SCR_ANIM_MOVE_TOP,
    LV_SCREEN_LOAD_ANIM_MOVE_BOTTOM = OE_UI_SCR_ANIM_MOVE_BOTTOM,
    LV_SCREEN_LOAD_ANIM_FADE_IN     = OE_UI_SCR_ANIM_FADE_IN,
    LV_SCREEN_LOAD_ANIM_FADE_ON     = OE_UI_SCR_ANIM_FADE_IN,
    LV_SCREEN_LOAD_ANIM_FADE_OUT    = OE_UI_SCR_ANIM_FADE_OUT,
    LV_SCREEN_LOAD_ANIM_OUT_LEFT    = OE_UI_SCR_ANIM_OUT_LEFT,
    LV_SCREEN_LOAD_ANIM_OUT_RIGHT   = OE_UI_SCR_ANIM_OUT_RIGHT,
    LV_SCREEN_LOAD_ANIM_OUT_TOP     = OE_UI_SCR_ANIM_OUT_TOP,
    LV_SCREEN_LOAD_ANIM_OUT_BOTTOM  = OE_UI_SCR_ANIM_OUT_BOTTOM,
} lv_screen_load_anim_t;
typedef lv_screen_load_anim_t lv_scr_load_anim_t; // v8 names
#define LV_SCR_LOAD_ANIM_NONE        LV_SCREEN_LOAD_ANIM_NONE
#define LV_SCR_LOAD_ANIM_OVER_LEFT   LV_SCREEN_LOAD_ANIM_OVER_LEFT
#define LV_SCR_LOAD_ANIM_OVER_RIGHT  LV_SCREEN_LOAD_ANIM_OVER_RIGHT
#define LV_SCR_LOAD_ANIM_OVER_TOP    LV_SCREEN_LOAD_ANIM_OVER_TOP
#define LV_SCR_LOAD_ANIM_OVER_BOTTOM LV_SCREEN_LOAD_ANIM_OVER_BOTTOM
#define LV_SCR_LOAD_ANIM_MOVE_LEFT   LV_SCREEN_LOAD_ANIM_MOVE_LEFT
#define LV_SCR_LOAD_ANIM_MOVE_RIGHT  LV_SCREEN_LOAD_ANIM_MOVE_RIGHT
#define LV_SCR_LOAD_ANIM_MOVE_TOP    LV_SCREEN_LOAD_ANIM_MOVE_TOP
#define LV_SCR_LOAD_ANIM_MOVE_BOTTOM LV_SCREEN_LOAD_ANIM_MOVE_BOTTOM
#define LV_SCR_LOAD_ANIM_FADE_IN     LV_SCREEN_LOAD_ANIM_FADE_IN
#define LV_SCR_LOAD_ANIM_FADE_ON     LV_SCREEN_LOAD_ANIM_FADE_ON
#define LV_SCR_LOAD_ANIM_FADE_OUT    LV_SCREEN_LOAD_ANIM_FADE_OUT
#define LV_SCR_LOAD_ANIM_OUT_LEFT    LV_SCREEN_LOAD_ANIM_OUT_LEFT
#define LV_SCR_LOAD_ANIM_OUT_RIGHT   LV_SCREEN_LOAD_ANIM_OUT_RIGHT
#define LV_SCR_LOAD_ANIM_OUT_TOP     LV_SCREEN_LOAD_ANIM_OUT_TOP
#define LV_SCR_LOAD_ANIM_OUT_BOTTOM  LV_SCREEN_LOAD_ANIM_OUT_BOTTOM

static inline void lv_screen_load_anim(lv_obj_t *scr, lv_screen_load_anim_t anim, uint32_t time,
                                       uint32_t delay, bool auto_del) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && scr) oe_ui_screen_load_anim(ctx, scr, (oe_ui_scr_anim_t)anim, time, delay, auto_del);
}
static inline void lv_scr_load_anim(lv_obj_t *scr, lv_screen_load_anim_t anim, uint32_t time,
                                    uint32_t delay, bool auto_del) {
    lv_screen_load_anim(scr, anim, time, delay, auto_del);
}

static inline void lv_obj_del(lv_obj_t *obj) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && obj) oe_ui_obj_delete(ctx, obj);
}
static inline void lv_obj_delete(lv_obj_t *obj) { lv_obj_del(obj); }

static inline void lv_obj_set_pos(lv_obj_t *o, lv_coord_t x, lv_coord_t y) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && o) oe_ui_set_pos(ctx, o, x, y);
}
// LV_PCT(x): x % of the parent's size in lv_obj_set_size/width/height, or of the object's own
// size in gradient coordinates (LV_GRAD_CENTER etc.). Other setters take plain pixels.
#define LV_PCT(x) OE_UI_COORD_PCT(x)
static inline int32_t lv_pct(int32_t x) { return LV_PCT(x); }
static inline lv_coord_t oe_lvgl_resolve_pct(lv_coord_t v, int16_t ref) {
    return OE_UI_COORD_IS_PCT(v) ? (lv_coord_t)((ref * (v - OE_UI_COORD_PCT_BASE)) / 100) : v;
}
static inline void lv_obj_set_size(lv_obj_t *o, lv_coord_t w, lv_coord_t h) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !o) return;
    int16_t pw = o->parent ? o->parent->w : ctx->dirty.width;
    int16_t ph = o->parent ? o->parent->h : ctx->dirty.height;
    oe_ui_set_size(ctx, o, oe_lvgl_resolve_pct(w, pw), oe_lvgl_resolve_pct(h, ph));
}
static inline void lv_obj_set_width(lv_obj_t *o, lv_coord_t w) {
    if (o) lv_obj_set_size(o, w, o->h);
}
static inline void lv_obj_set_height(lv_obj_t *o, lv_coord_t h) {
    if (o) lv_obj_set_size(o, o->w, h);
}
static inline lv_coord_t lv_obj_get_width(const lv_obj_t *o)  { return o ? o->w : 0; }
static inline lv_coord_t lv_obj_get_height(const lv_obj_t *o) { return o ? o->h : 0; }

void lv_obj_align(lv_obj_t *o, lv_align_t align, lv_coord_t x_ofs, lv_coord_t y_ofs);
// Real functions (not inline) so they work as lv_anim exec callbacks with one stable address:
// lv_anim_set_exec_cb(&a, (lv_anim_exec_xcb_t)lv_obj_set_x)
void lv_obj_set_x(lv_obj_t *o, int32_t x);
void lv_obj_set_y(lv_obj_t *o, int32_t y);
static inline void lv_obj_center(lv_obj_t *o) { lv_obj_align(o, LV_ALIGN_CENTER, 0, 0); }

static inline void lv_obj_add_flag(lv_obj_t *o, uint16_t flag) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !o) return;
    if (flag & LV_OBJ_FLAG_HIDDEN) oe_ui_set_visible(ctx, o, false);
    else { o->flags |= flag; oe_ui_invalidate(ctx, o); }
}
static inline void lv_obj_clear_flag(lv_obj_t *o, uint16_t flag) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !o) return;
    if (flag & LV_OBJ_FLAG_HIDDEN) oe_ui_set_visible(ctx, o, true);
    else { o->flags &= (uint16_t)~flag; oe_ui_invalidate(ctx, o); }
}
static inline void lv_obj_remove_flag(lv_obj_t *o, uint16_t flag) { lv_obj_clear_flag(o, flag); }
static inline bool lv_obj_has_flag(const lv_obj_t *o, uint16_t flag) {
    return o ? ((o->flags & flag) == flag) : false;
}

// Programmatic state changes re-cascade state styles (and start style transitions) like input
// does; the switch/enable helpers already notify for the bits they own.
static inline void lv_obj_add_state(lv_obj_t *o, uint16_t state) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !o) return;
    if ((state & LV_STATE_CHECKED) && (o->type == OE_UI_TYPE_SWITCH || o->type == OE_UI_TYPE_CHECKBOX)) {
        oe_ui_switch_set_checked(ctx, o, true, false);
    }
    if (state & LV_STATE_DISABLED) oe_ui_set_enabled(ctx, o, false);
    uint16_t before = o->state;
    o->state |= state;
    if (o->state != before) oe_ui_notify_state(ctx, o);
    oe_ui_invalidate(ctx, o);
}
static inline void lv_obj_clear_state(lv_obj_t *o, uint16_t state) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !o) return;
    if ((state & LV_STATE_CHECKED) && (o->type == OE_UI_TYPE_SWITCH || o->type == OE_UI_TYPE_CHECKBOX)) {
        oe_ui_switch_set_checked(ctx, o, false, false);
    }
    if (state & LV_STATE_DISABLED) oe_ui_set_enabled(ctx, o, true);
    uint16_t before = o->state;
    o->state &= (uint16_t)~state;
    if (o->state != before) oe_ui_notify_state(ctx, o);
    oe_ui_invalidate(ctx, o);
}
static inline void lv_obj_remove_state(lv_obj_t *o, uint16_t state) { lv_obj_clear_state(o, state); }
static inline bool lv_obj_has_state(const lv_obj_t *o, uint16_t state) {
    return o ? ((o->state & state) == state) : false;
}

// ----------------------------------------------------------------------------
// 5. Local Style & Flex Layout Setters
// ----------------------------------------------------------------------------
static inline void lv_obj_set_style_bg_color(lv_obj_t *o, lv_color_t c, lv_style_selector_t sel) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !o) return;
    if ((sel & 0xFF0000) == LV_PART_ITEMS &&
        (o->type == OE_UI_TYPE_BTNMATRIX || o->type == OE_UI_TYPE_TABLE)) { // Buttons / cells
        if (sel & LV_STATE_CHECKED) o->style.accent_color = c;
        else o->style.track_color = c;
    } else if ((sel & 0xFF0000) == LV_PART_INDICATOR || (sel & 0xFF0000) == LV_PART_KNOB ||
        (sel & 0xFF0000) == LV_PART_SELECTED) { // Roller / dropdown selection
        o->style.accent_color = c;
    } else if (o->type == OE_UI_TYPE_SLIDER || o->type == OE_UI_TYPE_BAR ||
               o->type == OE_UI_TYPE_ARC    || o->type == OE_UI_TYPE_SWITCH) {
        o->style.track_color = c;
    } else {
        o->style.bg_color = c;
        o->style.has_bg   = true;
    }
    oe_ui_invalidate(ctx, o);
}
static inline void lv_obj_set_style_bg_opa(lv_obj_t *o, lv_opa_t opa, lv_style_selector_t sel) {
    (void)sel;
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !o) return;
    o->style.opacity = opa;
    o->style.has_bg  = (opa > 0);
    oe_ui_invalidate(ctx, o);
}
static inline void lv_obj_set_style_border_color(lv_obj_t *o, lv_color_t c, lv_style_selector_t sel) {
    (void)sel;
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !o) return;
    o->style.border_color = c;
    oe_ui_invalidate(ctx, o);
}
static inline void lv_obj_set_style_border_width(lv_obj_t *o, lv_coord_t w, lv_style_selector_t sel) {
    (void)sel;
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !o) return;
    o->style.border_width = (uint8_t)(w < 0 ? 0 : w);
    oe_ui_invalidate(ctx, o);
}
static inline void lv_obj_set_style_radius(lv_obj_t *o, lv_coord_t r, lv_style_selector_t sel) {
    (void)sel;
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !o) return;
    o->style.radius = (uint8_t)(r < 0 ? 0 : (r > 255 ? 255 : r));
    oe_ui_invalidate(ctx, o);
}
static inline void lv_obj_set_style_text_color(lv_obj_t *o, lv_color_t c, lv_style_selector_t sel) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !o) return;
    if ((sel & 0xFF0000) == LV_PART_SELECTED && o->type == OE_UI_TYPE_PICKER) o->data.pk_sel_text = c;
    else o->style.text_color = c;
    oe_ui_invalidate(ctx, o);
}
static inline void lv_obj_set_style_text_font(lv_obj_t *o, const lv_font_t *f, lv_style_selector_t sel) {
    (void)sel;
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !o) return;
    o->style.font = f;
    oe_ui_invalidate(ctx, o);
}
static inline void lv_obj_set_style_text_align(lv_obj_t *o, lv_text_align_t a, lv_style_selector_t sel) {
    (void)sel;
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !o) return;
    o->style.text_align = (oe_ui_text_align_t)a;
    oe_ui_invalidate(ctx, o);
}
static inline void lv_obj_set_style_pad_all(lv_obj_t *o, lv_coord_t p, lv_style_selector_t sel) {
    (void)sel;
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && o) oe_ui_set_padding(ctx, o, (int8_t)p, (int8_t)p);
}
static inline void lv_obj_set_style_pad_row(lv_obj_t *o, lv_coord_t g, lv_style_selector_t sel) {
    (void)sel;
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !o) return;
    o->style.gap = (int8_t)g;
    ctx->layout_dirty = true;
}
static inline void lv_obj_set_style_pad_column(lv_obj_t *o, lv_coord_t g, lv_style_selector_t sel) {
    lv_obj_set_style_pad_row(o, g, sel);
}
#if defined(OE_UI_GRADIENTS) && OE_UI_GRADIENTS
// ----------------------------------------------------------------------------
// 5b. Gradients (CONFIG_OE_UI_GRADIENTS; LVGL 9.4 lv_grad_dsc_t API, LVGL Pro parity M5)
// ----------------------------------------------------------------------------
// lv_grad_dsc_t is oe_ui_grad_t: fill it with the lv_grad_* init functions (its geometry lives
// in flat fields, not LVGL's `params` union). Stop opacity is accepted and ignored (gradients
// render opaque); radial focal circles are accepted and ignored (concentric only). The oe
// extension is the 4x4 Bayer dither, on by default (oe_lvgl_grad_set_dither to turn it off).
typedef oe_ui_grad_t      lv_grad_dsc_t;
typedef oe_ui_grad_stop_t lv_grad_stop_t;
typedef enum {
    LV_GRAD_DIR_NONE    = OE_UI_GRAD_DIR_NONE,
    LV_GRAD_DIR_VER     = OE_UI_GRAD_DIR_VER,
    LV_GRAD_DIR_HOR     = OE_UI_GRAD_DIR_HOR,
    LV_GRAD_DIR_LINEAR  = OE_UI_GRAD_DIR_LINEAR,
    LV_GRAD_DIR_RADIAL  = OE_UI_GRAD_DIR_RADIAL,
    LV_GRAD_DIR_CONICAL = OE_UI_GRAD_DIR_CONICAL,
} lv_grad_dir_t;
typedef enum {
    LV_GRAD_EXTEND_PAD     = OE_UI_GRAD_EXTEND_PAD,
    LV_GRAD_EXTEND_REPEAT  = OE_UI_GRAD_EXTEND_REPEAT,
    LV_GRAD_EXTEND_REFLECT = OE_UI_GRAD_EXTEND_REFLECT,
} lv_grad_extend_t;
#define LV_GRADIENT_MAX_STOPS OE_UI_GRAD_MAX_STOPS
#define LV_GRAD_LEFT   LV_PCT(0)
#define LV_GRAD_RIGHT  LV_PCT(100)
#define LV_GRAD_TOP    LV_PCT(0)
#define LV_GRAD_BOTTOM LV_PCT(100)
#define LV_GRAD_CENTER LV_PCT(50)

static inline void lv_grad_init_stops(lv_grad_dsc_t *g, const lv_color_t colors[], const lv_opa_t opa[],
                                      const uint8_t fracs[], int num_stops) {
    if (!g || !colors || num_stops < 1) return;
    if (num_stops > LV_GRADIENT_MAX_STOPS) num_stops = LV_GRADIENT_MAX_STOPS;
    g->stops_count = (uint8_t)num_stops;
    for (int i = 0; i < num_stops; i++) {
        g->stops[i].color = colors[i];
        g->stops[i].opa   = opa ? opa[i] : LV_OPA_COVER;
        g->stops[i].frac  = fracs ? fracs[i] : (uint8_t)(num_stops > 1 ? (255 * i) / (num_stops - 1) : 0);
    }
    g->dither = 1;
}
static inline void oe_lvgl_grad_geom(lv_grad_dsc_t *g, lv_grad_dir_t dir, int32_t x0, int32_t y0,
                                     int32_t x1, int32_t y1, lv_grad_extend_t ext) {
    g->dir = (uint8_t)dir;
    g->extend = (uint8_t)ext;
    g->x0 = (int16_t)x0; g->y0 = (int16_t)y0;
    g->x1 = (int16_t)x1; g->y1 = (int16_t)y1;
    g->dither = 1;
}
static inline void lv_grad_horizontal_init(lv_grad_dsc_t *g) {
    if (g) oe_lvgl_grad_geom(g, LV_GRAD_DIR_HOR, 0, 0, 0, 0, LV_GRAD_EXTEND_PAD);
}
static inline void lv_grad_vertical_init(lv_grad_dsc_t *g) {
    if (g) oe_lvgl_grad_geom(g, LV_GRAD_DIR_VER, 0, 0, 0, 0, LV_GRAD_EXTEND_PAD);
}
static inline void lv_grad_linear_init(lv_grad_dsc_t *g, int32_t from_x, int32_t from_y, int32_t to_x,
                                       int32_t to_y, lv_grad_extend_t extend) {
    if (g) oe_lvgl_grad_geom(g, LV_GRAD_DIR_LINEAR, from_x, from_y, to_x, to_y, extend);
}
static inline void lv_grad_radial_init(lv_grad_dsc_t *g, int32_t center_x, int32_t center_y, int32_t to_x,
                                       int32_t to_y, lv_grad_extend_t extend) {
    if (g) oe_lvgl_grad_geom(g, LV_GRAD_DIR_RADIAL, center_x, center_y, to_x, to_y, extend);
}
static inline void lv_grad_radial_set_focal(lv_grad_dsc_t *g, int32_t center_x, int32_t center_y, int32_t radius) {
    (void)g; (void)center_x; (void)center_y; (void)radius; // Concentric gradients only
}
static inline void lv_grad_conical_init(lv_grad_dsc_t *g, int32_t center_x, int32_t center_y,
                                        int32_t start_angle, int32_t end_angle, lv_grad_extend_t extend) {
    if (!g) return;
    oe_lvgl_grad_geom(g, LV_GRAD_DIR_CONICAL, center_x, center_y, 0, 0, extend);
    g->start_angle = (int16_t)start_angle;
    g->end_angle   = (int16_t)end_angle;
}
static inline void oe_lvgl_grad_set_dither(lv_grad_dsc_t *g, bool on) { if (g) g->dither = on ? 1 : 0; }

// The descriptor is not copied: keep it static, as LVGL requires too.
static inline void lv_obj_set_style_bg_grad(lv_obj_t *o, const lv_grad_dsc_t *g, lv_style_selector_t sel) {
    (void)sel;
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && o) oe_ui_set_bg_grad(ctx, o, g);
}
// Two-stop gradient from bg_color to bg_grad_color (per-object descriptor in a PSRAM side table;
// replaces a descriptor set with lv_obj_set_style_bg_grad)
void lv_obj_set_style_bg_grad_color(lv_obj_t *o, lv_color_t c, lv_style_selector_t sel);
void lv_obj_set_style_bg_grad_dir(lv_obj_t *o, lv_grad_dir_t dir, lv_style_selector_t sel);
void lv_obj_set_style_bg_main_stop(lv_obj_t *o, int32_t frac, lv_style_selector_t sel);
void lv_obj_set_style_bg_grad_stop(lv_obj_t *o, int32_t frac, lv_style_selector_t sel);
#endif // OE_UI_GRADIENTS

static inline void lv_obj_set_flex_flow(lv_obj_t *o, lv_flex_flow_t flow) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && o) oe_ui_set_layout(ctx, o, (oe_ui_layout_t)flow, o->align_main, o->align_cross, o->style.gap);
}
static inline void lv_obj_set_flex_align(lv_obj_t *o, lv_flex_align_t main_a, lv_flex_align_t cross_a, lv_flex_align_t track_a) {
    (void)track_a;
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && o) oe_ui_set_layout(ctx, o, o->layout, (oe_ui_align_t)main_a, (oe_ui_align_t)cross_a, o->style.gap);
}

// ----------------------------------------------------------------------------
// 6. Widget Constructors & Mutators (LVGL v8 & v9 names)
// ----------------------------------------------------------------------------

// Label (smart: if created inside an empty button, sets button text cleanly!)
lv_obj_t *lv_label_create(lv_obj_t *parent);
void      lv_label_set_text(lv_obj_t *o, const char *text);
void      lv_label_set_text_fmt(lv_obj_t *o, const char *fmt, ...);
static inline const char *lv_label_get_text(const lv_obj_t *o) { return o ? o->data.text : ""; }

// Button
static inline lv_obj_t *lv_btn_create(lv_obj_t *parent) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    return ctx ? oe_ui_button_create(ctx, parent, "", 120, 44) : NULL;
}
static inline lv_obj_t *lv_button_create(lv_obj_t *parent) { return lv_btn_create(parent); }

// Switch
static inline lv_obj_t *lv_switch_create(lv_obj_t *parent) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    return ctx ? oe_ui_switch_create(ctx, parent, false) : NULL;
}

// Checkbox
static inline lv_obj_t *lv_checkbox_create(lv_obj_t *parent) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    return ctx ? oe_ui_checkbox_create(ctx, parent, "", false) : NULL;
}
static inline void lv_checkbox_set_text(lv_obj_t *o, const char *txt) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && o) oe_ui_label_set_text(ctx, o, txt);
}

// Slider
static inline lv_obj_t *lv_slider_create(lv_obj_t *parent) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    return ctx ? oe_ui_slider_create(ctx, parent, 200, 0, 100, 0) : NULL;
}
static inline void lv_slider_set_range(lv_obj_t *o, int32_t min_v, int32_t max_v) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !o || max_v <= min_v) return;
    o->data.min_val = min_v;
    o->data.max_val = max_v;
    oe_ui_slider_set_value(ctx, o, o->data.value);
}
static inline void lv_slider_set_value(lv_obj_t *o, int32_t val, lv_anim_enable_t anim) {
    (void)anim;
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && o) oe_ui_slider_set_value(ctx, o, val);
}
static inline int32_t lv_slider_get_value(const lv_obj_t *o) { return o ? o->data.value : 0; }

// Arc
static inline lv_obj_t *lv_arc_create(lv_obj_t *parent) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    return ctx ? oe_ui_arc_create(ctx, parent, 120, 0, 100, 0) : NULL;
}
static inline void lv_arc_set_range(lv_obj_t *o, int32_t min_v, int32_t max_v) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !o || max_v <= min_v) return;
    o->data.min_val = min_v;
    o->data.max_val = max_v;
    oe_ui_arc_set_value(ctx, o, o->data.value);
}
static inline void lv_arc_set_value(lv_obj_t *o, int32_t val) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && o) oe_ui_arc_set_value(ctx, o, val);
}
static inline int32_t lv_arc_get_value(const lv_obj_t *o) { return o ? o->data.value : 0; }
static inline void lv_arc_set_bg_angles(lv_obj_t *o, int16_t start_deg, int16_t end_deg) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && o) oe_ui_arc_set_angles(ctx, o, start_deg, end_deg, o->data.arc_thickness);
}

// Bar
static inline lv_obj_t *lv_bar_create(lv_obj_t *parent) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    return ctx ? oe_ui_bar_create(ctx, parent, 200, 14, 0, 100, 0) : NULL;
}
static inline void lv_bar_set_range(lv_obj_t *o, int32_t min_v, int32_t max_v) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !o || max_v <= min_v) return;
    o->data.min_val = min_v;
    o->data.max_val = max_v;
    oe_ui_bar_set_value(ctx, o, o->data.value, false);
}
static inline void lv_bar_set_value(lv_obj_t *o, int32_t val, lv_anim_enable_t anim) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && o) oe_ui_bar_set_value(ctx, o, val, anim == LV_ANIM_ON);
}
static inline int32_t lv_bar_get_value(const lv_obj_t *o) { return o ? o->data.value : 0; }

// Dropdown
static inline lv_obj_t *lv_dropdown_create(lv_obj_t *parent) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    return ctx ? oe_ui_dropdown_create(ctx, parent, 200, 40, "Option 1\nOption 2") : NULL;
}
void lv_dropdown_set_options(lv_obj_t *o, const char *newline_opts);
static inline void lv_dropdown_set_selected(lv_obj_t *o, uint16_t idx) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && o) oe_ui_dropdown_set_selected(ctx, o, (uint8_t)idx);
}
static inline uint16_t lv_dropdown_get_selected(const lv_obj_t *o) {
    return oe_ui_dropdown_get_selected(o);
}
static inline void lv_dropdown_get_selected_str(const lv_obj_t *o, char *buf, uint32_t buf_size) {
    if (!buf || buf_size == 0) return;
    snprintf(buf, buf_size, "%s", oe_ui_dropdown_get_selected_str(o));
}

// Textarea (Text Input) & Keyboard
static inline lv_obj_t *lv_textarea_create(lv_obj_t *parent) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    return ctx ? oe_ui_text_input_create(ctx, parent, 220, 40, "") : NULL;
}
static inline void lv_textarea_set_text(lv_obj_t *o, const char *txt) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && o) oe_ui_text_input_set_text(ctx, o, txt);
}
static inline const char *lv_textarea_get_text(const lv_obj_t *o) {
    return oe_ui_text_input_get_text(o);
}
static inline void lv_textarea_set_placeholder_text(lv_obj_t *o, const char *txt) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !o || o->type != OE_UI_TYPE_TEXT_INPUT) return;
    snprintf(o->data.placeholder, sizeof(o->data.placeholder), "%s", txt ? txt : "");
    oe_ui_invalidate(ctx, o);
}
static inline void lv_textarea_set_password_mode(lv_obj_t *o, bool en) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && o) oe_ui_text_input_set_password(ctx, o, en);
}
static inline void lv_textarea_set_one_line(lv_obj_t *o, bool en) { (void)o; (void)en; }

static inline lv_obj_t *lv_keyboard_create(lv_obj_t *parent) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    return ctx ? oe_ui_keyboard_create(ctx, parent) : NULL;
}
static inline void lv_keyboard_set_textarea(lv_obj_t *kb, lv_obj_t *ta) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !kb) return;
    if (ta) oe_ui_keyboard_open(ctx, kb, ta);
    else    oe_ui_keyboard_close(ctx, kb);
}

// Chart (compact single-series mapping)
typedef int lv_chart_series_t;
static inline lv_obj_t *lv_chart_create(lv_obj_t *parent) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    return ctx ? oe_ui_chart_create(ctx, parent, 260, 80, 0.0f, 100.0f) : NULL;
}
static inline void lv_chart_set_range(lv_obj_t *o, int axis, int32_t min_v, int32_t max_v) {
    (void)axis;
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !o || o->type != OE_UI_TYPE_CHART || max_v <= min_v) return;
    o->data.chart_min = (float)min_v;
    o->data.chart_max = (float)max_v;
    oe_ui_invalidate(ctx, o);
}
// LVGL 9 series API. The oe_ui chart draws one line: a series sets its colour and every series
// feeds that line (several series per chart are a documented gap).
typedef enum { LV_CHART_AXIS_PRIMARY_Y = 0x00, LV_CHART_AXIS_SECONDARY_Y = 0x01, LV_CHART_AXIS_PRIMARY_X = 0x02, LV_CHART_AXIS_SECONDARY_X = 0x04 } lv_chart_axis_t;
static inline lv_chart_series_t *lv_chart_add_series(lv_obj_t *o, lv_color_t color, lv_chart_axis_t axis) {
    static lv_chart_series_t s_series = 0; // Any non-NULL handle: lv_chart_set_next_value ignores it
    (void)axis;
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !o || o->type != OE_UI_TYPE_CHART) return NULL;
    o->style.accent_color = color;
    oe_ui_invalidate(ctx, o);
    return &s_series;
}
static inline void lv_chart_set_next_value(lv_obj_t *o, lv_chart_series_t *ser, int32_t v) {
    (void)ser;
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && o) oe_ui_chart_push(ctx, o, (float)v);
}

// ----------------------------------------------------------------------------
// LVGL Pro parity Phase 2, M1: spinner, LED, line (+ arc / line style setters)
// ----------------------------------------------------------------------------
// Spinner: LVGL 9 lv_spinner_create(parent) and LVGL 8 lv_spinner_create(parent, time, arc_len)
static inline lv_obj_t *oe_lv_spinner_create1(lv_obj_t *parent) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    return ctx ? oe_ui_spinner_create(ctx, parent, 48) : NULL;
}
static inline void lv_spinner_set_anim_params(lv_obj_t *o, uint32_t time_ms, uint32_t arc_deg) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && o) oe_ui_spinner_set_anim_params(ctx, o, time_ms, arc_deg);
}
static inline lv_obj_t *oe_lv_spinner_create3(lv_obj_t *parent, uint32_t time_ms, uint32_t arc_deg) {
    lv_obj_t *o = oe_lv_spinner_create1(parent);
    lv_spinner_set_anim_params(o, time_ms, arc_deg);
    return o;
}
#define OE_LV_SPINNER_PICK(_1, _2, _3, NAME, ...) NAME
#define lv_spinner_create(...) \
    OE_LV_SPINNER_PICK(__VA_ARGS__, oe_lv_spinner_create3, oe_lv_spinner_create2_invalid, \
                       oe_lv_spinner_create1, 0)(__VA_ARGS__)

// LED
#define LV_LED_BRIGHT_MIN OE_UI_LED_BRIGHT_MIN
#define LV_LED_BRIGHT_MAX OE_UI_LED_BRIGHT_MAX
static inline lv_obj_t *lv_led_create(lv_obj_t *parent) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    return ctx ? oe_ui_led_create(ctx, parent, 24) : NULL;
}
static inline void lv_led_set_color(lv_obj_t *o, lv_color_t c) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !o || o->type != OE_UI_TYPE_LED) return;
    o->style.accent_color = c;
    oe_ui_invalidate(ctx, o);
}
static inline void lv_led_set_brightness(lv_obj_t *o, uint8_t bright) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && o) oe_ui_led_set_brightness(ctx, o, bright);
}
static inline uint8_t lv_led_get_brightness(const lv_obj_t *o) { return oe_ui_led_get_brightness(o); }
static inline void lv_led_on(lv_obj_t *o)  { lv_led_set_brightness(o, LV_LED_BRIGHT_MAX); }
static inline void lv_led_off(lv_obj_t *o) { lv_led_set_brightness(o, LV_LED_BRIGHT_MIN); }
static inline void lv_led_toggle(lv_obj_t *o) {
    if (lv_led_get_brightness(o) <= (LV_LED_BRIGHT_MAX + LV_LED_BRIGHT_MIN) / 2) lv_led_on(o);
    else                                                                         lv_led_off(o);
}

// Line. lv_point_t (LVGL 8) and lv_point_precise_t (LVGL 9) are one 32-bit type, so point arrays
// from either version work with the LVGL 9 signature. The array is not copied (as in LVGL).
typedef oe_ui_point_t lv_point_t;
typedef oe_ui_point_t lv_point_precise_t;
static inline lv_obj_t *lv_line_create(lv_obj_t *parent) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    return ctx ? oe_ui_line_create(ctx, parent) : NULL;
}
static inline void lv_line_set_points(lv_obj_t *o, const lv_point_precise_t points[], uint32_t cnt) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && o) oe_ui_line_set_points(ctx, o, points, (uint16_t)(cnt > 0xFFFF ? 0xFFFF : cnt));
}
static inline void lv_line_set_points_mutable(lv_obj_t *o, lv_point_precise_t points[], uint32_t cnt) {
    lv_line_set_points(o, points, cnt);
}
static inline void lv_line_set_y_invert(lv_obj_t *o, bool en) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && o) oe_ui_line_set_y_invert(ctx, o, en);
}
static inline bool lv_line_get_y_invert(const lv_obj_t *o) {
    return (o && o->type == OE_UI_TYPE_LINE) ? o->data.line_y_invert : false;
}
// Scales: LV_PART_MAIN = main line, LV_PART_INDICATOR = major ticks, LV_PART_ITEMS = minor ticks
static inline void lv_obj_set_style_line_width(lv_obj_t *o, lv_coord_t w, lv_style_selector_t sel) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !o) return;
    uint8_t v = (uint8_t)(w < 0 ? 0 : (w > 255 ? 255 : w));
    if (o->type == OE_UI_TYPE_LINE) {
        oe_ui_line_set_width(ctx, o, v ? v : 1, o->data.line_round);
    } else if (o->type == OE_UI_TYPE_SCALE) {
        uint32_t part = sel & 0xFF0000u;
        if (part == LV_PART_INDICATOR)  o->data.sc_major_w = v;
        else if (part == LV_PART_ITEMS) o->data.sc_minor_w = v;
        else                            o->data.sc_main_w  = v;
        oe_ui_invalidate(ctx, o);
    }
}
// Tick length (LVGL `length` style property) of a scale's major (INDICATOR) / minor (ITEMS) ticks
static inline void lv_obj_set_style_length(lv_obj_t *o, int32_t len, lv_style_selector_t sel) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !o || o->type != OE_UI_TYPE_SCALE) return;
    uint8_t v = (uint8_t)(len < 0 ? 0 : (len > 255 ? 255 : len));
    if ((sel & 0xFF0000u) == LV_PART_ITEMS) o->data.sc_minor_len = v;
    else                                    o->data.sc_major_len = v;
    oe_ui_invalidate(ctx, o);
}
static inline void lv_obj_set_style_line_rounded(lv_obj_t *o, bool en, lv_style_selector_t sel) {
    (void)sel;
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && o && o->type == OE_UI_TYPE_LINE) oe_ui_line_set_width(ctx, o, o->data.line_width, en);
}
static inline void lv_obj_set_style_line_color(lv_obj_t *o, lv_color_t c, lv_style_selector_t sel) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !o) return;
    if (o->type == OE_UI_TYPE_SCALE) {
        uint32_t part = sel & 0xFF0000u;
        if (part == LV_PART_INDICATOR)  o->style.accent_color = c;
        else if (part == LV_PART_ITEMS) o->data.sc_minor_col  = c;
        else                            o->style.track_color  = c;
    } else {
        o->style.accent_color = c;
    }
    oe_ui_invalidate(ctx, o);
}

// Arc styles for lv_arc and lv_spinner: LV_PART_MAIN is the track, LV_PART_INDICATOR the
// value / moving segment.
static inline void lv_obj_set_style_arc_width(lv_obj_t *o, lv_coord_t w, lv_style_selector_t sel) {
    (void)sel;
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !o) return;
    uint8_t t = (uint8_t)(w < 1 ? 1 : (w > 255 ? 255 : w));
    if (o->type == OE_UI_TYPE_ARC)          o->data.arc_thickness  = t;
    else if (o->type == OE_UI_TYPE_SPINNER) o->data.spin_thickness = t;
    else if (o->type == OE_UI_TYPE_SCALE)   o->data.sc_main_w      = t; // Round scale: main arc
    else return;
    oe_ui_invalidate(ctx, o);
}
static inline void lv_obj_set_style_arc_color(lv_obj_t *o, lv_color_t c, lv_style_selector_t sel) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !o) return;
    if ((sel & 0xFF0000) == LV_PART_INDICATOR) o->style.accent_color = c;
    else                                       o->style.track_color  = c;
    oe_ui_invalidate(ctx, o);
}
static inline void lv_obj_set_style_arc_rounded(lv_obj_t *o, bool en, lv_style_selector_t sel) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !o) return;
    uint8_t bit = ((sel & 0xFF0000) == LV_PART_INDICATOR) ? OE_UI_ARC_FLAT_IND : OE_UI_ARC_FLAT_MAIN;
    uint8_t *f  = (o->type == OE_UI_TYPE_ARC) ? &o->data.arc_flat
                : (o->type == OE_UI_TYPE_SPINNER) ? &o->data.spin_flat : NULL;
    if (!f) return;
    *f = en ? (uint8_t)(*f & ~bit) : (uint8_t)(*f | bit);
    oe_ui_invalidate(ctx, o);
}

// ----------------------------------------------------------------------------
// LVGL Pro parity Phase 2, M2: images & image buttons (LVGL 8 lv_img_* and LVGL 9 lv_image_*)
// ----------------------------------------------------------------------------
// One descriptor type serves both image converters' C arrays (designated initializers), so
// LV_IMG_DECLARE / LV_IMAGE_DECLARE'd assets compile unchanged. LVGL 8 TRUE_COLOR data is read
// as the LV_COLOR_16_SWAP variant (big-endian, the panel's own order: copied without conversion).
typedef oe_ui_img_header_t lv_image_header_t;
typedef oe_ui_img_header_t lv_img_header_t;
typedef oe_ui_img_dsc_t    lv_image_dsc_t;
typedef oe_ui_img_dsc_t    lv_img_dsc_t;
#ifndef LV_COLOR_DEPTH
#define LV_COLOR_DEPTH 16
#endif
#ifndef LV_COLOR_16_SWAP
#define LV_COLOR_16_SWAP 1
#endif
#ifndef LV_COLOR_SIZE
#define LV_COLOR_SIZE 16
#endif
#define LV_IMG_PX_SIZE_ALPHA_BYTE 3
#ifndef LV_ATTRIBUTE_MEM_ALIGN
#define LV_ATTRIBUTE_MEM_ALIGN
#endif
#ifndef LV_ATTRIBUTE_LARGE_CONST
#define LV_ATTRIBUTE_LARGE_CONST
#endif
#define LV_IMG_DECLARE(var)   extern const lv_img_dsc_t var
#define LV_IMAGE_DECLARE(var) extern const lv_image_dsc_t var
#define LV_IMAGE_HEADER_MAGIC OE_UI_IMG_MAGIC
#define LV_IMAGE_FLAGS_PREMULTIPLIED 0x0001
#define LV_IMAGE_FLAGS_COMPRESSED    0x0008
enum { // LVGL 8 lv_img_cf_t
    LV_IMG_CF_UNKNOWN = 0, LV_IMG_CF_RAW, LV_IMG_CF_RAW_ALPHA, LV_IMG_CF_RAW_CHROMA_KEYED,
    LV_IMG_CF_TRUE_COLOR, LV_IMG_CF_TRUE_COLOR_ALPHA, LV_IMG_CF_TRUE_COLOR_CHROMA_KEYED,
    LV_IMG_CF_INDEXED_1BIT, LV_IMG_CF_INDEXED_2BIT, LV_IMG_CF_INDEXED_4BIT, LV_IMG_CF_INDEXED_8BIT,
    LV_IMG_CF_ALPHA_1BIT, LV_IMG_CF_ALPHA_2BIT, LV_IMG_CF_ALPHA_4BIT, LV_IMG_CF_ALPHA_8BIT,
    LV_IMG_CF_RGB888, LV_IMG_CF_RGBA8888, LV_IMG_CF_RGBX8888, LV_IMG_CF_RGB565, LV_IMG_CF_RGBA5658,
    LV_IMG_CF_RGB565A8,
};
typedef uint8_t lv_img_cf_t;
enum { // LVGL 9 lv_color_format_t
    LV_COLOR_FORMAT_UNKNOWN = 0x00, LV_COLOR_FORMAT_RAW = 0x01, LV_COLOR_FORMAT_RAW_ALPHA = 0x02,
    LV_COLOR_FORMAT_L8 = 0x06, LV_COLOR_FORMAT_I1 = 0x07, LV_COLOR_FORMAT_I2 = 0x08,
    LV_COLOR_FORMAT_I4 = 0x09, LV_COLOR_FORMAT_I8 = 0x0A, LV_COLOR_FORMAT_A1 = 0x0B,
    LV_COLOR_FORMAT_A2 = 0x0C, LV_COLOR_FORMAT_A4 = 0x0D, LV_COLOR_FORMAT_A8 = 0x0E,
    LV_COLOR_FORMAT_RGB888 = 0x0F, LV_COLOR_FORMAT_ARGB8888 = 0x10, LV_COLOR_FORMAT_XRGB8888 = 0x11,
    LV_COLOR_FORMAT_RGB565 = 0x12, LV_COLOR_FORMAT_ARGB8565 = 0x13, LV_COLOR_FORMAT_RGB565A8 = 0x14,
    LV_COLOR_FORMAT_AL88 = 0x15, LV_COLOR_FORMAT_RGB565_SWAPPED = 0x1B,
    LV_COLOR_FORMAT_NATIVE = 0x12, LV_COLOR_FORMAT_NATIVE_WITH_ALPHA = 0x14,
};
typedef uint8_t lv_color_format_t;
#define LV_IMG_ZOOM_NONE 256
#define LV_SCALE_NONE    256
typedef enum { LV_IMG_SIZE_MODE_VIRTUAL = 0, LV_IMG_SIZE_MODE_REAL } lv_img_size_mode_t;
typedef oe_ui_img_align_t lv_image_align_t;
#define LV_IMAGE_ALIGN_DEFAULT        OE_UI_IMG_ALIGN_DEFAULT
#define LV_IMAGE_ALIGN_TOP_LEFT       OE_UI_IMG_ALIGN_TOP_LEFT
#define LV_IMAGE_ALIGN_TOP_MID        OE_UI_IMG_ALIGN_TOP_MID
#define LV_IMAGE_ALIGN_TOP_RIGHT      OE_UI_IMG_ALIGN_TOP_RIGHT
#define LV_IMAGE_ALIGN_BOTTOM_LEFT    OE_UI_IMG_ALIGN_BOTTOM_LEFT
#define LV_IMAGE_ALIGN_BOTTOM_MID     OE_UI_IMG_ALIGN_BOTTOM_MID
#define LV_IMAGE_ALIGN_BOTTOM_RIGHT   OE_UI_IMG_ALIGN_BOTTOM_RIGHT
#define LV_IMAGE_ALIGN_LEFT_MID       OE_UI_IMG_ALIGN_LEFT_MID
#define LV_IMAGE_ALIGN_RIGHT_MID      OE_UI_IMG_ALIGN_RIGHT_MID
#define LV_IMAGE_ALIGN_CENTER         OE_UI_IMG_ALIGN_CENTER
#define LV_IMAGE_ALIGN_AUTO_TRANSFORM OE_UI_IMG_ALIGN_AUTO_TRANSFORM
#define LV_IMAGE_ALIGN_STRETCH        OE_UI_IMG_ALIGN_STRETCH
#define LV_IMAGE_ALIGN_TILE           OE_UI_IMG_ALIGN_TILE
#define LV_IMAGE_ALIGN_CONTAIN        OE_UI_IMG_ALIGN_CONTAIN
#define LV_IMAGE_ALIGN_COVER          OE_UI_IMG_ALIGN_COVER

// `src` may be a descriptor, a file path or an LV_SYMBOL string (LVGL tells them apart by the first
// byte). In oe_ui_img_header_t, byte 0 is `cf` (0x04..0x1B for every supported v8/v9 descriptor),
// whereas `""` has byte 0 == 0x00, paths have >= 0x20, and UTF-8 symbols have >= 0x80 (R2-P0-4).
static inline const oe_ui_img_dsc_t *oe_lv_img_src_dsc(const void *src) {
    if (!src) return NULL;
    uint8_t b0 = *(const uint8_t *)src;
    return (b0 >= 0x04u && b0 < 0x20u) ? (const oe_ui_img_dsc_t *)src : NULL;
}

// LVGL 9 (centred inside a larger object by default)
static inline lv_obj_t *lv_image_create(lv_obj_t *parent) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    return ctx ? oe_ui_image_create(ctx, parent) : NULL;
}
static inline void lv_image_set_src(lv_obj_t *o, const void *src) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && o) oe_ui_image_set_src(ctx, o, oe_lv_img_src_dsc(src));
}
static inline const void *lv_image_get_src(const lv_obj_t *o) {
    return (o && o->type == OE_UI_TYPE_IMAGE) ? (const void *)o->data.img_src : NULL;
}
static inline void lv_image_set_offset_x(lv_obj_t *o, int32_t x) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && o && o->type == OE_UI_TYPE_IMAGE) oe_ui_image_set_offset(ctx, o, (int16_t)x, o->data.img_ofs_y);
}
static inline void lv_image_set_offset_y(lv_obj_t *o, int32_t y) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && o && o->type == OE_UI_TYPE_IMAGE) oe_ui_image_set_offset(ctx, o, o->data.img_ofs_x, (int16_t)y);
}
static inline void lv_image_set_rotation(lv_obj_t *o, int32_t angle) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && o) oe_ui_image_set_rotation(ctx, o, (int16_t)(angle % 3600));
}
static inline void lv_image_set_pivot(lv_obj_t *o, int32_t x, int32_t y) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !o || o->type != OE_UI_TYPE_IMAGE) return;
    const oe_ui_img_dsc_t *d = o->data.img_src; // LV_PCT() pivots are a percentage of the image
    int16_t px = (int16_t)(OE_UI_COORD_IS_PCT(x) && d ? (d->header.w * (x - OE_UI_COORD_PCT_BASE)) / 100 : x);
    int16_t py = (int16_t)(OE_UI_COORD_IS_PCT(y) && d ? (d->header.h * (y - OE_UI_COORD_PCT_BASE)) / 100 : y);
    oe_ui_image_set_pivot(ctx, o, px, py);
}
static inline void lv_image_set_scale(lv_obj_t *o, uint32_t zoom) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    uint16_t z = (uint16_t)(zoom > 0xFFFF ? 0xFFFF : zoom);
    if (ctx && o) oe_ui_image_set_scale(ctx, o, z, z);
}
static inline void lv_image_set_scale_x(lv_obj_t *o, uint32_t zoom) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && o && o->type == OE_UI_TYPE_IMAGE)
        oe_ui_image_set_scale(ctx, o, (uint16_t)(zoom > 0xFFFF ? 0xFFFF : zoom), o->data.img_scale_y);
}
static inline void lv_image_set_scale_y(lv_obj_t *o, uint32_t zoom) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && o && o->type == OE_UI_TYPE_IMAGE)
        oe_ui_image_set_scale(ctx, o, o->data.img_scale_x, (uint16_t)(zoom > 0xFFFF ? 0xFFFF : zoom));
}
static inline void lv_image_set_antialias(lv_obj_t *o, bool en) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && o) oe_ui_image_set_antialias(ctx, o, en);
}
static inline void lv_image_set_inner_align(lv_obj_t *o, lv_image_align_t align) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && o) oe_ui_image_set_align(ctx, o, align);
}
// Blend modes: accepted so LVGL code compiles; only NORMAL renders (ADDITIVE / SUBTRACTIVE /
// MULTIPLY draw as NORMAL; listed in docs/LVGL_PRO_PHASE2.md §4)
typedef enum { LV_BLEND_MODE_NORMAL = 0, LV_BLEND_MODE_ADDITIVE, LV_BLEND_MODE_SUBTRACTIVE,
               LV_BLEND_MODE_MULTIPLY, LV_BLEND_MODE_DIFFERENCE } lv_blend_mode_t;
static inline void lv_image_set_blend_mode(lv_obj_t *o, lv_blend_mode_t m) { (void)o; (void)m; }
static inline void lv_obj_set_style_blend_mode(lv_obj_t *o, lv_blend_mode_t m, lv_style_selector_t sel) {
    (void)o; (void)m; (void)sel;
}
static inline int32_t  lv_image_get_offset_x(const lv_obj_t *o) { return (o && o->type == OE_UI_TYPE_IMAGE) ? o->data.img_ofs_x : 0; }
static inline int32_t  lv_image_get_offset_y(const lv_obj_t *o) { return (o && o->type == OE_UI_TYPE_IMAGE) ? o->data.img_ofs_y : 0; }
static inline int32_t  lv_image_get_rotation(const lv_obj_t *o) { return (o && o->type == OE_UI_TYPE_IMAGE) ? o->data.img_rot : 0; }
static inline int32_t  lv_image_get_scale(const lv_obj_t *o)    { return (o && o->type == OE_UI_TYPE_IMAGE) ? o->data.img_scale_x : LV_SCALE_NONE; }
static inline int32_t  lv_image_get_scale_x(const lv_obj_t *o)  { return (o && o->type == OE_UI_TYPE_IMAGE) ? o->data.img_scale_x : LV_SCALE_NONE; }
static inline int32_t  lv_image_get_scale_y(const lv_obj_t *o)  { return (o && o->type == OE_UI_TYPE_IMAGE) ? o->data.img_scale_y : LV_SCALE_NONE; }
static inline bool     lv_image_get_antialias(const lv_obj_t *o) { return (o && o->type == OE_UI_TYPE_IMAGE) ? o->data.img_antialias : false; }
static inline lv_image_align_t lv_image_get_inner_align(const lv_obj_t *o) {
    return (o && o->type == OE_UI_TYPE_IMAGE) ? (lv_image_align_t)o->data.img_align : LV_IMAGE_ALIGN_DEFAULT;
}
static inline int32_t lv_image_get_src_width(const lv_obj_t *o) {
    return (o && o->type == OE_UI_TYPE_IMAGE && o->data.img_src) ? o->data.img_src->header.w : 0;
}
static inline int32_t lv_image_get_src_height(const lv_obj_t *o) {
    return (o && o->type == OE_UI_TYPE_IMAGE && o->data.img_src) ? o->data.img_src->header.h : 0;
}

// LVGL 8 names. An LVGL 8 lv_img repeats its image to fill a larger object (TILE) and
// lv_img_set_offset_x/y scroll that tiling with wrap-around.
static inline lv_obj_t *lv_img_create(lv_obj_t *parent) {
    lv_obj_t *o = lv_image_create(parent);
    lv_image_set_inner_align(o, LV_IMAGE_ALIGN_TILE);
    return o;
}
static inline void lv_img_set_src(lv_obj_t *o, const void *src)     { lv_image_set_src(o, src); }
static inline const void *lv_img_get_src(const lv_obj_t *o)         { return lv_image_get_src(o); }
static inline void lv_img_set_offset_x(lv_obj_t *o, lv_coord_t x)   { lv_image_set_offset_x(o, x); }
static inline void lv_img_set_offset_y(lv_obj_t *o, lv_coord_t y)   { lv_image_set_offset_y(o, y); }
static inline void lv_img_set_angle(lv_obj_t *o, int16_t angle)     { lv_image_set_rotation(o, angle); }
static inline void lv_img_set_pivot(lv_obj_t *o, lv_coord_t x, lv_coord_t y) { lv_image_set_pivot(o, x, y); }
static inline void lv_img_set_zoom(lv_obj_t *o, uint16_t zoom)      { lv_image_set_scale(o, zoom); }
static inline void lv_img_set_antialias(lv_obj_t *o, bool en)       { lv_image_set_antialias(o, en); }
// REAL size mode (object grows to the transformed size) is not implemented: VIRTUAL behaviour
static inline void lv_img_set_size_mode(lv_obj_t *o, lv_img_size_mode_t mode) { (void)o; (void)mode; }
static inline lv_coord_t lv_img_get_offset_x(const lv_obj_t *o)     { return (lv_coord_t)lv_image_get_offset_x(o); }
static inline lv_coord_t lv_img_get_offset_y(const lv_obj_t *o)     { return (lv_coord_t)lv_image_get_offset_y(o); }
static inline uint16_t lv_img_get_angle(const lv_obj_t *o)          { return (uint16_t)lv_image_get_rotation(o); }
static inline uint16_t lv_img_get_zoom(const lv_obj_t *o)           { return (uint16_t)lv_image_get_scale(o); }
static inline bool     lv_img_get_antialias(const lv_obj_t *o)      { return lv_image_get_antialias(o); }

// Image styles (LVGL 8 img_* and LVGL 9 image_* names). Alpha-only (A1..A8) images are drawn in
// the recolour colour.
static inline void lv_obj_set_style_image_recolor(lv_obj_t *o, lv_color_t c, lv_style_selector_t sel) {
    (void)sel;
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && o && o->type == OE_UI_TYPE_IMAGE) oe_ui_image_set_recolor(ctx, o, c, o->data.img_recolor_opa);
}
static inline void lv_obj_set_style_image_recolor_opa(lv_obj_t *o, lv_opa_t opa, lv_style_selector_t sel) {
    (void)sel;
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && o && o->type == OE_UI_TYPE_IMAGE) oe_ui_image_set_recolor(ctx, o, o->data.img_recolor, opa);
}
static inline void lv_obj_set_style_image_opa(lv_obj_t *o, lv_opa_t opa, lv_style_selector_t sel) {
    (void)sel;
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && o) oe_ui_image_set_opa(ctx, o, opa);
}
static inline void lv_obj_set_style_img_recolor(lv_obj_t *o, lv_color_t c, lv_style_selector_t sel) {
    lv_obj_set_style_image_recolor(o, c, sel);
}
static inline void lv_obj_set_style_img_recolor_opa(lv_obj_t *o, lv_opa_t opa, lv_style_selector_t sel) {
    lv_obj_set_style_image_recolor_opa(o, opa, sel);
}
static inline void lv_obj_set_style_img_opa(lv_obj_t *o, lv_opa_t opa, lv_style_selector_t sel) {
    lv_obj_set_style_image_opa(o, opa, sel);
}

// Image button (LVGL 9 lv_imagebutton_*, LVGL 8 lv_imgbtn_*)
typedef oe_ui_imgbtn_state_t lv_imagebutton_state_t;
typedef oe_ui_imgbtn_state_t lv_imgbtn_state_t;
#define LV_IMAGEBUTTON_STATE_RELEASED         OE_UI_IMGBTN_RELEASED
#define LV_IMAGEBUTTON_STATE_PRESSED          OE_UI_IMGBTN_PRESSED
#define LV_IMAGEBUTTON_STATE_DISABLED         OE_UI_IMGBTN_DISABLED
#define LV_IMAGEBUTTON_STATE_CHECKED_RELEASED OE_UI_IMGBTN_CHECKED_RELEASED
#define LV_IMAGEBUTTON_STATE_CHECKED_PRESSED  OE_UI_IMGBTN_CHECKED_PRESSED
#define LV_IMAGEBUTTON_STATE_CHECKED_DISABLED OE_UI_IMGBTN_CHECKED_DISABLED
#define LV_IMGBTN_STATE_RELEASED              OE_UI_IMGBTN_RELEASED
#define LV_IMGBTN_STATE_PRESSED               OE_UI_IMGBTN_PRESSED
#define LV_IMGBTN_STATE_DISABLED              OE_UI_IMGBTN_DISABLED
#define LV_IMGBTN_STATE_CHECKED_RELEASED      OE_UI_IMGBTN_CHECKED_RELEASED
#define LV_IMGBTN_STATE_CHECKED_PRESSED       OE_UI_IMGBTN_CHECKED_PRESSED
#define LV_IMGBTN_STATE_CHECKED_DISABLED      OE_UI_IMGBTN_CHECKED_DISABLED
static inline lv_obj_t *lv_imagebutton_create(lv_obj_t *parent) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    return ctx ? oe_ui_imgbtn_create(ctx, parent) : NULL;
}
static inline void lv_imagebutton_set_src(lv_obj_t *o, lv_imagebutton_state_t st, const void *src_left,
                                          const void *src_mid, const void *src_right) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && o) oe_ui_imgbtn_set_src(ctx, o, st, oe_lv_img_src_dsc(src_left), oe_lv_img_src_dsc(src_mid),
                                       oe_lv_img_src_dsc(src_right));
}
static inline void lv_imagebutton_set_state(lv_obj_t *o, lv_imagebutton_state_t st) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && o) oe_ui_imgbtn_set_state(ctx, o, st);
}
static inline const void *lv_imagebutton_get_src_left(lv_obj_t *o, lv_imagebutton_state_t st) {
    return (o && o->type == OE_UI_TYPE_IMGBTN && (unsigned)st < OE_UI_IMGBTN_NUM) ? o->data.ib_src[st][0] : NULL;
}
static inline const void *lv_imagebutton_get_src_middle(lv_obj_t *o, lv_imagebutton_state_t st) {
    return (o && o->type == OE_UI_TYPE_IMGBTN && (unsigned)st < OE_UI_IMGBTN_NUM) ? o->data.ib_src[st][1] : NULL;
}
static inline const void *lv_imagebutton_get_src_right(lv_obj_t *o, lv_imagebutton_state_t st) {
    return (o && o->type == OE_UI_TYPE_IMGBTN && (unsigned)st < OE_UI_IMGBTN_NUM) ? o->data.ib_src[st][2] : NULL;
}
static inline lv_obj_t *lv_imgbtn_create(lv_obj_t *parent) { return lv_imagebutton_create(parent); }
static inline void lv_imgbtn_set_src(lv_obj_t *o, lv_imgbtn_state_t st, const void *l, const void *m,
                                     const void *r) {
    lv_imagebutton_set_src(o, st, l, m, r);
}
static inline void lv_imgbtn_set_state(lv_obj_t *o, lv_imgbtn_state_t st) { lv_imagebutton_set_state(o, st); }
static inline const void *lv_imgbtn_get_src_left(lv_obj_t *o, lv_imgbtn_state_t st)   { return lv_imagebutton_get_src_left(o, st); }
static inline const void *lv_imgbtn_get_src_middle(lv_obj_t *o, lv_imgbtn_state_t st) { return lv_imagebutton_get_src_middle(o, st); }
static inline const void *lv_imgbtn_get_src_right(lv_obj_t *o, lv_imgbtn_state_t st)  { return lv_imagebutton_get_src_right(o, st); }

// ----------------------------------------------------------------------------
// LVGL Pro parity Phase 2, M3: lv_scale (LVGL 9) and lv_meter (LVGL 8)
// ----------------------------------------------------------------------------
typedef oe_ui_scale_mode_t    lv_scale_mode_t;
typedef oe_ui_scale_section_t lv_scale_section_t;
#define LV_SCALE_MODE_HORIZONTAL_TOP    OE_UI_SCALE_HORIZONTAL_TOP
#define LV_SCALE_MODE_HORIZONTAL_BOTTOM OE_UI_SCALE_HORIZONTAL_BOTTOM
#define LV_SCALE_MODE_VERTICAL_LEFT     OE_UI_SCALE_VERTICAL_LEFT
#define LV_SCALE_MODE_VERTICAL_RIGHT    OE_UI_SCALE_VERTICAL_RIGHT
#define LV_SCALE_MODE_ROUND_INNER       OE_UI_SCALE_ROUND_INNER
#define LV_SCALE_MODE_ROUND_OUTER       OE_UI_SCALE_ROUND_OUTER
#define LV_SCALE_TOTAL_TICK_COUNT_DEFAULT 11
#define LV_SCALE_MAJOR_TICK_EVERY_DEFAULT 5

static inline lv_obj_t *lv_scale_create(lv_obj_t *parent) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    return ctx ? oe_ui_scale_create(ctx, parent) : NULL;
}
static inline void lv_scale_set_mode(lv_obj_t *o, lv_scale_mode_t mode) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && o) oe_ui_scale_set_mode(ctx, o, mode);
}
static inline void lv_scale_set_total_tick_count(lv_obj_t *o, uint32_t total) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && o && o->type == OE_UI_TYPE_SCALE)
        oe_ui_scale_set_ticks(ctx, o, (uint16_t)(total > 0xFFFF ? 0xFFFF : total), o->data.sc_major_every);
}
static inline void lv_scale_set_major_tick_every(lv_obj_t *o, uint32_t nth) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && o && o->type == OE_UI_TYPE_SCALE)
        oe_ui_scale_set_ticks(ctx, o, o->data.sc_ticks, (uint16_t)(nth > 0xFFFF ? 0xFFFF : nth));
}
static inline void lv_scale_set_label_show(lv_obj_t *o, bool show) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && o && o->type == OE_UI_TYPE_SCALE) oe_ui_scale_set_labels(ctx, o, show, o->data.sc_text);
}
static inline void lv_scale_set_text_src(lv_obj_t *o, const char *txt_src[]) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && o && o->type == OE_UI_TYPE_SCALE) oe_ui_scale_set_labels(ctx, o, o->data.sc_labels, txt_src);
}
static inline void lv_scale_set_range(lv_obj_t *o, int32_t min, int32_t max) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && o) oe_ui_scale_set_range(ctx, o, min, max);
}
static inline void lv_scale_set_angle_range(lv_obj_t *o, uint32_t angle) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && o && o->type == OE_UI_TYPE_SCALE) oe_ui_scale_set_angles(ctx, o, (uint16_t)angle, o->data.sc_rot);
}
static inline void lv_scale_set_rotation(lv_obj_t *o, int32_t rotation) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && o && o->type == OE_UI_TYPE_SCALE)
        oe_ui_scale_set_angles(ctx, o, o->data.sc_angle, (int16_t)(((rotation % 360) + 360) % 360));
}
// Drawing order options: the oe scale always draws main line, sections, ticks, labels, needles
static inline void lv_scale_set_post_draw(lv_obj_t *o, bool en) { (void)o; (void)en; }
static inline void lv_scale_set_draw_ticks_on_top(lv_obj_t *o, bool en) { (void)o; (void)en; }
static inline lv_scale_mode_t lv_scale_get_mode(const lv_obj_t *o) { return o ? (lv_scale_mode_t)o->data.sc_mode : LV_SCALE_MODE_HORIZONTAL_BOTTOM; }
static inline int32_t lv_scale_get_total_tick_count(const lv_obj_t *o) { return o ? o->data.sc_ticks : 0; }
static inline int32_t lv_scale_get_major_tick_every(const lv_obj_t *o) { return o ? o->data.sc_major_every : 0; }
static inline bool    lv_scale_get_label_show(const lv_obj_t *o) { return o ? o->data.sc_labels : false; }
static inline uint32_t lv_scale_get_angle_range(const lv_obj_t *o) { return o ? o->data.sc_angle : 0; }
static inline int32_t lv_scale_get_rotation(const lv_obj_t *o) { return o ? o->data.sc_rot : 0; }
static inline int32_t lv_scale_get_range_min_value(const lv_obj_t *o) { return o ? o->data.min_val : 0; }
static inline int32_t lv_scale_get_range_max_value(const lv_obj_t *o) { return o ? o->data.max_val : 0; }

// Sections (up to OE_UI_SCALE_MAX_SECTIONS per scale; NULL when full)
static inline lv_scale_section_t *lv_scale_add_section(lv_obj_t *o) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    return ctx ? oe_ui_scale_add_section(ctx, o) : NULL;
}
static inline void lv_scale_set_section_range(lv_obj_t *o, lv_scale_section_t *sec, int32_t min, int32_t max) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !o || !sec) return;
    sec->min = min;
    sec->max = max;
    oe_ui_scale_refresh(ctx, o);
}
static inline void lv_scale_section_set_range(lv_scale_section_t *sec, int32_t min, int32_t max) { // LVGL 9.0-9.2
    lv_scale_set_section_range(oe_ui_scale_owner_of(sec), sec, min, max);
}

// Needles. A line needle is an lv_line child of the scale; its points are set here (from the
// centre, `needle_length` px long; for linear scales, across the ticks at the value).
static inline void lv_scale_set_line_needle_value(lv_obj_t *o, lv_obj_t *line, int32_t needle_length, int32_t value) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !o || !line || o->type != OE_UI_TYPE_SCALE || line->type != OE_UI_TYPE_LINE) return;
    int cx, cy, r, x0, y0, x1, y1;
    oe_ui_scale_center(o, &cx, &cy, &r);
    if (o->data.sc_mode == OE_UI_SCALE_ROUND_INNER || o->data.sc_mode == OE_UI_SCALE_ROUND_OUTER) {
        int len = needle_length > 0 && needle_length < r ? (int)needle_length : r;
        x0 = cx; y0 = cy;
        oe_ui_scale_value_point(o, value, len, &x1, &y1, NULL);
    } else {
        oe_ui_scale_value_point(o, value, 0, &x0, &y0, NULL);
        oe_ui_scale_value_point(o, value, (int)needle_length, &x1, &y1, NULL);
    }
    oe_ui_set_pos(ctx, line, 0, 0);
    line->data.line_own[0].x = x0 - o->abs_x; line->data.line_own[0].y = y0 - o->abs_y;
    line->data.line_own[1].x = x1 - o->abs_x; line->data.line_own[1].y = y1 - o->abs_y;
    oe_ui_line_set_points(ctx, line, line->data.line_own, 2);
}
// An image needle points right at 0 degrees; it is placed with its pivot on the scale's centre
static inline void lv_scale_set_image_needle_value(lv_obj_t *o, lv_obj_t *img, int32_t value) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !o || !img || o->type != OE_UI_TYPE_SCALE || img->type != OE_UI_TYPE_IMAGE || !img->data.img_src) return;
    int cx, cy, angle;
    oe_ui_scale_center(o, &cx, &cy, NULL);
    oe_ui_scale_value_point(o, value, 0, NULL, NULL, &angle);
    int px = img->data.img_pivot_x == OE_UI_IMG_PIVOT_CENTER ? img->data.img_src->header.w / 2 : img->data.img_pivot_x;
    int py = img->data.img_pivot_y == OE_UI_IMG_PIVOT_CENTER ? img->data.img_src->header.h / 2 : img->data.img_pivot_y;
    oe_ui_image_set_align(ctx, img, OE_UI_IMG_ALIGN_TOP_LEFT);
    oe_ui_set_pos(ctx, img, (int16_t)(cx - o->abs_x - px), (int16_t)(cy - o->abs_y - py));
    oe_ui_image_set_pivot(ctx, img, (int16_t)px, (int16_t)py);
    oe_ui_image_set_rotation(ctx, img, (int16_t)(angle * 10));
}

// LVGL 8 lv_meter: one scale per meter (lv_meter_add_scale returns it), drawn by the same widget
typedef struct oe_lv_meter_scale_s lv_meter_scale_t; // Opaque: it is the meter object itself
typedef oe_ui_scale_ind_t lv_meter_indicator_t;
static inline lv_obj_t *lv_meter_create(lv_obj_t *parent) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    lv_obj_t *o = ctx ? oe_ui_scale_create(ctx, parent) : NULL;
    if (!o) return NULL;
    oe_ui_set_size(ctx, o, 200, 200);
    o->data.sc_mode   = OE_UI_SCALE_ROUND_INNER;
    o->data.sc_labels = true;
    o->data.sc_cap    = true;
    o->data.sc_main_w = 0; // LVGL 8 meters have no main arc, only ticks
    o->style.has_bg   = true;
    o->style.border_width = 2;
    return o;
}
static inline lv_meter_scale_t *lv_meter_add_scale(lv_obj_t *o) { return (lv_meter_scale_t *)o; }
static inline void lv_meter_set_scale_ticks(lv_obj_t *o, lv_meter_scale_t *sc, uint16_t cnt, uint16_t width,
                                            uint16_t len, lv_color_t color) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    (void)sc;
    if (!ctx || !o || o->type != OE_UI_TYPE_SCALE) return;
    o->data.sc_ticks = cnt;
    o->data.sc_minor_w = (uint8_t)width;
    o->data.sc_minor_len = (uint8_t)len;
    o->data.sc_minor_col = color;
    oe_ui_invalidate(ctx, o);
}
static inline void lv_meter_set_scale_major_ticks(lv_obj_t *o, lv_meter_scale_t *sc, uint16_t nth, uint16_t width,
                                                  uint16_t len, lv_color_t color, int16_t label_gap) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    (void)sc;
    if (!ctx || !o || o->type != OE_UI_TYPE_SCALE) return;
    o->data.sc_major_every = nth;
    o->data.sc_major_w = (uint8_t)width;
    o->data.sc_major_len = (uint8_t)len;
    o->style.accent_color = color;
    o->data.sc_label_gap = (int8_t)label_gap;
    oe_ui_invalidate(ctx, o);
}
static inline void lv_meter_set_scale_range(lv_obj_t *o, lv_meter_scale_t *sc, int32_t min, int32_t max,
                                            uint32_t angle_range, uint32_t rotation) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    (void)sc;
    if (!ctx || !o) return;
    oe_ui_scale_set_range(ctx, o, min, max);
    oe_ui_scale_set_angles(ctx, o, (uint16_t)angle_range, (int16_t)(rotation % 360));
}
static inline lv_meter_indicator_t *lv_meter_add_arc(lv_obj_t *o, lv_meter_scale_t *sc, uint16_t width,
                                                     lv_color_t color, int16_t r_mod) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    (void)sc;
    lv_meter_indicator_t *in = ctx ? oe_ui_scale_add_indicator(ctx, o, OE_UI_SCALE_IND_ARC) : NULL;
    if (in) { in->width = (uint8_t)width; in->color = color; in->r_mod = r_mod; }
    return in;
}
static inline lv_meter_indicator_t *lv_meter_add_scale_lines(lv_obj_t *o, lv_meter_scale_t *sc, lv_color_t color_start,
                                                             lv_color_t color_end, bool local, int16_t width_mod) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    (void)sc;
    lv_meter_indicator_t *in = ctx ? oe_ui_scale_add_indicator(ctx, o, OE_UI_SCALE_IND_TICK_COLOR) : NULL;
    if (in) {
        in->color = color_start; in->color_end = color_end; in->local = local;
        in->width = (uint8_t)(width_mod < 0 ? 0 : width_mod);
    }
    return in;
}
static inline lv_meter_indicator_t *lv_meter_add_needle_line(lv_obj_t *o, lv_meter_scale_t *sc, uint16_t width,
                                                             lv_color_t color, int16_t r_mod) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    (void)sc;
    lv_meter_indicator_t *in = ctx ? oe_ui_scale_add_indicator(ctx, o, OE_UI_SCALE_IND_NEEDLE_LINE) : NULL;
    if (in) { in->width = (uint8_t)width; in->color = color; in->r_mod = r_mod; }
    return in;
}
static inline void oe_lv_meter_update_img(lv_obj_t *o, lv_meter_indicator_t *in) {
    if (in && in->type == OE_UI_SCALE_IND_NEEDLE_IMG && in->img) lv_scale_set_image_needle_value(o, in->img, in->end);
}
static inline lv_meter_indicator_t *lv_meter_add_needle_img(lv_obj_t *o, lv_meter_scale_t *sc, const void *src,
                                                            lv_coord_t pivot_x, lv_coord_t pivot_y) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    (void)sc;
    lv_meter_indicator_t *in = ctx ? oe_ui_scale_add_indicator(ctx, o, OE_UI_SCALE_IND_NEEDLE_IMG) : NULL;
    if (!in) return NULL;
    in->img = oe_ui_image_create(ctx, o); // The needle is an image child rotated about its pivot
    if (in->img) {
        oe_ui_image_set_src(ctx, in->img, oe_lv_img_src_dsc(src));
        oe_ui_image_set_pivot(ctx, in->img, (int16_t)pivot_x, (int16_t)pivot_y);
        oe_lv_meter_update_img(o, in);
    }
    return in;
}
static inline void lv_meter_set_indicator_value(lv_obj_t *o, lv_meter_indicator_t *in, int32_t value) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !o || !in) return;
    oe_ui_scale_set_indicator_value(ctx, o, in, value, value);
    oe_lv_meter_update_img(o, in);
}
static inline void lv_meter_set_indicator_start_value(lv_obj_t *o, lv_meter_indicator_t *in, int32_t value) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && o && in) oe_ui_scale_set_indicator_value(ctx, o, in, value, in->end);
}
static inline void lv_meter_set_indicator_end_value(lv_obj_t *o, lv_meter_indicator_t *in, int32_t value) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !o || !in) return;
    oe_ui_scale_set_indicator_value(ctx, o, in, in->start, value);
    oe_lv_meter_update_img(o, in);
}

// ----------------------------------------------------------------------------
// LVGL Pro parity Phase 2, M5: list, msgbox, menu (built from scroll, buttons, labels, modal;
// oe_lvgl_list.cpp / oe_lvgl_msgbox.cpp / oe_lvgl_menu.cpp, each linked only when used)
// ----------------------------------------------------------------------------
lv_obj_t   *lv_list_create(lv_obj_t *parent);
lv_obj_t   *lv_list_add_text(lv_obj_t *list, const char *txt);
lv_obj_t   *lv_list_add_button(lv_obj_t *list, const void *icon, const char *txt);
const char *lv_list_get_button_text(lv_obj_t *list, lv_obj_t *btn);
void        lv_list_set_button_text(lv_obj_t *list, lv_obj_t *btn, const char *txt);
static inline lv_obj_t *lv_list_add_btn(lv_obj_t *list, const void *icon, const char *txt) { // LVGL 8
    return lv_list_add_button(list, icon, txt);
}
static inline const char *lv_list_get_btn_text(lv_obj_t *list, lv_obj_t *btn) { return lv_list_get_button_text(list, btn); }

// msgbox: LVGL 9 lv_msgbox_create(parent) + builders, LVGL 8 lv_msgbox_create(parent, title,
// txt, btn_txts, add_close_btn). parent == NULL: modal over the active screen.
#ifndef LV_BTNMATRIX_BTN_NONE
#define LV_BTNMATRIX_BTN_NONE 0xFFFF
#endif
lv_obj_t *oe_lv_msgbox_create1(lv_obj_t *parent);
lv_obj_t *oe_lv_msgbox_create5(lv_obj_t *parent, const char *title, const char *txt,
                               const char *btn_txts[], bool add_close_btn);
#define OE_LV_MSGBOX_PICK(_1, _2, _3, _4, _5, NAME, ...) NAME
#define lv_msgbox_create(...) \
    OE_LV_MSGBOX_PICK(__VA_ARGS__, oe_lv_msgbox_create5, oe_lv_msgbox_create4_invalid, \
                      oe_lv_msgbox_create3_invalid, oe_lv_msgbox_create2_invalid, oe_lv_msgbox_create1, 0)(__VA_ARGS__)
lv_obj_t   *lv_msgbox_add_title(lv_obj_t *mb, const char *title);
lv_obj_t   *lv_msgbox_add_header_button(lv_obj_t *mb, const void *icon);
lv_obj_t   *lv_msgbox_add_text(lv_obj_t *mb, const char *text);
lv_obj_t   *lv_msgbox_add_footer_button(lv_obj_t *mb, const char *text);
lv_obj_t   *lv_msgbox_add_close_button(lv_obj_t *mb);
lv_obj_t   *lv_msgbox_get_header(lv_obj_t *mb);
lv_obj_t   *lv_msgbox_get_footer(lv_obj_t *mb);
lv_obj_t   *lv_msgbox_get_content(lv_obj_t *mb);
lv_obj_t   *lv_msgbox_get_title(lv_obj_t *mb);
lv_obj_t   *lv_msgbox_get_text(lv_obj_t *mb);      // LVGL 8: the first text line
lv_obj_t   *lv_msgbox_get_close_btn(lv_obj_t *mb); // LVGL 8
static inline lv_obj_t *lv_msgbox_get_btns(lv_obj_t *mb) { return lv_msgbox_get_footer(mb); } // LVGL 8
uint16_t    lv_msgbox_get_active_btn(lv_obj_t *mb);      // LVGL 8
const char *lv_msgbox_get_active_btn_text(lv_obj_t *mb); // LVGL 8
void        lv_msgbox_close(lv_obj_t *mb);
void        lv_msgbox_close_async(lv_obj_t *mb);

// menu
typedef enum { LV_MENU_HEADER_TOP_FIXED = 0, LV_MENU_HEADER_TOP_UNFIXED, LV_MENU_HEADER_BOTTOM_FIXED } lv_menu_mode_header_t;
typedef enum { LV_MENU_ROOT_BACK_BUTTON_DISABLED = 0, LV_MENU_ROOT_BACK_BUTTON_ENABLED } lv_menu_mode_root_back_button_t;
#define LV_MENU_ROOT_BACK_BTN_DISABLED LV_MENU_ROOT_BACK_BUTTON_DISABLED // LVGL 8
#define LV_MENU_ROOT_BACK_BTN_ENABLED  LV_MENU_ROOT_BACK_BUTTON_ENABLED
typedef lv_menu_mode_root_back_button_t lv_menu_mode_root_back_btn_t;
lv_obj_t *lv_menu_create(lv_obj_t *parent);
lv_obj_t *lv_menu_page_create(lv_obj_t *menu, const char *title);
void      lv_menu_set_page_title(lv_obj_t *page, const char *title);
static inline void lv_menu_set_page_title_static(lv_obj_t *page, const char *title) { lv_menu_set_page_title(page, title); }
lv_obj_t *lv_menu_cont_create(lv_obj_t *parent);
lv_obj_t *lv_menu_section_create(lv_obj_t *parent);
lv_obj_t *lv_menu_separator_create(lv_obj_t *parent);
void      lv_menu_set_page(lv_obj_t *menu, lv_obj_t *page);
void      lv_menu_set_sidebar_page(lv_obj_t *menu, lv_obj_t *page);
void      lv_menu_set_load_page_event(lv_obj_t *menu, lv_obj_t *obj, lv_obj_t *page);
void      lv_menu_clear_history(lv_obj_t *menu);
void      lv_menu_set_mode_root_back_button(lv_obj_t *menu, lv_menu_mode_root_back_button_t mode);
static inline void lv_menu_set_mode_root_back_btn(lv_obj_t *menu, lv_menu_mode_root_back_button_t mode) {
    lv_menu_set_mode_root_back_button(menu, mode);
}
void      lv_menu_set_mode_header(lv_obj_t *menu, lv_menu_mode_header_t mode);
lv_obj_t *lv_menu_get_cur_main_page(lv_obj_t *menu);
lv_obj_t *lv_menu_get_cur_sidebar_page(lv_obj_t *menu);
lv_obj_t *lv_menu_get_main_header(lv_obj_t *menu);
lv_obj_t *lv_menu_get_main_header_back_button(lv_obj_t *menu);
static inline lv_obj_t *lv_menu_get_main_header_back_btn(lv_obj_t *menu) { return lv_menu_get_main_header_back_button(menu); }
lv_obj_t *lv_menu_get_sidebar_header(lv_obj_t *menu);
lv_obj_t *lv_menu_get_sidebar_header_back_button(lv_obj_t *menu);
static inline lv_obj_t *lv_menu_get_sidebar_header_back_btn(lv_obj_t *menu) { return lv_menu_get_sidebar_header_back_button(menu); }
bool      lv_menu_back_button_is_root(lv_obj_t *menu, lv_obj_t *obj);
static inline bool lv_menu_back_btn_is_root(lv_obj_t *menu, lv_obj_t *obj) { return lv_menu_back_button_is_root(menu, obj); }

// ----------------------------------------------------------------------------
// LVGL Pro parity Phase 2, M4: lv_roller (option picker; LVGL 8 and 9)
// ----------------------------------------------------------------------------
typedef enum { LV_ROLLER_MODE_NORMAL = 0, LV_ROLLER_MODE_INFINITE } lv_roller_mode_t;
static inline lv_obj_t *lv_roller_create(lv_obj_t *parent) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    return ctx ? oe_ui_picker_create(ctx, parent) : NULL;
}
static inline void lv_roller_set_options(lv_obj_t *o, const char *options, lv_roller_mode_t mode) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && o) oe_ui_picker_set_options(ctx, o, options, mode == LV_ROLLER_MODE_INFINITE);
}
static inline void lv_roller_set_selected(lv_obj_t *o, uint32_t sel_opt, lv_anim_enable_t anim) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && o) oe_ui_picker_set_selected(ctx, o, sel_opt, anim == LV_ANIM_ON);
}
static inline bool lv_roller_set_selected_str(lv_obj_t *o, const char *sel_opt, lv_anim_enable_t anim) {
    if (!o || !sel_opt) return false;
    char buf[96];
    for (uint32_t i = 0, n = oe_ui_picker_get_count(o); i < n; i++) {
        oe_ui_picker_get_option_str(o, i, buf, sizeof(buf));
        if (strcmp(buf, sel_opt) == 0) { lv_roller_set_selected(o, i, anim); return true; }
    }
    return false;
}
static inline void lv_roller_set_visible_row_count(lv_obj_t *o, uint32_t rows) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && o) oe_ui_picker_set_visible_rows(ctx, o, (uint8_t)(rows > 255 ? 255 : rows));
}
static inline uint32_t lv_roller_get_selected(const lv_obj_t *o) { return oe_ui_picker_get_selected(o); }
static inline void lv_roller_get_selected_str(const lv_obj_t *o, char *buf, uint32_t buf_size) {
    oe_ui_picker_get_option_str(o, oe_ui_picker_get_selected(o), buf, buf_size);
}
static inline const char *lv_roller_get_options(const lv_obj_t *o) { return oe_ui_picker_get_options(o); }
static inline uint32_t lv_roller_get_option_count(const lv_obj_t *o) { return oe_ui_picker_get_count(o); }
static inline uint16_t lv_roller_get_option_cnt(const lv_obj_t *o) { return (uint16_t)oe_ui_picker_get_count(o); } // LVGL 8
// Row spacing (LVGL `text_line_space`) of a roller
static inline void lv_obj_set_style_text_line_space(lv_obj_t *o, int32_t space, lv_style_selector_t sel) {
    (void)sel;
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !o || o->type != OE_UI_TYPE_PICKER) return;
    o->data.pk_line_space = (int8_t)(space < 0 ? 0 : (space > 100 ? 100 : space));
    oe_ui_picker_set_visible_rows(ctx, o, o->data.pk_rows); // Refit the height
    oe_ui_invalidate(ctx, o);
}

// ----------------------------------------------------------------------------
// LVGL Pro parity Phase 2, M6: tileview and tabview (SM-17). With a back surface
// (oe_lvgl_bind_display(front, back)) swipes composite the two surfaces straight to the panel.
// ----------------------------------------------------------------------------
typedef uint8_t lv_dir_t;
#define LV_DIR_NONE   OE_UI_DIR_NONE
#define LV_DIR_LEFT   OE_UI_DIR_LEFT
#define LV_DIR_RIGHT  OE_UI_DIR_RIGHT
#define LV_DIR_TOP    OE_UI_DIR_TOP
#define LV_DIR_BOTTOM OE_UI_DIR_BOTTOM
#define LV_DIR_HOR    OE_UI_DIR_HOR
#define LV_DIR_VER    OE_UI_DIR_VER
#define LV_DIR_ALL    OE_UI_DIR_ALL
static inline lv_obj_t *lv_tileview_create(lv_obj_t *parent) { // LVGL: fills its parent
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx) return NULL;
    int16_t w = parent ? parent->w : ctx->dirty.width, h = parent ? parent->h : ctx->dirty.height;
    return oe_ui_tileview_create(ctx, parent, w, h);
}
static inline lv_obj_t *lv_tileview_add_tile(lv_obj_t *tv, uint8_t col_id, uint8_t row_id, lv_dir_t dir) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    return ctx ? oe_ui_tileview_add_tile(ctx, tv, col_id, row_id, dir, false) : NULL;
}
static inline void lv_tileview_set_tile_by_index(lv_obj_t *tv, uint32_t col_id, uint32_t row_id, lv_anim_enable_t anim) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx) oe_ui_tileview_set_tile(ctx, tv, (uint8_t)col_id, (uint8_t)row_id, anim == LV_ANIM_ON);
}
static inline void lv_tileview_set_tile(lv_obj_t *tv, lv_obj_t *tile, lv_anim_enable_t anim) {
    if (tile) lv_tileview_set_tile_by_index(tv, (uint32_t)tile->data.min_val, (uint32_t)tile->data.max_val, anim);
}
static inline lv_obj_t *lv_tileview_get_tile_active(lv_obj_t *tv) { return oe_ui_tileview_get_active(tv); }
// LVGL 8 names
static inline void lv_obj_set_tile(lv_obj_t *tv, lv_obj_t *tile, lv_anim_enable_t anim) { lv_tileview_set_tile(tv, tile, anim); }
static inline void lv_obj_set_tile_id(lv_obj_t *tv, uint32_t col_id, uint32_t row_id, lv_anim_enable_t anim) {
    lv_tileview_set_tile_by_index(tv, col_id, row_id, anim);
}
static inline lv_obj_t *lv_tileview_get_tile_act(lv_obj_t *tv) { return oe_ui_tileview_get_active(tv); }

// tabview (oe_lvgl_tabview.cpp): LVGL 9 lv_tabview_create(parent), LVGL 8
// lv_tabview_create(parent, tab_pos, tab_size). A tab bar of buttons over a tileview of
// scrollable pages; swiping the pages or tapping a button changes tab (VALUE_CHANGED).
lv_obj_t *oe_lv_tabview_create1(lv_obj_t *parent);
lv_obj_t *oe_lv_tabview_create3(lv_obj_t *parent, lv_dir_t tab_pos, int32_t tab_size);
#define OE_LV_TABVIEW_PICK(_1, _2, _3, NAME, ...) NAME
#define lv_tabview_create(...) \
    OE_LV_TABVIEW_PICK(__VA_ARGS__, oe_lv_tabview_create3, oe_lv_tabview_create2_invalid, oe_lv_tabview_create1, 0)(__VA_ARGS__)
lv_obj_t *lv_tabview_add_tab(lv_obj_t *tv, const char *name);
void      lv_tabview_rename_tab(lv_obj_t *tv, uint32_t idx, const char *new_name);
void      lv_tabview_set_active(lv_obj_t *tv, uint32_t idx, lv_anim_enable_t anim);
uint32_t  lv_tabview_get_tab_active(lv_obj_t *tv);
uint32_t  lv_tabview_get_tab_count(lv_obj_t *tv);
lv_obj_t *lv_tabview_get_content(lv_obj_t *tv);
lv_obj_t *lv_tabview_get_tab_bar(lv_obj_t *tv);
void      lv_tabview_set_tab_bar_position(lv_obj_t *tv, lv_dir_t dir);
void      lv_tabview_set_tab_bar_size(lv_obj_t *tv, int32_t size);
static inline void      lv_tabview_set_act(lv_obj_t *tv, uint32_t idx, lv_anim_enable_t anim) { lv_tabview_set_active(tv, idx, anim); } // LVGL 8
static inline uint16_t  lv_tabview_get_tab_act(lv_obj_t *tv) { return (uint16_t)lv_tabview_get_tab_active(tv); }       // LVGL 8
static inline lv_obj_t *lv_tabview_get_tab_btns(lv_obj_t *tv) { return lv_tabview_get_tab_bar(tv); }                   // LVGL 8

// ----------------------------------------------------------------------------
// LVGL Pro parity Phase 2, M7: button matrix, spinbox, table (one object each; oe_ui_grid.cpp)
// ----------------------------------------------------------------------------
typedef uint32_t lv_buttonmatrix_ctrl_t; // LVGL 9 values (bits 0-3 = width units)
#define LV_BUTTONMATRIX_CTRL_HIDDEN     OE_UI_BM_CTRL_HIDDEN
#define LV_BUTTONMATRIX_CTRL_NO_REPEAT  OE_UI_BM_CTRL_NO_REPEAT
#define LV_BUTTONMATRIX_CTRL_DISABLED   OE_UI_BM_CTRL_DISABLED
#define LV_BUTTONMATRIX_CTRL_CHECKABLE  OE_UI_BM_CTRL_CHECKABLE
#define LV_BUTTONMATRIX_CTRL_CHECKED    OE_UI_BM_CTRL_CHECKED
#define LV_BUTTONMATRIX_CTRL_CLICK_TRIG OE_UI_BM_CTRL_CLICK_TRIG
#define LV_BUTTONMATRIX_CTRL_POPOVER    OE_UI_BM_CTRL_POPOVER
#define LV_BUTTONMATRIX_CTRL_RECOLOR    OE_UI_BM_CTRL_RECOLOR
#define LV_BUTTONMATRIX_BUTTON_NONE     OE_UI_BM_NONE
static inline lv_obj_t *lv_buttonmatrix_create(lv_obj_t *parent) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    return ctx ? oe_ui_btnmatrix_create(ctx, parent) : NULL;
}
static inline void lv_buttonmatrix_set_map(lv_obj_t *o, const char *const map[]) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx) oe_ui_btnmatrix_set_map(ctx, o, map);
}
static inline const char *const *lv_buttonmatrix_get_map(const lv_obj_t *o) {
    return (o && o->type == OE_UI_TYPE_BTNMATRIX) ? o->data.bm_map : NULL;
}
static inline void lv_buttonmatrix_set_button_ctrl(lv_obj_t *o, uint32_t id, lv_buttonmatrix_ctrl_t ctrl) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx) oe_ui_btnmatrix_set_ctrl(ctx, o, (uint16_t)id, (uint16_t)ctrl, true);
}
static inline void lv_buttonmatrix_clear_button_ctrl(lv_obj_t *o, uint32_t id, lv_buttonmatrix_ctrl_t ctrl) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx) oe_ui_btnmatrix_set_ctrl(ctx, o, (uint16_t)id, (uint16_t)ctrl, false);
}
static inline void lv_buttonmatrix_set_button_ctrl_all(lv_obj_t *o, lv_buttonmatrix_ctrl_t ctrl) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx) oe_ui_btnmatrix_set_ctrl_all(ctx, o, (uint16_t)ctrl, true);
}
static inline void lv_buttonmatrix_clear_button_ctrl_all(lv_obj_t *o, lv_buttonmatrix_ctrl_t ctrl) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx) oe_ui_btnmatrix_set_ctrl_all(ctx, o, (uint16_t)ctrl, false);
}
static inline void lv_buttonmatrix_set_ctrl_map(lv_obj_t *o, const lv_buttonmatrix_ctrl_t ctrl_map[]) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !ctrl_map) return;
    uint16_t n = oe_ui_btnmatrix_count(o);
    for (uint16_t i = 0; i < n; i++) {
        oe_ui_btnmatrix_set_ctrl(ctx, o, i, 0xFFFF, false);
        oe_ui_btnmatrix_set_ctrl(ctx, o, i, (uint16_t)ctrl_map[i], true);
    }
}
static inline void lv_buttonmatrix_set_button_width(lv_obj_t *o, uint32_t id, uint32_t width) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx) oe_ui_btnmatrix_set_width(ctx, o, (uint16_t)id, (uint8_t)width);
}
static inline void lv_buttonmatrix_set_one_checked(lv_obj_t *o, bool en) {
    if (o && o->type == OE_UI_TYPE_BTNMATRIX) o->data.bm_one_check = en;
}
static inline bool lv_buttonmatrix_get_one_checked(const lv_obj_t *o) {
    return o && o->type == OE_UI_TYPE_BTNMATRIX && o->data.bm_one_check;
}
static inline void lv_buttonmatrix_set_selected_button(lv_obj_t *o, uint32_t id) {
    if (o && o->type == OE_UI_TYPE_BTNMATRIX) o->data.bm_selected = (uint16_t)id;
}
static inline uint32_t lv_buttonmatrix_get_selected_button(const lv_obj_t *o) {
    return (o && o->type == OE_UI_TYPE_BTNMATRIX) ? o->data.bm_selected : LV_BUTTONMATRIX_BUTTON_NONE;
}
static inline const char *lv_buttonmatrix_get_button_text(const lv_obj_t *o, uint32_t id) {
    return oe_ui_btnmatrix_text(o, (uint16_t)id);
}
static inline bool lv_buttonmatrix_has_button_ctrl(lv_obj_t *o, uint32_t id, lv_buttonmatrix_ctrl_t ctrl) {
    return (oe_ui_btnmatrix_get_ctrl(o, (uint16_t)id) & ctrl) == ctrl;
}
// LVGL 8: lv_btnmatrix_*, whose control flags sit one bit lower (width in bits 0-2)
typedef uint16_t lv_btnmatrix_ctrl_t;
#define LV_BTNMATRIX_CTRL_HIDDEN     0x0008
#define LV_BTNMATRIX_CTRL_NO_REPEAT  0x0010
#define LV_BTNMATRIX_CTRL_DISABLED   0x0020
#define LV_BTNMATRIX_CTRL_CHECKABLE  0x0040
#define LV_BTNMATRIX_CTRL_CHECKED    0x0080
#define LV_BTNMATRIX_CTRL_CLICK_TRIG 0x0100
#define LV_BTNMATRIX_CTRL_POPOVER    0x0200
#define LV_BTNMATRIX_CTRL_RECOLOR    0x0400
static inline uint16_t oe_lv_btnm_ctrl8(uint32_t c) { return (uint16_t)((c & 0x7u) | ((c & 0x7F8u) << 1)); }
static inline lv_obj_t *lv_btnmatrix_create(lv_obj_t *parent) { return lv_buttonmatrix_create(parent); }
static inline void lv_btnmatrix_set_map(lv_obj_t *o, const char *map[]) { lv_buttonmatrix_set_map(o, (const char *const *)map); }
static inline const char **lv_btnmatrix_get_map(const lv_obj_t *o) { return (const char **)lv_buttonmatrix_get_map(o); }
static inline void lv_btnmatrix_set_btn_ctrl(lv_obj_t *o, uint16_t id, lv_btnmatrix_ctrl_t c) { lv_buttonmatrix_set_button_ctrl(o, id, oe_lv_btnm_ctrl8(c)); }
static inline void lv_btnmatrix_clear_btn_ctrl(lv_obj_t *o, uint16_t id, lv_btnmatrix_ctrl_t c) { lv_buttonmatrix_clear_button_ctrl(o, id, oe_lv_btnm_ctrl8(c)); }
static inline void lv_btnmatrix_set_btn_ctrl_all(lv_obj_t *o, lv_btnmatrix_ctrl_t c) { lv_buttonmatrix_set_button_ctrl_all(o, oe_lv_btnm_ctrl8(c)); }
static inline void lv_btnmatrix_clear_btn_ctrl_all(lv_obj_t *o, lv_btnmatrix_ctrl_t c) { lv_buttonmatrix_clear_button_ctrl_all(o, oe_lv_btnm_ctrl8(c)); }
static inline void lv_btnmatrix_set_ctrl_map(lv_obj_t *o, const lv_btnmatrix_ctrl_t ctrl_map[]) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !ctrl_map) return;
    uint16_t n = oe_ui_btnmatrix_count(o);
    for (uint16_t i = 0; i < n; i++) {
        oe_ui_btnmatrix_set_ctrl(ctx, o, i, 0xFFFF, false);
        oe_ui_btnmatrix_set_ctrl(ctx, o, i, oe_lv_btnm_ctrl8(ctrl_map[i]), true);
    }
}
static inline void lv_btnmatrix_set_btn_width(lv_obj_t *o, uint16_t id, uint8_t width) { lv_buttonmatrix_set_button_width(o, id, width); }
static inline void lv_btnmatrix_set_one_checked(lv_obj_t *o, bool en) { lv_buttonmatrix_set_one_checked(o, en); }
static inline bool lv_btnmatrix_get_one_checked(const lv_obj_t *o) { return lv_buttonmatrix_get_one_checked(o); }
static inline void lv_btnmatrix_set_selected_btn(lv_obj_t *o, uint16_t id) { lv_buttonmatrix_set_selected_button(o, id); }
static inline uint16_t lv_btnmatrix_get_selected_btn(const lv_obj_t *o) { return (uint16_t)lv_buttonmatrix_get_selected_button(o); }
static inline const char *lv_btnmatrix_get_btn_text(const lv_obj_t *o, uint16_t id) { return lv_buttonmatrix_get_button_text(o, id); }
static inline bool lv_btnmatrix_has_btn_ctrl(lv_obj_t *o, uint16_t id, lv_btnmatrix_ctrl_t c) { return lv_buttonmatrix_has_button_ctrl(o, id, oe_lv_btnm_ctrl8(c)); }

// Spinbox (LVGL 8 and 9). increment / decrement send LV_EVENT_VALUE_CHANGED; set_value does not.
static inline lv_obj_t *lv_spinbox_create(lv_obj_t *parent) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    return ctx ? oe_ui_spinbox_create(ctx, parent) : NULL;
}
static inline void lv_spinbox_set_value(lv_obj_t *o, int32_t v) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx) oe_ui_spinbox_set_value(ctx, o, v);
}
static inline void lv_spinbox_set_rollover(lv_obj_t *o, bool b) { if (o && o->type == OE_UI_TYPE_SPINBOX) o->data.sb_rollover = b; }
static inline void lv_spinbox_set_digit_format(lv_obj_t *o, uint32_t digit_count, uint32_t sep_pos) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx) oe_ui_spinbox_set_format(ctx, o, (uint8_t)digit_count, (uint8_t)sep_pos);
}
static inline void lv_spinbox_set_step(lv_obj_t *o, uint32_t step) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx) oe_ui_spinbox_set_step(ctx, o, (int32_t)step);
}
static inline void lv_spinbox_set_range(lv_obj_t *o, int32_t min, int32_t max) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx) oe_ui_spinbox_set_range(ctx, o, min, max);
}
static inline void lv_spinbox_set_cursor_pos(lv_obj_t *o, uint32_t pos) { // Digit from the right
    int32_t s = 1;
    while (pos-- > 0) s *= 10;
    lv_spinbox_set_step(o, (uint32_t)s);
}
static inline void lv_spinbox_set_pos(lv_obj_t *o, uint8_t pos) { lv_spinbox_set_cursor_pos(o, pos); } // LVGL 8.0
static inline void lv_spinbox_set_digit_step_direction(lv_obj_t *o, lv_dir_t dir) {
    if (o && o->type == OE_UI_TYPE_SPINBOX) o->data.sb_dir_left = dir == LV_DIR_LEFT;
}
static inline bool    lv_spinbox_get_rollover(lv_obj_t *o) { return o && o->type == OE_UI_TYPE_SPINBOX && o->data.sb_rollover; }
static inline int32_t lv_spinbox_get_value(lv_obj_t *o) { return o ? o->data.value : 0; }
static inline int32_t lv_spinbox_get_step(lv_obj_t *o) { return (o && o->type == OE_UI_TYPE_SPINBOX) ? o->data.sb_step : 0; }
static inline void lv_spinbox_step_next(lv_obj_t *o) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx) oe_ui_spinbox_move_cursor(ctx, o, 1);
}
static inline void lv_spinbox_step_prev(lv_obj_t *o) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx) oe_ui_spinbox_move_cursor(ctx, o, -1);
}
static inline void lv_spinbox_increment(lv_obj_t *o) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx) oe_ui_spinbox_step_value(ctx, o, 1, true);
}
static inline void lv_spinbox_decrement(lv_obj_t *o) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx) oe_ui_spinbox_step_value(ctx, o, -1, true);
}

// Table (LVGL 8 and 9). Cells are copied; the table sizes itself to its cells.
typedef uint8_t lv_table_cell_ctrl_t;
#define LV_TABLE_CELL_CTRL_MERGE_RIGHT OE_UI_TABLE_CTRL_MERGE_RIGHT
#define LV_TABLE_CELL_CTRL_TEXT_CROP   OE_UI_TABLE_CTRL_TEXT_CROP
#define LV_TABLE_CELL_CTRL_CUSTOM_1    0x10u
#define LV_TABLE_CELL_CTRL_CUSTOM_2    0x20u
#define LV_TABLE_CELL_CTRL_CUSTOM_3    0x40u
#define LV_TABLE_CELL_CTRL_CUSTOM_4    0x80u
#define LV_TABLE_CELL_NONE             OE_UI_TABLE_NONE
static inline lv_obj_t *lv_table_create(lv_obj_t *parent) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    return ctx ? oe_ui_table_create(ctx, parent) : NULL;
}
static inline void lv_table_set_cell_value(lv_obj_t *o, uint32_t row, uint32_t col, const char *txt) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx) oe_ui_table_set_cell(ctx, o, (uint16_t)row, (uint16_t)col, txt);
}
static inline void lv_table_set_cell_value_fmt(lv_obj_t *o, uint32_t row, uint32_t col, const char *fmt, ...) {
    char buf[128];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    lv_table_set_cell_value(o, row, col, buf);
}
static inline void lv_table_set_row_count(lv_obj_t *o, uint32_t n) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx) oe_ui_table_set_size(ctx, o, (uint16_t)n, oe_ui_table_cols(o));
}
static inline void lv_table_set_column_count(lv_obj_t *o, uint32_t n) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx) oe_ui_table_set_size(ctx, o, oe_ui_table_rows(o), (uint16_t)n);
}
static inline void lv_table_set_column_width(lv_obj_t *o, uint32_t col, int32_t w) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx) oe_ui_table_set_col_width(ctx, o, (uint16_t)col, (int16_t)w);
}
static inline void lv_table_add_cell_ctrl(lv_obj_t *o, uint32_t row, uint32_t col, lv_table_cell_ctrl_t ctrl) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx) oe_ui_table_set_cell_ctrl(ctx, o, (uint16_t)row, (uint16_t)col, ctrl, true);
}
static inline void lv_table_clear_cell_ctrl(lv_obj_t *o, uint32_t row, uint32_t col, lv_table_cell_ctrl_t ctrl) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx) oe_ui_table_set_cell_ctrl(ctx, o, (uint16_t)row, (uint16_t)col, ctrl, false);
}
static inline bool lv_table_has_cell_ctrl(lv_obj_t *o, uint32_t row, uint32_t col, lv_table_cell_ctrl_t ctrl) {
    return (oe_ui_table_get_cell_ctrl(o, (uint16_t)row, (uint16_t)col) & ctrl) == ctrl;
}
static inline const char *lv_table_get_cell_value(lv_obj_t *o, uint32_t row, uint32_t col) {
    return oe_ui_table_get_cell(o, (uint16_t)row, (uint16_t)col);
}
static inline uint32_t lv_table_get_row_count(lv_obj_t *o)    { return oe_ui_table_rows(o); }
static inline uint32_t lv_table_get_column_count(lv_obj_t *o) { return oe_ui_table_cols(o); }
static inline int32_t  lv_table_get_column_width(lv_obj_t *o, uint32_t col) { return oe_ui_table_col_width(o, (uint16_t)col); }
// LVGL 9 takes uint32_t *, LVGL 8 uint16_t *: the macro writes whichever width it is given
static inline void oe_lv_table_selected(lv_obj_t *o, void *row, size_t row_sz, void *col, size_t col_sz) {
    uint16_t r, c;
    oe_ui_table_selected(o, &r, &c);
    uint32_t r32 = r == OE_UI_TABLE_NONE ? 0xFFFFFFFFu : r, c32 = c == OE_UI_TABLE_NONE ? 0xFFFFFFFFu : c;
    if (row) { if (row_sz == 2) *(uint16_t *)row = r; else *(uint32_t *)row = r32; }
    if (col) { if (col_sz == 2) *(uint16_t *)col = c; else *(uint32_t *)col = c32; }
}
#define lv_table_get_selected_cell(obj, row, col) \
    oe_lv_table_selected((obj), (void *)(row), sizeof(*(row)), (void *)(col), sizeof(*(col)))
// LVGL 8 names
static inline void lv_table_set_row_cnt(lv_obj_t *o, uint16_t n) { lv_table_set_row_count(o, n); }
static inline void lv_table_set_col_cnt(lv_obj_t *o, uint16_t n) { lv_table_set_column_count(o, n); }
static inline void lv_table_set_col_width(lv_obj_t *o, uint16_t col, lv_coord_t w) { lv_table_set_column_width(o, col, w); }
static inline uint16_t lv_table_get_row_cnt(lv_obj_t *o) { return (uint16_t)lv_table_get_row_count(o); }
static inline uint16_t lv_table_get_col_cnt(lv_obj_t *o) { return (uint16_t)lv_table_get_column_count(o); }
static inline lv_coord_t lv_table_get_col_width(lv_obj_t *o, uint16_t col) { return (lv_coord_t)lv_table_get_column_width(o, col); }

// Bonus OE-native superpower accessible right from ported LVGL apps:
static inline void lv_oe_set_dither(oe_ui_dither_t mode) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx) oe_ui_set_global_dither(ctx, mode);
}
static inline void lv_oe_set_default_font(const lv_font_t *font) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx) oe_ui_set_default_font(ctx, font);
}

#ifdef __cplusplus
}
#endif

// Opt-in modular extensions (controlled via Kconfig CONFIG_OE_LVGL_EXT_* or -DOE_LVGL_EXT_*)
#include "oe_lvgl_ext.h"
