// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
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
import { loadCheck } from '../lib/check.js';
import { Workspace } from '../lib/workspace.js';
import { createStudioServer } from '../lib/server.js';
import { parseXml, XmlError } from '../lib/xml.js';
import { fmtSpecs, parseExpr, evalExpr, ExprError } from '../lib/expr.js';
import { parseLookAttr } from '../lib/schema.js';
import { handle as mcpHandle } from '../lib/mcp.js';

const here = path.dirname(fileURLToPath(import.meta.url));
const ROOT = path.join(here, '../..');
const haveClang = spawnSync('clang', ['--version']).status === 0;

const INC_NATIVE = [
  'tests/host_stubs', 'components/oe_hal/include', 'components/oe_co5300/include', 'components/oe_cst9217/include',
  'components/oe_gfx/include', 'components/oe_ui/include',
].map((d) => `-I${path.join(ROOT, d)}`);

const INC_LVGL = [...INC_NATIVE, `-I${path.join(ROOT, 'components/oe_lvgl_compat/include')}`];

function compileC(files, target, extraFlags = ['-DOE_UI_GRADIENTS=1']) {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), `oe-r5-${target}-`));
  for (const [n, t] of Object.entries(files)) fs.writeFileSync(path.join(dir, n), t);
  const c = Object.keys(files).find((n) => n.endsWith('_gen.c'));
  const flags = [
    '-Wall', '-Wextra', '-Werror', ...extraFlags,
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

    // Valid-format but unconnected port returns 400 BEFORE generating C
    const missing = await req('POST', '/api/flash', { path: 'app.xml', port: '/dev/cu.usbmodem999999999' });
    assert.equal(missing.status, 400);
    assert.match(missing.body.error, /not connected/i);
    assert.ok(!fs.existsSync(path.join(dir, 'gen', 'app_gen.c')), 'port check runs before generate');

    // Web UI includes Flash button and preserves strict CSP (zero inline scripts/handlers)
    const html = await req('GET', '/');
    assert.equal(html.status, 200);
    assert.match(html.body, /id="flash"/);
    assert.doesNotMatch(html.body, /<script(?![^>]*\bsrc=)[^>]*>/i);
    assert.doesNotMatch(html.body, /\son[a-z]+\s*=/i);

    // Malformed percent-encoding returns 400 instead of 500
    const badUri = await req('GET', '/%E0%A4%A');
    assert.equal(badUri.status, 400);
  } finally {
    await s.close();
    fs.rmSync(dir, { recursive: true, force: true });
  }
});

test('R4 P0-1: path traversal in loadCheck and writeTest is rejected', () => {
  const outer = fs.mkdtempSync(path.join(os.tmpdir(), 'oe-r4-p0-'));
  const wsDir = path.join(outer, 'ws');
  fs.mkdirSync(wsDir, { recursive: true });
  const secretXml = path.join(outer, 'outside.xml');
  fs.writeFileSync(secretXml, '<oe-project name="sec"><page name="home"><label text="Secret"/></page></oe-project>');
  fs.writeFileSync(path.join(wsDir, 'app.xml'), '<oe-project name="app"><page name="home"><label text="App"/></page></oe-project>');
  fs.writeFileSync(path.join(wsDir, 'other.xml'), '<oe-project name="other"><page name="home"><label text="Other"/></page></oe-project>');
  const chkFile = path.join(wsDir, 'escape.check.xml');
  fs.writeFileSync(chkFile, '<oe-check project="../outside.xml"><wait ms="10"/></oe-check>');
  try {
    // loadCheck with opts.root rejects out-of-root project path
    const res = loadCheck(chkFile, { root: wsDir });
    assert.equal(res.check, null);
    assert.ok(res.diags.some((d) => /outside the workspace/i.test(d.msg)));

    const ws = new Workspace(wsDir);
    // writeTest rejects out-of-root traversal
    assert.throws(
      () => ws.writeTest('app.xml', { name: 'esc', xml: '<oe-check project="../../outside.xml"><wait ms="10"/></oe-check>' }),
      (e) => e.status === 422 && e.diags?.some((d) => /outside the workspace/i.test(d.msg)),
    );
    // writeTest rejects targeting a different project inside the workspace
    assert.throws(
      () => ws.writeTest('app.xml', { name: 'cross', xml: '<oe-check project="../other.xml"><wait ms="10"/></oe-check>' }),
      (e) => e.status === 403 && /must target project/i.test(e.message),
    );
    // writeTest accepts a valid check targeting the same project
    const ok = ws.writeTest('app.xml', { name: 'ok', xml: '<oe-check project="../app.xml"><wait ms="10"/></oe-check>' });
    assert.equal(ok.name, 'ok');
  } finally {
    fs.rmSync(outer, { recursive: true, force: true });
  }
});

