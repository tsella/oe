# State Machines, Invariants, Reachable Bugs & Regression Matrix

Single source of truth for all **explicit and implicit state machines** in `oe` (ported and hardened from `ws-millim`). Every driver state machine is formally specified below with its states, invariants, valid transitions, audited invalid/reachable failure modes from the baseline code, prioritized issues, and automated regression test coverage.

---

## Executive Triage Summary (Prioritized by Impact)

| Priority | Issue | Subsystem | Confirmed Reachable Bug(s) | Status | Regression Tests |
| :---: | :---: | :--- | :--- | :---: | :--- |
| **P0** | **#1** | `oe_wifi` | **6-boolean state explosion**: (1A) Concurrent `wifi_scan_task` + `wifi_roam_scan_task` double-spawn race (no atomic CAS before `xTaskCreate`); (1B) `enter_wifi_sleep_cb` (timer task) vs `GOT_IP` (event task) race yielding `CONNECTED && SLEEPING`; (1C) Failed `esp_wifi_start()` in `net_time_wake()` leaves Wi-Fi permanently dead (`!sleeping && !started`, no timer); (1D) Duplicate `esp_wifi_connect()` on boot (`E wifi: sta is connecting`) + 2s infinite roam/reconnect battery drain loop. | Fixed | `T01`, `T02`, `T03`, `T04` |
| **P0** | **#2** | `oe_co5300` | **DMA deadlock & sleep/concurrency hazards**: (2A) Unchecked `spi_device_queue_trans()` error still increments `in_flight`, deadlocking `spi_device_get_trans_result(portMAX_DELAY)` forever while holding `SPI2_HOST`; (2B) Missing panel power state (`SLEEPING`) & mutex allows `RAMWR` bursts during panel sleep or concurrent brightness calls; (2C) Re-entrant `co5300_init()` leaks `64 KB` internal DMA SRAM; (2D) Unchecked `bottom_bar_y < 0` OOB read in `co5300_push_circle_swipe()`. | Fixed | `T05`, `T06`, `T07` |
| **P0** | **#3** | `oe_cst9217` | **Stuck touch, ghost velocity & unrecovered ESD wedge**: (3A) I²C mutex contention (`board_i2c_lock(15)` timeout) or transient NACK splits swipes or drops release events; (3B) Non-atomic ISR flag + zero hardware reset recovery on consecutive I²C failures permanently wedges touch after ESD/brownout; (3C) `s_vx`/`s_vy` never cleared after `just_released`, leaking ghost flick velocity onto subsequent idle frames. | Fixed | `T08`, `T09`, `T10` |
| **P0** | **#4** | `oe_es8311` | **PA stuck HIGH & unguarded init/error paths**: (4A) `PA_CTRL` (`GPIO 46`) pulled `HIGH` even when `es8311_set_volume_and_mute()` fails I²C lock/NACK, and mid-stream I²S errors lack guaranteed `mute → silence flush → PA LOW` teardown; (4B) Calling `init()` twice leaks mutex, I²S channel, and flash mmap handle. | Fixed | `T11`, `T12` |
| **P1** | **#5** | `oe_gfx` | **Non-transitive dirty-rect merge & tall-surface flush hazard**: (5A) Merging rect `C` into `r[0]` returns immediately without re-checking intersections with `r[1..N-1]`, causing duplicate overlapping QSPI pushes; (5B) `gfx_flush()` on tall surfaces (`height > DISP_H`) passes out-of-range `y1` or wrong height to `co5300_push_circle_full()`. | Fixed | `T13`, `T14` |

---

## SM-1: `oe_wifi` — Wi-Fi Station, Sleep, Manual Scan & Auto-Roam

### Baseline Evidence (Implicit 6-Boolean State Machine in `ws-millim/main/net_time.cpp`)
The original driver tracked state across **6 independent unprotected `volatile` variables** (`g_wifi_connected`, `g_wifi_sleeping`, `s_wifi_started`, `s_scanning`, `s_manual_reconnecting`, `s_fail_count` — $2^6 = 64$ combinations, of which only 7 are physically valid):
* **Evidence 1A (Concurrent Scan Race)**: `net_time.cpp:135` (`wifi_event_handler`) and `net_time.cpp:493` (`net_time_start_scan`) checked `if (s_scanning)` without atomic CAS, while `s_scanning = true` was only set *inside* the spawned FreeRTOS task (`net_time.cpp:348`, `net_time.cpp:422`). Two rapid disconnects or a simultaneous UI scan spawn two concurrent scan tasks racing on `esp_wifi_scan_start()`.
* **Evidence 1B (`CONNECTED && SLEEPING` Race)**: `enter_wifi_sleep_cb()` (`net_time.cpp:54`) executed on `esp_timer` task while `wifi_event_handler(IP_EVENT_STA_GOT_IP)` (`net_time.cpp:147`) executed on `sys_evt` task with no mutex—allowing `GOT_IP` to set `g_wifi_connected = true` concurrently with `g_wifi_sleeping = true`.
* **Evidence 1C (Permanent Radio Death on Failed Wake)**: `net_time_wake()` (`net_time.cpp:253`) cleared `g_wifi_sleeping = false` *before* verifying `esp_wifi_start() == ESP_OK`. If `esp_wifi_start()` failed, the radio remained `!sleeping && !started` with both `s_wakeup_timer` and `s_reconnect_timer` stopped—permanently dead until reboot.
* **Evidence 1D (Observed in Live Serial Log)**: `I (1335) net_time: Wi-Fi STA started, connecting...` followed immediately by `E (1335) wifi: sta is connecting, return error` (duplicate `esp_wifi_connect()` on duplicate `STA_START` delivery), plus fixed 2s `schedule_reconnect(2000)` ping-pong when out of AP range.

### Explicit Hardened State Machine (`oe_wifi_fsm_t`)
* **States**: `WIFI_ST_UNINIT`, `WIFI_ST_STOPPED_SLEEP`, `WIFI_ST_STARTING`, `WIFI_ST_CONNECTING`, `WIFI_ST_CONNECTED`, `WIFI_ST_BACKOFF`, `WIFI_ST_SCANNING_MANUAL`, `WIFI_ST_SCANNING_ROAM`.
* **Invariants**:
  * `INV-W1`: At most **one** scan task (`SCANNING_MANUAL` or `SCANNING_ROAM`) can exist at any instant (enforced under mutex *before* spawning).
  * `INV-W2`: `is_connected() && is_sleeping()` is **impossible** (single `enum` state).
  * `INV-W3`: From `STOPPED_SLEEP`, a failed `esp_wifi_start()` rolls back cleanly to `STOPPED_SLEEP` and re-arms a retry wake timer (never stranded).
  * `INV-W4`: `esp_wifi_connect()` is issued **only** on transition into `CONNECTING` (duplicate `STA_START` while already `CONNECTING` is a no-op).
  * `INV-W5`: Repeated `NO_AP_FOUND` / disconnect failures back off exponentially (`1.5s → 3s → 6s → 12s → 30s → 60s` cap) to protect battery life.

### Transition Table

| From State | Event / Guard | To State | Action / Invariant Enforcement |
| :--- | :--- | :--- | :--- |
| `UNINIT` | `EV_INIT_OK` | `STARTING` | Configure WPA2-PSK (no-PMF), `esp_wifi_start()` |
| `STARTING` | `EV_STA_START` | `CONNECTING` | Issue single `esp_wifi_connect()` (`INV-W4`) |
| `CONNECTING` | `EV_STA_START` (duplicate) | `CONNECTING` | No-op (prevents `sta is connecting` error) |
| `CONNECTING` | `EV_GOT_IP` | `CONNECTED` | Reset `fail_count = 0`, `backoff = 1500 ms`, restart SNTP |
| `CONNECTING` / `CONNECTED` | `EV_DISCONNECTED` (fail < 2 & not `NO_AP_FOUND`) | `BACKOFF` | Arm exponential backoff timer (`INV-W5`) |
| `CONNECTING` / `CONNECTED` | `EV_DISCONNECTED` (`NO_AP_FOUND` or fail ≥ 2, has known APs) | `SCANNING_ROAM` | Atomically claim scan slot under mutex before spawn (`INV-W1`) |
| `CONNECTED` | `EV_SLEEP_TIMER` (`!ext_power`) | `STOPPED_SLEEP` | Stop reconnect timer, `esp_wifi_stop()`, arm 6h wake timer (`INV-W2`) |
| `STOPPED_SLEEP` | `EV_WAKE` (`start_ok`) | `STARTING` | Start STA, cancel 6h timer |
| `STOPPED_SLEEP` | `EV_WAKE` (`start_fail`) | `STOPPED_SLEEP` | Roll back cleanly, arm 30s retry wake timer (`INV-W3`) |
| Any (except `UNINIT`, `SCANNING_*`) | `EV_USER_SCAN` | `SCANNING_MANUAL` | Atomically claim scan slot under mutex (`INV-W1`) |
| `SCANNING_MANUAL` / `SCANNING_ROAM` | `EV_SCAN_DONE` (matched new AP) | `CONNECTING` | Apply new creds & reconnect |
| `SCANNING_MANUAL` / `SCANNING_ROAM` | `EV_SCAN_DONE` (no switch) | `BACKOFF` | Arm exponential backoff timer (`INV-W5`) |

---

## SM-2: `oe_co5300` — Display Power & Ping-Pong QSPI DMA Pipeline

