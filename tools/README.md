# `tools/` — Host Utilities & Asset Generators

Host-side scripts and utilities for capturing live hardware output, generating bundled fonts/images/charts, and validating translation packs. Run all commands from the repository root (`/Users/tsella/Develop/ws-optimi` or your clone root).

## Index

| Tool | Category | Purpose | External Dependencies |
| :--- | :--- | :--- | :--- |
| [glslc.py](glslc.py) | Shader Compiler | Compile Shadertoy-style GLSL (`vec3 mainImage(vec2 uv)`) into either live-reloadable row-vectorized VM bytecode (`.oesh`, `--push` in ~5 ms) or native `IRAM_ATTR` C++ (`--target cpp`) | None (stdlib Python; POSIX `termios` for `--push`) |
| [record_video.py](record_video.py) | Capture | Record 60 FPS H.264 MP4s directly from live ESP32-S3 hardware via virtual-clock stepped capture (`'Z'`) | `ffmpeg` (stdlib Python only; no `pyserial`) |
| [screencap.py](screencap.py) | Capture | Capture a single `466×466` PNG screenshot over USB-Serial/JTAG (`SCREENCAP` protocol) | `Pillow` (no `pyserial`) |
| [fluid_video.cpp](fluid_video.cpp) | Capture (Host Sim) | Compile and render `oe_demos/demos/fluid_sim.h` natively on the host at 60 FPS with scripted touch/tilt into an MP4 | `clang++` (C++20), `ffmpeg` |
| [dot_burst_video.cpp](dot_burst_video.cpp) | Capture (Host Sim) | Render the dot-cube BURST SPHERE engine (`oe_demos/demos/dot_burst.h`) on the host: a 60 FPS MP4 of the 12 s loop, single stills, or a 4×3 contact sheet | `clang++` (C++20), `ffmpeg` |
| [oe_studio/](oe_studio/) | UI Authoring | `oe` XML toolchain: `oe-studio validate` (file:line:col diagnostics, round-panel safe-area lint) `generate` (plain LVGL 9 C) `preview` (host render to PNG with object rectangles, `--watch`), `test` (UI checks with golden images) and `serve` (web studio + versioned HTTP API) and `mcp` (MCP server for agents), [`docs/OE_STUDIO.md`](../docs/OE_STUDIO.md) ([`docs/OE_XML.md`](../docs/OE_XML.md)) | Node ≥ 20 (no npm packages) |
| [gen_smooth_fonts.py](gen_smooth_fonts.py) | Asset Generator | Rasterize 4-bit anti-aliased multi-language Unicode bitmap fonts (Latin-Ext, Cyrillic, Hebrew RTL, connected Arabic RTL) into `oe_fonts.h`/`.c` | `Pillow`, macOS system TTFs |
| [gen_demo_images.py](gen_demo_images.py) | Asset Generator | Generate LVGL-9-format `RGB565A8` and `A8` C image arrays for the `oe-ui-kit` image card (`oe_demos/demos/kit_images.c`) | None (stdlib only) |
| [check_translations.py](check_translations.py) | Validation | Verify `lv_translation_add_static()` packs against `oe_fonts.c` glyphs, 63-byte label buffer limits, and `tags × languages` matrix sizes | None (stdlib only) |
| [gen_bench_chart.py](gen_bench_chart.py) | Charts | Render light & dark SVG charts of the three-way UI stack benchmark (`bench/README.md`) | None (stdlib only) |
| [gen_benchmark_charts.py](gen_benchmark_charts.py) | Charts | Render the 5 dark-mode PNG benchmark report charts (`01`–`05`) into `docs/benchmarks/charts/` | `matplotlib`, `numpy` |

---

## 1. Capture & Recording

### `record_video.py` — Live Hardware 60 FPS Video Recorder
Drives the ESP32-S3-Touch-AMOLED-1.75C in deterministic virtual-clock stepped capture mode (`'Z'` over native USB-Serial/JTAG, implemented in [../oe_demos/video_rec.h](../oe_demos/video_rec.h)). Each frame advances the demo's virtual clock by `1 / fps` seconds, optionally injects emulated touch presses/strokes, captures the exact rendered pixels (stream demos via `oe_co5300_set_stream_capture`, framebuffer demos from `s_fb_cur`), transfers them with circular PackBits RGB565-BE RLE + Adler-32 verification (~500 KB/s), and pipes raw RGB24 frames into `ffmpeg`.

