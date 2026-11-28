# Hardware Cookbook — Waveshare ESP32-S3-Touch-AMOLED-1.75 / 1.75C

Built from [`boards/TEMPLATE.md`](../../boards/TEMPLATE.md). Requirement-driven best practices, exact `sdkconfig.defaults`, measured silicon budgets, and variant gotchas for the **Waveshare ESP32-S3-Touch-AMOLED-1.75** (bare) and **-1.75C** (cased badge).

> **Maintenance Rule:** Update this file in the same PR whenever development discovers a new DRAM limit, power optimization, radio coexistence rule, pinout constraint, or silicon measurement on this board.

---

## 0. Board Identity & Scope Tags

- **Board**: Waveshare ESP32-S3-Touch-AMOLED-1.75 (`-1.75` bare, `-1.75C` cased badge)
- **SoC**: Espressif **ESP32-S3R8** (Dual-core Xtensa LX7 @ 240 MHz, Wi-Fi 4 + BLE 5.0)
- **Memory**: 512 KB internal SRAM + **8 MB Octal PSRAM (`OPI` @ 80 MHz)** + **32 MB Quad NOR Flash (`QIO` @ 80 MHz, GigaDevice `c8:4019`)**
- **Display / Touch**: 1.75" Round AMOLED `466×466`, **CO5300** QSPI @ 80 MHz (`x_gap=6`, 2px even alignment, DCS `0x51` brightness) + **CST9217** touch (`0x5A`, `TP_INT=GPIO 11`)
- **PMIC / Battery**: **AXP2101** (`0x34`), 3.7 V MX1.25 LiPo (safe ceiling `<= 4200 mV` / `<= 500 mA`)
- **Audio / Sensors / Storage**: **ES8311** DAC (`0x18`) + **NS4150B** amp (`PA_CTRL=GPIO 46`) + **ES7210** 4-ch ADC (`0x40`); **QMI8658** 6-axis IMU (`0x6B`); **PCF85063** RTC (`0x51`, `-1.75` only); **TCA9554** expander (`0x20`, `-1.75` only); MicroSD 1-bit SDMMC (`-1.75` only)
- **ESP-IDF Baseline**: v5.5.6+

| Scope Tag | Meaning |
| :--- | :--- |
| **`[ESP32-S3 Generic]`** | Applies to any ESP32-S3 board with 8 MB Octal PSRAM and ESP-IDF v5.5+. |
| **`[Waveshare 1.75 / 1.75C]`** | Specific to both Waveshare 1.75" AMOLED boards (`CO5300` + `AXP2101` + `ES8311`/`ES7210` + `QMI8658`). |
| **`[Waveshare -1.75C Only]`** | Applies **only** to the cased badge (`TCA9554`, `PCF85063`, MicroSD **absent**). |
| **`[Waveshare -1.75 Only]`** | Applies **only** to the bare board (`TCA9554`, `PCF85063`, MicroSD **present**). |

---

## 1. Requirement: Adding Bluetooth 5.0 LE (NimBLE)

### Internal DRAM Budget & OOM Prevention
- `[ESP32-S3 Generic]` Initializing NimBLE (`nimble_port_init()` → `esp_bt_controller_init()` + `oe_ble_host` task) requires **~40–45 KB of contiguous internal DRAM** even with `CONFIG_BT_NIMBLE_MEM_ALLOC_MODE_EXTERNAL=y`. The BT link-layer controller, VHCI buffers, and DMA descriptors must live in internal SRAM, and `oe_ble_host` must keep its 6 KB stack in internal DRAM because NimBLE writes bonding keys to NVS/flash.
- **Measured on `-1.75C`**: With `14 KB` free internal DRAM, `oe_ble_init()` returned `ESP_ERR_NO_MEM`. After freeing ~34 KB of cold static `.bss` to PSRAM + tuning `sdkconfig.defaults` (`48 KB` free internal DRAM before BLE init), `oe_ble_init()` + `oe_ble_start_advertising()` succeeds cleanly alongside Wi-Fi.

