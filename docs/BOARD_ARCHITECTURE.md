# Multi-Board & HAL Architecture

This document describes how **`optimi_embedded`** separates board hardware definitions, HAL interfaces, chip drivers, geometry helpers, and application code so the same firmware, UI, and OE-Studio designs run across multiple ESP32-S3 boards and display geometries with zero hot-path overhead.

---

## 1. Design Principles

* **Compile-time hot paths**: Display width, height, shape, alignment, pixel format, and pin assignments are generated at build time into `oe_board_config.h` and propagated globally (`-include oe_board_config.h`). Pixel loops, row strides, and DMA band pushes fold into immediates with **0 B** runtime dispatch overhead.
* **Zero-DRAM board metadata**: Runtime board descriptors (`oe_disp_info_t`, variant tables) live in flash `.rodata`. Per-object UI state lives in PSRAM.
* **Board-owned hardware facts**: Pinouts, bus addresses, variant detection, power-rail bring-up, IMU PCB orientation (`oe_imu_mount_t`), and antenna RF caps (`oe_radio_rf_cfg_t`) live in `boards/<id>/`, never hard-coded inside chip drivers.
* **Deterministic bring-up (SM-17)**: `oe_board_init()` brings up buses, rails, variant latching, and peripherals in a strict, idempotent state machine that degrades cleanly when optional parts are absent.
* **Per-board performance baselines**: Every board defines its own `perf.frame_budget_us` in `board.yaml` and tracks its own measured silicon numbers in `boards/<id>/baseline.json`.

---

## 2. Repository Layout

```text
boards/
├── README.md                            # Board index & per-board Hardware Cookbook guide
├── board.schema.json                    # JSON Schema validating every board.yaml
├── TEMPLATE.md                          # Template for new board cookbooks (boards/<id>/COOKBOOK.md)
├── waveshare_esp32s3_touch_amoled_175/  # Reference board (466×466 round CO5300)
│   ├── board.yaml                       # Single source of truth: SoC, display, buses, quirks
│   ├── board.cpp                        # SM-17 bring-up & variant detection (-1.75 / -1.75C)
│   ├── sdkconfig.board                  # Board/module Kconfig (target, flash, PSRAM, console)
│   ├── partitions.csv                   # Flash partition layout
│   ├── baseline.json                    # Machine-readable silicon benchmark baseline
│   ├── BLACKMAGIC.md                    # Board- & panel-specific measured performance tricks
│   ├── COOKBOOK.md                      # Requirement-driven hardware/memory/radio/power cookbook
│   └── README.md                        # Generated hardware spec & quirks table
├── ci_probe_rect/                       # Rectangular 410×502 compile/test probe board
│   ├── board.yaml
│   ├── board.cpp
│   └── sdkconfig.board
└── host_sim/                            # Host simulator board definition
    └── board.yaml

components/
├── oe_hal/                              # Chip-agnostic HAL types, link-time display API & memory
│   └── include/
│       ├── oe_disp.h                    # oe_disp_info_t, oe_disp_push_*(), oe_pixfmt_t, rotation
│       ├── oe_hal.h                     # oe_imu_mount_t, oe_radio_rf_cfg_t
│       └── oe_mem.h                     # OE_EXT_BSS, oe_alloc_ext/oe_calloc_ext PSRAM fallback
├── oe_board/                            # Build-time board wiring & SM-17 bring-up
│   ├── CMakeLists.txt                   # Runs tools/gen_board.py, injects oe_board_config.h & board_reqs.cmake
│   ├── Kconfig                          # CONFIG_OE_BOARD_ID, rotation, custom board dir
│   └── include/
│       ├── oe_board.h                   # oe_board_t, oe_board_init(), oe_board_get()
│       └── oe_board_fsm.h               # SM-17 portable header-only bring-up FSM
├── oe_i2c_bus/                          # Pure shared I2C_NUM_0 master + mutex + reg helpers
├── oe_axp2101/                          # AXP2101 PMIC driver + oe_pmic_fsm.h
├── oe_pcf85063/                         # PCF85063 RTC driver
├── oe_tca9554/                          # TCA9554 8-bit I/O expander driver
├── oe_btn/                              # Debounced physical buttons (SM-15)
├── oe_power/                            # Chip-agnostic power manager (configured via oe_power_ops_t)
└── oe_gfx/
    └── include/
        └── oe_gfx_geom.h                # Compile-time geometry helpers (dg::CX, dg::SAFE_*, dg::px())

tools/
└── gen_board.py                         # Validates board.yaml -> oe_board_config.h, variants.inc, README.md
```

---

## 3. Board Metadata (`board.yaml` & `tools/gen_board.py`)

Every board lives in `boards/<id>/` with a `board.yaml` validated against [`boards/board.schema.json`](../boards/board.schema.json).

