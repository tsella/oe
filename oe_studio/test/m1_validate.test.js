// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Phase 3 M1: parser, expressions and validator (S01–S20).
import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { parseXml, serializeXml, XmlError } from '../lib/xml.js';
import { parseExpr, typeOf, evalExpr, ExprError } from '../lib/expr.js';
import { analyze } from '../lib/analyze.js';

const here = path.dirname(fileURLToPath(import.meta.url));
const EXAMPLE = path.join(here, '../../examples/oe_xml/watch/watch.xml');

const wrap = (body, theme = '') => `<oe-project name="t"><theme>${theme}</theme>${body}</oe-project>`;
const page = (inner, theme = '') => wrap(`<page name="p">${inner}</page>`, theme);
const codes = (src, level = 'error') => analyze(src).diags.filter((d) => d.level === level).map((d) => d.code);
const first = (src) => analyze(src).diags[0];

test('S01 xml: elements, attributes, entities, comments, CDATA and positions', () => {
  const r = parseXml('<?xml version="1.0"?>\n<!-- c -->\n<a x="1 &amp; 2" y=\'&#x41;&#66;\'>\n  <b/><!-- in --><![CDATA[<raw>]]></a>');
  assert.equal(r.name, 'a');
  assert.equal(r.attrs[0].value, '1 & 2');
  assert.equal(r.attrs[1].value, 'AB');
  assert.deepEqual([r.line, r.col], [3, 1]);
  assert.deepEqual([r.children[0].line, r.children[0].col], [4, 3]);
  assert.equal(r.children[1].type, 'comment');
  assert.equal(r.children[2].text, '<raw>');
  assert.equal(r.leadingComments[0].text, ' c ');
});

test('S02 xml: malformed input fails with a line:col message', () => {
  const cases = [
    ['<a><b></a>', /closes <b>/], ['<a x=1/>', /quoted/], ['<a x="1" x="2"/>', /duplicate attribute/],
    ['<a>&nbsp;</a>', /unknown entity/], ['<a>& b</a>', /bare '&'/], ['<!DOCTYPE a><a/>', /DOCTYPE/],
    ['<a/><b/>', /after the root/], ['', /empty document/], ['<a x="<"/>', /'<' inside attribute/],
    ['<a', /unterminated|expected/], ['<a><!-- x -- y --></a>', /'--'/], ['<?xml version="1.0" encoding="latin1"?><a/>', /UTF-8/],
    ['<a b="1"c="2"/>', /whitespace/], ['<a>&#0;</a>', /character reference/],
  ];
  for (const [src, re] of cases) {
    assert.throws(() => parseXml(src), (e) => e instanceof XmlError && re.test(e.message) && e.line >= 1, src);
  }
  try { parseXml('<a>\n  <b>\n</a>'); } catch (e) { assert.deepEqual([e.line, e.col], [3, 1]); }
});

test('S03 xml: serialize round-trips (attribute order, comments, escaping)', () => {
  const src = fs.readFileSync(EXAMPLE, 'utf8');
  const t1 = parseXml(src);
  const out = serializeXml(t1);
  const t2 = parseXml(out);
  const strip = (n) => (n.type === 'element' ? { n: n.name, a: n.attrs.map((x) => [x.name, x.value]), c: n.children.map(strip) } : { t: n.type, v: (n.text || '').trim() });
  assert.deepEqual(strip(t2), strip(t1));
  assert.equal(serializeXml(t2), out, 'serialization is stable');
  const tricky = parseXml(serializeXml(parseXml('<a v="&lt;&quot;&amp;&#10;"/>')));
  assert.equal(tricky.attrs[0].value, '<"&\n');
});

test('S04 expr: precedence, associativity, types and evaluation', () => {
  const vars = { a: 'int', b: 'int', f: 'float', s: 'string', ok: 'bool' };
  const ev = (src, env) => evalExpr(parseExpr(src), env);
  assert.equal(ev('1 + 2 * 3'), 7);
  assert.equal(ev('10 - 3 - 2'), 5);
  assert.equal(ev('7 / 2'), 3, 'integer division truncates like C');
  assert.equal(ev("'v' . 1 + 2"), 'v3', '+ binds tighter than .');
  assert.equal(ev('a > 3 ? 1 : a > 1 ? 2 : 3', { a: 2 }), 2, 'ternary is right-associative');
  assert.equal(ev("fmt('%03d|%s|%.1f%%', 7, 'x', 2.25)"), '007|x|2.3%');
  assert.equal(typeOf(parseExpr('a + f'), vars), 'float');
  assert.equal(typeOf(parseExpr("s . a"), vars), 'string');
  assert.equal(typeOf(parseExpr('ok && a > b'), vars), 'bool');
  const bad = ["'x' + 1", 'a %', 'nope + 1', 'f % 2', "fmt('%d %d', a)", "fmt('%s', a)", 'max(a)', 'a ? 1 : \'x\'', 'sqrt(a)', '1a', "'open"];
  for (const src of bad) assert.throws(() => typeOf(parseExpr(src), vars), ExprError, src);
});

