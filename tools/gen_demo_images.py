#!/usr/bin/env python3
# Copyright (c) 2026 Tom Sella (@tsella)
# SPDX-License-Identifier: MIT
"""Generate the oe-ui-kit image card assets (oe_demos/demos/kit_images.c).

The output has exactly the layout of LVGL 9's LVGLImage.py, so the demo exercises the same path a
ported LVGL project takes: converter-generated C arrays compiled unchanged against oe_lvgl_compat.
All art is drawn analytically (4x4 supersampled alpha); no dependencies.
"""
import math
import os

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "oe_demos", "demos", "kit_images.c")
SS = 4  # Supersampling per axis


def clamp(v, lo=0.0, hi=1.0):
    return lo if v < lo else hi if v > hi else v


def lerp(a, b, t):
    return tuple(a[i] + (b[i] - a[i]) * t for i in range(3))


def coverage(w, h, inside):
    """Per-pixel coverage of `inside(x, y)` (float pixel coords), 4x4 supersampled."""
    cov = []
    for y in range(h):
        row = []
        for x in range(w):
            n = 0
            for sy in range(SS):
                for sx in range(SS):
                    if inside(x + (sx + 0.5) / SS, y + (sy + 0.5) / SS):
                        n += 1
            row.append(n / (SS * SS))
        cov.append(row)
    return cov


def rgb565(c):
    r, g, b = (int(round(clamp(v / 255.0) * 255)) for v in c)
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)


def rgb565a8(w, h, color, alpha):
    """LVGL 9 RGB565A8: little-endian RGB565 plane, then the A8 plane."""
    out = []
    for y in range(h):
        for x in range(w):
            v = rgb565(color(x + 0.5, y + 0.5))
            out += [v & 0xFF, v >> 8]
    for y in range(h):
        for x in range(w):
            out.append(int(round(alpha[y][x] * 255)))
    return out


def emit(name, cf, w, h, stride, data):
    attr = "LV_ATTRIBUTE_" + name.upper()
    lines = [f"#ifndef {attr}", f"#define {attr}", "#endif", "",
             "static const", f"LV_ATTRIBUTE_MEM_ALIGN LV_ATTRIBUTE_LARGE_CONST {attr}",
             f"uint8_t {name}_map[] = {{", ""]
    for i in range(0, len(data), 32):
        lines.append("    " + ",".join(f"0x{b:02x}" for b in data[i:i + 32]) + ",")
    lines += ["", "};", "", f"const lv_image_dsc_t {name} = {{",
              "  .header.magic = LV_IMAGE_HEADER_MAGIC,",
              f"  .header.cf = {cf},",
              "  .header.flags = 0,",
              f"  .header.w = {w},",
              f"  .header.h = {h},",
              f"  .header.stride = {stride},",
              f"  .data_size = sizeof({name}_map),",
              f"  .data = {name}_map,",
              "};", "", ""]
    return "\n".join(lines)


def orb():
    """64x64 planet with a ring and an orange pointer, so rotation is visible."""
    W = H = 64
    cx = cy = 32.0
    R = 26.0

    def in_tri(x, y):  # Pointer at 12 o'clock
        return y > 7 and y < 22 and abs(x - cx) < (y - 7) * 0.45

    def in_ring(x, y):
        dx, dy = x - cx, (y - cy) * 3.2
        d = math.hypot(dx, dy)
        return 29.0 < d < 34.0 and not (dy < 0 and math.hypot(x - cx, y - cy) < R)

    def inside(x, y):
        return math.hypot(x - cx, y - cy) <= R or in_ring(x, y) or in_tri(x, y)

    def color(x, y):
        if in_tri(x, y):
            return (255, 150, 40)
        if in_ring(x, y):
            return (240, 210, 140)
        # Sphere: light from the top-left
        nx, ny = (x - cx) / R, (y - cy) / R
        lit = clamp(0.55 - 0.5 * nx - 0.6 * ny + 0.15)
        base = lerp((30, 40, 120), (40, 200, 210), lit)
        spec = clamp(1.0 - math.hypot(nx + 0.45, ny + 0.5) * 3.0) ** 2
        return lerp(base, (255, 255, 255), spec * 0.8)

    return emit("kit_orb", "LV_COLOR_FORMAT_RGB565A8", W, H, W * 2,
                rgb565a8(W, H, color, coverage(W, H, inside)))


def bolt():
    """32x32 A8 lightning bolt (alpha only: the image's recolour sets its colour)."""
    pts = [(19, 1), (6, 18), (15, 18), (11, 31), (26, 12), (17, 12), (22, 1)]

    def inside(x, y):
        c = False
        for i in range(len(pts)):
            (x1, y1), (x2, y2) = pts[i], pts[i - 1]
            if (y1 > y) != (y2 > y) and x < (x2 - x1) * (y - y1) / (y2 - y1) + x1:
                c = not c
        return c

    cov = coverage(32, 32, inside)
    data = [int(round(a * 255)) for row in cov for a in row]
    return emit("kit_bolt", "LV_COLOR_FORMAT_A8", 32, 32, 32, data)


def pill(tag, top, bot):
    """Image-button parts: left / right half-rounds (14x44) and a 4x44 middle slice."""
    H, r = 44, 14

    def color(x, y):
        return lerp(top, bot, y / H)

    out = ""
    # Half-round: a stadium end cap of radius H/2 squeezed into r px
    def cap(x, y, flip):
        u = (r - x) if not flip else x
        ry = H / 2.0
        return (u / r) ** 2 + ((y - ry) / ry) ** 2 <= 1.0 or u <= 0
    left = coverage(r, H, lambda x, y: cap(x, y, False))
    right = coverage(r, H, lambda x, y: cap(x, y, True))
    mid = [[1.0] * 4 for _ in range(H)]
    out += emit(f"kit_pill_{tag}l", "LV_COLOR_FORMAT_RGB565A8", r, H, r * 2, rgb565a8(r, H, color, left))
    out += emit(f"kit_pill_{tag}m", "LV_COLOR_FORMAT_RGB565A8", 4, H, 8, rgb565a8(4, H, color, mid))
    out += emit(f"kit_pill_{tag}r", "LV_COLOR_FORMAT_RGB565A8", r, H, r * 2, rgb565a8(r, H, color, right))
    return out


def main():
    head = """// Generated by tools/gen_demo_images.py: do not edit.
// Same layout as LVGL 9's LVGLImage.py output, compiled unchanged against oe_lvgl_compat.
#if defined(LV_LVGL_H_INCLUDE_SIMPLE)
#include "lvgl.h"
#elif defined(LV_BUILD_TEST)
#include "../lvgl.h"
#else
#include "lvgl/lvgl.h"
#endif

#ifndef LV_ATTRIBUTE_MEM_ALIGN
#define LV_ATTRIBUTE_MEM_ALIGN
#endif

"""
    body = orb() + bolt()
    body += pill("", (90, 110, 255), (40, 50, 170))   # Released
    body += pill("p", (150, 170, 255), (80, 95, 220))  # Pressed
    body += pill("c", (255, 190, 60), (220, 120, 20))  # Checked
    with open(OUT, "w") as f:
        f.write(head + body)
    print(OUT)


if __name__ == "__main__":
    main()
