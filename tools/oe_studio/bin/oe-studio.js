#!/usr/bin/env node
// oe-studio: command-line entry for the `oe` XML toolchain.
//
//   oe-studio validate <project.xml> [--json]
//   oe-studio schema                         (prints the dialect schema as JSON)
//
// Later milestones add generate, preview, serve and mcp. Exit status: 0 ok, 1 validation
// errors, 2 usage or I/O errors.

import fs from 'node:fs';
import path from 'node:path';
import { analyze, formatDiags, hasErrors } from '../lib/analyze.js';
import { describe } from '../lib/schema.js';
import { schemaMarkdown } from '../lib/docs.js';

const USAGE = `usage:
  oe-studio validate <project.xml> [--json]
  oe-studio schema [--markdown | --update-doc <docs/OE_XML.md>]`;

function die(msg, code = 2) {
  process.stderr.write(`${msg}\n`);
  process.exit(code);
}

const [cmd, ...rest] = process.argv.slice(2);
const flags = new Set(rest.filter((a) => a.startsWith('--')));
const args = rest.filter((a) => !a.startsWith('--'));

if (cmd === 'validate') {
  if (args.length !== 1) die(USAGE);
  const file = path.resolve(args[0]);
  let src;
  try { src = fs.readFileSync(file, 'utf8'); } catch (e) { die(`cannot read ${args[0]}: ${e.message}`); }
  const { diags } = analyze(src, { file: args[0], dir: path.dirname(file) });
  if (flags.has('--json')) process.stdout.write(`${JSON.stringify(diags, null, 2)}\n`);
  else if (diags.length) process.stderr.write(`${formatDiags(diags)}\n`);
  const errs = diags.filter((d) => d.level === 'error').length;
  const warns = diags.length - errs;
  if (!flags.has('--json')) process.stderr.write(`${args[0]}: ${errs} error(s), ${warns} warning(s)\n`);
  process.exit(hasErrors(diags) ? 1 : 0);
} else if (cmd === 'schema') {
  if (flags.has('--update-doc')) {
    // Rewrite the generated section of docs/OE_XML.md (between the schema markers)
    if (args.length !== 1) die('usage: oe-studio schema --update-doc <docs/OE_XML.md>');
    const doc = fs.readFileSync(args[0], 'utf8');
    const re = /<!-- schema:begin -->[\s\S]*<!-- schema:end -->/;
    if (!re.test(doc)) die(`${args[0]} has no <!-- schema:begin --> / <!-- schema:end --> markers`);
    fs.writeFileSync(args[0], doc.replace(re, () => `<!-- schema:begin -->\n${schemaMarkdown().trimEnd()}\n<!-- schema:end -->`));
  } else if (flags.has('--markdown')) process.stdout.write(`${schemaMarkdown()}\n`);
  else process.stdout.write(`${JSON.stringify(describe(), null, 2)}\n`);
} else {
  die(USAGE);
}
