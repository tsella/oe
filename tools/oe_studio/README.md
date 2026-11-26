# `oe-studio` — `oe` XML Toolchain

Validator, XML → C generator, host preview, web studio, HTTP API and MCP server for the [`oe` XML dialect](../../docs/OE_XML.md). Node ≥ 20 with **no npm dependencies**: nothing to install, and every line is in this folder. Plan and status: [`docs/LVGL_PRO_PHASE3.md`](../../docs/LVGL_PRO_PHASE3.md).

```bash
node tools/oe_studio/bin/oe-studio.js validate examples/oe_xml/watch/watch.xml   # file:line:col diagnostics; exit 1 on errors
node tools/oe_studio/bin/oe-studio.js generate examples/oe_xml/watch/watch.xml   # LVGL 9 C → examples/oe_xml/watch/gen/
node tools/oe_studio/bin/oe-studio.js preview examples/oe_xml/watch/watch.xml --page settings --out s.png   # host render (needs clang)
node tools/oe_studio/bin/oe-studio.js serve examples/oe_xml                        # studio + HTTP API (docs/OE_STUDIO.md)
node tools/oe_studio/bin/oe-studio.js test --all examples/oe_xml                   # UI checks + golden images (docs/OE_STUDIO.md §5)
node tools/oe_studio/bin/oe-studio.js mcp examples/oe_xml                          # MCP server on stdio (docs/OE_STUDIO.md §4)
node tools/oe_studio/bin/oe-studio.js schema                                      # the dialect schema as JSON
node tools/oe_studio/bin/oe-studio.js schema --update-doc docs/OE_XML.md          # refresh the generated reference (§9)
cd tools/oe_studio && node --test 'test/*.test.js'                                # S-suite (Node 22+ needs the glob)
```

| File | What it is |
| :--- | :--- |
| `lib/xml.js` | Strict XML parser (line:col on every node, no DOCTYPE / entity expansion) and a stable serializer |
| `lib/expr.js` | `{expr}` Pratt parser, type checker, constant folding and evaluation |
| `lib/schema.js` | The dialect as data: widgets, attributes and types, look properties, events, animations |
| `lib/analyze.js` | Validator and model builder (types, references, expressions, round-panel safe-area lint) |
| `lib/docs.js` | Markdown reference generated from the schema |
| `lib/gen.js` | XML → LVGL 9 C generator (pages, navigation, subjects, observers, styles, motions, parts, translations, images) |
| `lib/png.js` | PNG decoder (assets) and encoder (previews) on Node's zlib |
| `lib/workspace.js`, `lib/edit.js`, `lib/diff.js`, `lib/server.js` | Working copies, versioned saves, structured edits, the HTTP API ([`docs/OE_STUDIO.md`](../../docs/OE_STUDIO.md)) |
| `lib/check.js` | UI checks: parse, validate, run through the preview runner's script mode, golden snapshots |
| `lib/mcp.js` | MCP server (stdio JSON-RPC); proxies to a running `serve` |
| `web/` | The web studio (no framework, CSP-clean) |
| `lib/preview.js` + [`../oe_preview/`](../oe_preview/) | Host preview: cached build of the real runtime + generated C, PNG and object rectangles |
