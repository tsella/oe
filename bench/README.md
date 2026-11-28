# Four-Way UI Benchmark

The same 7 UI scenes built four ways on one **Waveshare ESP32-S3-Touch-AMOLED-1.75C** (`waveshare_esp32s3_touch_amoled_175`): three sharing the exact same LVGL v8-API source ([`common/bench_scenes.cpp`](common/bench_scenes.cpp)), plus a fourth ([`oe_native/main/main.cpp`](oe_native/main/main.cpp)) calling the native `oe_ui` API directly without `oe_lvgl_compat`:

| Build | UI | Display driver |
| :--- | :--- | :--- |
| [`stock`](stock/) | LVGL 8.4.0 + `esp_lvgl_port` 2.9.0, one 40-line internal DMA strip (the `ws-millim` v0.1.0 setup) | Waveshare BSP 1.0.2 (`esp_lcd`, 40 MHz QSPI, async DMA) |
| [`lvgl_oe`](lvgl_oe/) | LVGL 8.4.0, same 40-line strip | `oe_co5300` (80 MHz QSPI ping-pong DMA, `push_rect_stream`) |
| [`oe`](oe/) | `oe_lvgl_compat` + `oe_ui` (PSRAM framebuffers, dirty rects, banded full repaints) | `oe_co5300` |
| [`oe_native`](oe_native/) | Pure native `oe_ui` (no `oe_lvgl_compat`, no LVGL headers) | `oe_co5300` |

`stock` → `lvgl_oe` changes only the driver; `lvgl_oe` → `oe` changes only the UI implementation; `oe` → `oe_native` drops the LVGL compatibility layer to measure its exact cost.

## Method

* Shared settings ([`common/sdkconfig.base`](common/sdkconfig.base)): 240 MHz, `-O2`, Octal PSRAM 80 MHz, 64 KB D-cache, 1 kHz tick, SPI master in IRAM, no DFS. LVGL builds also use `LV_DISP_DEF_REFR_PERIOD=16` and `LV_ATTRIBUTE_FAST_MEM` in IRAM.
* Every scene is driven by one `lv_anim` ticker (an exec callback per frame), so each stack advances at its own frame rate with the same code. Each scene runs 5 s after a 0.7 s settle.
* **Frame time** = from the start of a refresh until the last pixel has left DMA (LVGL: the display refresh timer is wrapped and waits for `flushing == 0`; `oe`: the `lv_timer_handler()` call, whose pushes are synchronous). Only refreshes that pushed pixels count.
* **CPU %** = time inside `lv_timer_handler()` ÷ scene time (`stock`: linker-wrapped, because `esp_lvgl_port` calls it).
* **push_ms** and **rects/frame** (later columns) split the frame into panel push and render for the synchronous builds.
* Build and run: `idf.py -C bench/<build> flash monitor`. Rows start with `[BENCH]`.

## Results — Waveshare ESP32-S3-Touch-AMOLED-1.75C (`waveshare_esp32s3_touch_amoled_175`, 2026-11-27, `v0.7.0`)

Frame time avg / max in ms, frames per second, and frames over 16 ms.

