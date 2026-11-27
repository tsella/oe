// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Phase 3 M4: workspace, versioning and the HTTP API (S38–S47).
import { test, before, after } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import http from 'node:http';
import { fileURLToPath } from 'node:url';
import { Workspace, setRootVersion } from '../lib/workspace.js';
import { createStudioServer } from '../lib/server.js';
import { resolve as resolveRef, apply as applyOps } from '../lib/edit.js';
import { parseXml, serializeXml } from '../lib/xml.js';
import { unifiedDiff } from '../lib/diff.js';

const here = path.dirname(fileURLToPath(import.meta.url));
const EXAMPLE = path.join(here, '../../examples/oe_xml/watch/watch.xml');

let dir, studio, base, token;
const api = async (method, route, body, { auth = true, headers = {} } = {}) => {
  const res = await fetch(`${base}${route}`, {
    method, headers: { ...(auth ? { Authorization: `Bearer ${token}` } : {}), ...(body ? { 'Content-Type': 'application/json' } : {}), ...headers },
    body: body ? JSON.stringify(body) : undefined,
  });
  const type = res.headers.get('content-type') || '';
  return { status: res.status, body: type.includes('json') ? await res.json() : Buffer.from(await res.arrayBuffer()) };
};

before(async () => {
  dir = fs.mkdtempSync(path.join(fs.realpathSync(os.tmpdir()), 'oe-ws-'));
  fs.mkdirSync(path.join(dir, 'watch'));
  fs.writeFileSync(path.join(dir, 'watch', 'watch.xml'), fs.readFileSync(EXAMPLE, 'utf8'));
  fs.writeFileSync(path.join(dir, 'other.xml'), '<not-a-project/>');
  studio = createStudioServer({ dir, port: 0, quiet: true });
  const { port } = await studio.listen();
  base = `http://127.0.0.1:${port}`;
  token = studio.token;
});
after(async () => {
  await studio.close();
  fs.rmSync(dir, { recursive: true, force: true });
});

test('S38 edit: node references and operations', () => {
  const src = '<oe-project name="t"><page name="p"><label id="a" text="x"/><box><button id="b"/></box></page><page name="q"/></oe-project>';
  let root = parseXml(src);
  assert.equal(resolveRef(root, '0/1/0').name, 'button');
  assert.equal(resolveRef(root, { id: 'b' }).name, 'button');
  assert.equal(resolveRef(root, { page: 'q' }).name, 'page');
  assert.equal(resolveRef(root, { line: 1, col: 37 }).name, 'label');
  assert.throws(() => resolveRef(root, '0/9'), /does not exist/);
  root = applyOps(root, [
    { op: 'set', node: { id: 'a' }, attr: 'text', value: 'hi' },
    { op: 'set', node: { id: 'a' }, attr: 'x', value: 10 },
    { op: 'add', parent: { page: 'q' }, xml: '<slider id="s"/>' },
    { op: 'move', node: { id: 'b' }, parent: { page: 'q' }, index: 0 },
    { op: 'remove', node: '0/1' },
    { op: 'replace', node: { id: 's' }, xml: '<arc id="s2"/>' },
    { op: 'set', node: { id: 'a' }, attr: 'x', value: null },
  ]);
  assert.equal(serializeXml(root).split('\n').slice(1).join('\n'),
    '<oe-project name="t">\n  <page name="p">\n    <label id="a" text="hi"/>\n  </page>\n  <page name="q">\n    <button id="b"/>\n    <arc id="s2"/>\n  </page>\n</oe-project>\n');
  assert.throws(() => applyOps(root, [{ op: 'move', node: { page: 'p' }, parent: { id: 'a' } }]), /into itself/);
  assert.throws(() => applyOps(root, [{ op: 'add', parent: '', xml: '<a><b></a>' }]), /xml:/);
  assert.throws(() => applyOps(root, [{ op: 'set', node: '', attr: 'bad name', value: 1 }]), /bad attribute/);
  assert.throws(() => applyOps(root, [{ op: 'explode' }]), /unknown op/);
});

