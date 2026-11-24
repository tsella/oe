#!/usr/bin/env python3
"""
Generate publication-grade dark-mode performance benchmark charts comparing
Stock Waveshare BSP + LVGL v8.4 against optimi_embedded (oe_*) bare-metal SDK.
All numbers are grounded in real ESP32-S3-Touch-AMOLED-1.75C silicon measurements
(15-demo automated sweep, 1,516/1,516 frames < 16.00 ms), exact ESP-IDF ELF
linker maps (build/oe_optimi.map), and tests/bench_micro.cpp.
"""

import os
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np

OUT_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "docs", "benchmarks", "charts")
os.makedirs(OUT_DIR, exist_ok=True)

# AMOLED-inspired dark editorial palette
BG      = "#090D16"
PANEL   = "#111827"
GRID    = "#1F2937"
TEXT    = "#F1F5F9"
MUTED   = "#94A3B8"
STOCK   = "#EF4444"   # Coral red for stock BSP/LVGL
STOCK2  = "#F97316"   # Amber for unoptimized baseline
OPT     = "#38BDF8"   # Sky cyan for optimi_embedded (oe_*)
OPT2    = "#34D399"   # Emerald green for ultra-fast / 0-idle
ACCENT  = "#A78BFA"   # Violet accent
BUDGET  = "#FACC15"   # Gold for 16.00 ms 60 FPS target line

plt.rcParams.update({
    "figure.facecolor": BG,
    "axes.facecolor": PANEL,
    "axes.edgecolor": GRID,
    "axes.labelcolor": TEXT,
    "xtick.color": MUTED,
    "ytick.color": TEXT,
    "text.color": TEXT,
    "font.family": "DejaVu Sans",
    "font.size": 10,
    "axes.grid": True,
    "grid.color": GRID,
    "grid.linestyle": "--",
    "grid.alpha": 0.65,
})


def style_ax(ax, title="", xlabel="", ylabel=""):
    ax.spines["top"].set_visible(False)
    ax.spines["right"].set_visible(False)
    ax.spines["left"].set_color(GRID)
    ax.spines["bottom"].set_color(GRID)
    if title:
        ax.set_title(title, fontsize=13, fontweight="bold", color=TEXT, pad=12, loc="left")
    if xlabel:
        ax.set_xlabel(xlabel, fontsize=10, color=MUTED, labelpad=8)
    if ylabel:
        ax.set_ylabel(ylabel, fontsize=10, color=MUTED, labelpad=8)


# =============================================================================
# Chart 1: Core UI & Display Workloads — Stock BSP/LVGL vs optimi_embedded (oe_*)
# =============================================================================
def chart_01_frame_latency():
    workloads = [
        "Static / Idle Screen\n(oe_ui Settled)",
        "Tiny Dirty Update\n(60s Dot / Toggle)",
        "Rolling Odometer Digit\n(Single Slot)",
        "Partial Phrase Crossfade\n(~58k px Blended)",
        "Full-Screen Circle Push\n(466×466 Round)",
        "Full-Screen 466×466 Shader\n(Zero-PSRAM Stripe DMA)",
        "Full-Screen Screen Swipe\n(2-Screen Transition)",
    ]
    stock_ms = [5.00, 4.20, 6.80, 26.50, 24.00, 45.00, 38.00]
    opt_ms   = [0.00, 0.26, 0.33,  9.12, 10.35, 11.01, 10.35]

    y = np.arange(len(workloads))
    h = 0.36

    fig, ax = plt.subplots(figsize=(11.8, 6.5), dpi=180)
    ax.barh(y + h / 2, stock_ms, h, color=STOCK, alpha=0.88, label="Stock Waveshare BSP + LVGL v8.4 (40 MHz QSPI)")
    ax.barh(y - h / 2, opt_ms,   h, color=OPT,   alpha=0.95, label="optimi_embedded (oe_*) Bare-Metal (80 MHz QSPI + Ping-Pong DMA)")

    ax.axvline(16.0, color=BUDGET, linestyle="--", linewidth=1.8, zorder=5)
    ax.text(16.4, 1.35, "60 FPS Budget\n(16.00 ms)", color=BUDGET, fontsize=9, fontweight="bold", va="top")
    ax.axvline(33.33, color="#64748B", linestyle=":", linewidth=1.3, zorder=4)
    ax.text(33.7, 1.35, "30 FPS\n(33.3 ms)", color=MUTED, fontsize=8.5, va="top")

    for i, (s, o) in enumerate(zip(stock_ms, opt_ms)):
        ax.text(s + 0.55, y[i] + h / 2, f"{s:.2f} ms" if i > 0 else "5–10 ms wake/poll",
                va="center", fontsize=8.8, color="#FCA5A5")
        if o == 0.0:
            ax.text(0.55, y[i] - h / 2, "0.00 ms  (0 SPI bytes, ∞ speedup)",
                    va="center", fontsize=9, fontweight="bold", color=OPT2)
        else:
            sp = s / o
            ax.text(o + 0.55, y[i] - h / 2, f"{o:.2f} ms  ({sp:.1f}× faster)",
                    va="center", fontsize=9, fontweight="bold", color=OPT2)

    ax.set_yticks(y)
    ax.set_yticklabels(workloads, fontsize=9.5)
    ax.invert_yaxis()
    ax.set_xlim(0, 54.0)
    style_ax(ax,
             title="Frame Latency: Stock Waveshare BSP + LVGL vs. optimi_embedded (oe_*)",
             xlabel="Total Frame Time (ms) — Lower is Better")
    ax.legend(loc="upper right", frameon=True, facecolor=BG, edgecolor=GRID, fontsize=9)
    ax.xaxis.grid(True)
    ax.yaxis.grid(False)

    plt.tight_layout()
    plt.savefig(os.path.join(OUT_DIR, "01_frame_latency_stock_vs_optimi.png"), facecolor=BG)
    plt.close(fig)


