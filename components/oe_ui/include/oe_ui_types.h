// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "oe_gfx_dirty.h"
#include "oe_gfx.h" // oe_gfx_surface_t (tileview back surface, SM-17)
#include "oe_cst9217_fsm.h"
#include "oe_fonts.h"
#include "oe_text_bidi.h"
#ifdef ESP_PLATFORM
#include "sdkconfig.h" // CONFIG_OE_UI_MAX_ANIMS
#endif

#ifdef __cplusplus
extern "C" {
#endif

// ============================================================================
// oe_ui — Bare-Metal LVGL-Comparable Retained-Mode UI/UX Library
// Designed for deterministic < 16 ms 60 FPS rendering & 0-frame idle on ESP32-S3
// ============================================================================

// Widget pool (each object ~0.3 KB inside oe_ui_ctx_t, which the app places in PSRAM)
#ifndef OE_UI_MAX_OBJECTS
#ifdef CONFIG_OE_UI_MAX_OBJECTS
#define OE_UI_MAX_OBJECTS      CONFIG_OE_UI_MAX_OBJECTS
#else
#define OE_UI_MAX_OBJECTS      64
#endif
#endif
#define OE_UI_MAX_CHILDREN     16
// Concurrent property animations (LVGL Pro parity M1: timelines/transitions need more slots)
// Frame-budgeted full repaints: a full-screen invalidation is painted as N horizontal bands on N
// consecutive frames (clearing + painting all 466 rows in PSRAM costs ~18 ms on its own).
#ifndef OE_UI_FULL_REPAINT_BANDS
#ifdef CONFIG_OE_UI_FULL_REPAINT_BANDS
#define OE_UI_FULL_REPAINT_BANDS CONFIG_OE_UI_FULL_REPAINT_BANDS
#else
#define OE_UI_FULL_REPAINT_BANDS 3
#endif
#endif

#ifndef OE_UI_MAX_ANIMS
#ifdef CONFIG_OE_UI_MAX_ANIMS
#define OE_UI_MAX_ANIMS        CONFIG_OE_UI_MAX_ANIMS
#else
#define OE_UI_MAX_ANIMS        32
#endif
#endif
#define OE_UI_TEXT_MAX         64   // UTF-8 bytes (holds up to 31 Hebrew/Arabic/Cyrillic chars or 63 ASCII)
#define OE_UI_CHART_MAX_PTS    32
#define OE_UI_CHART_MAX_SERIES 4
#define OE_UI_DROPDOWN_MAX_OPT 6
#define OE_UI_DROPDOWN_OPT_LEN 20
#define OE_UI_KB_MAX_COLS      11

// Gradient backgrounds (LVGL Pro parity M5): opt-in, the renderer ignores style.grad without it
#if defined(CONFIG_OE_UI_GRADIENTS) && !defined(OE_UI_GRADIENTS)
#define OE_UI_GRADIENTS 1
#endif

// Built-in multi-language keyboard layouts (LTR + RTL)
typedef enum {
    OE_UI_KB_EN = 0, // English QWERTY (LTR)
    OE_UI_KB_HE = 1, // Hebrew SI-1452 Standard (RTL, all 27 letters incl. sofit)
    OE_UI_KB_AR = 2, // Arabic Standard Mobile (RTL, cursive shaping + Lam-Alef)
    OE_UI_KB_ES = 3, // Spanish / European Latin-Ext (LTR, Ñ + accents)
    OE_UI_KB_RU = 4, // Russian ЙЦУКЕН (LTR, Cyrillic)
    OE_UI_KB_LANG_COUNT
} oe_ui_kb_lang_t;

#define OE_UI_KB_LANG_MASK_ALL ((uint8_t)((1u << OE_UI_KB_LANG_COUNT) - 1u))

// Extensible custom keyboard layout descriptor (plug in AZERTY, QWERTZ, Persian, Greek, etc.)
typedef struct {
    const char *code;                         // Short badge on Row 3 lang key (e.g. "FR", "DE")
    const char *name;                         // Header title (e.g. "FRENCH")
    bool        is_rtl;                       // True for RTL scripts
    uint8_t     row_lens[3];                  // Keys per row for rows 0..2 (1..OE_UI_KB_MAX_COLS)
    const char *rows[3][OE_UI_KB_MAX_COLS];   // UTF-8 key labels ("123", "DEL", or UTF-8 char)
    const char *sym_row1[9];                  // Optional 9-key Row 1 in 123 mode (NULL -> standard symbols)
} oe_ui_kb_layout_t;

// Ordered dithering style option (applicable per-widget or globally via ctx->dither_mode)
typedef enum {
    OE_UI_DITHER_INHERIT = 0, // Inherit global ctx->dither_mode
    OE_UI_DITHER_NONE,        // Force smooth solid fills
    OE_UI_DITHER_BAYER4,      // 4x4 ordered Bayer halftone pattern
    OE_UI_DITHER_BAYER4_GRAD, // 4x4 ordered Bayer vertical gradient halftone (dithercn style)
} oe_ui_dither_t;

// Portable RGB color (identical layout to oe_rgb_t)
typedef struct {
    uint8_t r, g, b;
} oe_ui_color_t;

static inline oe_ui_color_t oe_ui_rgb(uint8_t r, uint8_t g, uint8_t b) {
    oe_ui_color_t c = { r, g, b };
    return c;
}

static inline oe_ui_color_t oe_ui_hex(uint32_t hex) {
    oe_ui_color_t c = {
        (uint8_t)((hex >> 16) & 0xFF),
        (uint8_t)((hex >> 8) & 0xFF),
        (uint8_t)(hex & 0xFF),
    };
    return c;
}

// Widget types (12 LVGL-comparable primitives)
typedef enum {
    OE_UI_TYPE_SCREEN = 0,
    OE_UI_TYPE_CARD,        // Rounded container with optional gradient, border & flex layout
    OE_UI_TYPE_LABEL,       // 4-bit AA aligned text label
    OE_UI_TYPE_BUTTON,      // Tactile pill/rounded button (press, click, long-press, double-tap)
    OE_UI_TYPE_SWITCH,      // Animated spring toggle switch (OFF <-> ON)
    OE_UI_TYPE_CHECKBOX,    // Interactive checkbox + label
    OE_UI_TYPE_SLIDER,      // Horizontal scrubbable value slider
    OE_UI_TYPE_ARC,         // Circular rotary gauge & draggable dial knob
    OE_UI_TYPE_BAR,         // Smoothly animated progress / level meter
    OE_UI_TYPE_ROLLER,      // Mechanical rolling odometer counter
    OE_UI_TYPE_CHART,       // Ring-buffer telemetry bar/line sparkline
    OE_UI_TYPE_SCROLL,      // Inertial vertical scroll container with rubber-band bounce
    OE_UI_TYPE_TOAST,       // Auto-dismissing floating toast banner
    OE_UI_TYPE_MODAL,       // Centered modal dialog intercepting background input
    OE_UI_TYPE_DROPDOWN,    // Selectable dropdown pill + elevated popup option list
    OE_UI_TYPE_TEXT_INPUT,  // Editable text / password input field (opens built-in QWERTY)
    OE_UI_TYPE_KEYBOARD,    // Built-in round-AMOLED QWERTY + 123 keyboard overlay
    OE_UI_TYPE_SPINNER,     // Rotating, stretching arc segment over a track ring (lv_spinner)
    OE_UI_TYPE_LED,         // Glowing indicator disc with 0..255 brightness (lv_led)
    OE_UI_TYPE_LINE,        // AA polyline through caller-owned points (lv_line)
    OE_UI_TYPE_IMAGE,       // Image from an LVGL v8/v9 image descriptor, with scale/rotation (lv_image)
    OE_UI_TYPE_IMGBTN,      // Button drawn from left/mid/right images per state (lv_imagebutton)
    OE_UI_TYPE_SCALE,       // Round / linear scale: ticks, labels, sections, indicators (lv_scale, lv_meter)
    OE_UI_TYPE_PICKER,      // Option picker: drag / fling / snap rows (lv_roller; ROLLER is the odometer)
    OE_UI_TYPE_TILEVIEW,    // Pager of full-size tiles: swipe / snap between them (lv_tileview, lv_tabview)
    OE_UI_TYPE_BTNMATRIX,   // Grid of text buttons from a map, one object (lv_buttonmatrix)
    OE_UI_TYPE_SPINBOX,     // Fixed-format number with a digit cursor (lv_spinbox)
    OE_UI_TYPE_TABLE,       // Rows x columns of text cells (lv_table)
    OE_UI_TYPE_CALENDAR,    // Month grid calendar with navigation & highlighted dates (lv_calendar)
    OE_UI_TYPE_QRCODE,      // Version 1-4 Byte-mode ECC-L QR code (lv_qrcode)
    OE_UI_TYPE_SPANGROUP,   // Rich inline multi-style text spans (lv_spangroup)
    OE_UI_TYPE_GIF,         // Animated GIF87a/GIF89a player (lv_gif)
} oe_ui_type_t;

// Multi-series chart types & PSRAM side-pool payload (series 0 lives inline; 1..3 in PSRAM pool)
typedef enum {
    OE_UI_CHART_BAR  = 0,
    OE_UI_CHART_LINE = 1,
} oe_ui_chart_type_t;

typedef struct {
    oe_ui_color_t color;
    float         pts[OE_UI_CHART_MAX_PTS];
    uint8_t       count;
    uint8_t       head;
    bool          used;
} oe_ui_chart_series_t;

typedef struct oe_ui_chart_ext_s {
    const struct oe_ui_obj_s *owner;
    oe_ui_chart_series_t      extra[OE_UI_CHART_MAX_SERIES - 1]; // Series 1..3
} oe_ui_chart_ext_t;

// Calendar date descriptor (matches LVGL 9 lv_calendar_date_t layout)
typedef struct {
    uint16_t year;
    uint8_t  month; // 1..12
    uint8_t  day;   // 1..31
} oe_ui_cal_date_t;

// Spangroup inline span descriptor (lives in PSRAM pool in oe_ui_p3.cpp)
#define OE_UI_SPANGROUP_MAX_SPANS 8
#define OE_UI_SPAN_TEXT_MAX       48
typedef struct {
    char                text[OE_UI_SPAN_TEXT_MAX];
    oe_ui_color_t       color;
    const oe_bm_font_t *font;
    bool                has_color;
    bool                underline;
    bool                strikethrough;
} oe_ui_span_t;

// Picker motion (SM-16)
// Button matrix per-button controls (LVGL 9 lv_buttonmatrix_ctrl_t values; bits 0-3 = width units)
#define OE_UI_BM_CTRL_WIDTH_MASK   0x000Fu
#define OE_UI_BM_CTRL_HIDDEN       0x0010u
#define OE_UI_BM_CTRL_NO_REPEAT    0x0020u
#define OE_UI_BM_CTRL_DISABLED     0x0040u
#define OE_UI_BM_CTRL_CHECKABLE    0x0080u
#define OE_UI_BM_CTRL_CHECKED      0x0100u
#define OE_UI_BM_CTRL_CLICK_TRIG   0x0200u
#define OE_UI_BM_CTRL_POPOVER      0x0400u
#define OE_UI_BM_CTRL_RECOLOR      0x0800u
#define OE_UI_BM_MAX_BUTTONS       48
#define OE_UI_BM_NONE              0xFFFF
// Table limits (cell text is copied into a per-table PSRAM arena)
#define OE_UI_TABLE_MAX_ROWS       32
#define OE_UI_TABLE_MAX_COLS       8
#define OE_UI_TABLE_TEXT_BYTES     2048
#define OE_UI_TABLE_CTRL_MERGE_RIGHT 0x01u
#define OE_UI_TABLE_CTRL_TEXT_CROP   0x02u
#define OE_UI_TABLE_NONE           0xFFFF

// Directions a tile can be left in (same bits as LVGL lv_dir_t)
#define OE_UI_DIR_NONE   0x00
#define OE_UI_DIR_LEFT   0x01
#define OE_UI_DIR_RIGHT  0x02
#define OE_UI_DIR_TOP    0x04
#define OE_UI_DIR_BOTTOM 0x08
#define OE_UI_DIR_HOR    (OE_UI_DIR_LEFT | OE_UI_DIR_RIGHT)
#define OE_UI_DIR_VER    (OE_UI_DIR_TOP | OE_UI_DIR_BOTTOM)
#define OE_UI_DIR_ALL    (OE_UI_DIR_HOR | OE_UI_DIR_VER)

// Tileview motion (SM-17)
typedef enum {
    OE_UI_TILE_IDLE = 0,
    OE_UI_TILE_DRAG,    // Following the finger
    OE_UI_TILE_SETTLE,  // Spring onto the target tile (or back)
} oe_ui_tile_state_t;

// Swipe composite (SM-17): while a tileview moves, the panel shows a two-surface composite of the
// current screen (front) and the incoming tile rendered once into the back surface.
typedef enum {
    OE_UI_SWIPE_NONE = 0,
    OE_UI_SWIPE_SYNC,   // Waiting for the front surface to be complete (no pending bands)
    OE_UI_SWIPE_PREP,   // Rendering the incoming tile into the back surface, one band per frame
    OE_UI_SWIPE_RUN,    // One composite push per frame at the current offset
    OE_UI_SWIPE_DONE,   // Motion ended: push the final composite, then repaint the front
} oe_ui_swipe_phase_t;

typedef struct {
    struct oe_ui_obj_s *obj;    // Tileview being swiped (NULL = none)
    uint8_t       phase;        // oe_ui_swipe_phase_t
    uint8_t       axis;         // 1 horizontal, 2 vertical (saved before tv_axis clears)
    int8_t        dir;          // +1 / -1 along the axis toward the incoming tile, 0 = none yet
    bool          has_in;       // An incoming tile exists in that direction (else black beyond)
    bool          committed;    // DONE: the motion ended on the incoming tile
    bool          has_deferred;
    int16_t       prep_y;       // PREP: next row of r to render
    int16_t       in_col, in_row; // Incoming tile (back surface content)
    float         final_d;      // DONE: offset of the last composite
    oe_gfx_rect_t r;            // Visible rect of the tileview (composited area)
    oe_gfx_rect_t deferred;     // Dirt inside r while swiping: repainted when it ends
} oe_ui_swipe_t;

typedef enum {
    OE_UI_PICKER_IDLE = 0, // At rest on the selected row
    OE_UI_PICKER_DRAG,     // Following the finger
    OE_UI_PICKER_FLING,    // Released with speed: decelerating
    OE_UI_PICKER_SNAP,     // Spring to a row (after a fling, a tap or an animated set)
} oe_ui_picker_state_t;

#define OE_UI_PICKER_MAX_OPTIONS 64
#define OE_UI_PICKER_TEXT_BYTES  512
struct oe_ui_picker_opts_s; // Options storage (pool, oe_ui_picker.cpp)

// Scale modes (values match LVGL 9 lv_scale_mode_t)
typedef enum {
    OE_UI_SCALE_HORIZONTAL_TOP    = 0x00, // Ticks and labels above the main line
    OE_UI_SCALE_HORIZONTAL_BOTTOM = 0x01, // ... below it (LVGL default)
    OE_UI_SCALE_VERTICAL_LEFT     = 0x02, // ... left of it
    OE_UI_SCALE_VERTICAL_RIGHT    = 0x04, // ... right of it
    OE_UI_SCALE_ROUND_INNER       = 0x08, // Ticks and labels inside the arc
    OE_UI_SCALE_ROUND_OUTER       = 0x10, // ... outside it
} oe_ui_scale_mode_t;

#define OE_UI_SCALE_MAX_SECTIONS 4
#define OE_UI_SCALE_MAX_INDICATORS 6

// A value range drawn with its own main-line / tick / label look (lv_scale_section_t).
// Width 0 / has_* false = use the scale's own.
typedef struct {
    int32_t       min, max;
    oe_ui_color_t main_color, major_color, minor_color, label_color;
    uint8_t       main_width, major_width, minor_width;
    bool          has_main_color, has_major_color, has_minor_color, has_label_color;
} oe_ui_scale_section_t;

// LVGL 8 lv_meter indicators, drawn by the scale itself
typedef enum {
    OE_UI_SCALE_IND_ARC = 0,     // Arc band from start to end value (width, r_mod)
    OE_UI_SCALE_IND_TICK_COLOR,  // Recolour ticks from start to end value (color -> color_end)
    OE_UI_SCALE_IND_NEEDLE_LINE, // Line from the centre to the value (width, r_mod)
    OE_UI_SCALE_IND_NEEDLE_IMG,  // Rotated image (an IMAGE child, pivot at the centre)
} oe_ui_scale_ind_type_t;

typedef struct {
    uint8_t       type;           // oe_ui_scale_ind_type_t
    int32_t       start, end;     // Values (a needle uses `end`)
    oe_ui_color_t color, color_end;
    uint8_t       width;
    int16_t       r_mod;          // Radius change (arcs, needles)
    bool          local;          // Tick colours: gradient over start..end only
    struct oe_ui_obj_s *img;      // NEEDLE_IMG: the rotated image child
} oe_ui_scale_ind_t;

// Per-scale extras from a small pool (sections, meter indicators); owner = the scale
typedef struct oe_ui_scale_ext_s {
    const struct oe_ui_obj_s *owner;
    oe_ui_scale_section_t     sec[OE_UI_SCALE_MAX_SECTIONS];
    uint8_t                   n_sec;
    oe_ui_scale_ind_t         ind[OE_UI_SCALE_MAX_INDICATORS];
    uint8_t                   n_ind;
} oe_ui_scale_ext_t;

// ---------------------------------------------------------------------------
// Image descriptor: one superset of LVGL 8 lv_img_dsc_t and LVGL 9 lv_image_dsc_t, so the C
// arrays both versions' image converters emit (designated initializers) compile unchanged.
// LVGL 9 descriptors set header.magic = OE_UI_IMG_MAGIC; colour formats are read with LVGL 8
// meaning otherwise (the numbering is shared except 4..6). Not copied: keep it alive (const).
// ---------------------------------------------------------------------------
#define OE_UI_IMG_MAGIC 0x19u
typedef struct {
    uint8_t  cf;          // Colour format (LV_IMG_CF_* / LV_COLOR_FORMAT_*; 0x04..0x1B, never 0)
    uint8_t  magic;       // LVGL 9: LV_IMAGE_HEADER_MAGIC; 0 for LVGL 8 descriptors
    uint16_t flags;       // LVGL 9 LV_IMAGE_FLAGS_* (premultiplied, compressed, ...)
    uint16_t w;
    uint16_t h;
    uint16_t stride;      // LVGL 9 bytes per row (0 = packed)
    uint16_t reserved_2;
    uint8_t  always_zero; // LVGL 8 fields (ignored)
    uint8_t  reserved;
} oe_ui_img_header_t;

typedef struct {
    oe_ui_img_header_t header;
    uint32_t           data_size;
    const uint8_t     *data;
    const void        *reserved;   // LVGL 9.2 fields (ignored)
    const void        *reserved_2;
} oe_ui_img_dsc_t;

// Where an image sits inside a larger (or smaller) object (LVGL 9 lv_image_align_t order)
typedef enum {
    OE_UI_IMG_ALIGN_DEFAULT = 0, // CENTER
    OE_UI_IMG_ALIGN_TOP_LEFT,
    OE_UI_IMG_ALIGN_TOP_MID,
    OE_UI_IMG_ALIGN_TOP_RIGHT,
    OE_UI_IMG_ALIGN_BOTTOM_LEFT,
    OE_UI_IMG_ALIGN_BOTTOM_MID,
    OE_UI_IMG_ALIGN_BOTTOM_RIGHT,
    OE_UI_IMG_ALIGN_LEFT_MID,
    OE_UI_IMG_ALIGN_RIGHT_MID,
    OE_UI_IMG_ALIGN_CENTER,
    OE_UI_IMG_ALIGN_AUTO_TRANSFORM, // Scale to the object size (like STRETCH)
    OE_UI_IMG_ALIGN_STRETCH,
    OE_UI_IMG_ALIGN_TILE,           // Repeat to fill; offset scrolls with wrap-around (LVGL 8 default)
    OE_UI_IMG_ALIGN_CONTAIN,
    OE_UI_IMG_ALIGN_COVER,
} oe_ui_img_align_t;

// Image button states (LVGL lv_imagebutton_state_t order)
typedef enum {
    OE_UI_IMGBTN_RELEASED = 0,
    OE_UI_IMGBTN_PRESSED,
    OE_UI_IMGBTN_DISABLED,
    OE_UI_IMGBTN_CHECKED_RELEASED,
    OE_UI_IMGBTN_CHECKED_PRESSED,
    OE_UI_IMGBTN_CHECKED_DISABLED,
    OE_UI_IMGBTN_NUM,
} oe_ui_imgbtn_state_t;

// Arc / spinner caps: set a bit for flat (butt) ends on that part (lv_obj_set_style_arc_rounded false)
#define OE_UI_ARC_FLAT_MAIN 0x01u // Background track
#define OE_UI_ARC_FLAT_IND  0x02u // Value / moving segment

#define OE_UI_IMG_PIVOT_CENTER INT16_MIN

// Polyline point (lv_point_t / lv_point_precise_t share this layout in oe_lvgl_compat)
typedef struct {
    int32_t x;
    int32_t y;
} oe_ui_point_t;

// Widget state flags (LVGL-style bitmask)
enum {
    OE_UI_STATE_DEFAULT  = 0,
    OE_UI_STATE_PRESSED  = (1u << 0),
    OE_UI_STATE_CHECKED  = (1u << 1),
    OE_UI_STATE_DISABLED = (1u << 2),
    OE_UI_STATE_FOCUSED  = (1u << 3),
};

// Widget behavior flags
enum {
    OE_UI_FLAG_VISIBLE    = (1u << 0),
    OE_UI_FLAG_CLICKABLE  = (1u << 1),
    OE_UI_FLAG_DRAGGABLE  = (1u << 2),
    OE_UI_FLAG_CLIP_CHILD = (1u << 3),
    OE_UI_FLAG_HIDDEN     = (1u << 4),
    OE_UI_FLAG_MODAL_TRAP = (1u << 5), // Intercepts all pointer hits while visible
    OE_UI_FLAG_SIZE_CONTENT = (1u << 6), // Size follows the content (lines, images); a set size clears it
    OE_UI_FLAG_CHECKABLE  = (1u << 7), // A click toggles OE_UI_STATE_CHECKED (+ VALUE_CHANGED)
};

// Flex layout modes
typedef enum {
    OE_UI_LAYOUT_NONE = 0,
    OE_UI_LAYOUT_FLEX_COL,
    OE_UI_LAYOUT_FLEX_ROW,
} oe_ui_layout_t;

typedef enum {
    OE_UI_ALIGN_START = 0,
    OE_UI_ALIGN_CENTER,
    OE_UI_ALIGN_END,
    OE_UI_ALIGN_SPACE_BETWEEN,
} oe_ui_align_t;

typedef enum {
    OE_UI_TEXT_LEFT = 0,
    OE_UI_TEXT_CENTER,
    OE_UI_TEXT_RIGHT,
    OE_UI_TEXT_AUTO,    // LEFT for LTR text, RIGHT for RTL (resolved per draw from text_dir / content)
} oe_ui_text_align_t;

// Event codes
typedef enum {
    OE_UI_EV_PRESSED = 0,
    OE_UI_EV_RELEASED,
    OE_UI_EV_CLICKED,
    OE_UI_EV_LONG_PRESSED,
    OE_UI_EV_DOUBLE_CLICKED,
    OE_UI_EV_VALUE_CHANGED,
    OE_UI_EV_SCROLL,
    OE_UI_EV_DISMISSED,
    OE_UI_EV_SCREEN_UNLOAD_START, // Animated screen loads (M6): sent to the outgoing screen
    OE_UI_EV_SCREEN_LOAD_START,   // ... to the incoming screen when its transition starts
    OE_UI_EV_SCREEN_LOADED,       // ... to the incoming screen when it is fully shown
    OE_UI_EV_SCREEN_UNLOADED,     // ... to the outgoing screen (then auto-deleted if requested)
} oe_ui_event_code_t;

// Screen transition animations
typedef enum {
    OE_UI_TRANS_NONE = 0,
    OE_UI_TRANS_SLIDE_LEFT,
    OE_UI_TRANS_SLIDE_RIGHT,
    OE_UI_TRANS_SLIDE_UP,
    OE_UI_TRANS_SLIDE_DOWN,
} oe_ui_trans_t;

// Animated screen loads (LVGL Pro parity M6; values match LVGL 9 lv_screen_load_anim_t)
typedef enum {
    OE_UI_SCR_ANIM_NONE = 0,
    OE_UI_SCR_ANIM_OVER_LEFT,   // New screen slides in over the old one, moving left
    OE_UI_SCR_ANIM_OVER_RIGHT,
    OE_UI_SCR_ANIM_OVER_TOP,
    OE_UI_SCR_ANIM_OVER_BOTTOM,
    OE_UI_SCR_ANIM_MOVE_LEFT,   // Both screens move left
    OE_UI_SCR_ANIM_MOVE_RIGHT,
    OE_UI_SCR_ANIM_MOVE_TOP,
    OE_UI_SCR_ANIM_MOVE_BOTTOM,
    OE_UI_SCR_ANIM_FADE_IN,     // New screen fades in over the old one
    OE_UI_SCR_ANIM_FADE_OUT,    // Old screen fades out over the new one
    OE_UI_SCR_ANIM_OUT_LEFT,    // Old screen slides out to the left, uncovering the new one
    OE_UI_SCR_ANIM_OUT_RIGHT,
    OE_UI_SCR_ANIM_OUT_TOP,
    OE_UI_SCR_ANIM_OUT_BOTTOM,
    OE_UI_SCR_ANIM_COUNT
} oe_ui_scr_anim_t;

// SM-14 states (see docs/STATE_MACHINES.md)
typedef enum {
    OE_UI_SCR_IDLE = 0, // No transition: frames run normally
    OE_UI_SCR_DELAY,    // Requested, waiting for its delay (the old screen stays live)
    OE_UI_SCR_PREP,     // Rendering the new screen into the back surface, one band per frame
    OE_UI_SCR_RUN,      // One composite push per frame; input ignored
} oe_ui_scr_state_t;

typedef struct {
    uint8_t      state;    // oe_ui_scr_state_t
    uint8_t      anim;     // oe_ui_scr_anim_t
    bool         auto_del;
    bool         has_pend; // A newer request: finish this one at the next frame, then start it
    uint8_t      fade_phase; // Crossfade interlace: which half of the bands this frame pushes
    struct oe_ui_obj_s *from, *to;
    int64_t      t_us;     // DELAY: when to start; RUN: when motion started
    uint32_t     time_ms;
    // Pending request (at most one; a newer one replaces it)
    struct oe_ui_obj_s *pend;
    uint8_t      pend_anim;
    bool         pend_auto_del;
    uint32_t     pend_time_ms, pend_delay_ms;
} oe_ui_scr_trans_t;

// Style descriptor (zero heap allocation, copy-by-value)
// ---------------------------------------------------------------------------
// Gradient descriptor (LVGL 9.4 lv_grad_dsc_t shape; oe_lvgl_compat typedefs it as such).
// The app owns it: style.grad points at it, so it must outlive every object using it.
// ---------------------------------------------------------------------------
#define OE_UI_GRAD_MAX_STOPS 4
// Coordinates relative to the object's top-left corner, in px or as a percentage of its size
#define OE_UI_COORD_PCT_BASE   0x2000
#define OE_UI_COORD_PCT(p)     ((int16_t)(OE_UI_COORD_PCT_BASE + (p))) // p in -1000..1000
#define OE_UI_COORD_IS_PCT(v)  ((v) >= OE_UI_COORD_PCT_BASE - 1000 && (v) <= OE_UI_COORD_PCT_BASE + 1000)

typedef enum {
    OE_UI_GRAD_DIR_NONE = 0,
    OE_UI_GRAD_DIR_VER,     // Top -> bottom
    OE_UI_GRAD_DIR_HOR,     // Left -> right
    OE_UI_GRAD_DIR_LINEAR,  // (x0,y0) -> (x1,y1), any angle
    OE_UI_GRAD_DIR_RADIAL,  // Centre (x0,y0), radius = distance to (x1,y1)
    OE_UI_GRAD_DIR_CONICAL, // Centre (x0,y0), start_angle -> end_angle (degrees, clockwise from +x)
} oe_ui_grad_dir_t;

typedef enum {
    OE_UI_GRAD_EXTEND_PAD = 0, // Outside the range: the end colours
    OE_UI_GRAD_EXTEND_REPEAT,
    OE_UI_GRAD_EXTEND_REFLECT,
} oe_ui_grad_extend_t;

typedef struct {
    oe_ui_color_t color;
    uint8_t       opa;  // Kept for LVGL source compatibility; gradients render opaque
    uint8_t       frac; // Stop position 0..255
} oe_ui_grad_stop_t;

#define OE_UI_GRAD_F_MAIN_IS_BG 0x01u // Stop 0 follows the object's bg_color (bg_grad_color props)

typedef struct {
    oe_ui_grad_stop_t stops[OE_UI_GRAD_MAX_STOPS];
    uint8_t           stops_count;
    uint8_t           dir;         // oe_ui_grad_dir_t
    uint8_t           extend;      // oe_ui_grad_extend_t
    uint8_t           dither;      // 1 = 4x4 Bayer ordered dither against RGB565 banding
    uint8_t           flags;       // OE_UI_GRAD_F_*
    int16_t           x0, y0;      // Linear start / radial and conical centre
    int16_t           x1, y1;      // Linear end / a point on the radial end circle
    int16_t           start_angle; // Conical, degrees
    int16_t           end_angle;
} oe_ui_grad_t;

typedef struct {
    oe_ui_color_t      bg_color;
    const oe_ui_grad_t *grad;     // NULL = solid bg_color (needs OE_UI_GRADIENTS to render)
    bool               has_bg;
    oe_ui_color_t      border_color;
    uint8_t            border_width;
    uint8_t            radius;
    oe_ui_color_t      text_color;
    oe_ui_color_t      accent_color;
    oe_ui_color_t      track_color;
    int8_t             pad_x;
    int8_t             pad_y;
    int8_t             gap;
    uint8_t            opacity;
    oe_ui_dither_t     dither;
    const oe_bm_font_t *font;
    oe_ui_text_align_t text_align;
    oe_text_dir_t      text_dir;      // OE_TEXT_DIR_AUTO / LTR / RTL
} oe_ui_style_t;

typedef struct {
    oe_ui_color_t bg_canvas;
    oe_ui_color_t bg_card;
    oe_ui_color_t bg_card_elevated;
    oe_ui_color_t border;
    oe_ui_color_t primary;
    oe_ui_color_t secondary;
    oe_ui_color_t success;
    oe_ui_color_t warning;
    oe_ui_color_t danger;
    oe_ui_color_t text_primary;
    oe_ui_color_t text_muted;
    oe_ui_color_t track;
} oe_ui_theme_t;

struct oe_ui_obj_s;
typedef struct oe_ui_obj_s oe_ui_obj_t;

typedef struct {
    oe_ui_event_code_t code;
    oe_ui_obj_t       *target;
    int32_t            value;
    int16_t            x;
    int16_t            y;
    void              *user_data;
} oe_ui_event_t;

typedef void (*oe_ui_event_cb_t)(const oe_ui_event_t *ev);

// Explicit Pointer Capture & Gesture FSM (SM-7)
typedef enum {
    OE_UI_PTR_IDLE = 0,
    OE_UI_PTR_PRESSED,       // Finger down on target widget, < drag threshold
    OE_UI_PTR_DRAGGING,      // Interactive drag on slider/arc
    OE_UI_PTR_SCROLLING,     // Handed off to enclosing scroll container
} oe_ui_ptr_state_t;

// Widget-specific compact union payload (zero extra heap allocations)
typedef struct {
    char    text[OE_UI_TEXT_MAX];
    int32_t value;
    int32_t min_val;
    int32_t max_val;
    float   anim_val;                  // Smoothed spring/tween display value (switch thumb, bar fill)
    float   anim_vel;                  // Spring velocity
    int64_t expire_us;                 // Toast auto-hide deadline

    // Code Review P2-1: widget-specific payloads overlap in one anonymous union keyed by the
    // owning object's `type` (field names unchanged). Only touch the member set that matches
    // obj->type; every public setter checks the type before writing.
    union {
        struct {                       // OE_UI_TYPE_ROLLER
            char  prev_text[OE_UI_TEXT_MAX];
            float roll_progress;       // 0..1
        };
        struct {                       // OE_UI_TYPE_CARD / MODAL: optional RGB565-BE image
            const uint16_t *img_be;
            int16_t         img_w;
            int16_t         img_h;
        };
        struct {                       // OE_UI_TYPE_ARC
            int16_t arc_start_deg;
            int16_t arc_end_deg;
            uint8_t arc_thickness;
            uint8_t arc_flat;          // OE_UI_ARC_FLAT_* (0 = both parts round-capped, LVGL default)
        };
        struct {                       // OE_UI_TYPE_SCROLL
            float   scroll_y;
            float   scroll_vy;
            int16_t content_h;
        };
        struct {                       // OE_UI_TYPE_CHART ring buffer (series 0 inline; 1..3 in PSRAM pool)
            float   chart_pts[OE_UI_CHART_MAX_PTS];
            uint8_t chart_count;
            uint8_t chart_head;
            uint8_t chart_type;        // oe_ui_chart_type_t (BAR=0, LINE=1)
            uint8_t chart_n_series;    // Count of series registered via oe_ui_chart_add_series
            float   chart_min;
            float   chart_max;
            float   chart_warn_val;
            oe_ui_chart_ext_t *chart_ext;
        };
        struct {                       // OE_UI_TYPE_DROPDOWN (compact inline option table)
            char    dd_options[OE_UI_DROPDOWN_MAX_OPT][OE_UI_DROPDOWN_OPT_LEN];
            uint8_t dd_count;
            uint8_t dd_selected;
            bool    dd_open;
        };
        struct {                       // OE_UI_TYPE_TEXT_INPUT
            char placeholder[OE_UI_TEXT_MAX];
            bool is_password;
        };
        struct {                       // OE_UI_TYPE_SPINNER
            uint16_t spin_period_ms;   // One full turn of the tail
            uint16_t spin_arc_deg;     // Segment length at its longest
            uint8_t  spin_thickness;
            uint8_t  spin_flat;        // OE_UI_ARC_FLAT_* (same bits as arc_flat)
            int16_t  spin_tail_deg;    // Last painted segment (tail .. head, clockwise from 12:00)
            int16_t  spin_head_deg;
            int64_t  spin_t0_us;       // Phase origin (0 = start on the next tick)
        };
        struct {                       // OE_UI_TYPE_LINE
            const oe_ui_point_t *line_pts; // Caller-owned; must outlive the object (as in LVGL)
            uint16_t line_count;
            uint8_t  line_width;
            bool     line_round;
            bool     line_y_invert;
            oe_ui_point_t line_own[2];      // Storage for scale-driven needles
        };
        struct {                       // OE_UI_TYPE_IMAGE
            const oe_ui_img_dsc_t *img_src;
            uint16_t      img_scale_x;      // 256 = 1x
            uint16_t      img_scale_y;
            int16_t       img_rot;          // 0.1 degree, clockwise
            int16_t       img_pivot_x;      // Relative to the image; OE_UI_IMG_PIVOT_CENTER = middle
            int16_t       img_pivot_y;
            int16_t       img_ofs_x;
            int16_t       img_ofs_y;
            uint8_t       img_align;        // oe_ui_img_align_t
            bool          img_antialias;    // Bilinear sampling when scaled / rotated
            uint8_t       img_opa;
            uint8_t       img_recolor_opa;
            oe_ui_color_t img_recolor;      // Also the colour of alpha-only (A1..A8) images
        };
        struct {                       // OE_UI_TYPE_SCALE (range in min_val / max_val)
            const char *const *sc_text;     // Major-tick labels (NULL-terminated), NULL = values
            oe_ui_scale_ext_t *sc_ext;      // Sections / indicators (pool), NULL until needed
            uint16_t sc_ticks;              // Total tick count (>= 2)
            uint16_t sc_major_every;        // Every n-th tick is major (0 = none)
            uint16_t sc_angle;              // Round: sweep in degrees
            int16_t  sc_rot;                // Round: start angle, degrees clockwise from 3 o'clock
            uint8_t  sc_mode;               // oe_ui_scale_mode_t
            uint8_t  sc_major_len, sc_minor_len, sc_major_w, sc_minor_w, sc_main_w;
            int8_t   sc_label_gap;
            bool     sc_labels;
            bool     sc_cap;                // Draw a centre cap under the needles (LVGL 8 meter)
            oe_ui_color_t sc_minor_col;     // Major = style.accent_color, main = track_color,
        };                                  // labels = text_color
        struct {                       // OE_UI_TYPE_PICKER (selected = value, position = anim_val rows,
                                       // speed = anim_vel rows/s)
            struct oe_ui_picker_opts_s *pk_opts;
            float         pk_drag_pos;      // Position when the finger went down
            int32_t       pk_target;        // SNAP: row to settle on
            uint8_t       pk_state;         // oe_ui_picker_state_t
            uint8_t       pk_rows;          // Visible rows
            int8_t        pk_line_space;    // Extra px between rows
            bool          pk_infinite;      // Options repeat (LV_ROLLER_MODE_INFINITE)
            bool          pk_user;          // The motion came from touch: report VALUE_CHANGED
            oe_ui_color_t pk_sel_text;      // Text colour inside the selection band
        };
        struct {                       // OE_UI_TYPE_TILEVIEW (offset along the axis = anim_val px,
                                       // speed = anim_vel px/s; + = toward the next column / row)
            int16_t tv_col, tv_row;       // Active tile
            int16_t tv_to_col, tv_to_row; // Target tile while moving
            float   tv_base;              // Offset when the finger went down
            float   tv_target;            // SETTLE: offset to settle on
            uint8_t tv_state;             // oe_ui_tile_state_t
            uint8_t tv_axis;              // 0 none, 1 horizontal, 2 vertical
            bool    tv_user;              // The motion came from touch: report VALUE_CHANGED
        };
        struct {                       // OE_UI_TYPE_BTNMATRIX (map is the app's, as in LVGL)
            const char *const *bm_map;
            struct oe_ui_bm_ext_s *bm_ext;  // Per-button controls (pool)
            uint16_t bm_pressed;            // Button under the finger (OE_UI_BM_NONE)
            uint16_t bm_selected;           // Last pressed / clicked (LVGL "selected")
            bool     bm_one_check;
        };
        struct {                       // OE_UI_TYPE_SPINBOX (value = data.value, range = min/max_val)
            int32_t sb_step;                // Cursor digit's weight (1, 10, 100, ...)
            uint8_t sb_digits;              // Digit count (1..10)
            uint8_t sb_sep;                 // Digits before the decimal point (0 = none)
            bool    sb_rollover;
            bool    sb_dir_left;            // LVGL 9 digit step direction
        };
        struct {                       // OE_UI_TYPE_TABLE
            struct oe_ui_table_ext_s *tb;   // Cells (pool)
        };
        struct {                       // OE_UI_TYPE_CALENDAR (PSRAM pool in oe_ui_p3.cpp)
            struct oe_ui_cal_ext_s *cal;
        };
        struct {                       // OE_UI_TYPE_QRCODE (PSRAM pool in oe_ui_p3.cpp)
            struct oe_ui_qr_ext_s *qr;
        };
        struct {                       // OE_UI_TYPE_SPANGROUP (PSRAM pool in oe_ui_p3.cpp)
            struct oe_ui_span_ext_s *span;
        };
        struct {                       // OE_UI_TYPE_GIF (PSRAM pool in oe_ui_p3.cpp)
            struct oe_ui_gif_ext_s *gif;
        };
        struct {                       // OE_UI_TYPE_IMGBTN: [state][left, mid, right]
            const oe_ui_img_dsc_t *ib_src[OE_UI_IMGBTN_NUM][3];
        };
        struct {                       // OE_UI_TYPE_KEYBOARD (multi-language RTL)
            bool                     kb_symbols;   // false = alphabet, true = 0-9 & symbols/accents
            oe_ui_kb_lang_t          kb_lang;      // Active built-in language (EN/HE/AR/ES/RU)
            uint8_t                  kb_lang_mask; // Enabled language bitmask (default: all 5)
            const oe_ui_kb_layout_t *kb_custom;    // Optional user-supplied custom layout
            oe_ui_obj_t             *kb_target;
        };
    };
} oe_ui_data_t;

// Retained-mode UI object node
struct oe_ui_obj_s {
    bool           in_use;
    uint16_t       id;
    oe_ui_type_t   type;
    uint16_t       state;
    uint16_t       flags;

    // Local geometry (relative to parent content origin)
    int16_t        x, y, w, h;
    // Computed absolute screen coordinates & previous bounds for dirty invalidation
    int16_t        abs_x, abs_y;
    oe_gfx_rect_t  prev_bounds;
    bool           has_prev_bounds;

    // Flex container properties
    oe_ui_layout_t layout;
    oe_ui_align_t  align_main;
    oe_ui_align_t  align_cross;

    // Tree links (static child array -> zero heap fragmentation)
    oe_ui_obj_t   *parent;
    oe_ui_obj_t   *children[OE_UI_MAX_CHILDREN];
    uint8_t        child_count;

    // Styling & callback
    oe_ui_style_t    style;
    oe_ui_event_cb_t on_event;
    void            *user_data;

    // Widget payload
    oe_ui_data_t     data;
    bool             dirty;
};

// Generic property tween / spring animation slot
typedef enum {
    OE_UI_ANIM_EASE_OUT = 0,
    OE_UI_ANIM_LINEAR,
} oe_ui_anim_ease_t;

// Easing path: maps Q15 progress t (0..32768) to Q15 output (may overshoot 32768 / undershoot 0).
#define OE_UI_ANIM_Q15_ONE        32768
#define OE_UI_ANIM_REPEAT_INFINITE 0xFFFFu
typedef int32_t (*oe_ui_anim_path_cb_t)(int32_t t_q15);
// Path with per-anim context (receives the anim's `user`): custom curves such as bezier LUTs
typedef int32_t (*oe_ui_anim_path_ex_cb_t)(int32_t t_q15, void *user);
// Integer property setter (x/y/w/h, opacity, color channel, widget value, ...)
typedef void (*oe_ui_anim_exec_cb_t)(oe_ui_obj_t *obj, int32_t value, void *user);
// Called once when the animation finishes (not when it is stopped or its target is deleted)
typedef void (*oe_ui_anim_done_cb_t)(oe_ui_obj_t *obj, void *user);

typedef struct {
    bool                 active;
    bool                 reverse_phase;   // Currently playing end -> start (playback)
    bool                 playback;        // Ping-pong each cycle
    bool                 has_last;        // Whether last_i holds a value already applied via exec_cb
    uint16_t             repeats_left;    // Extra cycles after the current one (0xFFFF = infinite)
    uint32_t             gen;             // Monotonic generation counter (R2-P0-1 re-entrancy guard)
    oe_ui_obj_t         *target;
    // Mode A (legacy): tween a float field in place
    float               *field_ptr;
    float                start_val;
    float                end_val;
    // Mode B: integer exec callback (LVGL lv_anim_t style)
    oe_ui_anim_exec_cb_t exec_cb;
    void                *user;
    int32_t              start_i;
    int32_t              end_i;
    int32_t              last_i;          // Last value written (skip redundant exec calls)
    oe_ui_anim_path_cb_t path;
    oe_ui_anim_path_ex_cb_t path_ex;      // Overrides `path` when set
    oe_ui_anim_done_cb_t done_cb;
    int64_t              start_us;        // Start of the current phase (delay already elapsed)
    int64_t              dur_us;
    int64_t              pb_dur_us;       // Playback (reverse) phase duration
    int64_t              pb_delay_us;     // Pause before the playback phase
    int64_t              repeat_delay_us;
    float                inv_dur;         // 1 / dur_us, computed once (no per-frame divide)
    float                inv_pb_dur;      // 1 / pb_dur_us
} oe_ui_anim_t;

// Full animation description for oe_ui_anim_start_ex()
typedef struct {
    oe_ui_obj_t         *target;          // Object invalidated each step (NULL: exec_cb owns invalidation)
    oe_ui_anim_exec_cb_t exec_cb;         // Integer setter (required)
    void                *user;
    int32_t              start;
    int32_t              end;
    int64_t              duration_us;
    int64_t              delay_us;        // Before the first cycle
    int64_t              repeat_delay_us; // Between cycles
    uint16_t             repeat_count;    // Total cycles (0 or 1 = once, 0xFFFF = forever)
    bool                 playback;        // Each cycle runs start -> end -> start
    bool                 skip_early_apply;// False (default) = apply `start` immediately; true = wait until delay ends
    int64_t              playback_duration_us; // Reverse phase length (0 = duration_us)
    int64_t              playback_delay_us;    // Pause between the forward and reverse phase
    oe_ui_anim_path_cb_t path;            // NULL = linear
    oe_ui_anim_path_ex_cb_t path_ex;      // Context-aware path (gets `user`); overrides `path`
    oe_ui_anim_done_cb_t done_cb;
} oe_ui_anim_cfg_t;

typedef struct oe_ui_ctx_s oe_ui_ctx_t;

// Per-frame hook (LVGL Pro parity M1): run once per oe_ui_step_and_render() after input and
// anims, right before render, so anything they changed (subject sets) lands in this frame.
// Returns true while the hook still has pending work (keeps the frame loop awake).
typedef bool (*oe_ui_frame_hook_t)(oe_ui_ctx_t *ctx, int64_t now_us, void *hook_ctx);

// Optional per-object delete hook (Code Review P1-2): lets side-table owners such as
// oe_lvgl_compat clear metadata keyed by pool index before the slot is recycled.
typedef void (*oe_ui_delete_hook_t)(oe_ui_obj_t *obj, uint16_t pool_idx, void *hook_ctx);
// Optional state-change hook (PRESSED/CHECKED/FOCUSED/DISABLED) used to re-cascade
// state-scoped styles (Code Review P1-9). Must not mutate widget state itself.
typedef void (*oe_ui_state_hook_t)(oe_ui_obj_t *obj, void *hook_ctx);
// Optional value-change hook (LVGL Pro parity M2): fired for every user-driven
// OE_UI_EV_VALUE_CHANGED (slider/arc drag, switch/checkbox toggle, dropdown pick, text input)
// before the widget's own on_event. Programmatic setters do not fire it.
typedef void (*oe_ui_value_hook_t)(oe_ui_obj_t *obj, int32_t value, void *hook_ctx);

// Main UI context (holds pool, input FSM, dirty tracker, theme, active screen)
struct oe_ui_ctx_s {
    oe_ui_obj_t        pool[OE_UI_MAX_OBJECTS];
    oe_ui_anim_t       anims[OE_UI_MAX_ANIMS];
    oe_ui_theme_t      theme;
    oe_ui_dither_t     dither_mode;  // Global default dither mode (NONE / BAYER4 / BAYER4_GRAD)
    const oe_bm_font_t *default_font; // Global default UI font (NULL -> oe_font_ui_15)
    oe_ui_obj_t       *active_screen;
    oe_ui_obj_t       *active_dropdown; // Currently open dropdown popup (traps hits)
    oe_ui_obj_t       *active_keyboard; // Built-in keyboard overlay (if open)

    // Pointer capture FSM state (SM-7)
    oe_ui_ptr_state_t  ptr_state;
    oe_ui_obj_t       *captured_obj;
    oe_ui_obj_t       *scroll_obj;
    int16_t            press_x;
    int16_t            press_y;
    int64_t            press_t_us;
    bool               long_press_fired;
    oe_ui_obj_t       *last_click_obj;
    int64_t            last_click_us;

    // Layout & dirty tracking
    bool               layout_dirty;
    oe_dirty_tracker_t dirty; // Portable dirty-rect tracker (mirrored to oe_gfx_surface_t)

    // Delete hook (called once per deleted object, children first)
    oe_ui_delete_hook_t on_delete;
    void               *on_delete_ctx;
    oe_ui_state_hook_t  on_state_change;
    void               *on_state_change_ctx;
    oe_ui_frame_hook_t  on_frame;
    void               *on_frame_ctx;
    oe_ui_value_hook_t  on_value_change;
    void               *on_value_change_ctx;
    // How composite widgets (oe_ui_compose.h) hook their parts and report to the app; NULL =
    // directly through on_event (oe_lvgl_compat installs its own for LVGL event semantics)
    const struct oe_ui_compose_ops_s *compose_ops;

    // Frame clock of the latest oe_ui_step_and_render() / oe_ui_tick_anims() call, so code that
    // starts animations from event callbacks uses the same time base as the frame loop
    int64_t             now_us;
    uint32_t            anim_gen_seq; // Monotonic animation slot generation counter (R2-P0-1)

    // Animated screen load in progress (SM-14)
    oe_ui_scr_trans_t   scr_trans;

    // Tileview swipes (SM-17): the spare full-screen surface they composite from (also the
    // screen-load back surface; NULL = plain repaints) and the swipe in progress
    oe_gfx_surface_t   *back_surface;
    oe_ui_swipe_t       swipe;
    struct oe_ui_obj_s *moving_tile; // Tileview in DRAG / SETTLE (a press catches it)

    // Banded repaint in progress (oe_ui_step_and_render path): a full invalidation, or partial
    // updates larger than one band, are painted one band of rows per frame. The current cycle
    // covers columns band_x0..band_x1 from band_next_y to band_y_end; areas that become dirty
    // in rows the cycle has already passed wait in band_pend for the next cycle.
    bool                band_active;
    bool                band_pend_valid;
    int16_t             band_next_y;
    int16_t             band_y_end;
    int16_t             band_x0, band_x1;
    oe_gfx_rect_t       band_pend;
};

#ifdef __cplusplus
}
#endif