### Key Sections of `board.yaml`
* **`id`, `identity`**: Unique board identifier, vendor, marketing name, and optional datasheet/schematic links.
* **`mcu` & `memory`**: Target chip (`esp32s3`), CPU frequency, flash size/mode/speed, PSRAM size/mode (`octal` / `quad` / `none`).
* **`display`**: `width`, `height`, `shape` (`round` or `rect`), `pixfmt` (`rgb565_be`, `rgb565_le`, `rgb666`, `rgb888`), `align_px`, `col_offset`, `row_offset`, `rotation`, `default_brightness`, `has_hw_brightness`, `has_aod_idle`.
* **`buses` & `components`**: Pin assignments for QSPI/SPI/I²C/I²S/SDMMC and peripheral entries (display, touch, PMIC, IO expander, RTC, IMU, audio DAC/ADC/amp, buttons, radio) with `required: true|false`.
* **`variants`**: Optional runtime board variants (e.g., Waveshare `-1.75` vs `-1.75C`) with per-variant pin overrides (`lcd_rst`, `tp_rst`, `i2s_mclk`, `pwr_btn`).
* **`imu.mount` & `radio.rf`**: PCB axis transform (`swap_xy`, `invert_x/y/z`) and antenna RF limits (`max_tx_power_qdbm`, `ht20`).
* **`perf`**: `frame_budget_us` (e.g. `16000` for 60 FPS) and baseline reference.
* **`quirks`**: Structured hardware errata (`id`, `severity`, `applies_to`, `summary`, `handled_by`, optional `invariant`).

### Build-Time Code Generation (`tools/gen_board.py`)
`components/oe_board/CMakeLists.txt` invokes `tools/gen_board.py` at configure time:
1. Validates `boards/<id>/board.yaml` against `boards/board.schema.json`.
2. Emits `oe_board_config.h` (compile-time `#define` constants for `OE_DISP_W`, `OE_DISP_H`, `OE_DISP_SHAPE_ROUND`, `OE_DISP_PIXFMT`, `OE_DISP_X_GAP`, `OE_DISP_ROW_OFFSET`, `OE_DISP_ALIGN_PX`, `OE_DISP_ROTATION`, `OE_BOARD_HAS_*`, pin macros, IMU mount, and RF config) and propagates it globally to all components via `-include oe_board_config.h`.
3. Emits `variants.inc` (static `.rodata` variant pin table consumed by `boards/<id>/board.cpp`).
4. Emits `board_reqs.cmake` (`OE_BOARD_REQUIRES`) from `board.yaml`'s `components:` list so `oe_board` only pulls in drivers actually populated on the target board.
5. Optionally generates `boards/<id>/README.md` via `--markdown <path>`.

---

## 4. HAL Layer (`components/oe_hal`)

`oe_hal` defines the chip-agnostic data types and zero-cost inline helpers shared by drivers, graphics, UI, and applications:

### Display (`oe_disp.h`)
* **`oe_disp_shape_t`**: `OE_SHAPE_RECT`, `OE_SHAPE_ROUND`.
* **`oe_pixfmt_t` & `oe_px_t`**: `OE_PIXFMT_RGB565_BE`, `OE_PIXFMT_RGB565_LE`, `OE_PIXFMT_RGB666`, `OE_PIXFMT_RGB888`, with `oe_px_t` resolving to `uint16_t` (RGB565) or `uint32_t` (RGB666/RGB888) via `OE_DISP_PIXFMT`.
* **`oe_disp_info_t`**: Flash `.rodata` struct returned by `oe_disp_get_info()` holding dimensions, shape, pixel format, alignment, offsets, rotation, frame budget, and brightness/AOD flags.
* **`oe_touch_map_rotation()`**: Inline coordinate transform composing panel rotation (`0°`/`90°`/`180°`/`270°`) with touch glass `rotate_180`.
* **Shape-aware frame pushes**: Display drivers expose `oe_disp_push_frame_full()`, `oe_disp_push_frame_compose()`, `oe_disp_push_frame_crossfade()`, and `oe_disp_push_frame_stream()` aliases so `oe_ui`, `oe_shader`, and demos dispatch to round chord-band or rectangular full-width DMA paths transparently.

### Sensors & Radio (`oe_hal.h`)
* **`oe_imu_mount_t` & `oe_imu_apply_mount()`**: Separates PCB axis mounting (`swap_xy`, `invert_x/y/z`) from the IMU chip driver (`oe_qmi8658_set_mount()`).
* **`oe_radio_rf_cfg_t`**: Separates board-specific antenna TX power cap (`max_tx_power_qdbm`) and bandwidth (`ht20`) from generic router compatibility fixes in `oe_wifi`.

---

## 5. Board Bring-Up & SM-17 (`components/oe_board`)

Applications initialize hardware through a single idempotent entry point:

```cpp
oe_board_t board = {};
ESP_ERROR_CHECK(oe_board_init(&board, OE_BOARD_INIT_ALL));
```

`oe_board_init()` accepts a selective `init_mask` (`OE_BOARD_INIT_DISPLAY`, `OE_BOARD_INIT_TOUCH`, `OE_BOARD_INIT_IMU`, `OE_BOARD_INIT_AUDIO`, `OE_BOARD_INIT_POWER`, or `OE_BOARD_INIT_ALL`) and supports incremental calls (initializing additional subsystems later without re-running already-initialized ones).