test('S05 analyze: the example project is clean', () => {
  const src = fs.readFileSync(EXAMPLE, 'utf8');
  const { diags, model } = analyze(src, { file: EXAMPLE, dir: path.dirname(EXAMPLE) });
  assert.deepEqual(diags, []);
  assert.equal(model.pages.length, 2);
  assert.equal(model.start, 'home');
  assert.equal(model.vars.volume.init, 40);
  assert.equal(model.looks.pill.props.find((p) => p.state === 'pressed' && p.prop === 'bg').value, 0x36d1dc);
});

test('S06 analyze: unknown elements and attributes, with suggestions', () => {
  const d = first(page('<label txet="x"/>'));
  assert.equal(d.code, 'unknown-attr');
  assert.match(d.msg, /txet/);
  assert.match(first(page('<label textalign="center"/>')).msg, /did you mean 'text-align'/);
  assert.deepEqual(codes(page('<lable/>')), ['unknown-element']);
  assert.deepEqual(codes(page('<key text="1"/>')), ['misplaced']);
  assert.deepEqual(codes(wrap('<pages name="p"/>')), ['unknown-element', 'no-pages']);
  assert.deepEqual(codes(page('<label>hello</label>')), ['text']);
});

test('S07 analyze: value types are checked', () => {
  const bad = ['<label x="10%"/>', '<label w="-3"/>', '<label bg="red"/>', '<label bg-opa="300"/>', '<slider min="a"/>', '<label hidden="yes"/>',
    '<label font="13"/>', '<line points="1,2"/>', '<dropdown options=""/>', '<label id="9x"/>', '<label id="int"/>', '<table cols="1,b"/>'];
  for (const b of bad) assert.deepEqual(codes(page(b)), ['type'], b);
  const good = ['<label x="center" y="-20" w="50%" h="content"/>', '<label bg="#abc" bg-opa="50%"/>', '<line points="0,0 10,10 20,0"/>',
    '<roller options="a|b\\|c"/>', '<label text="@@literal at"/>'];
  for (const g of good) assert.deepEqual(codes(page(g)), [], g);
  const { model } = analyze(page('<roller options="a|b\\|c"/>'));
  assert.deepEqual(model.pages[0].children[0].attrs.options, ['a', 'b|c']);
});

test('S08 analyze: $values, looks and part.prop.state selectors', () => {
  const theme = '<value name="c" type="color" v="#102030"/><value name="n" type="int" v="12"/><look name="k" items.bg.checked="$c" radius="$n"/>';
  const { diags, model } = analyze(page('<buttonmatrix look="k"/>', theme));
  assert.deepEqual(diags, []);
  assert.deepEqual(model.looks.k.props.map((p) => [p.part, p.prop, p.state, p.value]), [['items', 'bg', 'checked', 0x102030], ['main', 'radius', null, 12]]);
  assert.deepEqual(codes(page('<label bg="$nope"/>')), ['undefined-value']);
  assert.deepEqual(codes(page('<label bg="$n"/>', theme)), ['value-type']);
  assert.deepEqual(codes(page('<label look="nope"/>')), ['undefined-look']);
  assert.deepEqual(codes(page('<label/>', '<look name="k" image-opa="10"/>')), ['look-inline']);
  assert.deepEqual(codes(page('<label bg.pressed.checked="#fff"/>')), ['unknown-attr']);
});