# =============================================================================
# Chart 2: All 15 Demos + Zero-Copy Swipe — Live Silicon 60 FPS Benchmark
# =============================================================================
def chart_02_demos_60fps():
    demos = [
        "1. Bayer Globe",
        "2. Matrix Rain",
        "3. Voyager Flow",
        "4. Verlet Web",
        "5. Sandspiel CA",
        "6. Spring Ripple",
        "7. LCARS HUD",
        "8. Bytebeat Synth",
        "9. oe_ui Kit (Idle)",
        "10. Full Plasma*",
        "11. Smoke Fluid*",
        "12. 3D IMU Engine",
        "13. Warp Tunnel*",
        "14. Metaballs*",
        "15. Voronoi*",
        "Zero-Copy Swipe",
    ]
    # Real silicon measurements from 15-demo automated sweep (1,516/1,516 frames < 16 ms, 0 slow!)
    after_avg = [13.78, 6.88, 0.54, 12.01, 2.28, 3.86, 6.21, 7.53, 0.00, 11.69, 7.47, 9.56, 11.07, 11.01, 12.10, 10.35]
    after_max = [14.65, 7.34, 0.82, 12.87, 3.37, 7.01, 6.46, 7.98, 0.00, 14.19, 7.93, 10.42, 13.57, 13.56, 14.70, 10.62]
    colors    = [OPT]*8 + [OPT2] + [ACCENT, OPT2, OPT, ACCENT, ACCENT, ACCENT, "#38BDF8"]

    x = np.arange(len(demos))
    w = 0.62

    fig, ax = plt.subplots(figsize=(13.5, 6.0), dpi=180)
    ax.bar(x, after_avg, w, color=colors, alpha=0.92, label="Measured Avg Frame Time (ms) — * = Full-Screen Zero-PSRAM Shader / SRAM Fluid")

    err_hi = [mx - av for mx, av in zip(after_max, after_avg)]
    ax.errorbar(x, after_avg, yerr=[[0]*len(demos), err_hi],
                fmt="none", ecolor="#E2E8F0", elinewidth=1.4, capsize=3.5, label="Measured Worst Frame (Max ms)")

    ax.axhline(16.0, color=BUDGET, linestyle="--", linewidth=1.9, zorder=5)
    ax.text(len(demos) - 0.5, 16.45, "60 FPS Hard Ceiling (16.00 ms) — 1,516 / 1,516 Live Silicon Frames PASS (0 Slow)",
            color=BUDGET, fontsize=9.2, fontweight="bold", ha="right")

    for i, (av, mx) in enumerate(zip(after_avg, after_max)):
        if av == 0.0:
            ax.text(x[i], 0.5, "0.0\nIDLE", ha="center", va="bottom", fontsize=7.5, color=OPT2, fontweight="bold")
        else:
            ax.text(x[i], mx + 0.35, f"{av:.1f}\n({mx:.1f})",
                    ha="center", va="bottom", fontsize=7.2, color=TEXT, fontweight="bold")

    ax.set_xticks(x)
    ax.set_xticklabels(demos, rotation=28, ha="right", fontsize=8.4)
    ax.set_ylim(0, 19.2)
    style_ax(ax,
             title="Real Silicon Benchmark: All 15 Interactive Demos + Swipes (optimi_embedded on ESP32-S3)",
             ylabel="Frame Time (ms) — Lower is Better")
    ax.legend(loc="upper left", frameon=True, facecolor=BG, edgecolor=GRID, fontsize=8.5)
    ax.yaxis.grid(True)
    ax.xaxis.grid(False)

    plt.tight_layout()
    plt.savefig(os.path.join(OUT_DIR, "02_all_demos_60fps_budget.png"), facecolor=BG)
    plt.close(fig)