| Scene | `stock` | `lvgl_oe` | `oe` (compat) | `oe_native` |
| :--- | :--- | :--- | :--- | :--- |
| idle (nothing changes) | 0 frames, 0.0 % CPU | 0 frames, 0.0 % CPU | 0 frames, 0.1 % CPU | 0 frames, 0.1 % CPU |
| label (one label per frame) | 2.01 / 2.19, 47.4 fps | 1.72 / 1.85, 59.8 fps | **0.64 / 0.94**, 62.6 fps | **0.64 / 0.73**, 62.4 fps |
| widgets (slider + arc + bar) | 7.75 / 9.16, 46.6 fps | 6.41 / 7.39, 60.5 fps | **2.17 / 3.64**, 62.0 fps ⁴ | **2.17 / 3.22**, 62.0 fps ⁴ |
| fullscreen (bg colour per frame) | 39.60 / 39.80, 21.4 fps, 107 slow | 30.18 / 30.31, 32.2 fps, 161 slow | **9.34 / 11.13**, 62.4 fps, 0 slow ¹ | **9.34 / 11.16**, 62.4 fps, 0 slow ¹ |
| scroll (20-row list, 6 px/frame) | 34.77 / 35.16, 23.7 fps, 119 slow | 25.82 / 26.23, 37.0 fps, 185 slow | **8.34 / 11.17**, 62.5 fps, 0 slow ² | **8.30 / 11.15**, 62.4 fps, 0 slow ² |
| move (MOVE_LEFT 400 ms) | 38.25 / 42.36, 74 slow | 28.27 / 33.60, 123 slow | **9.98 / 10.24**, 0 slow | **9.98 / 10.24**, 0 slow |
| fade (FADE_ON 400 ms) | 99.61 / 119.75, 38 slow | 89.95 / 109.74, 42 slow | **14.41 / 14.80**, 0 slow ³ | **14.41 / 14.80**, 0 slow ³ |

Move and fade fps are diluted by the 200 ms pause between loads; compare frame times. App image: `stock` 497 KB (`508,864 B`), `lvgl_oe` 483 KB (`494,256 B`), `oe` (compat) 390 KB (`399,664 B`), `oe_native` 384 KB (`393,184 B`). Free internal RAM after init: `stock` 225 KB (`230,635 B`), `lvgl_oe` 163 KB (`167,071 B`), `oe` (compat) 231 KB (`236,687 B`), `oe_native` 231 KB (`236,775 B`).

¹ Each `oe` frame paints one third of the screen (banded full repaint, 72.4 kpx/frame), so whole-screen updates arrive at about 21/s, versus 32/s for `lvgl_oe`. Banding keeps every frame under 16 ms but costs full-screen throughput. The first run (9.18 ms) predates the starvation fix: it repainted only the top band on every frame.
² Before the fix, moving a large container repainted it in one frame (25.07 / 26.52 ms, 193 slow). Large partial updates are now banded like full repaints (`T71`): each frame paints about one band (60 kpx), so the list is fully refreshed about every third frame.
³ Interlaced: half the circle bands per frame.
⁴ Before value-only redraws, `oe` was 7.66 / 8.40 ms and LVGL won this scene. Rendering was a tie (4.66 ms vs 4.72 ms); the push was not: `oe_ui` invalidated each whole widget (35.3 kpx per frame, mostly the 150×150 arc), while LVGL invalidates only what changed (26.1 kpx), and pushing from the PSRAM framebuffer cost 85 ns/px versus 64 ns/px from LVGL's SRAM strip. `oe_ui_invalidate_value()` now dirties only the knob strip, the bar's fill end, or the swept arc plus its centre number and start cap (6.3 kpx per frame; `T72`).

## Takeaways

* **Drivers** (`stock` → `lvgl_oe`): 80 MHz ping-pong DMA cuts full-screen frames by 24–26 % (39.6 → 30.2 ms, 34.8 → 25.8 ms) and lifts small updates from `esp_lvgl_port`'s ~47 fps pacing to 60 fps.
* **UI implementation** (`lvgl_oe` → `oe` / `oe_native`): screen loads are 2.8× (slides) and 6.2× (fades) faster per frame and stay under 16 ms; text updates are 2.7× and widget value changes 3.0× faster.
* **Compat layer overhead** (`oe` vs `oe_native`): `oe_lvgl_compat` adds **0.00–0.04 ms/frame** (virtually identical averages across all 7 scenes, slightly lower max-frame jitter in native) and only **6.3 KB** of flash (`399,664 B` vs `393,184 B`) with **~0 B** internal RAM difference.
* **Trade-off in `oe` / `oe_native`**: large changes (full redraws, scrolling) stay under 16 ms by spreading each update over about three frames, so complete screens arrive at about 21/s versus 32/s for LVGL on the same driver, and band seams can show while content moves.