test('S09 analyze: state vars, links and bindings', () => {
  const theme = '<state-var name="v" type="int" v="5" min="0" max="10"/><state-var name="on" type="bool"/><state-var name="s" type="string" v="x"/>';
  assert.deepEqual(codes(page('<slider link="v"/><switch link="on"/><label text="{s . v}" show-if="{v > 3}"/>', theme)), []);
  assert.deepEqual(codes(page('<slider link="s"/>', theme)), ['link-type']);
  assert.deepEqual(codes(page('<slider link="zz"/>', theme)), ['undefined-var']);
  assert.deepEqual(codes(page('<label link="v"/>', theme)), ['unknown-attr']);
  assert.deepEqual(codes(page('<label show-if="{s}"/>', theme)), ['expr-type']);
  assert.deepEqual(codes(page('<label text="{v +}"/>', theme)), ['expr']);
  assert.deepEqual(codes(page('<label/>', '<state-var name="v" type="int" v="50" max="10"/>')), ['range']);
  assert.deepEqual(codes(page('<label/>', '<state-var name="v" type="string" min="1"/>')), ['range']);
  const { model } = analyze(page('<label text="{1 + 2 . \'x\'}"/>'));
  assert.deepEqual(model.pages[0].children[0].attrs.text, { lit: '3x' }, 'constant expressions fold');
});

test('S10 analyze: event actions', () => {
  const theme = '<state-var name="v" type="int"/><state-var name="f" type="float"/><state-var name="s" type="string"/><state-var name="b" type="bool"/>';
  const ok = page('<button><on tap="set:v=v+1; inc:f=0.5; set:b=v > 2; toggle:b; set:s=\'a\' . v; call:do_it; go:p fade-in 200; back"/></button>', theme);
  assert.deepEqual(codes(ok), []);
  const bad = ['go:nowhere', 'go:p spin', 'set:zz=1', 'set:v=1.5', 'inc:s', 'toggle:s', 'play:nope', 'lang:fr', 'jump', 'set:s=v', 'go:p move-left 99999'];
  for (const b of bad) assert.ok(codes(page(`<button><on tap="${b}"/></button>`, theme)).length >= 1, b);
  assert.deepEqual(codes(page('<button><on/></button>')), ['empty']);
});

test('S11 analyze: ids are unique and references resolve', () => {
  assert.deepEqual(codes(page('<label id="a"/><label id="a"/>')), ['duplicate-id']);
  assert.deepEqual(codes(page('<textarea id="ta"/><keyboard target="ta"/>')), []);
  assert.deepEqual(codes(page('<label id="ta"/><keyboard target="ta"/>')), ['ref-kind']);
  assert.deepEqual(codes(page('<keyboard target="none"/>')), ['undefined-id']);
  assert.deepEqual(codes(wrap('<page name="p"/><page name="p"/>')), ['duplicate']);
  assert.deepEqual(codes(wrap('<page name="p"/>').replace('name="t"', 'name="t" start="q"')), ['undefined-page']);
});

test('S12 analyze: strings and translations', () => {
  const s = '<strings langs="en he"><s id="hi" en="Hi" he="שלום"/><s id="only" en="Only"/></strings>';
  const r = analyze(`<oe-project name="t">${s}<page name="p"><label text="@hi"/><button><on tap="lang:he"/></button></page></oe-project>`);
  assert.deepEqual(r.diags.map((d) => [d.level, d.code]), [['warning', 'translation-missing']]);
  assert.deepEqual(codes(`<oe-project name="t">${s}<page name="p"><label text="@nope"/></page></oe-project>`), ['undefined-string']);
  assert.deepEqual(codes(`<oe-project name="t"><strings langs="en"><s id="a" fr="x"/></strings><page name="p"/></oe-project>`), ['lang']);
  assert.deepEqual(codes(`<oe-project name="t"><strings langs="english"/><page name="p"/></oe-project>`), ['lang']);
});

test('S13 analyze: motions', () => {
  const m = (steps) => `<oe-project name="t"><motion name="m">${steps}</motion><page name="p"><slider id="s"/><label id="l"/><on load="play:m"/></page></oe-project>`;
  assert.deepEqual(codes(m('<step target="s" prop="value" from="0" to="9" ms="100" ease="bezier(.2,.8,.2,1)"/>')), []);
  assert.deepEqual(codes(m('<step target="l" prop="value" from="0" to="9" ms="100"/>')), ['motion-prop']);
  assert.deepEqual(codes(m('<step target="zz" prop="x" from="0" to="9" ms="100"/>')), ['undefined-id']);
  assert.deepEqual(codes(m('<step target="l" prop="x" from="0" to="9" ms="100" ease="bezier(2,0,0,1)"/>')), ['type']);
  assert.deepEqual(codes(m('')), ['empty']);
  assert.deepEqual(codes(m('<step target="l" prop="x" from="0" to="9"/>')), ['missing-attr']);
});

