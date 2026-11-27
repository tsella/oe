// R5 Pro completion tests (S92–S95): <fade> gradients, DEFAULT_TARGET='native',
// and one-click device discovery / flash endpoints.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import { analyze, DEFAULT_TARGET } from '../lib/analyze.js';
import { generate } from '../lib/gen.js';
import { createStudioServer } from '../lib/server.js';

const here = path.dirname(fileURLToPath(import.meta.url));
const ROOT = path.join(here, '../../..');
const haveClang = spawnSync('clang', ['--version']).status === 0;

const INC_NATIVE = [
  'tests/host_stubs', 'components/oe_co5300/include', 'components/oe_cst9217/include',
  'components/oe_gfx/include', 'components/oe_ui/include',
].map((d) => `-I${path.join(ROOT, d)}`);

const INC_LVGL = [...INC_NATIVE, `-I${path.join(ROOT, 'components/oe_lvgl_compat/include')}`];

function compileC(files, target) {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), `oe-r5-${target}-`));
  for (const [n, t] of Object.entries(files)) fs.writeFileSync(path.join(dir, n), t);
  const c = Object.keys(files).find((n) => n.endsWith('_gen.c'));
  const flags = [
    '-Wall', '-Wextra', '-Werror', '-DOE_UI_GRADIENTS=1',
    ...(target === 'lvgl'
      ? ['-DOE_LVGL_EXT_SUBJECTS=1', '-DOE_LVGL_EXT_ANIM=1', '-DOE_LVGL_EXT_TRANSLATION=1', '-DOE_LVGL_EXT_STYLES=1', ...INC_LVGL]
      : INC_NATIVE),
    `-I${dir}`,
  ];
  let out = '';
  for (const std of ['-std=c99', '-std=c11']) {
    const r = spawnSync('clang', [std, '-fsyntax-only', ...flags, path.join(dir, c)], { encoding: 'utf8' });
    if (r.status !== 0) out += `clang ${std} (${target}):\n${r.stderr}`;
  }
  fs.rmSync(dir, { recursive: true, force: true });
  return out;
}

test('S92 fade: validation, $color tokens, and undefined-fade error', () => {
  const ok = analyze(`<oe-project name="f">
    <theme>
      <value name="top" type="color" v="#0F172A"/>
      <value name="bot" type="color" v="#1E293B"/>
      <fade name="sky" dir="ver" from="$top" to="$bot"/>
      <fade name="btn_glow" dir="hor" from="#36D1DC" to="#5B86E5"/>
      <fade name="unused_fade" from="#111" to="#222"/>
    </theme>
    <page name="home" fade="sky">
      <box w="200" h="100" fade="btn_glow"/>
      <button text="Go" fade="btn_glow"/>
    </page>
  </oe-project>`);
  assert.deepEqual(ok.diags.filter((d) => d.level === 'error'), []);
  assert.equal(ok.model.fades.sky.dir, 'ver');
  assert.equal(ok.model.fades.sky.from, 0x0f172a);
  assert.equal(ok.model.fades.sky.to, 0x1e293b);
  assert.equal(ok.model.fades.btn_glow.dir, 'hor');
  assert.equal(ok.model.fades.unused_fade.dir, 'ver', 'dir defaults to ver');

  const badRef = analyze(`<oe-project name="f">
    <page name="home" fade="missing_page_fade">
      <box fade="nope"/>
    </page>
  </oe-project>`);
  assert.deepEqual(badRef.diags.filter((d) => d.level === 'error').map((d) => d.code), ['undefined-fade', 'undefined-fade']);

  const badDir = analyze(`<oe-project name="f">
    <theme><fade name="g" dir="diagonal" from="#000" to="#fff"/></theme>
    <page name="home"><box fade="g"/></page>
  </oe-project>`);
  assert.ok(badDir.diags.some((d) => d.code === 'type'));

  const dup = analyze(`<oe-project name="f">
    <theme>
      <fade name="g" from="#000" to="#fff"/>
      <fade name="g" from="#111" to="#222"/>
    </theme>
    <page name="home"><box fade="g"/></page>
  </oe-project>`);
  assert.ok(dup.diags.some((d) => d.code === 'duplicate'));
});

