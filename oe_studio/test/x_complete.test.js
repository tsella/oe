// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// XML completion (S64–S70): colour vars and bound looks, includes, part slots and flavors,
// charts, menus, message boxes, translated table cells.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';
import { analyze } from '../lib/analyze.js';
import { generate } from '../lib/gen.js';

const wrap = (body, theme = '', extra = '') => `<oe-project name="t"><theme>${theme}</theme>${extra}<page name="p">${body}</page></oe-project>`;
const codes = (src, opts) => analyze(src, opts).diags.filter((d) => d.level === 'error').map((d) => d.code);
const gen = (src, opts) => { const r = analyze(src, opts); assert.deepEqual(r.diags.filter((d) => d.level === 'error'), []); return generate(r.model, { target: 'lvgl' }); };
const CV = '<state-var name="c" type="color" v="#102030"/><state-var name="n" type="int" v="3"/>';

test('S64 colour vars: typing, bound looks and generated C', () => {
  assert.deepEqual(codes(wrap('<label bg="{c}" text-color="{n > 2 ? #fff : c}" border="{n * 2}" bg-opa="{n}"/>', CV)), []);
  assert.deepEqual(codes(wrap('<label bg="{n}"/>', CV)), ['expr-type']);
  assert.deepEqual(codes(wrap('<label text="{c}"/>', CV)), ['expr-type']);
  assert.deepEqual(codes(wrap('<label/>', `${CV}<look name="k" bg="{c}"/>`)), ['look-expr']);
  assert.deepEqual(codes(wrap('<label font="{n}"/>', CV)), ['look-expr']);
  assert.deepEqual(codes(wrap('<button><on tap="set:c=#ff0000; set:c=n > 1 ? #000 : c"/></button>', CV)), []);
  assert.deepEqual(codes(wrap('<button><on tap="set:c=1"/></button>', CV)), ['expr-type']);
  const c = gen(wrap('<label bg="{c}" show-if="{c == #102030}"/><button><on tap="set:c=#ff0000"/></button>', CV)).files['t_gen.c'];
  assert.match(c, /lv_subject_init_color\(&t_vars\.c, lv_color_hex\(0x102030\)\);/);
  assert.match(c, /lv_obj_set_style_bg_color\(o, lv_subject_get_color\(&t_vars\.c\), 0\);/);
  assert.match(c, /lv_color_eq\(lv_subject_get_color\(&t_vars\.c\), lv_color_hex\(0x102030\)\)/);
  assert.match(c, /lv_subject_set_color\(&t_vars\.c, lv_color_hex\(0xFF0000\)\);/);
});

test('S65 includes: merge, nesting, cycles, confinement and diagnostics', () => {
  const dir = fs.mkdtempSync(path.join(fs.realpathSync(os.tmpdir()), 'oe-inc-'));
  const put = (f, t) => { fs.mkdirSync(path.dirname(path.join(dir, f)), { recursive: true }); fs.writeFileSync(path.join(dir, f), t); };
  put('shared/a.xml', '<oe-include><include file="b.xml"/><theme><value name="x" type="color" v="#123"/></theme><strings langs="en"><s id="hi" en="Hi"/></strings></oe-include>');
  put('shared/b.xml', '<oe-include><part-def name="chip"><build base="label" text="chip"/></part-def></oe-include>');
  put('shared/loop.xml', '<oe-include><include file="loop.xml"/></oe-include>');
  put('shared/bad.xml', '<oe-include><page name="q"/></oe-include>');
  put('shared/broken.xml', '<oe-include><theme></oe-include>');
  put('shared/other.xml', '<oe-project name="o"/>');
  const proj = (inc, body = '<label text="@hi" bg="$x"/><use part="chip"/>', strings = '<strings langs="en"><s id="bye" en="Bye"/></strings>') =>
    `<oe-project name="t">${inc}${strings}<page name="p">${body}</page></oe-project>`;
  const opts = { file: path.join(dir, 'app', 'app.xml'), dir: path.join(dir, 'app'), root: dir };
  fs.mkdirSync(path.join(dir, 'app'));
  const ok = analyze(proj('<include file="../shared/a.xml"/>'), opts);
  assert.deepEqual(ok.diags, []);
  assert.deepEqual(Object.keys(ok.model.strings.table).sort(), ['bye', 'hi'], 'strings blocks merge');
  assert.equal(ok.model.includes.length, 2, 'nested include');
  assert.deepEqual(ok.root.children.filter((c) => c.type === 'element').map((c) => c.name), ['include', 'strings', 'page'], 'the returned tree is the file, not the merged project');
  assert.deepEqual(codes(proj('<include file="../shared/loop.xml"/>', '<label/>'), opts), ['include']);
  assert.deepEqual(codes(proj('<include file="../shared/bad.xml"/>', '<label/>'), opts), ['unknown-element']);
  assert.deepEqual(codes(proj('<include file="../shared/other.xml"/>', '<label/>'), opts), ['include']);
  assert.deepEqual(codes(proj('<include file="/etc/hosts"/>', '<label/>'), opts), ['include']);
  assert.deepEqual(codes(proj('<include file="../../etc/hosts"/>', '<label/>'), opts), ['include']);
  const broken = analyze(proj('<include file="../shared/broken.xml"/>', '<label/>'), opts);
  assert.equal(broken.diags[0].file, path.join(dir, 'shared', 'broken.xml'), 'diagnostics name the included file');
  assert.deepEqual(codes(proj('<include file="../shared/a.xml"/>', '<label/>', '<strings langs="en he"><s id="z" en="Z" he="Z"/></strings>'), opts), ['lang']);
  const noRoot = analyze(proj('<include file="../shared/a.xml"/>'), { ...opts, root: undefined });
  assert.ok(noRoot.diags.some((d) => d.code === 'include'), "without a root or repository, includes stay in the project's folder");
  fs.rmSync(dir, { recursive: true });
});

