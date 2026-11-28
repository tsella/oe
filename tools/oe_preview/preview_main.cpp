// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// oe-studio host preview runner.
//
// Linked with the real oe_ui / oe_gfx / oe_lvgl_compat sources (host stubs for ESP-IDF and the
// panel) and one project's generated C built with -DOE_STUDIO_PREVIEW. It runs the app the way
// the board does (through its frame hook, with front and back surfaces), then writes the
// active screen as big-endian RGB565 and the screen-space rectangle of every tagged object.
//
//   preview --page <i> [--lang <code>] [--ms <settle>] [--set name=value]... (--out <file.rgb> | --rects-only) [--rects <file.json>]
//
// Exit status: 0 ok, 2 usage error, 3 the page could not be shown.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "oe_co5300.h" // Host stub (tests/host_stubs): the panel driver API this file implements
#include "oe_ui_compose.h"
#include "oe_studio_preview.h"

namespace {

struct Tag {
    int line = 0, col = 0;
};
Tag g_tags[OE_UI_MAX_OBJECTS];

oe_ui_ctx_t g_ui; // The app's context (each generated app is set up on it)

void on_delete(oe_ui_obj_t *obj) {
    oe_ui_ctx_t *ctx = &g_ui;
    if (!obj) return;
    ptrdiff_t i = obj - ctx->pool;
    if (i >= 0 && i < OE_UI_MAX_OBJECTS) g_tags[i] = Tag{};
}

bool under(const oe_ui_obj_t *o, const oe_ui_obj_t *root) {
    for (; o; o = o->parent) if (o == root) return true;
    return false;
}

const char *type_name(const oe_ui_obj_t *o) {
    if (!o) return "object";
    switch (o->type) {
        case OE_UI_TYPE_SCREEN: return "screen";
        case OE_UI_TYPE_CARD:
            if (oe_ui_menu_header(const_cast<oe_ui_obj_t *>(o))) return "menu";
            if (oe_ui_tabview_bar(const_cast<oe_ui_obj_t *>(o))) return "tabview";
            if (oe_ui_msgbox_content(const_cast<oe_ui_obj_t *>(o))) return "msgbox";
            return "box";
        case OE_UI_TYPE_LABEL: return "label";         case OE_UI_TYPE_BUTTON: return "button";
        case OE_UI_TYPE_SWITCH: return "switch";       case OE_UI_TYPE_CHECKBOX: return "checkbox";
        case OE_UI_TYPE_SLIDER: return "slider";       case OE_UI_TYPE_ARC: return "arc";
        case OE_UI_TYPE_BAR: return "bar";             case OE_UI_TYPE_DROPDOWN: return "dropdown";
        case OE_UI_TYPE_TEXT_INPUT: return "textarea"; case OE_UI_TYPE_KEYBOARD: return "keyboard";
        case OE_UI_TYPE_SCROLL: return "scroll";
        case OE_UI_TYPE_MODAL:
            if (oe_ui_msgbox_content(const_cast<oe_ui_obj_t *>(o))) return "msgbox";
            return "modal";
        case OE_UI_TYPE_SPINNER: return "spinner";     case OE_UI_TYPE_LED: return "led";
        case OE_UI_TYPE_LINE: return "line";           case OE_UI_TYPE_IMAGE: return "image";
        case OE_UI_TYPE_IMGBTN: return "imagebutton";  case OE_UI_TYPE_SCALE: return "scale";
        case OE_UI_TYPE_PICKER: return "roller";       case OE_UI_TYPE_ROLLER: return "roller";
        case OE_UI_TYPE_TILEVIEW: return "tileview";   case OE_UI_TYPE_TOAST: return "toast";
        case OE_UI_TYPE_BTNMATRIX: return "buttonmatrix"; case OE_UI_TYPE_SPINBOX: return "spinbox";
        case OE_UI_TYPE_TABLE: return "table";         case OE_UI_TYPE_CHART: return "chart";
        case OE_UI_TYPE_CALENDAR: return "calendar";   case OE_UI_TYPE_QRCODE: return "qrcode";
        case OE_UI_TYPE_SPANGROUP: return "spangroup"; case OE_UI_TYPE_GIF: return "gif";
#ifdef OE_UI_TYPE_LIST
        case OE_UI_TYPE_LIST: return "list";
#endif
#ifdef OE_UI_TYPE_MENU
        case OE_UI_TYPE_MENU: return "menu";
#endif
#ifdef OE_UI_TYPE_TABVIEW
        case OE_UI_TYPE_TABVIEW: return "tabview";
#endif
        default: return "object";
    }
}

void json_str(FILE *f, const char *s) {
    if (!s) s = "";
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
    for (int i = 0; i < n; i++) oe_studio_app.frame(nullptr);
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
uint32_t oe_disp_push_rect(const uint16_t *fb, int x0, int y0, int x1, int y1) { return oe_co5300_push_rect(fb, x0, y0, x1, y1); }
uint32_t oe_disp_push_frame_full(const uint16_t *fb) { return oe_co5300_push_circle_full(fb); }
uint32_t oe_disp_push_frame_compose(const oe_disp_layers_t *l) { return oe_co5300_push_circle_compose(l); }
uint32_t oe_disp_push_rect_stream(int x0, int y0, int x1, int y1, oe_disp_stream_cb_t cb, void *user) { return oe_co5300_push_rect_stream(x0, y0, x1, y1, cb, user); }
uint32_t oe_disp_push_frame_stream(oe_disp_stream_cb_t cb, void *user) { return oe_co5300_push_circle_stream(cb, user); }
uint32_t oe_disp_push_frame_crossfade(const uint16_t *a, const uint16_t *b, uint32_t alpha, uint32_t mask) { return oe_co5300_push_circle_crossfade(a, b, alpha, mask); }
}

extern "C" void oe_studio_tag(oe_ui_obj_t *obj, int line, int col) {
    oe_ui_ctx_t *ctx = &g_ui;
    if (!obj) return;
    ptrdiff_t i = obj - ctx->pool;
    if (i >= 0 && i < OE_UI_MAX_OBJECTS) g_tags[i] = Tag{line, col};
}

// ---------------------------------------------------------------------------
// Script mode (--script): one command per line on stdin, one JSON result per line on stdout.
// Drives the app like a user on the board: touch and 16 ms frames through the app's frame hook.
// ---------------------------------------------------------------------------
namespace {

oe_touch_sample_t touch(int x, int y, bool down, bool edge) {
    oe_touch_sample_t tp = {};
    tp.pressed = down;
    tp.just_pressed = down && edge;
    tp.just_released = !down && edge;
    tp.x = tp.start_x = (int16_t)x;
    tp.y = tp.start_y = (int16_t)y;
    return tp;
}
void frame_with(const oe_touch_sample_t *tp) { oe_studio_app.frame(tp); }

oe_ui_obj_t *active_screen() { return g_ui.active_screen; }

oe_ui_obj_t *find_tagged(int line, int col) {
    oe_ui_ctx_t *ctx = &g_ui;
    oe_ui_obj_t *scr = active_screen();
    oe_ui_obj_t *best = nullptr;
    for (int i = 0; i < OE_UI_MAX_OBJECTS; i++) {
        oe_ui_obj_t *o = &ctx->pool[i];
        if (!o->in_use || g_tags[i].line != line || g_tags[i].col != col) continue;
        if (under(o, scr)) return o;
        if (!best) best = o;
    }
    return best;
}
bool hidden(const oe_ui_obj_t *o) {
    for (const oe_ui_obj_t *p = o; p; p = p->parent) if (p->flags & OE_UI_FLAG_HIDDEN) return true;
    return false;
}
const char *text_of(const oe_ui_obj_t *o) {
    if (o->type == OE_UI_TYPE_LABEL || o->type == OE_UI_TYPE_CHECKBOX || o->type == OE_UI_TYPE_TEXT_INPUT) return o->data.text;
    for (uint8_t i = 0; i < o->child_count; i++) if (o->children[i]->type == OE_UI_TYPE_LABEL) return o->children[i]->data.text;
    return o->data.text;
}
bool value_of(oe_ui_obj_t *o, long *out) {
    switch (o->type) {
        case OE_UI_TYPE_SLIDER: case OE_UI_TYPE_ARC: case OE_UI_TYPE_BAR: case OE_UI_TYPE_SPINBOX: *out = o->data.value; return true;
        case OE_UI_TYPE_PICKER: *out = (long)oe_ui_picker_get_selected(o); return true;
        case OE_UI_TYPE_DROPDOWN: *out = (long)oe_ui_dropdown_get_selected(o); return true;
        case OE_UI_TYPE_SWITCH: case OE_UI_TYPE_CHECKBOX: *out = (o->state & OE_UI_STATE_CHECKED) ? 1 : 0; return true;
        default: return false;
    }
}
void out_err(const char *msg) {
    std::printf("{\"ok\":false,\"error\":");
    json_str(stdout, msg);
    std::printf("}\n");
    std::fflush(stdout);
}

bool read_script_line(std::string &out) {
    out.clear();
    char chunk[4096];
    while (std::fgets(chunk, sizeof chunk, stdin)) {
        out.append(chunk);
        if (!out.empty() && out.back() == '\n') break;
    }
    if (out.empty() && std::feof(stdin)) return false;
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
    return true;
}

int run_script(oe_gfx_surface_t *front) {
    std::string ln;
    while (read_script_line(ln)) {
        size_t first = ln.find_first_not_of(' ');
        if (first == std::string::npos) continue;
        size_t cmd_end = ln.find(' ', first);
        std::string c = (cmd_end == std::string::npos) ? ln.substr(first) : ln.substr(first, cmd_end - first);
        std::string tail = (cmd_end == std::string::npos) ? std::string() : ln.substr(cmd_end + 1);
        size_t rest_pos = tail.find_first_not_of(' ');
        std::string trimmed = (rest_pos == std::string::npos) ? std::string() : tail.substr(rest_pos);
        const char *rest = trimmed.c_str();
        int x0, y0, x1, y1, ms, line, col;
        if (c == "wait" && std::sscanf(rest, "%d", &ms) == 1) {
            for (int i = 0; i < ms / 16 + 1; i++) frame_with(nullptr);
            std::printf("{\"ok\":true}\n");
        } else if (c == "go" && std::sscanf(rest, "%d", &x0) == 1) {
            oe_studio_app.go(x0);
            frames(4);
            std::printf("{\"ok\":true}\n");
        } else if (c == "tap" && std::sscanf(rest, "%d %d", &x0, &y0) == 2) {
            oe_touch_sample_t d = touch(x0, y0, true, true), u = touch(x0, y0, false, true);
            frame_with(&d);
            frame_with(&u);
            frame_with(nullptr);
            std::printf("{\"ok\":true}\n");
        } else if (c == "hold" && std::sscanf(rest, "%d %d %d", &x0, &y0, &ms) == 3) {
            oe_touch_sample_t d = touch(x0, y0, true, true), h = touch(x0, y0, true, false), u = touch(x0, y0, false, true);
            frame_with(&d);
            for (int i = 0; i < ms / 16; i++) frame_with(&h);
            frame_with(&u);
            frame_with(nullptr);
            std::printf("{\"ok\":true}\n");
        } else if (c == "drag" && std::sscanf(rest, "%d %d %d %d %d", &x0, &y0, &x1, &y1, &ms) == 5) {
            int steps = ms / 16 < 2 ? 2 : ms / 16;
            oe_touch_sample_t d = touch(x0, y0, true, true);
            frame_with(&d);
            int px = x0, py = y0;
            for (int k = 1; k <= steps; k++) {
                int x = x0 + (x1 - x0) * k / steps, y = y0 + (y1 - y0) * k / steps;
                oe_touch_sample_t m = touch(x, y, true, false);
                m.start_x = (int16_t)x0;
                m.start_y = (int16_t)y0;
                m.dx = (int16_t)(x - px);
                m.dy = (int16_t)(y - py);
                px = x; py = y;
                frame_with(&m);
            }
            oe_touch_sample_t u = touch(x1, y1, false, true);
            u.start_x = (int16_t)x0;
            u.start_y = (int16_t)y0;
            u.vx = (float)(x1 - x0) * 1000.0f / (float)(ms > 0 ? ms : 16);
            u.vy = (float)(y1 - y0) * 1000.0f / (float)(ms > 0 ? ms : 16);
            frame_with(&u);
            frame_with(nullptr);
            std::printf("{\"ok\":true}\n");
        } else if (c == "set" && !trimmed.empty()) {
            size_t sp = trimmed.find(' ');
            std::string var_name = (sp == std::string::npos) ? trimmed : trimmed.substr(0, sp);
            std::string var_val  = (sp == std::string::npos) ? std::string() : trimmed.substr(sp + 1);
            if (!oe_studio_app.set_var(var_name.c_str(), var_val.c_str())) { out_err("no such state var"); continue; }
            frame_with(nullptr);
            std::printf("{\"ok\":true}\n");
        } else if (c == "lang" && !trimmed.empty()) {
            size_t sp = trimmed.find(' ');
            std::string lang_id = (sp == std::string::npos) ? trimmed : trimmed.substr(0, sp);
            oe_studio_app.set_language(lang_id.c_str());
            frame_with(nullptr);
            std::printf("{\"ok\":true}\n");
        } else if (c == "get" && !trimmed.empty()) {
            size_t sp = trimmed.find(' ');
            std::string var_name = (sp == std::string::npos) ? trimmed : trimmed.substr(0, sp);
            char val[4096];
            if (!oe_studio_app.get_var(var_name.c_str(), val, sizeof val)) { out_err("no such state var"); continue; }
            std::printf("{\"ok\":true,\"value\":%s}\n", val);
        } else if ((c == "find" || c == "text" || c == "value") && std::sscanf(rest, "%d %d", &line, &col) == 2) {
            oe_ui_obj_t *o = find_tagged(line, col);
            if (!o) { std::printf("{\"ok\":true,\"exists\":false}\n"); std::fflush(stdout); continue; }
            oe_ui_update_layout(&g_ui);
            std::printf("{\"ok\":true,\"exists\":true,\"shown\":%s,\"onscreen\":%s,\"type\":\"%s\",\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d",
                        hidden(o) ? "false" : "true", under(o, active_screen()) ? "true" : "false", type_name(o), o->abs_x, o->abs_y, o->w, o->h);
            if (c == "text") { std::printf(",\"text\":"); json_str(stdout, text_of(o)); }
            long v;
            if (c == "value") { if (value_of(o, &v)) std::printf(",\"value\":%ld", v); else std::printf(",\"value\":null"); }
            std::printf("}\n");
        } else if (c == "page") {
            int cur = oe_studio_app.current();
            std::printf("{\"ok\":true,\"page\":");
            json_str(stdout, cur >= 0 ? oe_studio_app.pages[cur] : "");
            std::printf(",\"busy\":%s}\n", oe_ui_screen_trans_busy(&g_ui) ? "true" : "false");
        } else if (c == "snap" && !tail.empty()) {
            std::string snap_path = tail;
            while (!snap_path.empty() && snap_path.front() == ' ') snap_path.erase(snap_path.begin());
            if (snap_path.empty()) { out_err("unknown or malformed command"); continue; }
            oe_ui_obj_t *scr = active_screen();
            if (!scr) { out_err("no active screen"); continue; }
            oe_ui_ctx_t *ctx = &g_ui;
            std::memset(front->px, 0, (size_t)OE_DISP_W * OE_DISP_H * 2);
            oe_ui_update_layout(ctx);
            oe_ui_render_screen_full(ctx, scr, front);
            FILE *f = std::fopen(snap_path.c_str(), "wb");
            if (!f) { out_err("cannot write the snapshot"); continue; }
            size_t n_px = (size_t)OE_DISP_W * OE_DISP_H;
            bool wrote_ok = (std::fwrite(front->px, 2, n_px, f) == n_px);
            if (std::fclose(f) != 0 || !wrote_ok) { out_err("cannot write the snapshot"); continue; }
            std::printf("{\"ok\":true}\n");
        } else {
            out_err("unknown or malformed command");
            continue;
        }
        std::fflush(stdout);
    }
    return 0;
}

} // namespace

int main(int argc, char **argv) {
    int page = 0, settle_ms = 1500;
    const char *lang = nullptr, *out = nullptr, *rects = nullptr;
    bool script = false;
    bool rects_only = false;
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
        else if (a == "--rects-only") rects_only = true;
        else if (a == "--script") script = true;
        else if (a == "--set") {
            std::string kv = next();
            size_t eq = kv.find('=');
            if (eq == std::string::npos) { std::fprintf(stderr, "--set takes name=value\n"); return 2; }
            sets.emplace_back(kv.substr(0, eq), kv.substr(eq + 1));
        } else { std::fprintf(stderr, "unknown argument %s\n", a.c_str()); return 2; }
    }
    if (!out && !script && !rects_only) { std::fprintf(stderr, "--out is required\n"); return 2; }
    int npages = 0;
    while (oe_studio_app.pages[npages]) npages++;
    if (page < 0 || page >= npages) { std::fprintf(stderr, "page %d does not exist (%d pages)\n", page, npages); return 3; }