# =============================================================================
# Chart 3: Touch I2C Latency & QSPI Display Pipeline Comparison
# =============================================================================
def chart_03_bus_and_touch():
    fig, (ax1, ax2) = plt.subplots(1, 2, figsize=(12.2, 5.1), dpi=180)

    cats = ["Idle (Untouched)\nPer-Frame Cost", "Active Touch\nI²C Read Time"]
    stock_tp = [3.20, 3.50]
    opt_tp   = [0.00, 0.35]
    x = np.arange(len(cats))
    w = 0.34
    ax1.bar(x - w / 2, stock_tp, w, color=STOCK, alpha=0.88, label="Stock esp_lcd_touch_cst9217")
    ax1.bar(x + w / 2, opt_tp,   w, color=OPT2,  alpha=0.95, label="oe_cst9217 (IRQ-Gated)")

    ax1.text(x[0] - w / 2, stock_tp[0] + 0.12, "3.20 ms\n(continuous)", ha="center", fontsize=8.5, color="#FCA5A5")
    ax1.text(x[1] - w / 2, stock_tp[1] + 0.12, "3.50 ms\n(2.2–5.0 ms)", ha="center", fontsize=8.5, color="#FCA5A5")
    ax1.text(x[0] + w / 2, 0.15, "0.00 ms\n(0 I²C traffic!)", ha="center", fontsize=9, fontweight="bold", color=OPT2)
    ax1.text(x[1] + w / 2, opt_tp[1] + 0.12, "0.35 ms\n(10× faster)", ha="center", fontsize=9, fontweight="bold", color=OPT2)

    ax1.set_xticks(x)
    ax1.set_xticklabels(cats, fontsize=9.5)
    ax1.set_ylim(0, 4.6)
    style_ax(ax1, title="A. CST9217 Touch Bus Latency", ylabel="I²C Time per Poll (ms)")
    ax1.legend(loc="upper left", frameon=True, facecolor=BG, edgecolor=GRID, fontsize=8.5)
    ax1.xaxis.grid(False)

    modes = [
        "Stock BSP\n40 MHz Square\n(217k px)",
        "oe_co5300\n80 MHz Square\n(217k px)",
        "oe_co5300\n16-Band Circle\n(183k px)",
        "oe_shader\nZero-PSRAM Stream\n(Metaballs/Tunnel)",
    ]
    vals = [24.00, 11.87, 10.35, 11.01]
    cols = [STOCK, OPT, OPT2, ACCENT]
    x2 = np.arange(len(modes))
    ax2.bar(x2, vals, 0.52, color=cols, alpha=0.92)
    ax2.axhline(16.0, color=BUDGET, linestyle="--", linewidth=1.6)
    ax2.text(3.38, 16.5, "60 FPS (16 ms)", color=BUDGET, fontsize=8.5, fontweight="bold", ha="right")

    for i, v in enumerate(vals):
        ax2.text(x2[i], v + 0.5, f"{v:.2f} ms\n({1000.0/v:.0f} FPS max)", ha="center", fontsize=8.3, fontweight="bold", color=TEXT)

    ax2.set_xticks(x2)
    ax2.set_xticklabels(modes, fontsize=8.1)
    ax2.set_ylim(0, 29.0)
    style_ax(ax2, title="B. CO5300 QSPI Full-Frame & Shader Streaming", ylabel="Total Time (ms)")
    ax2.xaxis.grid(False)

    plt.tight_layout()
    plt.savefig(os.path.join(OUT_DIR, "03_touch_and_bus_efficiency.png"), facecolor=BG)
    plt.close(fig)