```bash
# Record 30 seconds (1,800 frames @ 60 FPS) of neon-fluid ('a') with 5 random touch strokes
python3 tools/record_video.py --demo a --length 30 --fps 60 --presses 5 --seed 42 --out neon_fluid_60fps.mp4

# Record the currently displayed demo for 5 seconds without switching or injecting touch
python3 tools/record_video.py --demo "" --length 5 --presses 0 --out current_demo.mp4
```

**Options:**
- `--port PATH` — Serial port (default: auto-detect first `/dev/cu.usbmodem*`).
- `--demo KEY` — Single-character demo shortcut sent before recording (default: `a` = `neon-fluid`; pass `""` to record the active demo).
- `-l, --length SEC` — Video duration in seconds (overrides `--frames` using `round(length * fps)`).
- `--frames N` — Total frames to capture when `--length` is omitted (default: `300`).
- `--fps N` — Virtual clock step and output MP4 framerate (default: `60`).
- `--presses N` — Number of emulated random touch strokes inside the central circular canvas, avoiding the top/bottom nav bezel (default: `5`; `0` disables).
- `--seed N` — RNG seed for reproducible emulated presses (default: `42`).
- `--out PATH` — Output MP4 path (default: `capture_60fps.mp4`).
- `--ffmpeg PATH` — Explicit `ffmpeg` binary path (auto-searches `PATH`, `~/.local/bin/ffmpeg`, Homebrew).
- `--codec {h264,h265}` — Video encoder: `h264` (`libx264`, default) or `h265` (`libx265` with `hvc1` tag for macOS/QuickTime).
- `--crf N` — Encoder CRF quality (default: `16` for `h264`, `20` for `h265`).

### `screencap.py` — Single-Frame Hardware Screenshot
Connects over POSIX `termios` (raw 8N1, no `pyserial`), optionally sends a text command, triggers `SCREENCAP`, decodes the Base64 + RLE RGB565-BE VRAM dump, applies a circular mask, and writes a `466×466` PNG.

```bash
python3 tools/screencap.py -o screenshot.png
python3 tools/screencap.py -p /dev/cu.usbmodem1101 -c SHOW_CLOCK -o clock.png
```

**Options:** `-p/--port`, `-o/--out` (required), `-c/--cmd` (optional pre-capture command).

### `fluid_video.cpp` — Host-Side `neon-fluid` Renderer
Standalone C++20 host driver that compiles the exact simulation engine from [../oe_demos/demos/fluid_sim.h](../oe_demos/demos/fluid_sim.h) and pipes 60 FPS frames directly to `ffmpeg` (useful for fast offline iteration on fluid tuning without flashing).

```bash
clang++ -std=c++20 -O2 -Imain/demos tools/fluid_video.cpp -o /tmp/fluid_video
/tmp/fluid_video 900 neon_fluid_sim.mp4 -1 tilt
```

**Positional args:** `[frames=600] [out=fluid.mp4] [mode=0]` (`0`=neon, `1`=metal, `2`=ink, `-1`=cycle all three) `[tilt]` (any 4th arg enables a 0.8 g gravity sweep after 2 s).

### `dot_burst_video.cpp` — Host-Side dot-cube BURST SPHERE Renderer
Compiles the same engine the board streams (`oe_demos/demos/dot_burst.h`) and fills frames through the same `fill_band()` in the CO5300 band rows, masked to the round panel. It also reports host projection / fill times and the peak sort-pool use (silicon numbers come from the board: serial `@` on the demo).

```bash
clang++ -std=c++20 -O2 -Imain/demos tools/dot_burst_video.cpp -o /tmp/dot_burst_video
/tmp/dot_burst_video video dot_burst.mp4 12      # the 12 s loop at 60 fps
/tmp/dot_burst_video still frame.ppm 6.15        # one frame at loop time 6.15 s
/tmp/dot_burst_video sheet sheet.ppm             # 4x3 contact sheet across the loop
```

---

## 2. Asset & Code Generators