test('S66 parts: slots and flavors', () => {
  const pd = '<part-def name="card"><flavor name="hot" bg="#f00" border="2"/><build base="box" w="200" h="100"><label text="t"/><box w="180" h="60"><hole/></box></build></part-def>';
  assert.deepEqual(codes(wrap('<use part="card" flavor="hot"><label text="in the slot"/></use>', '', pd)), []);
  assert.deepEqual(codes(wrap('<use part="card" flavor="cold"/>', '', pd)), ['undefined-flavor']);
  const noHole = '<part-def name="plain"><build base="box"/></part-def>';
  assert.deepEqual(codes(wrap('<use part="plain"><label/></use>', '', noHole)), ['misplaced']);
  assert.deepEqual(codes(wrap('<label/>', '', '<part-def name="x"><build base="box"><hole/><box><hole/></box></build></part-def>')), ['duplicate']);
  assert.deepEqual(codes(wrap('<label/>', '', '<part-def name="x"><build base="box"><label><hole/></label></build></part-def>')), ['misplaced']);
  assert.deepEqual(codes(wrap('<box><hole/></box>')), ['misplaced'], 'a hole outside a part');
  assert.deepEqual(codes(wrap('<label/>', '', '<part-def name="x"><flavor name="f" bg="{1}"/><build base="box"/></part-def>')), ['look-expr']);
  const r = gen(wrap('<use part="card" flavor="hot"><label text="slot"/></use>', '', pd));
  assert.match(r.files['t_gen.h'], /lv_obj_t \*t_part_card_create\(lv_obj_t \*parent, lv_obj_t \*\*hole\);/);
  assert.match(r.files['t_gen.c'], /if \(hole\) \*hole = o2;/);
  assert.match(r.files['t_gen.c'], /lv_obj_t \*o0 = t_part_card_create\(scr, &o0_h\);\n    lv_obj_set_style_bg_color\(o0, lv_color_hex\(0xFF0000\), 0\);\n    lv_obj_set_style_border_width\(o0, 2, 0\);/, 'the flavor styles the instance');
  assert.match(r.files['t_gen.c'], /lv_label_create\(\(o0_h \? o0_h : o0\)\)/);
});

test('S67 charts, menus and message boxes validate', () => {
  const V = '<state-var name="v" type="int"/>';
  assert.deepEqual(codes(wrap('<chart><series color="#f00" values="1,2" push="{v}"/></chart>', V)), []);
  assert.deepEqual(codes(wrap('<chart><series/><series/></chart>', V)), ['chart-series']);
  assert.deepEqual(codes(wrap('<chart><series push="{\'x\'}"/></chart>', V)), ['expr-type']);
  const menu = '<menu root="m1"><menu-page id="m1" title="A"><menu-section><menu-item text="To B" page="m2"/><menu-item text="Sw"><switch/></menu-item></menu-section><menu-separator/></menu-page><menu-page id="m2"><label text="b"/></menu-page></menu>';
  assert.deepEqual(codes(wrap(menu)), []);
  assert.deepEqual(codes(wrap('<menu root="nope"><menu-page id="m1"/></menu>')), ['undefined-id']);
  assert.deepEqual(codes(wrap('<label id="l"/><menu root="l"><menu-page id="m1"/></menu>')), ['ref-kind']);
  assert.deepEqual(codes(wrap('<menu root="m1"><menu-page id="m1"><menu-item page="zz"/></menu-page></menu>')), ['undefined-id']);
  const mb = '<msgbox name="ask" title="Sure?" text="Really"><msgbox-button id="yes" text="Yes"><on tap="close:ask"/></msgbox-button></msgbox>';
  assert.deepEqual(codes(wrap('<button><on tap="show:ask"/></button>', '', mb)), []);
  assert.deepEqual(codes(wrap('<button><on tap="show:nope"/></button>', '', mb)), ['undefined-msgbox']);
  assert.deepEqual(codes(wrap('<label/>', '', '<msgbox name="m"><label/></msgbox>')), ['unknown-element']);
  assert.deepEqual(codes(wrap('<label/>', '', `${mb}${mb.replace('ask', 'ask2')}`)), ['duplicate-id']);
});