### SM-17 State Machine (`oe_board_fsm.h`)
Portable, header-only, host-tested (`T120`):

```text
UNINIT -> BUS_UP -> RAILS_UP -> VARIANT_LATCHED -> DRIVERS_UP -> READY
                                                \-> DEGRADED  -/
                                  (any required failure) -> FAILED
```

**Invariants**:
* **`INV-BD1`**: No peripheral driver or variant probe may run before `RAILS_UP`.
* **`INV-BD2`**: Variant is latched once in `VARIANT_LATCHED` and is immutable thereafter.
* **`INV-BD3`**: Repeated `oe_board_init()` calls are idempotent.
* **`INV-BD4`**: A missing optional peripheral clears its capability bit (`OE_CAP_*`) and transitions `DEGRADED -> READY`.
* **`INV-BD5`**: A missing required peripheral transitions to `FAILED` with a named `oe_board_err_t`.

---

## 6. Resolution- & Shape-Independent Geometry (`oe_gfx_geom.h`)

`components/oe_gfx/include/oe_gfx_geom.h` derives every layout coordinate at compile time from `OE_DISP_W`, `OE_DISP_H`, and `OE_DISP_SHAPE_ROUND` (**0 B RAM, 0 runtime overhead**):

* **C macros**: `OE_GEOM_W`, `OE_GEOM_H`, `OE_GEOM_ROUND`, `OE_GEOM_CX`, `OE_GEOM_CY`, `OE_GEOM_SAFE_X0/Y0/W/H`, `OE_GEOM_PX(n)`, `OE_GEOM_VP(n)`.
* **C++ `dg` (`oe::geom`) namespace**: `dg::W`, `dg::H`, `dg::ROUND`, `dg::CX`, `dg::CY`, `dg::R_INSCRIBED`, `dg::SAFE_SIDE`, `dg::SAFE_X0`, `dg::SAFE_Y0`, `dg::SAFE_W`, `dg::SAFE_H`, `dg::px(ref_px)`, `dg::vp(ref_px)`.
* On round displays, `SAFE_*` computes the largest inscribed square (`min_side * 181 / 256`, rounded even); on rectangular displays, `SAFE_*` spans the full panel (`0, 0, W, H`).

---

## 7. Selecting a Board at Build Time

### Built-in Boards (`boards/<id>/`)
```bash
# Default reference board (Waveshare ESP32-S3-Touch-AMOLED-1.75 / 1.75C)
idf.py -DOE_BOARD=waveshare_esp32s3_touch_amoled_175 build flash monitor

# Rectangular 410×502 CI probe board
idf.py -DOE_BOARD=ci_probe_rect build
```

### Out-of-Tree Custom Boards
Keep proprietary hardware definitions outside the SDK repository:
```bash
idf.py -DCONFIG_OE_BOARD_CUSTOM=y -DCONFIG_OE_BOARD_DIR=/path/to/my_board build
```

### Display Rotation & Wi-Fi Overrides
* **Rotation**: Set `CONFIG_OE_DISP_ROTATION` (`0`, `90`, `180`, `270`, or `-1` for board default from `board.yaml`).
* **Wi-Fi**: Disable compile-time Wi-Fi support via `CONFIG_OE_BOARD_DISABLE_WIFI=y` (passes `--no-wifi` to `gen_board.py`).

### `sdkconfig` Layering
`CMakeLists.txt` layers defaults in strict precedence order:
1. `sdkconfig.defaults` (SDK performance laws & app defaults)
2. `boards/<id>/sdkconfig.board` (board-specific target, flash, PSRAM, console, and partition table overrides — wins over generic defaults)

---

## 8. Adding a New Board

1. **Create `boards/<id>/`** containing:
   * `board.yaml` (conformant to [`boards/board.schema.json`](../boards/board.schema.json))
   * `board.cpp` (implements `oe_board_init()`, `oe_board_get()`, `oe_board_variant()`, and `oe_disp_get_info()`)
   * `sdkconfig.board` (target SoC, flash/PSRAM config, partition table path)
   * `partitions.csv` (if custom flash layout is needed)
   * `README.md` (generate skeleton with `python3 tools/gen_board.py boards/<id> --markdown boards/<id>/README.md` and/or follow [`boards/TEMPLATE.md`](../boards/TEMPLATE.md))
   * `baseline.json` (measured silicon frame times & memory after bring-up)
2. **Validate** schema and codegen:
   ```bash
   python3 tools/gen_board.py boards/<id> --out-dir /tmp/oe_board_check
   ```
3. **Build & test**:
   ```bash
   ./tests/run_tests.sh
   idf.py -DOE_BOARD=<id> build
   ```
4. **Add board preset to OE-Studio** (optional): Register the board geometry in [`oe_studio/lib/boards.js`](../oe_studio/lib/boards.js) so designers can preview and reflow screens for the new display.