    oe_ui_ctx_init(&g_ui, OE_DISP_W, OE_DISP_H);
    oe_ui_set_global_dither(&g_ui, OE_UI_DITHER_NONE);
    static oe_gfx_surface_t front, back;
    if (!oe_gfx_surface_alloc(&front) || !oe_gfx_surface_alloc(&back)) { std::fprintf(stderr, "out of memory\n"); return 3; }
    oe_studio_app.setup(&g_ui, &front, &back);
    oe_studio_app.watch_delete(on_delete);
    for (auto &kv : sets) {
        if (!oe_studio_app.set_var(kv.first.c_str(), kv.second.c_str())) { std::fprintf(stderr, "no state var '%s'\n", kv.first.c_str()); return 2; }
    }
    if (lang) oe_studio_app.set_language(lang);
    frames(4);
    if (script) { // The app starts on its start page; the script navigates and checks
        std::setvbuf(stdout, nullptr, _IOLBF, 0);
        return run_script(&front);
    }
    oe_studio_app.go(page);
    frames(settle_ms / 16 + 1);

    oe_ui_obj_t *scr = active_screen();
    if (!scr) { std::fprintf(stderr, "no active screen\n"); return 3; }
    oe_ui_update_layout(&g_ui);

    if (!rects_only && out) {
        // The image is a one-shot full render of the active screen (pixel-identical to the banded
        // partial path, as T102 checks)
        std::memset(front.px, 0, (size_t)OE_DISP_W * OE_DISP_H * 2);
        oe_ui_render_screen_full(&g_ui, scr, &front);
        FILE *f = std::fopen(out, "wb");
        if (!f) { std::perror(out); return 3; }
        std::fwrite(front.px, 2, (size_t)OE_DISP_W * OE_DISP_H, f);
        std::fclose(f);
    }