### Baseline Evidence (`ws-millim/main/co5300_drv.cpp`)
* **Evidence 2A (DMA Queue Failure Deadlock)**: `co5300_drv.cpp:316-325` ignored the return value of `spi_device_queue_trans()` and unconditionally incremented `in_flight++`. Any queued error leaves `spi_device_get_trans_result(..., portMAX_DELAY)` blocked forever while holding `SPI2_HOST`.
* **Evidence 2B (Unguarded Sleep & Concurrency)**: `co5300_set_sleep(true)` put CO5300 into `DISPOFF + SLPIN`, yet `co5300_push_rect()` / `co5300_push_circle_full()` had no mutex and no `SLEEPING` check—allowing pixel writes to a sleeping panel or concurrent `0x51` brightness commands colliding on `SPI2_HOST`.
* **Evidence 2C (Double-Init Leak)**: Calling `co5300_init()` twice re-allocated `2 × 32 KB` internal DMA buffers without freeing prior handles.
* **Evidence 2D (Overlay Bounds)**: `co5300_push_circle_swipe()` did not validate `bottom_bar_y >= 0 && bottom_bar_y <= DISP_H` before indexing `overlay_bar_be + (y - bottom_bar_y) * DISP_W`.

### Explicit Hardened State Machine (`oe_co5300_state_t`)
* **States**: `DISP_ST_UNINIT`, `DISP_ST_ACTIVE`, `DISP_ST_SLEEPING`.
* **Invariants**:
  * `INV-D1`: Every SPI transaction (`0x02` cmd or `0x32` DMA burst) holds `s_disp_mutex` and requires `s_state == DISP_ST_ACTIVE` (except wake command `SLPOUT → DISPON`).
  * `INV-D2`: `in_flight` equals the **exact** number of transactions for which `spi_device_queue_trans() == ESP_OK`; on any queue error, all successfully queued transactions are drained and `spi_device_release_bus()` is guaranteed to run.
  * `INV-D3`: Every `CASET`/`RASET` window satisfies `0 <= x0 < x1 < 466`, `0 <= y0 < y1 < 466`, `(x0 & 1) == 0`, `(y0 & 1) == 0`, `(x1 & 1) == 1`, `(y1 & 1) == 1`, and `CASET` includes `+6` X-gap.
  * `INV-D4`: `co5300_init()` is idempotent (calling when already initialized returns `ESP_OK` without leaking DMA SRAM).

### Transition Table

| From State | Event / Guard | To State | Action |
| :--- | :--- | :--- | :--- |
| `UNINIT` | `init()` (alloc + SPI + init seq OK) | `ACTIVE` | Allocate `2×32 KB` DMA SRAM, 80 MHz QSPI, vendor init |
| `UNINIT` | `init()` (any step fails) | `UNINIT` | Free partial DMA buffers / SPI bus cleanly |
| `ACTIVE` | `push_*()` | `ACTIVE` | Lock mutex, enforce `INV-D2`/`INV-D3`, ping-pong DMA |
| `ACTIVE` | `set_sleep(true)` | `SLEEPING` | Lock mutex, send `0x28` (`DISPOFF`), `0x10` (`SLPIN`) |
| `SLEEPING` | `push_*()` | `SLEEPING` | Return `0` immediately (0 SPI bytes while asleep!) |
| `SLEEPING` | `set_sleep(false)` | `ACTIVE` | Lock mutex, send `0x11` (`SLPOUT`), wait `120 ms`, `0x29` (`DISPON`) |

---

## SM-3: `oe_cst9217` — Touch IRQ, Debounce, Velocity & ESD Recovery

### Baseline Evidence (`ws-millim/main/cst9217_drv.cpp`)
* **Evidence 3A (I²C Lock Contention Split)**: When `board_i2c_lock(15)` timed out during an audio/RTC transaction, `cst9217_poll()` fell through to `else if (s_was_pressed && now - last_touch < 35000)`, dropping press state prematurely after 35 ms of bus contention instead of distinguishing **bus busy** from **finger lifted**.
* **Evidence 3B (No ESD Wedge Recovery & Plain `volatile` ISR Flag)**: `s_tp_irq_flag` used plain `volatile bool` (non-atomic on dual-core Xtensa), and persistent I²C NACKs never triggered `cst_hw_reset()`—permanently wedging touch if the IC glitched.
* **Evidence 3C (Ghost Velocity After Release)**: `cst9217_drv.cpp:320` left `s_vx`/`s_vy` populated after `just_released`, returning stale non-zero velocity on every subsequent idle frame.

### Explicit Hardened State Machine (`oe_touch_fsm_t`)
* **States**: `TP_ST_IDLE`, `TP_ST_PRESSED`, `TP_ST_DEBOUNCE_HOLD`, `TP_ST_RECOVERING`.
* **Invariants**:
  * `INV-T1`: `just_pressed` and `just_released` are mutually exclusive single-frame pulses; `IDLE` frames ALWAYS report `vx == 0, vy == 0, dx == 0, dy == 0`.
  * `INV-T2`: Transient I²C lock contention (`ESP_ERR_TIMEOUT`) during `PRESSED` holds state cleanly (`DEBOUNCE_HOLD` up to `45 ms`) without incrementing hardware fault counter or emitting spurious release/press edges.
  * `INV-T3`: `5` consecutive genuine I²C NACK/transfer failures (`err != ESP_OK`; never idle `ESP_OK` polls with `data[6] == 0x00`) transition to `RECOVERING` → hardware reset (`TP_RST` low 10 ms → high 60 ms) → `IDLE` (releasing any stuck press cleanly).
  * `INV-T4`: IRQ flag uses atomic `exchange(false)` so an edge arriving *during* an I²C read is never lost.
  * `INV-T5`: A clean `ESP_OK` read with no new report (`data[6] != 0xAB`, `OE_TP_READ_NO_PACKET`) while a finger is down is a **stationary hold**, not contention: the FSM stays `PRESSED` at the last position with zero motion (so `550 ms` long-press still fires) until the explicit `points == 0` release frame, with a `5 s` safety release.

### Transition Table

| From State | Event / Guard | To State | Action |
| :--- | :--- | :--- | :--- |
| `IDLE` | I²C read: `points > 0 && status == 0x06` | `PRESSED` | Emit `just_pressed = true`, reset velocity ring, `dx=dy=0` |
| `IDLE` | No IRQ & `INT == HIGH` | `IDLE` | Zero I²C traffic, `vx = vy = 0` (`INV-T1`) |
| `PRESSED` | I²C read: still pressed | `PRESSED` | Update `(x, y)`, `dx, dy`, timestamped velocity ring |
| `PRESSED` | I²C read: valid ACK & `points == 0` | `IDLE` | Emit `just_released = true`, report final `(vx, vy)` once, then zero stored `(s_vx, s_vy)` (`INV-T1`) |
| `PRESSED` | I²C busy / non-ACK (`< 45 ms`) | `DEBOUNCE_HOLD` | Hold `pressed = true`, `dx = dy = 0` (`INV-T2`) |
| `DEBOUNCE_HOLD` | Valid pressed read | `PRESSED` | Resume drag seamlessly, reset error streak |
| `DEBOUNCE_HOLD` | Valid release or timeout (`>= 45 ms`) | `IDLE` | Emit `just_released = true`, zero velocity |
| Any | `consec_i2c_errors >= 5` | `RECOVERING` → `IDLE` | Pulse `TP_RST`, re-exit cmd mode, release stuck press (`INV-T3`) |

---

## SM-4: `oe_es8311` — Audio Codec, I²S Clocks & PA Pop-Suppression

### Baseline Evidence (`ws-millim/main/hal_board.cpp`)
* **Evidence 4A (PA Stuck HIGH / Unverified Unmute)**: `hal_board.cpp:259` (`es8311_set_volume_and_mute`) ignored `board_i2c_lock` timeout and I²C errors, then unconditionally pulled `PA_CTRL = 1`. No state guard ensured `mute → silence flush → PA LOW` on I²S write errors.
* **Evidence 4B (Double-Init Resource Leak)**: Calling `hal_audio_init()` twice overwrote `s_audio_mutex`, `s_i2s_tx`, and `s_voice_mmap_handle`.

### Explicit Hardened State Machine (`oe_audio_state_t`)
* **States**: `AUD_ST_UNINIT`, `AUD_ST_IDLE_MUTED`, `AUD_ST_PLAYING`.
* **Invariants**:
  * `INV-A1`: `PA_CTRL == HIGH` **iff** `s_state == AUD_ST_PLAYING`.
  * `INV-A2`: Entering `PLAYING` requires `ES8311` I²C unmute + volume write to succeed first; if I²C fails, abort and remain `IDLE_MUTED` with `PA_CTRL == LOW`.
  * `INV-A3`: Exiting `PLAYING` (normal completion OR I²S error) **always** runs the pop-free teardown: write trailing silence → mute `ES8311` (`0x31 = 0x60`) → `PA_CTRL = LOW` → `IDLE_MUTED`.
  * `INV-A4`: `init()` is idempotent (`AUD_ST_UNINIT` guard) and validates `WSMV` voice pack bounds + 16-bit alignment before exposing mmap pointer.
  * `INV-A5`: Async playback runs on ONE persistent worker task. A new request or `oe_es8311_stop()` raises an abort flag that every stream / clip / voice loop checks per 16 ms chunk, so the running playback leaves `PLAYING` through the normal `INV-A3` teardown before the next request starts (a one-slot queue keeps only the newest request).

---

## SM-5: `oe_gfx` — Dirty-Rectangle Tracker & Surface Flush

