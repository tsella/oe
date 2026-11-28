# OE-Studio MCP Server — AI Co-Design Setup & Capabilities

Connect **OE-Studio** to your AI coding assistant over the **Model Context Protocol (MCP)** so an agent can create screens, edit layouts, inspect pixel-exact renders from the real C++ embedded rasterizer, click through interactive prototypes, run visual golden checks, and export clean C99/C11 firmware code — **all with zero npm dependencies**.

> **Live Co-Design Bonus**: Start the visual browser IDE (`node oe_studio/bin/oe-studio.js serve <workspace>`) alongside the MCP server. The MCP server automatically detects the running studio via `<workspace>/.oe-studio.lock` and proxies every tool call through it — so every edit your AI makes **streams live into your open browser tab** in real time, sharing the exact same Undo/Redo stack. If `serve` is not running, the MCP server runs standalone in-process against the same workspace with zero extra setup.

---

## 1. Prerequisites

* **Node.js ≥ 20** (no `npm install` or `node_modules` required)
* **clang / clang++** (optional, required for pixel-exact `preview`, `interact`, and `run_tests` renders)
* A local clone of this repository (replace `/ABSOLUTE/PATH/TO/oe` below with your actual clone path, e.g. `/Users/you/Develop/oe`)

Quick sanity check in your terminal:

```bash
node /ABSOLUTE/PATH/TO/oe/oe_studio/bin/oe-studio.js --version
```

The MCP server command is always:

```text
node /ABSOLUTE/PATH/TO/oe/oe_studio/bin/oe-studio.js mcp /ABSOLUTE/PATH/TO/WORKSPACE
```

> **Tip**: Point the workspace path at `examples/oe_xml` to try the bundled watch, fitness, espresso, audio deck, EV cockpit, pomodoro, and thermostat projects immediately — or point it at your own firmware UI folder.

---

## 2. Adding OE-Studio MCP to Common Harnesses

### Claude Code (CLI)

Add it globally or for the current project with one command:

```bash
claude mcp add oe-studio -- node /ABSOLUTE/PATH/TO/oe/oe_studio/bin/oe-studio.js mcp /ABSOLUTE/PATH/TO/oe/examples/oe_xml
```

Or commit a project-level `.mcp.json` at your repository root:

```json
{
  "mcpServers": {
    "oe-studio": {
      "command": "node",
      "args": [
        "/ABSOLUTE/PATH/TO/oe/oe_studio/bin/oe-studio.js",
        "mcp",
        "/ABSOLUTE/PATH/TO/oe/examples/oe_xml"
      ]
    }
  }
}
```

Verify inside Claude Code by running `/mcp` — you should see `oe-studio` connected with 25 tools.

---

### Cursor

Create or edit `.cursor/mcp.json` (project-scoped) or `~/.cursor/mcp.json` (global):

```json
{
  "mcpServers": {
    "oe-studio": {
      "command": "node",
      "args": [
        "/ABSOLUTE/PATH/TO/oe/oe_studio/bin/oe-studio.js",
        "mcp",
        "/ABSOLUTE/PATH/TO/oe/examples/oe_xml"
      ]
    }
  }
}
```

Reload Cursor (or toggle the server on in **Settings → Tools & MCP**).

---

### VS Code / GitHub Copilot

Create or edit `.vscode/mcp.json` in your workspace (or your user `mcp.json` via **MCP: Open User Configuration**):

```json
{
  "servers": {
    "oe-studio": {
      "type": "stdio",
      "command": "node",
      "args": [
        "/ABSOLUTE/PATH/TO/oe/oe_studio/bin/oe-studio.js",
        "mcp",
        "${workspaceFolder}/examples/oe_xml"
      ]
    }
  }
}
```

---

### Windsurf / Antigravity / Claude Desktop

Add `oe-studio` to your harness MCP config file:
* **Antigravity**: `~/.gemini/antigravity/mcp_config.json`
* **Windsurf**: `~/.codeium/windsurf/mcp_config.json`
* **Claude Desktop**:
  * macOS: `~/Library/Application Support/Claude/claude_desktop_config.json`
  * Windows: `%APPDATA%\Claude\claude_desktop_config.json`

```json
{
  "mcpServers": {
    "oe-studio": {
      "command": "node",
      "args": [
        "/ABSOLUTE/PATH/TO/oe/oe_studio/bin/oe-studio.js",
        "mcp",
        "/ABSOLUTE/PATH/TO/oe/examples/oe_xml"
      ]
    }
  }
}
```

Restart the app (or refresh MCP servers) so the tools load.

---

### OpenAI Codex CLI

Add a `[mcp_servers.oe-studio]` block to `~/.codex/config.toml`:

