"""Server content (docs/developers/CLIENT_CONTENT.md): pages a resource sends to players.

Checks, with a real server and client:
  - a resource's [client] ui folders reach the player, every file byte for byte, a large file in pieces;
  - a second visit downloads nothing (the cache, by hash);
  - folders that break a rule are refused with the reason and the resource still runs;
  - a page id of SixM's own interface is refused, and so is a page asking for SixM's own methods;
  - a damaged file in the player's cache is noticed and downloaded again;
  - a restarted resource sends its changed page to players already in the server;
  - a client without the capability joins as before and gets no content;
  - [client] ui_if: pages of a resource that is off are not sent; its config.toml or [resource_config] turns them on;
  - --check-resources reports the same [client] problems.

  python tests/client-content.py <sixm-server> <sixm-client>
"""
import json
import os
import shutil
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

server = Path(sys.argv[1]).resolve()
client = Path(sys.argv[2]).resolve()
repo = Path(__file__).resolve().parents[1]
failures = 0


def check(ok, what):
    global failures
    print(("[ ok ] " if ok else "[FAIL] ") + what, flush=True)
    failures += 0 if ok else 1


def page(folder, pid, files):
    folder.mkdir(parents=True)
    (folder / "manifest.json").write_text(json.dumps({"id": pid, "version": "1.0.0", "title": pid, "entry": "index.html",
                                                      "permissions": [], "sixm": {"kind": "panel"}}))
    for name, data in files.items():
        (folder / name).parent.mkdir(parents=True, exist_ok=True)
        (folder / name).write_bytes(data)


def resource(root, rid, client_table, pages=()):
    d = root / "resources" / rid
    d.mkdir(parents=True)
    (d / "resource.toml").write_text(f'[resource]\nid = "{rid}"\nversion = "1.0.0"\nscripts = ["main.lua"]\n\n{client_table}\n')
    (d / "main.lua").write_text(f'msix.log.info("{rid} up")\n')
    for folder, pid, files in pages:
        page(d / folder, pid, files)
    return d


root = Path(tempfile.mkdtemp(prefix="sixm-content-"))
shutil.copytree(repo / "server" / "data" / "resources", root / "resources")
for name in ["runtime-capabilities.json", "appearance-catalogue.larp.json", "server.toml"]:
    shutil.copy(repo / "server" / "data" / name, root / name)
(root / "gameplay.toml").write_text('[gameplay]\nserver_id = "sixm-content-test"\ndatabase = "state/gameplay.db"\nauthentication = "synthetic"\n'
                                  'appearance_file = "runtime-capabilities.json"\n\n[resource_config."test.switched"]\nenabled = true\n')

big = os.urandom(200_000)  # four pieces of at most 60000 bytes
shop_files = {"index.html": b"<!doctype html><title>Shop</title><script src=app.js></script>", "app.js": b"console.log('shop');\n",
              "img/big.png": big}
pages_dir = resource(root, "test.pages", '[client]\nui = ["ui/shop", "ui/board"]',
                     [("ui/shop", "acme-shop", shop_files), ("ui/board", "acme-board", {"index.html": b"<p>board</p>"})])
resource(root, "test.escape", '[client]\nui = ["../test.pages"]')
resource(root, "test.reserved", '[client]\nui = ["ui/hud"]', [("ui/hud", "hud", {"index.html": b"x"})])
resource(root, "test.binary", '[client]\nui = ["ui/tool"]', [("ui/tool", "acme-tool", {"index.html": b"x", "run.exe": b"MZ"})])
for rid, on in {"test.off": "false", "test.on": "true", "test.switched": "false"}.items():
    d = resource(root, rid, '[client]\nui = ["ui/p"]\nui_if = "enabled"', [("ui/p", rid.replace(".", "-"), {"index.html": b"x"})])
    (d / "config.toml").write_text(f"enabled = {on}\n")
    (d / "resource.toml").write_text((d / "resource.toml").read_text().replace('scripts =', 'config = "config.toml"\nscripts ='))
greedy = resource(root, "test.greedy", '[client]\nui = ["ui/bank"]', [("ui/bank", "acme-bank", {"index.html": b"x"})])
(greedy / "ui" / "bank" / "manifest.json").write_text(json.dumps({"id": "acme-bank", "version": "1.0.0", "permissions": ["app.call:bank.transfer"]}))


class Server:
    def __init__(self):
        self.port = 30900 + (int(time.time() * 1000) % 90)
        self.proc = subprocess.Popen([str(server), "--data", str(root), "--port", str(self.port), "--diagnostics-ms", "0", "--console", "1"],
                                     cwd=root, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                                     encoding="utf-8", errors="replace", bufsize=1)
        self.rows = []
        threading.Thread(target=self._pump, daemon=True).start()
        end = time.time() + 60
        while time.time() < end and not any(r.get("event") == "listen" for r in self.rows):
            time.sleep(0.1)

    def _pump(self):
        for line in self.proc.stdout:
            if line.startswith("{"):
                try:
                    self.rows.append(json.loads(line))
                except json.JSONDecodeError:
                    pass

    def command(self, line):
        self.proc.stdin.write(line + "\n")
        self.proc.stdin.flush()

    def stop(self):
        try:
            self.proc.stdin.close()
        except OSError:
            pass
        self.proc.terminate()
        self.proc.wait(timeout=20)


