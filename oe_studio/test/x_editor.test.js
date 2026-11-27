// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Editor additions (S69–S72): board canvases, other panel sizes, image assets.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';
import { analyze } from '../lib/analyze.js';
import { Workspace } from '../lib/workspace.js';
import { encodePng, decodePng } from '../lib/png.js';
import { preview } from '../lib/preview.js';
import { BOARDS } from '../lib/boards.js';
import { createStudioServer } from '../lib/server.js';

const skip = spawnSync('clang++', ['--version']).status !== 0 && 'clang++ not installed';
const codes = (src) => analyze(src).diags.map((d) => `${d.level}:${d.code}`);
const proj = (panel, body = '<label text="Hi" x="center" y="center"/>') => `<oe-project name="t">${panel}<page name="p">${body}</page></oe-project>`;

test('S69 boards: panel validation against the board list', () => {
  const b = BOARDS.find((x) => x.id === 'waveshare-esp32-s3-touch-lcd-1.28');
  assert.deepEqual(codes(proj(`<panel board="${b.id}" w="240" h="240" shape="round"/>`)), []);
  assert.deepEqual(codes(proj(`<panel board="${b.id}" w="466" h="466" shape="round"/>`)), ['error:board']);
  assert.deepEqual(codes(proj('<panel board="nope" w="240" h="240"/>')), ['warning:board']);
  assert.deepEqual(codes(proj('<panel w="241" h="240"/>')), ['error:panel']);
  assert.deepEqual(codes(proj('<panel w="40" h="40"/>')), ['error:panel']);
  assert.deepEqual(codes(proj('<panel w="1000" h="400"/>')), ['error:panel']);
  assert.ok(BOARDS.filter((x) => x.firmware).length >= 1 && BOARDS.every((x) => x.w % 2 === 0 && x.h % 2 === 0));
});

test('S70 preview: other panel sizes and shapes', { skip }, async () => {
  const round = analyze(proj('<panel w="240" h="240" shape="round"/>')).model;
  const r = await preview(round);
  const img = decodePng(r.png);
  assert.deepEqual([img.w, img.h], [240, 240]);
  assert.equal(img.rgba[3], 0, 'round corners are transparent');
  const rect = analyze(proj('<panel w="170" h="320" shape="rect"/>', '<label id="l" text="Tall" x="center" y="300"/>')).model;
  const q = await preview(rect);
  const im2 = decodePng(q.png);
  assert.deepEqual([im2.w, im2.h], [170, 320]);
  assert.equal(im2.rgba[3], 255, 'rect corners are opaque');
  const l = q.rects.find((o) => o.type === 'label');
  assert.ok(l && l.y === 300 && Math.abs(l.x + l.w / 2 - 85) <= 1, 'laid out in the 170×320 frame');
});

test('S71 assets: add, validate, list, serve and place', async () => {
  const dir = fs.mkdtempSync(path.join(fs.realpathSync(os.tmpdir()), 'oe-asset-'));
  fs.mkdirSync(path.join(dir, 'app'));
  fs.writeFileSync(path.join(dir, 'app', 'app.xml'), proj(''));
  const ws = new Workspace(dir);
  const png = encodePng(8, 4, Buffer.alloc(8 * 4 * 4, 200)).toString('base64');
  const st = ws.addAsset('app/app.xml', { name: 'logo', data: png });
  assert.deepEqual(st.assets, [{ name: 'logo', file: 'assets/logo.png' }]);
  assert.deepEqual([st.asset.w, st.asset.h], [8, 4]);
  assert.ok(fs.existsSync(path.join(dir, 'app', 'assets', 'logo.png')));
  assert.match(st.text, /<theme>\s*<asset name="logo" file="assets\/logo.png"\/>\s*<\/theme>/);
  assert.throws(() => ws.addAsset('app/app.xml', { name: 'logo', data: png }), /already exists/);
  assert.equal(ws.addAsset('app/app.xml', { name: 'logo', data: png, replace: true }).assets.length, 1, 'replace keeps one declaration');
  assert.throws(() => ws.addAsset('app/app.xml', { name: '9bad', data: png }), /C identifier/);
  assert.throws(() => ws.addAsset('app/app.xml', { name: 'x', data: Buffer.from('GIF89a').toString('base64') }), /not a usable PNG/);
  assert.throws(() => ws.addAsset('app/app.xml', { name: 'big', data: encodePng(1000, 10, Buffer.alloc(40000, 1)).toString('base64') }), /at most twice the panel/);
  assert.ok(ws.assetFile('app/app.xml', 'logo').subarray(1, 4).equals(Buffer.from('PNG')));
  assert.throws(() => ws.assetFile('app/app.xml', 'nope'), /no asset/);
  const placed = ws.edit('app/app.xml', [{ op: 'add', parent: { page: 'p' }, xml: '<image src="logo" x="16" y="24"/>' }]);
  assert.deepEqual(placed.diags, []);
  // A second asset goes into the existing theme
  const st2 = ws.addAsset('app/app.xml', { name: 'icon', data: png });
  assert.equal((st2.text.match(/<theme>/g) || []).length, 1);
  assert.deepEqual(st2.assets.map((a) => a.name), ['logo', 'icon']);
  // Over HTTP
  const studio = createStudioServer({ dir, port: 0, quiet: true });
  const { port } = await studio.listen();
  const H = { Authorization: `Bearer ${studio.token}`, 'Content-Type': 'application/json' };
  const b = await (await fetch(`http://127.0.0.1:${port}/api/boards`, { headers: H })).json();
  assert.ok(b.boards.length >= 4);
  const a = await fetch(`http://127.0.0.1:${port}/api/assets`, { method: 'POST', headers: H, body: JSON.stringify({ path: 'app/app.xml', name: 'web', data: png }) });
  assert.equal(a.status, 200);
  const g = await fetch(`http://127.0.0.1:${port}/api/asset?path=app/app.xml&name=web`, { headers: H });
  assert.equal(g.headers.get('content-type'), 'image/png');
  await studio.close();
  fs.rmSync(dir, { recursive: true });
});

test('S72 check: snapshots at another panel size', { skip }, async () => {
  const dir = fs.mkdtempSync(path.join(fs.realpathSync(os.tmpdir()), 'oe-s72-'));
  fs.writeFileSync(path.join(dir, 'p.xml'), proj('<panel w="240" h="240" shape="round"/>', '<button id="b" x="center" y="center" w="120" h="48" text="Go"/>'));
  fs.mkdirSync(path.join(dir, 'tests'));
  fs.writeFileSync(path.join(dir, 'tests', 's.check.xml'), '<oe-check project="../p.xml"><tap on="b"/><snapshot name="s"/></oe-check>');
  const { loadCheck, runCheck } = await import('../lib/check.js');
  const r = await runCheck(loadCheck(path.join(dir, 'tests', 's.check.xml')).check);
  assert.ok(r.passed, JSON.stringify(r.results));
  assert.equal(decodePng(fs.readFileSync(path.join(dir, 'tests', 'golden', 's', 's.png'))).w, 240);
  fs.rmSync(dir, { recursive: true });
});
