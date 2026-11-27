#!/usr/bin/env python3
# Copyright (c) 2026 Tom Sella (@tsella)
# SPDX-License-Identifier: MIT
"""Render the three-way UI benchmark (bench/README.md) as light and dark SVGs for README.md.

No dependencies: writes plain SVG. Numbers are the board measurements in bench/README.md.
Palette: reference categorical slots 1-3, validated for both surfaces (dataviz validator).
"""
import os

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "docs", "benchmarks", "charts")

STACKS = [  # (label, detail)
    ("Stock", "Waveshare BSP + LVGL 8.4"),
    ("LVGL on oe drivers", "LVGL 8.4 + oe_co5300"),
    ("optimi_embedded", "oe_ui + oe_lvgl_compat + oe drivers"),
]
# scene, what, avg ms per stack, slow frames per stack, banded (oe paints 1/3 of the screen per frame)
SMALL = [
    ("Label", "one text update", (2.02, 1.71, 0.67), (0, 0, 0), False),
    ("Widgets", "slider + arc + bar", (7.74, 6.39, 2.10), (0, 0, 0), False),
]
LARGE = [
    ("Full redraw", "screen colour per frame", (39.63, 30.15, 9.42), (107, 161, 0), True),
    ("Scroll", "20-row list, 6 px/frame", (34.77, 25.78, 8.41), (119, 185, 0), True),
    ("Slide", "MOVE_LEFT screen load", (38.35, 28.25, 10.33), (74, 124, 0), False),
    ("Fade", "FADE_ON screen load", (99.67, 89.88, 14.40), (38, 42, 0), False),
]

THEMES = {
    "light": dict(bg="#fcfcfb", panel="#f4f4f1", ink="#0b0b0b", ink2="#52514e", muted="#8a8984",
                  grid="#e4e3de", budget="#b45309", series=("#2a78d6", "#eb6834", "#1baf7a")),
    "dark": dict(bg="#1a1a19", panel="#222220", ink="#f0efec", ink2="#c3c2b7", muted="#8f8e86",
                 grid="#33332f", budget="#f5a524", series=("#3987e5", "#d95926", "#199e70")),
}

W = 960
FONT = "-apple-system, BlinkMacSystemFont, 'Segoe UI', Helvetica, Arial, sans-serif"
LABEL_W = 170          # Scene label column
PLOT_X = 32 + LABEL_W  # Plot left edge
PLOT_W = W - PLOT_X - 150
BAR_H, BAR_GAP, GROUP_GAP = 13, 2, 20


def esc(s):
    return s.replace("&", "&amp;").replace("<", "&lt;")


def text(x, y, s, size, fill, weight=400, anchor="start", extra=""):
    return (f'<text x="{x}" y="{y}" font-size="{size}" font-weight="{weight}" fill="{fill}" '
            f'text-anchor="{anchor}" font-family="{FONT}"{extra}>{esc(s)}</text>')


def bar(x, y, w, h, fill):
    # Rounded data end, square baseline end
    r = min(4, w / 2, h / 2)
    if w <= 0:
        return ""
    return (f'<path d="M{x},{y} H{x + w - r} Q{x + w},{y} {x + w},{y + r} V{y + h - r} '
            f'Q{x + w},{y + h} {x + w - r},{y + h} H{x} Z" fill="{fill}"/>')