def play(srv, cache, seconds=8, extra=(), during=None):
    """Runs a player for `seconds`; `during(t)` runs on a thread after 4 s. Returns the client's event rows."""
    args = [str(client), "--port", str(srv.port), "--login", "synthetic:alice", "--duration-ms", str(seconds * 1000)]
    if cache:
        args += ["--content-cache", str(cache)]
    proc = subprocess.Popen([*args, *extra], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, encoding="utf-8", errors="replace")
    if during:
        threading.Timer(4, during).start()
    out, _ = proc.communicate(timeout=seconds + 60)
    return [json.loads(l) for l in out.splitlines() if l.startswith("{")], out


def ready(rows):
    return {r["id"]: r for r in rows if r.get("event") == "content_page" and r.get("state") == "ready"}


srv = Server()
try:
    refused = {r["resource"]: r["error"] for r in srv.rows if r.get("event") == "content_refused"}
    check("test.escape" in refused and "folder inside the resource" in refused["test.escape"], f"a folder outside the resource is refused: {refused.get('test.escape')}")
    check("test.reserved" in refused and "SixM's own interface" in refused["test.reserved"], f"a page id of SixM's interface is refused: {refused.get('test.reserved')}")
    check("test.binary" in refused and "run.exe" in refused["test.binary"], f"a program file is refused: {refused.get('test.binary')}")
    check("test.greedy" in refused and "app.call:test.greedy.*" in refused["test.greedy"],
          f"a page asking for SixM's own methods (bank.transfer) is refused: {refused.get('test.greedy')}")
    content = next((r for r in srv.rows if r.get("event") == "content"), {})
    check(content.get("pages") == 4 and content.get("bytes", 0) > 200_000, f"the server sends the four valid pages, not the one that is off: {content}")
    check(any(r.get("event") == "resource_log" and r.get("resource") == "test.escape" and "up" in r.get("message", "") for r in srv.rows),
          "a resource whose pages are refused still runs")

    cache = root / "player-cache"
    rows, out = play(srv, cache)
    got = ready(rows)
    check(set(got) == {"acme-shop", "acme-board", "test-on", "test-switched"}, f"the pages arrive, none of the resource that is off: {sorted(got)} {[r for r in rows if r.get('event','').startswith('content')][:4]}")
    if "acme-shop" in got:
        shop = Path(got["acme-shop"]["dir"])
        same = all((shop / n).read_bytes() == d for n, d in shop_files.items())
        check(same and (shop / "manifest.json").exists(), "every file of the page is the server's, byte for byte (a 200 KB file in pieces)")
        check(got["acme-shop"]["files"] == 4 and got["acme-shop"]["bytes"] > 200_000, f"files and bytes reported: {got['acme-shop']}")
    index = next((r for r in rows if r.get("event") == "content_index"), {})
    check(index.get("pages") == 4 and index.get("cached") == 0, f"first visit: nothing cached: {index}")

    rows, _ = play(srv, cache, seconds=5)
    index = next((r for r in rows if r.get("event") == "content_index"), {})
    check(index.get("cached") == 4 and not any(r.get("event") == "content_page" for r in rows), f"second visit: every page from the cache, nothing downloaded: {index}")

    # A damaged file in the cache is noticed, downloaded again and the page is laid out correctly.
    blob = next(p for p in (cache / "blobs").rglob("*") if p.is_file() and p.stat().st_size == len(big))
    blob.write_bytes(b"not the image")
    shutil.rmtree(cache / "pages")
    rows, _ = play(srv, cache)
    got = ready(rows)
    check("acme-shop" in got and (Path(got["acme-shop"]["dir"]) / "img" / "big.png").read_bytes() == big,
          "a damaged cached file is downloaded again and the page is correct")

    # A changed page reaches a player already in the server when its resource restarts.
    def change():
        (pages_dir / "ui" / "board" / "index.html").write_bytes(b"<p>board v2</p>")
        srv.command("resource restart test.pages")
    rows, _ = play(srv, cache, seconds=12, during=change)
    indexes = [r for r in rows if r.get("event") == "content_index"]
    boards = [r for r in rows if r.get("event") == "content_page" and r.get("id") == "acme-board" and r.get("state") == "ready"]
    check(len(indexes) >= 2 and boards and (Path(boards[-1]["dir"]) / "index.html").read_bytes() == b"<p>board v2</p>",
          f"a restarted resource sends its changed page to a player in the server ({len(indexes)} lists, {len(boards)} ready)")

    # A client that does not ask for content joins as before.
    rows, out = play(srv, None, seconds=5)
    check(any(r.get("event") == "active" for r in rows) and not any(r.get("event", "").startswith("content") for r in rows),
          "a client without the capability joins and gets no content")
finally:
    srv.stop()

keyed = resource(root, "test.keyed", '[client]\nui = ["ui/keyed"]', [("ui/keyed", "acme-keyed", {"index.html": b"x"})]) / "ui/keyed/manifest.json"
keyed.write_text(json.dumps({**json.loads(keyed.read_text()), "sixm": {"kind": "panel", "hotkey": "F10"}}))
code = subprocess.run([str(server), "--check-resources", str(root / "resources"), "--config", str(root / "gameplay.toml")],
                      capture_output=True, text=True, encoding="utf-8", errors="replace")
text = code.stdout
check(code.returncode == 1 and "test.escape: [client]" in text and "test.reserved: [client]" in text and "test.binary: [client]" in text
      and "test.greedy: [client]" in text and "test.pages: [client]" not in text, f"--check-resources reports the [client] problems: {text.strip().splitlines()[-1:]}")

shutil.rmtree(root, ignore_errors=True)
check("sixm.hotkey is F2, F3, F4, F5 or F6, not \"F10\"" in text, "a hotkey the game gives to no page is pointed out")
print(f"{'ALL PASSED' if not failures else str(failures) + ' FAILED'}")
sys.exit(1 if failures else 0)
