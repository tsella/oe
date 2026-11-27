# Uncommon Web (`webdev.teknium.io`) → ESP32-S3 Bare-Metal Demo Adaptation Guide

This document records the engineering evaluation of all **23 families (462 demos)** from **[https://webdev.teknium.io](https://webdev.teknium.io)** (*Uncommon Web*) against the real hardware capabilities and physical constraints of the **Waveshare ESP32-S3-Touch-AMOLED-1.75 / 1.75C**, followed by the architecture of the **8 bare-metal 60 FPS demos** implemented in `oe_demos/demos/`.

---

## 1. Platform Technical Envelope (Waveshare ESP32-S3-Touch-AMOLED-1.75C)

| Subsystem | Hard Spec | Design Implication |
| :--- | :--- | :--- |
| **Compute** | Dual-core Xtensa LX7 @ 240 MHz, single-precision FPU, **no GPU / WebGL / DOM / CSS** | Fragment shaders must become fixed-point / LUT / sparse-geometry CPU algorithms running in **`< 4.5 ms`** per frame. |
| **Display** | 1.75" Round AMOLED, `466×466`, CO5300 QSPI @ 80 MHz (`10.35 ms` full-circle push) | **Total 60 FPS budget is `16.00 ms`**. Pure black (`#000000`) OLED pixels draw 0 mW and make glowing dark-mode art shine. Circular mask makes radial layouts native; square desktop chrome is wasted. |
| **Memory** | 512 KB internal SRAM (`64 KB` ping-pong DMA), 8 MB Octal PSRAM | Ample room for dual PSRAM framebuffers (`434 KB` each), cellular grids, Verlet meshes, and LUTs; keep inner loops linear for 32 KB DCache locality. |
| **Input** | Single-point CST9217 touch (`100 Hz`), `BOOT` & `PWR` buttons (**no hover, no keyboard, no scroll wheel**) | Every interaction must work cleanly with single-finger tap & drag. Hover-only cursors and keyboard-driven text editors are dropped. |
| **Audio** | Direct `I2S_NUM_0` + `ES8311` DAC + `NS4150B` speaker amp (`16 kHz`) | Enables real-time CPU synthesis (Bytebeat / chiptune / UI clicks) on Core 0 without stalling the Core 1 60 FPS UI loop. |

---

## 2. Informed Decision Matrix (All 23 Families from `webdev.teknium.io`)

| # | Family on `webdev.teknium.io` | Decision | Adapted Demo(s) | Technical Rationale |
| :---: | :--- | :---: | :--- | :--- |
| **01** | **Dither, pixel & ASCII** (7) | **INCLUDE** | **Demo 1: Dithered Bayer Globe** (`dithercn` / `Paper Shaders`) | 4×4 ordered Bayer dithering is a 1-table-lookup bit operation on CPU — ultra-fast and razor-sharp on AMOLED. |
| **02** | **Text-mode & braille graphics** (21) | **INCLUDE** | **Demo 2: Matrix Digital Rain** (`matrix-digital-rain` + `dotmax`) | Fixed-grid 8×12 katakana/braille columns with glowing phosphor heads fit the OLED contrast ratio and render in `< 2 ms`. |
| **03** | **Paper Shaders, in depth** (7) | **PARTIAL** | Folded into **Demo 1** (Bayer dithering) | Full-screen multi-octave GLSL fragment shaders (`FlutedGlass`, `LiquidMetal`, `GodRays`) exceed CPU pixel-fill budget (`~183k px × 50 ops` > 5 ms). Ordered dithering translates cleanly. |
| **04** | **Typography & text** (51) | **INCLUDE** | **Demo 3: Voyager 1 NumberFlow** (`number-flow-voyager`) | Rolling odometer telemetry digits use our dirty-rect 4-bit AA font engine (`< 3 ms`, 0 SPI traffic between ticks). Prose essays, HarfBuzz shaping, code syntax themes, and CJK vertical books are unreadable on a 1.75" dial → **dropped**. |
| **05** | **Shaders, WebGL & 3D** (21) | **PARTIAL** | Folded into **Demo 1** (`Cobe` Fibonacci dot globe + arcs) | Dot-matrix 3D spheres & great-circle arcs project cleanly on CPU (`~1200` points < 1 ms). Full Navier-Stokes GPU fluid, WebGPU compute boids, and raymarched metaballs require GPU parallelism → **dropped**. |
| **06** | **Materials, 3D & splats** (15) | **DROP** | — | Gaussian splats (`Spark`), PBR transmission glass (`drei`), glTF viewers, and Bruneton atmosphere require hardware rasterizers + multi-MB textures. |
| **07** | **Visual effects & generative art** (15) | **DROP** | — | DOM-texture refraction (`liquidGL`), photo filter chains (`glfx`), and WebGL image transitions depend on GPU fragment sampling + high-res photos. |
| **08** | **Audio-visual & feedback** (13) | **INCLUDE** | **Demo 8: Bytebeat Phosphor Scope** (`elementary-live-patch`) | Real-time waveform & Lissajous X-Y phosphor oscilloscope pairs naturally with our hardware `ES8311` DAC; MilkDrop FBO video feedback is GPU-only → **dropped**. |
| **09** | **Generative art & plotters** (19) | **DROP** | — | 100k-agent Physarum slime-mold (`gpu-io`) and SVG plotter scenes exceed CPU budget or lack touch payoff compared to Sandspiel & Verlet. |
| **10** | **Data, maps & graphs as art** (13) | **PARTIAL** | Flight arcs folded into **Demo 1** (`Globe.gl`) | 48k-node GPU force graphs and map tile decks (`deck.gl`, `cosmos.gl`) don't fit 1.75" touch readability; glowing orbital arcs on our 3D globe capture the visual essence. |
| **11** | **Hand-drawn & sketchy** (7) | **DROP** | — | Multi-stroke jittered vector notebooks & Excalidraw whiteboards need stylus/large canvas; better served by tactile physics demos on 1.75". |
| **12** | **Retro OS & themed CSS** (25) | **DROP** | — | Win98/XP/Mac6/Winamp desktop chrome requires mouse pointers and rectangular windows; awkward on a 466px circular watch face. |
| **13** | **CSS-only & stylesheets** (15) | **INCLUDE** | **Demo 7: LCARS / Arwes Circular Ops HUD** (`lcars-ops-console` + `arwes-hud-console`) | Radial sci-fi bridge consoles map *natively* onto a round OLED and let us display **live hardware telemetry** (AXP2101 battery, Wi-Fi state, real frame-time sparkline). |
| **14** | **Motion, physics & interaction** (42) | **INCLUDE** | **Demo 6: Stagger Spring Ripple Grid** (`animejs-stagger-ripple` + `motion-spring-field`) | 121-node spring-mass grid inside the circular bezel launches touch-triggered chromatic ripples and drops to **0 FPS (0 SPI bytes)** when settled. |
| **15** | **Scroll, pages & transitions** (16) | **PARTIAL** | Core **Zero-Copy Swipe Carousel** (`ssgoi` / `transition.css`) | Vertical scroll-linked websites don't fit a dial, but smooth native-app horizontal swipe transitions power the entire demo gallery via `oe_co5300_push_circle_swipe()`. |
| **16** | **Physics & simulation** (10) | **INCLUDE** | **Demo 4: Verlet Dewy Spider Web** (`verlet-js-spider-web`) | 84-node circular spider web anchored to the 466px round bezel runs in `< 0.4 ms` physics + `< 3 ms` AA render and feels extraordinarily tactile to pluck and stretch. |
| **17** | **Tactile & odd widgets** (46) | **PARTIAL** | Odometer/Solari feel folded into **Demo 3** (`NumberFlow` / `Odometer`) | Hover-tilt trading cards and mouse followers lack hover input on capacitive touch; mechanical rolling digits shine natively. |
| **18** | **React component registries** (9) | **DROP** | — | Web/React DOM component wrappers (already represented by underlying effects in Families 01, 04, 14). |
| **19** | **React Bits, in depth** (8) | **DROP** | — | Same as Family 18 (dither/kinetic-type/pointer effects covered directly in bare-metal). |
| **20** | **Opinionated component kits** (50) | **DROP** | — | Web form/SaaS component libraries (`shadcn`/Vue/Svelte) — not applicable to bare-metal firmware. |
| **21** | **Creative coding & sound** (8) | **INCLUDE** | **Demo 8: Bytebeat Phosphor Scope** (`elementary-live-patch`) | Direct DSP-to-phosphor-scope creative coding fits both our `ES8311` speaker and round OLED. |
| **22** | **Music, synths & notation** (29) | **INCLUDE** | **Demo 8: Bytebeat Formula Lab** (`bytebeat-formula-lab`) | 1-line integer bit-math (`(t*(t>>8|t>>9)&46&t>>8)...`) runs at 16 kHz on Xtensa LX7 using **< 1% CPU** with rich chiptune/ambient output. Full DAWs/trackers/sheet music are too dense for 1.75". |
| **23** | **Games, consoles & emulators** (15) | **INCLUDE** | **Demo 5: Sandspiel Falling Sand** (`sandspiel-falling-sand`) | A `116×116` cellular automaton rendered as `4×4` OLED blocks inside a round glass bowl runs at 60 FPS and is instantly intuitive with one finger. GameBoy/NES emulators lack D-pad/A/B physical controls → **dropped**. |

---

## 3. Navigation & Interaction Model (Conflict-Free Touch UX)

Because demos like **Globe**, **Verlet Web**, **Sandspiel**, and **Spring Grid** consume central canvas drags, gallery navigation is cleanly separated from in-demo gestures:

* **In-Demo Canvas (`y = 74 .. 392`)**: 100% owned by the active demo (tap, drag, flick).
* **Switch Demos**:
  * Tap **`<`** or **`>`** in the bottom bezel pill (`y = 408..456`), **OR**
  * Swipe horizontally in the **top header (`y < 74`)** or **bottom nav (`y > 392`)** for a live zero-copy `10.35 ms` horizontal slide transition (`oe_co5300_push_circle_swipe`), **OR**
  * Short-press the physical **`PWR`** button to advance to the next demo.
* **Physical `BOOT` Button**: Context-sensitive secondary action (cycle palette / clear sand bowl / toggle live ES8311 Bytebeat speaker audio).

---

## 4. Measured Hardware Performance (`esp32s3` @ 240 MHz, 80 MHz QSPI)

Verified directly on **Waveshare ESP32-S3-Touch-AMOLED-1.75C** (`/dev/cu.usbmodem1101`, automated **17-demo** sweep via serial command `b`, **`1,743 / 1,743` frames `< 16.00 ms`, `0` slow**; see [BENCHMARK_REPORT.md](benchmarks/BENCHMARK_REPORT.md) for Demos 9–17):

| # | Demo ID | Source Family (`webdev.teknium.io`) | Avg Frame | Max Frame | Slow (>16ms) | Optimization Technique |
| :-: | :--- | :--- | :---: | :---: | :---: | :--- |
| **1** | `dithercn-bayer-globe` | 01 Dither + 05 Cobe + 10 Globe.gl | **`6.13 ms`** | **`7.04 ms`** | **`0`** | Zero-PSRAM `320×320` `oe_co5300_push_rect_stream` + PIE 128-bit SIMD + IRAM |
| **2** | `matrix-digital-rain` | 02 Text-mode & Braille (`dotmax`) | **`6.95 ms`** | **`7.91 ms`** | **`0`** | Zero full-frame clear; differential quantized cell blit only |
| **3** | `numberflow-voyager` | 04 NumberFlow + 17 Odometer | **`0.57 ms`** | **`1.47 ms`** | **`0`** | Pure dirty-rect rolling digit slots + 0-frame idle between 500 ms ticks |
| **4** | `verlet-spider-web` | 16 Physics & Simulation (`verlet-js`) | **`6.27 ms`** | **`6.76 ms`** | **`0`** | Zero-PSRAM `330×322` `oe_co5300_push_rect_stream` + PIE 128-bit SIMD + IRAM |
| **5** | `sandspiel-falling-sand` | 23 Games & Sandboxes (`Sandspiel`) | **`2.30 ms`** | **`3.25 ms`** | **`0`** | Zero-clear differential 4×4 cell blit + tight dirty bbox (0 FPS when settled) |
| **6** | `animejs-spring-ripple` | 14 Motion & Springs (`anime.js`) | **`4.10 ms`** | **`7.28 ms`** | **`0`** | Per-tile differential size/color dirty rect; auto-drops to **0 FPS idle** on settle |
| **7** | `lcars-arwes-hud` | 13 LCARS + Arwes | **`6.75 ms`** | **`6.82 ms`** | **`0`** | Static orbital bezel drawn once; 4 Hz dirty-rect refresh of PMIC/Wi-Fi/sparkline |
| **8** | `bytebeat-phosphor-scope` | 08 AV + 21 Elementary + 22 Bytebeat | **`7.56 ms`** | **`8.47 ms`** | **`0`** | Static pills + 342×208 scope viewport + Core 0 `oe_es8311_stream_run()` synth |
| — | `zero-copy-circle-swipe` | 15 Transitions (`SSGOI`) | **`10.43 ms`** | **`10.69 ms`** | **`0`** | Dual PSRAM framebuffer pointer swap + `oe_co5300_push_circle_swipe()` |

### Key Hardware Findings During Optimization
1. **PSRAM Clear Bandwidth Wall**: Clearing the full circular 466×466 PSRAM framebuffer (`365 KB`) every frame costs `~7.5 ms` of cache write-back traffic—putting `7.5 ms + 10.4 ms QSPI = 17.9 ms` over the 16 ms budget before drawing a single pixel. Eliminating PSRAM clears via **zero-PSRAM ping-pong DMA streaming (`oe_co5300_push_rect_stream` / `push_circle_stream`)** and **differential cell updates** cut frame times by **2×–9×** across all demos (`19–33 ms` → `0.57–6.95 ms`).
2. **CST9217 Idle-Poll Non-`0xAB` Frame**: When untouched, `REG_TP_DATA (0xD000)` returns `ESP_OK` with `data[6] == 0x00` (no pending event). Only `err != ESP_OK` is a genuine I²C NACK fault toward the 5-error ESD reset threshold (`INV-T3`).

---

## 5. `oe-ui-kit` Card 5: Easing Lab (LVGL Pro Parity Phase 1 M1)

* Seven tracks, one per built-in Q15 easing path (`linear`, `ease_in`, `ease_out`, `ease_in_out`, `overshoot`, `bounce`, `step`). **PLAY** (or serial `l`, which also scrolls the card into view) starts all seven through `oe_ui_anim_start_ex()`: an integer `exec` setter moving each dot, a 90 ms stagger, 900 ms per sweep, 3 cycles with playback and a 120 ms repeat delay.
* Each dot's `done_cb` counts in; when all seven finish (~6.2 s), the title reads `RUN n DONE, IDLE` and the kit returns to 0-frame idle. Pressing PLAY mid-run restarts every dot (LVGL replace semantics: same target + setter).
* **Silicon**: `1.4 ms` avg per frame while playing (dirty rects ≤ ~11k px/frame), 0 slow frames from the animation itself.
* **Full-screen repaints** (scroll jumps such as serial `l`, theme, dither and font changes) used to cost 27–29 ms in one frame: 8.4 ms PSRAM clear + 9.8 ms painting + 10.4 ms push. `oe_ui_step_and_render()` now paints them as 3 horizontal bands on 3 consecutive frames (`INV-U9`). The worst frame is **11.9 ms**, and the result is pixel-identical (`T54`).

### Card 3: one `brightness` subject (LVGL Pro Parity Phase 1 M2)

* The slider and the rotary dial are both two-way bound (`lv_slider_bind_value`, `lv_arc_bind_value`) to one `lv_subject_t`. The label (`"OLED BRIGHTNESS: %d%%"`) and the odometer (`lv_label_bind_text` on a ROLLER rolls its digits) follow it, and a plain observer sets the panel brightness. Dragging either control moves the other in the same frame. No event callbacks remain on the card.
* The bar and the label under `BATTERY` are bound to a `battery` subject fed by the 1 Hz telemetry task through `lv_subject_set_int_async()` (`demo_ui_kit_set_battery_async`). An unchanged reading delivers nothing (`INV-S1`), so the kit still idles at **0 frames** with telemetry running.

### Card 8: Gradients + transitions (LVGL Pro Parity Phase 1 M5)

* Four 66×66 swatches painted from `lv_grad_dsc_t` descriptors (vertical, 3-stop horizontal, radial, 4-stop conical), all with the 4×4 Bayer dither. Below them, **HOLD: MORPH** (bg colour and radius animate to the pressed style over 260 ms with `ease_out`; letting go mid-flight reverses from where it is) and **TAP: GLOW** (toggles `LV_STATE_CHECKED`: bg, border colour and border width animate).
* Serial `k` first times each gradient kind full-screen into a scratch PSRAM surface, then cycles the **screen backdrop** through radial → conical → linear → none:

  | Dithered 466×466 | Full screen | ⅓ band |
  | :--- | ---: | ---: |
  | Vertical | 9.39 ms | 3.21 ms |
  | Linear (diagonal) | 9.80 ms | 3.35 ms |
  | Radial | 15.91 ms | 4.96 ms |
  | Conical | 27.33 ms | 8.84 ms |

  A plain PSRAM clear of the same area costs ≈ 7.5 ms, so linear is at the write floor. Behind a radial backdrop a full repaint takes 4 bands, behind a conical one 5, so with the Easing Lab and timeline running over each backdrop the kit drew 1,456 frames, max **14.11 ms**, 0 slow.

## Demo 11: `neon-fluid` (replaces `smoke-imu`)

* **What**: a touch fluid playground in the spirit of WebGL fluid demos (`oe_demos/demos/fluid_sim.h`). Velocity and pressure live on a `44×44` grid (semi-Lagrangian advection, vorticity confinement, 10 warm-started Gauss-Seidel sweeps); the dye that you see lives on a finer `66×66` grid (about 7 px per cell) as one packed RGB word per cell. The round screen is the container wall: velocity outside the circle is held at zero, so the fluid swirls along the visible edge. Each dye cell is shaded once (neon tonemap, bloom computed on the coarse grid and interpolated, specular glints from the dye's height field); pixels are 2×2 blocks interpolated on packed RGB565 lanes, synthesised straight into the CO5300 stream's SRAM DMA bands.
* **Two cores**: core 0 renders and streams frame *k* (front colour and particle buffers) while a worker pinned to core 1 computes frame *k+1* (back buffers); one semaphore hand-off each way per frame.
* **Input**: drag paints dye and momentum (a new touch picks a new hue). **Tilt is gravity**: the dyed fluid is heavier than the clear fluid, so tilting pours the colour downhill where it pools against the round wall, and the 1,024 particles rise like bubbles; the ambient emitters move up the slope so the colour pours from above. Lying flat (tilt < 0.08, a dead zone) there is no pull. A shake splashes the middle; BOOT cycles NEON / LIQUID METAL / INK.
* **Silicon**: stream 12.2 ms (render 10.7 ms of it); simulation 11.9 ms on core 1 (vorticity 0.9, velocity advection 0.8, pressure 1.7, dye 2.5, particles 1.1, bloom + shading 4.8); `b` sweep **12.55 ms** avg, **14.81 ms** max, 0 slow.
* **Video**: `tools/fluid_video.cpp` renders the same engine to an exact 60 fps MP4 on the host (`... -1 tilt` also sweeps gravity around the dial); the board itself cannot record video.

### Card 9: spinner + LED + line (LVGL Pro Parity Phase 2 M1)

* **LOAD** (or serial `v`, which also scrolls the card into view) shows a 52 px `lv_spinner` for 2 s, then hides it and steps the row of three `lv_led`s (red, amber, green; the others drop to `LV_LED_BRIGHT_MIN`). Under the row an `lv_line` sparkline (10 points, 4 px) sizes itself to its points.
* The spinner animates only while shown, so the kit returns to **0 frames** when it hides. Each spinner frame repaints only the arc spans its tail and head swept.
* **Silicon**: three `v` runs (scroll into view, then 2 s of spinner each), max **14.64 ms** (a scroll band with card 8's gradient swatches in view), 0 slow; idle afterwards: 0 frames.

### Card 10: images + image button (LVGL Pro Parity Phase 2 M2)

* The art (`oe_demos/demos/kit_images.c`, generated by `tools/gen_demo_images.py`) is laid out exactly like LVGL 9 image-converter output: an RGB565A8 planet, an A8 bolt and RGB565A8 pill parts. **SPIN** (or serial `x`, which also scrolls here) turns the planet a full circle with `lv_anim` on `lv_image_set_rotation` while it zooms to 1.375× and back (bilinear). The pill is a checkable `lv_imagebutton` (released / pressed / checked images) whose state recolours the bolt.
* Serial `q` times the image painter into a scratch surface: plain 1× 135 ns/px; 45° at 1.375×: nearest 403, bilinear 947 ns/px.
* **Silicon**: two `x` runs (scroll-in repaint + 1.4 s spin each): 7.7 ms avg, max **12.59 ms**, 0 slow; idle afterwards 0 frames. Before cost-aware bands the scroll-in band holding the spinning planet took 16.9 ms.
* The kit now starts with dithering **off** (as `oe_ui` does); the BAYER DITHERED switch, the style dropdown and BOOT turn it on.

### Card 11: scale + needle (LVGL Pro Parity Phase 2 M3)

* A 160 px LVGL 9 `lv_scale` (`ROUND_INNER`, 21 ticks, labels) with green / amber / red sections styled through `lv_scale_section_set_style`, a line needle set by `lv_scale_set_line_needle_value`, and a horizontal linear scale. **SWEEP** (or serial `y`) animates the needle 0 → 100 → 0 with `lv_anim`.
* **Silicon**: needle frames 4.3 ms avg (each repaints only the needle's slice), max 14.3 ms (the scroll-in band), 0 slow; idle afterwards 0 frames.

### Card 12: roller (LVGL Pro Parity Phase 2 M4)

* A 12-month `lv_roller` (3 rows) and an infinite minutes roller (5 rows, green `LV_PART_SELECTED` band). Drag, fling or tap; each settled pick clicks and updates the status line. Serial `o` scrolls here and flings the minutes roller through the same release path a finger takes.
* **Silicon**: two `o` runs (scroll-in repaint + fling): 2.24 ms avg, max **10.66 ms**, 0 slow; idle afterwards 0 frames. Object pool 133 / 144.

### Card 13: list + menu + msgbox (LVGL Pro Parity Phase 2 M5)

* An `lv_list` of settings rows (it scrolls inside the kit's scroll view) and an `lv_menu` with a root page and a sub page. Tapping a list row opens a modal `lv_msgbox` over the whole screen; its **OK** closes it with `lv_msgbox_close_async`. Serial `u` steps through: open the menu's sub page, open a msgbox, close it, go back.
* **Silicon**: two `u` cycles: 9.03 ms avg, max **12.52 ms**, 0 slow; idle afterwards 0 frames. Before the modal band cost (BLACKMAGIC #32) the msgbox opened in three bands of up to 29.4 ms. Object pool 159 / 192.

### Card 14: tabview + tileview (LVGL Pro Parity Phase 2 M6)

* An `lv_tabview` with three pages (the first scrolls vertically): swipe the pages or tap the bar. **TILES** opens a full-screen `lv_tileview` of three tiles with radial gradient backgrounds, arcs and a **BACK** button. Both swipe through the kit's back surface: one composite push per frame. Serial `z` steps through: next tab (animated), open TILES, next tile, next tile, back to the kit; each swipe logs `[TILE] swipe: prep … | composite …`.
* **Silicon**: full-screen tile swipe **10.26 ms** avg / 10.65 ms max per composite frame (29 frames), prep 2 frames ≤ 13.82 ms; tabview page swipe **3.34 ms** avg / 3.84 ms max; screen repaints max 13.87 ms; 0 slow; idle afterwards 0 frames. Composite frames do not flush the front surface, so the kit's `Perf` line does not count them; the `[TILE]` line does. Before the gradient band cost (BLACKMAGIC #33) the TILES repaints took up to 17.6 ms.

### Card 15: button matrix + spinbox + table (LVGL Pro Parity Phase 2 M7)

* An `lv_spinbox` (5 digits with a decimal point after 3, range −9999…99999, rollover; tap a digit to move the cursor), an `lv_buttonmatrix` keypad (`-` `<` `>` `+` on the first row, a double-width **SAVE** with `LV_BUTTONMATRIX_CTRL_CLICK_TRIG` on the second) and a four-row `lv_table` that **SAVE** appends the value to. Serial `;` scrolls to the card and presses `+`, `>`, `+`, **SAVE** in turn.
* **Silicon**: a key press repaints only the pressed key, the spinbox and the new table cell, ≈ **1.6 ms** per frame; the scroll-to-card full repaint is **12.26 ms** max; 0 slow; idle afterwards 0 frames. Object pool 207 / 256: the card pushed the kit past the old 192-object pool, so the showcase now sets `CONFIG_OE_UI_MAX_OBJECTS=256`.

### XML APP: a watch app designed in oe XML (LVGL Pro Parity Phase 3)

* [`examples/oe_xml/watch/watch.xml`](../examples/oe_xml/watch/watch.xml) is turned into C by `oe-studio generate` and built into the kit's context. It has two pages (the home page is kept, settings is created on each visit), state vars bound to a slider, bar, checkbox and roller, `fmt()` and ternary labels, a reusable `nav_button` part, an intro timeline, and English / Hebrew strings. **XML APP** on card 14 slides it in using the kit's back surface; inside, its own buttons navigate; BOOT slides back to the kit. Serial `[` steps through: open, settings, back, close (each load logs `[SCR] xml …`).
* **Silicon**: the generated screen loads match the hand-written ones. Composite frames are **9.99 ms** avg / 10.55 ms max (the kit's hand-written slides: 10.43 ms), prep 3 frames ≤ 8.44 ms, worst frame 12.60 ms, 0 slow; idle afterwards 0 frames; the `b` sweep stays at 0 slow. Object pool 217 / 256 with the app's home page kept. Firmware +4.4 KB.

### Second screen: animated screen loads (LVGL Pro Parity Phase 1 M6)

* Serial `w` (or the second screen's **BACK** button) runs the next of 8 `oe_ui_screen_load_anim` loads (400 ms each) between the kit and a second screen with a radial gradient background: `MOVE_LEFT`, `MOVE_RIGHT`, `MOVE_TOP`, `MOVE_BOTTOM`, `OVER_LEFT`, `OUT_RIGHT`, `FADE_IN`, `FADE_OUT`. Each logs `[SCR] <anim> prep … | run …`.
* **Silicon**: slides 29 frames at **10.43 ms** avg / 10.69 max (one two-layer composite push per frame); fades 28 frames at **14.31 ms** / 14.57 (interlaced: half the bands per frame); prep 3–4 band frames ≤ 8.27 ms. 0 slow frames, and the `b` sweep stays at 0.
* The kit gives the transition its own 434 KB PSRAM back surface. main.cpp owns the front surface, so after a load the kit repaints it in bands (identical pixels); the carousel header and footer are not drawn during the slide.

### Card 6: Timeline (LVGL Pro Parity Phase 1 M3)

* Four chips fly in on one `lv_anim_timeline_t` at `+0`, `+150`, `+300` and `+450 ms` offsets (600 ms each, 1,050 ms playtime), each on a different path: `overshoot`, `ease_out`, a CSS "back" `lv_anim_path_custom_bezier3` (`0.68, -0.55, 0.27, 1.55`) and `bounce`. The exec callback is plain `lv_obj_set_x`.
* **PLAY** resumes forward (restarting from 0 at the end), **REVERSE** plays backwards from wherever the timeline is, and the slider scrubs it (`lv_anim_timeline_set_progress`) and follows playback. Serial `t` scrolls to the card and plays it from the start.
* **Silicon**: three serial plays plus the Easing Lab: 636 frames, `13.97 ms` max (the scroll-jump repaint), 0 slow; back to 0-frame idle afterwards.

## Demo 17: `dot-cube-zoom` — Dot-Cube Zoom + BURST SPHERE

* **Inspiration and credits**: the Amiga demoscene's vector-dot and "bob" effects, in particular **Kefrens' *Desert Dream*** (Amiga 500, released at The Gathering 1993; see [Amiga Scene: Desert Dream](https://microzeit.com/en-us/blogs/news/amiga-scene-desert-dream) by Antti Mutta on microzeit). Also Tom Sella's **dot-cube** (MIT) and its 3D optical-zoom source animation. Everything on screen is original: no art, music or code from those productions is used.
* **INFINITE ZOOM** (mode 0, default): a 6-face 26×26 dot-lattice cube on an exponential seamless zoom loop (4.4 s). Steel-blue perspective dot field → violet/magenta fusion → a Lambert-shaded hot-pink cube → mint rebound → ice-white waffle fracture → a cyan dot field rushing past.
* **BURST SPHERE** (mode 1, tap or `BOOT`; serial `!` emulates `BOOT`): 3,456 shaded bobs (lit balls with a specular hot spot and a dark rim) morph **CUBE → SPHERE → TORUS → CUBE** on a seamless 12 s loop:
  * Each shape breathes with its own travelling ripple: concentric rings on the cube faces, spiral waves on the sphere, waves running round the torus.
  * Every 4 s the dots detonate in a staggered wave from a moving epicentre. Flying dots shrink to sparks with comet tails, two shockwave rings and a flash sweep across the background, and the cloud snaps into the next shape with an ease-out-back overshoot.
  * Colours cycle on per-shape cosine palettes (magenta / violet for the cube, mint / cyan for the sphere, amber / coral for the torus) and blend as the shapes morph. Far dots sink into the background fog; the camera spins faster on each burst, rolls and punches in.
  * Drag to spin. The engine is `oe_demos/demos/dot_burst.h`; `tools/dot_burst_video.cpp` renders the same engine to an MP4 or stills on the host.
* **How BURST SPHERE fits in a frame** (BLACKMAGIC #35–#39):
  * A core-1 worker projects the *next* frame: shape blend, burst and easing from 256-entry LUTs, perspective, fog and depth from a Z LUT, and back-face culling while a shape is at rest. It also builds that frame's colour LUTs into PSRAM staging.
  * Core 0 copies the LUTs into the shared 32 KB SRAM arena and counting-sorts the 4-byte sprite records into strips that are the CO5300 stream bands, each contiguous and far-to-near.
  * The band callback draws the radial background (glow, flash, rings) from an `r² >> 8` LUT at 4-pixel granularity, then the sprites as branch-free row spans of level → colour lookups.
  * No `sqrtf`, `/` or `%` per dot or pixel; no PSRAM framebuffer.
* **Silicon** (BURST SPHERE, 2,646 frames ≈ 3.7 loops): **11.42 ms** avg, **13.49 ms** max, **0 slow**.
  * Core-0 prep is 0.47 ms; the stream is 10.95 ms, of which the band fills take background 1.99 ms + sprites 5.24 ms, overlapped with the DMA.
  * Core 1 takes 5.6 ms per frame with 0.00 ms wait. The pool peaks at 5,370 of 7,096 records, with 0 drops.
  * Switching modes 16 times in a row: max 15.04 ms (a zoom frame), 0 slow.
  * `b` sweep: mode 0 **12.03 / 13.38 ms**, mode 1 **11.93 / 12.79 ms**, 0 slow.
  * Serial `@` prints the per-mode split (outside frame timing).

## 6. Demo 18: `rgb-cube` — RGB565 Palette Cube (All 65,536 Colors)

* **Idea**: The RGB565 color space is a cube (`R` 5 bit × `G` 6 bit × `B` 5 bit), so the demo shows it as one. Object point `(x, y, z) ∈ [0,1]³` maps to exactly one panel color (`R = ⌊32x⌋`, `G = ⌊64y⌋`, `B = ⌊32z⌋`, no dithering), so each face is a 32 × 64 grid of distinct native colors.
* **SWEEP mode** (default): the white `(1,1,1)` corner is cut back to depth `d`, and `d` sweeps `1 → 0 → 1` (7 s each way). The three exposed cavity faces lie on the planes `R = d`, `G = d`, `B = d`, so every color appears when `d = min(R, G, B)`. The cube spins about its white–black diagonal, which faces the viewer, so the cavity stays visible. The subtitle shows a live census from a 64 Kbit "seen" bitmap (8 KB in the shared SRAM arena) of the distinct colors actually streamed. It reaches `65,536 / 65,536` on every sweep (verified on the host harness) and resets at each sweep.
* **SOLID mode** (tap / `BOOT`): the uncut cube tumbles freely on all axes and shows its six gradient faces. Dragging adds tilt, which springs back.
* **Rendering**: with orthographic projection, color is an affine function of screen `(x, y)` on each planar face, so each face rasterizes with three 16.16 fixed-point adds per pixel plus a clamp-free fast path. Painter's order needs no z-buffer: cavity faces draw first, then the front-facing outer faces, which a convex hull never occludes. Bands are generated in IRAM straight into the SRAM ping-pong DMA buffers through `oe_co5300_push_rect_stream`. Only the cube's bounding box, unioned with the previous frame's box, is streamed. The static chrome is never re-sent, and the census badge strip gets its own small push at ≤ 8 Hz.
* **Silicon**: `10.76 ms` avg / `13.78 ms` max in the `b` sweep, and `~11.4 ms` avg over 3,000 steady-state frames.

