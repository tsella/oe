---
name: oe-hw-driver-workflow
description: >-
  End-to-end workflow for upgrading hardware drivers, auditing silicon registers,
  debugging on live ESP32-S3 hardware over USB-Serial/JTAG, and updating hw_test
  UIs via the oe-studio MCP in the optimi_embedded (oe) repository. Use whenever
  adding/modifying components/oe_* drivers, debugging audio/display/sensor issues
  on silicon, or editing hw_test.xml.
---

# `oe` Hardware Driver & Silicon Verification Workflow

## 1. Driver Implementation & Pure FSM Tests
1. Put pure register encoders/decoders and state transitions in `components/oe_<drv>/include/oe_<drv>_fsm.h` (zero ESP-IDF headers).
2. Add host unit tests (`T1xx`) in `tests/test_state_machines.cpp` (and add `-Icomponents/oe_<drv>/include` to `tests/run_tests.sh` if new).
3. Run `./tests/run_tests.sh` (ASan + UBSan) before building firmware.

## 2. Mandatory Pre-Commit Register & Concurrency Audit
Before committing any hardware driver change, verify every touched register and lock:
- **Datasheet check**: Confirm exact register address, bit positions, reset default, and write-1-to-preserve vs read-modify-write semantics (e.g., AXP2101 `WDT_CLR` is `0x19` bit 3, not `0x18`; ES7210 `REG_MODE_CONFIG` `0x08` must keep `LRCK_RATE_MODE` `0x10`/`0x20`, never `0x00`; ES7210 `ALC_SEL` is `0x16` with `CH1=bit1, CH2=bit0, CH3=bit3, CH4=bit2`; ES8311 DRC `0x35` requires `MAXLEVEL > MINLEVEL`).
- **Shared I²C lock (`Q-I2C-SHARED`)**: Never hold `oe_i2c_lock()` across `vTaskDelay()` calls (>1–2 ms).
- **Shadow state**: Commit cached register/mode shadow variables only after `ESP_OK`.
- **Safe rails (`Q-RAILS-NEVER`)**: Never disable `DCDC1` or overwrite 1.8 V (`ALDO4`) / 1.2 V (`BLDO1`) rails.

## 3. `hw_test` UI Updates via `oe-studio` MCP
- Always edit `boards/<id>/hw_test/ui/hw_test.xml` through the live `oe-studio` MCP (`edit` → `validate` → `save` → `generate(target="native")` → `run_tests`).
- Never call `set_lbl(button_obj, ...)` on an OE-Studio `<button>` (OE-Studio renders button text in a child label; writing `data.text` causes overlapping text). Bind dynamic button captions with `<state-var>` (`{fmt(...)}` or ternary).
- Use `<panel board="<board_id>"/>` so dimensions inherit from `board.yaml`.

## 4. Silicon Debugging & Flashing (macOS)
- Find port dynamically: `PORT=$(ls /dev/cu.usbmodem* 2>/dev/null | head -n1)`.
- Use IDF Python venv for serial diagnostics (system `python3` lacks `pyserial`):
  `~/.espressif/python_env/idf5.5_py3.11_env/bin/python`
- When debugging an unclear hardware symptom (raspy audio, blank screen, sensor drift), add a fast deterministic serial CLI diagnostic (waveform stats / register dump & sweep) rather than guessing.
- After fixing a bug reported from live hardware testing, flash the updated binary before asking the user to re-verify.

## 5. Same-Turn Hardware Documentation Rule
Whenever you discover a non-trivial hardware quirk, register gotcha, or timing nuance on silicon, immediately document it **in the same commit** without waiting to be asked:
- Update `docs/hardware/lessons.md` and the relevant subsystem guide (`docs/hardware/{audio,display,controls,power}.md`).
- If working alongside `ws-millim`, mirror board-level lessons to `ws-millim/lessons.md` and `ws-millim/<subsystem>.md`.
