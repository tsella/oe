// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Round 3 review & hardening regression tests (S80–S85).
import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import { analyze, hasErrors } from '../lib/analyze.js';
import { generate } from '../lib/gen.js';
import { loadCheck, runCheck } from '../lib/check.js';
import { preview } from '../lib/preview.js';
import { Workspace } from '../lib/workspace.js';
import { encodePng } from '../lib/png.js';

const here = path.dirname(fileURLToPath(import.meta.url));
const ROOT = path.resolve(here, '../..');
const CC = process.env.CC || 'clang';
const skip = spawnSync(CC, ['--version']).status !== 0 && 'clang not installed';

function compileGenerated(files, target) {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), `oe-r3-${target}-`));
  try {
    for (const [k, v] of Object.entries(files)) fs.writeFileSync(path.join(dir, k), v);
    const inc = [
      ...(target === 'lvgl' ? ['-I', path.join(ROOT, 'components/oe_lvgl_compat/include')] : []),
      '-I', path.join(ROOT, 'components/oe_ui/include'),
      '-I', path.join(ROOT, 'components/oe_gfx/include'),
      '-I', path.join(ROOT, 'components/oe_hal/include'),
      '-I', path.join(ROOT, 'components/oe_co5300/include'),
      '-I', path.join(ROOT, 'components/oe_cst9217/include'),
      '-I', path.join(ROOT, 'tools/oe_preview'),
      '-I', path.join(ROOT, 'tests/host_stubs'),
      '-I', dir,
    ];
    const defs = ['-DOE_STUDIO_PREVIEW', '-DOE_LVGL_EXT_SUBJECTS=1', '-DOE_LVGL_EXT_STYLES=1', '-DOE_LVGL_EXT_ANIM=1', '-DOE_LVGL_EXT_TRANSLATION=1', '-DOE_UI_GRADIENTS=1'];
    const cfile = Object.keys(files).find((k) => k.endsWith('.c'));
    const r = spawnSync(CC, ['-std=c11', '-Wall', '-Wextra', '-Werror', '-fsyntax-only', ...defs, ...inc, path.join(dir, cfile)], { encoding: 'utf8' });
    return r.status === 0 ? '' : r.stderr;
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
}

test('S80 gen: cross-page stateStyles, part input state look, multi-expr msgbox buttons, non-string text expr', { skip }, () => {
  const src = `<oe-project name="r3">
    <theme>
      <state-var name="n" type="int" v="7"/>
      <state-var name="f" type="float" v="2.5"/>
      <state-var name="b" type="bool" v="true"/>
      <state-var name="s" type="string" v="hi"/>
    </theme>
    <msgbox name="ask" title="{n}" text="{f}">
      <msgbox-button text="{'A' . n}"><on tap="close:ask"/></msgbox-button>
      <msgbox-button text="{'B' . f}"><on tap="close:ask"/></msgbox-button>
      <msgbox-button text="{n}"><on tap="close:ask"/></msgbox-button>
    </msgbox>
    <part-def name="pill">
      <input name="press" type="color" default="#FF0000"/>
      <build base="button" w="80" h="40" bg="#222222" bg.pressed="$press"/>
    </part-def>
    <page name="p1" keep="true">
      <button w="100" h="40" bg="#111111" bg.pressed="#AA0000" text="{n}"/>
      <label text="{f}"/>
      <label text="{b}"/>
      <use part="pill" press="#00FF00"/>
    </page>
    <page name="p2">
      <button w="100" h="40" bg="#222222" bg.pressed="#0000AA" text="{n}"/>
    </page>
  </oe-project>`;
  const an = analyze(src);
  assert.equal(hasErrors(an.diags), false, JSON.stringify(an.diags));
  for (const target of ['lvgl', 'native']) {
    const g = generate(an.model, { target });
    assert.equal(compileGenerated(g.files, target), '', `${target} compile failed`);
    if (target === 'lvgl') {
      // p1 and p2 must each get their own istyle (not collide on o0|main|pressed)
      const istyles = g.files['r3_gen.c'].match(/static lv_style_t r3_istyle_\d+;/g) || [];
      assert.equal(istyles.length, 2, 'each page button gets its own per-object state style');
    }
  }
});

