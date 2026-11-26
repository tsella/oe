// oe-studio host preview runner.
//
// Linked with the real oe_ui / oe_gfx / oe_lvgl_compat sources (host stubs for ESP-IDF and the
// panel) and one project's generated C built with -DOE_STUDIO_PREVIEW. It runs the app the way
// the board does (lv_tick_inc + lv_timer_handler with front and back surfaces), then writes the
// active screen as big-endian RGB565 and the screen-space rectangle of every tagged object.
//
//   preview --page <i> [--lang <code>] [--ms <settle>] [--set name=value]... --out <file.rgb> [--rects <file.json>]
//
// Exit status: 0 ok, 2 usage error, 3 the page could not be shown.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "lvgl.h"
#include "oe_co5300.h" // Host stub (tests/host_stubs): the panel driver API this file implements
#include "oe_studio_preview.h"

namespace {

struct Tag {
    int line = 0, col = 0;
};
Tag g_tags[OE_UI_MAX_OBJECTS];

void on_delete(lv_obj_t *obj) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !obj) return;
    ptrdiff_t i = obj - ctx->pool;
    if (i >= 0 && i < OE_UI_MAX_OBJECTS) g_tags[i] = Tag{};
}

bool under(const lv_obj_t *o, const lv_obj_t *root) {
    for (; o; o = o->parent) if (o == root) return true;
    return false;
}

const char *type_name(int t) {
    switch (t) {
        case OE_UI_TYPE_SCREEN: return "screen";       case OE_UI_TYPE_CARD: return "box";
        case OE_UI_TYPE_LABEL: return "label";         case OE_UI_TYPE_BUTTON: return "button";
        case OE_UI_TYPE_SWITCH: return "switch";       case OE_UI_TYPE_CHECKBOX: return "checkbox";
        case OE_UI_TYPE_SLIDER: return "slider";       case OE_UI_TYPE_ARC: return "arc";
        case OE_UI_TYPE_BAR: return "bar";             case OE_UI_TYPE_DROPDOWN: return "dropdown";
        case OE_UI_TYPE_TEXT_INPUT: return "textarea"; case OE_UI_TYPE_KEYBOARD: return "keyboard";
        case OE_UI_TYPE_SCROLL: return "scroll";       case OE_UI_TYPE_MODAL: return "modal";
        case OE_UI_TYPE_SPINNER: return "spinner";     case OE_UI_TYPE_LED: return "led";
        case OE_UI_TYPE_LINE: return "line";           case OE_UI_TYPE_IMAGE: return "image";
        case OE_UI_TYPE_IMGBTN: return "imagebutton";  case OE_UI_TYPE_SCALE: return "scale";
        case OE_UI_TYPE_PICKER: return "roller";       case OE_UI_TYPE_TILEVIEW: return "tileview";
        case OE_UI_TYPE_BTNMATRIX: return "buttonmatrix"; case OE_UI_TYPE_SPINBOX: return "spinbox";
        case OE_UI_TYPE_TABLE: return "table";
        default: return "object";
    }
}

void json_str(FILE *f, const char *s) {
    std::fputc('"', f);
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') std::fprintf(f, "\\%c", c);
        else if (c < 0x20) std::fprintf(f, "\\u%04x", c);
        else std::fputc(c, f);
    }
    std::fputc('"', f);
}

void frames(int n) {
    for (int i = 0; i < n; i++) { lv_tick_inc(16); lv_timer_handler(); }
}

} // namespace

// Panel driver stubs (tests/host_stubs/oe_co5300.h): the preview has no panel, so pushes are
// accepted and dropped; streams still run their row callbacks so composite code paths execute.
extern "C" {
bool     g_stub_panel_accepts = true;
uint32_t g_stub_push_calls = 0, g_stub_stream_calls = 0;
uint16_t g_stub_panel[OE_DISP_W * OE_DISP_H];
uint32_t oe_co5300_push_rect(const uint16_t *fb, int x0, int y0, int x1, int y1) {
    g_stub_push_calls++;
    return fb ? (uint32_t)((x1 - x0 + 1) * (y1 - y0 + 1)) : 0;
}
uint32_t oe_co5300_push_circle_full(const uint16_t *fb) { return oe_co5300_push_rect(fb, 0, 0, OE_DISP_W - 1, OE_DISP_H - 1); }
uint32_t oe_co5300_push_circle_compose(const oe_co5300_layers_t *l) { return l ? (uint32_t)(OE_DISP_W * OE_DISP_H) : 0; }
uint32_t oe_co5300_push_rect_stream(int x0, int y0, int x1, int y1, oe_co5300_stream_cb_t cb, void *user) {
    g_stub_stream_calls++;
    if (!cb) return 0;
    static uint16_t chunk[OE_DISP_W * 16];
    for (int y = y0; y <= y1; y += 16) {
        int h = (y1 - y + 1) < 16 ? (y1 - y + 1) : 16;
        cb(chunk, x0, y, x1 - x0 + 1, h, user);
    }
    return (uint32_t)((x1 - x0 + 1) * (y1 - y0 + 1));
}
uint32_t oe_co5300_push_circle_stream(oe_co5300_stream_cb_t cb, void *user) {
    return oe_co5300_push_rect_stream(0, 0, OE_DISP_W - 1, OE_DISP_H - 1, cb, user);
}
uint32_t oe_co5300_push_circle_crossfade(const uint16_t *a, const uint16_t *b, uint32_t alpha, uint32_t mask) {
    (void)alpha; (void)mask;
    return a && b ? (uint32_t)(OE_DISP_W * OE_DISP_H) : 0;
}
}

