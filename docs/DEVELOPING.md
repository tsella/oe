# Developing `ws-optimi` — Maintainer & Agent Guide

This guide is for people and agents **changing `ws-optimi` itself**: its `oe_*` components, the demo showcase, its tests, tools and docs.

**Building your own firmware on top of the `oe_*` components?** Read [`AGENTS.md`](../AGENTS.md) instead. That guide covers integration, the hardware rules and how to use the APIs, and you don't need this page.

The hardware rules in [`AGENTS.md` §3](../AGENTS.md#3-non-negotiable-hardware-rules) apply here too. This page adds the contract for changes to the SDK. The human PR process (branches, commit format, CI, review) is in [`CONTRIBUTING.md`](../CONTRIBUTING.md).

> **Core Mission**: Deliver a rock-solid, zero-bloat (**zero LVGL, zero `Arduino_GFX`, zero Waveshare BSP**) 60 FPS driver SDK where **every frame finishes strictly under `16.00 ms`**, **idle draws zero frames and zero bus bytes**, and **every driver state machine is formally invariant-checked and regression-tested**.

---

## 1. Documentation Map (Maintainer Docs)

Read the relevant guide before touching hardware-facing code:

| Area | Files |
| :--- | :--- |
| **State Machines & Invariants** | [`STATE_MACHINES.md`](STATE_MACHINES.md). **Mandatory read.** It covers the formal state machines (`SM-1`–`SM-17`), invariants, transition tables, audited bugs, and the regression matrix (`T01`–`T86`). |
| **Code Review** | [`CODE_REVIEW.md`](CODE_REVIEW.md) (prioritized holistic audit and its fix status) |
| **Benchmarks & Roadmap** | [`benchmarks/BENCHMARK_REPORT.md`](benchmarks/BENCHMARK_REPORT.md), [`OPTIMIZATION_ROADMAP.md`](OPTIMIZATION_ROADMAP.md) |
| **Plans in Progress** | [`LVGL_PRO_PLAN.md`](LVGL_PRO_PLAN.md), [`LVGL_PRO_PHASE1.md`](LVGL_PRO_PHASE1.md), [`LVGL_PRO_PHASE2.md`](LVGL_PRO_PHASE2.md), [`LVGL_PRO_PHASE3.md`](LVGL_PRO_PHASE3.md), [`LVGL_PRO_PHASE4.md`](LVGL_PRO_PHASE4.md) |
| **Performance Tricks Log** | [`BLACKMAGIC.md`](../BLACKMAGIC.md) (measured ESP32-S3 + CO5300 optimization tricks and pitfalls) |
| **Per-Board Hardware Cookbooks** | [`boards/README.md`](../boards/README.md), [`boards/waveshare_esp32s3_touch_amoled_175/COOKBOOK.md`](../boards/waveshare_esp32s3_touch_amoled_175/COOKBOOK.md), [`boards/TEMPLATE.md`](../boards/TEMPLATE.md). **Refer to the target board's cookbook** before changing memory, power, radio, audio, storage, or pinout code, and keep it up to date as new constraints are learned. |
| **60 FPS Optimization Notes** | [`optimizations/README.md`](optimizations/README.md), [`display_co5300.md`](optimizations/display_co5300.md), [`touch_cst9217.md`](optimizations/touch_cst9217.md), [`graphics_and_ui.md`](optimizations/graphics_and_ui.md), [`audio_es8311.md`](optimizations/audio_es8311.md) |
| **Hardware Lessons Log** | [`hardware/lessons.md`](hardware/lessons.md) |
| **Demo Showcase** | [`DEMOS.md`](DEMOS.md) |

## 2. Repository Layout (`v0.7.0`)

```text
ws-optimi/ (optimi-embedded)
├── boards/             # Multi-board metadata (board.schema.json, boards/<id>/board.yaml, board.cpp, baseline.json, sdkconfig.board, partitions.csv)
├── components/         # Standalone oe_* libraries incl. oe_hal, oe_board (SM-17), oe_gfx (oe_gfx_geom.h), oe_ui, oe_lvgl_compat, oe_xml_rt
├── oe_demos/           # 20-demo 60 FPS showcase, shared 32 KB L1 SRAM demo arena, automated serial benchmark ('b')
├── oe_studio/          # Local web UI studio, oe XML compiler (native oe_ui default + LVGL 9), golden checks & MCP server
├── tests/              # C++20 host suites: FSM T01..T47 + T87 + T101 + T106..T110 + T119..T120, render T48..T102 + T111..T118, native T103..T105
├── tools/              # gen_board.py (board.yaml -> oe_board_config.h), font generator (4-bit AA), benchmark charts, serial capture
├── examples/oe_xml/    # oe XML example projects and committed generated C
├── docs/               # Usage guide, benchmark report, roadmap, state machines, cookbooks (per-board READMEs live in boards/<id>/)
└── .github/            # CI (host tests, sanitizers, firmware build) and PR policy checks
```

---

## 3. Peak-Performance Engineering Mandate

Every change to the SDK must deliver **peak deterministic performance** and satisfy these laws (each board declares its own `perf.frame_budget_us` and `baseline.json`; the numbers below are for the **Waveshare ESP32-S3-Touch-AMOLED-1.75C** reference board):

1. **The `< 16.00 ms` Frame Law**:
   * Every rendered and pushed frame must complete in **< 16.00 ms** on real hardware. Target `< 11 ms` for full-screen transitions and `< 2 ms` for partial widget updates.
   * Log `[SLOW_FRAME]` immediately over serial whenever `total_us > 16000`. **Never ignore a slow frame.** Profile whether `render_us` or `push_us` blew the budget, and fix it.
2. **The Zero-Frame Idle Law**:
   * When nothing on screen moved, execute **0 rasterization, 0 DMA copies, 0 SPI transactions, and 0 I²C touch polls**.
3. **Never Waste SPI Bandwidth on Invisible Pixels**:
   * Push only merged, 2px-aligned dirty rectangles (`oe_co5300_push_rect`).
   * For full-screen transitions on the round 466×466 bezel, use **16-band circular chord clipping**. That pushes `182,668 px` instead of `217,156 px`, which takes `10.35 ms` instead of `11.87 ms` at 80 MHz QSPI.
4. **Hide PSRAM Latency Behind DMA**:
   * Use `2 × 32 KB` internal DMA-capable SRAM ping-pong buffers (`MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL`) with `spi_device_queue_trans()`. PSRAM reads and stitching then run concurrently with SPI2 hardware transfers, so the visible copy cost is `0.00 ms`.
   * Keep `CONFIG_SPI_MASTER_IN_IRAM=y`, `CONFIG_SPI_MASTER_ISR_IN_IRAM=y`, `CONFIG_ESP32S3_DATA_CACHE_64KB=y`, `CONFIG_ESP32S3_DATA_CACHE_LINE_64B=y`, and `CONFIG_COMPILER_OPTIMIZATION_PERF=y` (`-O2`).
5. **Respect Xtensa LX7 ALU & PSRAM Costs**:
   * **Zero integer `/` or `%` inside pixel loops.** The Xtensa LX7 lacks a single-cycle hardware divider. Removing `idx / w` and `idx % w` cut Hebrew crossfades from `17.66 ms` to `9.12 ms`.
   * **Avoid PSRAM read-modify-write on solid or black pixels.** Write 32-bit pixel pairs (`uint32_t`) for fills. Fast-path `dst == 0` (pure black OLED) and `alpha >= 252` (opaque) without reading or unpacking the background RGB565.
   * **Cull empty interior geometry.** Use row-wise annular chord bounds for rings and arcs, and corner-only SDF evaluation for rounded cards.
   * **Trade abundant Octal PSRAM (8 MB) for zero-render transitions.** Pre-render static screens, tall scrollable lists and templates into PSRAM, so scrolling and transitions cost `0.00 ms` render time.
6. **No Third-Party UI Stacks**: no LVGL, `Arduino_GFX`, Waveshare BSP or `esp_lcd` panel drivers as dependencies. `oe_lvgl_compat` is a clean-room API shim, not a copy of LVGL source.

---

## 4. State-Machine Discipline

Follow these rules before you modify or add any stateful driver (display DMA, touch and gestures, audio and PA, Wi-Fi with sleep and roam, power, UI):

1. **Make Every State Machine Explicit**:
   * Replace ad-hoc multi-boolean combinations (`bool a, b, c, d`) with a single `enum` state variable and an explicit transition helper function.
   * Document every state, invariant and valid transition in [`STATE_MACHINES.md`](STATE_MACHINES.md).
2. **Audit Concurrency, Retries, & Error Paths**:
   * Check every ISR, FreeRTOS timer callback, event handler and task boundary for race conditions. Use `std::atomic`/CAS or a dedicated mutex, never unprotected `volatile bool` pairs.
   * Verify that every error return (`spi_device_queue_trans`, `i2c_master_transmit`, `esp_wifi_start`, `i2s_channel_write`) leaves the machine in a **valid, recoverable state**. That means no leaked locks, stuck DMA counts, `PA_CTRL` stuck `HIGH`, or permanently dead Wi-Fi.

---

## 5. Verification Workflow (After Every Change)

1. **Host regression tests** must pass 100%:
   ```bash
   ./tests/run_tests.sh
   OE_SANITIZE=1 ./tests/run_tests.sh   # ASan + UBSan
   ```
   Every behavior change gets a regression test with the next free `Txx` id: FSM and logic tests go in `tests/test_state_machines.cpp`, pixel tests in `tests/test_render.cpp`. Confirm that the test fails without the fix.
2. **Firmware build** with `-Wall -Werror`:
   ```bash
   source ~/esp/esp-idf/export.sh && idf.py build
   ```
3. **Hardware pass** for render, display, touch or power changes. Flash to `/dev/cu.usbmodem*`, then run the serial benchmark (`b` in `idf.py monitor`) and confirm `slow(>16ms)=0` for every affected demo.
4. **Performance log**: if the change taught you a trick or a pitfall that moved a measured number, add or update its entry in [`BLACKMAGIC.md`](../BLACKMAGIC.md) (and delete entries it disproves).
5. **Per-board Hardware Cookbook**: refer to [`boards/README.md`](../boards/README.md) and `boards/<id>/COOKBOOK.md` before modifying radio, memory/DRAM/PSRAM, battery/deep-sleep, audio, storage, or board-specific code. **Whenever you learn a new DRAM limit, coexistence quirk, power rule, pinout constraint, or `sdkconfig.defaults` interaction, update that board's `COOKBOOK.md` in the same PR** with measured numbers and scope tags (and add new requirement sections to [`boards/TEMPLATE.md`](../boards/TEMPLATE.md) when bringing up new board capabilities).
6. **Docs**: update [`STATE_MACHINES.md`](STATE_MACHINES.md) if any state, invariant or bug status changed. Update the user-facing guide ([`USAGE_GUIDE.md`](USAGE_GUIDE.md), the component docs, [`AGENTS.md`](../AGENTS.md)) if a public API, Kconfig option or hardware behavior changed. Add a `CHANGELOG.md` entry under `[Unreleased]`.

## 6. Adding a Demo

Use the recipe in [`USAGE_GUIDE.md` §13](USAGE_GUIDE.md#13-add-a-new-demo-to-the-showcase-carousel). Demos share the 32 KB L1 SRAM arena (`g_demo_sram_arena`), must register a serial key, and must pass the benchmark with `slow(>16ms)=0` before they land. List new demos in [`DEMOS.md`](DEMOS.md).