```toml
[mcp_servers.oe-studio]
command = "node"
args = [
  "/ABSOLUTE/PATH/TO/oe/oe_studio/bin/oe-studio.js",
  "mcp",
  "/ABSOLUTE/PATH/TO/oe/examples/oe_xml"
]
```

---

## 3. High-Level Overview of Capabilities (25 Tools)

OE-Studio's MCP server gives an AI agent the **entire visual UI design, verification, and C export loop** — not just blind XML editing:

| Capability Area | MCP Tools | What the Agent Can Do |
| :--- | :--- | :--- |
| **Workspace & Discovery** | `list_projects`, `create_project`, `delete_project`, `get_project`, `inspect_tree`, `boards` | Discover XML projects, inspect design tokens/looks/parts/vars/pages without dumping raw XML, scaffold new projects for any board form factor, and list supported round/rectangular boards. |
| **Schema & Dialect Self-Knowledge** | `dialect_reference`, `schema` | Query exact widget attributes, value types, look properties, events, and animations directly from OE-Studio's single-source schema so the agent never hallucinates invalid XML. |
| **Atomic Editing & Versioning** | `edit`, `set_text`, `undo`, `redo`, `save`, `history`, `diff`, `restore`, `validate` | Apply all-or-nothing structured AST edits (`set`/`add`/`replace`/`remove`/`move`), get instant `file:line:col` diagnostics (including round-bezel safe-area and 16-child pool lints), step undo/redo, inspect unified diffs, and save conflict-checked versions to `.oe-history/`. |
| **Pixel-Exact Visual Preview & Play** | `preview`, `interact` | Render any page, language, or state override through the **real `oe_ui` C++ rasterizer** and receive the rendered PNG + exact widget bounding boxes mapped back to XML `line:col`. Simulate taps `(x, y)`, toggles, state updates, page transitions, language switches, and motions interactively. |
| **Image Assets** | `add_image` | Import PNG assets safely into `assets/<name>.png`, register `<asset>` declarations, and place them onto screens. |
| **Automated Visual Regression Tests** | `list_tests`, `write_test`, `run_tests` | Author declarative `.check.xml` user journeys (taps, drags, state/text assertions, golden PNG comparisons) and run them against the unsaved working copy. |
| **C99/C11 Firmware Code Export** | `generate`, `export_code` | Emit deterministic, `-Werror`-clean **native `oe_ui` C** (default) or **LVGL 9 C** (`target="lvgl"`) to disk (`<name>_gen.c/.h` + once-only `<name>_events.c` stubs) or inspect generated code in memory. |

---

## 4. Recommended Live Co-Design Workflow

1. **Start the Web Studio in a terminal** so you can watch every change happen live:
   ```bash
   node oe_studio/bin/oe-studio.js serve examples/oe_xml
   ```
   Open the printed `http://127.0.0.1:4466/?token=...` URL in your browser.
2. **Prompt your AI assistant** in your harness of choice. Great starter prompts:
   * *"Create a new 466×466 round project `tea_timer/tea_timer.xml` with a cyan arc, a big center timer label, Start and Reset buttons, and English + Hebrew translations. Preview both languages and fix any round-bezel clipping."*
   * *"Inspect `watch/watch.xml`, preview the `settings` page, tap the volume slider and DND switch with `interact`, and write a `.check.xml` regression test."*
   * *"Add a dark-amber `<look>` to `espresso_pro/espresso_pro.xml`, preview the home page, and export native C code."*
3. **Click Flash** in the OE-Studio toolbar (with your ESP32-S3 plugged into USB-C) to compile and flash your AI-assisted UI straight onto real silicon!

---

## 5. Security & Workspace Safety

* **Workspace confinement**: Every path, `<include>`, asset, and generated output is strictly confined inside the workspace directory passed to `mcp` (symlinks escaping the root and `..` traversal are refused).
* **Local-only live bridge**: When proxying to `oe-studio serve`, the MCP server validates `.oe-studio.lock` ownership, permissions, loopback host (`127.0.0.1`), and per-run bearer token before forwarding requests.
* **No silent overwrites**: `save` enforces optimistic version checks (`409` on concurrent saves), and `generate` never overwrites existing user handlers in `<name>_events.c`.

### Further Reading
* **[Getting Started Guide](../GETTING_STARTED.md)** — Zero-to-flashing walkthrough (hardware, setup, studio with or without AI)
* **[OE-Studio Guide](../oe_studio/README.md)** — Overview for developers, designers, and product teams
* **[OE-Studio HTTP API & Protocol Reference](OE_STUDIO.md)** — Full REST/SSE endpoints and check format
* **[`oe` XML Dialect Reference](OE_XML.md)** — Complete element, expression, look, and motion spec
