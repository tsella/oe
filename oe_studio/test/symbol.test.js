// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
import test from 'node:test';
import assert from 'node:assert/strict';
import { analyze } from '../lib/analyze.js';
import { generate } from '../lib/gen.js';
import { SYMBOLS, describe } from '../lib/schema.js';

test('S109 symbol: 75 Phosphor Fill icons validate, lint bad fonts, and emit OE/LV C', () => {
  const syms = Object.entries(SYMBOLS);
  assert.equal(syms.length, 75);
  assert.equal(syms.filter(([, s]) => s.lv !== null).length, 62);
  assert.equal(syms.filter(([, s]) => s.lv === null).length, 13);
  assert.equal(Object.keys(describe().symbols).length, 75);

  const xml = (target, extra = '') => `
<oe-project name="symtest" target="${target}">
  <panel w="466" h="466" shape="round"/>
  <page name="home" keep="true">
    <symbol id="w" name="wifi" x="center" y="120" font="26" text-color="#36D1DC"/>
    <symbol id="ai" name="sparkles" x="center" y="200" font="20" text-color="#A78BFA"/>
    ${extra}
  </page>
</oe-project>`;

  // Native target emits OE_SYMBOL_* with zero warnings
  const natRes = analyze(xml('native'), 'symtest.xml');
  assert.equal(natRes.diags.filter((d) => d.level === 'error').length, 0);
  assert.equal(natRes.diags.filter((d) => d.code === 'symbol-oe-only').length, 0);
  const natGen = generate(natRes.model);
  const natC = natGen.files['symtest_gen.c'];
  assert.match(natC, /oe_ui_label_set_text\(ctx, [^,]+, OE_SYMBOL_WIFI\);/);
  assert.match(natC, /oe_ui_label_set_text\(ctx, [^,]+, OE_SYMBOL_SPARKLES\);/);

  // LVGL target emits LV_SYMBOL_* for compat icons, OE_SYMBOL_* for extended icons,
  // and warns (symbol-oe-only) on OE-only icons (sparkles) but not on standard LV icons (wifi)
  const lvRes = analyze(xml('lvgl'), 'symtest.xml');
  assert.equal(lvRes.diags.filter((d) => d.level === 'error').length, 0);
  const oeOnlyWarns = lvRes.diags.filter((d) => d.code === 'symbol-oe-only');
  assert.equal(oeOnlyWarns.length, 1);
  assert.match(oeOnlyWarns[0].msg, /sparkles/);
  const lvGen = generate(lvRes.model);
  const lvC = lvGen.files['symtest_gen.c'];
  assert.match(lvC, /lv_label_set_text\([^,]+, LV_SYMBOL_WIFI\);/);
  assert.match(lvC, /lv_label_set_text\([^,]+, OE_SYMBOL_SPARKLES\);/);

  // Invalid symbol name is rejected; digit-only 44 px font triggers font-glyphs warning
  const badRes = analyze(xml('native', '<symbol name="not-a-real-icon"/><symbol name="lock" font="44"/>'), 'bad.xml');
  assert.ok(badRes.diags.some((d) => d.level === 'error'));
  assert.ok(badRes.diags.some((d) => d.code === 'font-glyphs'));
});