test('R4 P1 #3: Object.prototype property names (fade="toString") are rejected', () => {
  const r = analyze(`<oe-project name="proto">
    <page name="home" fade="toString">
      <box fade="constructor" look="valueOf"/>
    </page>
  </oe-project>`);
  const codes = r.diags.filter((d) => d.level === 'error').map((d) => d.code);
  assert.ok(codes.filter((c) => c === 'undefined-fade').length === 2, `expected 2 undefined-fade errors, got ${codes}`);
  assert.ok(codes.includes('undefined-look'), `expected undefined-look error, got ${codes}`);
});

test('R4 P1 #2: native codegen compiles cleanly with OE_UI_GRADIENTS=0 and emits solid fallback', { skip: !haveClang && 'clang not installed' }, () => {
  const xml = `<oe-project name="nograd">
    <theme>
      <fade name="sky" dir="ver" from="#112233" to="#445566"/>
    </theme>
    <page name="home" fade="sky">
      <box w="120" h="80" bg="#102030" bg-grad="#304050" grad-dir="ver"/>
    </page>
  </oe-project>`;
  const r = analyze(xml);
  assert.deepEqual(r.diags.filter((d) => d.level === 'error'), []);
  const nat = generate(r.model, { target: 'native' });
  const nc = nat.files['nograd_gen.c'];
  assert.match(nc, /oe_ui_prop_bg_color\(ctx, scr, OE_UI_PART_MAIN, 0, oe_ui_hex\(0x112233\)\);/);
  assert.equal(compileC(nat.files, 'native', ['-DOE_UI_GRADIENTS=0']), '');
  assert.equal(compileC(nat.files, 'native', ['-DOE_UI_GRADIENTS=1']), '');
});

test('R4 P1 #4: flash() returns 409 when already flashing', async () => {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'oe-r4-flash409-'));
  fs.writeFileSync(path.join(dir, 'app.xml'), '<oe-project name="app"><page name="home"><label text="Hi"/></page></oe-project>');
  const ws = new Workspace(dir);
  try {
    ws._flashing = true;
    await assert.rejects(
      () => ws.flash('app.xml', { port: '/dev/cu.usbmodem999999999' }),
      (e) => e.status === 409 && /already in progress/i.test(e.message),
    );
  } finally {
    ws._flashing = false;
    fs.rmSync(dir, { recursive: true, force: true });
  }
});

test('Security Bucket 3: fmt() width/precision caps are enforced cleanly', () => {
  assert.throws(() => fmtSpecs('%999999999d'), (e) => e instanceof ExprError && /width/i.test(e.message));
  assert.throws(() => fmtSpecs('%.101f'), (e) => e instanceof ExprError && /precision/i.test(e.message));
  assert.throws(() => evalExpr(parseExpr("fmt('%999999999d', 1)")), (e) => e instanceof ExprError);
  assert.throws(() => evalExpr(parseExpr("fmt('%.101f', 1.0)")), (e) => e instanceof ExprError);

  const r1 = analyze(`<oe-project name="fmtcap"><page name="home"><label text="{fmt('%999999999d', 1)}"/></page></oe-project>`);
  assert.ok(r1.diags.some((d) => d.level === 'error' && d.code === 'expr'));
  const r2 = analyze(`<oe-project name="fmtcap"><page name="home"><label text="{fmt('%.101f', 1.0)}"/></page></oe-project>`);
  assert.ok(r2.diags.some((d) => d.level === 'error' && d.code === 'expr'));
});

test('Security Bucket 3: prototype-chain names do not leak Object.prototype', async () => {
  // &toString; entity
  assert.throws(() => parseXml('<oe-project name="p"><page name="h"><label text="&toString;"/></page></oe-project>'), (e) => e instanceof XmlError && /unknown entity/i.test(e.message));

  // toString.bg look attr
  assert.equal(parseLookAttr('toString.bg'), null);
  assert.equal(parseLookAttr('bg.constructor'), null);
  assert.equal(parseLookAttr('valueOf'), null);

  // go:home constructor & toString() expr
  const r = analyze(`<oe-project name="proto2">
    <page name="home">
      <button text="{toString()}" toString.bg="#112233">
        <on tap="go:home constructor"/>
      </button>
    </page>
  </oe-project>`);
  const errs = r.diags.filter((d) => d.level === 'error');
  assert.ok(errs.some((d) => d.code === 'expr' && /unknown function 'toString'/i.test(d.msg)));
  assert.ok(errs.some((d) => d.code === 'unknown-attr' && /toString\.bg/.test(d.msg)));
  assert.ok(errs.some((d) => d.code === 'action' && /unknown animation 'constructor'/i.test(d.msg)));

  // MCP schema tool with prototype property name
  const mcpRes = await mcpHandle({ jsonrpc: '2.0', id: 1, method: 'tools/call', params: { name: 'schema', arguments: { widget: 'toString' } } }, {});
  assert.equal(mcpRes.result.isError, true);
  assert.match(mcpRes.result.content[0].text, /no widget 'toString'/i);
});

