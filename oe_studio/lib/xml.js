// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Strict, dependency-free XML parser and serializer for the `oe` dialect.
//
// Parses the subset XML files actually use (prolog, elements, attributes, text, comments, CDATA,
// the five named entities and numeric character references) and keeps a 1-based line:col for
// every element and attribute, so diagnostics point at the source. DOCTYPE and processing
// instructions other than the <?xml?> prolog are rejected (no entity expansion, no external
// fetches). Comments are kept as nodes so an editor round trip preserves them.

const NAME_START = /[A-Za-z_À-￿]/;
const NAME_CHAR = /[A-Za-z0-9_.\-·À-￿]/;
const ENTITIES = Object.assign(Object.create(null), { lt: '<', gt: '>', amp: '&', quot: '"', apos: "'" });
const MAX_DEPTH = 128;

export class XmlError extends Error {
  constructor(msg, line, col) {
    super(`${line}:${col}: ${msg}`);
    this.line = line;
    this.col = col;
    this.bare = msg;
  }
}

/**
 * Parse an XML document.
 * @param {string} src
 * @returns {{type:'element', name:string, attrs:Array<{name,value,line,col}>, children:Array, line:number, col:number}}
 * @throws {XmlError}
 */
export function parseXml(src) {
  if (typeof src !== 'string') throw new TypeError('parseXml expects a string');
  if (src.charCodeAt(0) === 0xfeff) src = src.slice(1);
  let i = 0, line = 1, col = 1;

  const err = (msg, l = line, c = col) => { throw new XmlError(msg, l, c); };
  const peek = (s) => src.startsWith(s, i);
  const adv = (n = 1) => {
    for (let k = 0; k < n; k++) {
      if (src[i] === '\n') { line++; col = 1; } else col++;
      i++;
    }
  };
  const skipWs = () => { while (i < src.length && /[ \t\r\n]/.test(src[i])) adv(); };
  const readName = () => {
    if (i >= src.length || !NAME_START.test(src[i])) err('expected a name');
    const s = i;
    while (i < src.length && NAME_CHAR.test(src[i])) adv();
    return src.slice(s, i);
  };
  const decode = (raw, l, c) => raw.replace(/&([^;&\s]*);?/g, (m, ent) => {
    if (!m.endsWith(';')) err(`bare '&' (write &amp;)`, l, c);
    if (ent[0] === '#') {
      const cp = ent[1] === 'x' || ent[1] === 'X' ? parseInt(ent.slice(2), 16) : parseInt(ent.slice(1), 10);
      if (!Number.isInteger(cp) || cp <= 0 || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff)) err(`bad character reference &${ent};`, l, c);
      return String.fromCodePoint(cp);
    }
    if (!Object.hasOwn(ENTITIES, ent)) err(`unknown entity &${ent};`, l, c);
    return ENTITIES[ent];
  });

  const parseComment = () => {
    const l = line, c = col;
    adv(4);
    const end = src.indexOf('-->', i);
    if (end < 0) err('unterminated comment', l, c);
    const text = src.slice(i, end);
    if (text.includes('--')) err("'--' inside a comment", l, c);
    adv(end + 3 - i);
    return { type: 'comment', text, line: l, col: c };
  };

  const parseElement = (depth = 0) => {
    if (depth > MAX_DEPTH) err(`XML nesting exceeds maximum depth of ${MAX_DEPTH}`);
    const l = line, c = col;
    adv(); // <
    const name = readName();
    const attrs = [];
    const seen = new Set();
    for (;;) {
      const hadWs = /[ \t\r\n]/.test(src[i] || '');
      skipWs();
      if (i >= src.length) err(`unterminated <${name}>`, l, c);
      if (peek('/>')) { adv(2); return { type: 'element', name, attrs, children: [], line: l, col: c, selfClosing: true }; }
      if (src[i] === '>') { adv(); break; }
      if (!hadWs) err('expected whitespace between attributes');
      const al = line, ac = col;
      const an = readName();
      skipWs();
      if (src[i] !== '=') err(`attribute '${an}' needs a value`);
      adv();
      skipWs();
      const q = src[i];
      if (q !== '"' && q !== "'") err(`attribute '${an}' value must be quoted`);
      adv();
      const vs = i, vl = line, vc = col;
      while (i < src.length && src[i] !== q) {
        if (src[i] === '<') err(`'<' inside attribute '${an}'`);
        adv();
      }
      if (i >= src.length) err(`unterminated value of '${an}'`, al, ac);
      // Attribute-value normalisation: literal tab / newline become spaces (XML 1.0 §3.3.3)
      const raw = src.slice(vs, i).replace(/\r\n|[\t\n\r]/g, ' ');
      adv();
      if (seen.has(an)) err(`duplicate attribute '${an}'`, al, ac);
      seen.add(an);
      attrs.push({ name: an, value: decode(raw, vl, vc), line: al, col: ac });
    }
    const children = [];
    for (;;) {
      if (i >= src.length) err(`<${name}> is never closed`, l, c);
      if (peek('</')) {
        const cl = line, cc = col;
        adv(2);
        const close = readName();
        skipWs();
        if (src[i] !== '>') err(`expected '>' after </${close}`);
        adv();
        if (close !== name) err(`</${close}> closes <${name}> (opened at ${l}:${c})`, cl, cc);
        return { type: 'element', name, attrs, children, line: l, col: c };
      }
      if (peek('<!--')) { children.push(parseComment()); continue; }
      if (peek('<![CDATA[')) {
        const tl = line, tc = col;
        adv(9);
        const end = src.indexOf(']]>', i);
        if (end < 0) err('unterminated CDATA', tl, tc);
        const text = src.slice(i, end);
        adv(end + 3 - i);
        children.push({ type: 'text', text, line: tl, col: tc });
        continue;
      }
      if (peek('<?') || peek('<!')) err('processing instructions and declarations are not allowed here');
      if (src[i] === '<') { children.push(parseElement(depth + 1)); continue; }
      const tl = line, tc = col, s = i;
      while (i < src.length && src[i] !== '<') {
        if (peek(']]>')) err("']]>' in text");
        adv();
      }
      const text = decode(src.slice(s, i), tl, tc);
      if (text.trim()) children.push({ type: 'text', text, line: tl, col: tc });
    }
  };

  // Prolog
  skipWs();
  if (peek('<?xml')) {
    const end = src.indexOf('?>', i);
    if (end < 0) err('unterminated XML declaration');
    const decl = src.slice(i, end);
    const enc = /encoding\s*=\s*["']([^"']+)["']/.exec(decl);
    if (enc && !/^utf-?8$/i.test(enc[1])) err(`encoding '${enc[1]}' is not supported (use UTF-8)`);
    adv(end + 2 - i);
  }
  const lead = [];
  for (;;) {
    skipWs();
    if (peek('<!--')) { lead.push(parseComment()); continue; }
    break;
  }
  if (peek('<!DOCTYPE') || peek('<!doctype')) err('DOCTYPE is not allowed');
  if (peek('<?')) err('processing instructions are not allowed');
  if (src[i] !== '<') err(i >= src.length ? 'empty document' : 'text before the root element');
  const root = parseElement();
  root.leadingComments = lead;
  for (;;) {
    skipWs();
    if (i >= src.length) break;
    if (peek('<!--')) { parseComment(); continue; }
    err('content after the root element');
  }
  return root;
}

