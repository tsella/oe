# `oe-studio` — Screen Studio, HTTP API and MCP Server

`oe-studio` is the authoring side of the [`oe` XML dialect](OE_XML.md). It serves a local web studio for designing screens and the flows between them, and saves versioned XML. It exports C for either target, native `oe_ui` calls or LVGL 9 calls ([`OE_NATIVE_TARGET.md`](OE_NATIVE_TARGET.md)), previews pages with the real renderer, and lets agents drive all of this over an HTTP API or an MCP server. The XML file is the source of truth; the studio, the API and the MCP tools all edit it the same way. Node ≥ 20, no npm packages: [`oe_studio/`](../oe_studio/).

> **New to `oe-studio`?** Start with **[`GETTING_STARTED.md`](../GETTING_STARTED.md)** (zero-to-flashing), **[`OE_STUDIO_MCP.md`](OE_STUDIO_MCP.md)** (adding the MCP server to Claude Code, Cursor, VS Code, Windsurf, Antigravity, or Codex CLI), or the **[`oe-studio` User Manual](OE_STUDIO_MANUAL.md)**.

```bash
node oe_studio/bin/oe-studio.js serve examples/oe_xml     # prints http://127.0.0.1:4466/?token=…
```

## Web Studio

Open the printed link (it carries the access token, which the page keeps for the tab and removes from the address bar).

