# `oe-studio` — `oe` XML Toolchain

Validator, XML → C generator, host preview, web studio, HTTP API and MCP server for the [`oe` XML dialect](../../docs/OE_XML.md). Node ≥ 20 with **no npm dependencies**: nothing to install, and every line is in this folder. Plan and status: [`docs/LVGL_PRO_PHASE3.md`](../../docs/LVGL_PRO_PHASE3.md).

```bash
node tools/oe_studio/bin/oe-studio.js validate examples/oe_xml/watch/watch.xml   # file:line:col diagnostics; exit 1 on errors
node tools/oe_studio/bin/oe-studio.js schema                                      # the dialect schema as JSON
node tools/oe_studio/bin/oe-studio.js schema --update-doc docs/OE_XML.md          # refresh the generated reference (§9)
cd tools/oe_studio && node --test test/                                           # S-suite
```

| File | What it is |
| :--- | :--- |
| `lib/xml.js` | Strict XML parser (line:col on every node, no DOCTYPE / entity expansion) and a stable serializer |
| `lib/expr.js` | `{expr}` Pratt parser, type checker, constant folding and evaluation |
| `lib/schema.js` | The dialect as data: widgets, attributes and types, look properties, events, animations |
| `lib/analyze.js` | Validator and model builder (types, references, expressions, round-panel safe-area lint) |
| `lib/docs.js` | Markdown reference generated from the schema |
