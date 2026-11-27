// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// LVGL Pro parity Phase 1 M4 — translations (LVGL 9.4 lv_translation_* API, clean-room).
//
// Packs are the app's static arrays; this file only keeps pointers, a sorted tag index and a
// per-pool-slot "tagged label" bitset. Nothing runs per frame: all work happens inside
// lv_translation_set_language() / lv_label_set_translation_tag() on the UI task.
#include "oe_lvgl_compat.h"

#if defined(OE_LVGL_EXT_TRANSLATION) && OE_LVGL_EXT_TRANSLATION

#include <string.h>

#define TAG_WORDS ((OE_UI_MAX_OBJECTS + 31) / 32)

// Everything lives in PSRAM .bss: it is touched only on language switches and tag changes,
// never per frame, so internal DRAM stays at the two counters.
EXT_RAM_BSS_ATTR static lv_translation_pack_t s_packs[OE_LVGL_TRANSLATION_MAX_PACKS];
EXT_RAM_BSS_ATTR static char                  s_lang[16];                            // "" = none
EXT_RAM_BSS_ATTR static uint16_t              s_index[OE_LVGL_TRANSLATION_MAX_TAGS]; // Sorted tag ids
EXT_RAM_BSS_ATTR static const char           *s_tag_of[OE_UI_MAX_OBJECTS];          // Tag per label
EXT_RAM_BSS_ATTR static uint32_t              s_tagged[TAG_WORDS];                   // 1 bit per slot
static uint8_t                                s_pack_count = 0;
static uint16_t                               s_index_used = 0;

static inline bool bit_get(uint16_t i) { return (s_tagged[i >> 5] >> (i & 31)) & 1u; }
static inline void bit_set(uint16_t i) { s_tagged[i >> 5] |= 1u << (i & 31); }
static inline void bit_clr(uint16_t i) { s_tagged[i >> 5] &= ~(1u << (i & 31)); }

static int pool_idx(const lv_obj_t *obj) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !obj) return -1;
    ptrdiff_t i = obj - ctx->pool;
    return (i >= 0 && i < OE_UI_MAX_OBJECTS) ? (int)i : -1;
}

static int16_t lang_index(const lv_translation_pack_t *p, const char *lang) {
    if (!p || !lang || !*lang) return -1;
    for (uint16_t i = 0; i < p->lang_count; i++) {
        if (strcmp(p->languages[i], lang) == 0) return (int16_t)i;
    }
    return -1;
}

// Index of `tag` in pack p, or -1. Binary search over the sorted index; linear for any tail
// the shared index pool could not cover.
static int32_t find_tag(const lv_translation_pack_t *p, const char *tag) {
    const uint16_t *ix = &s_index[p->index_base];
    int lo = 0, hi = (int)p->indexed - 1;
    while (lo <= hi) {
        int mid = (lo + hi) >> 1;
        int c = strcmp(p->tags[ix[mid]], tag);
        if (c == 0) return ix[mid];
        if (c < 0) lo = mid + 1;
        else hi = mid - 1;
    }
    for (uint16_t i = p->indexed; i < p->tag_count; i++) {
        if (strcmp(p->tags[i], tag) == 0) return i;
    }
    return -1;
}

// Resolve `tag`; *canon receives the pack-owned copy of the tag (static lifetime) when found.
static const char *resolve(const char *tag, const char **canon) {
    if (canon) *canon = NULL;
    if (!tag) return "";
    for (uint8_t k = 0; k < s_pack_count; k++) {
        const lv_translation_pack_t *p = &s_packs[k];
        int32_t t = find_tag(p, tag);
        if (t < 0) continue;
        if (canon) *canon = p->tags[t];
        if (p->cur_lang < 0) return tag;
        const char *tr = p->translations[(uint32_t)t * p->lang_count + (uint32_t)p->cur_lang];
        return tr ? tr : tag;
    }
    return tag;
}

static void apply_label(oe_ui_ctx_t *ctx, uint16_t i) {
    oe_ui_obj_t *o = &ctx->pool[i];
    if (!o->in_use || !s_tag_of[i]) return;
    oe_ui_label_set_text(ctx, o, resolve(s_tag_of[i], NULL)); // Invalidates only on change
}

static void refresh_tagged(void) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx) return;
    for (uint16_t w = 0; w < TAG_WORDS; w++) {
        uint32_t m = s_tagged[w];
        while (m) {
            uint16_t i = (uint16_t)(w * 32 + __builtin_ctz(m));
            m &= m - 1;
            apply_label(ctx, i);
        }
    }
}

// Built-in keyboard layout for a language name: "he", "he-IL", "he_IL" -> OE_UI_KB_HE.
static int kb_lang_for(const char *lang) {
    static const char *const k_codes[OE_UI_KB_LANG_COUNT] = { "en", "he", "ar", "es", "ru" };
    if (!lang || !lang[0] || !lang[1]) return -1;
    if (lang[2] != '\0' && lang[2] != '-' && lang[2] != '_') return -1;
    for (int i = 0; i < OE_UI_KB_LANG_COUNT; i++) {
        if (lang[0] == k_codes[i][0] && lang[1] == k_codes[i][1]) return i;
    }
    return -1;
}

void lv_translation_init(void) {}