test('Security Bucket 3: deeply nested XML (>128) is rejected without stack overflow', () => {
  const depth = 140;
  const deep = `${'<box>'.repeat(depth)}${'</box>'.repeat(depth)}`;
  assert.throws(() => parseXml(deep), (e) => e instanceof XmlError && /depth/i.test(e.message));

  const r = analyze(`<oe-project name="deep"><page name="home">${deep}</page></oe-project>`);
  assert.equal(r.model, null);
  assert.ok(r.diags.some((d) => d.level === 'error' && d.code === 'xml' && /depth/i.test(d.msg)));
});

test('Security Bucket 3: generate() rejects protected SKIP_DIRS segments and symlinked _events.c', () => {
  const outer = fs.mkdtempSync(path.join(os.tmpdir(), 'oe-b3-gen-'));
  const wsDir = path.join(outer, 'ws');
  fs.mkdirSync(wsDir, { recursive: true });
  fs.writeFileSync(path.join(wsDir, 'app.xml'), '<oe-project name="app"><page name="home"><button text="Go"><on tap="call:on_go"/></button></page></oe-project>');
  const outsideFile = path.join(outer, 'secret.txt');
  fs.writeFileSync(outsideFile, 'SECRET');
  const ws = new Workspace(wsDir);
  try {
    for (const badOut of ['.git/x', '.oe-studio/x', '.oe-history/x', 'node_modules/x', 'managed_components/x']) {
      assert.throws(() => ws.generate('app.xml', { out: badOut }), (e) => e.status === 400, `out='${badOut}' must be rejected`);
    }

    // Symlinked _events.c must be rejected
    const genDir = path.join(wsDir, 'gen');
    fs.mkdirSync(genDir, { recursive: true });
    fs.symlinkSync(outsideFile, path.join(genDir, 'app_events.c'));
    assert.throws(() => ws.generate('app.xml'), (e) => e.status === 403 && /symlink/i.test(e.message));

    // deleteProject refuses non-<oe-project> XML
    fs.writeFileSync(path.join(wsDir, 'notproj.xml'), '<other-root/>');
    assert.throws(() => ws.deleteProject('notproj.xml'), (e) => e.status === 400 && /not an oe-project/i.test(e.message));
  } finally {
    fs.rmSync(outer, { recursive: true, force: true });
  }
});

test('Security Bucket 3: ?token= query auth restricted to GET /api/events only, SSE headers and CSP hardened', async () => {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'oe-b3-srv-'));
  fs.writeFileSync(path.join(dir, 'app.xml'), '<oe-project name="app"><page name="home"><label text="Hi"/></page></oe-project>');
  const s = createStudioServer({ dir, port: 0, quiet: true });
  const { port } = await s.listen();
  const base = `http://127.0.0.1:${port}`;
  try {
    // ?token= on POST must be rejected (401)
    const postTok = await fetch(`${base}/api/save?token=${encodeURIComponent(s.token)}`, {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ path: 'app.xml' }),
    });
    assert.equal(postTok.status, 401);

    // ?token= on non-events GET must be rejected (401)
    const getTok = await fetch(`${base}/api/projects?token=${encodeURIComponent(s.token)}`);
    assert.equal(getTok.status, 401);

    // GET /api/events?token= works and includes security headers
    const ctrl = new AbortController();
    const sse = await fetch(`${base}/api/events?token=${encodeURIComponent(s.token)}`, { signal: ctrl.signal });
    assert.equal(sse.status, 200);
    assert.equal(sse.headers.get('x-content-type-options'), 'nosniff');
    assert.equal(sse.headers.get('referrer-policy'), 'no-referrer');
    ctrl.abort();

    // Static page CSP includes base-uri 'none' and form-action 'self'
    const home = await fetch(`${base}/`);
    assert.equal(home.status, 200);
    const csp = home.headers.get('content-security-policy') || '';
    assert.match(csp, /base-uri 'none'/);
    assert.match(csp, /form-action 'self'/);
  } finally {
    await s.close();
    fs.rmSync(dir, { recursive: true, force: true });
  }
});
