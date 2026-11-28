// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Markdown reference tables generated from the schema (docs/OE_XML.md §9 is this output).
import { WIDGETS, SUB, COMMON, LOOK_PROPS, PROJECT, EVENTS, SCREEN_ANIMS, EASES, PARTS, STATES } from './schema.js';

const fmtDesc = (d = '') => d
  .replace(/\|/g, '\\|')
  .replace(/<(?:fade|theme|page|flavor)>/g, (m) => `\`${m}\``);
const typeName = (s) => (s.type === 'enum' ? s.values.map((v) => `\`${v}\``).join(' \\| ') : s.type === 'flags' ? `flags: ${s.values.map((v) => `\`${v}\``).join(' ')}` : `\`${s.type}\``);
const row = (name, s) => `| \`${name}\`${s.required ? ' *' : ''} | ${typeName(s)} | ${s.default !== undefined ? `\`${s.default}\`` : ''} | ${fmtDesc(s.desc)} |`;
const table = (attrs) => {
  const lines = ['| Attribute | Type | Default | Meaning |', '| :--- | :--- | :--- | :--- |'];
  for (const [k, s] of Object.entries(attrs)) lines.push(row(k, s));
  return lines.join('\n');
};

export function schemaMarkdown() {
  const out = [];
  out.push('### Common widget attributes\n', table(COMMON), '');
  out.push('### Look properties\n', 'Usable on any widget, page or container sub-element, and in `<look>` (except where noted). Prefix a part and suffix a state: `items.bg.checked`.', '');
  out.push(`Parts: ${Object.keys(PARTS).map((p) => `\`${p}\``).join(', ')}. States: ${Object.keys(STATES).map((p) => `\`${p}\``).join(', ')}.`, '');
  const lp = ['| Property | Type | In `<look>` | Meaning |', '| :--- | :--- | :-: | :--- |'];
  for (const [k, s] of Object.entries(LOOK_PROPS)) lp.push(`| \`${k}\` | ${typeName(s)} | ${s.shared ? 'yes' : 'no'} | ${fmtDesc(s.desc)} |`);
  out.push(lp.join('\n'), '');
  out.push('### Widgets\n');
  for (const [k, w] of Object.entries(WIDGETS)) {
    out.push(`#### \`<${k}>\`: ${w.desc}\n`);
    const bits = [`LVGL: \`${w.c}\``];
    if (w.link) bits.push(`\`link\`: ${w.link === 'bool' ? 'bool or int' : 'int'} state var`);
    if (w.container) bits.push('takes widget children');
    if (w.children) bits.push(`children: ${w.children.map((c) => `\`<${c}>\``).join(', ')}`);
    out.push(bits.join(' · '), '');
    if (Object.keys(w.attrs).length) out.push(table(w.attrs), '');
  }
  out.push('### Sub-elements\n');
  for (const [k, s] of Object.entries(SUB)) {
    out.push(`#### \`<${k}>\` (in ${s.parents === '*' ? 'any widget or page' : s.parents.map((p) => `\`<${p}>\``).join(', ')})\n`);
    if (Object.keys(s.attrs).length) out.push(table(s.attrs), '');
  }
  out.push('### Project elements\n');
  for (const [k, s] of Object.entries(PROJECT)) {
    out.push(`#### \`<${k}>\`\n`);
    if (Object.keys(s.attrs).length) out.push(table(s.attrs), '');
  }
  out.push('### Events, screen animations and easings\n');
  out.push(`Events: ${Object.entries(EVENTS).map(([k, v]) => `\`${k}\` (${v})`).join(', ')}.`, '');
  out.push(`Screen animations (\`go:page <anim> <ms>\`): ${Object.keys(SCREEN_ANIMS).map((x) => `\`${x}\``).join(', ')}.`, '');
  out.push(`Easings: ${Object.keys(EASES).map((x) => `\`${x}\``).join(', ')}, \`bezier(x1,y1,x2,y2)\`.`, '');
  return out.join('\n');
}

export { schemaMarkdown as markdownReference };
