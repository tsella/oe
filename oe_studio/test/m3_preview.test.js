// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Phase 3 M3: host preview (S32–S37). Needs clang / clang++ (skipped otherwise).
import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync, execFileSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import { analyze } from '../lib/analyze.js';
import { preview } from '../lib/preview.js';
import { decodePng } from '../lib/png.js';

const here = path.dirname(fileURLToPath(import.meta.url));
const EXAMPLE = path.join(here, '../../examples/oe_xml/watch/watch.xml');
const haveClang = spawnSync('clang++', ['--version']).status === 0;
const skip = !haveClang && 'clang++ not installed';

const load = (file = EXAMPLE) => {
  const r = analyze(fs.readFileSync(file, 'utf8'), { file, dir: path.dirname(file) });
  assert.deepEqual(r.diags.filter((d) => d.level === 'error'), []);
  return r.model;
};
const px = (img, x, y) => { const o = (y * img.w + x) * 4; return [img.rgba[o], img.rgba[o + 1], img.rgba[o + 2], img.rgba[o + 3]]; };
const countColor = (img, r, pred) => {
  let n = 0;
  for (let y = r.y; y < r.y + r.h; y++) for (let x = r.x; x < r.x + r.w; x++) if (pred(px(img, x, y))) n++;
  return n;
};
const near = (c, t, tol = 24) => Math.abs(c[0] - t[0]) <= tol && Math.abs(c[1] - t[1]) <= tol && Math.abs(c[2] - t[2]) <= tol;

test('S32 preview: renders the start page with object rectangles mapped to XML lines', { skip }, async () => {
  const model = load();
  const r = await preview(model);
  const img = decodePng(r.png);
  assert.deepEqual([img.w, img.h, r.page], [466, 466, 'home']);
  assert.ok(r.pool.used === 8 && r.pool.max === 256 && !r.pool.full, 'pool use is reported (screen, 5 widgets, button + label)');
  const title = r.rects.find((o) => o.line === 38);
  assert.ok(title && title.type === 'label', 'the home_title label (watch.xml:38)');
  assert.ok(Math.abs(title.x + title.w / 2 - 233) <= 1 && title.y === 70, 'centred at y 70 after the intro motion');
  assert.ok(countColor(img, title, (c) => near(c, [0x36, 0xd1, 0xdc])) > 40, 'title drawn in the accent colour');
  const btn = r.rects.find((o) => o.line === 43 && o.type === 'button');
  assert.ok(btn && btn.w === 180 && btn.h === 56, 'the <use> instance maps to its own line');
  assert.ok(countColor(img, btn, (c) => near(c, [0x16, 0x1b, 0x26], 6)) > btn.w * btn.h * 0.6, 'pill background');
  assert.ok(countColor(img, btn, (c) => c[0] > 180 && c[1] > 180 && c[2] > 180) > 30, 'light button text');
});

test('S33 preview: corners outside the round panel are transparent', { skip }, async () => {
  const img = decodePng((await preview(load())).png);
  assert.equal(px(img, 0, 0)[3], 0);
  assert.equal(px(img, 465, 465)[3], 0);
  assert.equal(px(img, 233, 233)[3], 255);
  assert.equal(px(img, 233, 1)[3], 255, 'top of the circle is opaque');
});

test('S34 preview: page, language and state overrides change the pixels', { skip }, async () => {
  const model = load();
  const en = await preview(model, { page: 'settings' });
  const he = await preview(model, { page: 'settings', lang: 'he' });
  const t = en.rects.find((o) => o.line === 49);
  assert.ok(t, 'settings title rect');
  assert.notDeepEqual(en.rgb565, he.rgb565, 'Hebrew title differs');
  const off = decodePng((await preview(model, { page: 'settings', set: { dnd: 0 } })).png);
  const on = decodePng((await preview(model, { page: 'settings', set: { dnd: 1 } })).png);
  const mood = en.rects.find((o) => o.line === 55);
  assert.ok(mood, 'the dnd ternary label');
  const diff = countColor({ ...on, rgba: on.rgba }, mood, () => true) && (() => {
    let n = 0;
    for (let y = mood.y; y < mood.y + mood.h; y++) for (let x = mood.x; x < mood.x + mood.w; x++) if (px(on, x, y).join() !== px(off, x, y).join()) n++;
    return n;
  })();
  assert.ok(diff > 20, 'Silent vs Ringing');
  await assert.rejects(preview(model, { page: 'nope' }), /no page 'nope'/);
  await assert.rejects(preview(model, { set: { nope: 1 } }), /no state var 'nope'/);
});

test('S35 preview: identical projects reuse the cached build', { skip }, async () => {
  const model = load();
  await preview(model);
  const t0 = Date.now();
  await preview(model);
  assert.ok(Date.now() - t0 < 1500, `cached preview took ${Date.now() - t0} ms`);
});

test('S36 preview: every widget renders (no crash, objects reported)', { skip }, async () => {
  const src = fs.readFileSync(path.join(here, 'm2_generate.test.js'), 'utf8');
  const m = /const src = `(<oe-project name="ks">[\s\S]*?<\/oe-project>)`;/.exec(src);
  assert.ok(m, 'kitchen-sink project from S24');
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'oe-s36-'));
  const { encodePng } = await import('../lib/png.js');
  const pxs = Buffer.alloc(64, 0x80);
  for (let i = 3; i < 64; i += 4) pxs[i] = 255;
  fs.writeFileSync(path.join(dir, 'opaque.png'), encodePng(4, 4, pxs));
  pxs[3] = 0;
  fs.writeFileSync(path.join(dir, 'alpha.png'), encodePng(4, 4, pxs));
  const file = path.join(dir, 'ks.xml');
  fs.writeFileSync(file, m[1]);
  const model = load(file);
  for (const page of ['p', 'q']) {
    const r = await preview(model, { page, ms: 400 });
    assert.ok(!r.pool.full && r.rects.length > (page === 'p' ? 30 : 3), `${page}: ${r.rects.length} objects, pool ${r.pool.used}/${r.pool.max}`);
  }
  fs.rmSync(dir, { recursive: true });
});

test('S37 cli: preview writes a PNG and the rectangles', { skip }, () => {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'oe-s37-'));
  const cli = path.join(here, '../bin/oe-studio.js');
  execFileSync('node', [cli, 'preview', EXAMPLE, '--page', 'settings', '--set', 'dnd=1', '--out', path.join(dir, 's.png'), '--rects', path.join(dir, 's.json')], { stdio: 'pipe' });
  assert.equal(decodePng(fs.readFileSync(path.join(dir, 's.png'))).w, 466);
  assert.ok(JSON.parse(fs.readFileSync(path.join(dir, 's.json'), 'utf8')).some((o) => o.type === 'roller'));
  const bad = spawnSync('node', [cli, 'preview', EXAMPLE, '--page', 'zzz', '--out', path.join(dir, 'x.png')], { encoding: 'utf8' });
  assert.equal(bad.status, 3);
  fs.rmSync(dir, { recursive: true });
});

test('S37b preview: concurrent previews of a new project share one build', { skip }, async () => {
  const uniq = `${process.pid}-${Date.now()}`;
  const { model } = analyze(`<oe-project name="race"><page name="a"><label text="${uniq}"/></page><page name="b"><label text="b"/></page></oe-project>`);
  const rs = await Promise.all([preview(model, { page: 'a' }), preview(model, { page: 'b' }), preview(model, { page: 'a', ms: 100 }), preview(model, { page: 'b', ms: 100 })]);
  assert.deepEqual(rs.map((r) => r.page), ['a', 'b', 'a', 'b']);
});
