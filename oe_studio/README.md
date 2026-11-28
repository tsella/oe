# 🎨 OE-Studio — Visual Embedded UI Studio, Native C Compiler & MCP Server

> **Design, prototype, localize, reflow across hardware form factors, test against pixel goldens, and flash directly to ESP32 — all from one zero-dependency local web studio.**

**OE-Studio** (`oe_studio/`) is the visual authoring environment and XML-to-C toolchain for **`optimi_embedded`**. It requires **Node ≥ 20** and **zero npm packages** — no Electron bloat, no cloud lock-in, no commercial license fees, and no `node_modules` tree.

```bash
# Start OE-Studio in 1 second — opens a local browser IDE backed by the real C++ renderer
node oe_studio/bin/oe-studio.js serve examples/oe_xml
```

---

## Why Teams Love OE-Studio

Embedded UI work usually breaks down at the handoff between **Product**, **Design**, and **Firmware**: designers work in Figma, product managers review static slides, and firmware engineers spend weeks manually translating layouts into C — only to discover on hardware that Hebrew text clips, a round bezel slices a button, or LVGL ran out of DRAM.

**OE-Studio eliminates that gap completely by making one versioned, human-readable `oe` XML file the single source of truth — rendered by the exact C++ engine that runs on silicon.**

---

### 👩‍💻 For Embedded & Firmware Developers

* **Ultra-Lean Native `oe_ui` C Export (Default) + One-Click LVGL 9 C**:
  * Generates clean, deterministic, `-Werror`-clean C99/C11 (`<name>_gen.c/.h` + once-only `<name>_events.c` stubs).
  * **Native `oe_ui` target** compiles directly to `oe_ui` with **zero LVGL shim**: measured on ESP32-S3 (`watch.xml`), native export saves **-23.98 KB Flash (-77.1%)**, **-802 B DRAM (-74.1%)**, and **-51.6 KB PSRAM (-100%)** compared to the LVGL target while rendering **pixel-identical** screens.
  * Need to integrate into an existing LVGL 9 codebase? Flip the toolbar toggle from **Native** to **LVGL** and export standard LVGL 9 C instantly.
* **Direct Browser-to-Board USB Flashing**:
  * Click **Flash** in the top bar to scan connected `/dev/cu.usbmodem*` / `/dev/ttyACM*` boards, stage a standalone ESP-IDF app, build, and flash your UI straight to hardware with live streaming build logs.
* **Zero-Drift Architecture & Strict Validation**:
  * Real-time diagnostics catch undefined tokens, bad expressions (`{expr}` Pratt parser + type checker), digit-only font misuse (`44`/`48` px), child-pool overflow, round-bezel safe-area violations, and `studio-version` compatibility warnings — pointing straight to exact `line:col`.
* **Developer Identity, Action Stack & XML Revision Tracking**:
  * Click **⚙ Settings** (auto-prompted on first launch) to set your **Developer Identity** (`Name` + `Email`, with one-click `git config` import).
  * Every save stamps `studio-version`, `author`, `updated-by`, and `updated-at` onto `<oe-project>`, records versioned snapshots in `.oe-history/` with unified diffs, and tracks every XML project's revision status across the workspace.
  * Step freely up and down the live **Action Stack** (`POST /api/jump`) to compare states without losing redo history.
* **Automated Visual Regression Testing (`oe-studio test`)**:
  * Write declarative `.check.xml` scripts that tap, hold, drag, switch languages, assert state variables, and compare rendered frames against **golden PNGs** in CI.
* **First-Class AI Agent Co-Design (MCP Server + HTTP API)**:
  * Run `oe-studio mcp <workspace>` to expose structured read/edit/preview/interact/test/export tools over stdio JSON-RPC. When `oe-studio serve` is running, agent edits stream live into your open browser tab over SSE.

---

### 🎨 For UI / UX Designers

* **True Pixel-Exact Canvas — Not a Browser Approximation**:
  * Every drag, resize, color tweak, and font change renders through the **actual `oe_ui` C++ rasterizer** (exact 4-bit AA fonts, exact 4×4 Bayer dithering, exact round-bezel clipping). What you see in OE-Studio is bit-for-bit what ships on the display.
* **Design System Built Right In**:
  * **Design Tokens (`<value>`)**: Edit color tokens with an **inline R/G/B slider picker** and live swatch preview, or add new color/int/string tokens with `+ Add`.
  * **Looks (`<look>`)**: Compose reusable styles with part/state selectors (`pressed`, `checked`, `disabled`, `focused`) and named `<fade>` two-stop gradients.
  * **Components (`<part-def>`)**: Build reusable parameterized components with typed `<input>` props, `<flavor>` variants, and `<hole/>` slots, and insert them onto any page.
* **One-Click Multi-Form-Factor Reflow with Smart Text Fitting**:
  * Switching from a `466×466` round watch to a `240×240` round dial or `410×502` rectangular handheld? OE-Studio offers an automatic, single-step undoable **Reflow UI** that scales widget geometry, border radii, horizontal rows, `<use>` part slots, **font sizes, and label wrap widths** so titles and buttons stay cleanly inside their containers.
* **Built-In Localization & Live RTL Split View**:
  * Manage strings in the **Strings** table (`+ Add String`, `+ Add Language`, **Import CSV / JSON…**, **Set primary** language).
  * Toggle **RTL Split** to preview your primary language side-by-side with Hebrew, Arabic, or any secondary language — with real BiDi reordering and connected Arabic shaping.
