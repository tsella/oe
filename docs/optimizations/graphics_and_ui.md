# 2D Graphics Engine, Hebrew Blitter & Zero-LVGL UI Optimizations

**Files**: [`components/oe_gfx/include/oe_gfx.h`](../../components/oe_gfx/include/oe_gfx.h), [`components/oe_gfx/src/oe_gfx.cpp`](../../components/oe_gfx/src/oe_gfx.cpp), [`components/oe_ui/include/oe_ui.h`](../../components/oe_ui/include/oe_ui.h), [`components/oe_ui/src/oe_ui_core.cpp`](../../components/oe_ui/src/oe_ui_core.cpp), [`tools/gen_smooth_fonts.py`](../../tools/gen_smooth_fonts.py)

Every visual element runs on a lightweight PSRAM software rasterizer tuned specifically for ESP32-S3 cache behavior and Xtensa LX7 ALU characteristics.

---

## 1. Dirty-Rectangle Manager & Zero-Frame Idle Gate (`gfx.cpp`)

* Each `gfx_surface_t` tracks up to 16 dirty rectangles (`dirty[16]`), automatically aligning every invalidated box to CO5300's 2-pixel even boundaries (`x0 &= ~1`, `y0 &= ~1`, `x1 |= 1`, `y1 |= 1`).
* **Smart Rect Merging**: Adjacent or overlapping rects within an `8 px` margin are merged if their union wastes `< 35%` extra pixels—minimizing SPI `CASET`/`RASET` command overhead.
* **Automatic Circle-Full Promotion**: If total dirty area exceeds `140,000 px` (~75% of the visible circle), `gfx_flush()` automatically promotes the push to `co5300_push_circle_full()` (`10.35 ms`).
* **Zero-Frame Idle Gate**: When `dirty_count == 0 && !dirty_full`, `gfx_flush()` returns immediately—**0 CPU rasterization, 0 DMA copies, 0 SPI bytes**.

---

## 2. Fast Anti-Aliased Primitives (`gfx.cpp`)

### Optimization Case Study: Annular Chord Culling (`54.54 ms → 31.44 ms` full scene, `0.50 ms` partial arc)
* **Bottleneck found on hardware**: The initial `gfx_draw_arc_aa()` scanned the entire 2D bounding box of a `245°` outer rim arc (`450 × 450 = 202,500` pixels), testing `dx² + dy²` per pixel even across the empty center of the circle.
* **Fix**: Implemented **row-wise annular chord culling** (`hw_out = √(ro² - dy²)`, `hw_in = √(ri² - dy²)`) so each scanline jumps straight to the left and right stroke spans (`~16 px` wide instead of `450 px`), skipping ~95% of empty pixels.
* **Additional fast paths**:
  * `gfx_fill_rect()` & interior spans of `gfx_fill_circle_aa()` / `gfx_fill_rounded_rect_aa()` write **32-bit pixel pairs** (`uint32_t pair = (c << 16) | c`), halving PSRAM store instructions.
  * Solid interior pixels (`d <= -0.5f`) bypass read-modify-write alpha blending completely (`row_ptr[x] = solid_be`), avoiding costly PSRAM read stalls.
  * `gfx_fill_rounded_rect_vgrad_aa()` only runs `sqrtf` corner SDF math inside the four `r × r` corner quadrants; all middle rows use pure `fill_span()`.

---

## 3. Division-Free Hebrew RLE Blitter & Partial Crossfades (`clock_renderer.cpp`)