test('S39 diff: unified hunks', () => {
  assert.equal(unifiedDiff('a\nb\nc', 'a\nb\nc'), '');
  const d = unifiedDiff('a\nb\nc\nd', 'a\nB\nc\nd\ne', { from: 'x', to: 'y', context: 1 });
  assert.match(d, /^--- x\n\+\+\+ y\n@@ -1,4 \+1,5 @@\n a\n-b\n\+B\n c\n d\n\+e\n$/);
  assert.equal(setRootVersion('<oe-project name="a">', 3, '0.6.0'), '<oe-project version="3" studio-version="0.6.0" name="a">');
  assert.equal(setRootVersion("<oe-project version='1' name=\"a\">", 4, '0.6.0'), '<oe-project version="4" studio-version="0.6.0" name="a">');
  assert.equal(setRootVersion('<oe-project version="1" studio-version="0.5.0" name="a">', 2, '0.6.0'), '<oe-project version="2" studio-version="0.6.0" name="a">');
});

test('S40 workspace: paths stay inside the workspace', () => {
  const ws = new Workspace(dir);
  for (const bad of ['../x.xml', '/etc/passwd.xml', 'watch/../../x.xml', 'a.txt', '', '.oe-history/watch/1.xml', 'a\0.xml']) assert.throws(() => ws.file(bad), undefined, bad);
  fs.symlinkSync(os.tmpdir(), path.join(dir, 'escape'));
  assert.throws(() => ws.file('escape/x.xml', { mustExist: false }), /outside the workspace/);
  fs.unlinkSync(path.join(dir, 'escape'));
  assert.deepEqual(ws.list().map((p) => p.path), ['watch/watch.xml'], 'only <oe-project> files are listed');
});

test('S41 api: auth, host and origin checks', async () => {
  assert.equal((await api('GET', '/api/projects', null, { auth: false })).status, 401);
  assert.equal((await api('GET', '/api/projects', null, { auth: false, headers: { Authorization: 'Bearer nope' } })).status, 401);
  assert.equal((await api('GET', `/api/projects?token=${token}`, null, { auth: false })).status, 401);
  assert.equal((await api('GET', '/api/projects', null, { headers: { Origin: 'http://evil.example' } })).status, 403);
  const port = new URL(base).port;
  const viaHost = await new Promise((resolve) => {
    http.get({ host: '127.0.0.1', port, path: '/api/projects', headers: { Host: `evil.example:${port}`, Authorization: `Bearer ${token}` } }, (res) => { res.resume(); resolve(res.statusCode); });
  });
  assert.equal(viaHost, 421, 'DNS-rebinding guard');
  assert.equal((await api('GET', '/api/project?path=../../etc/passwd.xml')).status, 400);
  assert.equal((await api('GET', '/api/nothing')).status, 404);
});

test('S42 api: open, edit, undo / redo and revisions', async () => {
  const p = 'watch/watch.xml';
  const open = await api('GET', `/api/project?path=${p}`);
  assert.equal(open.status, 200);
  assert.deepEqual(open.body.pages, ['home', 'settings']);
  assert.equal(open.body.dirty, false);
  const rev0 = open.body.rev;
  const e1 = await api('POST', '/api/edit', { path: p, rev: rev0, ops: [{ op: 'set', node: { id: 'home_title' }, attr: 'y', value: 80 }] });
  assert.equal(e1.status, 200);
  assert.equal(e1.body.rev, rev0 + 1);
  assert.ok(e1.body.dirty && /id="home_title" x="center" y="80"/.test(e1.body.text));
  const stale = await api('POST', '/api/edit', { path: p, rev: rev0, ops: [{ op: 'remove', node: { id: 'home_title' } }] });
  assert.equal(stale.status, 409, 'an edit from an old revision is refused');
  assert.equal(stale.body.rev, rev0 + 1);
  const bad = await api('POST', '/api/edit', { path: p, ops: [{ op: 'set', node: { id: 'home_title' }, attr: 'y', value: 'up' }] });
  assert.equal(bad.status, 200, 'an invalid value is saved in the working copy');
  assert.ok(bad.body.diags.some((d) => d.level === 'error' && d.code === 'type'), 'and reported');
  const u = await api('POST', '/api/undo', { path: p });
  assert.ok(/y="80"/.test(u.body.text) && u.body.canRedo);
  const r = await api('POST', '/api/redo', { path: p });
  assert.ok(/y="up"/.test(r.body.text));
  await api('POST', '/api/undo', { path: p });
  const t = await api('POST', '/api/text', { path: p, text: '<oe-project name="w"><page name="p">' });
  assert.ok(t.body.diags.some((d) => d.code === 'xml'), 'ill-formed text is kept and reported');
  const blocked = await api('POST', '/api/edit', { path: p, ops: [{ op: 'set', node: '', attr: 'a', value: 1 }] });
  assert.equal(blocked.status, 400, 'structured edits need well-formed text');
  await api('POST', '/api/undo', { path: p });
});

