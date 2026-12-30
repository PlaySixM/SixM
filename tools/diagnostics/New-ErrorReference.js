// Checks the SixM error registry and writes the public error reference from it.
// node tools/diagnostics/New-ErrorReference.js [registry.json] [out.md]
'use strict';
const fs = require('fs');
const path = require('path');
const reg = process.argv[2] || path.join(__dirname, 'errors.json');
const out = process.argv[3] || path.join(__dirname, '..', '..', 'docs', 'ERRORS.md');
const j = JSON.parse(fs.readFileSync(reg, 'utf8'));
if (j.schema !== 'sixm.errors.v1') throw new Error('unknown registry schema');
const categories = ['AUTH', 'NET', 'INSTALL', 'UPDATE', 'GAME', 'SYNC', 'SPAWN', 'VEH', 'MOD', 'SRV', 'HOST', 'UI', 'SEC', 'DEV', 'GEN'];
const seen = new Set();
for (const e of j.errors) {
  const m = /^SIXM-([A-Z]+)-(\d{4})$/.exec(e.code);
  if (!m || !categories.includes(m[1])) throw new Error('bad code ' + e.code);
  if (seen.has(e.code)) throw new Error('duplicate code ' + e.code);
  seen.add(e.code);
  if (!['info', 'warning', 'error', 'fatal'].includes(e.severity)) throw new Error('bad severity ' + e.code);
  if (!e.title || !e.causes?.length || !e.resolution?.length) throw new Error('incomplete ' + e.code);
  new RegExp(e.match, 'i');
}
const lines = ['# SixM error codes', '', 'Every SixM error shows a code such as `SIXM-NET-1003`. Find it below for the likely cause and what to do.', 'This page is generated from `tools/diagnostics/errors.json`; edit the registry, not this page.', ''];
for (const cat of categories) {
  const rows = j.errors.filter(e => e.code.startsWith(`SIXM-${cat}-`));
  if (!rows.length) continue;
  for (const e of rows) {
    lines.push(`## ${e.code}: ${e.title}`, '', `**Component:** ${e.component} · **Severity:** ${e.severity}`, '', '**Common causes**', '');
    for (const c of e.causes) lines.push(`- ${c}`);
    lines.push('', '**What to do**', '');
    e.resolution.forEach((r, i) => lines.push(`${i + 1}. ${r}`));
    lines.push('', e.support ? '**Contact support** if these steps do not fix it. Include the error code and a support bundle from the launcher\'s Diagnostics page.' : 'You usually do not need to contact support for this one.', '');
  }
}
fs.mkdirSync(path.dirname(out), { recursive: true });
fs.writeFileSync(out, lines.join('\n'));
console.log(`${j.errors.length} codes checked; wrote ${out}`);