test('S81 studio_get: escapes JSON quotes, backslashes and control chars on both targets', { skip }, async () => {
  const dir = fs.mkdtempSync(path.join(fs.realpathSync(os.tmpdir()), 'oe-r3-json-'));
  try {
    fs.writeFileSync(path.join(dir, 'app.xml'), `<oe-project name="js">
      <theme><state-var name="s" type="string" v="init"/></theme>
      <page name="home"><label id="lb" text="{s}"/></page>
    </oe-project>`);
    fs.mkdirSync(path.join(dir, 'tests'));
    const chk = path.join(dir, 'tests', 'esc.check.xml');
    fs.writeFileSync(chk, `<oe-check project="../app.xml">
      <put var="s" value='a"b\\c'/>
      <expect var="s" value='a"b\\c'/>
      <expect on="lb" text='a"b\\c'/>
    </oe-check>`);
    const { check, diags } = loadCheck(chk, { root: dir });
    assert.deepEqual(diags, []);
    for (const target of ['lvgl', 'native']) {
      const r = await runCheck(check, { target });
      assert.ok(r.passed, `${target}: ${JSON.stringify(r.results)}`);
    }
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
});

test('S82 check: rejects newlines in put, . / .. in names, and returns check:null on error', () => {
  const dir = fs.mkdtempSync(path.join(fs.realpathSync(os.tmpdir()), 'oe-r3-chk-'));
  try {
    fs.writeFileSync(path.join(dir, 'app.xml'), `<oe-project name="c">
      <theme><state-var name="s" type="string" v="ok"/></theme>
      <page name="home"><label id="lb" text="{s}"/></page>
    </oe-project>`);
    const writeChk = (name, xml) => {
      const f = path.join(dir, name);
      fs.writeFileSync(f, xml);
      return loadCheck(f, { root: dir });
    };
    for (const [nm, xml, re] of [
      ['nl.check.xml', '<oe-check project="app.xml"><put var="s" value="a&#10;go 0"/></oe-check>', /newlines/],
      ['dot.check.xml', '<oe-check project="app.xml" name=".."><wait ms="10"/></oe-check>', /not \. or \.\./],
      ['sdot.check.xml', '<oe-check project="app.xml"><snapshot name=".."/></oe-check>', /not \. or \.\./],
      ['bad.check.xml', '<oe-check project="app.xml"><tap on="missing"/></oe-check>', /no element with id/],
    ]) {
      const r = writeChk(nm, xml);
      assert.equal(r.check, null, `${nm} must return check: null on error`);
      assert.ok(r.diags.some((d) => re.test(d.msg)), `${nm}: ${JSON.stringify(r.diags)}`);
    }
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
});

test('S83 workspace & analyze: symlink confinement, addAsset pre-validation, and project target/vars', () => {
  const dir = fs.mkdtempSync(path.join(fs.realpathSync(os.tmpdir()), 'oe-r3-ws-'));
  const outside = fs.mkdtempSync(path.join(fs.realpathSync(os.tmpdir()), 'oe-r3-out-'));
  try {
    const px = Buffer.alloc(4 * 4 * 4, 0xff);
    const png = encodePng(4, 4, px);
    fs.writeFileSync(path.join(outside, 'secret.png'), png);
    fs.symlinkSync(path.join(outside, 'secret.png'), path.join(dir, 'escape.png'));
    fs.symlinkSync(outside, path.join(dir, 'outlink'));

    // analyze refuses symlinked asset pointing outside workspace
    const an = analyze(`<oe-project name="a"><theme><asset name="x" file="escape.png"/></theme><page name="home"/></oe-project>`, { file: path.join(dir, 'a.xml'), dir, root: dir });
    assert.ok(an.diags.some((d) => d.code === 'asset-path'));

    // Workspace state exposes target and structured vars
    fs.writeFileSync(path.join(dir, 'p.xml'), `<oe-project name="p" target="native">
      <theme>
        <state-var name="vol" type="int" v="40" min="0" max="100"/>
        <state-var name="col" type="color" v="#36D1DC"/>
      </theme>
      <page name="home"/>
    </oe-project>`);
    const ws = new Workspace(dir);
    const st = ws.get('p.xml');
    assert.equal(st.target, 'native');
    assert.deepEqual(st.vars.vol, { name: 'vol', type: 'int', init: 40, min: 0, max: 100 });
    assert.deepEqual(st.vars.col, { name: 'col', type: 'color', init: '#36D1DC' });

    // generate refuses symlinked out dir BEFORE mkdirSync
    assert.throws(() => ws.generate('p.xml', { out: 'outlink/sub' }), /outside the workspace/);
    assert.equal(fs.existsSync(path.join(outside, 'sub')), false, 'must not create directory outside workspace');

    // addAsset checks rev and XML BEFORE writing PNG
    assert.throws(() => ws.addAsset('p.xml', { name: 'ic', data: png.toString('base64'), rev: 999 }), /changed/);
    assert.equal(fs.existsSync(path.join(dir, 'assets', 'ic.png')), false, 'stale rev must not write PNG');
    ws.setText('p.xml', '<oe-project name="p"><broken');
    assert.throws(() => ws.addAsset('p.xml', { name: 'ic', data: png.toString('base64') }), /fix the XML/);
    assert.equal(fs.existsSync(path.join(dir, 'assets', 'ic.png')), false, 'broken XML must not write PNG');
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
    fs.rmSync(outside, { recursive: true, force: true });
  }
});

test('S84 preview: rejects prototype property names in set overrides', { skip }, async () => {
  const an = analyze(`<oe-project name="p"><page name="home"/></oe-project>`);
  await assert.rejects(() => preview(an.model, { set: { toString: '1' } }), /no state var 'toString'/);
});