test('S43 api: versioned saves, history, diff and restore', async () => {
  const p = 'watch/watch.xml';
  const s1 = await api('POST', '/api/save', { path: p, message: 'title lower' });
  assert.equal(s1.status, 200);
  assert.equal(s1.body.version, 2, 'the example was version 1');
  assert.match(fs.readFileSync(path.join(dir, p), 'utf8'), /<oe-project name="watch" version="2" studio-version="\d+\.\d+\.\d+" start="home">/);
  assert.ok(fs.existsSync(path.join(dir, 'watch/.oe-history/watch/2.xml')));
  const e = await api('POST', '/api/edit', { path: p, ops: [{ op: 'set', node: { id: 'home_title' }, attr: 'y', value: 90 }] });
  const stale = await api('POST', '/api/save', { path: p, baseVersion: 1 });
  assert.equal(stale.status, 409);
  assert.equal(stale.body.version, 2);
  void e;
  const s2 = await api('POST', '/api/save', { path: p, message: 'lower again', baseVersion: 2 });
  assert.equal(s2.body.version, 3);
  const h = await api('GET', `/api/history?path=${p}`);
  assert.deepEqual(h.body.history.map((x) => [x.n, x.message]), [[3, 'lower again'], [2, 'title lower']]);
  const d = await api('GET', `/api/diff?path=${p}&a=2&b=3`);
  assert.match(d.body.diff, /-.*version="2"[\s\S]*\+.*version="3"[\s\S]*-.*y="80"[\s\S]*\+.*y="90"/);
  const r = await api('POST', '/api/restore', { path: p, n: 2 });
  assert.ok(/y="80"/.test(r.body.text) && /version="3"/.test(r.body.text) && r.body.dirty, 'restore loads v2 into the working copy');
  const s3 = await api('POST', '/api/save', { path: p, message: 'back to 2' });
  assert.equal(s3.body.version, 4);
  // A second workspace (another process) sees the saved version and refuses stale saves
  const other = new Workspace(dir);
  other.edit(p, [{ op: 'set', node: { id: 'home_title' }, attr: 'y', value: 1 }]);
  await api('POST', '/api/edit', { path: p, ops: [{ op: 'set', node: { id: 'home_title' }, attr: 'y', value: 2 }] });
  await api('POST', '/api/save', { path: p });
  assert.throws(() => other.save(p), /was saved since/);
});

test('S44 api: create, validate, generate and export', async () => {
  const c = await api('POST', '/api/projects', { path: 'new/app.xml' });
  assert.equal(c.status, 200);
  assert.equal(c.body.version, 1);
  assert.equal((await api('POST', '/api/projects', { path: 'new/app.xml' })).status, 409);
  const list = await api('GET', '/api/projects');
  assert.deepEqual(list.body.projects.map((x) => x.path), ['new/app.xml', 'watch/watch.xml']);
  const v = await api('GET', '/api/validate?path=new/app.xml');
  assert.deepEqual(v.body.diags, []);
  const g = await api('POST', '/api/generate', { path: 'new/app.xml' });
  assert.deepEqual(g.body.files, ['app_gen.h', 'app_gen.c']);
  assert.ok(fs.existsSync(path.join(dir, 'new/gen/app_gen.c')));
  assert.equal((await api('POST', '/api/generate', { path: 'new/app.xml', out: '../x' })).status, 400);
  const x = await api('GET', '/api/export?path=new/app.xml');
  assert.ok(x.body.files['app_gen.c'].includes('app_init'));
  await api('POST', '/api/text', { path: 'new/app.xml', text: '<oe-project name="app"><page name="p"><nope/></page></oe-project>' });
  const bad = await api('POST', '/api/generate', { path: 'new/app.xml' });
  assert.equal(bad.status, 422);
  assert.ok(bad.body.diags.length);
  await api('POST', '/api/revert', { path: 'new/app.xml' });
});