test('S93 fade: C99/C11 compilation on both native and LVGL targets', { skip: !haveClang && 'clang not installed' }, () => {
  const xml = `<oe-project name="fg">
    <theme>
      <value name="c1" type="color" v="#102030"/>
      <fade name="bg_v" dir="ver" from="$c1" to="#000000"/>
      <fade name="pill_h" dir="hor" from="#36D1DC" to="#5B86E5"/>
      <fade name="never_used" dir="ver" from="#123456" to="#654321"/>
    </theme>
    <page name="home" fade="bg_v">
      <box w="220" h="120" fade="pill_h"/>
      <button text="Run" fade="pill_h"/>
    </page>
  </oe-project>`;
  const r = analyze(xml);
  assert.deepEqual(r.diags.filter((d) => d.level === 'error'), []);

  const nat = generate(r.model, { target: 'native' });
  const nc = nat.files['fg_gen.c'];
  assert.match(nc, /static const oe_ui_grad_t fg_fade_bg_v = /);
  assert.match(nc, /static const oe_ui_grad_t fg_fade_pill_h = /);
  assert.doesNotMatch(nc, /fg_fade_never_used/, 'unused <fade> is not emitted');
  assert.match(nc, /oe_ui_set_bg_grad\(ctx, scr, &fg_fade_bg_v\);/);
  assert.match(nc, /oe_ui_set_bg_grad\(ctx, o0, &fg_fade_pill_h\);/);
  assert.equal(compileC(nat.files, 'native'), '');

  const lv = generate(r.model, { target: 'lvgl' });
  const lc = lv.files['fg_gen.c'];
  assert.match(lc, /lv_obj_set_style_bg_color\(scr, lv_color_hex\(0x102030\), 0\);/);
  assert.match(lc, /lv_obj_set_style_bg_grad_color\(scr, lv_color_hex\(0x000000\), 0\);/);
  assert.match(lc, /lv_obj_set_style_bg_grad_dir\(scr, LV_GRAD_DIR_VER, 0\);/);
  assert.match(lc, /lv_obj_set_style_bg_grad_dir\(o0, LV_GRAD_DIR_HOR, 0\);/);
  assert.equal(compileC(lv.files, 'lvgl'), '');
});

test('S94 target: DEFAULT_TARGET is native while explicit target="lvgl" still works', () => {
  assert.equal(DEFAULT_TARGET, 'native');

  const implicit = analyze('<oe-project name="def"><page name="p"><label text="Hi"/></page></oe-project>');
  assert.equal(implicit.model.target, 'native');
  const nat = generate(implicit.model);
  assert.match(nat.files['def_gen.h'], /#include "oe_ui\.h"/);
  assert.match(nat.files['def_gen.c'], /oe_ui_screen_create/);

  const explicit = analyze('<oe-project name="leg" target="lvgl"><page name="p"><label text="Hi"/></page></oe-project>');
  assert.equal(explicit.model.target, 'lvgl');
  const lv = generate(explicit.model);
  assert.match(lv.files['leg_gen.h'], /#include "lvgl\.h"/);
  assert.match(lv.files['leg_gen.c'], /lv_obj_create\(NULL\)/);
});

test('S95 devices & flash: /api/devices scan, strict port validation, and Flash UI button', async () => {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'oe-s95-'));
  fs.writeFileSync(path.join(dir, 'app.xml'), '<oe-project name="app"><page name="home"><label text="Hi"/></page></oe-project>');
  const s = createStudioServer({ dir, port: 0, quiet: true });
  const { port } = await s.listen();
  const base = `http://127.0.0.1:${port}`;
  const req = async (method, urlPath, body) => {
    const r = await fetch(`${base}${urlPath}`, {
      method,
      headers: { Authorization: `Bearer ${s.token}`, ...(body ? { 'Content-Type': 'application/json' } : {}) },
      body: body ? JSON.stringify(body) : undefined,
    });
    return { status: r.status, body: (r.headers.get('content-type') || '').includes('json') ? await r.json() : await r.text() };
  };
  try {
    const devs = await req('GET', '/api/devices');
    assert.equal(devs.status, 200);
    assert.ok(Array.isArray(devs.body.devices));
    for (const d of devs.body.devices) {
      assert.match(d.port, /^\/dev\/(cu\.usbmodem|cu\.usbserial|ttyACM|ttyUSB)[A-Za-z0-9._-]+$/);
      assert.equal(d.port, `/dev/${d.label}`);
    }

    // Reject shell metacharacters and non-serial paths with 400
    for (const badPort of [
      '',
      '/dev/cu.usbmodem101; id',
      '/dev/cu.usbmodem101$(whoami)',
      '/dev/cu.usbmodem101 | cat /etc/passwd',
      '/dev/cu.usbmodem101`id`',
      '/dev/null',
      '/etc/passwd',
      '../dev/cu.usbmodem101',
      '/dev/cu.usbmodem101\nid',
    ]) {
      const r = await req('POST', '/api/flash', { path: 'app.xml', port: badPort });
      assert.equal(r.status, 400, `port '${badPort}' must be rejected with 400`);
      assert.match(r.body.error, /invalid serial port/i);
    }

    // Valid-format but unconnected port returns 400 (and still generates C cleanly)
    const missing = await req('POST', '/api/flash', { path: 'app.xml', port: '/dev/cu.usbmodem999999999' });
    assert.equal(missing.status, 400);
    assert.match(missing.body.error, /not connected/i);
    assert.ok(fs.existsSync(path.join(dir, 'gen', 'app_gen.c')), 'generate ran before port check');

    // Web UI includes Flash button and preserves strict CSP (zero inline scripts/handlers)
    const html = await req('GET', '/');
    assert.equal(html.status, 200);
    assert.match(html.body, /id="flash"/);
    assert.doesNotMatch(html.body, /<script(?![^>]*\bsrc=)[^>]*>/i);
    assert.doesNotMatch(html.body, /\son[a-z]+\s*=/i);
  } finally {
    await s.close();
    fs.rmSync(dir, { recursive: true, force: true });
  }
});
