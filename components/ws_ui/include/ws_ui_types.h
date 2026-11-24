#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "ws_gfx_dirty.h"
#include "ws_cst9217_fsm.h"
#include "ws_fonts.h"

#ifdef __cplusplus
extern "C" {
#endif

// ============================================================================
// ws_ui — Bare-Metal LVGL-Comparable Retained-Mode UI/UX Library
// Designed for deterministic < 16 ms 60 FPS rendering & 0-frame idle on ESP32-S3
// ============================================================================

#define WS_UI_MAX_OBJECTS      64
#define WS_UI_MAX_CHILDREN     16
#define WS_UI_MAX_ANIMS        16
#define WS_UI_TEXT_MAX         40
#define WS_UI_CHART_MAX_PTS    32
#define WS_UI_DROPDOWN_MAX_OPT 6
#define WS_UI_DROPDOWN_OPT_LEN 20

// Ordered dithering style option (applicable per-widget or globally via ctx->dither_mode)
typedef enum {
    WS_UI_DITHER_INHERIT = 0, // Inherit global ctx->dither_mode
    WS_UI_DITHER_NONE,        // Force smooth solid fills
    WS_UI_DITHER_BAYER4,      // 4x4 ordered Bayer halftone pattern
    WS_UI_DITHER_BAYER4_GRAD, // 4x4 ordered Bayer vertical gradient halftone (dithercn style)
} ws_ui_dither_t;

// Portable RGB color (identical layout to ws_rgb_t)
typedef struct {
    uint8_t r, g, b;
} ws_ui_color_t;

static inline ws_ui_color_t ws_ui_rgb(uint8_t r, uint8_t g, uint8_t b) {
    ws_ui_color_t c = { r, g, b };
    return c;
}

static inline ws_ui_color_t ws_ui_hex(uint32_t hex) {
    ws_ui_color_t c = {
        (uint8_t)((hex >> 16) & 0xFF),
        (uint8_t)((hex >> 8) & 0xFF),
        (uint8_t)(hex & 0xFF),
    };
    return c;
}

// Widget types (12 LVGL-comparable primitives)
typedef enum {
    WS_UI_TYPE_SCREEN = 0,
    WS_UI_TYPE_CARD,        // Rounded container with optional gradient, border & flex layout
    WS_UI_TYPE_LABEL,       // 4-bit AA aligned text label
    WS_UI_TYPE_BUTTON,      // Tactile pill/rounded button (press, click, long-press, double-tap)
    WS_UI_TYPE_SWITCH,      // Animated spring toggle switch (OFF <-> ON)
    WS_UI_TYPE_CHECKBOX,    // Interactive checkbox + label
    WS_UI_TYPE_SLIDER,      // Horizontal scrubbable value slider
    WS_UI_TYPE_ARC,         // Circular rotary gauge & draggable dial knob
    WS_UI_TYPE_BAR,         // Smoothly animated progress / level meter
    WS_UI_TYPE_ROLLER,      // Mechanical rolling odometer counter
    WS_UI_TYPE_CHART,       // Ring-buffer telemetry bar/line sparkline
    WS_UI_TYPE_SCROLL,      // Inertial vertical scroll container with rubber-band bounce
    WS_UI_TYPE_TOAST,       // Auto-dismissing floating toast banner
    WS_UI_TYPE_MODAL,       // Centered modal dialog intercepting background input
    WS_UI_TYPE_DROPDOWN,    // Selectable dropdown pill + elevated popup option list
    WS_UI_TYPE_TEXT_INPUT,  // Editable text / password input field (opens built-in QWERTY)
    WS_UI_TYPE_KEYBOARD,    // Built-in round-AMOLED QWERTY + 123 keyboard overlay
} ws_ui_type_t;

// Widget state flags (LVGL-style bitmask)
enum {
    WS_UI_STATE_DEFAULT  = 0,
    WS_UI_STATE_PRESSED  = (1u << 0),
    WS_UI_STATE_CHECKED  = (1u << 1),
    WS_UI_STATE_DISABLED = (1u << 2),
    WS_UI_STATE_FOCUSED  = (1u << 3),
};

// Widget behavior flags
enum {
    WS_UI_FLAG_VISIBLE    = (1u << 0),
    WS_UI_FLAG_CLICKABLE  = (1u << 1),
    WS_UI_FLAG_DRAGGABLE  = (1u << 2),
    WS_UI_FLAG_CLIP_CHILD = (1u << 3),
    WS_UI_FLAG_HIDDEN     = (1u << 4),
    WS_UI_FLAG_MODAL_TRAP = (1u << 5), // Intercepts all pointer hits while visible
};

// Flex layout modes
typedef enum {
    WS_UI_LAYOUT_NONE = 0,
    WS_UI_LAYOUT_FLEX_COL,
    WS_UI_LAYOUT_FLEX_ROW,
} ws_ui_layout_t;

typedef enum {
    WS_UI_ALIGN_START = 0,
    WS_UI_ALIGN_CENTER,
    WS_UI_ALIGN_END,
    WS_UI_ALIGN_SPACE_BETWEEN,
} ws_ui_align_t;

typedef enum {
    WS_UI_TEXT_LEFT = 0,
    WS_UI_TEXT_CENTER,
    WS_UI_TEXT_RIGHT,
} ws_ui_text_align_t;

// Event codes
typedef enum {
    WS_UI_EV_PRESSED = 0,
    WS_UI_EV_RELEASED,
    WS_UI_EV_CLICKED,
    WS_UI_EV_LONG_PRESSED,
    WS_UI_EV_DOUBLE_CLICKED,
    WS_UI_EV_VALUE_CHANGED,
    WS_UI_EV_SCROLL,
    WS_UI_EV_DISMISSED,
} ws_ui_event_code_t;

// Screen transition animations
typedef enum {
    WS_UI_TRANS_NONE = 0,
    WS_UI_TRANS_SLIDE_LEFT,
    WS_UI_TRANS_SLIDE_RIGHT,
    WS_UI_TRANS_SLIDE_UP,
    WS_UI_TRANS_SLIDE_DOWN,
} ws_ui_trans_t;

// Style descriptor (zero heap allocation, copy-by-value)
typedef struct {
    ws_ui_color_t      bg_color;
    ws_ui_color_t      bg_grad_color;
    bool               has_bg;
    bool               has_grad;
    ws_ui_color_t      border_color;
    uint8_t            border_width;
    uint8_t            radius;
    ws_ui_color_t      text_color;
    ws_ui_color_t      accent_color;
    ws_ui_color_t      track_color;
    int8_t             pad_x;
    int8_t             pad_y;
    int8_t             gap;
    uint8_t            opacity;
    ws_ui_dither_t     dither;
    const ws_bm_font_t *font;
    ws_ui_text_align_t text_align;
} ws_ui_style_t;

typedef struct {
    ws_ui_color_t bg_canvas;
    ws_ui_color_t bg_card;
    ws_ui_color_t bg_card_elevated;
    ws_ui_color_t border;
    ws_ui_color_t primary;
    ws_ui_color_t secondary;
    ws_ui_color_t success;
    ws_ui_color_t warning;
    ws_ui_color_t danger;
    ws_ui_color_t text_primary;
    ws_ui_color_t text_muted;
    ws_ui_color_t track;
} ws_ui_theme_t;

struct ws_ui_obj_s;
typedef struct ws_ui_obj_s ws_ui_obj_t;

typedef struct {
    ws_ui_event_code_t code;
    ws_ui_obj_t       *target;
    int32_t            value;
    int16_t            x;
    int16_t            y;
    void              *user_data;
} ws_ui_event_t;

typedef void (*ws_ui_event_cb_t)(const ws_ui_event_t *ev);

// Explicit Pointer Capture & Gesture FSM (SM-7)
typedef enum {
    WS_UI_PTR_IDLE = 0,
    WS_UI_PTR_PRESSED,       // Finger down on target widget, < drag threshold
    WS_UI_PTR_DRAGGING,      // Interactive drag on slider/arc
    WS_UI_PTR_SCROLLING,     // Handed off to enclosing scroll container
} ws_ui_ptr_state_t;

// Widget-specific compact union payload (zero extra heap allocations)
typedef struct {
    char    text[WS_UI_TEXT_MAX];
    char    prev_text[WS_UI_TEXT_MAX]; // For WS_UI_TYPE_ROLLER mechanical roll
    float   roll_progress;             // 0..1
    int32_t value;
    int32_t min_val;
    int32_t max_val;
    float   anim_val;                  // Smoothed spring/tween display value (switch thumb, bar fill)
    float   anim_vel;                  // Spring velocity
    // Arc geometry
    int16_t arc_start_deg;
    int16_t arc_end_deg;
    uint8_t arc_thickness;
    // Scroll state
    float   scroll_y;
    float   scroll_vy;
    int16_t content_h;
    // Chart ring buffer
    float   chart_pts[WS_UI_CHART_MAX_PTS];
    uint8_t chart_count;
    uint8_t chart_head;
    float   chart_min;
    float   chart_max;
    float   chart_warn_val;
    // Toast auto-hide deadline
    int64_t expire_us;
    // Dropdown options (compact inline table)
    char    dd_options[WS_UI_DROPDOWN_MAX_OPT][WS_UI_DROPDOWN_OPT_LEN];
    uint8_t dd_count;
    uint8_t dd_selected;
    bool    dd_open;
    // Text input & keyboard fields
    char    placeholder[WS_UI_TEXT_MAX];
    bool    is_password;
    bool    kb_symbols; // false = A-Z, true = 0-9 & symbols
    ws_ui_obj_t *kb_target;
} ws_ui_data_t;

// Retained-mode UI object node
struct ws_ui_obj_s {
    bool           in_use;
    uint16_t       id;
    ws_ui_type_t   type;
    uint16_t       state;
    uint16_t       flags;

    // Local geometry (relative to parent content origin)
    int16_t        x, y, w, h;
    // Computed absolute screen coordinates & previous bounds for dirty invalidation
    int16_t        abs_x, abs_y;
    ws_gfx_rect_t  prev_bounds;
    bool           has_prev_bounds;

    // Flex container properties
    ws_ui_layout_t layout;
    ws_ui_align_t  align_main;
    ws_ui_align_t  align_cross;

    // Tree links (static child array -> zero heap fragmentation)
    ws_ui_obj_t   *parent;
    ws_ui_obj_t   *children[WS_UI_MAX_CHILDREN];
    uint8_t        child_count;

    // Styling & callback
    ws_ui_style_t    style;
    ws_ui_event_cb_t on_event;
    void            *user_data;

    // Widget payload
    ws_ui_data_t     data;
    bool             dirty;
};

// Generic property tween / spring animation slot
typedef enum {
    WS_UI_ANIM_EASE_OUT = 0,
    WS_UI_ANIM_LINEAR,
} ws_ui_anim_ease_t;

typedef struct {
    bool              active;
    ws_ui_obj_t      *target;
    float            *field_ptr;
    float             start_val;
    float             end_val;
    int64_t           start_us;
    int64_t           dur_us;
    ws_ui_anim_ease_t ease;
} ws_ui_anim_t;

// Main UI context (holds pool, input FSM, dirty tracker, theme, active screen)
typedef struct {
    ws_ui_obj_t        pool[WS_UI_MAX_OBJECTS];
    ws_ui_anim_t       anims[WS_UI_MAX_ANIMS];
    ws_ui_theme_t      theme;
    ws_ui_dither_t     dither_mode;  // Global default dither mode (NONE / BAYER4 / BAYER4_GRAD)
    const ws_bm_font_t *default_font; // Global default UI font (NULL -> ws_font_ui_15)
    ws_ui_obj_t       *active_screen;
    ws_ui_obj_t       *active_dropdown; // Currently open dropdown popup (traps hits)
    ws_ui_obj_t       *active_keyboard; // Built-in keyboard overlay (if open)

    // Pointer capture FSM state (SM-7)
    ws_ui_ptr_state_t  ptr_state;
    ws_ui_obj_t       *captured_obj;
    ws_ui_obj_t       *scroll_obj;
    int16_t            press_x;
    int16_t            press_y;
    int64_t            press_t_us;
    bool               long_press_fired;
    ws_ui_obj_t       *last_click_obj;
    int64_t            last_click_us;

    // Layout & dirty tracking
    bool               layout_dirty;
    ws_dirty_tracker_t dirty; // Portable dirty-rect tracker (mirrored to ws_gfx_surface_t)
} ws_ui_ctx_t;

#ifdef __cplusplus
}
#endif
