# Getting Started with `optimi_embedded` & OE-Studio

> **From an empty folder to a 60 FPS UI running on real ESP32-S3 silicon in minutes — with or without AI.**

You do **not** need hardware in hand to start designing, previewing, or testing UIs. OE-Studio renders every screen on your laptop using the **exact same C++ `oe_ui` rasterizer** that runs on the microcontroller — and whenever your board arrives, one click in the toolbar compiles and flashes it over USB-C.

---

## 1. Where to Get a Supported Board

`optimi_embedded` is multi-board by design (`boards/<id>/board.yaml`). The flagship reference board — verified at **60 FPS (`0` slow frames)** across all 21 demos — is the **Waveshare ESP32-S3-Touch-AMOLED-1.75**:

| Variant | Best For | Key Difference |
| :--- | :--- | :--- |
| **ESP32-S3-Touch-AMOLED-1.75C** *(cased badge)* | Ready-to-wear round AMOLED enclosure, instant desk/wearable prototyping | Sleek round case + magnetic/pogo/USB-C; no MicroSD slot (`oe_board` auto-detects `-1.75C` at boot) |
| **ESP32-S3-Touch-AMOLED-1.75** *(bare board)* | Hardware hacking, MicroSD logging, expansion header projects | Includes MicroSD slot + TCA9554 + PCF85063 RTC (`oe_board` auto-detects `-1.75` at boot) |

