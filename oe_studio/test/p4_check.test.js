// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Phase 4: UI tests (S55–S63). Needs clang / clang++ (skipped otherwise).
import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import { loadCheck, runCheck, findChecks, compareRgba } from '../lib/check.js';
import { encodePng } from '../lib/png.js';

const here = path.dirname(fileURLToPath(import.meta.url));
const CLI = path.join(here, '../bin/oe-studio.js');
const EX = path.join(here, '../../examples/oe_xml/watch');
const skip = spawnSync('clang++', ['--version']).status !== 0 && 'clang++ not installed';

function ws() {
  const dir = fs.mkdtempSync(path.join(fs.realpathSync(os.tmpdir()), 'oe-chk-'));
  fs.copyFileSync(path.join(EX, 'watch.xml'), path.join(dir, 'watch.xml'));
  fs.mkdirSync(path.join(dir, 'tests'));
  return dir;
}
const write = (dir, name, body) => {
  const f = path.join(dir, 'tests', name);
  fs.writeFileSync(f, `<oe-check project="../watch.xml">${body}</oe-check>`);
  return f;
};

test('S55 check: validation with positions', () => {
  const dir = ws();
  const bad = [
    ['<tap/>', /needs on="id" or at/], ['<tap on="nope"/>', /no element with id 'nope'/], ['<tap on="vol_slider:middle"/>', /unknown anchor/],
    ['<expect var="zz" value="1"/>', /no state var 'zz'/], ['<expect on="mood"/>', /checks text, value or shown/], ['<expect var="volume" page="home"/>', /one of var, on or page/],
    ['<go page="nowhere"/>', /no page 'nowhere'/], ['<lang id="fr"/>', /not one of the project's languages/], ['<wait ms="x"/>', /0\.\.60000/],
    ['<snapshot name="a b"/>', /needs a name/], ['<snapshot name="a" tolerance="5"/>', /percentage/], ['<explode/>', /unknown step/], ['<tap on="nav" foo="1"/>', /no attribute 'foo'/],
    ['<snapshot name="a"/><snapshot name="a"/>', /unique/], ['', /at least one step/],
  ];
  for (const [body, re] of bad) {
    const { diags } = loadCheck(write(dir, 'x.check.xml', body));
    assert.ok(diags.some((d) => re.test(d.msg)), `${body} → ${JSON.stringify(diags.map((d) => d.msg))}`);
  }
  const { diags } = loadCheck(write(dir, 'x.check.xml', '\n  <tap on="nope"/>'));
  assert.deepEqual([diags[0].line, diags[0].col], [2, 3]);
  fs.writeFileSync(path.join(dir, 'tests', 'y.check.xml'), '<oe-check project="../missing.xml"><wait ms="1"/></oe-check>');
  assert.match(loadCheck(path.join(dir, 'tests', 'y.check.xml')).diags[0].msg, /not found/);
  fs.rmSync(dir, { recursive: true });
});

test('S56 check: actions and assertions drive the real input path', { skip }, async () => {
  const dir = ws();
  const f = write(dir, 'a.check.xml', `
    <expect var="volume" value="40"/><expect on="vol_label" text="Vol 40"/>
    <drag from="vol_slider:left" to="vol_slider:right" ms="300"/>
    <expect var="volume" value="100"/><expect on="vol_slider" value="100"/>
    <tap on="nav"/><expect page="settings"/>
    <tap on="dnd_box"/><expect var="dnd" value="true"/><expect on="dnd_box" value="true"/><expect on="mood" text="Silent"/>
    <hold on="back" ms="600"/><expect page="settings"/>
    <tap on="back"/><expect page="home"/><expect on="mood" shown="false"/>
    <go page="settings"/><expect on="mood" text="Silent" shown="true"/>
    <put var="dnd" value="false"/><expect on="mood" text="Ringing"/>
    <lang id="he"/><go page="home"/><expect on="home_title" text="בית"/>`);
  const { check, diags } = loadCheck(f);
  assert.deepEqual(diags, []);
  const r = await runCheck(check);
  assert.ok(r.passed, JSON.stringify(r.results.filter((x) => !x.ok)));
  fs.rmSync(dir, { recursive: true });
});

test('S57 check: failed assertions say what was found', { skip }, async () => {
  const dir = ws();
  const { check } = loadCheck(write(dir, 'b.check.xml', `
    <expect var="volume" value="41"/><expect on="vol_label" text="Vol 41"/><expect page="settings"/>
    <tap on="mood"/><expect on="mood" text="x"/><expect on="vol_label" value="3"/>`));
  const r = await runCheck(check);
  assert.equal(r.passed, false);
  const msgs = r.results.filter((x) => !x.ok).map((x) => x.msg);
  assert.deepEqual(msgs, [
    'volume is 40, expected 41', 'vol_label: text is "Vol 40", expected "Vol 41"', 'page is home, expected settings',
    'mood is not on the screen', "'mood' does not exist (is its page shown?)", "vol_label: 'vol_label' has no value",
  ]);
  fs.rmSync(dir, { recursive: true });
});

test('S58 check: goldens are created, matched, failed with artifacts, and updated', { skip }, async () => {
  const dir = ws();
  const f = write(dir, 'c.check.xml', '<snapshot name="home"/>');
  let r = await runCheck(loadCheck(f).check);
  assert.ok(r.passed && r.snapshots[0].written, 'first run writes the golden');
  const gold = path.join(dir, 'tests', 'golden', 'c', 'home.png');
  assert.ok(fs.existsSync(gold));
  r = await runCheck(loadCheck(f).check);
  assert.ok(r.passed && r.snapshots[0].fraction === 0, 'same render');
  write(dir, 'c.check.xml', '<put var="batt" value="3"/><snapshot name="home"/>');
  r = await runCheck(loadCheck(f).check);
  assert.equal(r.passed, false);
  assert.ok(fs.existsSync(r.snapshots[0].actual) && fs.existsSync(r.snapshots[0].diff), 'actual and diff images written');
  write(dir, 'c.check.xml', '<put var="batt" value="3"/><snapshot name="home" tolerance="50%"/>');
  assert.ok((await runCheck(loadCheck(f).check)).passed, 'a tolerance absorbs it');
  write(dir, 'c.check.xml', '<put var="batt" value="3"/><snapshot name="home"/>');
  assert.ok((await runCheck(loadCheck(f).check, { update: true })).passed, '--update rewrites');
  assert.ok((await runCheck(loadCheck(f).check)).passed, 'and then matches');
  fs.rmSync(dir, { recursive: true });
});

test('S59 compare: threshold, visible area and diff image', () => {
  const w = 4, h = 4;
  const a = Buffer.alloc(w * h * 4, 255), b = Buffer.from(a);
  b[0] = 250; // Below the threshold
  b[4] = 0;   // One pixel off
  b[8 + 3] = 0; a[8 + 3] = 0; // Both transparent: not counted
  const c = compareRgba(a, b, w, h, 8);
  assert.deepEqual([c.differing, c.total], [1, 15]);
  assert.equal(c.diffPng.subarray(1, 4).toString(), 'PNG');
});

test('S60 cli: test --all, exit codes and compare', { skip }, () => {
  const dir = ws();
  write(dir, 'ok.check.xml', '<expect var="volume" value="40"/>');
  write(dir, 'bad.check.xml', '<expect var="volume" value="1"/>');
  assert.deepEqual(findChecks(dir).map((x) => path.basename(x)), ['bad.check.xml', 'ok.check.xml']);
  const all = spawnSync(process.execPath, [CLI, 'test', '--all', dir], { encoding: 'utf8' });
  assert.equal(all.status, 1);
  assert.match(all.stdout, /✖ bad[\s\S]*✔ ok[\s\S]*1\/2 checks passed/);
  assert.match(all.stdout, /bad\.check\.xml:1:\d+ <expect> volume is 40, expected 1/);
  const one = spawnSync(process.execPath, [CLI, 'test', path.join(dir, 'tests', 'ok.check.xml')], { encoding: 'utf8' });
  assert.equal(one.status, 0);
  const px = Buffer.alloc(16, 255);
  fs.writeFileSync(path.join(dir, 'a.png'), encodePng(2, 2, px));
  px[0] = 0;
  fs.writeFileSync(path.join(dir, 'b.png'), encodePng(2, 2, px));
  const c1 = spawnSync(process.execPath, [CLI, 'compare', path.join(dir, 'a.png'), path.join(dir, 'b.png'), '--diff', path.join(dir, 'd.png')], { encoding: 'utf8' });
  assert.equal(c1.status, 1);
  assert.match(c1.stdout, /1 of 4 pixels differ \(25\.000%\)/);
  assert.ok(fs.existsSync(path.join(dir, 'd.png')));
  const c2 = spawnSync(process.execPath, [CLI, 'compare', path.join(dir, 'a.png'), path.join(dir, 'b.png'), '--tolerance', '30%'], { encoding: 'utf8' });
  assert.equal(c2.status, 0);
  fs.rmSync(dir, { recursive: true });
});

test('S61 check: the repository examples pass against their committed goldens', { skip }, () => {
  const r = spawnSync(process.execPath, [CLI, 'test', '--all', path.join(here, '../../examples/oe_xml')], { encoding: 'utf8' });
  assert.equal(r.status, 0, r.stdout + r.stderr);
});

test('S62 api + mcp: run a project\'s checks on the working copy', { skip }, async () => {
  const dir = ws();
  write(dir, 'w.check.xml', '<expect on="vol_label" text="Vol 40"/>');
  const { createStudioServer } = await import('../lib/server.js');
  const studio = createStudioServer({ dir, port: 0, quiet: true });
  const { port } = await studio.listen();
  const api = (route, body) => fetch(`http://127.0.0.1:${port}${route}`, { method: 'POST', headers: { Authorization: `Bearer ${studio.token}`, 'Content-Type': 'application/json' }, body: JSON.stringify(body) }).then((r) => r.json());
  try {
    let r = await api('/api/test', { path: 'watch.xml' });
    assert.ok(r.passed && r.checks.length === 1 && r.checks[0].file === 'tests/w.check.xml');
    // An unsaved edit is what gets tested
    await api('/api/edit', { path: 'watch.xml', ops: [{ op: 'set', node: { id: 'vol_label' }, attr: 'text', value: "{'Volume ' . volume}" }] });
    r = await api('/api/test', { path: 'watch.xml' });
    assert.equal(r.passed, false);
    assert.match(r.checks[0].results[0].msg, /text is "Volume 40"/);
    const { handle } = await import('../lib/mcp.js');
    const { Workspace } = await import('../lib/workspace.js');
    const local = new Workspace(dir);
    const res = await handle({ jsonrpc: '2.0', id: 1, method: 'tools/call', params: { name: 'run_tests', arguments: { path: 'watch.xml' } } }, { backend: async () => (await import('../lib/mcp.js')).openBackend(dir) });
    assert.ok(JSON.parse(res.result.content[0].text).checks.length === 1);
    void local;
  } finally {
    await studio.close();
    fs.rmSync(dir, { recursive: true });
  }
});

test('S63 cli: preview --watch re-renders on save', { skip }, async () => {
  const dir = ws();
  const { spawn } = await import('node:child_process');
  const out = path.join(dir, 'w.png');
  const p = spawn(process.execPath, [CLI, 'preview', path.join(dir, 'watch.xml'), '--out', out, '--watch'], { stdio: ['ignore', 'ignore', 'pipe'] });
  let err = '';
  p.stderr.on('data', (d) => { err += d; });
  const until = async (pred, ms = 60000) => { const t = Date.now(); while (!pred()) { if (Date.now() - t > ms) throw new Error(`timeout: ${err}`); await new Promise((r) => setTimeout(r, 100)); } };
  try {
    await until(() => (err.match(/w\.png: page home/g) || []).length >= 1);
    const first = fs.readFileSync(out);
    fs.writeFileSync(path.join(dir, 'watch.xml'), fs.readFileSync(path.join(dir, 'watch.xml'), 'utf8').replace('v="82"', 'v="12"'));
    await until(() => (err.match(/w\.png: page home/g) || []).length >= 2);
    assert.notDeepEqual(fs.readFileSync(out), first, 'the image changed');
  } finally {
    p.kill();
    fs.rmSync(dir, { recursive: true, force: true });
  }
});
