// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Native oe_ui target (docs/OE_NATIVE_TARGET.md, N2–N4): S74–S79.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import { analyze } from '../lib/analyze.js';
import { generate } from '../lib/gen.js';
import { encodePng, decodePng } from '../lib/png.js';
import { preview } from '../lib/preview.js';
import { loadCheck, runCheck, findChecks, compareRgba } from '../lib/check.js';

const here = path.dirname(fileURLToPath(import.meta.url));
const ROOT = path.join(here, '../..');
const haveClang = spawnSync('clang', ['--version']).status === 0;
const skip = !haveClang && 'clang not installed';

const load = (src, dir) => {
  const r = analyze(src, dir ? { file: path.join(dir, 'p.xml'), dir, root: ROOT } : {});
  assert.deepEqual(r.diags.filter((d) => d.level === 'error'), [], 'project validates');
  return r.model;
};
const native = (src, dir) => generate(load(src, dir), { target: 'native' });

// The native output needs oe_ui only: no oe_lvgl_compat include directory here
const CC_FLAGS = ['-Wall', '-Wextra', '-Werror', '-DOE_UI_GRADIENTS=1', ...['tests/host_stubs', 'components/oe_hal/include', 'components/oe_co5300/include', 'components/oe_cst9217/include',
  'components/oe_gfx/include', 'components/oe_ui/include'].map((d) => `-I${path.join(ROOT, d)}`)];
function compile(files) {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'oe-nat-'));
  for (const [n, t] of Object.entries(files)) fs.writeFileSync(path.join(dir, n), t);
  const c = Object.keys(files).find((n) => n.endsWith('_gen.c'));
  const h = Object.keys(files).find((n) => n.endsWith('_gen.h'));
  fs.writeFileSync(path.join(dir, 'use_from_cpp.cpp'), `#include "${h}"\nint main() { return 0; }\n`);
  let out = '';
  for (const [cc, std, file] of [['clang', '-std=c99', c], ['clang', '-std=c11', c], ['clang++', '-std=c++20', c], ['clang++', '-std=c++20', 'use_from_cpp.cpp']]) {
    const lang = file.endsWith('.c') && cc === 'clang++' ? ['-x', 'c++'] : [];
    const r = spawnSync(cc, [...lang, std, '-fsyntax-only', ...CC_FLAGS, `-I${dir}`, path.join(dir, file)], { encoding: 'utf8' });
    if (r.status !== 0) out += `${cc} ${std} ${file}:\n${r.stderr}`;
  }
  fs.rmSync(dir, { recursive: true });
  return out;
}

const EXAMPLES = ['watch/watch.xml', 'fitness/fitness.xml'];

test('S74 native: committed example output is current and deterministic', () => {
  for (const ex of EXAMPLES) {
    const file = path.join(ROOT, 'examples/oe_xml', ex);
    const src = fs.readFileSync(file, 'utf8');
    const a = native(src, path.dirname(file));
    assert.deepEqual(a.files, native(src, path.dirname(file)).files, 'same XML → same bytes');
    for (const [name, text] of Object.entries(a.files)) {
      const committed = fs.readFileSync(path.join(path.dirname(file), 'gen_native', name), 'utf8');
      const dir = `examples/oe_xml/${path.dirname(ex)}`;
      assert.equal(committed, text, `${dir}/gen_native/${name} is stale: run oe-studio generate examples/oe_xml/${ex} --target native --out ${dir}/gen_native`);
      assert.doesNotMatch(text, /\blv_|lvgl/, `no LVGL API in ${name}`);
    }
  }
});

