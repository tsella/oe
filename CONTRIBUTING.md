# Contributing to `oe`

Thanks for helping. `oe` (`optimi_embedded`) is a multi-board bare-metal ESP-IDF graphics, UI, driver, and OE-Studio SDK with a strict performance contract. Boards are declared in [`boards/<id>/board.yaml`](docs/BOARD_ARCHITECTURE.md) (with `waveshare_esp32s3_touch_amoled_175` as the default reference board). Its rules are stricter than most projects', so please read this page before opening a pull request.

By contributing you agree that your work is released under the project's [MIT License](LICENSE).

---

## 1. Before You Start

* **Open an issue first** for anything bigger than a small fix (a new driver, widget, demo, or public API change). It saves you rework if the design needs to change.
* **Read the guide for the area you touch.** [`AGENTS.md`](AGENTS.md) holds the hardware rules, [`boards/README.md`](boards/README.md) indexes per-board requirement cookbooks (`boards/<id>/COOKBOOK.md`: BLE, Wi-Fi+BLE coex, DRAM/PSRAM, battery, audio, storage, security), and [`docs/DEVELOPING.md`](docs/DEVELOPING.md) holds the performance laws, state-machine discipline and verification workflow for SDK changes. [`docs/STATE_MACHINES.md`](docs/STATE_MACHINES.md) is required reading before changing any stateful driver.
* **One concern per pull request.** A bug fix, a feature, and a refactor are three PRs.

## 2. Development Setup

| Tool | Version | Used for |
| :--- | :--- | :--- |
| ESP-IDF | v5.5+ / v6.1 | Firmware build (`idf.py`) |
| clang / clang++ | 14+ (C++20) | C++ host regression suites & OE-Studio preview |
| Node.js | ≥ 20 | OE-Studio CLI, compiler, web IDE & `npm test` (zero npm deps) |
| Board (optional but recommended) | Any board in `boards/` (reference: `waveshare_esp32s3_touch_amoled_175`) | Frame-time and hardware verification |

```bash
git clone https://github.com/tsella/oe.git
cd oe
./tests/run_tests.sh                       # C++ host suites (< 5 s)
(cd oe_studio && npm test)                 # OE-Studio compiler/API/MCP/golden suites (< 4 s)
source ~/esp/esp-idf/export.sh
idf.py -DOE_BOARD=waveshare_esp32s3_touch_amoled_175 build
```

## 3. Branches & Commits

* Branch from the latest `main` and name the branch `<type>/<short-topic>`, for example `fix/boot-button-debounce`, `feat/lv-subjects`, `docs/power-guide`.
* Commit subject: imperative mood, **72 characters or fewer**, no trailing period (`Fix BOOT button reporting a second press on release`).
* Commit body: explain **why** and what changed; include measured numbers for performance work (`UI kit 29.6 ms -> 11.9 ms worst frame`).
* Do not push `WIP`, `fixup!` or `squash!` commits to a PR branch you mark ready for review. Rebase them away first.
* Never commit `build/`, `sdkconfig`, credentials, Wi-Fi passwords, or binary blobs. Configuration defaults belong in `sdkconfig.defaults` or a component `Kconfig`.

## 4. Engineering Rules (Non-Negotiable)

These come from [`docs/DEVELOPING.md`](docs/DEVELOPING.md) and [`AGENTS.md`](AGENTS.md). A pull request that breaks one is not merged.