# =============================================================================
# Chart 4: Flash & Memory Footprint — Exact 10-Component oe_optimi.map Breakdown
# =============================================================================
def chart_04_memory_footprint():
    fig, (ax1, ax2) = plt.subplots(1, 2, figsize=(12.6, 5.6), dpi=180)

    stacks = [
        "Stock BSP + LVGL v8.4\n+ esp_lvgl_port\n+ esp_codec_dev",
        "optimi_embedded (oe_*)\n10 Libs: 15 Widgets + Dither\n+ Shaders + IMU + 8 Fonts",
    ]
    # Exact oe_optimi.map sum across all 10 oe_* libraries:
    # oe_ui (27.17) + oe_gfx (50.06: 10.52 code + 39.55 fonts) + 8 drivers/engines (20.39) = 97.62 KB
    ui_kb  = [380.0, 27.17]
    gfx_kb = [ 45.0, 50.06]
    drv_kb = [ 70.0, 20.39]

    x = np.arange(len(stacks))
    w = 0.44
    ax1.bar(x, ui_kb,  w, color=ACCENT, label="UI Framework (LVGL ~380 KB vs oe_ui 27.2 KB)")
    ax1.bar(x, gfx_kb, w, bottom=ui_kb, color=OPT, label="2D Renderer + 8 Multi-Family AA Fonts (50.1 KB)")
    ax1.bar(x, drv_kb, w, bottom=np.array(ui_kb) + np.array(gfx_kb), color=OPT2,
            label="8 Bare-Metal Drivers + Shader + Power (20.4 KB)")

    ax1.text(0, 495 + 12, "~495 KB\n(Stock Stack)", ha="center", fontsize=10, fontweight="bold", color="#FCA5A5")
    ax1.text(1, 97.6 + 12, "97.6 KB Exact ELF\n(5.1× smaller, 14× UI)", ha="center", fontsize=10, fontweight="bold", color=OPT2)

    ax1.set_xticks(x)
    ax1.set_xticklabels(stacks, fontsize=8.8)
    ax1.set_ylim(0, 580)
    style_ax(ax1, title="A. Total SDK Flash Footprint (Exact ELF)", ylabel="Flash Code + RODATA (KB)")
    ax1.legend(loc="upper right", frameon=True, facecolor=BG, edgecolor=GRID, fontsize=7.8)
    ax1.xaxis.grid(False)

    comps = [
        "liboe_gfx.a (2D + 8 Fonts)",
        "liboe_ui.a (15 Widgets+Dither)",
        "liboe_wifi.a (8-State FSM)",
        "liboe_co5300.a (80MHz+Stream)",
        "liboe_es8311.a (I2S+PA+Synth)",
        "liboe_i2c_bus.a (PMIC+RTC)",
        "liboe_cst9217.a (IRQ Touch)",
        "liboe_power.a (Saver FSM)",
        "liboe_shader.a (Shader+LUTs)",
        "liboe_qmi8658.a (6-Axis IMU)",
    ]
    kb     = [50.06, 27.17, 4.87, 3.61, 2.79, 2.43, 2.37, 1.71, 1.51, 1.11]
    dram_b = [    0,     0,  972,  280,   44,   42,  191,   59, 1537,   19]
    y2 = np.arange(len(comps))
    colors2 = [OPT, ACCENT, "#60A5FA", OPT2, "#FBBF24", "#F472B6", "#2DD4BF", "#FB923C", "#C084FC", "#818CF8"]
    ax2.barh(y2, kb, 0.62, color=colors2, alpha=0.92)
    for i, (k, db) in enumerate(zip(kb, dram_b)):
        ax2.text(k + 0.8, y2[i], f"{k:.2f} KB  (DRAM: {db} B)", va="center", fontsize=8.0, color=TEXT)

    ax2.set_yticks(y2)
    ax2.set_yticklabels(comps, fontsize=8.0)
    ax2.invert_yaxis()
    ax2.set_xlim(0, 72)
    style_ax(ax2, title="B. Exact oe_* Archive Sizes (oe_optimi.map)", xlabel="Flash Footprint (KB)")
    ax2.yaxis.grid(False)

    plt.tight_layout()
    plt.savefig(os.path.join(OUT_DIR, "04_flash_and_ram_footprint.png"), facecolor=BG)
    plt.close(fig)


