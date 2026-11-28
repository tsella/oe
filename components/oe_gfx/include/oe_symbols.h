// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
//
// oe_symbols.h — Native 75-icon symbol macros for oe_gfx / oe_ui.
// Glyphs are rasterized from Phosphor Fill (MIT License) into oe_font_ui_15,
// oe_font_ui_20, and oe_font_ui_26 by tools/gen_smooth_fonts.py.
// See docs/Symbol_Contact_Sheet.png for a visual reference of all 75 glyphs.
//
// Codepoint layout:
//   - 62 standard LVGL symbols: U+2022, U+F001..U+F8A2 (1:1 aliased to LV_SYMBOL_*)
//   - 13 native OE extended symbols: U+E900..U+E90C (Embedded, Social, Agentic/AI)
#pragma once

// --- Navigation & UI Controls (15 — OE + LV) ---
#define OE_SYMBOL_HOME           "\xEF\x80\x95" /* U+F015 */
#define OE_SYMBOL_BARS           "\xEF\x83\x89" /* U+F0C9 */
#define OE_SYMBOL_LIST           "\xEF\x80\x8B" /* U+F00B */
#define OE_SYMBOL_OK             "\xEF\x80\x8C" /* U+F00C */
#define OE_SYMBOL_CLOSE          "\xEF\x80\x8D" /* U+F00D */
#define OE_SYMBOL_PLUS           "\xEF\x81\xA7" /* U+F067 */
#define OE_SYMBOL_MINUS          "\xEF\x81\xA8" /* U+F068 */
#define OE_SYMBOL_UP             "\xEF\x81\xB7" /* U+F077 */
#define OE_SYMBOL_DOWN           "\xEF\x81\xB8" /* U+F078 */
#define OE_SYMBOL_LEFT           "\xEF\x81\x93" /* U+F053 */
#define OE_SYMBOL_RIGHT          "\xEF\x81\x94" /* U+F054 */
#define OE_SYMBOL_REFRESH        "\xEF\x80\xA1" /* U+F021 */
#define OE_SYMBOL_EYE_OPEN       "\xEF\x81\xAE" /* U+F06E */
#define OE_SYMBOL_EYE_CLOSE      "\xEF\x81\xB0" /* U+F070 */
#define OE_SYMBOL_BULLET         "\xE2\x80\xA2" /* U+2022 */

// --- Media & Audio (13 — OE + LV) ---
#define OE_SYMBOL_AUDIO          "\xEF\x80\x81" /* U+F001 */
#define OE_SYMBOL_VIDEO          "\xEF\x80\x88" /* U+F008 */
#define OE_SYMBOL_PLAY           "\xEF\x81\x8B" /* U+F04B */
#define OE_SYMBOL_PAUSE          "\xEF\x81\x8C" /* U+F04C */
#define OE_SYMBOL_STOP           "\xEF\x81\x8D" /* U+F04D */
#define OE_SYMBOL_PREV           "\xEF\x81\x88" /* U+F048 */
#define OE_SYMBOL_NEXT           "\xEF\x81\x91" /* U+F051 */
#define OE_SYMBOL_EJECT          "\xEF\x81\x92" /* U+F052 */
#define OE_SYMBOL_SHUFFLE        "\xEF\x81\xB4" /* U+F074 */
#define OE_SYMBOL_LOOP           "\xEF\x81\xB9" /* U+F079 */
#define OE_SYMBOL_MUTE           "\xEF\x80\xA6" /* U+F026 */
#define OE_SYMBOL_VOLUME_MID     "\xEF\x80\xA7" /* U+F027 */
#define OE_SYMBOL_VOLUME_MAX     "\xEF\x80\xA8" /* U+F028 */

// --- Connectivity & Power (12 — OE + LV) ---
#define OE_SYMBOL_POWER          "\xEF\x80\x91" /* U+F011 */
#define OE_SYMBOL_CHARGE         "\xEF\x83\xA7" /* U+F0E7 */
#define OE_SYMBOL_BATT_FULL      "\xEF\x89\x80" /* U+F240 */
#define OE_SYMBOL_BATT_3         "\xEF\x89\x81" /* U+F241 */
#define OE_SYMBOL_BATT_2         "\xEF\x89\x82" /* U+F242 */
#define OE_SYMBOL_BATT_1         "\xEF\x89\x83" /* U+F243 */
#define OE_SYMBOL_BATT_EMPTY     "\xEF\x89\x84" /* U+F244 */
#define OE_SYMBOL_BATTERY_FULL   OE_SYMBOL_BATT_FULL
#define OE_SYMBOL_BATTERY_3      OE_SYMBOL_BATT_3
#define OE_SYMBOL_BATTERY_2      OE_SYMBOL_BATT_2
#define OE_SYMBOL_BATTERY_1      OE_SYMBOL_BATT_1
#define OE_SYMBOL_BATTERY_EMPTY  OE_SYMBOL_BATT_EMPTY
#define OE_SYMBOL_WIFI           "\xEF\x87\xAB" /* U+F1EB */
#define OE_SYMBOL_BLUETOOTH      "\xEF\x8A\x93" /* U+F293 */
#define OE_SYMBOL_USB            "\xEF\x8A\x87" /* U+F287 */
#define OE_SYMBOL_GPS            "\xEF\x84\xA4" /* U+F124 */
#define OE_SYMBOL_BELL           "\xEF\x83\xB3" /* U+F0F3 */

