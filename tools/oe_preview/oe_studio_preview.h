// Preview hooks shared by oe-studio generated C (built with -DOE_STUDIO_PREVIEW) and the host
// preview runner (preview_main.cpp). Firmware builds never include this file.
#ifndef OE_STUDIO_PREVIEW_H
#define OE_STUDIO_PREVIEW_H

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char   *name;
    lv_subject_t *subject;
    char          type; // 'i' int, 'f' float, 'b' bool (int subject), 's' string, 'c' colour
} oe_studio_var_t;

typedef struct {
    const char            *name;
    void                 (*init)(void);
    void                 (*go)(int page); // Instant load (no animation)
    const char *const     *pages;         // NULL-terminated
    const oe_studio_var_t *vars;          // { NULL } terminated
    int                  (*current)(void); // Index of the shown page (-1 before init)
} oe_studio_app_t;

// Generated code calls this once per object it creates (source line:col of its XML element)
void oe_studio_tag(lv_obj_t *obj, int line, int col);

extern const oe_studio_app_t oe_studio_app;

#ifdef __cplusplus
}
#endif

#endif // OE_STUDIO_PREVIEW_H