### Baseline Evidence (`ws-millim/main/gfx.cpp`)
* **Evidence 5A (Non-Transitive Merge → Duplicate QSPI Pushes)**: `gfx.cpp:104` merged a newly added rect `C` into `r[0]` and returned immediately. If the expanded `r[0]` now overlapped `r[1]`, `r[0]` and `r[1]` remained as two overlapping rects and pushed the overlapping pixels **twice** in one frame.
* **Evidence 5B (Tall-Surface Flush Hazard)**: `gfx_flush()` did not check `s->height == DISP_H`, so accidentally calling `gfx_flush()` on a tall `466 × 1680` Settings surface passed out-of-bounds `y1` or assumed 466px height.

### Explicit Hardened State Machine (`oe_dirty_state_t`)
* **States**: `DIRTY_CLEAN` (`count == 0 && !full`), `DIRTY_RECTS` (`1 <= count <= 16 && !full`), `DIRTY_FULL` (`full == true && count == 0`).
* **Invariants**:
  * `INV-G1`: In `DIRTY_CLEAN`, `gfx_flush()` performs **0** SPI transactions and returns `0`.
  * `INV-G2`: In `DIRTY_RECTS`, **no two rects overlap or sit within merge tolerance** (iterative transitive merge loop until fixed point).
  * `INV-G3`: Every stored rect satisfies CO5300 2px even alignment and `0 <= x0 <= x1 < DISP_W`, `0 <= y0 <= y1 < s->height`.
  * `INV-G4`: `gfx_flush()` enforces `s->height == DISP_H` (returns `0` safely if invoked on an offscreen tall surface; use `gfx_flush_viewport(s, scroll_y)` for tall surfaces).

---

## SM-6: `oe_i2c_bus` — Shared I²C Bus, PMIC Rails & Board Variant

* **States**: `BUS_UNINIT` → `BUS_READY` (idempotent initialization).
* **Invariants**:
  * `INV-B1`: `AXP2101` (`0x34`) peripheral 3.3V rails (`ALDO1`/`ALDO2`) are powered *before* scanning or initializing downstream I²C/QSPI chips.
  * `INV-B2`: `TCA9554` (`0x20`) probe result is latched once at boot and determines immutable board pinout (`-1.75C` vs `-1.75`) for `oe_co5300`, `oe_cst9217`, and `oe_es8311`.
  * `INV-B3`: Every bus transaction acquires `s_i2c_mutex` via `oe_i2c_lock(timeout_ms)` and releases via `oe_i2c_unlock()`.

---

## SM-7: `oe_ui` — Retained-Mode Pointer Capture, Gestures & Dirty-Idle FSM

* **States**: `OE_UI_PTR_IDLE`, `OE_UI_PTR_PRESSED`, `OE_UI_PTR_DRAGGING`, `OE_UI_PTR_SCROLLING`.
* **Invariants**:
  * `INV-U1`: Pointer capture locks onto the hit widget on `just_pressed` and **always** clears `OE_UI_STATE_PRESSED` on drag-off or `just_released` (no stuck pressed buttons).
  * `INV-U2`: Vertical drag `> 10 px` on a child inside a `OE_UI_TYPE_SCROLL` cancels `PRESSED` on the child, hands off to `OE_UI_PTR_SCROLLING`, and suppresses child `OE_UI_EV_CLICKED`.
  * `INV-U3`: Holding `>= 550 ms` within `10 px` fires `OE_UI_EV_LONG_PRESSED` **exactly once** and suppresses `OE_UI_EV_CLICKED` on release.
  * `INV-U4`: Once all tweens, springs, and scroll velocities settle, `oe_ui_tick_anims()` returns `false` and leaves `ctx->dirty` in `OE_DIRTY_CLEAN` (**0-frame idle**). Extended in Phase 1 M1: integer `exec` animations count as active through their delay, repeat delays and playback, land exactly on their final value, release their slot *before* `done_cb` runs (so callbacks may chain or delete the target), and are cancelled without `done_cb` when the target is deleted. `oe_ui_step_and_render()` returns `true` while any animation or `on_frame` hook work is pending, and `false` only when fully idle. Extended in Phase 1 M3: an exec anim may have no target object (the setter owns invalidation, e.g. timeline masters and plain variables), a context-aware `path_ex` path, and its own playback duration and delay; `ctx->now_us` records the latest frame clock so anims started from event callbacks share the frame time base.
  * `INV-U5`: Any visible `OE_UI_FLAG_MODAL_TRAP` dialog intercepts all pointer hit-tests so background widgets can never be triggered through a modal.
  * `INV-U6`: An open `OE_UI_TYPE_DROPDOWN` popup (`ctx->active_dropdown`) intercepts all pointer hits, suppresses enclosing scroll handoff, emits `OE_UI_EV_VALUE_CHANGED` on selection, and always closes cleanly on tap outside.
  * `INV-U8`: `oe_ui_obj_delete()` clears every reference to the deleted node (`active_dropdown`, `active_keyboard`, any `kb_target`, capture/scroll/last-click) and fires `ctx->on_delete` so side tables are zeroed before slot reuse; `oe_ui_screen_load()` closes open dropdown/keyboard overlays; a full parent (`16` children) rejects allocation without leaking a slot; a widget deleted inside its own event callback ends input processing safely.
  * `INV-U9`: Frame-budgeted full repaint. Through `oe_ui_step_and_render()`, a full-screen invalidation paints `OE_UI_FULL_REPAINT_BANDS` (default 3) horizontal bands on consecutive frames. Each band repaints the background and every intersecting widget, never more than one band per frame, and the result is pixel-identical to a one-shot `oe_ui_render()`. Partial updates larger than one band's pixels (for example a moved list) are banded the same way over their bounding region, with band height scaled to its width. New dirt in rows the current cycle has not reached joins it; dirt in rows it has already painted waits in one pending region for the next cycle, so continuous invalidation never restarts from the top and every row is repainted within two cycles (fixed in v0.3.1: a full invalidation used to restart the bands every frame, starving the bottom rows). While a cycle runs, small updates (a spinner) join it the same way instead of being painted beside the band, which the flush would merge into one rect taller than a band (`T76`). Bands are cost-aware: a band shrinks (to at least 8 rows) until its pixels plus a surcharge for transformed images inside it, and for a visible modal's dimmed backdrop, fit one band's budget, so costly content is spread over more frames (`T81`, `T94`). `oe_ui_render()` and `oe_ui_render_complete()` stay one-shot for unbudgeted work such as transition prep and capture.
  * `INV-U7`: An open `OE_UI_TYPE_KEYBOARD` overlay (`ctx->active_keyboard`) traps all pointer hits, renders opaquely on top (skipping occluded background widget repaints), clears `OE_UI_STATE_FOCUSED` on `OK`, and emits `OE_UI_EV_VALUE_CHANGED`.

---

## SM-8: `oe_qmi8658` — 6-Axis IMU (Accelerometer + Gyroscope @ `0x6B`)
* **States**: `IMU_UNINIT`, `IMU_ABSENT`, `IMU_STANDBY`, `IMU_READY`.
* **Invariants**:
  * `INV-I1`: Every I²C transaction acquires `oe_i2c_lock()` and reads all 12 bytes (`0x35..0x40`, Accel + Gyro) in a single atomic burst (`< 350 µs` @ 400 kHz), applying the verified `-1.75C` X/Y screen-axis swap (`Screen +X = +raw_ay`, `Screen +Y = +raw_ax`).
  * `INV-I2`: If `WHO_AM_I != 0x05` or I²C fails at init, `oe_qmi8658_read()` transitions to `IMU_ABSENT` and returns deterministic fallback gravity `(0, 0, 1g)` with `present = false`.

---

## SM-9: `oe_power` — Battery Saver Profile & Inactivity Sleep FSM (`oe_power_fsm.h`)
* **States**: `OE_PWR_ST_ACTIVE`, `OE_PWR_ST_DIMMED`, `OE_PWR_ST_SLEEPING`.
* **Profiles**: `PERFORMANCE` (60 FPS, no auto-sleep), `BALANCED` (auto-dim/sleep + IMU gating), `SAVER` (30 FPS cap, dimmed OLED, fast sleep, IMU & Wi-Fi gating).
* **Invariants**:
  * `INV-P1`: Any touch, button edge, or serial activity transitions `DIMMED`/`SLEEPING` → `ACTIVE` immediately and restores display & IMU state.
  * `INV-P2`: `OE_PWR_PROFILE_PERFORMANCE` never auto-dims or sleeps.
  * `INV-P3`: While USB is plugged (`usb_plugged == true`), `SLEEPING` sleeps CO5300 + QMI8658 without invoking `esp_light_sleep_start()` so USB-Serial/JTAG stays connected; on battery, `esp_light_sleep_start()` drops standby draw to `~1.5–3 mA` with GPIO wake (`TP_INT` / `BOOT`).
  * `INV-P5`: The manual brightness override (`user_brightness`) lives inside `oe_pwr_fsm_t`, so `brightness_changed` fires once per actual change (never a `60 Hz` DCS `0x51` write storm) and is cleared by a profile change. A failed `esp_light_sleep_start()` is not treated as a GPIO wake, and `TP_INT` is restored to `NEGEDGE` after every light-sleep attempt.
  * `INV-P4`: On-demand IMU gating puts QMI8658 into standby (`CTRL7 = 0x00`, `< 15 µA`) on non-IMU demos when `profile != PERFORMANCE`.

---

