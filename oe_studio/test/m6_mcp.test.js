// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Phase 3 M6: MCP server over stdio (S49–S54).
import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawn, spawnSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import { createStudioServer, lockFile } from '../lib/server.js';

const here = path.dirname(fileURLToPath(import.meta.url));
const CLI = path.join(here, '../bin/oe-studio.js');
const EXAMPLE = path.join(here, '../../examples/oe_xml/watch/watch.xml');
const haveClang = spawnSync('clang++', ['--version']).status === 0;

function workspace() {
  const dir = fs.mkdtempSync(path.join(fs.realpathSync(os.tmpdir()), 'oe-mcp-'));
  fs.mkdirSync(path.join(dir, 'watch'));
  fs.writeFileSync(path.join(dir, 'watch', 'watch.xml'), fs.readFileSync(EXAMPLE, 'utf8'));
  return dir;
}

/** A spawned `oe-studio mcp` with a request() helper. */
function client(dir) {
  const p = spawn(process.execPath, [CLI, 'mcp', dir], { stdio: ['pipe', 'pipe', 'pipe'] });
  let buf = '';
  const waiting = new Map();
  const loose = [];
  p.stdout.setEncoding('utf8');
  p.stdout.on('data', (d) => {
    buf += d;
    let nl;
    while ((nl = buf.indexOf('\n')) >= 0) {
      const m = JSON.parse(buf.slice(0, nl));
      buf = buf.slice(nl + 1);
      if (waiting.has(m.id)) { waiting.get(m.id)(m); waiting.delete(m.id); } else loose.push(m);
    }
  });
  let id = 0;
  return {
    loose,
    raw: (line) => p.stdin.write(`${line}\n`),
    request(method, params) {
      const mid = ++id;
      p.stdin.write(`${JSON.stringify({ jsonrpc: '2.0', id: mid, method, params })}\n`);
      return new Promise((resolve, reject) => {
        const t = setTimeout(() => reject(new Error(`timeout: ${method}`)), 120000);
        waiting.set(mid, (m) => { clearTimeout(t); resolve(m); });
      });
    },
    notify: (method, params) => p.stdin.write(`${JSON.stringify({ jsonrpc: '2.0', method, params })}\n`),
    async call(name, args) {
      const m = await this.request('tools/call', { name, arguments: args });
      return m.result;
    },
    close: () => p.kill(),
  };
}
const json = (r) => JSON.parse(r.content[0].text);

test('S49 mcp: initialize, tools/list and protocol errors', async () => {
  const dir = workspace();
  const c = client(dir);
  try {
    const init = await c.request('initialize', { protocolVersion: '2025-06-18', capabilities: {}, clientInfo: { name: 't', version: '1' } });
    assert.equal(init.result.protocolVersion, '2025-06-18');
    assert.equal(init.result.serverInfo.name, 'oe-studio');
    assert.ok(init.result.capabilities.tools);
    c.notify('notifications/initialized');
    const old = await c.request('initialize', { protocolVersion: '1999-01-01' });
    assert.equal(old.result.protocolVersion, '2025-06-18', 'unknown versions get the newest supported');
    const list = await c.request('tools/list');
    const names = list.result.tools.map((t) => t.name);
    for (const n of ['get_project', 'edit', 'save', 'preview', 'generate', 'history', 'diff', 'dialect_reference']) assert.ok(names.includes(n), n);
    for (const t of list.result.tools) assert.equal(t.inputSchema.type, 'object', t.name);
    assert.equal((await c.request('nope/method')).error.code, -32601);
    assert.equal((await c.request('tools/call', { name: 'explode' })).error.code, -32602);
    c.raw('{not json');
    await new Promise((r) => setTimeout(r, 200));
    assert.ok(c.loose.some((m) => m.error?.code === -32700), 'parse error reported');
    assert.ok((await c.request('ping')).result, 'still serving after bad input');
  } finally { c.close(); fs.rmSync(dir, { recursive: true, force: true }); }
});