### Recommended `sdkconfig.defaults`
```ini
# [ESP32-S3 Generic] NimBLE host buffers in PSRAM, pinned to Core 0 (Core 1 stays free for UI/DSP)
CONFIG_BT_ENABLED=y
CONFIG_BT_NIMBLE_ENABLED=y
CONFIG_BT_NIMBLE_MEM_ALLOC_MODE_EXTERNAL=y
CONFIG_BT_NIMBLE_PINNED_TO_CORE_0=y
CONFIG_BT_NIMBLE_MAX_CONNECTIONS=1               # Matches oe_ble single-connection FSM; saves DRAM
CONFIG_BT_CTRL_BLE_MAX_ACT=2
CONFIG_BT_CTRL_BLE_ADV_REPORT_FLOW_CTRL_NUM=50   # ESP-IDF 5.5 minimum is 50 (not 30)
CONFIG_BT_CTRL_SCAN_DUPL_CACHE_SIZE=30

# [ESP32-S3 Generic] Keep internal DRAM unfragmented for BT controller + DMA
CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=512
CONFIG_SPIRAM_MALLOC_RESERVE_INTERNAL=16384
CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP=y
```

### Runtime & Security Best Practices
- **Pairing / Encryption `[ESP32-S3 Generic]`**: `oe_ble` enables LE Secure Connections (`sm_sc=1`), persistent bonding (`ble_store_config_init()`), and `BLE_GATT_CHR_F_READ_ENC` / `WRITE_ENC` on custom Optimi TX/RX characteristics. On disconnect/sleep/deinit, `oe_ble` zeroes `last_tx_buf` to prevent cross-session data leakage.
- **ADV PDU Budget `[ESP32-S3 Generic]`**: Legacy 31-byte ADV PDUs hold Flags (3 B) + TX Power (3 B) + 16-bit BAS UUID (4 B) + Name header (2 B) = 12 B overhead → **19 bytes max** for the advertised name (`oe_ble` clamps automatically and places the 128-bit service UUID in the scan response).
- **Power Profiles `[ESP32-S3 Generic]`**: `OE_BLE_PWR_FAST` (`15 ms` conn / `100 ms` ADV), `OE_BLE_PWR_BALANCED` (`45 ms` / `250 ms`), `OE_BLE_PWR_LOW_POWER` (`150 ms`, latency `4` / `1000 ms` ADV).
- **Lazy Init `[Waveshare 1.75 / 1.75C]`**: For occasional provisioning/diagnostics, call `oe_ble_init()` on demand and `oe_ble_sleep(true)` / `oe_ble_deinit()` when idle (~15–25 mA saved).
- **Portability Note**: On an ESP32-S3 board **without** PSRAM, `CONFIG_BT_NIMBLE_MEM_ALLOC_MODE_EXTERNAL=y` is unavailable; disable Wi-Fi or reduce display DMA buffers to fit NimBLE in internal SRAM.

---

## 2. Requirement: Running Wi-Fi + BLE Coexistence

### Recommended `sdkconfig.defaults`
```ini
# [ESP32-S3 Generic] Software Wi-Fi/BLE coexistence + PSRAM Wi-Fi/lwIP buffers
CONFIG_ESP_COEX_SW_COEXIST_ENABLE=y
CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP=y

# CRITICAL: TRY_ALLOCATE_WIFI_LWIP=y switches Wi-Fi TX to STATIC buffers and defaults
# STATIC_TX_BUFFER_NUM to 16 (~26 KB internal DMA DRAM!). Cap it to 4–6!
CONFIG_ESP_WIFI_STATIC_RX_BUFFER_NUM=4
CONFIG_ESP_WIFI_DYNAMIC_RX_BUFFER_NUM=12
CONFIG_ESP_WIFI_STATIC_TX_BUFFER_NUM=4
CONFIG_ESP_WIFI_CACHE_TX_BUFFER_NUM=16
CONFIG_ESP_WIFI_MGMT_SBUF_NUM=16
CONFIG_ESP_WIFI_RX_BA_WIN=4
CONFIG_ESP_WIFI_TX_BA_WIN=4
CONFIG_ESP_WIFI_IRAM_OPT=n
CONFIG_ESP_WIFI_RX_IRAM_OPT=n
```

### Coexistence Rules
1. **Power Save Mode `[ESP32-S3 Generic]`**: Never call `esp_wifi_set_ps(WIFI_PS_NONE)` when `CONFIG_ESP_COEX_SW_COEXIST_ENABLE=y` is enabled — it breaks radio time-slicing and causes Wi-Fi scans to return 0 APs. `oe_wifi` automatically selects `WIFI_PS_MIN_MODEM` under SW COEX.
2. **Scan Dwell `[ESP32-S3 Generic]`**: Use `100..300 ms` active scan dwell per channel so a 13-channel scan (~3–4 s) catches AP beacons between BLE ADV events.
3. **Security (WPA3 / PMF) `[ESP32-S3 Generic]`**: Keep `CONFIG_FEATURE_WPA3_SAE_BIT` enabled and `pmf_cfg.capable = true; pmf_cfg.required = false;` to prevent WPA2 downgrade and spoofed Deauth DoS.
4. **TX Power & Antenna `[Waveshare 1.75 / 1.75C]`**: Cap TX power at `52` (`13 dBm`, `WIFI_BW_HT20`) for clean RF linearity on the compact onboard chip antenna and to prevent brownout dips on small LiPo batteries. *(Boards with external antennas and larger batteries may use up to 19.5 dBm.)*

