// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Phase 3 M2: the XML → C generator (S22–S31).
import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { execFileSync, spawnSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import { analyze } from '../lib/analyze.js';
import { generate, eventsStubs, cstr } from '../lib/gen.js';
import { encodePng, decodePng, PngError } from '../lib/png.js';

const here = path.dirname(fileURLToPath(import.meta.url));
const ROOT = path.join(here, '../..');
const EXAMPLE = path.join(ROOT, 'examples/oe_xml/watch/watch.xml');

const gen = (src, dir) => {
  const r = analyze(src, dir ? { file: path.join(dir, 'p.xml'), dir, root: ROOT } : {});
  const errs = r.diags.filter((d) => d.level === 'error');
  assert.deepEqual(errs, [], 'project validates');
  return generate(r.model, { target: 'lvgl' });
};
const wrap = (body, theme = '') => `<oe-project name="t"><theme>${theme}</theme><page name="p">${body}</page></oe-project>`;

const CC_FLAGS = ['-Wall', '-Wextra', '-Werror', '-DOE_LVGL_EXT_SUBJECTS=1', '-DOE_LVGL_EXT_ANIM=1', '-DOE_LVGL_EXT_TRANSLATION=1',
  '-DOE_LVGL_EXT_STYLES=1', '-DOE_UI_GRADIENTS=1', ...['tests/host_stubs', 'components/oe_hal/include', 'components/oe_co5300/include', 'components/oe_cst9217/include',
    'components/oe_gfx/include', 'components/oe_ui/include', 'components/oe_lvgl_compat/include'].map((d) => `-I${path.join(ROOT, d)}`)];
const haveClang = spawnSync('clang', ['--version']).status === 0;
/** Compile generated files against the shim headers; returns compiler output ('' = clean). */
function compile(files) {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'oe-gen-'));
  for (const [n, t] of Object.entries(files)) fs.writeFileSync(path.join(dir, n), t);
  const c = Object.keys(files).find((n) => n.endsWith('_gen.c'));
  const h = Object.keys(files).find((n) => n.endsWith('_gen.h'));
  // The .c is C (as ESP-IDF and LVGL projects build it); the header must also work from C++
  fs.writeFileSync(path.join(dir, 'use_from_cpp.cpp'), `#include "${h}"\nint main() { return 0; }\n`);
  let out = '';
  for (const [cc, std, file] of [['clang', '-std=c99', c], ['clang', '-std=c11', c], ['clang++', '-std=c++20', 'use_from_cpp.cpp']]) {
    const r = spawnSync(cc, [std, '-fsyntax-only', ...CC_FLAGS, `-I${dir}`, path.join(dir, file)], { encoding: 'utf8' });
    if (r.status !== 0) out += `${cc} ${std}:\n${r.stderr}`;
  }
  fs.rmSync(dir, { recursive: true });
  return out;
}

test('S22 generate: committed example output is current and deterministic', () => {
  for (const ex of ['watch/watch.xml', 'fitness/fitness.xml']) {
    const file = path.join(ROOT, 'examples/oe_xml', ex);
    const src = fs.readFileSync(file, 'utf8');
    const a = gen(src, path.dirname(file));
    const b = gen(src, path.dirname(file));
    assert.deepEqual(a.files, b.files, 'same XML → same bytes');
    for (const [name, text] of Object.entries(a.files)) {
      const committed = fs.readFileSync(path.join(path.dirname(file), 'gen', name), 'utf8');
      assert.equal(committed, text, `examples/oe_xml/${path.dirname(ex)}/gen/${name} is stale: run oe-studio generate examples/oe_xml/${ex}`);
    }
  }
});

test('S23 generate: the example compiles as C99 / C11 (and its header from C++20) with -Werror', { skip: !haveClang && 'clang not installed' }, () => {
  const src = fs.readFileSync(EXAMPLE, 'utf8');
  assert.equal(compile(gen(src, path.dirname(EXAMPLE)).files), '');
});