    if (rects) {
        FILE *r = std::fopen(rects, "w");
        if (!r) { std::perror(rects); return 3; }
        int used = 0;
        for (int i = 0; i < OE_UI_MAX_OBJECTS; i++) used += g_ui.pool[i].in_use ? 1 : 0;
        std::fprintf(r, "{\"w\":%d,\"h\":%d,\"pool_used\":%d,\"pool_max\":%d,\"page\":", OE_DISP_W, OE_DISP_H, used, OE_UI_MAX_OBJECTS);
        json_str(r, oe_studio_app.pages[page]);
        std::fprintf(r, ",\"objects\":[");
        bool first = true;
        for (int i = 0; i < OE_UI_MAX_OBJECTS; i++) {
            const oe_ui_obj_t *o = &g_ui.pool[i];
            if (!o->in_use || !g_tags[i].line || !under(o, scr)) continue;
            bool is_hidden = false;
            for (const oe_ui_obj_t *p = o; p; p = p->parent) if (p->flags & OE_UI_FLAG_HIDDEN) is_hidden = true;
            std::fprintf(r, "%s{\"line\":%d,\"col\":%d,\"type\":\"%s\",\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"hidden\":%s}", first ? "" : ",",
                         g_tags[i].line, g_tags[i].col, type_name(o), o->abs_x, o->abs_y, o->w, o->h, is_hidden ? "true" : "false");
            first = false;
        }
        std::fprintf(r, "]}\n");
        std::fclose(r);
    }
    return 0;
}