---

## 3. Requirement: Conserving Internal DRAM & Using External PSRAM

### Measured Boot Memory Budget (`ws-optimi` 21-demo showcase on `-1.75C`)
- **Dynamic internal RAM at boot**: **`163 KiB`** (`142 KiB + 21 KiB`)
- **Free internal DRAM after QSPI DMA + Full-Duplex I2S + Wi-Fi**: **`48 KiB`** (enough for live BLE 5.0 init + advertising)
- **External PSRAM pool**: **`6,235 KiB`** at boot (**`3,500 KiB`** free after dual framebuffers + all 21 demos)

### Placement Matrix (Internal DRAM vs PSRAM)
| Consumer | Placement | Reason |
| :--- | :--- | :--- |
| QSPI display ping-pong DMA (`2 × 18 KB`) | **Internal DMA DRAM** | SPI GDMA cannot burst from Octal PSRAM at 80 MHz without underruns. |
| I2S TX/RX DMA (`~16 KB`) | **Internal DMA DRAM** | I2S GDMA requires internal DMA SRAM. |
| Wi-Fi static RX/TX & BT controller | **Internal DMA DRAM** | Radio MAC/BB hardware DMA requirement. |
| Hot scratch arena (`g_demo_sram_arena`, `32 KB`) | **Internal SRAM** | Shared across active animations for 0-miss inner loops. |
| Flash/NVS-calling task stacks (`main`, `oe_ble_host`, `wifi`) | **Internal DRAM** | ESP-IDF aborts if a PSRAM-stacked task disables flash cache during flash/NVS writes. |
| Framebuffers (`466×466×2 = 434 KB` each) | **PSRAM** (`MALLOC_CAP_SPIRAM`) | 64 KB L1 DCache (64 B lines) hides 80 MHz Octal PSRAM latency. |
| Cold static `.bss`, palettes, widget pools, `oe_xml_rt` / GIF / QR scratch | **PSRAM** (`EXT_RAM_BSS_ATTR`) | Active working set fits in 64 KB DCache → **0.00 ms** regression measured across all 21 demos. |
| Pure compute/audio worker stacks (`oe_mic`, `oe_tel`) | **PSRAM** (`MALLOC_CAP_SPIRAM`) | Requires `CONFIG_FREERTOS_TASK_CREATE_ALLOW_EXT_MEM=y`; must **never** call `nvs_*` or flash write APIs. |

### Required PSRAM `sdkconfig.defaults`
```ini
# [Waveshare 1.75 / 1.75C & ESP32-S3R8] MUST be Octal (OPI) — Quad panics at boot!
CONFIG_SPIRAM=y
CONFIG_SPIRAM_MODE_OCT=y
CONFIG_SPIRAM_SPEED_80M=y
CONFIG_SPIRAM_FETCH_INSTRUCTIONS=y
CONFIG_SPIRAM_RODATA=y
CONFIG_SPIRAM_USE_MALLOC=y
CONFIG_SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY=y
CONFIG_FREERTOS_TASK_CREATE_ALLOW_EXT_MEM=y
CONFIG_ESP_MAIN_TASK_STACK_SIZE=8192
CONFIG_ESP32S3_INSTRUCTION_CACHE_32KB=y
CONFIG_ESP32S3_DATA_CACHE_64KB=y
CONFIG_ESP32S3_DATA_CACHE_LINE_64B=y
```

### DRAM Audit Command
```bash
~/.espressif/python_env/idf5.5_py3.11_env/bin/python -m esp_idf_size --files build/oe_optimi.map | tail -n +5 | sort -k3 -nr | head -n 20
```

---

## 4. Requirement: Conserving Battery & Low-Power Standby