test('S24 generate: every widget, sub-element, look and binding compiles', { skip: !haveClang && 'clang not installed' }, () => {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'oe-s24-'));
  const px = Buffer.alloc(4 * 4 * 4, 0x80);
  for (let i = 3; i < px.length; i += 4) px[i] = 255;
  fs.writeFileSync(path.join(dir, 'opaque.png'), encodePng(4, 4, px));
  px[3] = 0;
  fs.writeFileSync(path.join(dir, 'alpha.png'), encodePng(4, 4, px));
  const src = `<oe-project name="ks">
    <theme>
      <value name="c" type="color" v="#123456"/>
      <look name="lk" bg="$c" bg-opa="80%" bg-grad="#000" grad-dir="radial" main-stop="10" grad-stop="240" border="2" border-color="#fff"
            radius="8" pad="4" pad-row="2" pad-col="2" text-color="#eee" text-align="center" font="20" line-width="3" line-color="#f00"
            line-rounded="true" arc-width="6" arc-color="#0f0" arc-rounded="true" length="9" items.bg.checked="#333" knob.bg.pressed="#444"/>
      <state-var name="i" type="int" v="5" min="0" max="10"/><state-var name="f" type="float" v="1.5"/>
      <state-var name="b" type="bool"/><state-var name="s" type="string" v="hi"/>
      <asset name="op" file="opaque.png"/><asset name="al" file="alpha.png"/>
    </theme>
    <strings langs="en de"><s id="hello" en="Hello" de="Hallo"/></strings>
    <motion name="m1" repeat="forever"><step target="sl" prop="value" from="0" to="9" ms="300" ease="bezier(0.2,0.8,0.2,1)"/><step target="lb" prop="x" from="0" to="40" ms="200" delay="100"/></motion>
    <motion name="m2" reverse="true"><step target="ar" prop="w" from="10" to="90" ms="100"/></motion>
    <part-def name="chip"><input name="t" type="string" default="x"/><input name="n" type="int" default="3"/><input name="k" type="color" default="#fff"/><input name="on" type="bool"/>
      <build base="button" w="$n" h="40" text="$t" bg="$k" look="lk"><label id="inner" text="{s}" hidden="$on"/></build></part-def>
    <page name="p" keep="true" flow="column" main="between" cross="center" gap="4" bg="#010203">
      <on load="play:m1" unload="stop:m1"/>
      <label id="lb" text="@hello" show-if="{i > 2}" image-opa="50%" line-space="2"/>
      <label text="{fmt('%5.1f|%-3d|%x|%s|%%', f, i, i * 3, s)}"/>
      <label text="{s == 'hi' ? 'yes' : s}"/>
      <label text="{i / 0 . i % 3 . -i . abs(i - 9) . min(i, 2) . max(f, 2.5) . (b ? 1 : 0)}" checked-if="{b}" disabled-if="{!b}"/>
      <box look="lk" w="50%" h="content" scrollable="false" clickable="true" checkable="true"><label text="nested"/></box>
      <button text="{'n=' . i}" look="lk" text-color.pressed="#000">
        <on tap="inc:i; dec:i=2; inc:f=0.5; toggle:b; set:s=s . '!'; set:i={i * 2}; set:b=i > 3; play:m2; stop:m2; lang:de; call:my_cb; go:q fade-in 250; back"/>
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
      <tabview bar="bottom" bar-size="40"><tab title="A" bg="#222"><label text="a"/></tab><tab title="B"><label text="b"/></tab></tabview>
      <buttonmatrix one-checked="true"><row><key text="1" w="2" ctrl="checkable checked"/><key text="2"/></row><row><key text="3" ctrl="click-trig no-repeat hidden disabled"/></row><on change="inc:i"/></buttonmatrix>
      <spinbox digits="5" dec-at="2" min="-100" max="100" step="10" value="{i}" rollover="true" link="i"/>
      <table cols="80,60"><cell r="0" c="0" text="A" merge="true"/><cell r="1" c="1" text="{'v' . i}"/></table>
      <use part="chip" t="Go" n="90" k="#00ff00" on="true" x="center" y="10"><on tap="go:q"/></use></box>
    </page>
    <page name="q"><use part="chip"/><button text="@hello"><on tap="back"/></button></page>
  </oe-project>`;
  const r = gen(src, dir);
  fs.rmSync(dir, { recursive: true });
  assert.deepEqual(r.stubs, ['my_cb', 'other_cb']);
  const out = compile({ ...r.files });
  assert.equal(out, '', out);
  const c = r.files['ks_gen.c'];
  assert.match(c, /LV_COLOR_FORMAT_RGB565_SWAPPED/, 'opaque image is big-endian RGB565');
  assert.match(c, /LV_COLOR_FORMAT_RGB565A8/, 'alpha image keeps an alpha plane');
  assert.match(c, /LV_ANIM_REPEAT_INFINITE/, 'repeating motion uses per-step anims');
  assert.match(c, /lv_anim_timeline_set_reverse/, 'one-shot reverse motion uses a timeline');
  assert.match(c, /ks_clamp\(/, 'int vars with a range are clamped');
  assert.match(c, /"%5\.1f\|%-3ld\|%lx\|%s\|%%"/, 'fmt() conversions get the l modifier');
});

