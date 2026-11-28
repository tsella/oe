# Hardware Cookbook — `<Vendor> <Board Name>`

> **Template Notice:** Copy `boards/TEMPLATE.md` to `docs/hw_cookbooks/<vendor>_<board>.md` (or `boards/<id>/README.md`) when bringing up a new board. Replace all `<placeholders>` with verified hardware facts and measured numbers. Keep this document updated in the same PR whenever development discovers a new DRAM, power, radio, pinout, or silicon constraint.

---

## 0. Board Identity & Scope Tags

- **Board**: `<Vendor> <Model>` (Variants: `<Variant A>`, `<Variant B>`)
- **SoC**: `<e.g., ESP32-S3R8, Dual-core LX7 @ 240 MHz>`
- **Memory**: `<SRAM>`, `<PSRAM size/mode/speed>`, `<Flash size/mode/speed>`
- **Display / Touch**: `<Panel, resolution, bus, driver IC, touch IC>`
- **PMIC / Battery**: `<PMIC IC, battery connector/chemistry, safe Vchg/Ichg>`
- **Audio / Sensors / Storage**: `<DAC/ADC/Amp, IMU, RTC, MicroSD>`
- **ESP-IDF Baseline**: `<e.g., v5.5.6+>`

| Scope Tag | Meaning |
| :--- | :--- |
| **`[SoC Generic]`** | Applies to any board using this SoC family + memory class. |
| **`[Board-Specific]`** | Specific to this PCB / schematic (rails, antenna, display, shared buses). |
| **`[Variant A Only]`** | Applies only to `<Variant A>` (pinout / populated chips differ). |
| **`[Variant B Only]`** | Applies only to `<Variant B>`. |

---

## 1. Requirement: Adding Bluetooth LE (NimBLE)

### Internal DRAM Budget & OOM Prevention
- **Minimum contiguous internal DRAM required at `nimble_port_init()`**: `<e.g., ~40–45 KB>`
- **Stack placement**: `<Note whether host task stack must stay in internal DRAM for NVS/flash>`

### Recommended `sdkconfig.defaults`
```ini
# Paste verified BT / NimBLE / SPIRAM settings here
```

### Runtime & Security Best Practices
- **Pairing / Encryption**: `<LE SC, bonding, GATT *_ENC/*_AUTHEN flags>`
- **ADV PDU Budget**: `<Max advertised name bytes, scan response usage>`
- **Power Profiles**: `<Active vs balanced vs low-power conn/ADV intervals>`
- **Portability Note**: `<What changes on a different board without PSRAM or with different RF>`

---

## 2. Requirement: Running Wi-Fi + BLE Coexistence

### Recommended `sdkconfig.defaults`
```ini
# Paste verified COEX + Wi-Fi buffer settings here
```

### Coexistence Rules
1. **Power Save Mode**: `<e.g., WIFI_PS_MIN_MODEM mandatory under SW COEX>`
2. **Scan Dwell**: `<Active scan min/max ms per channel>`
3. **Security (WPA3 / PMF)**: `<SAE + 802.11w PMF settings>`
4. **TX Power & Antenna**: `<Board-specific max TX power dBm & bandwidth>`

---

## 3. Requirement: Conserving Internal DRAM & Using External PSRAM

### Measured Boot Memory Budget
- **Dynamic internal RAM at boot**: `<e.g., XXX KiB>`
- **External PSRAM pool**: `<e.g., XXXX KiB>`

### Placement Matrix (Internal DRAM vs PSRAM)
| Consumer | Placement | Reason |
| :--- | :--- | :--- |
| Display / Audio DMA buffers | Internal DMA DRAM | `<GDMA requirement>` |
| Flash/NVS-calling task stacks | Internal DRAM | `<Flash cache disable constraint>` |
| Framebuffers & cold static `.bss` | PSRAM (`EXT_RAM_BSS_ATTR`) | `<L1 DCache hides latency>` |
| Pure compute/audio worker stacks | PSRAM (`MALLOC_CAP_SPIRAM`) | `<Requires FREERTOS_TASK_CREATE_ALLOW_EXT_MEM=y>` |

### DRAM Audit Command
```bash
python -m esp_idf_size --files build/<app>.map | tail -n +5 | sort -k3 -nr | head -n 20
```

---

## 4. Requirement: Conserving Battery & Low-Power Standby

- **Display Power Model**: `<AMOLED self-emissive black=0mA vs IPS backlight PWM, brightness API>`
- **0-Frame Idle & IRQ Wake**: `<Touch/button IRQ pin & task notification pattern>`
- **CPU Frequency Scaling (DFS)**: `<Active vs idle MHz, APB clock floor>`
- **Safe Battery Charging Limits**: `<Max Vchg mV, max Ichg mA, protected PMIC rails>`

### Deep Sleep Wake Matrix
| Wake Source | `<Variant A>` | `<Variant B>` | Hardware Note |
| :--- | :---: | :---: | :--- |
| `<Button / Touch / IMU / Timer>` | ✅/❌ | ✅/❌ | `<RTC GPIO pull-up/down, expander limitations>` |

---

## 5. Requirement: Audio Playback & Microphone Capture

- **Bus & Shared I²S Rules**: `<I2S port, full-duplex vs half-duplex, init order>`
- **Variant Pinout Differences**: `<MCLK / PA_CTRL / strapping pins>`
- **Callback / Stack Constraints**: `<PSRAM stack flash-safety, pop-free amp sequencing>`

---

## 6. Requirement: Persistent Storage (MicroSD vs Flash/NVS)

- **MicroSD Availability & Pin Conflicts**: `<Which variants have SD; conflicting pins on other variants>`
- **Atomic Writes & Path Safety**: `<Recommended API & constraints>`
- **Credential / Secret Storage**: `<NVS encryption, nvs_keys partition>`

---

## 7. Requirement: Sensors, Shared Buses & Expansion GPIOs

- **Shared Bus Locking & Lockup Recovery**: `<I2C/SPI mutex, bus reset recovery>`
- **Safe Expansion Pins**: `<List per variant>`
- **Forbidden Pins**: `<PSRAM, USB, Flash, strapping pins>`

---

## 8. Requirement: Security & Production Hardening

### Hardening `sdkconfig.defaults`
```ini
# Stack protector, canary, heap poisoning, assertions
```

### Release Checklist
- `<Disable dev serial commands, OTA rollback partition, TWDT panic, Secure Boot / Flash Encryption>`

---

## 9. Quick-Reference Variant & Portability Matrix

| Feature | `<Variant A>` | `<Variant B>` | Generic `<SoC>` Board |
| :--- | :--- | :--- | :--- |
| Auto-detect method | `<...>` | `<...>` | `<...>` |
| Key variant pins | `<...>` | `<...>` | `<...>` |
| Absent peripherals | `<...>` | `<...>` | `<...>` |
| PSRAM / Flash mode | `<...>` | `<...>` | `<...>` |