- **Display Power Model `[Waveshare 1.75 / 1.75C]`**: CO5300 AMOLED is self-emissive (black = 0 mA). Dark palettes (`#060A10`) draw **3–5× less** than white screens. Brightness is MIPI DCS `0x51` via `oe_co5300_set_brightness(0..255)` — there is **no** PWM backlight pin. *(Not applicable to backlit IPS/TFT boards.)*
- **0-Frame Idle & IRQ Wake `[Waveshare 1.75 / 1.75C]`**: When `oe_ui_step_and_render()` returns `false`, skip rendering/flushing and block on `ulTaskNotifyTake()` woken by `CST9217 TP_INT` (`GPIO 11`) or button ISR (`GPIO 0` / `GPIO 3`).
- **CPU Frequency Scaling (DFS) `[ESP32-S3 Generic]`**: Enable `CONFIG_PM_ENABLE=y` and `CONFIG_FREERTOS_USE_TICKLESS_IDLE=y`. `oe_power` scales CPU `240 ↔ 80 MHz` while keeping `APB = 80 MHz` so QSPI, I²C, and USB-Serial/JTAG stay rock-solid. `OE_PWR_PROFILE_SAVER` caps FPS at 30, dims AMOLED (`145`), gates QMI8658 into `<15 µA` standby, and sleeps Wi-Fi 8 s after NTP sync (6 h wake interval).
- **Safe Battery Charging Limits `[Waveshare 1.75 / 1.75C — AXP2101]`**: Standard 3.7 V MX1.25 LiPo cells max at **4200 mV** and **<= 500 mA** (`oe_pmic_set_charge_*` rejects higher values with `ESP_ERR_INVALID_ARG`). Never disable `ALDO1..4` or `DCDC1` blindly — they power the display, touch, and I²C pull-ups.

### Deep Sleep Wake Matrix (`oe_power_enter_deep_sleep()`)
| Wake Source | `-1.75C` (Cased) | `-1.75` (Bare) | Hardware Note |
| :--- | :---: | :---: | :--- |
| `BOOT` (`GPIO 0`, active-low) | ✅ `EXT1` | ✅ `EXT1` | `oe_power` enables RTC pull-up automatically. |
| `TP_INT` (`GPIO 11`, active-low) | ✅ `EXT1` | ✅ `EXT1` | Requires keeping touch rail powered; RTC pull-up enabled. |
| `PWR` (`GPIO 3`, active-high) | ✅ `EXT0` | ❌ *(on `TCA9554 EXIO4`)* | On `-1.75`, `PWR` is behind the I²C expander; `oe_power` falls back to `BOOT` to avoid zero-wake soft-brick. |
| `QMI8658` WoM (`QMI_INT1`) | ❌ *(unconnected)* | ❌ *(on `TCA9554 EXIO6`)* | Not routed to an ESP32-S3 RTC GPIO on either variant; `oe_power` puts IMU into `<15 µA` standby instead. *(Other boards wiring `INT1` to an RTC GPIO can use EXT0/EXT1 WoM wake.)* |
| RTC Timer (`timer_wake_s`) | ✅ | ✅ | Always available (`esp_sleep_enable_timer_wakeup`). |

---

## 5. Requirement: Audio Playback & Dual-Mic Capture

- **Bus & Shared I²S Rules `[Waveshare 1.75 / 1.75C]`**: ES8311 DAC and ES7210 ADC share full-duplex `I2S_NUM_0` (`BCLK=GPIO 9`, `LRCK=GPIO 45`, `DOUT=GPIO 8`, `DIN=GPIO 10`). Always call `oe_es8311_init()` **before** `oe_es7210_init()` so MCLK and full-duplex I2S channels are active.
- **Variant Pinout Differences (CRITICAL)**:
  - `[Waveshare -1.75C Only]`: `I2S_MCLK = GPIO 16` (using `GPIO 42` yields silence + dead mic).
  - `[Waveshare -1.75 Only]`: `I2S_MCLK = GPIO 42`.
  - Always pass `binfo.i2s_mclk_gpio` from `oe_i2c_bus_init(&binfo)`.
- **Strapping & Amp Safety `[Waveshare 1.75 / 1.75C]`**: `PA_CTRL` (`GPIO 46`) and `I2S_LRCK` (`GPIO 45`) are strapping pins; never toggle `GPIO 46` manually (`oe_es8311` keeps it LOW except during playback).
- **2-Ch STD vs 4-Ch TDM**: Shared `I2S_NUM_0` runs 2-slot 16-bit Philips STD (32 BCLKs/LRCK); use `OE_ES7210_CFG_DEFAULT()` (`CH1+CH2`). `OE_MIC_MODE_AEC_TDM_4CH` returns `ESP_ERR_NOT_SUPPORTED` until 64-BCLK TDM mode is configured.
- **Callback Constraints**: `oe_es7210_capture_cb_t` executes on `oe_mic` (PSRAM stack) — never call `nvs_*` or SPI flash writes inside it.

---

## 6. Requirement: Persistent Storage (MicroSD vs Flash/NVS)