test('S25 generate: expression semantics (division by zero, integer overflow, string compare)', () => {
  const c = gen(wrap('<label text="{i / j . i % j . i * 2147483647}"/><label show-if="{s == \'x\'}"/>',
    '<state-var name="i" type="int"/><state-var name="j" type="int"/><state-var name="s" type="string"/>')).files['t_gen.c'];
  assert.match(c, /static int32_t t_div\(int32_t a, int32_t b\) \{ return \(b == 0 \|\| \(a == INT32_MIN && b == -1\)\) \? 0 : a \/ b; \}/);
  assert.match(c, /t_mod\(/);
  assert.match(c, /\(int64_t\)lv_subject_get_int\(&t_vars\.i\) \* \(int64_t\)/, 'products are computed in 64 bits');
  assert.match(c, /strcmp\(lv_subject_get_string\(&t_vars\.s\), "x"\) == 0/);
});

test('S26 generate: constant expressions fold; no observer for them', () => {
  const r = gen(wrap('<label text="{1 + 2 . \'x\'}"/><slider value="{3 * 4}"/><label show-if="{1 > 2}"/>'));
  assert.equal(r.stats.observers, 0);
  assert.match(r.files['t_gen.c'], /lv_label_set_text\(o0, "3x"\);/);
  assert.match(r.files['t_gen.c'], /lv_slider_set_value\(o1, \(int32_t\)\(12\), LV_ANIM_OFF\);/);
  assert.match(r.files['t_gen.c'], /lv_obj_add_flag\(o2, LV_OBJ_FLAG_HIDDEN\);/);
});

test('S27 generate: one observer per variable an expression reads', () => {
  const r = gen(wrap('<label text="{a . b . a}"/>', '<state-var name="a" type="int"/><state-var name="b" type="int"/>'));
  assert.equal(r.stats.observers, 2);
  assert.equal((r.files['t_gen.c'].match(/lv_subject_add_observer_obj/g) || []).length, 2);
});

test('S28 generate: C string literals are escaped', () => {
  assert.equal(cstr('a"b\\c?\n\t\x01é'), '"a\\"b\\\\c\\?\\n\\t\\001é"');
  const c = gen(wrap('<label text="say &quot;hi&quot; ??= */ /*"/>')).files['t_gen.c'];
  assert.match(c, /"say \\"hi\\" \\\?\\\?= \*\/ \/\*"/);
});

test('S29 generate: events file gets stubs once, then only new ones', () => {
  const first = eventsStubs('t', ['a_cb', 'b_cb']);
  assert.match(first, /void a_cb\(lv_event_t \*e\)/);
  const edited = first.replace('(void)e;\n}', '(void)e;\n    do_things();\n}');
  assert.equal(eventsStubs('t', ['a_cb', 'b_cb'], edited), edited, 'no change when every callback exists');
  const grown = eventsStubs('t', ['a_cb', 'b_cb', 'c_cb'], edited);
  assert.ok(grown.startsWith(edited) && /void c_cb\(lv_event_t \*e\)/.test(grown), 'appends only the new stub');
});

test('S30 png: round trip, formats and hostile input', () => {
  const px = Buffer.from([255, 0, 0, 255, 0, 255, 0, 128, 0, 0, 255, 0, 10, 20, 30, 255]);
  const d = decodePng(encodePng(2, 2, px));
  assert.deepEqual([d.w, d.h, d.hasAlpha], [2, 2, true]);
  assert.deepEqual([...d.rgba], [...px]);
  const rgb = decodePng(encodePng(2, 1, Buffer.from([1, 2, 3, 4, 5, 6]), 3));
  assert.deepEqual([...rgb.rgba], [1, 2, 3, 255, 4, 5, 6, 255]);
  const good = encodePng(2, 2, px);
  assert.throws(() => decodePng(Buffer.from('GIF89a')), PngError);
  assert.throws(() => decodePng(good.subarray(0, 30)), PngError);
  const badCrc = Buffer.from(good); badCrc[20] ^= 0xff;
  assert.throws(() => decodePng(badCrc), /CRC/);
  const huge = Buffer.from(good); huge.writeUInt32BE(100000, 16);
  // Fix the IHDR CRC so the size check (not the CRC) rejects it
  const crc = (b) => { let c = 0xffffffff; for (const x of b) { c ^= x; for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1; } return (c ^ 0xffffffff) >>> 0; };
  huge.writeUInt32BE(crc(huge.subarray(12, 29)), 29);
  assert.throws(() => decodePng(huge), /at most 2048/);
  let seed = 7;
  for (let k = 0; k < 300; k++) {
    const b = Buffer.from(good);
    for (let m = 0; m < 4; m++) { seed = (seed * 1103515245 + 12345) & 0x7fffffff; b[8 + (seed % (b.length - 8))] = seed & 0xff; }
    try { decodePng(b); } catch (e) { assert.ok(e instanceof PngError, `only PngError escapes (${e.message})`); }
  }
});

test('S31 cli: generate writes the files, the events stubs and a summary', () => {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'oe-s31-'));
  fs.writeFileSync(path.join(dir, 'app.xml'), wrap('<button text="x"><on tap="call:hello_cb"/></button>').replace('name="t"', 'name="app"'));
  const cli = path.join(here, '../bin/oe-studio.js');
  const out = execFileSync('node', [cli, 'generate', path.join(dir, 'app.xml')], { encoding: 'utf8', stdio: ['ignore', 'pipe', 'pipe'] });
  void out;
  const files = fs.readdirSync(path.join(dir, 'gen')).sort();
  assert.deepEqual(files, ['app_events.c', 'app_gen.c', 'app_gen.h']);
  assert.match(fs.readFileSync(path.join(dir, 'gen', 'app_gen.h'), 'utf8'), /void hello_cb\(const oe_ui_event_t \*e\);/);
  const bad = spawnSync('node', [cli, 'generate', path.join(dir, 'missing.xml')], { encoding: 'utf8' });
  assert.equal(bad.status, 2);
  fs.writeFileSync(path.join(dir, 'broken.xml'), '<oe-project name="x"><page name="p"><nope/></page></oe-project>');
  const inv = spawnSync('node', [cli, 'generate', path.join(dir, 'broken.xml')], { encoding: 'utf8' });
  assert.equal(inv.status, 1);
  assert.match(inv.stderr, /broken\.xml:1:\d+: error: unknown widget <nope>/);
  fs.rmSync(dir, { recursive: true });
});