## SM-10: `oe_lvgl_compat` — Subjects, Observers & Data Binding (`CONFIG_OE_LVGL_EXT_SUBJECTS`)
* **Subject states**: `CLEAN` → (`lv_subject_set_*` with a new value) → `PENDING` (queued in the 16-entry pending ring) → (frame boundary or `lv_subject_notify`) → `NOTIFYING` (observers walk the list) → `CLEAN`. `previous` is the value observers saw at the last delivery; it is captured on the first set after a delivery.
* **Observer states**: `FREE` → (`lv_subject_add_observer*` / `lv_*_bind_*`; callback runs once immediately) → `LIVE` → (`lv_observer_remove`, `lv_subject_deinit`, or deleting the target widget) → `FREE`, or `DEAD` when removed while a delivery is in progress, unlinked by the sweep after the outermost delivery.
* **Pool**: fixed `CONFIG_OE_LVGL_MAX_OBSERVERS` (default 48, 32 B each) allocated once in PSRAM; index-linked per-subject lists, notified in registration order. Internal DRAM: the async queue (256 B) and pending ring (64 B).
* **Frame order**: `oe_ui_step_and_render()` runs input → anims → `on_frame` (async drain, then up to 4 delivery passes) → render, so a slider drag or an anim that sets a subject reaches every bound widget and is drawn in the same frame.
* **Invariants**:
  * `INV-S1`: Setting a subject to its current value notifies nobody and dirties nothing. A value set and set back within one frame delivers nothing.
  * `INV-S2`: Deleting a bound widget removes all of its observers (the `on_delete` fan-out). A recycled pool slot inherits no binding.
  * `INV-S3`: Observers run only on the UI task, at the frame boundary (or inside `lv_subject_notify`). Other tasks use `lv_subject_set_*_async()`: a bounded lock-free MPSC queue (Vyukov, zero-initialised, never reset under producers) drained by `on_frame`. Returns `false` and counts a drop when full.
  * `INV-S4`: No observer chain re-enters itself. A subject being delivered is re-queued instead of recursing, an observer never runs inside its own callback, and two-way binders (slider, arc, dropdown, checked) write the subject through the `on_value_change` hook (user input only). The echo back to the widget finds it already at that value, so a slider → subject → slider loop never forms. A self-feeding observer is capped at 4 passes per frame and keeps the loop busy rather than stalling it.

## SM-11: `oe_lvgl_compat` — Animations & Timelines (`CONFIG_OE_LVGL_EXT_ANIM`)
* **Anim record states**: `FREE` → (`lv_anim_start`: copy of the descriptor, resolved path, bezier LUT) → `RUNNING` (owns one `oe_ui` anim slot) → (`completed_cb` after the last cycle, `lv_anim_delete`, restart on the same var + exec_cb, or deleting the target object) → `FREE`. A record is running only while its slot is active *and* still points back at it, so oe_ui can free slots (completion, replacement, target deletion) without notifying the extension.
* **Timeline states**: `PAUSED` (progress fixed; `set_progress` evaluates every child at `t = progress × playtime`) ⇄ `PLAYING` (one master anim drives progress toward 0 or `0xFFFF`, from wherever it is) → `PAUSED` at either end. `lv_anim_timeline_delete` pauses and frees it.
* **Storage**: records (`CONFIG_OE_UI_MAX_ANIMS`) and timelines (`CONFIG_OE_LVGL_TIMELINE_MAX` × `CONFIG_OE_LVGL_TIMELINE_MAX_ANIMS`) in one PSRAM block (46.6 KB with defaults) allocated on first use; 0 B internal DRAM.
* **Invariants**:
  * `INV-N1`: Finished, paused, deleted and replaced anims and timelines leave the context in `OE_DIRTY_CLEAN` once drawn (extends `INV-U4`); `completed_cb` runs once per anim, after its record is released (a callback may start a new anim), and never for deleted or replaced anims.
  * `INV-N2`: Deleting an animated object cancels its anims (no `completed_cb`) and removes it from every timeline, so a recycled pool slot is never driven.
  * `INV-N3`: Bezier paths are sampled once at start into a 65-point LUT spaced along the curve parameter (dense where the curve is steep); per frame a 6-step binary search and one multiply stay within 1/512 of the analytic curve, with no divide, float or iteration.