### `glslc.py` — Dual-Backend GLSL Shader Compiler (Row-Vector VM + Native C++)
Compiles a Shadertoy-style GLSL subset (`float`, `vec2`, `vec3`, swizzles, `uv`, `iTime`, `iMouse`, `iTouch`, `iImu`, `sin`/`cos`/`length`/`distance`/`dot`/`atan`/`abs`/`min`/`max`/`clamp`/`fract`/`floor`/`step`/`smoothstep`/`mix`/`palette`) into either:
- **`--target vm`**: Compact `.oesh` bytecode (108–166 B) for [../components/oe_shader/include/oe_shader_vm.h](../components/oe_shader/include/oe_shader_vm.h), with `--push` for **~5–11 ms live hot-reload** over USB-Serial/JTAG (`'U'` command) without reflashing (`13.16–14.24 ms` @ 60 FPS on ESP32-S3 at `--scale 4`).
- **`--target cpp`**: Standalone zero-overhead `IRAM_ATTR` C++ `oe_shader_row_fn_t` using `oe_sh_*` fixed-point LUTs (bit-for-bit identical to `--target vm`).

```bash
# Live hot-reload onto ESP32-S3 over USB in ~5 ms (locked 60 FPS at scale 4)
python3 tools/glslc.py examples/shaders/neon_vortex.glsl --target vm --push
python3 tools/glslc.py examples/shaders/plasma_rings.glsl --target vm --push
python3 tools/glslc.py --stop   # Exit live VM shader mode

# Transpile the exact same GLSL into a native IRAM_ATTR C++ shader header
python3 tools/glslc.py examples/shaders/neon_vortex.glsl --target cpp -o neon_vortex.h
```

### `gen_smooth_fonts.py` — Multi-Language 4-Bit Anti-Aliased Font Generator
Rasterizes macOS system TTFs (SF Compact Rounded, SF Mono, New York, SF Hebrew, SF Arabic, with fallbacks) into 4-bit alpha-packed C glyph tables with tabular fixed-width digits and Unicode coverage for ASCII, European Latin-Extended, Russian Cyrillic, Hebrew RTL, and Arabic base + Presentation Forms-B (connected cursive + Lam-Alef ligatures).

```bash
python3 tools/gen_smooth_fonts.py
```

**Outputs:**
- [../components/oe_gfx/include/oe_fonts.h](../components/oe_gfx/include/oe_fonts.h)
- [../components/oe_gfx/src/oe_fonts.c](../components/oe_gfx/src/oe_fonts.c)

### `gen_demo_images.py` — LVGL 9 Image Asset Generator (`oe-ui-kit`)
Analytically renders 4×4 supersampled sprites (`kit_orb` 64×64 `RGB565A8`, `kit_bolt` 32×32 `A8`, and 3-slice pill button sets `kit_pill_*` in released/pressed/checked states) using the exact C layout emitted by LVGL 9's `LVGLImage.py`.

```bash
python3 tools/gen_demo_images.py
```

**Output:** [../oe_demos/demos/kit_images.c](../oe_demos/demos/kit_images.c)

---

## 3. Validation

### `check_translations.py` — Static Translation Pack Linter
Parses every `lv_translation_add_static(languages, tags, translations)` call in the specified C/C++ source files and fails (exit code `1`) if:
1. Any translation contains a glyph missing from the checked bundled fonts in `oe_fonts.c` (Arabic base letters `U+0621..U+064A` are validated alongside their shaped presentation forms).
2. Any translated string exceeds `OE_UI_TEXT_MAX - 1` (`63` bytes).
3. The `translations[]` array length does not equal `tags × languages`.

```bash
python3 tools/check_translations.py oe_demos/demos/demo_ui_kit.cpp
python3 tools/check_translations.py --fonts ui_15,ui_20 --max-bytes 63 oe_demos/demos/*.cpp
```

---

## 4. Benchmark Charts

### `gen_bench_chart.py` — Three-Way UI Stack SVG Charts
Generates dependency-free light and dark SVG charts of the real-board measurements from [../bench/README.md](../bench/README.md) comparing Stock BSP + LVGL 8.4, LVGL 8.4 on `oe_*` drivers, and `optimi_embedded`.

```bash
python3 tools/gen_bench_chart.py
```

**Outputs:**
- `docs/benchmarks/charts/ui_stack_benchmark_light.svg`
- `docs/benchmarks/charts/ui_stack_benchmark_dark.svg`

### `gen_benchmark_charts.py` — Full Benchmark Report PNG Charts
Generates the 5 dark-mode `matplotlib` charts embedded in [../docs/benchmarks/BENCHMARK_REPORT.md](../docs/benchmarks/BENCHMARK_REPORT.md):
1. `01_frame_latency_stock_vs_optimi.png`
2. `02_all_demos_60fps_budget.png`
3. `03_touch_and_bus_efficiency.png`
4. `04_flash_and_ram_footprint.png`
5. `05_optimization_waterfall.png`

```bash
python3 tools/gen_benchmark_charts.py
```