test('S75 native: every widget, look, binding, motion and action compiles without the shim', { skip }, () => {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'oe-s75-'));
  const px = Buffer.alloc(4 * 4 * 4, 0x80);
  for (let i = 3; i < px.length; i += 4) px[i] = 255;
  fs.writeFileSync(path.join(dir, 'opaque.png'), encodePng(4, 4, px));
  px[3] = 0;
  fs.writeFileSync(path.join(dir, 'alpha.png'), encodePng(4, 4, px));
  const src = `<oe-project name="ks">
    <theme>
      <value name="c" type="color" v="#123456"/>
      <look name="lk" bg="$c" bg-opa="80%" bg-grad="#000" grad-dir="ver" main-stop="10" grad-stop="240" border="2" border-color="#fff"
            radius="8" pad="4" pad-row="2" pad-col="2" text-color="#eee" text-align="center" font="20" line-width="3" line-color="#f00"
            line-rounded="true" arc-width="6" arc-color="#0f0" arc-rounded="true" length="9" items.bg.checked="#333" knob.bg.pressed="#444" bg.disabled="#111"/>
      <state-var name="i" type="int" v="5" min="0" max="10"/><state-var name="f" type="float" v="1.5"/>
      <state-var name="b" type="bool"/><state-var name="s" type="string" v="hi"/><state-var name="k" type="color" v="#102030"/>
      <asset name="op" file="opaque.png"/><asset name="al" file="alpha.png"/>
    </theme>
    <strings langs="en he"><s id="hello" en="Hello" he="שלום"/></strings>
    <msgbox name="bx" title="@hello" text="{s}"><msgbox-button text="@hello"><on tap="close:bx"/></msgbox-button><msgbox-button text="{'n' . i}"><on tap="set:i=0; close:bx"/></msgbox-button></msgbox>
    <motion name="m1" repeat="forever"><step target="sl" prop="value" from="0" to="9" ms="300" ease="bezier(0.2,0.8,0.2,1)"/><step target="lb" prop="x" from="0" to="40" ms="200" delay="100"/></motion>
    <motion name="m2" reverse="true"><step target="ar" prop="w" from="10" to="90" ms="100"/></motion>
    <part-def name="chip"><input name="t" type="string" default="x"/><input name="n" type="int" default="3"/><input name="k" type="color" default="#fff"/><input name="on" type="bool"/>
      <flavor name="hot" border="3" border-color.pressed="#f00"/>
      <build base="button" w="$n" h="40" text="$t" bg="$k" look="lk"><label id="inner" text="{s}" hidden="$on"/></build></part-def>
    <page name="p" keep="true" flow="column" main="between" cross="center" gap="4" bg="#010203">
      <on load="play:m1" unload="stop:m1"/>
      <label id="lb" text="@hello" show-if="{i > 2}" image-opa="50%" line-space="2" text-color="{k}"/>
      <label text="{fmt('%5.1f|%-3d|%x|%s|%%', f, i, i * 3, s)}"/>
      <label text="{s == 'hi' ? 'yes' : s}"/>
      <label text="{i / 0 . i % 3 . -i . abs(i - 9) . min(i, 2) . max(f, 2.5) . (b ? 1 : 0) . (k == #102030 ? 'k' : '-')}" checked-if="{b}" disabled-if="{!b}"/>
      <box look="lk" w="50%" h="content" scrollable="false" clickable="true" checkable="true"><label text="nested"/></box>
      <button text="{'n=' . i}" look="lk" text-color.pressed="#000" border-color="{k}">
        <on tap="inc:i; dec:i=2; inc:f=0.5; toggle:b; set:s=s . '!'; set:i={i * 2}; set:b=i > 3; set:k=#ff0000; play:m2; stop:m2; lang:he; call:my_cb; go:q fade-in 250; back"/>
        <on long="call:other_cb"/>
      </button>
      <box w="100%" h="content" flow="row"><switch link="b"/><checkbox text="C" link="i"/>
      <slider id="sl" min="0" max="10" value="{i}" link="i"/><arc id="ar" bg-start="120" bg-end="60" value="3" link="i"/><bar value="{i * 10}"/>
      <dropdown options="a|b|c" selected="{i % 3}" link="i"/><roller options="x|y" rows="2" infinite="true" selected="1" link="i"/></box>
      <box w="100%" h="content" flow="column">
      <textarea id="ta" text="t" placeholder="p" one-line="true" password="false"/><keyboard target="ta"/>
      <spinner ms="800" sweep="90"/><led color="#f00" brightness="{i * 20}" on="{b}"/>
      <line points="0,0 20,10 40,0"/>
      <image src="op" scale="{i * 32}" rotation="900" pivot-x="2" pivot-y="2"/><imagebutton src="al" src-pressed="op"/></box>
      <box w="100%" h="content" flow="column">
      <scale mode="round-outer" min="0" max="10" ticks="11" major-every="5" labels="true" angle-range="270" rotation="{i}">
        <section from="0" to="3" color="#0f0" width="4"/><needle id="nd" value="{i}" length="60" color="#fff" width="3"/></scale>
      <list><list-text text="Head"/><list-button id="lbtn" text="Row"><on tap="inc:i"/></list-button></list>
      <tileview><tile col="0" row="0" dir="right" flow="row"><label text="t0"/></tile><tile col="1" row="0" dir="left"><label text="t1"/></tile></tileview>
      <tabview bar="bottom" bar-size="40"><tab title="A" bg="#222"><label text="a"/></tab><tab title="B"><label text="b"/><on change="inc:i"/></tab></tabview>
      <menu id="mn" root="mp" root-back="true"><menu-page id="mp" title="Main"><menu-section><menu-item id="mi1" text="@hello" page="mq"/>
        <menu-item text="{s}" page="mq"><on tap="toggle:b"/></menu-item></menu-section><menu-separator/><menu-item text="Box"><on tap="show:bx"/></menu-item></menu-page>
        <menu-page id="mq" title="Sub"><menu-item text="x"><switch link="b"/></menu-item></menu-page></menu>
      <buttonmatrix one-checked="true"><row><key text="1" w="2" ctrl="checkable checked"/><key text="2"/></row><row><key text="3" ctrl="click-trig no-repeat hidden disabled"/></row><on change="inc:i"/></buttonmatrix>
      <spinbox digits="5" dec-at="2" min="-100" max="100" step="10" value="{i}" rollover="true" link="i"/>
      <chart min="0" max="20"><series color="#E0902C" values="1,2,3" push="{i}"/></chart>
      <table cols="80,60"><cell r="0" c="0" text="A" merge="true"/><cell r="1" c="1" text="{'v' . i}"/><cell r="1" c="0" text="@hello"/></table>
      <use part="chip" t="Go" n="90" k="#00ff00" on="true" flavor="hot" x="center" y="10"><on tap="go:q"/></use></box>
    </page>
    <page name="q"><use part="chip"/><button text="@hello"><on tap="back"/></button></page>
  </oe-project>`;
  const r = native(src, dir);
  fs.rmSync(dir, { recursive: true });
  assert.deepEqual(r.stubs, ['my_cb', 'other_cb']);
  assert.equal(r.eventParam, 'const oe_ui_event_t *e');
  const out = compile({ ...r.files });
  assert.equal(out, '', out);
  const c = r.files['ks_gen.c'];
  assert.doesNotMatch(c, /\blv_/, 'no LVGL calls');
  assert.match(c, /\{ 0x1B, OE_UI_IMG_MAGIC/, 'opaque image is big-endian RGB565');
  assert.match(c, /\{ 0x14, OE_UI_IMG_MAGIC/, 'alpha image keeps an alpha plane');
  assert.match(c, /c\.repeat_count = OE_UI_ANIM_REPEAT_INFINITE;/, 'forever motion');
  assert.match(c, /static int32_t ks_bz_\d+\(int32_t t\)/, 'bezier easing becomes a Q15 table');
  assert.match(c, /c\.start = 90;\n\s+c\.end = 10;/, 'reverse motion runs each step backwards');
  assert.match(c, /v = ks_clamp\(v, 0, 10\);/, 'int setters clamp');
  assert.match(c, /OE_UI_GRAD_DIR_VER, 0, 1, OE_UI_GRAD_F_MAIN_IS_BG/, 'simple gradient props become one descriptor');
  assert.match(c, /\(o->state & OE_UI_STATE_DISABLED\) == OE_UI_STATE_DISABLED/, 'state looks are guarded');
  assert.match(c, /__atomic_exchange_n\(&ks_af_i, 0, __ATOMIC_ACQUIRE\)/, 'async sets drain in the frame hook');
  assert.match(r.files['ks_gen.h'], /void my_cb\(const oe_ui_event_t \*e\);/);
  assert.match(c, /oe_ui_menu_set_load_page\(ctx, o\d+_i\d+, o\d+_p1\);/, 'a plain page link uses the menu link');
  assert.match(c, /oe_ui_menu_load_page\(ks_ctx, ks_ui\.mq\);/, 'an item with its own handler opens the page from it');
  assert.match(c, /oe_ui_tabview_set_bar_bottom\(ctx, o\d+, true\);/);
  assert.match(c, /if \(obj == ks_mb_bx\) ks_mb_bx = NULL;/, 'a deleted message box clears its handle');
  assert.match(c, /ks_close_bx\(\); \/\/ A message box belongs to the page/);
});