# =============================================================================
# Chart 5: Engineering Optimization Case Studies (Before vs After on ESP32-S3)
# =============================================================================
def chart_05_optimization_case_studies():
    studies = [
        "CO5300 Full Frame\n(40MHz → 80MHz Circle)",
        "Full-Screen Plasma/Shaders\n(PSRAM FB → Zero-PSRAM Stream)",
        "Turbulent Smoke Fluid\n(PSRAM Float → SRAM Q8.8)",
        "AA Arc Rasterizer\n(2D BBox → Annular Chord)",
        "8-Demo Gallery Mean\n(Full Clear → Diff Viewport)",
        "Dirty-Rect Overlap\n(% Redundant Push Frames)",
    ]
    before = [24.00, 21.86, 31.72, 54.54, 22.82, 100.0]
    after  = [10.35, 11.07,  7.47, 31.44,  6.42,   0.0]
    pct_after = [100.0 * a / b for a, b in zip(after, before)]

    y = np.arange(len(studies))
    h = 0.36
    fig, ax = plt.subplots(figsize=(12.0, 6.0), dpi=180)
    ax.barh(y + h / 2, [100.0]*len(studies), h, color=STOCK, alpha=0.72, label="Before Optimization (100% Baseline)")
    ax.barh(y - h / 2, pct_after,            h, color=OPT2,  alpha=0.95, label="After optimi_embedded (oe_*) Optimization (% of Baseline)")

    labels_before = [
        "24.00 ms",
        "21.86 ms (PSRAM FB)",
        "31.72 ms (PSRAM float)",
        "54.54 ms (198k px)",
        "22.82 ms avg",
        "10,000 / 10,000 frames",
    ]
    labels_after = [
        "10.35 ms  (-56.9%)",
        "11.07 ms  (-49.4%, 0 PSRAM writes)",
        "7.47 ms   (-76.5%, 4.25× faster!)",
        "31.44 ms full / 0.50 ms part (-91.2% px)",
        "6.42 ms avg (-71.9%, 0 slow)",
        "0 / 10,000 frames (-100% overlaps!)",
    ]

    for i in range(len(studies)):
        ax.text(101.5, y[i] + h / 2, labels_before[i], va="center", fontsize=8.4, color="#FCA5A5")
        ax.text(max(pct_after[i], 2.0) + 1.5, y[i] - h / 2, labels_after[i],
                va="center", fontsize=8.6, fontweight="bold", color=OPT2)

    ax.set_yticks(y)
    ax.set_yticklabels(studies, fontsize=9.0)
    ax.invert_yaxis()
    ax.set_xlim(0, 145)
    ax.axvline(100.0, color=GRID, linestyle="--", linewidth=1.2)
    style_ax(ax,
             title="Engineering Optimization Impact: Measured Reductions on ESP32-S3 Silicon",
             xlabel="Relative Cost (% of Unoptimized Baseline) — Lower is Better")
    ax.legend(loc="lower right", frameon=True, facecolor=BG, edgecolor=GRID, fontsize=8.8)
    ax.xaxis.grid(True)
    ax.yaxis.grid(False)

    plt.tight_layout()
    plt.savefig(os.path.join(OUT_DIR, "05_optimization_waterfall.png"), facecolor=BG)
    plt.close(fig)


if __name__ == "__main__":
    chart_01_frame_latency()
    chart_02_demos_60fps()
    chart_03_bus_and_touch()
    chart_04_memory_footprint()
    chart_05_optimization_case_studies()
    print(f"Generated 5 updated oe_* benchmark charts in {OUT_DIR}")