void lv_translation_deinit(void) {
    memset(s_packs, 0, sizeof(s_packs));
    s_pack_count = 0;
    s_index_used = 0;
    s_lang[0]    = '\0';
    oe_lvgl_translation_reset();
}

lv_translation_pack_t *lv_translation_add_static(const char *languages[], const char *tags[],
                                                 const char *translations[]) {
    if (!languages || !tags || !translations || s_pack_count >= OE_LVGL_TRANSLATION_MAX_PACKS) {
        return NULL;
    }
    lv_translation_pack_t *p = &s_packs[s_pack_count];
    memset(p, 0, sizeof(*p));
    p->languages    = languages;
    p->tags         = tags;
    p->translations = translations;
    while (languages[p->lang_count] && p->lang_count < UINT16_MAX) p->lang_count++;
    while (tags[p->tag_count] && p->tag_count < UINT16_MAX) p->tag_count++;
    if (p->lang_count == 0) return NULL;

    // Sorted index (insertion sort, once per pack; lookups then cost log2(n) strcmp).
    uint16_t room = (uint16_t)(OE_LVGL_TRANSLATION_MAX_TAGS - s_index_used);
    p->index_base = s_index_used;
    p->indexed    = p->tag_count < room ? p->tag_count : room;
    uint16_t *ix  = &s_index[p->index_base];
    for (uint16_t i = 0; i < p->indexed; i++) {
        uint16_t j = i;
        while (j > 0 && strcmp(tags[ix[j - 1]], tags[i]) > 0) {
            ix[j] = ix[j - 1];
            j--;
        }
        ix[j] = i;
    }
    s_index_used = (uint16_t)(s_index_used + p->indexed);
    p->cur_lang  = lang_index(p, s_lang);
    s_pack_count++;
    if (s_lang[0]) refresh_tagged(); // Labels tagged before their pack existed resolve now
    return p;
}

void lv_translation_set_language(const char *lang) {
    if (!lang) lang = "";
    size_t n = strlen(lang);
    if (n >= sizeof(s_lang)) n = sizeof(s_lang) - 1;
    memcpy(s_lang, lang, n);
    s_lang[n] = '\0';
    for (uint8_t k = 0; k < s_pack_count; k++) s_packs[k].cur_lang = lang_index(&s_packs[k], s_lang);

    refresh_tagged();

    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx) return;
    int kb = kb_lang_for(s_lang);
    for (uint16_t i = 0; i < OE_UI_MAX_OBJECTS; i++) {
        oe_ui_obj_t *o = &ctx->pool[i];
        if (!o->in_use) continue;
        if (kb >= 0 && o->type == OE_UI_TYPE_KEYBOARD && o->data.kb_custom == NULL &&
            o->data.kb_lang != (oe_ui_kb_lang_t)kb && (o->data.kb_lang_mask & (1u << kb))) {
            oe_ui_keyboard_set_lang(ctx, o, (oe_ui_kb_lang_t)kb);
        }
        // A callback may delete objects; in_use is re-checked for every later slot.
        lv_obj_send_event(o, LV_EVENT_TRANSLATION_LANGUAGE_CHANGED, (void *)s_lang);
    }
}

const char *lv_translation_get_language(void) { return s_lang; }

const char *lv_translation_get(const char *tag) { return resolve(tag, NULL); }

int32_t lv_translation_get_language_index(lv_translation_pack_t *pack, const char *lang_name) {
    return lang_index(pack, lang_name);
}

void lv_label_set_translation_tag(lv_obj_t *label, const char *tag) {
    int i = pool_idx(label);
    if (i < 0) return;
    if (!tag) {
        bit_clr((uint16_t)i);
        s_tag_of[i] = NULL;
        return;
    }
    const char *canon = NULL;
    const char *text  = resolve(tag, &canon);
    s_tag_of[i] = canon ? canon : tag;
    bit_set((uint16_t)i);
    oe_ui_label_set_text(oe_lvgl_get_ctx(), label, text);
}

const char *oe_lvgl_label_get_translation_tag(const lv_obj_t *label) {
    int i = pool_idx(label);
    return (i >= 0 && bit_get((uint16_t)i)) ? s_tag_of[i] : NULL;
}

uint32_t oe_lvgl_translation_tagged_count(void) {
    uint32_t n = 0;
    for (uint16_t w = 0; w < TAG_WORDS; w++) n += (uint32_t)__builtin_popcount(s_tagged[w]);
    return n;
}

bool oe_lvgl_translation_is_rtl(void) {
    static const char k_rtl[4][3] = { "he", "ar", "fa", "ur" };
    if (!s_lang[0] || !s_lang[1]) return false;
    if (s_lang[2] != '\0' && s_lang[2] != '-' && s_lang[2] != '_') return false;
    for (int i = 0; i < 4; i++) {
        if (s_lang[0] == k_rtl[i][0] && s_lang[1] == k_rtl[i][1]) return true;
    }
    return false;
}

void oe_lvgl_translation_reset(void) {
    memset(s_tagged, 0, sizeof(s_tagged));
    memset(s_tag_of, 0, sizeof(s_tag_of));
}

void oe_lvgl_translation_on_delete(const lv_obj_t *obj) {
    int i = pool_idx(obj);
    if (i < 0) return;
    bit_clr((uint16_t)i);
    s_tag_of[i] = NULL;
}

#endif // OE_LVGL_EXT_TRANSLATION