test('S76 native: composites are oe_ui_compose calls in the LVGL target\'s order', () => {
  const xml = `<oe-project name="t"><page name="p"><list><list-text text="a"/><list-button id="b1" text="B"/></list>
    <tabview><tab title="A"><label text="x"/></tab></tabview></page></oe-project>`;
  const m = load(xml);
  const nat = generate(m, { target: 'native' }).files['t_gen.c'];
  const lv = generate(m, { target: 'lvgl' }).files['t_gen.c'];
  const calls = (c, re) => [...c.matchAll(re)].map((x) => x[1]);
  assert.deepEqual(calls(nat, /oe_ui_(list_create|list_add_text|list_add_button|tabview_create|tabview_add_tab)\(/g),
    calls(lv, /lv_(list_create|list_add_text|list_add_button|tabview_create|tabview_add_tab)\(/g), 'same composite calls, same order');
});

test('S77 native: shared cascades, look sites survive event handlers, bound looks re-run the cascade', () => {
  const r = native(`<oe-project name="t"><theme><look name="b" bg="#111" bg.pressed="#222" text-color.pressed="#000"/><state-var name="k" type="color" v="#333"/></theme>
    <page name="p"><button look="b" text="A"><on tap="set:k=#444"/></button><button look="b" text="B"/><button look="b" border-color="{k}"/></page></oe-project>`);
  const c = r.files['t_gen.c'];
  assert.equal(c.match(/^static void t_casc_\d+\(oe_ui_obj_t \*o\)$/gm).length, 2, 'identical looks share one cascade (the bound one has its own)');
  assert.match(c, /t_on\(o0, t_ev_\d+\);/, 'handlers are attached with t_on (keeps user_data)');
  assert.match(c, /static void t_on\(oe_ui_obj_t \*o, oe_ui_event_cb_t fn\) \{ if \(o\) oe_ui_set_event_cb\(o, fn, o->user_data\); \}/);
  assert.match(c, /if \(o->child_count && o->children\[0\]->type == OE_UI_TYPE_LABEL\)/, "a button's label follows the button's state");
  const casc = /static void (t_casc_\d+)\(oe_ui_obj_t \*o\)\n\{\n[^}]*oe_ui_prop_border_color\(ctx, o, t_st\.k\)/.exec(c);
  assert.ok(casc, 'the bound property is evaluated inside the cascade');
  assert.match(c, new RegExp(`static void t_b_\\d+\\(oe_ui_obj_t \\*o, oe_ui_obj_t \\*ud\\)\\n\\{\\n    oe_ui_ctx_t \\*const ctx = t_ctx;\\n    ${casc[1]}\\(o\\);`), 'a var change re-runs the cascade');
});

test('S78 native: every example check passes against the shared goldens', { skip }, async () => {
  for (const f of findChecks(path.join(ROOT, 'examples/oe_xml'))) {
    const { check } = loadCheck(f);
    const r = await runCheck(check, { target: 'native', outDir: fs.mkdtempSync(path.join(os.tmpdir(), 'oe-s78-')) });
    assert.ok(r.passed, `${check.name}: ${r.results.filter((x) => !x.ok).map((x) => `${x.line}: ${x.msg}`).join('; ')}`);
  }
});

test('S79 native and LVGL render the same pixels on every page and language', { skip }, async () => {
  for (const ex of EXAMPLES) {
    const file = path.join(ROOT, 'examples/oe_xml', ex);
    const model = load(fs.readFileSync(file, 'utf8'), path.dirname(file));
    for (const page of model.pages.map((p) => p.name)) {
      for (const lang of model.strings ? model.strings.langs : [undefined]) {
        const [a, b] = await Promise.all(['lvgl', 'native'].map((target) => preview(model, { page, lang, ms: 1200, target })));
        const da = decodePng(a.png), db = decodePng(b.png);
        const cmp = compareRgba(da.rgba, db.rgba, da.w, da.h, 0);
        assert.equal(cmp.differing, 0, `${ex} ${page} ${lang}: ${cmp.differing} pixels differ`);
      }
    }
  }
});
