// The house builder's page in an ordinary browser, with a stand-in for the game and the server (sim.js): not shipped.
//   node tests/builder_page/serve.cjs [port]     then open http://localhost:8790/?at=mine
//   ?at=  free (a lot for sale), taken, mine (empty lot), built (a saved house); &size=16x12, &cash=1000, &slow=1
// Right mouse looks, W A S D moves, the wheel zooms, as in the game.
'use strict';
const http = require('node:http'), fs = require('node:fs'), path = require('node:path');
const ui = path.join(__dirname, '../../server/examples/online.builder/ui/builder');
const TYPE = { '.html': 'text/html; charset=utf-8', '.js': 'text/javascript; charset=utf-8', '.css': 'text/css; charset=utf-8', '.json': 'application/json' };
const port = +process.argv[2] || 8790;
http.createServer((req, res) => {
  const name = new URL(req.url, 'http://localhost').pathname;
  const file = name === '/_msix/msix-ui.js' ? path.join(__dirname, 'sim.js') : path.join(ui, path.normalize(name === '/' ? 'index.html' : name));
  if (file !== path.join(__dirname, 'sim.js') && !file.startsWith(ui + path.sep)) { res.writeHead(404).end(); return; }
  fs.readFile(file, (err, data) => {
    if (err) { res.writeHead(404).end(); return; }
    res.writeHead(200, { 'content-type': TYPE[path.extname(file)] || 'application/octet-stream', 'cache-control': 'no-store' }).end(data);
  });
}).listen(port, '127.0.0.1', () => console.log('http://localhost:' + port + '/?at=mine'));
