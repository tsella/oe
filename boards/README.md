# Boards (`boards/`)

Board definitions, bring-up code (`board.cpp`), Kconfig defaults (`sdkconfig.board`), silicon baselines (`baseline.json`), board-specific performance notes (`BLACKMAGIC.md`), and requirement-driven hardware cookbooks (`COOKBOOK.md`).

For the full multi-board HAL and codegen architecture, see [`docs/BOARD_ARCHITECTURE.md`](../docs/BOARD_ARCHITECTURE.md).

## Supported Boards

| Board ID | Hardware | Docs & Cookbook | Status |
| :--- | :--- | :--- | :--- |
| **`waveshare_esp32s3_touch_amoled_175`** | Waveshare ESP32-S3-Touch-AMOLED-1.75 / 1.75C (`466×466` round CO5300) | [README](waveshare_esp32s3_touch_amoled_175/README.md) · [COOKBOOK](waveshare_esp32s3_touch_amoled_175/COOKBOOK.md) · [BLACKMAGIC](waveshare_esp32s3_touch_amoled_175/BLACKMAGIC.md) · [hw_test](waveshare_esp32s3_touch_amoled_175/hw_test/README.md) | Verified on silicon (`-1.75C` & `-1.75`) |
| **`ci_probe_rect`** | Rectangular `410×502` AMOLED probe (no IMU/audio/PMIC) | [board.yaml](ci_probe_rect/board.yaml) | Compile / geometry CI probe |
| **`host_sim`** | Host simulator board definition | [board.yaml](host_sim/board.yaml) | Host tests & OE-Studio |

Select a board at build time:
```bash
idf.py -DOE_BOARD=waveshare_esp32s3_touch_amoled_175 build flash monitor
```

---

> [!NOTE]
> ### Per-Board Hardware Cookbooks (`COOKBOOK.md`)
> Each physical board carries its own requirement-driven **Hardware Cookbook** (`boards/<id>/COOKBOOK.md`) built from [`TEMPLATE.md`](TEMPLATE.md). Start from what your app needs (BLE 5.0, Wi-Fi + BLE coexistence, low internal DRAM, multi-day battery life, full-duplex audio, persistent storage, IMU/I²C, production hardening) to get the exact `sdkconfig.defaults`, API patterns, measured budgets, and variant gotchas for that board.
>
> **Adding a new board**:
> 1. Create `boards/<id>/` with `board.yaml` (validated against [`board.schema.json`](board.schema.json)), `board.cpp`, and `sdkconfig.board`.
> 2. Copy [`TEMPLATE.md`](TEMPLATE.md) to `boards/<id>/COOKBOOK.md` and fill every section with **measured** DRAM/PSRAM/power/timing numbers from actual hardware (mark unverified items `TBD` rather than guessing).
> 3. Create a standalone hardware testbed app at `boards/<id>/hw_test/` following [`HW_TEST_TEMPLATE.md`](HW_TEST_TEMPLATE.md) (starting from `boards/waveshare_esp32s3_touch_amoled_175/hw_test/`).
> 4. Clearly tag each rule as `[SoC Generic]`, `[Board-Specific]`, or `[Variant-Specific]` so engineers know what carries over when porting.
> 5. Add the new board to the table above.
>
> **Living-document rule**: Whenever development uncovers a new DRAM limit, power optimization, radio coexistence constraint, pinout difference, or ESP-IDF `sdkconfig` interaction on hardware, **update that board's `COOKBOOK.md` (and `BLACKMAGIC.md`) in the same PR** with the measured impact. If a new requirement category emerges (e.g. Camera, LoRa, Thread/Matter, Ethernet), add the section to [`TEMPLATE.md`](TEMPLATE.md) as well.