test('S14 analyze: parts (inputs, local ids, recursion)', () => {
  const pd = '<part-def name="chip"><input name="t" type="string" default="x"/><input name="c" type="color" default="#fff"/><build base="button" text="$t" bg="$c"><label id="inner"/></build></part-def>';
  assert.deepEqual(codes(wrap(`${pd}<page name="p"><use part="chip" t="Hi" c="#123456"/><use part="chip"/></page>`)), []);
  assert.deepEqual(codes(wrap(`${pd}<page name="p"><use part="chip" t="Hi" c="blue"/></page>`)), ['type']);
  assert.deepEqual(codes(wrap(`${pd}<page name="p"><use part="nope"/></page>`)), ['undefined-part']);
  assert.deepEqual(codes(wrap('<part-def name="a"><build base="box"><use part="a"/></build></part-def><page name="p"/>')), ['part-recursive']);
  assert.deepEqual(codes(wrap('<part-def name="a"><input name="n" type="int"/><build base="label" text="$n"/></part-def><page name="p"/>')), ['input-type']);
  assert.deepEqual(codes(wrap('<part-def name="label"><build base="box"/></part-def><page name="p"/>')), ['duplicate']);
});

test('S15 analyze: round-panel safe-area lint', () => {
  const ws = (src) => analyze(src).diags.filter((d) => d.level === 'warning').map((d) => d.code);
  assert.deepEqual(ws(page('<button x="center" y="center" w="200" h="60"/>')), []);
  assert.deepEqual(ws(page('<button x="0" y="0" w="120" h="60"/>')), ['round-safe']);
  assert.deepEqual(ws(page('<button align="bottom-right" w="100" h="100"/>')), ['round-safe']);
  assert.deepEqual(ws(page('<label x="0" y="0" w="40" h="20"/>')), ['off-panel']);
  assert.deepEqual(ws(page('<label x="-20" y="200" w="140" h="20"/>')), [], 'non-interactive and partly inside');
  assert.deepEqual(ws(page('<box x="center" y="center" w="360" h="360"><button x="0" y="0" w="60" h="40"/></box>')), ['round-safe'], 'nested boxes');
  assert.deepEqual(ws(page('<box x="0" y="0" w="466" h="466" flow="column"><button w="300" h="60"/></box>')), [], 'flex children are not linted');
  assert.deepEqual(ws(`<oe-project name="t"><panel shape="rect"/><page name="p"><button x="0" y="0" w="60" h="40"/></page></oe-project>`), []);
});

test('S16 analyze: assets stay inside the project and must be PNG', () => {
  const tmp = fs.mkdtempSync(path.join(fs.realpathSync(process.env.TMPDIR || '/tmp'), 'oe-s16-'));
  fs.writeFileSync(path.join(tmp, 'ok.png'), Buffer.from([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0]));
  fs.writeFileSync(path.join(tmp, 'bad.png'), 'GIF89a');
  const run = (file) => analyze(page('<image src="i"/>', `<asset name="i" file="${file}"/>`), { file: path.join(tmp, 'p.xml'), dir: tmp }).diags.map((d) => d.code);
  assert.deepEqual(run('ok.png'), []);
  assert.deepEqual(run('bad.png'), ['asset-format']);
  assert.deepEqual(run('missing.png'), ['asset-missing']);
  assert.deepEqual(run('../etc/passwd'), ['asset-path', 'type']);
  assert.deepEqual(run('/etc/passwd'), ['asset-path', 'type']);
  fs.rmSync(tmp, { recursive: true });
});

test('S17 analyze: sub-elements of structured widgets', () => {
  const ok = page(`<buttonmatrix><row><key text="1" w="2" ctrl="checkable checked"/><key text="2"/></row></buttonmatrix>
    <table cols="100,80"><cell r="0" c="0" text="A" merge="true"/></table>
    <tabview bar="bottom"><tab title="One" flow="column"><label text="x"/></tab></tabview>
    <tileview><tile col="0" row="0" dir="hor"><label text="t"/></tile></tileview>
    <scale ticks="21" major-every="5"><section from="0" to="30" color="#f00"/><needle value="40"/></scale>
    <list><list-text text="Head"/><list-button text="Row"><on tap="back"/></list-button></list>`);
  assert.deepEqual(codes(ok), []);
  assert.deepEqual(codes(page('<buttonmatrix><row><key text="1" ctrl="sticky"/></row></buttonmatrix>')), ['type']);
  assert.deepEqual(codes(page('<buttonmatrix><row><key text="1" w="20"/></row></buttonmatrix>')), ['type']);
  assert.deepEqual(codes(page('<table><cell r="0" text="A"/></table>')), ['missing-attr']);
  assert.deepEqual(codes(page('<table><cell r="0" c="0" text="@x"/></table>')), ['undefined-string'], 'cells take @strings');
  assert.deepEqual(codes(page('<label bg="{c}"/>', '<state-var name="c" type="color" v="#102030"/>')), [], 'colour vars bind looks');
  assert.deepEqual(codes(page('<scale><tile col="0" row="0"/></scale>')), ['misplaced']);
});

