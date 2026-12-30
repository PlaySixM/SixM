// Fails when a player-facing failure in the join, pairing or content scripts has no SixM error code
// (it would reach players as SIXM-GEN-1000). Run: node tools/diagnostics/Test-ErrorRegistry.js
const fs = require('fs');
const path = require('path');
const root = path.join(__dirname, '..', '..');
const reg = JSON.parse(fs.readFileSync(path.join(__dirname, 'errors.json'), 'utf8')).errors;
const scripts = ['tools/larp-check/Freeroam-Join.ps1', 'tools/larp-check/Private-Pair.ps1',
  'tools/larp-check/Prepare-OnlineContent.ps1'];
// Internal guards a player cannot reach through the launcher: allowed to stay generic.
const internal = [/^Linked (native content )?path refused/, /^Missing or oversized JSON/, /^Expected the selected SixM-prepared/,
  /^An isolated host profile is required/, /^The alternate model has not streamed/, /^Diagnostic client failed/,
  /^Remote retirement unconfirmed/, /^Unable to preserve this join's host observations/, /^Host model release unconfirmed/];
let missing = 0, checked = 0;
for (const rel of scripts) {
  const text = fs.readFileSync(path.join(root, rel), 'utf8');
  for (const m of text.matchAll(/throw\s+(['"])(.*?)\1/g)) {
    const msg = m[2];
    checked++;
    if (internal.some((r) => r.test(msg))) continue;
    if (!reg.some((e) => e.match && new RegExp(e.match, 'i').test(msg))) { console.log('no code: ' + path.basename(rel) + ': ' + msg); missing++; }
  }
}
console.log(checked + ' failure messages checked, ' + missing + ' without a code');
process.exit(missing ? 1 : 0);