1. **Frame law:** every rendered and pushed frame finishes strictly within the target board's `perf.frame_budget_us` in `boards/<id>/board.yaml` (e.g., **< 16.00 ms** on 60 FPS panels). Any `[SLOW_FRAME]` your change introduces must be fixed, not ignored.
2. **Zero-frame idle law:** when nothing moves, there are 0 rasterized pixels, 0 DMA copies, 0 display bus transactions and 0 touch I²C polls.
3. **No third-party UI stacks or vendor BSPs:** no LVGL, `Arduino_GFX`, vendor BSPs, or `esp_lcd` panel drivers. `oe_lvgl_compat` is a clean-room API shim, not a copy of LVGL source.
4. **Pixel loops:** no integer `/` or `%` and no PSRAM read-modify-write on solid or opaque pixels. Push only merged, panel-aligned dirty rectangles.
5. **Multi-board & hardware rules:** never hard-code board pins, panel dimensions, or variant GPIOs in shared components — read them from `oe_board_config.h` / `oe_hal` (`docs/BOARD_ARCHITECTURE.md`). Respect panel offset/alignment, PMIC rail safety, shared I²C locking (`oe_i2c_lock()`), and codec clock-before-I²C (see `AGENTS.md` §3 and the target board's `boards/<id>/COOKBOOK.md`).
6. **State machines:** every stateful driver uses one explicit `enum` state with a transition helper, never a set of loose booleans. ISR and task boundaries use atomics or a mutex, and every error path leaves the machine recoverable.
7. **Memory:** prefer PSRAM for cold or large data. New internal-DRAM `.bss` must be justified in the PR.
8. **Warnings are errors** in host builds (`-Wall -Wextra -Werror`), and new firmware code must not add compiler warnings.

## 5. Tests & Verification

Every pull request must pass the following locally **before** you request review. CI runs the same checks.

```bash
./tests/run_tests.sh                    # C++ host suites, 100 % pass
OE_SANITIZE=1 ./tests/run_tests.sh      # ASan + UBSan
(cd oe_studio && npm test)              # OE-Studio suites, 100 % pass
idf.py -DOE_BOARD=waveshare_esp32s3_touch_amoled_175 build
```

In addition:

* **Behavior changes need a regression test.** Add it to `tests/test_state_machines.cpp` (FSM and logic) or `tests/test_render.cpp` (pixels) with the next free `Txx` id, or to `oe_studio/test/` (`Sxx`) for studio/compiler changes. Check that the test fails without your fix.
* **State changes need docs.** If a state, invariant, or bug status changes, update [`docs/STATE_MACHINES.md`](docs/STATE_MACHINES.md), including the test matrix.
* **Render, display, touch, or power changes need hardware numbers.** Flash a target board and run the serial benchmark (`b` in `idf.py monitor`). Paste the summary into the PR, which must show `slow=0` for every affected demo. State the exact `OE_BOARD` id and hardware variant you tested (e.g., `waveshare_esp32s3_touch_amoled_175`, `-1.75C`).
* **Adding a new board?** Follow [`docs/BOARD_ARCHITECTURE.md`](docs/BOARD_ARCHITECTURE.md) and [`boards/TEMPLATE.md`](boards/TEMPLATE.md) (`board.yaml` validated against `boards/board.schema.json`, `board.cpp`, `sdkconfig.board`, `partitions.csv`, `baseline.json`, and `COOKBOOK.md`).
* **No board?** Say so in the PR. A maintainer will run the hardware pass before merging.

## 6. Documentation & Changelog

* Add a line under `## [Unreleased]` in [`CHANGELOG.md`](CHANGELOG.md) (`Added` / `Changed` / `Fixed` / `Removed`) for every user-visible change. CI enforces this for code changes. Pure docs, CI, or test-only PRs can carry the `skip-changelog` label.
* Update the relevant guide in `docs/` (including the target board's `boards/<id>/COOKBOOK.md` — see [`boards/README.md`](boards/README.md)) whenever you change a public API, a Kconfig option, or discover a new hardware, DRAM, power, or radio constraint.
* Public headers document every new function: what it does, which task or ISR context may call it, and its ownership rules.

## 7. Submitting a Pull Request

1. Push your branch and open a PR against `main`. The [PR template](.github/pull_request_template.md) loads automatically; fill in every section.
2. Title: same rules as a commit subject (imperative, ≤ 72 characters).
3. Description: **Summary** (what and why), **Testing** (commands run, test ids added, hardware results), and the **Checklist**.
4. Keep the PR as a draft until all checks pass locally.
5. CI must be green: host tests, sanitizers, firmware build, and PR policy checks.
6. **Every PR needs an approving review from the code owner (@tsella) before it can merge.** Address review comments with new commits, and reply to each thread. Don't force-push while a review is in progress unless asked.
7. PRs are merged with **squash merge** by a maintainer, using the PR title as the commit subject.

### What CI Checks on Every PR

| Check | Fails when |
| :--- | :--- |
| Host regression suite | Any host test fails, or any warning appears with `-Werror` |
| Host suite under ASan + UBSan | Any memory error or undefined behavior |
| OE-Studio test suite | Any compiler, API, MCP, or golden check test fails |
| ESP-IDF firmware build | Any CI board target fails to build |
| PR policy: commits | A commit subject is longer than 72 characters, or a `WIP` / `fixup!` / `squash!` commit remains |
| PR policy: diff hygiene | Whitespace errors, conflict markers, committed `build/` or `sdkconfig`, or files over 1 MB |
| PR policy: dependencies | LVGL, `Arduino_GFX`, or a vendor BSP is added as a dependency |
| PR policy: changelog | Code changed without a `CHANGELOG.md` entry (unless labeled `skip-changelog`) |
| PR policy: description | The PR description's `Summary` or `Testing` section is empty |

## 8. Reporting Bugs & Security Issues

* **Bugs:** open an issue with the `OE_BOARD` id & hardware variant, ESP-IDF version, commit hash, steps to reproduce, and the serial log (including any `[SLOW_FRAME]` or panic backtrace).
* **Security issues** (for example in `oe_wifi`): don't open a public issue. Use GitHub's private vulnerability reporting on this repository, or contact the maintainer directly.