test('S45 api: change events stream to every client', async () => {
  const ctrl = new AbortController();
  const res = await fetch(`${base}/api/events?token=${token}`, { signal: ctrl.signal });
  const reader = res.body.getReader();
  const got = [];
  const reading = (async () => {
    let buf = '';
    for (;;) {
      const { value, done } = await reader.read();
      if (done) break;
      buf += Buffer.from(value).toString();
      for (const m of buf.matchAll(/event: change\ndata: (.*)\n\n/g)) got.push(JSON.parse(m[1]));
      buf = buf.slice(buf.lastIndexOf('\n\n') + 2);
      if (got.length >= 2) break;
    }
  })();
  await api('POST', '/api/edit', { path: 'new/app.xml', ops: [{ op: 'set', node: { page: 'home' }, attr: 'keep', value: 'false' }] });
  await api('POST', '/api/save', { path: 'new/app.xml', message: 'x' });
  await Promise.race([reading, new Promise((r) => setTimeout(r, 3000))]);
  ctrl.abort();
  assert.deepEqual(got.map((g) => [g.path, g.why]), [['new/app.xml', 'edit'], ['new/app.xml', 'save']]);
  assert.equal(got[1].version, 2);
});

test('S46 api: preview over HTTP (PNG and JSON)', { skip: (await import('node:child_process')).spawnSync('clang++', ['--version']).status !== 0 && 'clang++ not installed' }, async () => {
  const png = await api('GET', '/api/preview?path=new/app.xml');
  assert.equal(png.status, 200);
  assert.equal(png.body.subarray(1, 4).toString(), 'PNG');
  const js = await api('GET', '/api/preview?path=watch/watch.xml&page=settings&set.dnd=1&format=json');
  assert.equal(js.body.page, 'settings');
  assert.ok(js.body.rects.some((r) => r.type === 'roller') && js.body.png.length > 1000);
  assert.equal((await api('GET', '/api/preview?path=watch/watch.xml&page=zzz')).status, 500);
});

test('S47 web: static files are served with a CSP; traversal is refused', async () => {
  const idx = await fetch(`${base}/`);
  if (idx.status === 200) assert.match(idx.headers.get('content-security-policy') || '', /default-src 'self'/);
  assert.equal((await fetch(`${base}/..%2fpackage.json`)).status, 404);
  assert.equal((await fetch(`${base}/%2e%2e/lib/server.js`)).status, 404);
});

test('S48 web: the studio page loads its script and styles, with no inline script', async () => {
  const html = await (await fetch(`${base}/`)).text();
  assert.match(html, /<script type="module" src="studio\.js"><\/script>/);
  assert.ok(!/<script(?![^>]*\bsrc=)[^>]*>/.test(html), 'no inline <script> (the CSP forbids it)');
  assert.ok(!/\son[a-z]+=/.test(html), 'no inline event handlers');
  const js = await fetch(`${base}/studio.js`);
  assert.equal(js.status, 200);
  assert.match(js.headers.get('content-type'), /javascript/);
  const css = await fetch(`${base}/studio.css`);
  assert.match(css.headers.get('content-type'), /css/);
  const { spawnSync } = await import('node:child_process');
  const check = spawnSync(process.execPath, ['--check', path.join(here, '../web/studio.js')], { encoding: 'utf8' });
  assert.equal(check.status, 0, check.stderr);
});
