// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Preview hooks shared by oe-studio generated C (built with -DOE_STUDIO_PREVIEW) and the host
// preview runner (preview_main.cpp). Firmware builds never include this file.
#ifndef OE_STUDIO_PREVIEW_H
#define OE_STUDIO_PREVIEW_H

#include <stdbool.h>
#include <stddef.h>
#include "oe_ui.h"
#include "oe_cst9217_fsm.h"

#ifdef __cplusplus
extern "C" {
#endif

// Everything the host runner needs from a generated app, whichever target it was generated for
typedef struct {
    const char *name;
    void (*setup)(oe_ui_ctx_t *ctx, oe_gfx_surface_t *front, oe_gfx_surface_t *back); // Bind + init (start page loaded)
    void (*frame)(const oe_touch_sample_t *tp);                 // One 16 ms frame (touch may be NULL)
    void (*go)(int page);                                        // Instant load
    int  (*current)(void);                                       // Index of the shown page (-1 before init)
    const char *const *pages;                                    // NULL-terminated
    bool (*set_var)(const char *name, const char *value);       // Parse and set a state var
    bool (*get_var)(const char *name, char *buf, size_t n);     // JSON value of a state var
    void (*set_language)(const char *lang);
    void (*watch_delete)(void (*fn)(oe_ui_obj_t *obj));         // Called for every deleted object
} oe_studio_app_t;

// Generated code calls this once per object it creates (source line:col of its XML element)
void oe_studio_tag(oe_ui_obj_t *obj, int line, int col);

extern const oe_studio_app_t oe_studio_app;

#ifdef __cplusplus
}
#endif

#endif // OE_STUDIO_PREVIEW_H
