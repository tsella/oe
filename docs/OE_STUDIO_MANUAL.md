# `oe-studio` User Manual

> **Visual IDE, Live Simulator, Automated UI Tester, C Code Generator, and MCP Server for `ws-optimi` Embedded Displays.**

`oe-studio` lets **Designers**, **Product Managers**, **Firmware Developers**, and **AI Agents (via MCP)** author, simulate, localize, test, and compile embedded UIs for round and rectangular ESP32-S3 displays—with **zero XML parser on the target device** and pixel-exact host previews powered by the same C renderer that runs on hardware.

---

## Table of Contents

1. [Quick Start](#1-quick-start)
2. [Tour of the Web IDE](#2-tour-of-the-web-ide)
3. [Using `oe-studio` via MCP & CLI](#3-using-oe-studio-via-mcp--cli)
4. [Goal-Driven Reference ("How Do I…?")](#4-goal-driven-reference-how-do-i)
   - [Start a new project & configure board/target](#goal-1-start-a-new-project--configure-the-board-and-target)
   - [Design a circular layout that respects the AMOLED safe area](#goal-2-design-a-circular-layout-that-respects-the-amoled-safe-area)
   - [Build a design system (tokens, looks & reusable components)](#goal-3-build-a-design-system-tokens-looks--reusable-components)
   - [Connect state variables, expressions & multi-page navigation](#goal-4-connect-state-variables-expressions--multi-page-navigation)
   - [Prototype & click through your app without flashing hardware](#goal-5-prototype--click-through-your-app-without-flashing-hardware)
   - [Design and scrub `<motion>` animations](#goal-6-design-and-scrub-motion-animations)
   - [Localize strings & verify RTL (Hebrew/Arabic) layouts](#goal-7-localize-strings--verify-rtl-hebrewarabic-layouts)
   - [Import PNG icons and artwork](#goal-8-import-png-icons-and-artwork)
   - [Write and run automated UI & visual regression checks](#goal-9-write-and-run-automated-ui--visual-regression-checks)
   - [Inspect generated C, monitor object-pool budgets & ship to firmware](#goal-10-inspect-generated-c-monitor-object-pool-budgets--ship-to-firmware)
   - [Co-edit live with an AI agent & manage versions safely](#goal-11-co-edit-live-with-an-ai-agent--manage-versions-safely)
   - [Troubleshoot common display & dialect gotchas](#goal-12-troubleshoot-common-display--dialect-gotchas)
5. [Keyboard Shortcuts](#5-keyboard-shortcuts)
6. [Included Demo Library (Complexity Ladder)](#6-included-demo-library-complexity-ladder)

---

## 1. Quick Start

**Requirements:** Node.js ≥ 20 (zero external npm dependencies) and a host C/C++ compiler (`clang` / `clang++` or `gcc` / `g++`) for pixel-exact previews.

### Launch the Web IDE
```bash
node tools/oe_studio/bin/oe-studio.js serve examples/oe_xml
```
`oe-studio` prints a tokenized local URL:
```text
oe-studio: workspace /path/to/examples/oe_xml
  open http://127.0.0.1:4466/?token=<per-run-token>
  (agents: oe-studio mcp /path/to/examples/oe_xml)
```
Open the URL in any modern browser. The access token is stored in `sessionStorage` and stripped from the address bar automatically. Use `--port 0` if port `4466` is already in use.

### Connect an MCP Agent (Live Co-Editing)
Register `oe-studio mcp` in your MCP client (e.g., `.mcp.json`):
```json
{
  "mcpServers": {
    "oe-studio": {
      "command": "node",
      "args": ["tools/oe_studio/bin/oe-studio.js", "mcp", "examples/oe_xml"]
    }
  }
}
```
When `oe-studio serve` is running on the same workspace, `oe-studio mcp` automatically discovers `.oe-studio/server.json` and routes every tool call through the live server—so every edit an agent makes streams into your browser in real time over Server-Sent Events (SSE). When `serve` is not running, the MCP server operates directly on the workspace files with the same revision and version-safety guarantees.

---

## 2. Tour of the Web IDE

The Web IDE uses a four-zone Figma-style layout that adapts to **Dark Studio** and **Light Lab** themes (toggle in the top-right header; defaults to your OS color scheme).

### A. Top Header Bar
- **Project Picker & `New`**: Switch between any `<oe-project>` XML file in the workspace (up to 3 directories deep) or create a new project from a clean starter template.
- **Board**: Choose a target board preset (e.g., Waveshare ESP32-S3-Touch-AMOLED-1.75 `466×466 round`, rectangular boards, or custom `W×H round|rect`).
- **Grid**: Toggle snap-to-grid (`4`–`20 px`). Grid overlays on the canvas and scales arrow-key nudging.
- **Language**: Switch the active preview language for projects with `<strings>`.
- **Undo / Redo**: 100-step undo/redo history. Returning to the last saved state automatically clears the `unsaved` badge.
- **Status (`vN · rev M`)**: Shows saved version, in-memory revision, and unsaved status.
- **Theme (`Dark`/`Light`)**, **`Save`** (creates a versioned snapshot in `.oe-history/`), and **`Export C`** (writes `<name>_gen.h`, `<name>_gen.c`, and `<name>_events.c` stubs).

### B. Left Rail — Structure & Design System
- **Layers**: Live hierarchical tree of the active page (`page` → containers → widgets → `<on>` / `<series>` / `<use>`). Supports `Click` selection, `Shift+Click` multi-selection, and double-sync with the canvas.
- **Widgets**: Searchable catalog (`Filter widgets…`) of all `oe` widgets. Clicking inserts a widget (with sensible starter children for structured widgets like `<chart>`, `<menu>`, `<table>`, `<buttonmatrix>`) into the selected container or active page.
- **Tokens** *(Design System)*:
  - **Design Tokens (`<value>`)**: Edit color tokens with inline color pickers or update numeric/string tokens directly.
  - **Looks (`<look>`)**: Inspect shared styles with live usage badges (`5×`) and property chips; click to select and edit.
  - **Components (`<part-def>`)**: Browse reusable parts with flavor chips, `<hole/>` slot indicators, and one-click **Insert** to place a `<use part="…"/>` onto the current page.
- **Assets**: Upload PNG files (`≤ 2 MB`, up to `2×` panel dimensions) into `assets/<name>.png` and drag thumbnails directly onto the canvas to place `<image>` widgets.

### C. Center Stage — Canvas Viewport
- **Viewport Bar**:
  - **Page Pills**: Switch pages cleanly without crowding the header.
  - **`Edit` / `Play` Toggle**: Switch between visual layout editing and live click-through prototyping.
  - **Target Badge**: Displays `NATIVE` (`oe_ui`) or `LVGL` (`oe_lvgl_compat`).
  - **`Safe area`**: Overlays an 82% dashed circular guide ring on round panels so edge elements aren't clipped by the curved bezel.
  - **`Split (<LANG>)`**: Appears on multilingual projects; renders the primary language and secondary/RTL language (e.g., `EN` and `HE · RTL`) side by side.
  - **Zoom (`50%` `75%` `100%` `125%` `150%` `Fit`)**: Scales the bezel cleanly without overlapping the footer.
- **Direct Manipulation (`Edit` Mode)**:
  - Click to select; `Shift+Click` to multi-select.
  - Drag to move with 4 px redline **Smart Guides** snapping to canvas center and sibling edges/centers.
  - Drag any of the **8 resize handles** (`nw, n, ne, e, se, s, sw, w`) on a selected widget to resize live.
- **Canvas Footer & Pool Budget Meter**: Displays active page, object count, simulated variable count, and a color-coded **Object Pool Meter** (`used/256`, green `< 65%`, amber `65–85%`, red `> 85%`).

### D. Right Rail — Inspector & State Simulator
- **Selection Inspector**:
  - **Quick Align Bar**: One-click `L / C / R` and `T / M / B` alignment (works on single selections and multi-selections).
  - **Node Actions**: `Select parent` and `Delete` (or batch delete for multi-selection).
  - **Attribute Editor**: Inline `<input type="color">` swatches for hex colors, crisp `$tok` / `expr` pills for token/expression bindings, dropdowns for enums, and `name=value` quick-add with schema autocomplete.
- **State Simulator**: Lists every `<state-var>` (`int` sliders, `bool` checkboxes, `color` pickers, `string` inputs). Adjusting values previews the live screen with `set.<var>=<val>` overrides **without modifying your XML**, and highlights active overrides.

### E. Bottom Drawer — Engineering, Motion, i18n & QA
- **Flow**: Real rendered thumbnails of every page connected by `go:` navigation arrows. Drag from one page card to another to wire a `<on tap="go:…">` transition automatically.
- **Source**: Direct XML editor with live validation (preserves formatting verbatim while typing).
- **Code**: Read-only live preview of generated `<name>_gen.h` and `<name>_gen.c` with file switcher, observer/page stats, and one-click **Copy**.
- **Strings**: Inline editable localization matrix (`String ID` × every declared language). Click any cell to edit translations immediately.
- **Motion**: Visual timeline of every `<motion>` and its `<step>` tracks (`delay`, `ms`, `target.prop`, `ease`) with Play/Pause and range scrubbing (`0..totalMs`) via `/api/preview?ms=…`.
- **History**: Version log with unified diffs against the working copy and one-click **Restore**.
- **Problems**: All errors and warnings with `line:col`; click any row to jump to and select the offending element.
- **Checks**: Run `tests/*.check.xml` scenarios (**Run Checks**) or refresh visual goldens (**Update Goldens**) with pass/fail summary pills and expandable step details.

---

## 3. Using `oe-studio` via MCP & CLI

### Complete MCP Tool Catalog (25 Tools)

| Category | MCP Tools | Purpose |
| :--- | :--- | :--- |
| **Discovery & Schema** | `list_projects`, `get_project`, `inspect_tree`, `dialect_reference`, `schema`, `boards` | Explore workspace, read compact design-system/page outlines, query widget attributes & board specs |
| **Authoring** | `create_project`, `edit`, `set_text`, `add_image`, `undo`, `redo`, `delete_project` | Create projects, apply atomic structured ops (`set`/`add`/`replace`/`remove`/`move`), upload PNGs, undo/redo |
| **Preview & Prototyping** | `preview` (supports `page`, `lang`, `set`, `ms`), `interact` (`x`/`y` tap or `action`) | Render pixel-exact PNGs + XML `line:col` bounding rects, scrub `<motion>` frames, simulate taps & flows |
| **Validation & QA** | `validate`, `list_tests`, `write_test`, `run_tests` | Lint XML with smart attribute hints, author `tests/*.check.xml` scenarios, run assertions & golden diffs |
| **Versioning & Codegen** | `save`, `history`, `diff`, `restore`, `export_code`, `generate` | Versioned saves, unified diffs, in-memory C inspection, and writing C/H + event stubs to `gen/` |

### CLI Commands
```bash
oe-studio serve [<workspace>] [--port <n>]              # Start Web IDE + HTTP API + live MCP bridge
oe-studio mcp [<workspace>]                             # Run MCP server on stdio
oe-studio validate <project.xml> [--json]               # Validate XML with compiler-style diagnostics
oe-studio preview <project.xml> [--page p] [--lang l] [--ms t] [--set k=v]... --out out.png [--rects out.json] [--watch]
oe-studio generate <project.xml> [--out dir] [--target native|lvgl]
oe-studio test <file.check.xml>... | --all <dir> [--update] [--target native|lvgl]
oe-studio compare <a.png> <b.png> [--tolerance pct] [--threshold 0-255] [--diff out.png]
oe-studio schema [--markdown | --update-doc docs/OE_XML.md]
```

---

## 4. Goal-Driven Reference ("How Do I…?")

### Goal 1: Start a new project & configure the board and target
- **Web IDE**:
  1. Click **`New`** in the top bar and enter a workspace-relative path (e.g. `my_app/my_app.xml`).
  2. Pick your hardware in the **Board** selector (e.g., Waveshare 1.75 `466×466 round`).
  3. To compile directly to `oe_ui` without the LVGL shim (saving ~45–77% flash and ~99% PSRAM; see [`OE_NATIVE_TARGET.md`](OE_NATIVE_TARGET.md)), set `target="native"` on `<oe-project>` in the **Source** tab.
- **MCP**:
  1. Call `boards` to inspect supported panels.
  2. Call `create_project({ path: "my_app/my_app.xml", name: "my_app" })`.
  3. Call `edit` to set `target="native"` on root `""` and board attributes on `<panel>`.

### Goal 2: Design a circular layout that respects the AMOLED safe area
- **Web IDE**:
  1. Toggle **`Safe area`** in the Canvas Viewport bar to reveal the 82% circular safe ring.
  2. Use **Quick Align** (`C` / `M`) in the Inspector and drag widgets while watching the redline **Smart Guides** snap to canvas center (`233, 233`) and sibling edges.
  3. Keep top headers below `y ≈ 42`, bottom buttons above `y ≈ 390`, and wide rows inside `w ≤ 290` near the vertical center.
  4. Check the **Problems** tab—the analyzer automatically warns when widgets clip the round bezel corners.
- **MCP**:
  1. Call `validate` to catch `safe-area` warnings.
  2. Call `preview({ path, page })` and inspect the returned PNG and `rects` bounding boxes.

### Goal 3: Build a design system (tokens, looks & reusable components)
- **Web IDE**:
  1. Open the **Tokens** tab in the left rail.
  2. Edit any `<value>` color token with its inline swatch—every widget referencing `$token` updates across all pages immediately.
  3. Click a `<look>` card to inspect/edit shared styles, or check its `N×` usage badge to see how widely it's applied.
  4. Under **Components**, click **`Insert`** on any `<part-def>` to place a `<use part="…"/>` instance onto the current page (with support for `<input>`, `<flavor>`, and `<hole/>` child slots).
- **MCP**:
  1. Call `inspect_tree({ path })` to see all `tokens`, `looks`, and `parts` with usage counts and XML paths.
  2. Use `edit` to add `<value>`, `<look>`, or `<part-def>` under `<theme>` / root, or `{ op: "set", node: "<token path>", attr: "v", value: "#FF6B4A" }` to re-theme globally.

### Goal 4: Connect state variables, expressions & multi-page navigation
- **Web IDE**:
  1. Declare `<state-var name="temp" type="int" v="22" min="16" max="30"/>` in `<theme>`.
  2. Bind widgets two-way with `link="temp"` (on `arc`, `slider`, `switch`, `dropdown`, `roller`, `spinbox`, `checkbox`) or one-way with `{expr}` on text, colors, sizes, `show-if`, `checked-if`, or `disabled-if` (e.g., `bg="{brewing ? #EF4444 : #D99B52}"`).
  3. Wire page transitions visually in the **Flow** drawer by dragging from one page thumbnail to another—this adds `<on tap="go:target move-left 300"/>` automatically.
- **MCP**:
  1. Call `schema({ widget: "arc" })` or `dialect_reference()` to confirm attributes and action syntax (`toggle:`, `inc:`, `dec:`, `set:`, `go:`, `back`, `lang:`, `show:`, `close:`, `play:`).
  2. Use `edit` to add `<state-var>` and `<on tap="…"/>` elements, then `validate` to type-check all expressions.

### Goal 5: Prototype & click through your app without flashing hardware
- **Web IDE**:
  1. Switch the viewport toggle from **`Edit`** to **`Play`**.
  2. Click buttons, switches, or navigation pills directly on the round bezel—the studio runs your `<on tap>` actions, updates simulated state vars, transitions pages, and shows a toast of triggered actions (e.g., `Triggered: toggle:brewing ; play:brew_pulse`).
  3. Combine with the right-hand **State Simulator** to test edge states (e.g., `soc = 12` to verify a `LOW BATTERY` warning appears) without touching your XML.
- **MCP**:
  1. Call `interact({ path, page: "brew", x: 233, y: 294 })` (or pass `action: "toggle:brewing"`) to tap coordinates or fire actions and receive the updated PNG + state.
  2. Call `preview({ path, page: "drive", set: { soc: 12, speed: 95 } })` to verify edge-case states visually.

### Goal 6: Design and scrub `<motion>` animations
- **Web IDE**:
  1. Open the **Motion** tab in the bottom drawer to see every `<motion>` and its `<step>` timeline bars (`delay`, `ms`, `ease`).
  2. Drag the **timeline scrubber** (`0..totalMs`) or click **Play** to watch the real renderer step through the animation frame by frame on the canvas.
- **MCP**:
  1. Define `<motion name="intro"><step target="title" prop="y" from="20" to="70" ms="320" ease="overshoot"/></motion>` via `edit`.
  2. Call `preview({ path, page, ms: 160 })` to inspect mid-animation frames, and `preview({ path, page, ms: 500 })` to inspect the settled frame.

### Goal 7: Localize strings & verify RTL (Hebrew/Arabic) layouts
- **Web IDE**:
  1. Add `<strings langs="en he"><s id="title" en="Settings" he="הגדרות"/></strings>` and reference `@title` on labels, buttons, table cells, or message boxes.
  2. Open the **Strings** tab in the bottom drawer to view and edit all translations in a keyboard-scrollable matrix.
  3. Click **`Split (HE)`** in the Canvas Viewport bar to compare **EN** and **HE · RTL** side by side on two round bezels at once—catching truncation or RTL alignment issues immediately.
- **MCP**:
  1. Call `inspect_tree({ path })` to inspect `strings.langs` and `strings.rows`.
  2. Call `preview({ path, page, lang: "he" })` to verify the RTL render.

### Goal 8: Import PNG icons and artwork
- **Web IDE**:
  1. Open the **Assets** tab in the left rail and click **Add PNG…** (or drop a PNG file).
  2. Drag the resulting thumbnail onto the canvas—an `<image src="name"/>` is placed at the drop point and snapped to the grid.
  3. Opaque PNGs automatically compile to byte-swapped `RGB565` (zero runtime swap); transparent PNGs compile to `RGB565A8`.
- **MCP**:
  1. Call `add_image({ path, name: "wifi_icon", data: "<base64-png>" })`.
  2. Place it with `edit` (`<image src="wifi_icon" x="center" y="80"/>`).

### Goal 9: Write and run automated UI & visual regression checks
- **Web IDE**:
  1. Open the **Checks** tab in the bottom drawer and click **Run Checks** to execute all `tests/*.check.xml` scenarios against your live working copy.
  2. Review pass/fail pills and expandable step details (including exact `line:col` and actual vs. expected values).
  3. After intentional visual changes, click **Update Goldens** to refresh baseline snapshot PNGs.
- **MCP / CLI**:
  1. Author a check via `write_test({ path, name: "smoke", xml: "<oe-check …>…</oe-check>" })` and inspect existing checks with `list_tests({ path })`.
  2. Execute with `run_tests({ path })` (or `run_tests({ path, update: true })` to refresh goldens).
  3. In CI, run `oe-studio test --all examples/oe_xml`.

### Goal 10: Inspect generated C, monitor object-pool budgets & ship to firmware
- **Web IDE**:
  1. Watch the **Pool Budget Meter** in the canvas footer (`used/256`, color-coded green/amber/red) to ensure complex pages stay comfortably within the fixed widget pool.
  2. Open the **Code** tab in the bottom drawer to inspect `<name>_gen.h` and `<name>_gen.c` live (with observer/page stats and one-click **Copy**).
  3. Click **`Export C`** in the header to write `<name>_gen.h`, `<name>_gen.c`, and `<name>_events.c` stubs into `<projectDir>/gen/`.
- **MCP / CLI**:
  1. Call `export_code({ path })` to inspect generated C without touching disk.
  2. Call `generate({ path })` (or `oe-studio generate <file> --target native`) to emit files for ESP-IDF compilation.
  3. Include `<name>_gen.h` in your firmware, call `<name>_init()` (or `<name>_init(&ctx)` for native target), and drive `<name>_frame(dt_ms)` in your render loop.

### Goal 11: Co-edit live with an AI agent & manage versions safely
- **Web IDE + MCP together**:
  1. Start `oe-studio serve <workspace>` and open the browser URL.
  2. Connect your MCP agent to the same `<workspace>`. Every `edit`, `set_text`, `add_image`, or `save` call from the agent updates your browser immediately via SSE.
  3. Optimistic concurrency (`rev` on working copy, `baseVersion` on `save`) prevents silent overwrites (`409 Conflict` if stale).
  4. Use the **History** tab (or MCP `history` / `diff` / `restore`) to compare any saved version against the working copy and roll back safely.

### Goal 12: Troubleshoot common display & dialect gotchas

| Symptom | Cause | Fix |
| :--- | :--- | :--- |
| `<arc>` shows only the knob dot, no ring track | `bg-end` is smaller than `bg-start` (e.g. `135` → `45`) | Use unwrapped angles with `bg-end > bg-start` (e.g., `bg-start="135" bg-end="405"` for a 270° gauge) |
| Label overlaps a number in the center of an `<arc>` | `oe_ui` arcs render their numeric value at the arc center | Position subtitle/status labels above or below the arc center (`y < center - 30` or `y > center + 24`) |
| Warning: `the 48 px font only draws +,-./0123456789:;` | `44` and `48` px fonts are digit-only to save flash | Put digits in `font="48"` and units (`°C`, `km/h`) in a separate label using `font="14"`–`"28"` |
| Special glyph (`·`, `°`) renders blank or tiny | Built-in bitmap font lacks that Unicode glyph | Use clean ASCII separators (`/`, `-`) or verify in `preview` |
| `unknown-attr` error while authoring | Typo or unsupported attribute on that widget | Read the inline `(valid: …)` hint in the diagnostic or call `schema({ widget })` |
| Pool meter turns red / widgets missing on screen | Exceeded 256-object static pool (`CONFIG_OE_UI_MAX_WIDGETS`) | Remove `keep="true"` on secondary pages so they are created on demand and freed when left |

---

## 5. Keyboard Shortcuts

| Shortcut | Action |
| :--- | :--- |
| `Arrow` keys | Nudge selected widget(s) by `1 px` (or `1×` grid step when Grid is on) |
| `Shift + Arrow` | Nudge by `10 px` (or `2×` grid step) |
| `Shift + Click` | Multi-select widgets on the canvas or in the Layers tree |
| `Delete` / `Backspace` | Delete selected widget(s) |
| `Cmd/Ctrl + Z` | Undo |
| `Cmd/Ctrl + Shift + Z` | Redo |
| `Cmd/Ctrl + S` | Save a new version |
| `ArrowLeft` / `ArrowRight` / `Home` / `End` | Navigate tabs inside any tab strip |
| `Escape` | Close modal dialogs (`closedby="any"`) |

---

## 6. Included Demo Library (Complexity Ladder)

Explore all 5 demos in `examples/oe_xml/` (plus the original `watch` and `fitness` examples) directly in `oe-studio serve examples/oe_xml`:
1. **`pomodoro/pomodoro.xml`** — Minimalist single-page focus timer (`arc`, tokens, looks, state vars).
2. **`thermostat/thermostat.xml`** — 2-page HVAC dial (`arc`, `dropdown`, `switch`, conditional colors, `<motion>`).
3. **`audio_deck/audio_deck.xml`** — 3-page Hi-Fi DAC & EQ (`<part-def>` with `<hole/>` & `<flavor>`, `slider`, `bar`, `buttonmatrix`).
4. **`ev_cockpit/ev_cockpit.xml`** — 3-page bilingual EN/HE EV cluster (`<strings>`, RTL, 14-pt `<chart>`, `<table>`, `<msgbox>`).
5. **`espresso_pro/espresso_pro.xml`** — 4-page espresso controller (`<part-def>`, `<chart>`, `roller`, `spinbox`, nested `<menu>`, `<msgbox>`, `<motion>`, plus `tests/smoke.check.xml`).

For the complete XML grammar and attribute tables, see [`docs/OE_XML.md`](OE_XML.md). For the low-level HTTP API and JSON-RPC wire format, see [`docs/OE_STUDIO.md`](OE_STUDIO.md).