extern "C" void oe_studio_tag(lv_obj_t *obj, int line, int col) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !obj) return;
    ptrdiff_t i = obj - ctx->pool;
    if (i >= 0 && i < OE_UI_MAX_OBJECTS) g_tags[i] = Tag{line, col};
}

int main(int argc, char **argv) {
    int page = 0, settle_ms = 1500;
    const char *lang = nullptr, *out = nullptr, *rects = nullptr;
    std::vector<std::pair<std::string, std::string>> sets;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        auto next = [&]() -> const char * {
            if (i + 1 >= argc) { std::fprintf(stderr, "%s needs a value\n", a.c_str()); std::exit(2); }
            return argv[++i];
        };
        if (a == "--page") page = std::atoi(next());
        else if (a == "--lang") lang = next();
        else if (a == "--ms") settle_ms = std::atoi(next());
        else if (a == "--out") out = next();
        else if (a == "--rects") rects = next();
        else if (a == "--set") {
            std::string kv = next();
            size_t eq = kv.find('=');
            if (eq == std::string::npos) { std::fprintf(stderr, "--set takes name=value\n"); return 2; }
            sets.emplace_back(kv.substr(0, eq), kv.substr(eq + 1));
        } else { std::fprintf(stderr, "unknown argument %s\n", a.c_str()); return 2; }
    }
    if (!out) { std::fprintf(stderr, "--out is required\n"); return 2; }
    int npages = 0;
    while (oe_studio_app.pages[npages]) npages++;
    if (page < 0 || page >= npages) { std::fprintf(stderr, "page %d does not exist (%d pages)\n", page, npages); return 3; }

    static oe_ui_ctx_t ui;
    oe_ui_ctx_init(&ui, OE_DISP_W, OE_DISP_H);
    oe_lvgl_bind_ctx(&ui);
    oe_ui_set_global_dither(&ui, OE_UI_DITHER_NONE);
    static oe_gfx_surface_t front, back;
    if (!oe_gfx_surface_alloc(&front) || !oe_gfx_surface_alloc(&back)) { std::fprintf(stderr, "out of memory\n"); return 3; }
    oe_lvgl_bind_display(&front, &back);
    oe_lvgl_add_delete_listener(on_delete);

    oe_studio_app.init();
    for (auto &kv : sets) {
        const oe_studio_var_t *v = oe_studio_app.vars;
        while (v->name && kv.first != v->name) v++;
        if (!v->name) { std::fprintf(stderr, "no state var '%s'\n", kv.first.c_str()); return 2; }
        switch (v->type) {
            case 'f': lv_subject_set_float(v->subject, (float)std::atof(kv.second.c_str())); break;
            case 's': lv_subject_copy_string(v->subject, kv.second.c_str()); break;
            case 'b': lv_subject_set_int(v->subject, kv.second == "true" || kv.second == "1"); break;
            default: lv_subject_set_int(v->subject, (int32_t)std::strtol(kv.second.c_str(), nullptr, 10)); break;
        }
    }
    if (lang) lv_translation_set_language(lang);
    frames(4);
    oe_studio_app.go(page);
    frames(settle_ms / 16 + 1);

    lv_obj_t *scr = lv_screen_active();
    if (!scr) { std::fprintf(stderr, "no active screen\n"); return 3; }
    // The image is a one-shot full render of the active screen (pixel-identical to the banded
    // partial path, as T102 checks)
    std::memset(front.px, 0, (size_t)OE_DISP_W * OE_DISP_H * 2);
    oe_ui_update_layout(&ui);
    oe_ui_render_screen_full(&ui, scr, &front);
    FILE *f = std::fopen(out, "wb");
    if (!f) { std::perror(out); return 3; }
    std::fwrite(front.px, 2, (size_t)OE_DISP_W * OE_DISP_H, f);
    std::fclose(f);

    if (rects) {
        FILE *r = std::fopen(rects, "w");
        if (!r) { std::perror(rects); return 3; }
        int used = 0;
        for (int i = 0; i < OE_UI_MAX_OBJECTS; i++) used += ui.pool[i].in_use ? 1 : 0;
        std::fprintf(r, "{\"w\":%d,\"h\":%d,\"pool_used\":%d,\"pool_max\":%d,\"page\":", OE_DISP_W, OE_DISP_H, used, OE_UI_MAX_OBJECTS);
        json_str(r, oe_studio_app.pages[page]);
        std::fprintf(r, ",\"objects\":[");
        bool first = true;
        for (int i = 0; i < OE_UI_MAX_OBJECTS; i++) {
            const lv_obj_t *o = &ui.pool[i];
            if (!o->in_use || !g_tags[i].line || !under(o, scr)) continue;
            bool hidden = false;
            for (const lv_obj_t *p = o; p; p = p->parent) if (p->flags & OE_UI_FLAG_HIDDEN) hidden = true;
            std::fprintf(r, "%s{\"line\":%d,\"col\":%d,\"type\":\"%s\",\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"hidden\":%s}", first ? "" : ",",
                         g_tags[i].line, g_tags[i].col, type_name(o->type), o->abs_x, o->abs_y, o->w, o->h, hidden ? "true" : "false");
            first = false;
        }
        std::fprintf(r, "]}\n");
        std::fclose(r);
    }
    return 0;
}