### Optimization Case Study: Hebrew Minute Crossfade (`17.66 ms [4 slow frames] → 9.12 ms avg / 13.60 ms max [0 slow frames]`)
* **Bottleneck found on hardware**: During the 600 ms dual-layer crossfade (blending outgoing + incoming Frank Ruhl Libre Bold Hebrew phrases + nikkud), serial logs flagged `[SLOW_FRAME] total=17.66 ms (ren=14.09 push=3.57)`.
* **Root Cause**: The original `blit_rle_mask()` computed `py = dst_y + (idx / w)` and `px = dst_x + (idx % w)` on **every single pixel**. Xtensa LX7 lacks a single-cycle integer divider—~40,000 software divisions per frame burned ~6 ms of pure ALU time, plus PSRAM read-modify-write on pure black `#000000` background pixels.
* **Fixes**:
  1. **Zero divisions in the pixel loop**: Replaced `idx / w` and `idx % w` with incremental `(lx, ly)` counters and a cached row pointer `uint16_t *row_ptr = &fb[py * 466]`, advancing across horizontal RLE runs in contiguous segments (`seg = min(run, w - lx)`).
  2. **Pure-Black OLED Fast Path**: When `row_ptr[x] == 0` (pure black background), skips unpacking/multiplying background RGB channels and writes `rgb_to_565(fr_a >> 8, fg_a >> 8, fb_a >> 8)` directly.
  3. **Phrase-Only Dirty Crossfade**: `render_crossfade_partial()` tracks the exact union ink bounding box `[s_phrase_x0..x1, s_phrase_y0..y1]` of the outgoing + incoming phrases—clearing and pushing **only the central text area** (`~57k px`, `2.45 ms` QSPI push) while leaving the top HUD and bottom Settings cog completely untouched.
* **Top-HUD-Only & 60s Perimeter Dot Caches**:
  * `clock_renderer_refresh_hud()` caches `(batt, charging, connected, sleeping, bars)` and only redraws the `96 × 30` top HUD rect when a value actually changes (`~0.5 ms`).
  * `update_seconds_dot()` caches `(sec, alpha)` so during the peak-hold (`0.42..0.56s`) and off (`0.96..1.00s`) phases it pushes **0 frames**, and during fade transitions pushes only the tiny `~14 × 14` dot box (**`0.26 ms avg / 0.33 ms max`**).

---

## 4. Pre-Rendered Tall PSRAM Settings Canvas & 4-Bit Bitmap Fonts (`ui_screens.cpp`)

* **4-Bit Nibble-Packed Anti-Aliased Fonts (`tools/gen_smooth_fonts.py`)**:
  * Pre-renders 5 crisp `SF Compact Rounded` sizes (`86 px` and `44 px` tabular rolling digits + `26 / 20 / 15 px` proportional UI fonts) into just **`38.0 KB`** of Flash RODATA (2 pixels per byte, fitting comfortably inside the 32 KB/64 KB cache with zero FreeType or RLE decode overhead).
  * `gfx_draw_rolling_digits_vgrad()` rolls only changing digits with cubic ease-out, clears trailing slots if string length shrinks, and restores exact vertical card gradients row-by-row.
* **Tall Pre-Rendered Settings Canvas (`466 × 1680` in PSRAM = `1.56 MB`)**:
  * All 16 Settings rows, section headers, toggles, sliders, and Wi-Fi controls are rasterized once into `s_set_surf`.
  * **Inertial vertical scrolling** applies viscous exponential friction (`vel *= exp(-6.2 * dt)`) and calls `co5300_push_circle_full(s_set_surf.px + scroll_y * 466)`—**`0.00 ms` render + `10.32 ms` push = locked 60 FPS**!
  * **Single-row dirty updates**: Tapping a toggle/option or dragging the Brightness/Volume slider redraws **only that 52 px row** on `s_set_surf` and pushes **only that row's visible screen rect** (`~1.2 ms` total).
  * **Clock ↔ Settings transition**: Uses `co5300_push_circle_vslide()` for a 240 ms cubic ease-out slide (`10.35 ms/frame`).
  * **Native QWERTY Keyboard**: Renders into `s_kb_surf` with the Password box cleanly positioned at `y = 112..166` above the 4-row keys (`y = 238..416`), with `1200 ms` last-character preview and single-key dirty-rect highlights (`~1.2 ms/keypress`).
