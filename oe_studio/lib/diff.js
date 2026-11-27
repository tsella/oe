// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Line diff (Myers / LCS by dynamic programming, bounded) in unified format.

export function unifiedDiff(a, b, { from = 'a', to = 'b', context = 3 } = {}) {
  const A = a.split('\n'), B = b.split('\n');
  const n = A.length, m = B.length;
  if (n * m > 25e6) return `--- ${from}\n+++ ${to}\n@@ files too large to diff (${n} × ${m} lines) @@\n`;
  // LCS table (row-major, Uint32)
  const W = m + 1;
  const L = new Uint32Array((n + 1) * W);
  for (let i = n - 1; i >= 0; i--) for (let j = m - 1; j >= 0; j--) L[i * W + j] = A[i] === B[j] ? L[(i + 1) * W + j + 1] + 1 : Math.max(L[(i + 1) * W + j], L[i * W + j + 1]);
  const ops = [];
  let i = 0, j = 0;
  while (i < n && j < m) {
    if (A[i] === B[j]) { ops.push([' ', A[i], i, j]); i++; j++; } else if (L[(i + 1) * W + j] >= L[i * W + j + 1]) { ops.push(['-', A[i], i, j]); i++; } else { ops.push(['+', B[j], i, j]); j++; }
  }
  while (i < n) { ops.push(['-', A[i], i, j]); i++; }
  while (j < m) { ops.push(['+', B[j], i, j]); j++; }
  if (!ops.some((o) => o[0] !== ' ')) return '';
  const out = [`--- ${from}`, `+++ ${to}`];
  let k = 0;
  while (k < ops.length) {
    while (k < ops.length && ops[k][0] === ' ') k++;
    if (k >= ops.length) break;
    let start = Math.max(0, k - context);
    let end = k;
    for (;;) {
      while (end < ops.length && ops[end][0] !== ' ') end++;
      let gap = end;
      while (gap < ops.length && ops[gap][0] === ' ') gap++;
      if (gap < ops.length && gap - end <= context * 2) { end = gap; continue; }
      end = Math.min(ops.length, end + context);
      break;
    }
    const hunk = ops.slice(start, end);
    const aStart = hunk[0][2] + 1, bStart = hunk[0][3] + 1;
    const aLen = hunk.filter((o) => o[0] !== '+').length, bLen = hunk.filter((o) => o[0] !== '-').length;
    out.push(`@@ -${aStart},${aLen} +${bStart},${bLen} @@`);
    for (const o of hunk) out.push(`${o[0]}${o[1]}`);
    k = end;
    start = end;
  }
  return `${out.join('\n')}\n`;
}