test('S68 generated C for charts, menus, message boxes and translated cells compiles', { skip: spawnSync('clang', ['--version']).status !== 0 && 'clang not installed' }, () => {
  const src = wrap(`<chart min="0" max="100"><series color="#f80" values="1,2,3" push="{v}"/></chart>
    <menu root="a" root-back="true"><menu-page id="a" title="A"><menu-section><menu-item id="ia" text="@hi" page="b"/><menu-item text="{'v' . v}"><switch/><on tap="show:ask"/></menu-item></menu-section><menu-separator/></menu-page><menu-page id="b"><table cols="80"><cell r="0" c="0" text="@hi"/></table></menu-page></menu>
    <label bg="{c}" border-color="{v > 3 ? #fff : c}" border="{v}"/>`,
    '<state-var name="v" type="int"/><state-var name="c" type="color" v="#123456"/>',
    '<strings langs="en de"><s id="hi" en="Hi" de="Hallo"/></strings><msgbox name="ask" title="@hi" text="{\'Value \' . v}"><msgbox-button text="@hi"><on tap="close:ask"/></msgbox-button><msgbox-button text="{\'v\' . v}"/></msgbox>');
  const r = gen(src);
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'oe-s68-'));
  for (const [n, t] of Object.entries(r.files)) fs.writeFileSync(path.join(dir, n), t);
  const root = path.resolve(path.dirname(new URL(import.meta.url).pathname), '../..');
  const flags = ['-Wall', '-Wextra', '-Werror', '-DOE_LVGL_EXT_SUBJECTS=1', '-DOE_LVGL_EXT_ANIM=1', '-DOE_LVGL_EXT_TRANSLATION=1', '-DOE_LVGL_EXT_STYLES=1', '-DOE_UI_GRADIENTS=1',
    ...['tests/host_stubs', 'components/oe_hal/include', 'components/oe_co5300/include', 'components/oe_cst9217/include', 'components/oe_gfx/include', 'components/oe_ui/include', 'components/oe_lvgl_compat/include'].map((d) => `-I${path.join(root, d)}`), `-I${dir}`];
  const out = spawnSync('clang', ['-std=c99', '-fsyntax-only', ...flags, path.join(dir, 't_gen.c')], { encoding: 'utf8' });
  fs.rmSync(dir, { recursive: true });
  assert.equal(out.status, 0, out.stderr);
  const c = r.files['t_gen.c'];
  assert.match(c, /lv_chart_add_series\(o0, lv_color_hex\(0xFF8800\), LV_CHART_AXIS_PRIMARY_Y\)/);
  assert.match(c, /lv_menu_set_load_page_event\(o1, o1_i1, o1_p1\);/);
  assert.match(c, /case LV_EVENT_TRANSLATION_LANGUAGE_CHANGED:\n\s+lv_table_set_cell_value\(\(lv_obj_t \*\)lv_event_get_target\(e\), 0, 0, lv_tr\("hi"\)\);/);
  assert.match(c, /void t_show_ask\(void\)[\s\S]*lv_msgbox_add_footer_button\(mb, lv_tr\("hi"\)\)/);
  assert.match(c, /t_close_ask\(\); \/\/ A message box belongs to the page it was shown on/);
});

test('S73 lvgl target: per-widget state looks become per-object styles; target switch', () => {
  const r = gen(wrap('<button text="x" bg="#111" bg.pressed="#222" border-color.checked="#333"/>'));
  const c = r.files['t_gen.c'];
  assert.match(c, /lv_obj_set_style_bg_color\(o0, lv_color_hex\(0x111111\), 0\);/, 'the base value stays inline');
  assert.match(c, /lv_obj_add_style\(o0, &t_istyle_\d+, LV_STATE_PRESSED\);/);
  assert.match(c, /lv_style_set_bg_color\(&t_istyle_\d+, lv_color_hex\(0x222222\)\);/);
  assert.match(c, /lv_obj_add_style\(o0, &t_istyle_\d+, LV_STATE_CHECKED\);/);
  assert.doesNotMatch(c, /lv_obj_set_style_bg_color\(o0, [^;]*LV_STATE_PRESSED\)/);
  assert.deepEqual(codes('<oe-project name="t" target="html"><page name="p"/></oe-project>'), ['type']);
  assert.match(r.files['t_gen.h'], /void t_init\(void\);/);
});
