# Hardware Cookbooks (Per-Board, Requirement-Driven)

Each board supported by `ws-optimi` has its own **requirement-driven Hardware Cookbook** built from [`boards/TEMPLATE.md`](../../boards/TEMPLATE.md). Start from what your app needs (BLE 5.0, Wi-Fi + BLE coexistence, low internal DRAM, multi-day battery life, full-duplex audio, persistent storage, IMU/I²C, production hardening) to get the exact `sdkconfig.defaults`, API patterns, measured budgets, and variant gotchas for your specific board.

## Supported Boards

| Board | Cookbook | Status |
| :--- | :--- | :--- |
| **Waveshare ESP32-S3-Touch-AMOLED-1.75 / 1.75C** | [`waveshare_esp32_s3_amoled_1_75.md`](waveshare_esp32_s3_amoled_1_75.md) | Verified on silicon (`-1.75C` & `-1.75`) |

## Adding a New Board

1. Copy [`boards/TEMPLATE.md`](../../boards/TEMPLATE.md) to `docs/hw_cookbooks/<vendor>_<board>.md`.
2. Fill every section with **measured** DRAM/PSRAM/power/timing numbers from actual hardware (mark unverified items `TBD` rather than guessing).
3. Clearly tag each rule as `[SoC Generic]`, `[Board-Specific]`, or `[Variant-Specific]` so engineers know what carries over when porting.
4. Add the new board to the table above.

## Maintenance Rule (Living Documents)

Whenever development uncovers a new DRAM limit, power optimization, radio coexistence constraint, pinout difference, or ESP-IDF `sdkconfig` interaction on hardware, **update that board's cookbook in the same PR** with the measured impact. If a new requirement category emerges (e.g., Camera, LoRa, Thread/Matter, Ethernet), add the section to [`boards/TEMPLATE.md`](../../boards/TEMPLATE.md) as well.