// --- Files, Storage & Editing (16 — OE + LV) ---
#define OE_SYMBOL_FILE           "\xEF\x85\x9B" /* U+F15B */
#define OE_SYMBOL_DIRECTORY      "\xEF\x81\xBB" /* U+F07B */
#define OE_SYMBOL_IMAGE          "\xEF\x80\xBE" /* U+F03E */
#define OE_SYMBOL_DRIVE          "\xEF\x80\x9C" /* U+F01C */
#define OE_SYMBOL_SD_CARD        "\xEF\x9F\x82" /* U+F7C2 */
#define OE_SYMBOL_SAVE           "\xEF\x83\x87" /* U+F0C7 */
#define OE_SYMBOL_DOWNLOAD       "\xEF\x80\x99" /* U+F019 */
#define OE_SYMBOL_UPLOAD         "\xEF\x82\x93" /* U+F093 */
#define OE_SYMBOL_EDIT           "\xEF\x8C\x84" /* U+F304 */
#define OE_SYMBOL_CUT            "\xEF\x83\x84" /* U+F0C4 */
#define OE_SYMBOL_COPY           "\xEF\x83\x85" /* U+F0C5 */
#define OE_SYMBOL_PASTE          "\xEF\x83\xAA" /* U+F0EA */
#define OE_SYMBOL_TRASH          "\xEF\x8B\xAD" /* U+F2ED */
#define OE_SYMBOL_BACKSPACE      "\xEF\x95\x9A" /* U+F55A */
#define OE_SYMBOL_NEW_LINE       "\xEF\xA2\xA2" /* U+F8A2 */
#define OE_SYMBOL_KEYBOARD       "\xEF\x84\x9C" /* U+F11C */

// --- System & Embedded Hardware (4 OE+LV + 5 OE-only) ---
#define OE_SYMBOL_SETTINGS       "\xEF\x80\x93" /* U+F013 */
#define OE_SYMBOL_WARNING        "\xEF\x81\xB1" /* U+F071 */
#define OE_SYMBOL_TINT           "\xEF\x81\x83" /* U+F043 */
#define OE_SYMBOL_DUMMY          "\xEF\x81\x99" /* U+F059 */
#define OE_SYMBOL_MIC            "\xEE\xA4\x80" /* U+E900 (OE native) */
#define OE_SYMBOL_LOCK           "\xEE\xA4\x81" /* U+E901 (OE native) */
#define OE_SYMBOL_THERMO         "\xEE\xA4\x82" /* U+E902 (OE native) */
#define OE_SYMBOL_SUN            "\xEE\xA4\x83" /* U+E903 (OE native) */
#define OE_SYMBOL_MOON           "\xEE\xA4\x84" /* U+E904 (OE native) */

// --- Social & Communication (2 OE+LV + 4 OE-only) ---
#define OE_SYMBOL_CALL           "\xEF\x82\x95" /* U+F095 */
#define OE_SYMBOL_ENVELOPE       "\xEF\x83\xA0" /* U+F0E0 */
#define OE_SYMBOL_HEART          "\xEE\xA4\x85" /* U+E905 (OE native) */
#define OE_SYMBOL_COMMENT        "\xEE\xA4\x86" /* U+E906 (OE native) */
#define OE_SYMBOL_SHARE          "\xEE\xA4\x87" /* U+E907 (OE native) */
#define OE_SYMBOL_USER           "\xEE\xA4\x88" /* U+E908 (OE native) */

// --- Agentic & AI (4 OE-only) ---
#define OE_SYMBOL_SPARKLES       "\xEE\xA4\x89" /* U+E909 (OE native) */
#define OE_SYMBOL_ROBOT          "\xEE\xA4\x8A" /* U+E90A (OE native) */
#define OE_SYMBOL_TERMINAL       "\xEE\xA4\x8B" /* U+E90B (OE native) */
#define OE_SYMBOL_CLOCK          "\xEE\xA4\x8C" /* U+E90C (OE native) */