**Where to buy:**
* **Waveshare Official Store**: Search `ESP32-S3-Touch-AMOLED-1.75` or `ESP32-S3-Touch-AMOLED-1.75-C` at [waveshare.com](https://www.waveshare.com/esp32-s3-touch-amoled-1.75.htm)
* **Amazon / AliExpress**: Search `"Waveshare ESP32-S3-Touch-AMOLED-1.75"` (ships worldwide; look for the official Waveshare storefront)
* **Distributors**: Check Mouser, DigiKey, or Pimoroni / The Pi Hut (regional stock varies)

> **Cable tip**: Use a **USB-C data cable** (many cheap charging cables omit the `D+`/`D-` data wires, so the board powers on without showing a `/dev/cu.usbmodem*` or `/dev/ttyACM*` serial port).

---

## 2. 5-Minute Environment Setup

Pick your OS. **Only Node.js ≥ 20 and `clang++` are needed for OE-Studio** (zero `npm install`!). Add **ESP-IDF** whenever you are ready to flash real hardware.

### macOS (Apple Silicon & Intel)

```bash
# 1. Xcode Command Line Tools (gives you clang++, git, python3)
xcode-select --install

# 2. Node.js >= 20 (via Homebrew)
brew install node

# 3. Clone optimi_embedded
git clone https://github.com/tsella/oe.git
cd oe
```

### Linux (Ubuntu / Debian)

```bash
# 1. Compiler, git, and Node.js >= 20
sudo apt update && sudo apt install -y git clang python3 python3-venv curl
curl -fsSL https://deb.nodesource.com/setup_22.x | sudo -E bash -
sudo apt install -y nodejs

# 2. Allow USB serial flashing without sudo (log out/in once after)
sudo usermod -aG dialout "$USER"

# 3. Clone optimi_embedded
git clone https://github.com/tsella/oe.git
cd oe
```

### Windows (WSL2 Ubuntu — Recommended)

Install **WSL2 (Ubuntu)**, follow the Linux commands above inside WSL2, and use [`usbipd-win`](https://github.com/dorssel/usbipd-win) when you are ready to attach your USB-C ESP32-S3 to WSL2 for flashing.

### ESP-IDF Setup (Only Needed to Flash Hardware)

Install **ESP-IDF v5.5+** (or v6.1) into `~/esp/esp-idf` — OE-Studio automatically discovers `~/esp/esp-idf` when you click **Flash**:

```bash
mkdir -p ~/esp && cd ~/esp
git clone -b v5.5.6 --recursive https://github.com/espressif/esp-idf.git
cd ~/esp/esp-idf
./install.sh esp32s3
```

---

## 3. Launch OE-Studio in 1 Second (No Hardware Needed!)

From the root of your `oe` clone:

```bash
node oe_studio/bin/oe-studio.js serve examples/oe_xml
```

OE-Studio prints a local URL with a one-time access token (for example `http://127.0.0.1:4466/?token=...`). Open it in your browser and take a 60-second tour:

1. **Open any bundled app** in the left sidebar — try `watch/watch.xml`, `fitness/fitness.xml`, `espresso_pro/espresso_pro.xml`, or `audio_deck/audio_deck.xml`.
2. **Switch to Play Mode** (top toolbar) — click buttons, drag sliders and arcs, toggle switches, and navigate between screens using the real embedded C++ engine.
3. **Try RTL Split & Motion Scrubber** — toggle **RTL Split** to preview English and Hebrew side by side, or scrub `<motion>` animations frame by frame.
4. **Test Form-Factor Reflow** — switch the **Board** dropdown between a `466×466` round watch and a rectangular panel and click **Reflow UI** to watch geometry and font sizes adapt in one undoable step.

---

## 4. Build Your First UI — With or Without AI

### Path A: Co-Design Live with AI (MCP)

Let **Claude Code**, **Cursor**, **VS Code Copilot**, **Windsurf**, **Antigravity**, or **Codex CLI** design, preview, test, and export right alongside your browser tab!

1. Keep `node oe_studio/bin/oe-studio.js serve examples/oe_xml` running in one terminal.
2. Add the `oe-studio` MCP server to your AI harness (one-liner for Claude Code, or copy-paste JSON for Cursor / VS Code / Antigravity / Codex — full configs in **[`docs/OE_STUDIO_MCP.md`](docs/OE_STUDIO_MCP.md)**):
   ```bash
   # Example: Claude Code
   claude mcp add oe-studio -- node "$(pwd)/oe_studio/bin/oe-studio.js" mcp "$(pwd)/examples/oe_xml"
   ```
3. Ask your AI something fun:
   > *"Create a new 466×466 round project `coffee/coffee.xml` with a dark background, an amber brew-progress arc, a center countdown label, Start/Reset buttons, and English + Hebrew strings. Preview it, make sure nothing clips the round bezel, and save v1."*
4. Watch every widget, color token, and preview **stream live into your open OE-Studio browser tab** as the agent works.

### Path B: Hands-On Visual Studio (No AI Required)

Prefer full manual control? Everything works 100% locally in your browser with zero AI tools:

1. Click **+ New** in the sidebar to create a project (pick your target board and **Native** C target).
2. Drag widgets from the **Palette** onto the canvas, snap to grid, and tweak properties in the **Inspector** (or edit tokens/looks/parts in the **Design System** tabs).
3. Switch to **Source** any time to edit clean `oe` XML directly, or **History** to diff and restore saved versions.
4. Click **Export C** to generate deterministic, zero-LVGL C99/C11 (`<name>_gen.c/.h` + `<name>_events.c`), or run from the CLI:
   ```bash
   node oe_studio/bin/oe-studio.js validate examples/oe_xml/watch/watch.xml
   node oe_studio/bin/oe-studio.js generate examples/oe_xml/watch/watch.xml
   node oe_studio/bin/oe-studio.js test --all examples/oe_xml
   ```

---

## 5. Flash Straight to Real ESP32-S3 Silicon

### Option 1: One-Click Flash from OE-Studio (Fastest!)

1. Plug your Waveshare ESP32-S3-Touch-AMOLED-1.75 / 1.75C into your computer with a USB-C data cable.
2. In the OE-Studio browser toolbar, click **Flash**.
3. Pick your serial port (`/dev/cu.usbmodem*` on macOS, `/dev/ttyACM*` on Linux) and click **Flash**.
4. OE-Studio automatically stages a standalone ESP-IDF project for your board, compiles your UI (native `oe_ui` or LVGL 9), streams live build logs, and flashes it onto the device (~50 s first cold build, ~20 s incremental rebuilds).

### Option 2: Flash the Full 21-Demo 60 FPS Hardware Showcase

Want to see everything `optimi_embedded` can do on your board (3D IMU engine, Bayer globe, Neon Fluid on dual cores, Spaceballs synth, Dot-Cube 3D, UI Kit, Native XML Fitness, and live 60 FPS benchmark)?

```bash
source ~/esp/esp-idf/export.sh
idf.py -DOE_BOARD=waveshare_esp32s3_touch_amoled_175 -p /dev/cu.usbmodem* build flash monitor
```

While `monitor` is open, press **`b`** to run the automated 60 FPS hardware benchmark right on your board, or **`n` / `p`** to cycle all 21 demos!

> **Stuck USB port / recovery tip**: Hold **BOOT**, tap **PWR** (or plug in USB-C while holding **BOOT**), then release **BOOT** — the ESP32-S3 enters ROM download mode on a clean `/dev/cu.usbmodem*` / `/dev/ttyACM*` port.

---

## 6. Run the Full Verification Suite (Optional, < 5 s)

Verify your local setup anytime with all **261 automated tests**:

```bash
./tests/run_tests.sh                      # 140 C++ host tests (add OE_SANITIZE=1 for ASan+UBSan)
(cd oe_studio && npm test)                # 121 OE-Studio compiler, API, MCP & golden tests
```

---

## Where to Go Next

* **[OE-Studio MCP Setup & Capabilities (`docs/OE_STUDIO_MCP.md`)](docs/OE_STUDIO_MCP.md)** — Copy-paste configs for Claude Code, Cursor, VS Code, Windsurf, Antigravity, Claude Desktop, and Codex CLI
* **[OE-Studio User Manual (`docs/OE_STUDIO_MANUAL.md`)](docs/OE_STUDIO_MANUAL.md)** — Deep-dive walkthrough of every Web IDE feature
* **[`oe` XML Dialect Reference (`docs/OE_XML.md`)](docs/OE_XML.md)** — Every widget, `{expr}` operator, `<look>`, `<part-def>`, `<motion>`, and translation tag
* **[Usage Guide & Firmware Cookbook (`docs/USAGE_GUIDE.md`)](docs/USAGE_GUIDE.md)** — Wiring `oe_*` components into your own ESP-IDF firmware
* **[Adding Your Own Board (`docs/BOARD_ARCHITECTURE.md`)](docs/BOARD_ARCHITECTURE.md)** — Bring up any custom ESP32 display board via `board.yaml`
