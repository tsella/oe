// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Scale sections / meter indicators pool (Phase 2 M3). Split from oe_ui_scale.cpp so code that
// only edits sections (oe_lvgl_compat styles) links without the scale painter or oe_gfx.
#include "oe_ui_core.h"

#include <string.h>

#if defined(ESP_PLATFORM)
#include "esp_attr.h"
#endif
#ifndef EXT_RAM_BSS_ATTR
#define EXT_RAM_BSS_ATTR
#endif

namespace {
constexpr int POOL = 8;
EXT_RAM_BSS_ATTR oe_ui_scale_ext_t s_pool[POOL]; // Cold: touched on setup and per paint (PSRAM)

bool owns(const oe_ui_scale_ext_t *e) {
    const oe_ui_obj_t *ow = e->owner;
    return ow && ow->in_use && ow->type == OE_UI_TYPE_SCALE && ow->data.sc_ext == e;
}
} // namespace

oe_ui_scale_ext_t *oe_ui_scale_ext(const oe_ui_obj_t *o, bool create) {
    if (!o || o->type != OE_UI_TYPE_SCALE) return NULL;
    oe_ui_scale_ext_t *e = o->data.sc_ext;
    if (e && e->owner == o) return e;
    if (!create) return NULL;
    for (int i = 0; i < POOL; i++) { // Entries whose owner was deleted or reused are free again
        oe_ui_scale_ext_t *c = &s_pool[i];
        if (owns(c)) continue;
        memset(c, 0, sizeof(*c));
        c->owner = o;
        ((oe_ui_obj_t *)o)->data.sc_ext = c;
        return c;
    }
    return NULL;
}

oe_ui_obj_t *oe_ui_scale_owner_of(const void *p) {
    for (int i = 0; i < POOL; i++) {
        const oe_ui_scale_ext_t *e = &s_pool[i];
        if ((const char *)p >= (const char *)e && (const char *)p < (const char *)(e + 1) && owns(e))
            return (oe_ui_obj_t *)e->owner;
    }
    return NULL;
}

void oe_ui_scale_refresh(oe_ui_ctx_t *ctx, oe_ui_obj_t *sc) {
    if (ctx && sc && sc->type == OE_UI_TYPE_SCALE) oe_ui_invalidate(ctx, sc);
}