* **Screen**: the selected page as the board draws it (the real renderer on the host, refreshed after every change), with outlines for the objects. Click to select, drag or use the arrow keys to move (Shift: 10 px), Delete to remove. Clicking part of a reused component (`<use>`) selects the instance.
* **Board**: the canvas follows `<panel>`. Pick a board (this repository's Waveshare 1.75, or other round and rectangular ESP32-S3 boards, previewed at their size and shape) or a custom `WxH round|rect`; the choice writes `<panel board w h shape>`, and the preview, outlines and round-panel lint follow it.
* **Grid**: turn on snap-to-grid and pick 4–20 px. Drags land on grid lines, arrow keys move one step (Shift: two), and the grid is drawn over the screen. The setting is remembered in the browser.
* **Images**: **Add PNG…** checks the file, saves it as `assets/<name>.png` next to the project and declares `<asset>`. Thumbnails list the project's images; drag one onto the screen (or focus it and press Enter) to place an `<image>` centred on the drop point and snapped to the grid.
* **Add to page**: inserts a widget (with starter content for structured ones) into the selected container or the page.
* **Selection**: every attribute of the selected element, editable in place; `name=value` adds one (the list suggests the attributes the schema allows); problems with that element are listed under it.
* **Flow**: every page as a thumbnail of its real render, with a trace for each `go:` action labelled by event and animation. Drag from one page to another to add a flow: the selected widget gets `<on tap="go:…">`, or a new button is added.
* **Source** edits the XML directly. **History** lists saved versions with a diff against the working copy and loads any of them. **Problems** lists diagnostics; click one to select its element.
* **Language** previews the translations; **Save** asks for a message and writes a new version; **Export C** writes the generated files next to the project. Edits made by other clients (another tab, an agent) appear live.

---

## 1. Workspace, Working Copies and Versions

* **Workspace**: the directory passed to `serve`. Projects are the `.xml` files in it, up to three folders deep, whose root is `<oe-project>`. `gen`, `build`, `.git`, `node_modules` and dot-folders are skipped. Paths in the API are relative to the workspace. Anything that resolves outside it, symlinks included, is refused.
* **Working copy**: opening a project loads it into memory. Edits change the working copy and bump its **revision** (`rev`). Each client passes the `rev` it edited, and an edit made from an older revision is refused with `409` and the current `rev`. Undo and redo keep 100 steps. Previews, validation and export use the working copy, so you can try changes before saving.
* **Versions**: `save` writes the file atomically and a copy to `.oe-history/<file>/<n>.xml`, with `{ n, time, message, bytes }` in `index.json`. The root's `version` attribute becomes `n`. A save names the version it started from (`baseVersion`, by default the one the working copy was loaded from). If someone saved in between, even another `oe-studio` process, the save is refused (`409`) and returns the newer version number. History, diff and restore work on these versions, and git works on top of them.
* **Formatting**: structured edits rewrite the file in the studio's canonical form (two-space indent, attributes in their order, comments kept). Source edits (`/api/text`) keep your text exactly, even while it is not well-formed XML; `save` refuses ill-formed text.

## 2. HTTP API

Every `/api` request needs the token printed at start: `Authorization: Bearer <token>`, or `?token=` where headers cannot be set (`EventSource`, `<img>`). JSON in, JSON out. Errors are `{ "error": "…" }` with `400` (bad request), `401` (token), `403` (outside the workspace or cross-origin), `404`, `409` (stale `rev` or version; the body has the current one), `413` (body over 4 MB), `421` (wrong `Host`) or `422` (the project has errors; the body has `diags`).

| Request | Body / query | Returns |
| :--- | :--- | :--- |
| `GET /api/projects` | | `{ root, projects: [{ path, name, version, dirty }] }` |
| `POST /api/projects` | `{ path, name? }` | New project from a template, saved as version 1 |
| `GET /api/project` | `?path=` | Project state: `{ path, rev, version, dirty, canUndo, canRedo, diags, text, outline, pages, target, vars, langs, tokens, looks, parts, motions, strings, tests }` |
| `POST /api/edit` | `{ path, rev?, ops: [...] }` | Project state after the operations (§3) |
| `POST /api/text` | `{ path, rev?, text }` | Project state; the text is kept verbatim |
| `POST /api/undo` · `/api/redo` · `/api/revert` | `{ path }` | Project state (`revert` reloads from disk) |
| `POST /api/save` | `{ path, message?, baseVersion? }` | Project state with the new `version` |
| `GET /api/history` | `?path=` | `{ history: [{ n, time, message, bytes }] }`, newest first |
| `GET /api/version` | `?path=&n=` (`n`: number, `working`, `disk`) | `{ text }` |
| `GET /api/diff` | `?path=&a=&b=` (`b` defaults to `working`) | `{ diff }` (unified) |
| `POST /api/restore` | `{ path, n }` | Loads version `n` into the working copy (save to keep it) |
| `GET /api/validate` | `?path=` | `{ diags: [{ level, line, col, code, msg }] }` |
| `POST /api/generate` | `{ path, out? }` | Writes `<name>_gen.c/.h` (+ `_events.c` stubs) to `gen/` next to the project or `out` (inside the workspace): `{ dir, files, stats }` |
| `GET /api/export` | `?path=` | `{ files: { name: text }, stubs, stats }` without writing |
| `GET /api/preview` | `?path=&page=&lang=&ms=&set.<var>=<value>&format=json` | PNG, or `{ png (base64), w, h, page, pool, rects }` with `format=json`; `rects` map objects to XML `line:col` |
| `POST /api/test` | `{ path, update?, name? }` | Runs `tests/*.check.xml` for this project on the working copy: `{ passed, checks: [{ name, file, passed, results, snapshots }] }` (§5) |
| `GET /api/tests` · `POST /api/tests` | `?path=` / `{ path, name, xml }` | List or create/update `tests/<name>.check.xml` UI checks |
| `POST /api/interact` | `{ path, page?, lang?, set?, x?, y?, action?, history? }` | Simulate a tap or action in Play mode and return the updated `{ page, lang, set, history, triggered, png, pool, rects }` |
| `POST /api/delete` | `{ path }` | Delete a workspace `.xml` project file |
| `GET /api/boards` | | `{ boards: [{ id, vendor, name, w, h, shape, firmware, url }] }` |
| `POST /api/assets` | `{ path, name, data (PNG, base64), replace?, rev? }` | Saves `assets/<name>.png` (PNG checked, ≤ 2 MB, at most twice the panel) and declares `<asset>`; project state plus `asset: { name, file, w, h, bytes }` |
| `GET /api/asset` | `?path=&name=` | The asset's PNG |
| `GET /api/schema` | | The dialect schema (widgets, attributes, types, look properties, events) |
| `GET /api/events` | | Server-sent events: `change` with `{ path, rev, why, version? }` after every edit, undo, save… |

## 3. Edit Operations

`ops` is a list applied in order, all or nothing. Nodes are referenced by:

| Reference | Meaning |
| :--- | :--- |
| `"2/0/3"` | Index path of elements under the root (comments skipped); `""` is the root |
| `{ "id": "vol_slider" }` | The element with that id |
| `{ "page": "home" }` | A page by name; `{ "tag": "motion", "name": "intro" }` for any named element |
| `{ "line": 38, "col": 5 }` | The element starting there in the current text (preview `rects` give these) |

| Operation | Effect |
| :--- | :--- |
| `{ "op": "set", "node", "attr", "value" }` | Set an attribute (`null` removes it) |
| `{ "op": "add", "parent", "xml", "index"? }` | Insert one element written as XML (default: last child) |
| `{ "op": "replace", "node", "xml" }` | Replace an element |
| `{ "op": "remove", "node" }` | Remove an element |
| `{ "op": "move", "node", "parent", "index"? }` | Move an element (not into itself) |
| `{ "op": "text", "xml" }` | Replace the whole document (well-formed) |

```bash
curl -s -H "Authorization: Bearer $TOKEN" -H 'Content-Type: application/json' http://127.0.0.1:4466/api/edit \
  -d '{"path":"watch/watch.xml","ops":[{"op":"add","parent":{"page":"settings"},"xml":"<switch link=\"dnd\" x=\"center\" y=\"300\"/>"}]}'
```

## 4. MCP Server

```bash
node oe_studio/bin/oe-studio.js mcp examples/oe_xml      # JSON-RPC 2.0 over stdio, one message per line
```

Register it with an MCP client, for example in a project's `.mcp.json` for Claude Code:

```json
{ "mcpServers": { "oe-studio": { "command": "node", "args": ["oe_studio/bin/oe-studio.js", "mcp", "examples/oe_xml"] } } }
```

If `oe-studio serve` is running on the same workspace, the MCP server sends every call through it, so you watch the agent's edits arrive in the browser. It finds the server through `.oe-studio/server.json` and confirms it with a live request; a stale lock, or one that points anywhere but `127.0.0.1`, is ignored. Otherwise it works on the files directly, with the same working-copy and version rules.

| Tool | Does |
| :--- | :--- |
| `list_projects`, `create_project`, `delete_project` | List, create or delete projects |
| `get_project`, `inspect_tree` | Full XML state, or compact design-system (`tokens`, `looks`, `parts`, `motions`, `strings`, `vars`) + page outline |
| `dialect_reference`, `schema` | This dialect's reference ([`OE_XML.md`](OE_XML.md)); the schema, or one widget's attributes |
| `edit`, `set_text`, `undo`, `redo` | Change the working copy (§3 operations) |
| `validate` | Diagnostics with `line:col` and valid-attribute hints |
| `preview`, `interact` | Real render as an MCP image (with `page`, `lang`, `set`, `ms` motion scrubbing), or interactive tap/action simulation |
| `save`, `history`, `diff`, `restore` | Versions |
| `list_tests`, `write_test`, `run_tests` | List, author/validate, and run the project's `tests/*.check.xml` UI checks |
| `add_image`, `boards` | Add a PNG to the project; list the boards a panel can target |
| `export_code`, `generate` | Inspect generated C/H in-memory, or write it next to the project |

A failed call returns `isError` with the reason, and with the diagnostics when the project has errors. The server's instructions ask agents to read before editing, check with `validate` and `preview`, and then save.

## 5. UI Tests

Checks are scenarios written as XML, `<project dir>/tests/*.check.xml`. They run on the real renderer and the same input state machine as the board, with a simulated clock at 16 ms per frame, through the generated app's own frame function (`<name>_frame` natively, `lv_timer_handler` for the LVGL target).

```bash
node oe_studio/bin/oe-studio.js test --all examples/oe_xml        # every check under the folder
node oe_studio/bin/oe-studio.js test my_ui/app/tests/login.check.xml --update   # rewrite its golden images
node oe_studio/bin/oe-studio.js test --all examples/oe_xml/watch --target native   # the same checks and goldens, other target
node oe_studio/bin/oe-studio.js compare a.png b.png --tolerance 0.5% --diff d.png
node oe_studio/bin/oe-studio.js preview my_ui/app/app.xml --out live.png --watch   # re-render on every save
```

```xml
<oe-check project="../watch.xml" name="volume" page="home" lang="en">
  <drag from="vol_slider:left" to="vol_slider:right" ms="300"/>
  <expect var="volume" value="100"/>
  <expect on="vol_label" text="Vol 100"/>
  <tap on="nav"/>
  <expect page="settings"/>
  <snapshot name="settings" tolerance="0.2%"/>
</oe-check>
```

| Step | Attributes | Does |
| :--- | :--- | :--- |
| `<tap>` · `<hold>` | `on="id[:anchor]"` or `at="x,y"`; `hold`: `ms` (700) | Press and release; a hold is a long press (no click) |
| `<drag>` | `from`, `to` (`id[:anchor]` or `x,y`), `ms` (300) | Press, move in 16 ms steps, release with the drag's velocity |
| `<wait>` | `ms` | Run frames (animations, coalesced bindings) |
| `<put>` | `var`, `value` | Set a state var, as app code would |
| `<lang>` · `<go>` | `id` · `page` | Switch language · load a page instantly |
| `<expect var>` | `value` | The state var's value (`true` / `false` for bools) |
| `<expect on>` | `text`, `value`, `shown` | A widget's label text, value (slider, arc, bar, roller, dropdown, spinbox; `true` / `false` for switches and checkboxes) or visibility; a widget whose page is gone is not shown |
| `<expect page>` | page name | The current page, once any screen load has finished |
| `<snapshot>` | `name`, `tolerance` (0.1%), `threshold` (8 per channel) | Compare the screen with `tests/golden/<check>/<name>.png` inside the round panel. The first run writes the golden; `--update` rewrites it. A failure writes `tests/.out/<check>/<name>.actual.png` and `.diff.png` (changed pixels in red) |

Anchors are `center` (default), `left`, `right`, `top` and `bottom`, each a few pixels in from that edge. Each check starts on the start page (or `page`) after 1.5 s, so load-time motions have finished. Mistakes in a check are diagnosed with `line:col`, and a failed step says what it found (`volume is 40, expected 41`). The studio runs a project's checks against its unsaved working copy (`POST /api/test { path, update?, name? }`); agents use the MCP tool `run_tests`. CI runs every example check against the committed goldens. Goldens are shared by both targets: `--target` (on `test`, `preview` and `generate`) builds the other one, and the S-suite checks that both render identical pixels on every example page.

## 6. Security

The server is a local tool:

* It binds `127.0.0.1` only.
* Every API call needs the per-run token. The `Host` header must name the server, which blocks DNS rebinding, and requests from another origin are refused.
* Static files carry a strict Content-Security-Policy.
* Request bodies are capped at 4 MB and files at 4 MB.
* Project paths are confined to the workspace.
* `preview` compiles generated C, never user strings: every attribute is type-checked and emitted as an escaped C literal or a validated identifier. Compilers and the preview are started without a shell.
* `OE_STUDIO_TOKEN` (16+ characters) pins the token for scripted setups; otherwise each run draws a new one.
* `serve` writes `.oe-studio/server.json` (`0600`, the URL and token) into the workspace for `oe-studio mcp`, and removes it on exit.