def panel(t, y, title, sub, scenes, xmax, ticks, budget):
    out = []
    out.append(text(32, y, title, 15, t["ink"], 650))
    out.append(text(32, y + 18, sub, 12, t["ink2"]))
    y += 34
    group_h = 3 * BAR_H + 2 * BAR_GAP
    h = len(scenes) * group_h + (len(scenes) - 1) * GROUP_GAP + 16
    sx = lambda v: PLOT_X + PLOT_W * v / xmax
    # Grid + ticks
    for tv in ticks:
        x = sx(tv)
        out.append(f'<line x1="{x:.1f}" y1="{y - 4}" x2="{x:.1f}" y2="{y + h - 12}" stroke="{t["grid"]}" stroke-width="1"/>')
        out.append(text(f"{x:.1f}", y + h + 2, f"{tv:g}", 11, t["muted"], anchor="middle"))
    out.append(text(PLOT_X + PLOT_W, y + h + 18, "ms per frame (lower is better)", 11, t["muted"], anchor="end"))
    if budget:
        x = sx(16)
        out.append(f'<line x1="{x:.1f}" y1="{y - 10}" x2="{x:.1f}" y2="{y + h - 12}" stroke="{t["budget"]}" '
                   f'stroke-width="1.5" stroke-dasharray="4 3"/>')
        out.append(text(f"{x + 5:.1f}", y - 2, "16 ms = 60 FPS budget", 11, t["budget"], 600))
    gy = y + 4
    for name, what, vals, slow, banded in scenes:
        out.append(text(32, gy + 17, name, 13, t["ink"], 600))
        out.append(text(32, gy + 33, what, 11, t["ink2"]))
        for i, v in enumerate(vals):
            by = gy + i * (BAR_H + BAR_GAP)
            out.append(bar(PLOT_X, by, sx(v) - PLOT_X, BAR_H, t["series"][i]))
            lab = f"{v:.2f} ms"
            if slow[i]:
                lab += f"  ·  {slow[i]} slow"
            if i == 2 and banded:
                lab += "  †"
            weight = 650 if i == 2 else 400
            # Halo keeps value labels readable where they cross the budget line
            halo = f' stroke="{t["bg"]}" stroke-width="4" stroke-linejoin="round" paint-order="stroke"'
            out.append(text(f"{sx(v) + 6:.1f}", by + BAR_H - 2, lab, 11, t["ink"] if i == 2 else t["ink2"], weight, extra=halo))
        gy += group_h + GROUP_GAP
    return out, y + h + 46


def render(mode):
    t = THEMES[mode]
    body = []
    y = 44
    body.append(text(32, y, "Same LVGL screens, three stacks, one board", 22, t["ink"], 700))
    body.append(text(32, y + 24, "Average render + push time per frame on the ESP32-S3-Touch-AMOLED-1.75C (466×466). "
                     "Idle: 0 frames on all three.", 12.5, t["ink2"]))
    # Hero numbers (vs stock)
    y += 52
    heroes = [("6.9×", "faster screen fades"), ("3.7×", "faster screen slides"),
              ("4.1×", "faster scrolling"), ("0", "frames over 16 ms")]
    cw = (W - 64 - 3 * 12) / 4
    for i, (big, small) in enumerate(heroes):
        x = 32 + i * (cw + 12)
        body.append(f'<rect x="{x:.1f}" y="{y}" width="{cw:.1f}" height="70" rx="10" fill="{t["panel"]}"/>')
        body.append(text(f"{x + 16:.1f}", y + 38, big, 28, t["series"][2] if mode == "dark" else t["ink"], 750))
        body.append(text(f"{x + 16:.1f}", y + 58, small + (" (vs stock)" if i < 3 else " (optimi_embedded)"), 12, t["ink2"]))
    # Legend
    y += 100
    colw = (W - 64) / 3
    for i, (lab, det) in enumerate(STACKS):
        lx = 32 + i * colw
        body.append(f'<rect x="{lx:.1f}" y="{y - 10}" width="12" height="12" rx="3" fill="{t["series"][i]}"/>')
        body.append(text(f"{lx + 18:.1f}", y, lab, 12.5, t["ink"], 650))
        body.append(text(f"{lx + 18:.1f}", y + 16, det, 11.5, t["ink2"]))
    y += 50
    p, y = panel(t, y, "Small updates", "a few widgets change each frame", SMALL, 10, [0, 2, 4, 6, 8, 10], False)
    body += p
    p, y = panel(t, y, "Large updates", "most of the screen changes each frame", LARGE, 110,
                 [0, 20, 40, 60, 80, 100], True)
    body += p
    body.append(text(32, y - 4, "† optimi_embedded spreads full-screen updates over 3 frames to stay under 16 ms "
                     "(each frame paints a third of the screen).", 11, t["ink2"]))
    body.append(text(32, y + 13, "Method, every scene and all counters: bench/README.md", 11, t["muted"]))
    H = y + 32
    return (f'<svg xmlns="http://www.w3.org/2000/svg" width="{W}" height="{H}" viewBox="0 0 {W} {H}" role="img" '
            f'aria-label="Frame time per scene for stock BSP plus LVGL, LVGL on oe drivers, and optimi_embedded">'
            f'<rect width="{W}" height="{H}" rx="14" fill="{t["bg"]}"/>' + "".join(body) + "</svg>\n")


if __name__ == "__main__":
    os.makedirs(OUT, exist_ok=True)
    for mode in THEMES:
        p = os.path.join(OUT, f"ui_stack_benchmark_{mode}.svg")
        with open(p, "w") as f:
            f.write(render(mode))
        print(p)
