// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Line diff (LCS by dynamic programming with common prefix/suffix trimming, bounded) in unified format.

export function unifiedDiff(a, b, { from = 'a', to = 'b', context = 3 } = {}) {
  const sa = String(a ?? ''), sb = String(b ?? '');
  if (sa === sb) return '';
  const ctx = Number.isFinite(Number(context)) ? Math.max(0, Math.min(1000, Math.trunc(Number(context)))) : 3;
  const A = sa === '' ? [] : sa.split('\n');
  const B = sb === '' ? [] : sb.split('\n');
  const n = A.length, m = B.length;

  let p = 0;
  while (p < n && p < m && A[p] === B[p]) p++;
  let s = 0;
  while (s < (n - p) && s < (m - p) && A[n - 1 - s] === B[m - 1 - s]) s++;

  const nMid = n - p - s, mMid = m - p - s;
  if (nMid * mMid > 25e6) return `--- ${from}\n+++ ${to}\n@@ files too large to diff (${n} × ${m} lines) @@\n`;

  // LCS table on the differing middle slice only (row-major, Uint32)
  const W = mMid + 1;
  const L = new Uint32Array((nMid + 1) * W);
  for (let i = nMid - 1; i >= 0; i--) {
    for (let j = mMid - 1; j >= 0; j--) {
      L[i * W + j] = A[p + i] === B[p + j] ? L[(i + 1) * W + j + 1] + 1 : Math.max(L[(i + 1) * W + j], L[i * W + j + 1]);
    }
  }

  const ops = [];
  for (let x = Math.max(0, p - ctx); x < p; x++) ops.push([' ', A[x], x, x]);
  let i = 0, j = 0;
  while (i < nMid && j < mMid) {
    if (A[p + i] === B[p + j]) { ops.push([' ', A[p + i], p + i, p + j]); i++; j++; }
    else if (L[(i + 1) * W + j] >= L[i * W + j + 1]) { ops.push(['-', A[p + i], p + i, p + j]); i++; }
    else { ops.push(['+', B[p + j], p + i, p + j]); j++; }
  }
  while (i < nMid) { ops.push(['-', A[p + i], p + i, p + j]); i++; }
  while (j < mMid) { ops.push(['+', B[p + j], p + i, p + j]); j++; }
  for (let x = 0; x < Math.min(s, ctx); x++) ops.push([' ', A[n - s + x], n - s + x, m - s + x]);

  if (!ops.some((o) => o[0] !== ' ')) return '';
  const out = [`--- ${from}`, `+++ ${to}`];
  let k = 0;
  while (k < ops.length) {
    while (k < ops.length && ops[k][0] === ' ') k++;
    if (k >= ops.length) break;
    const start = Math.max(0, k - ctx);
    let end = k;
    for (;;) {
      while (end < ops.length && ops[end][0] !== ' ') end++;
      let gap = end;
      while (gap < ops.length && ops[gap][0] === ' ') gap++;
      if (gap < ops.length && gap - end <= ctx * 2) { end = gap; continue; }
      end = Math.min(ops.length, end + ctx);
      break;
    }
    const hunk = ops.slice(start, end);
    const aLen = hunk.filter((o) => o[0] !== '+').length;
    const bLen = hunk.filter((o) => o[0] !== '-').length;
    const aStart = aLen === 0 ? hunk[0][2] : hunk[0][2] + 1;
    const bStart = bLen === 0 ? hunk[0][3] : hunk[0][3] + 1;
    out.push(`@@ -${aStart},${aLen} +${bStart},${bLen} @@`);
    for (const o of hunk) out.push(`${o[0]}${o[1]}`);
    k = end;
  }
  return `${out.join('\n')}\n`;
}