* **Motion Timeline Scrubber**:
  * Preview and scrub `<motion>` keyframe timelines (`linear`, `ease-in/out`, `overshoot`, `bounce`, `bezier`) frame by frame directly on the canvas.
* **Visual Polish Tools**:
  * Toggle **82% Round Safe-Area** guide ring, **Snap-to-Grid** (4–20 px), smart alignment guides, **50%–150% / Fit** zoom, **Light / Dark** studio themes, and drag-and-drop PNG asset upload (`assets/`).

---

### 🧭 For Product Managers & Product Teams

* **Clickable Prototypes Before Writing a Single Line of Firmware**:
  * Switch to **Play Mode** to click through real screen flows, drag sliders and arcs, toggle switches, test alerts/modals, and verify navigation flows with stakeholders — using the real embedded logic, not throwaway slideware.
* **Explore Hardware Form Factors in Seconds**:
  * Instantly preview how your product looks across round smartwatches, square wearables, and rectangular panels using the **Board** selector and **Flow** drawer (whose thumbnails automatically match the panel's exact aspect ratio and circular/rectangular bezel).
* **Auditability & Revision Governance**:
  * Open **⚙ Settings** to see every XML UI file in the workspace at a glance — current version, OE-Studio compatibility version, revision count, last author, and last updated timestamp — and jump straight into unified XML diffs or restore any prior version in one click.
* **Ship Without Visual Regressions**:
  * Golden snapshot checks (`Checks` tab) lock down critical user journeys across languages and screen states, so late-stage copy edits or theme tweaks never silently break a screen before manufacturing.

---

## Quick Start & CLI Reference

```bash
# 1. Start the local Web Studio + HTTP API (prints a localhost URL with a per-run auth token)
node oe_studio/bin/oe-studio.js serve examples/oe_xml

# 2. Validate XML (file:line:col diagnostics, exit 1 on errors)
node oe_studio/bin/oe-studio.js validate examples/oe_xml/watch/watch.xml

# 3. Generate C code (defaults to native oe_ui C; pass --target lvgl for LVGL 9 C)
node oe_studio/bin/oe-studio.js generate examples/oe_xml/watch/watch.xml
node oe_studio/bin/oe-studio.js generate examples/oe_xml/watch/watch.xml --target lvgl

# 4. Render a headless PNG preview (requires clang++ on host)
node oe_studio/bin/oe-studio.js preview examples/oe_xml/watch/watch.xml --page settings --out s.png

# 5. Run all golden UI checks across a workspace
node oe_studio/bin/oe-studio.js test --all examples/oe_xml

# 6. Start the MCP server on stdio for AI coding agents
node oe_studio/bin/oe-studio.js mcp examples/oe_xml

# 7. Run OE-Studio's own 121-test verification suite
cd oe_studio && npm test
```

---

## Architecture (`oe_studio/`)

| Module | Responsibility |
| :--- | :--- |
| `bin/oe-studio.js` | CLI entry point (`serve`, `validate`, `generate`, `preview`, `test`, `compare`, `mcp`, `boards`, `schema`) |
| `lib/xml.js` | Strict zero-dependency XML parser (exact `line:col`, no DOCTYPE/XXE) and round-trip serializer |
| `lib/schema.js` | Single-source `oe` dialect schema (`STUDIO_VERSION`, widgets, attributes, looks, events, animations) |
| `lib/expr.js` | `{expr}` Pratt parser, static type checker, constant folder, and evaluator |
| `lib/analyze.js` | Semantic validator & model builder (types, refs, round safe-area lint, `studio-version` compatibility) |
| `lib/gen_native.js`, `lib/gen.js`, `lib/gen_common.js` | Deterministic C99/C11 generators for **native `oe_ui`** (default) and **LVGL 9** targets |
| `lib/workspace.js`, `lib/edit.js`, `lib/diff.js` | Working copies, Action Stack undo/redo/jump, versioned `.oe-history/` saves, developer settings, USB flash staging |
| `lib/server.js` | Hardened `127.0.0.1`-only HTTP + SSE API (bearer token auth, DNS-rebinding & origin guards, strict CSP) |
| `lib/preview.js`, `lib/check.js`, `lib/png.js` | Cached host C++ preview renderer, interactive `.check.xml` test runner, PNG encoder/decoder |
| `lib/mcp.js` | Stdio JSON-RPC MCP server (live-proxies to a running `serve` instance) |
| `web/` | Zero-framework web studio (`index.html`, `studio.js`, `studio.css`) |

### Further Reading
* [`GETTING_STARTED.md`](../GETTING_STARTED.md) — Fastest zero-to-flashing walkthrough (hardware, setup, Studio with or without AI)
* [`docs/OE_STUDIO_MCP.md`](../docs/OE_STUDIO_MCP.md) — Adding OE-Studio MCP to Claude Code, Cursor, VS Code, Windsurf, Antigravity, Claude Desktop & Codex CLI
* [`docs/OE_XML.md`](../docs/OE_XML.md) — Complete `oe` XML dialect specification & generated schema reference
* [`docs/OE_STUDIO.md`](../docs/OE_STUDIO.md) — HTTP API, SSE events, MCP tools, and UI check format
* [`docs/OE_STUDIO_MANUAL.md`](../docs/OE_STUDIO_MANUAL.md) — Step-by-step operator manual
* [`docs/OE_NATIVE_TARGET.md`](../docs/OE_NATIVE_TARGET.md) — Native `oe_ui` C target architecture & ESP32-S3 footprint measurements