## SM-12: `oe_lvgl_compat` — Translations (`CONFIG_OE_LVGL_EXT_TRANSLATION`)
* **Module state**: the active language (`""` until the first `lv_translation_set_language`), up to `CONFIG_OE_LVGL_TRANSLATION_MAX_PACKS` registered packs (the app's `static const` arrays; each pack stores its active-language column, `-1` when absent) and a shared sorted tag index (`CONFIG_OE_LVGL_TRANSLATION_MAX_TAGS` × 2 B; tags beyond it are searched linearly).
* **Label states**: `UNTAGGED` → (`lv_label_set_translation_tag(label, tag)`: tag stored, text = `lv_tr(tag)`) → `TAGGED` → (`set_translation_tag(label, NULL)` or deleting the label) → `UNTAGGED`. Tagged labels are one bit per pool slot.
* **Language switch** (`lv_translation_set_language`, UI task only): store the name → recompute every pack's column → re-resolve each tagged label (`oe_ui_label_set_text` dirties only labels whose text changed) → switch each built-in keyboard whose layout mask contains the language → send `LV_EVENT_TRANSLATION_LANGUAGE_CHANGED` (param = language name) to every live object's matching callbacks. Nothing runs per frame; the next frame shows the new language.
* **Storage**: 1,020 B PSRAM `.bss` with defaults, 3 B internal DRAM.
* **Invariants**:
  * `INV-L1`: `lv_tr()` never returns `NULL`. An unknown tag, an unknown language or a `NULL` translation returns the tag; the first pack that contains the tag decides.
  * `INV-L2`: A language switch writes only tagged labels. Untagged widgets are untouched, and switching to the active language dirties nothing.
  * `INV-L3`: Deleting a tagged label clears its bit (the `on_delete` fan-out), so a recycled pool slot is never re-translated. Rebinding the context clears all tags but keeps packs and the language.

## SM-13: `oe_lvgl_compat` — Style Transitions (`CONFIG_OE_LVGL_EXT_STYLES` + `CONFIG_OE_LVGL_EXT_ANIM`)
* **Trigger**: the `on_state_change` hook (input, `oe_ui_set_enabled`, switch toggles, and since M5 `lv_obj_add_state` / `lv_obj_clear_state`) re-cascades the object's styles *with* transitions; `lv_obj_add_style` / `remove_style` / `refresh_style` re-cascade *without* them (running transitions stop at the new targets).
* **Slot states** (one per animating object + prop, `CONFIG_OE_LVGL_TRANSITION_MAX` slots, PSRAM): `FREE` → (state change moves a prop listed in the new state's transition: `from` = the value rendered right now, `to` = the cascaded target; the prop is written back to `from` and one `oe_ui` exec anim starts, Q8 progress, path from the transition) → `RUNNING` → (anim done | a later state change leaves the prop unlisted or already at its target | non-animated re-cascade | the object is deleted | context rebind) → `FREE`. A state change while `RUNNING` **retargets**: same slot and anim (oe_ui replace semantics on target + per-prop exec + slot), `from` = the current rendered value.
* **Props**: radius, bg colour (track colour on slider/bar/arc/switch, as `lv_obj_set_style_bg_color` routes it), bg opa, border width, border colour, text colour. Colours mix per channel in RGB888 and are quantised to RGB565 only when drawn.
* **Invariants**:
  * `INV-X1`: A state change never makes a listed prop jump: the first value written is the one that was rendered, both for a fresh start and for a retarget.
  * `INV-X2`: At most one running anim per (object, prop); every slot is released by completion, stop, delete or rebind, so no orphan `oe_ui` anim is left and the context settles to `OE_DIRTY_CLEAN` (extends `INV-U4`).
  * `INV-X3`: An unlisted prop, a transition with `time == 0`, or a full slot pool snaps to the cascaded value, exactly as without transitions.

## SM-14: `oe_ui` — Animated Screen Loads (`oe_ui_screen.cpp`, LVGL Pro parity M6)
* **States** (`ctx->scr_trans`): `IDLE` → (`oe_ui_screen_load_anim` / `lv_screen_load_anim`, `time` or `delay` > 0: `SCREEN_UNLOAD_START` to the old screen) → `DELAY` (old screen live, normal frames) → (delay over: `SCREEN_LOAD_START` to the new screen; front painted complete; `oe_ui_screen_load(new)`) → `PREP` (the new screen renders into the back surface, one budgeted band per frame, nothing pushed) → `RUN` (one `oe_co5300` composite per frame from the front and back surfaces, linear progress; fades interlace half the bands per frame) → (progress 1: the last composite is the whole new screen) → `IDLE` (`SCREEN_LOADED`, `SCREEN_UNLOADED`, `auto_del`, then a pending request starts; the step returns `DONE` and the driver swaps front/back or repaints the front).
* **Instant paths**: `time == 0 && delay == 0`, `ANIM_NONE`, or no back surface → all four events in LVGL order and an immediate `oe_ui_screen_load`.
* **Deletes**: deleting the incoming screen during `PREP`/`RUN` reloads the old one and returns to `IDLE`; deleting the old one just drops it (composites read surfaces); a deleted pending screen is forgotten.
* **Invariants**:
  * `INV-SL1`: While `PREP` or `RUN`, the driver consumes the frame: no input is processed (no press, click or capture), and no dirty-rect flush runs.
  * `INV-SL2`: At most one pending request (the newest wins). A request during a transition finishes the current one at the next frame (its events and `auto_del` included), then starts.
  * `INV-SL3`: Events always arrive in LVGL order (`UNLOAD_START` old → `LOAD_START` new → `LOADED` new → `UNLOADED` old), and `auto_del` runs after `UNLOADED`; when the step returns `DONE` the panel shows exactly the back surface.

## SM-15: `oe_i2c_bus` — BOOT / PWR Button Debounce (`oe_btn_fsm.h`)
* **States** (per button, with the wake ISRs enabled): `RELEASED` (only the press-direction edge interrupt is armed) → (press edge, ISR: latch a press, wake the loop, arm the release direction) → `PRESSED` (release-direction edges, bounces included, only record their time) → (task poll: pin reads released AND no edge for 30 ms: arm the press direction; if the pin is already down again, take it as a new press) → `RELEASED`.
* **Resync** (boot, light-sleep wake via `oe_btn_rearm_isr`): state from the pin level, nothing latched (the waking press is consumed by the wake).
* **Invariants**:
  * `INV-B1`: No decision is taken from a level read during contact bounce. The press is proven by its edge; the release by a quiet, stable level.
  * `INV-B2`: Exactly one report per press (press-direction bounces arrive while `PRESSED` and are ignored), none on release.
  * `INV-B3`: A press is never swallowed by a stale "down" state: `PRESSED` always ends once the pin has been up for 30 ms, and `oe_btn_settling()` makes the idle loop poll every 10 ms until it does.
* **Bug fixed (`R3`, found by hand on the board)**: the Round 2 ISR (`R2-P1-7`) read the pin level at the first edge after a 30 ms quiet window, and every bounce reset that window. A read mid-bounce either missed the press (level still up) or left the FSM "down" after a release (level still low), swallowing the next press, so BOOT felt unresponsive. Regression test `T87`.

## SM-16: `oe_ui` — Roller Motion (`oe_ui_picker.cpp`, LVGL Pro parity Phase 2 M4)
* **States** (`data.pk_state`; position `data.anim_val` in rows, speed `data.anim_vel` in rows/s, selection `data.value`): `IDLE` → (press: speed 0, catch a moving list) → held (`PRESSED`, then `DRAGGING` after a 10 px vertical move: the rows follow the finger, rubber band 0.35 past the ends unless infinite) → (release with speed: `FLING`, capped at 40 rows/s; tap without a drag: `SNAP` to the tapped row; release without speed: `SNAP` to the nearest row) → `FLING` (`exp(-3.2 t)` decay, damped further past the ends) → (speed < 2.5 rows/s) → `SNAP` (critically damped spring) → (within 0.004 rows and 0.05 rows/s: settle exactly on the row) → `IDLE`.
* **Programmatic** `oe_ui_picker_set_selected` / `lv_roller_set_selected`: sets `value` at once; animated sets `SNAP` (infinite: to the nearest copy of the row), others jump.
* **Invariants**:
  * `INV-R1`: At rest (`IDLE`, no finger) the position is exactly an integer row and `value` is that row (wrapped in infinite mode); `tick` returns `false` and invalidates nothing, so an idle roller costs 0 frames.
  * `INV-R2`: One `VALUE_CHANGED` per user gesture that changes the selection, sent when the list settles; programmatic sets and gestures ending on the same row send none.
  * `INV-R3`: While held, `tick` never moves the list (a pressed list stays caught); a vertical drag over a roller inside a scroll container is owned by the roller, not the scroll.

## SM-17: `oe_ui` — Tileview Motion & Swipe Composite (`oe_ui_tile.cpp`, LVGL Pro parity Phase 2 M6)
* **Motion** (`data.tv_state`; offset `data.anim_val` px along `tv_axis`, + toward the next column / row): `IDLE` → (pointer hand-off: a drag past 10 px along an axis the active tile can be left in; a scroll page inside keeps vertical drags) → `DRAG` (offset follows the finger; 0.35 rubber band where no tile is) → release → `SETTLE` (commit past half or on a > 350 px/s flick toward an existing tile; critically damped spring, k = 320) → (within 0.5 px and 30 px/s) → `IDLE` on the incoming or the same tile. A press inside a moving tileview catches it (`DRAG` from where it is, no click). Programmatic animated sets run `SETTLE` toward a neighbour tile; others jump.
* **Swipe composite** (`ctx->swipe.phase`, only with a back surface and the tileview on the active screen): `NONE` → (drag hand-off or animated set) → `SYNC` (normal frames until the front has no pending bands or dirt) → `PREP` (the incoming tile is laid out at rest and painted into the back surface over the visible rect, one band per frame; a direction change restarts it for the other neighbour) → `RUN` (one composite stream per frame from front and back at the current offset) → (motion ends) → `DONE` (last composite at the final offset; the front is invalidated over the rect if the tile changed, plus any deferred dirt) → `NONE`. A screen load, a deleted tileview or a changed back surface cancels it (snap to the current tile, repaint the rect).
* **Invariants**:
  * `INV-T1`: While a swipe composite is active, nothing inside its rect is painted into the front surface or flushed (dirt there is deferred), so the panel only ever shows the composite or the final front; dirt outside the rect is painted and flushed normally.
  * `INV-T2`: The front surface is complete (no pending bands, no dirt) before the composite first reads it, and the PREP layout round trip leaves the layout and the dirt tracker exactly as before.
  * `INV-T3`: One `VALUE_CHANGED` per user gesture that changes the tile, sent when it settles; programmatic sets and gestures that end on the same tile send none. At rest the offset is exactly 0 and the tileview costs 0 frames.

---

## Regression Test Matrix (`tests/test_state_machines.cpp`)

Run locally with `./tests/run_tests.sh` (compiles and executes the real state-machine logic with deterministic mocks on macOS/Linux in `< 1 s`):

| Test ID | Target SM | Bug Verified |
| :---: | :--- | :--- |
| `T01` | `oe_wifi` | Concurrent manual scan + roam disconnect cannot spawn two scans (`INV-W1`) |
| `T02` | `oe_wifi` | `enter_sleep` vs concurrent `GOT_IP` cannot reach `CONNECTED && SLEEPING` (`INV-W2`) |
| `T03` | `oe_wifi` | Failed `esp_wifi_start()` during wake rolls back to `STOPPED_SLEEP` with retry timer (`INV-W3`) |
| `T04` | `oe_wifi` | Duplicate `STA_START` ignores second `connect()` + exponential backoff caps at 60s (`INV-W4`, `INV-W5`) |
| `T05` | `oe_co5300` | `spi_device_queue_trans()` error mid-burst drains only queued chunks and never deadlocks (`INV-D2`) |
| `T06` | `oe_co5300` | `push_rect` / `push_circle_full` while `SLEEPING` sends 0 SPI transactions (`INV-D1`) |
| `T07` | `oe_co5300` | Even-boundary alignment + `+6` X-gap + idempotent double-init (`INV-D3`, `INV-D4`) |
| `T08` | `oe_cst9217` | Release emits final velocity once, then zeroes stored velocity on subsequent idle frames (`INV-T1`) |
| `T09` | `oe_cst9217` | Transient I²C mutex contention holds `PRESSED` cleanly without splitting swipe (`INV-T2`) |
| `T10` | `oe_cst9217` | 5 consecutive I²C NACKs trigger hardware `TP_RST` recovery & release stuck touch (`INV-T3`) |
| `T11` | `oe_es8311` | Failed ES8311 I²C unmute aborts playback and keeps `PA_CTRL == LOW` (`INV-A1`, `INV-A2`) |
| `T12` | `oe_es8311` | Mid-stream I²S write error still runs `silence → mute → PA LOW` teardown (`INV-A3`) |
| `T13` | `oe_gfx` | Transitive dirty-rect merge eliminates overlapping duplicates (`A`, `B`, bridge `C` → single merged rect) (`INV-G2`) |
| `T14` | `oe_gfx` | Clean surface flushes 0 bytes; tall surface rejects direct `gfx_flush` safely (`INV-G1`, `INV-G4`) |
| `T15` | `oe_ui` | Flex layout engine (`FLEX_COL`/`FLEX_ROW`, padding, gap, alignment) computes exact non-overlapping bounds |
| `T16` | `oe_ui` | Pointer capture clears `PRESSED` on drag-off & never leaves stuck buttons (`INV-U1`) |
| `T17` | `oe_ui` | Drag-to-scroll handoff (`> 10 px`) cancels child `PRESSED` and suppresses stray `CLICKED` (`INV-U2`) |
| `T18` | `oe_ui` | Long-press (`>= 550 ms`) fires once and suppresses `CLICKED`; short tap fires `CLICKED` (`INV-U3`) |
| `T19` | `oe_ui` | Switch spring animation converges cleanly to `OE_DIRTY_CLEAN` (0-frame idle) (`INV-U4`) |
| `T20` | `oe_ui` | Visible modal overlay traps all background hits while keeping modal child buttons clickable (`INV-U5`) |
| `T21` | `oe_ui` | Dropdown popup opens, traps background hits, updates selection + fires `VALUE_CHANGED`, and closes (`INV-U6`) |
| `T22` | `oe_ui` | Text input tap opens QWERTY keyboard, types/deletes chars, `OK` commits & clears focus (`INV-U7`) |
| `T23` | `oe_ui` | Global & per-widget 4×4 Bayer dither resolution + 0-dirty idle preservation |
| `T24` | `oe_ui` | Global default font selection invalidates cleanly & settles to 0-dirty idle |
| `T25` | `oe_lvgl` | Drop-in LVGL `lv_btn_create` + child `lv_label_create` + `lv_obj_center` + `LV_EVENT_CLICKED` |
| `T26` | `oe_lvgl` | Drop-in LVGL `lv_dropdown` + `lv_checkbox` + `lv_textarea` + global Bayer dither |
| `T27` | `oe_shader` | Fixed-point `sin`/`cos`/`dist`/`atan2`/radial LUT intrinsics accuracy |
| `T28` | `oe_shader` | Inigo Quilez cosine palette RGB565-BE 32-bit pair packing |
| `T29` | `oe_power` | Battery Saver FSM `ACTIVE → DIMMED → SLEEPING → ACTIVE` + `PERFORMANCE` guard (`INV-P1/P2`) |
| `T30` | `oe_power` | USB light-sleep safety guard (`INV-P3`) + on-demand QMI8658 IMU standby gating (`INV-P4`) |
| `T31` | `oe_lvgl_ext` | Multi-part CSS style sheet cascade (`lv_style_t`, part/state selectors, add/remove/refresh) |
| `T32` | `oe_lvgl_ext` | Grid layout (`LV_LAYOUT_GRID`, fixed + `LV_GRID_FR(x)` tracks, spans, alignment) |
| `T33` | `oe_lvgl_ext` | Multiple simultaneous event callbacks per widget + selective `lv_obj_remove_event_cb` |
| `T34` | `oe_lvgl_ext` | Canvas draw primitives, 24-bit BMP RGB565-BE decoder, and compact SVG path rasterizer |
| `T35` | `oe_simd` | ESP32-S3 PIE 128-bit fill / zero / aligned memcpy boundary guards on odd/unaligned spans |
| `T36` | `oe_gfx` | Zero-`sqrtf` first-order annular SDF accuracy bound (`< 0.12 px` across AA band) |
| `T37` | `oe_bidi` | UTF-8 multi-byte append / pop-back / codepoint count with partial-append overflow guard |
| `T38` | `oe_bidi` | UAX #9 RTL visual reordering (pure Hebrew, RTL + digits, LTR + embedded RTL, mirrored brackets) |
| `T39` | `oe_bidi` | Arabic contextual shaping (initial/medial/final forms + Lam-Alef ligature) |
| `T40` | `oe_ui` | 5-language keyboard switching (`EN/HE/AR/ES/RU`), UTF-8 typing/`DEL`, custom layout hook |
| `T41` | `oe_ui` | Text direction resolution (`AUTO` follows content, explicit `LTR`/`RTL` override) |
| `T42` | `oe_power` | Manual brightness override changes once, no per-frame rewrite storm (`INV-P5`, Code Review P0-1) |
| `T43` | `oe_cst9217` | Stationary held finger (`NO_PACKET`) stays `PRESSED` past debounce; release frame ends it (`INV-T5`, P1-3) |
| `T44` | `oe_ui` | Deleting kb target / active keyboard and switching screens clears overlay pointers (`INV-U8`, P0-7) |
| `T45` | `oe_ui` | Full-parent allocation guard (no zombie slot) + self-delete inside `PRESSED` callback (`INV-U8`, P1-8) |
| `T46` | `oe_lvgl` | `lv_obj_del` zeroes pool-index side tables; recycled slot inherits no callbacks (P1-2) |
| `T47` | `oe_lvgl_ext` | BMP decoder rejects `INT32_MIN` height, 32-bit-wrapping dimensions, and truncated pixel data (P0-6) |
| `T87` | `oe_btn` | SM-15 debounce FSM: presses with bounce report exactly once whatever the pin reads mid-bounce, release needs 30 ms of quiet with the pin up, bounces never re-press, quick double presses, `esp_timer` wraparound, resync never reports (`INV-B1`..`INV-B3`) |
| `T48` | `oe_ui` render | Scroll viewport clips checkbox checkmark, dropdown chevron, arc and roller digits (P1-1) |
| `T49` | `oe_ui` render | `max == min` slider / arc / bar render exactly like fraction 0, never `NaN` (P1-8) |
| `T50` | `oe_ui` render | Card / canvas image blit is pixel-exact (P1-9) |
| `T51` | `oe_gfx` | Flush rejected by the panel keeps the dirty state for retry (`INV-G1`, P1-6) |
| `T52` | `oe_ui` | Type-specific setters are no-ops on other widget types (union safety, P2-1) |
| `T54` | `oe_ui` render | Banded full repaint: exactly N frames, ≤ 1 band of rows per frame, pixel-identical to one-shot render; `render_complete` finishes immediately (`INV-U9`) |
| `T53` | `oe_ui` + `lvgl` | Phase 1 M1: Q15 easing paths, delay/repeat/playback exec anims, replace + delete safety, `on_frame` once per frame, `lv_timer_handler` busy vs `LV_NO_TIMER_READY` idle with 0 panel pushes (`INV-U4`) |
| `T55` | `lvgl` subjects | Set/get/previous for int, float, pointer, color and string (truncation); type-mismatched setters ignored; same value dirties and notifies nothing (`INV-S1`) |
| `T56` | `lvgl` subjects | 50 sets in a frame → 1 delivery with the final value; set-and-restore → 0; `lv_subject_notify` immediate; slider drag reaches subject, arc, bar and label in the same frame with no echo (`INV-S4`); self-feeding observer capped per frame |
| `T57` | `lvgl` subjects | Deleting a bound label frees its observers and the recycled slot inherits none (`INV-S2`); 5,000 async sets from a second thread land on the last accepted value with observers only on the UI thread (`INV-S3`; clean under ASan/UBSan and TSan) |
| `T58` | `lvgl` subjects | `bind_flag_if_eq` hides, `bind_state_if_lt` disables, and only those rects redraw (no full repaint); unchanged value redraws nothing; `bind_checked` both directions |
| `T59` | `lvgl` anim | All 7 `lv_anim_path_*` endpoints and monotonicity; `lv_anim_start` delay + ease-out timing, `completed_cb` once; playback with its own duration and delay; restart on the same var + exec_cb replaces |
| `T60` | `lvgl` anim | Bezier LUT within 1/512 of the analytic curve for 6 curves incl. near-vertical and back/overshoot easings; lands exactly on the end value; plain (non-object) var (`INV-N3`) |
| `T61` | `lvgl` anim | Timeline offsets and playtime, `set_progress` scrubbing, forward play, reverse from the end, pause freezes progress, settles to 0-frame idle (`INV-N1`) |
| `T62` | `lvgl` anim | Deleting an object mid-animation cancels its anim without `completed_cb` and drops it from the timeline; recycled slots are never animated (`INV-N2`) |
| `T63` | `lvgl` transition | Pressed-state transition starts from the rendered value, unlisted prop snaps, colour mid-flight in RGB888, release mid-flight retargets with no jump and reuses the slots, settles on the default style with 0 slots and 0-frame idle, deleting the target mid-flight frees its slots (`INV-X1`..`INV-X3`) |
| `T64` | `oe_ui` gradient | Endpoints and monotonicity for vertical, horizontal, linear (incl. PAD outside the vector and constant perpendiculars), radial (symmetric, Euclidean) and conical (clockwise, seam, PAD gap → nearer end); `REPEAT` period and `REFLECT` mirror; rounded corners, 1 px border and clip rect; card and screen paint through the same engine; `bg_grad_color` props follow `bg_color`; `LV_PCT` sizes; radial / conical screen backdrops repaint in 4 / 5 bands, identical to a one-shot render |
| `T65` | `oe_ui` gradient | Bayer-dithered shallow ramps (vertical, horizontal, radial) never stay flat for more than 6 px (vs > 20 / > 10 px undithered) and 4-row cells never step back; endpoints exact |
| `T69` | `oe_ui` screen load | Through `lv_timer_handler`: `UNLOAD_START` at the call, old screen live during the delay, `LOAD_START` after it, prep in exactly `OE_UI_FULL_REPAINT_BANDS` frames with no push, a tap during the slide ignored, one composite per frame, `LOADED` → `UNLOADED` → `auto_del`, surfaces swapped and the panel equal to the new screen, then 0-frame idle and input back; instant load event order; a second request finishes the first then starts; deleting the incoming screen falls back; fades alternate even/odd bands and end with a full push (`INV-SL1`..`SL3`) |
| `T70` | `oe_ui` + `oe_co5300` composite | All 14 directions show the old screen at t = 0 and the new one at t = 1; MOVE_LEFT at 50% is the exact column split; OVER_TOP 25%, OUT_RIGHT 75% and MOVE_BOTTOM seams pixel-exact; a 50% black/white crossfade is mid grey |
| `T71` | `oe_ui` render | Moving a 20-row list 6 px per frame: no frame paints more than one band's pixels, every row is repainted during continuous scrolling, the drained result equals a one-shot render; repeated `invalidate_all` also reaches the bottom rows, and `render_complete` drains the pending region (`INV-U9`) |
| `T72` | `oe_ui` render | Value-only redraws: slider, arc and bar value changes (small steps, full-range jumps, arc sweeps across cardinal angles, the bar's < 4 px cut-off) dirty only the changed strip / swept arc + centre number + start cap, never the whole widget, and stay pixel-identical to a full render |
| `T73` | `oe_ui` render | Spinner: segment periodic and stretching to `arc_deg`, tail moving forward; each animated frame repaints only the arc spans the tail and head swept (< half its box, pixel-identical to a full render); a hidden spinner costs 0 frames |
| `T74` | `lvgl` render | LED: exact colour at the centre, glow between core and edge blended into the parent background, none at `LV_LED_BRIGHT_MIN`; `on`/`off`/`toggle` follow LVGL; a brightness change dirties only the LED |
| `T75` | `lvgl` render | Line: LVGL 8 `lv_point_t` and 9 `lv_point_precise_t` arrays; content-sized box; thick strokes drawn past the box and erased when the line moves; `y_invert` |
| `T76` | `oe_ui` render | Small updates (a spinner) during a banded repaint join the band cycle: no frame exceeds one band's pixels, and the result settles pixel-identical to a one-shot render (`INV-U9`) |
| `T77` | `lvgl` render | M1 LVGL fidelity: `line_rounded = false` ends flat at the end points; `arc_rounded` per part (track, indicator) on the arc start; LED glow blends a gradient backdrop toward the LED colour; a spinner scrolled out of its scroll viewport costs 0 frames |
| `T78` | `lvgl` render | Image converter formats: LVGL 8 and 9 C arrays (compiled as C) decode to the right pixels for TRUE_COLOR_ALPHA, chroma key, I1, A8, RGB565, ARGB8888, RGB565A8, L8 vs v8 chroma (format 6, by magic); truncated and compressed data rejected; path sources ignored |
| `T79` | `lvgl` render | `lv_image` / `lv_img`: content size, v9 centring vs v8 tiling + wrapping offset, exact 90° rotation, 2× zoom overflow erased on shrink, STRETCH, recolour, opacity, A8 in the recolour colour; any widget resized in place repaints its new area |
| `T80` | `lvgl` render | `lv_imagebutton`: left / tiled mid / right fill the width, per-state sources with LVGL fallback, `LV_OBJ_FLAG_CHECKABLE` click toggles CHECKED with VALUE_CHANGED |
| `T81` | `oe_ui` render | Cost-aware bands: a full repaint over a bilinear-rotated image takes more frames than a plain one and converges pixel-identical (`INV-U9`) |
| `T82` | `oe_ui` / `lvgl` | Round 2: anim re-entrancy slot generation guard, `early_apply=false`, and timeline self-deletion safety (`R2-P0-1`, `R2-P2-17`) |
| `T83` | `oe_lvgl_compat` | Round 2: subject `flush_pending()` in-flight deinit/free, `obs_add` self-removal, truncated string INV-S1 dedup (`R2-P0-2`, `R2-P1-10`, `R2-P1-14`, `R2-P2-19`) |
| `T84` | `oe_ui` render | Round 2: image safety (`0×0` header, `""` empty src, extreme scale `1` / `65535`, premultiplied `img_opa` RGB attenuation) (`R2-P0-3`, `R2-P0-4`, `R2-P1-13`, `R2-P2-16`) |
| `T85` | `oe_ui` screen | Round 2: direct `oe_ui_screen_load()` cancels active `scr_trans` and clears `OE_UI_STATE_PRESSED` on outgoing widget (`R2-P1-11`, `R2-P2-18`) |
| `T86` | `fluid_sim` | Round 2: `fluid_sim.h` step + narrow right-edge `render_band()` (`x0=464`) under ASan/UBSan (`R2-P2-20`) |
| `T88` | `lvgl` render | `lv_scale`: round inner major ticks at rotation + k * range / n (incl. 12 o'clock for the mid value), labels, a section recolouring its tick; linear bottom min-left / max-right with ticks below; vertical left min at the bottom; partial == full render |
| `T89` | `lvgl` render | `lv_scale` needles: line needle from the centre at the value's angle, length clamped to the radius; image needle rotated in 0.1-degree units with its pivot on the centre |
| `T90` | `lvgl` render | `lv_meter` (LVGL 8): arc band and needle value changes repaint only part of the meter and match a full render; tick colour range; section owner lookup and the LVGL 9.0 `lv_scale_section_set_range` |
| `T91` | `lvgl` render | `lv_roller`: 3-row content size and width from the longest option, selected text and band in their `LV_PART_SELECTED` colours, select by string, over-64-option lists truncated and reported, infinite wrap-around row above option 0, partial == full render |
| `T92` | `oe_ui` | SM-16: drag 2 rows + slow release settles exactly on row 2 with one event, inside a scroll container that does not scroll; a hard fling clamps at the last option; a tap selects that row; a caught fling stays put while held and snaps on release; programmatic sets are silent (`INV-R1`–`INV-R3`) |
| `T93` | `lvgl` subjects | `lv_roller_bind_value`: subject → roller at bind and on change, user pick → subject |
| `T94` | `lvgl` render | `lv_list`: full-width rows, left-aligned button text, scrolling, clicks, get / set text. `lv_msgbox` (LVGL 9): modal over the screen, text wrapped to the box, header first and footer last, sized and centred, background taps trapped, footer buttons belong to the app, close button deletes it, `close_async` deletes on the next frame; LVGL 8 one-call form: VALUE_CHANGED on the msgbox with the active button. A visible modal makes a full repaint take more, smaller bands (`INV-U9`); partial == full render |
| `T95` | `lvgl` render | `lv_menu`: sections fit their rows; load-page events push pages and the back button pops them; one page visible; the header title follows; one VALUE_CHANGED per page change; the back click reaches the menu with the button as target; root back button mode; a deleted page in the history is skipped; partial == full render |
| `T96` | `oe_ui` render | SM-17 tileview. Plain mode: tiles follow the finger, commit past half, disallowed directions are not taken, 0.35 rubber band where no tile is, a flick commits, vertical moves, silent programmatic sets (animated and instant), a press catches a moving tileview (no click), a tap on a tile's button clicks it while a drag from it swipes; partial == full. Composite mode (back surface, 300 px tileview): the layout stays put, each frame is a composite stream, the panel shows the current tile shifted and the incoming one while the front is unchanged, a label outside updates on the panel mid-swipe while dirt inside is deferred, the flick commits, and the panel and front equal a full render afterwards (also after a cancelled swipe) (`INV-T1`–`INV-T3`) |
| `T97` | `lvgl` render | `lv_tabview`: bar on top over the content, the first tab marked; a bar button and a page swipe each change tab with one VALUE_CHANGED and the bar follows; `set_active` is silent; a vertical drag scrolls the page while a horizontal one changes tab; partial == full; bottom bar and rename; the LVGL 8 `create(parent, pos, size)` form |
| `T98` | `lvgl` render | `lv_buttonmatrix`: rows and width units, VALUE_CHANGED on press with the id as event param, sliding presses the next button, CLICK_TRIG fires once on release, one-checked radio behaviour, checked buttons in the accent, disabled buttons send nothing, hidden ones have no rect, a press repaints only its button, partial == full, LVGL 8 names and control bits |
| `T99` | `lvgl` render | `lv_spinbox`: sign, digits and decimal point, range clamp, cursor position = step, increment / decrement send VALUE_CHANGED and `set_value` does not, `step_prev` / `step_next` stop at the ends, rollover on and off, a tap moves the cursor to that digit, width follows the digits, partial == full |
| `T100` | `lvgl` render | `lv_table`: setting cells grows the table, the table sizes to its columns and rows, text is copied and survives 200 updates (arena compaction), a merged cell's text spans both columns, a tap selects a cell (VALUE_CHANGED; `get_selected_cell` with 32- and 16-bit pointers), a press repaints only its cell, partial == full, LVGL 8 names, shrinking drops rows |
| `T101` | demo engine | dot-cube BURST SPHERE (`oe_demos/demos/dot_burst.h`): over the whole 12 s loop with the board's pool size no record is dropped, each strip holds exactly the stable (depth bucket, record order) sequence of its records, frames staged for the core-1 pipeline equal one-shot frames, and the CO5300's x-clipped circle bands give the same pixels as full-width bands |
| `T102` | `oe-xml` render | The C oe-studio generates from `examples/oe_xml/watch/watch.xml`, compiled as C and driven through `lv_timer_handler` with front / back surfaces: `fmt()` / `.` / ternary bindings at their initial values and after `lv_subject_set_int`; linked slider, bar, checkbox and roller both ways; the intro timeline ends at y 70 / value 40; a part instance's button runs an animated `go:`; the page without `keep` is deleted after leaving it (pool back to the home-only count) and its handles cleared; `back()` follows the history and recreates the page bound to current state; `lang:` switches tagged labels; idle reports nothing to do; the front surface equals a full render |
| `T103` | `oe-xml` native | The same watch app generated for the native target (`examples/oe_xml/watch/gen_native`), linked against `oe_ui` and `oe_gfx` only and driven through `watch_frame`: a set updates its bound widgets before it returns, setters clamp, linked slider / bar / checkbox / roller both ways; `*_async` sets call the wake hook and land on the next frame; idle frames are not busy and push nothing, and setting a var to its value repaints nothing; the part root keeps its look cascade after its tap handler is attached (pressed look on the button and its label, base look after release); navigation with history, a page without `keep` deleted with its binding slots, pages recreated many times still bind; `set_language` switches tagged labels and ignores unknown names; the front surface equals a full render |
| `T104` | `oe-xml` native | The native fitness app (`examples/oe_xml/fitness/gen_native`), no shim: its context has no compose ops; `hr` updates its label and pushes a chart point; a colour var drives an inline look and a bound border inside a pressed-look cascade (the pressed look keeps the bound border); a button in a part's slot sets it; the menu shows its root page without a back button, a linked switch writes its var; `show:` opens the modal box, its OK button runs `set:` and `close:` from its own handler (deleted, pool back down), button text resolves the language when shown, a page change closes the box and clears its handle; a page link opens the zones page with the back button, translated and bound table cells follow the language and the var, the back button returns; idle; partial == full render |
| `T105` | `oe_ui` compose | `oe_ui_compose` without ops (the native path): a tab tap reports one `VALUE_CHANGED` on the tabview and marks the tab, `set_active` is silent, deleting the tabview releases its state; a menu page link opens its page, page changes report `VALUE_CHANGED`, a back tap reports `CLICKED` on the menu with the button as target and `back_is_root` follows the history, deleting the menu releases it; message box footer events report with the active button, the close button deletes the box and its state; a core delete listener runs once per object, children first, and adding it twice is a no-op |
| `T66` | `lvgl` translation | Lookup per language; `NULL` translation, unknown tag and unknown language fall back to the tag; first pack wins; 60-tag sorted index; `deinit` (`INV-L1`) |
| `T67` | `lvgl` translation | EN → HE → AR → RU: only tagged labels change and redraw (partial, one frame, then idle); HE/AR right-align under `LV_TEXT_ALIGN_AUTO` (pixel check); event + param once per switch; same language redraws nothing; `he-IL` switches the keyboard, a language outside its mask doesn't (`INV-L2`) |
| `T68` | `lvgl` translation | Deleting a tagged label clears its bit and the recycled slot keeps its own text; `NULL` tag untags; a pack added later resolves already-tagged labels (`INV-L3`) |

---

## Verification Record

### 1. Host State-Machine & Render Regression Suite (`./tests/run_tests.sh`)
Compiled directly against production FSM headers and `oe_ui`, `oe_lvgl_compat` (+ all 7 opt-in extensions), `oe_shader_math`, `oe_power_fsm`, and `oe_gfx_simd` with `clang++ -std=c++20 -O2 -Wall -Wextra -Werror` (and clean under `OE_SANITIZE=1 ./tests/run_tests.sh` → ASan + UBSan):
```text
=== oe State Machine Regression Suite (T01..T47, T87, T101) ===
[PASS] T01..T24 (oe_wifi, oe_co5300, oe_cst9217, oe_es8311, oe_gfx, oe_ui)
[PASS] T25..T26 (oe_lvgl_compat drop-in LVGL v8/v9 shim)
[PASS] T27..T28 (oe_shader fixed-point math & cosine palettes)
[PASS] T29..T30 (oe_power Battery Saver FSM, USB guard & IMU gating)
[PASS] T31..T34 (oe_lvgl_compat extensions: CSS styles, Grid, Multi-CB, Canvas/BMP/SVG)
[PASS] T35..T36 (oe_simd 128-bit fill/zero/memcpy + zero-sqrtf annular SDF accuracy)
[PASS] T37..T41 (oe_bidi UTF-8/RTL/Arabic shaping + multi-language RTL keyboard)
[PASS] T42..T47 (Code Review regressions: power, touch, oe_ui lifecycle, lvgl side tables, BMP)
[PASS] T87 (SM-15 button debounce)
[PASS] T101 (dot-cube BURST SPHERE engine: strip sort, pipeline, band clipping)
=== Summary: 49 PASSED, 0 FAILED ===
=== oe Host Render Suite (T48..T86, T88..T100, T102) ===
[PASS] T48..T52 (real oe_gfx / oe_ui render code on a host surface + stub panel)
[PASS] T53 (Phase 1 M1 anim engine, frame hook, lv_timer_handler)
[PASS] T54 (frame-budgeted banded full repaint)
[PASS] T55..T58 (Phase 1 M2 subjects, coalescing, two-way binding, async sets, binders)
[PASS] T59..T62 (Phase 1 M3 lv_anim paths, bezier LUT, timelines, delete safety)
[PASS] T63..T65 (Phase 1 M5 style transitions, gradient geometry + extend + banding, Bayer dither)
[PASS] T66..T68 (Phase 1 M4 translation lookup, language switch + RTL, tagged-label delete)
[PASS] T69..T70 (Phase 1 M6 screen-load FSM through lv_timer_handler, composites for every direction)
[PASS] T71 (large partial updates banded, no band starvation)
[PASS] T72 (value-only slider / arc / bar redraws)
[PASS] T73..T75 (Phase 2 M1 spinner, LED, line)
[PASS] T76 (small updates during a banded repaint)
[PASS] T77 (M1 LVGL fidelity: caps, glow, off-view spinner)
[PASS] T78..T80 (Phase 2 M2 image formats, lv_image / lv_img, lv_imagebutton)
[PASS] T81 (cost-aware bands)
[PASS] T82..T86 (Round 2 review regressions)
[PASS] T88..T90 (Phase 2 M3 lv_scale, needles, lv_meter)
[PASS] T91..T93 (Phase 2 M4 lv_roller, SM-16 motion, binding)
[PASS] T94..T95 (Phase 2 M5 lv_list, lv_msgbox, lv_menu)
[PASS] T96..T97 (Phase 2 M6 tileview SM-17 + swipe composite, lv_tabview)
[PASS] T98..T100 (Phase 2 M7 lv_buttonmatrix, lv_spinbox, lv_table)
[PASS] T102 (Phase 3 M2 oe-studio generated C: bindings, motion, navigation, page lifetime)
=== Summary: 53 PASSED, 0 FAILED ===
=== oe Host Native App Suite (T103..T105) ===
[PASS] T103 (oe-studio native target: direct bindings, async sets, look cascades, navigation, translations, 0-frame idle)
[PASS] T104 (native fitness app: menu, message box, translated cells, colour looks, part slot, chart)
[PASS] T105 (oe_ui_compose on the native path: part handlers, owner reports with targets, state released on delete)
=== Summary: 3 PASSED, 0 FAILED ===
```
The native suite links no `oe_lvgl_compat` source: it proves the native output needs only `oe_ui`.
`T57` also runs clean under ThreadSanitizer (`-fsanitize=thread`, built by hand; not part of `run_tests.sh`).

### 2. ESP-IDF `esp32s3` Firmware Build (`idf.py build`, `v0.1.0` baseline snapshot — Waveshare ESP32-S3-Touch-AMOLED-1.75C)
*For `v0.3.x+` build footprints (including multi-language Unicode fonts, Phase 1/2 widgets, and the 20-demo showcase), see [`CHANGELOG.md`](../CHANGELOG.md), [`docs/LVGL_PORTING.md`](LVGL_PORTING.md), and [`bench/README.md`](../bench/README.md).*
* **Measured Board**: **Waveshare ESP32-S3-Touch-AMOLED-1.75C** (`waveshare_esp32s3_touch_amoled_175`, ESP32-S3R8 @ 240 MHz, 466×466 round CO5300 @ 80 MHz QSPI; baseline in [`boards/waveshare_esp32s3_touch_amoled_175/baseline.json`](../boards/waveshare_esp32s3_touch_amoled_175/baseline.json)).
* **Toolchain**: ESP-IDF `v5.5.6`, `xtensa-esp32s3-elf-g++ 14.2.0`, `CONFIG_COMPILER_OPTIMIZATION_PERF=y` (`-O2`), `CONFIG_PM_ENABLE=y` (`240↔80 MHz` DFS)
* **Result**: `oe_optimi.bin` = `0xfeee0` bytes (`1,044,192` bytes; `74%` free in `0x3e0000` app partition; total 10-lib `oe_*` SDK = `100.14 KB` Flash and `3.08 KB` static DRAM with `0 B` internal DRAM for `oe_ui` & `oe_gfx`). Live 17-demo silicon sweep: **`1,743 / 1,743` frames `< 16.00 ms` (`0` slow)**.

---

## SM-17: `oe_board` — Multi-Board Bring-Up & Capability FSM (`oe_board_fsm.h`)

* **States**: `OE_BOARD_ST_UNINIT` → `BUS_UP` → `RAILS_UP` → `VARIANT_LATCHED` → `DRIVERS_UP` / `DEGRADED` → `READY` (or `FAILED`).
* **Invariants**:
  * `INV-BD1`: No peripheral driver or variant probe may run before `RAILS_UP`.
  * `INV-BD2`: Board variant is latched once in `VARIANT_LATCHED` and is immutable thereafter.
  * `INV-BD3`: `oe_board_init()` is idempotent once `READY`.
  * `INV-BD4`: Missing optional hardware clears its capability bit in `caps` and degrades cleanly (`DEGRADED` → `READY`).
  * `INV-BD5`: Missing required hardware transitions to `FAILED` with a named error (`OE_BOARD_ERR_DRIVER_REQ`).
* **Regression Tests**: `T119` (SM-17 lifecycle & `INV-BD1..INV-BD5`), `T120` (generated `oe_board_config.h` cross-check, `oe_gfx_geom.h` identity, `oe_imu_apply_mount`, `oe_touch_map_rotation`), `T131`–`T138` (SM-18 partition-label `!= "nvs"` & zeroize invariants, SM-9 `DIMMED` IMU gate & AXP2101 WDT `11b`, QMI8658 `TAP_STATUS (0x59)` & CST9217 slot-1 survivor, ES7210 block-0 VAD & 10k `isqrt64` fuzz, universal button release-bounce fuzz, Wi-Fi `WAKE_BEGIN` preemption & 5k `INV-W2` fuzz, BLE `tx_congested` self-heal & 5k hostile-packet fuzz, and 32-bit paired SWAR crossfade bit-exactness; **138 total host ASan+UBSan tests**).