- **`[Waveshare -1.75 Only]` MicroSD**: 1-bit SDMMC (`CMD=GPIO 1`, `CLK=GPIO 2`, `D0=GPIO 3`). Use `oe_sd_mount()`, `oe_sd_write_file_atomic()`, and `oe_sd_read_file()` (relative paths only; `..`, `.`, and control chars rejected).
- **`[Waveshare -1.75C Only]` No MicroSD**: `GPIO 1/2/3` are `LCD_RST`, `TP_RST`, and `PWR_BTN`! `oe_sd_mount()` detects `-1.75C` and returns `ESP_ERR_NOT_SUPPORTED`. Use NVS or the 8 MB `storage` flash partition (`0x800000`).
- **Credential Storage `[ESP32-S3 Generic]`**: For production units storing Wi-Fi credentials, add an `nvs_keys` partition to `partitions.csv` and enable `CONFIG_NVS_ENCRYPTION=y`.

---

## 7. Requirement: Sensors, Shared I²C Bus & Expansion GPIOs

- **Shared `I2C_NUM_0` (`SDA=GPIO 15`, `SCL=GPIO 14`, 400 kHz) `[Waveshare 1.75 / 1.75C]`**: Wrap every custom transaction in `oe_i2c_lock()` / `oe_i2c_unlock()` (never hold across delays or frame renders). Call `oe_i2c_bus_recover()` (`i2c_master_bus_reset`) if a slave wedges SDA low.
- **Safe Expansion Pins**:
  - `GPIO 17`, `GPIO 18`: safe on **both** `-1.75` and `-1.75C`.
  - `GPIO 16`: safe **only** on `[Waveshare -1.75 Only]` (`oe_ext_gpio_is_safe(16)` returns `false` on `-1.75C` because `GPIO 16` is `I2S_MCLK`).
- **Forbidden Pins `[ESP32-S3R8]`**: `GPIO 33–37` (Octal PSRAM), `GPIO 19–20` (USB-Serial/JTAG), and strapping pins `GPIO 0`, `GPIO 3`, `GPIO 45`, `GPIO 46`.

---

## 8. Requirement: Security & Production Hardening

### Hardening `sdkconfig.defaults` `[ESP32-S3 Generic]`
```ini
CONFIG_FREERTOS_CHECK_STACKOVERFLOW_CANARY=y
CONFIG_COMPILER_STACK_CHECK_MODE_STRONG=y
CONFIG_HEAP_POISONING_LIGHT=y
CONFIG_COMPILER_OPTIMIZATION_ASSERTIONS_ENABLE=y
```

### Release Checklist
- Set `CONFIG_OE_ENABLE_SERIAL_DEV_CMDS=n` to compile out `'Z'` (framebuffer dump + touch injection) and `'U'` (live shader VM bytecode upload).
- Add an `ota_1` slot in `partitions.csv` + `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y` for rollback-safe OTA.
- Enable `CONFIG_ESP_TASK_WDT_PANIC=y` in release builds.
- Keep `CONFIG_OE_XML_RUNTIME=n` (0 B Flash/RAM) unless dynamic runtime XML is needed.
- Apply Secure Boot v2 (`CONFIG_SECURE_BOOT=y`) + Flash Encryption (`CONFIG_SECURE_FLASH_ENC_ENABLED=y`) only on final production units (irreversible eFuse burns).

---

## 9. Quick-Reference Variant & Portability Matrix

| Feature | Waveshare `-1.75C` (Cased) | Waveshare `-1.75` (Bare) | Generic ESP32-S3 Board |
| :--- | :--- | :--- | :--- |
| **Auto-detect (`oe_i2c_bus`)** | `0x20` absent (`has_tca9554=false`) | `0x20` present (`has_tca9554=true`) | Custom board init |
| **`LCD_RST` / `TP_RST`** | `GPIO 1` / `GPIO 2` | `GPIO 39` / `GPIO 40` | Check schematic |
| **`I2S_MCLK`** | **`GPIO 16`** | **`GPIO 42`** | Check schematic |
| **`PWR` Button** | `GPIO 3` (active-high, `EXT0` wake) | `TCA9554 EXIO4` (no deep-sleep wake) | Check schematic |
| **Absent Peripherals** | `TCA9554`, `PCF85063`, MicroSD | None | Board-specific |
| **Safe Expansion GPIOs** | `GPIO 17, 18` | `GPIO 16, 17, 18` | Board-specific |
| **PSRAM / Flash Mode** | 8 MB Octal (`OPI`) / 32 MB `QIO` | 8 MB Octal (`OPI`) / 32 MB `QIO` | Check `R8` (OPI) vs `R2` (Quad) |