/** Attribute value or undefined. */
export function attr(node, name) {
  const a = node.attrs.find((x) => x.name === name);
  return a ? a.value : undefined;
}

/** Attribute record or undefined. */
export function attrRec(node, name) {
  return node.attrs.find((x) => x.name === name);
}

/** Set (or with value === undefined / null, remove) an attribute, keeping its position. */
export function setAttr(node, name, value) {
  const k = node.attrs.findIndex((x) => x.name === name);
  if (value === undefined || value === null) {
    if (k >= 0) node.attrs.splice(k, 1);
    return;
  }
  if (k >= 0) node.attrs[k].value = String(value);
  else node.attrs.push({ name, value: String(value), line: 0, col: 0 });
}

export const elements = (node) => node.children.filter((c) => c.type === 'element');

const escAttr = (v) => v.replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/"/g, '&quot;')
  .replace(/\n/g, '&#10;').replace(/\t/g, '&#9;');
const escText = (v) => v.replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;');

/**
 * Serialize a tree back to XML: two-space indentation, attributes in their stored order, one
 * element per line, comments kept. parse(serialize(t)) equals t (modulo positions).
 */
export function serializeXml(root) {
  const out = ['<?xml version="1.0" encoding="UTF-8"?>\n'];
  for (const c of root.leadingComments || []) out.push(`<!--${c.text}-->\n`);
  const emit = (n, depth) => {
    const pad = '  '.repeat(depth);
    if (n.type === 'comment') { out.push(`${pad}<!--${n.text}-->\n`); return; }
    if (n.type === 'text') { out.push(`${pad}${escText(n.text.trim())}\n`); return; }
    const a = n.attrs.map((x) => ` ${x.name}="${escAttr(x.value)}"`).join('');
    if (!n.children.length) { out.push(`${pad}<${n.name}${a}/>\n`); return; }
    out.push(`${pad}<${n.name}${a}>\n`);
    for (const ch of n.children) emit(ch, depth + 1);
    out.push(`${pad}</${n.name}>\n`);
  };
  emit(root, 0);
  return out.join('');
}

/** Build an element node (for editors and tests). */
export function el(name, attrs = {}, children = []) {
  return {
    type: 'element', name,
    attrs: Object.entries(attrs).map(([k, v]) => ({ name: k, value: String(v), line: 0, col: 0 })),
    children, line: 0, col: 0,
  };
}
