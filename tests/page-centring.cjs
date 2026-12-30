// The in-game pages' text stands in the middle of its line, measured by its capitals (0.2.47: it sat a pixel or two high in every
// row and button). Each page's own font rule and line height, at every whole letter size the pages use, in headless Edge (no
// window, no profile kept, nothing loaded but the text itself): the room above and below differs by at most 1 pixel.
'use strict';
const assert = require('node:assert/strict');
const { spawnSync } = require('node:child_process');
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');

const examples = path.join(__dirname, '../server/examples');
const faces = new Map();
for (const resource of fs.readdirSync(examples)) {
  const ui = path.join(examples, resource, 'ui');
  if (!fs.existsSync(ui)) continue;
  for (const page of fs.readdirSync(ui)) {
    for (const file of fs.readdirSync(path.join(ui, page)).filter((f) => f.endsWith('.css'))) {
      const css = fs.readFileSync(path.join(ui, page, file), 'utf8'), name = `${resource}/${page}/${file}`;
      if (!/Bahnschrift/.test(css)) continue;  // it takes its font from menu.css
      const face = css.match(/@font-face \{[^}]*"SixM Text"[^}]*\}/);
      assert.ok(face, `${name}: the font rule that centres Bahnschrift`);
      assert.doesNotMatch(css.replace(/"SixM Text", Bahnschrift/g, '').replace(face[0], '').replace(/\/\*[\s\S]*?\*\//g, ''), /Bahnschrift/, `${name}: every Bahnschrift text uses it`);
      assert.match(css, /line-height: round\(1\.2em, 1px\)/, `${name}: lines of whole pixels`);
      faces.set(face[0].replace(/\s+/g, ' '), name);
    }
  }
}
assert.equal(faces.size, 1, 'one font rule for all pages: ' + [...faces.values()].join(', '));

const edge = ['C:/Program Files (x86)/Microsoft/Edge/Application/msedge.exe', 'C:/Program Files/Microsoft/Edge/Application/msedge.exe'].find((p) => fs.existsSync(p));
if (!edge || !fs.existsSync('C:/Windows/Fonts/bahnschrift.ttf')) {
  console.log('page-centring: the rules agree; not measured (no Edge or no Bahnschrift here)');
  process.exit(0);
}
const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'sixm-centring-'));
try {
  const page = path.join(dir, 'page.html');
  fs.writeFileSync(page, `<!doctype html><style>${[...faces.keys()][0]}
    div { position: absolute; top: 0; font: 700 20px "SixM Text"; line-height: round(1.2em, 1px); white-space: nowrap; } i { display: inline-block; }</style>
    <div>H<i></i></div><pre></pre><script>
    document.fonts.load('700 20px "SixM Text"').then((f) => {
      const box = document.querySelector('div'), end = box.querySelector('i'), out = [f.length ? 'font' : 'nofont'];
      for (let size = 11; size <= 60; size++) {
        box.style.fontSize = size + 'px';
        const base = Math.round(end.getBoundingClientRect().bottom), capitals = Math.round(size * 0.71 + 0.2);
        out.push(size + ':' + (base - capitals) + '/' + (Math.round(box.getBoundingClientRect().height) - base));
      }
      document.querySelector('pre').textContent = 'measured ' + out.join(' ') + ' end';
    });</script>`);
  const run = spawnSync(edge, ['--headless=new', '--disable-gpu', '--no-first-run', `--user-data-dir=${path.join(dir, 'profile')}`, '--virtual-time-budget=3000', '--dump-dom', 'file:///' + page.replace(/\\/g, '/')],
    { encoding: 'utf8', timeout: 60000 });
  const measured = (run.stdout || '').match(/measured (\w+) ([^<]*) end/);
  assert.ok(measured, 'Edge measured the text: ' + (run.error || run.stderr || run.stdout));
  assert.equal(measured[1], 'font', 'the font rule loads');
  const sizes = measured[2].split(' ').map((s) => s.split(/[:/]/).map(Number));
  assert.equal(sizes.length, 50);
  const off = sizes.filter(([, above, below]) => Math.abs(above - below) > 1);
  assert.deepEqual(off, [], 'letter size, pixels above and below the capitals');
  console.log('page-centring: 50 letter sizes, at most 1 pixel between above and below');
} finally {
  fs.rmSync(dir, { recursive: true, force: true, maxRetries: 10, retryDelay: 200 });
}