test('S50 mcp: read, edit, validate, undo and save a project', async () => {
  const dir = workspace();
  const c = client(dir);
  try {
    await c.request('initialize', {});
    const list = json(await c.call('list_projects', {}));
    assert.deepEqual(list.projects.map((p) => p.path), ['watch/watch.xml']);
    const st = json(await c.call('get_project', { path: 'watch/watch.xml' }));
    assert.ok(st.text.includes('<oe-project') && st.pages.length === 2 && !('outline' in st));
    const e = json(await c.call('edit', { path: 'watch/watch.xml', rev: st.rev, ops: [{ op: 'add', parent: { page: 'home' }, xml: '<switch id="sw" x="center" y="250" link="dnd"/>' }] }));
    assert.equal(e.rev, st.rev + 1);
    assert.ok(e.dirty && e.text.includes('id="sw"'));
    const stale = await c.call('edit', { path: 'watch/watch.xml', rev: st.rev, ops: [{ op: 'remove', node: { id: 'sw' } }] });
    assert.equal(stale.isError, true);
    assert.match(stale.content[0].text, /changed/);
    const bad = json(await c.call('edit', { path: 'watch/watch.xml', ops: [{ op: 'set', node: { id: 'sw' }, attr: 'link', value: 'nope' }] }));
    assert.ok(bad.diags.some((d) => d.code === 'undefined-var'));
    const v = json(await c.call('validate', { path: 'watch/watch.xml' }));
    assert.ok(v.diags.length === 1);
    await c.call('undo', { path: 'watch/watch.xml' });
    const s = json(await c.call('save', { path: 'watch/watch.xml', message: 'switch from an agent' }));
    assert.equal(s.version, 2);
    const h = json(await c.call('history', { path: 'watch/watch.xml' }));
    assert.equal(h.history[0].message, 'switch from an agent');
    const d = json(await c.call('diff', { path: 'watch/watch.xml', a: 2, b: 'disk' }));
    assert.equal(d.diff, '');
    const g = json(await c.call('generate', { path: 'watch/watch.xml' }));
    assert.deepEqual(g.files, ['watch_gen.h', 'watch_gen.c']);
    const ref = await c.call('dialect_reference', {});
    assert.match(ref.content[0].text, /oe` XML Dialect v1/);
    const sw = json(await c.call('schema', { widget: 'switch' }));
    assert.equal(sw.switch.link, 'bool');
    const outside = await c.call('get_project', { path: '../../etc/passwd.xml' });
    assert.equal(outside.isError, true);
  } finally { c.close(); fs.rmSync(dir, { recursive: true, force: true }); }
});

test('S51 mcp: preview returns the rendered page as an image', { skip: !haveClang && 'clang++ not installed' }, async () => {
  const dir = workspace();
  const c = client(dir);
  try {
    await c.request('initialize', {});
    const r = await c.call('preview', { path: 'watch/watch.xml', page: 'settings', set: { dnd: 1 } });
    assert.equal(r.content[0].type, 'image');
    assert.equal(r.content[0].mimeType, 'image/png');
    assert.equal(Buffer.from(r.content[0].data, 'base64').subarray(1, 4).toString(), 'PNG');
    const meta = JSON.parse(r.content[1].text);
    assert.equal(meta.page, 'settings');
    assert.ok(meta.rects.some((x) => x.type === 'roller'));
  } finally { c.close(); fs.rmSync(dir, { recursive: true, force: true }); }
});

test('S52 mcp: with a studio running, edits go through it (live in the browser)', async () => {
  const dir = workspace();
  const studio = createStudioServer({ dir, port: 0, quiet: true });
  const { port } = await studio.listen();
  fs.mkdirSync(path.dirname(lockFile(studio.ws.root)), { recursive: true });
  fs.writeFileSync(lockFile(studio.ws.root), JSON.stringify({ url: `http://127.0.0.1:${port}`, token: studio.token, pid: process.pid }), { mode: 0o600 });
  const seen = [];
  studio.ws.on('change', (ev) => seen.push(ev.why));
  const c = client(dir);
  try {
    await c.request('initialize', {});
    json(await c.call('edit', { path: 'watch/watch.xml', ops: [{ op: 'set', node: { id: 'home_title' }, attr: 'y', value: 66 }] }));
    assert.deepEqual(seen, ['edit'], 'the server applied the edit');
    assert.match(studio.ws.get('watch/watch.xml').text, /id="home_title" x="center" y="66"/, 'and holds it in its working copy');
  } finally {
    c.close();
    await studio.close();
    fs.rmSync(dir, { recursive: true, force: true });
  }
});

test('S53 mcp: a stale lock file falls back to the in-process workspace', async () => {
  const dir = workspace();
  fs.mkdirSync(path.join(dir, '.oe-studio'));
  fs.writeFileSync(path.join(dir, '.oe-studio', 'server.json'), JSON.stringify({ url: 'http://127.0.0.1:1', token: 'x', pid: 1 }));
  const c = client(dir);
  try {
    await c.request('initialize', {});
    const st = json(await c.call('get_project', { path: 'watch/watch.xml' }));
    assert.equal(st.version, 1);
  } finally { c.close(); fs.rmSync(dir, { recursive: true, force: true }); }
});

test('S54 mcp: a lock file pointing off-host is ignored', async () => {
  const dir = workspace();
  fs.mkdirSync(path.join(dir, '.oe-studio'));
  fs.writeFileSync(path.join(dir, '.oe-studio', 'server.json'), JSON.stringify({ url: 'http://evil.example:80', token: 'x', pid: 1 }));
  const c = client(dir);
  try {
    await c.request('initialize', {});
    const st = json(await c.call('list_projects', {}));
    assert.deepEqual(st.projects.map((p) => p.path), ['watch/watch.xml']);
  } finally { c.close(); fs.rmSync(dir, { recursive: true, force: true }); }
});