test('S18 analyze: diagnostics point at the attribute', () => {
  const src = '<oe-project name="t">\n  <page name="p">\n    <label x="1" bg="nope"/>\n  </page>\n</oe-project>';
  const d = first(src);
  assert.deepEqual([d.line, d.col, d.code], [3, 18, 'type']);
});

test('S19 analyze: the root and top level', () => {
  assert.deepEqual(codes('<project name="t"/>'), ['root']);
  assert.deepEqual(codes('<oe-project/>'), ['missing-attr', 'no-pages']);
  assert.deepEqual(codes('<oe-project name="t"><panel/><panel/><page name="p"/></oe-project>'), ['duplicate']);
  assert.deepEqual(codes('<oe-project name="t"><panel w="4"/><page name="p"/></oe-project>'), ['panel']);
  assert.deepEqual(codes('<oe-project name="t">\n<a'), ['xml']);
});

test('S20 analyze: fuzzed input never throws', () => {
  const base = fs.readFileSync(EXAMPLE, 'utf8');
  let seed = 12345;
  const rnd = (n) => { seed = (seed * 1103515245 + 12345) & 0x7fffffff; return seed % n; };
  const junk = ['<', '>', '"', "'", '&', '{', '}', '$', '@', '=', '/', ';', ':', '%', '|', '\\', 'א', '\u0000', ' '];
  for (let k = 0; k < 400; k++) {
    let s = base;
    for (let m = 0; m < 1 + rnd(6); m++) {
      const at = rnd(s.length);
      const op = rnd(3);
      if (op === 0) s = s.slice(0, at) + s.slice(at + 1 + rnd(8));
      else if (op === 1) s = s.slice(0, at) + junk[rnd(junk.length)] + s.slice(at);
      else s = s.slice(0, at) + s.slice(rnd(s.length));
    }
    const r = analyze(s);
    assert.ok(Array.isArray(r.diags));
  }
});

test('S21 docs: docs/OE_XML.md §9 matches the schema', async () => {
  const { schemaMarkdown } = await import('../lib/docs.js');
  const doc = fs.readFileSync(path.join(here, '../../docs/OE_XML.md'), 'utf8');
  const m = /<!-- schema:begin -->\n([\s\S]*)\n<!-- schema:end -->/.exec(doc);
  assert.ok(m, 'schema markers present');
  assert.equal(m[1], schemaMarkdown().trimEnd(), 'run: node oe_studio/bin/oe-studio.js schema --update-doc docs/OE_XML.md');
});

test('S21b analyze: text in the digit-only 44 / 48 px font is linted', () => {
  const ws = (src) => analyze(src).diags.filter((d) => d.level === 'warning').map((d) => [d.code, d.msg]);
  assert.deepEqual(ws(page('<label text="12:30" font="48"/>')), []);
  const w = ws(page('<label text="{fmt(\'%d%%\', v)}" font="48"/>', '<state-var name="v" type="int"/>'));
  assert.equal(w.length, 1);
  assert.match(w[0][1], /'%' will not show/);
  assert.deepEqual(ws(page('<label text="Hi there" look="big"/>', '<look name="big" font="44"/>')).map((x) => x[0]), ['font-glyphs']);
  assert.deepEqual(ws(page('<label text="Hi" font="24"/>')), []);
});

test('S21c analyze: a parent holds at most 16 child objects', () => {
  const many = (n, tag = '<label/>') => tag.repeat(n);
  assert.deepEqual(codes(page(many(16))), []);
  assert.deepEqual(codes(page(many(17))), ['too-many-children']);
  assert.deepEqual(codes(page(`<box>${many(17)}</box>`)), ['too-many-children']);
  assert.deepEqual(codes(page(`<button text="x">${many(15)}</button>`)), [], 'label + 15 = 16');
  assert.deepEqual(codes(page(`<button text="x">${many(16)}</button>`)), ['too-many-children'], 'the text label counts');
  assert.deepEqual(codes(page(`<list>${many(17, '<list-text text="a"/>')}</list>`)), ['too-many-children']);
});
