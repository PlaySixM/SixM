"""Server pages in the in-game UI (docs/developers/CLIENT_CONTENT.md), with a real server, client and UI host
but without a game or a window (the last step draws offscreen on this GPU):
  - a resource's [client] ui page reaches the player's content cache (the client's --content-cache);
  - the in-game UI (GameUi) takes it: its own UI host and AppContainer, never the menus/hud domains, the UI
    host told to read it from the cache (--content-root), its hotkey, enabled whatever the server's [ui]
    profile, its own resource's methods only (no other resource's, no script calls);
  - the client re-checks every page: one asking for another resource's methods, or using the id of an
    installed interface, is refused with the reason;
  - the UI host accepts the content root GameUi gives it and finds the page's manifest there (it stops at
    once with exit 2, "no game connection", before CEF starts); with a first-party domain it refuses it (3);
  - a page the server no longer sends is removed with its UI host;
  - drawn offscreen on this GPU, the page reaches the composited surface, and one that cannot be shown is
    closed and gives the keyboard back (sixm-ui-pages-check --render).

  python tests/client-ui-pages.py <sixm-server> <sixm-client> <sixm-ui-pages-check> <msix_cef_ui_host.exe>
"""
import json
import shutil
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

server, client, checker, host = (Path(a).resolve() for a in sys.argv[1:5])
repo = Path(__file__).resolve().parents[1]
failures = 0


def check(ok, what):
    global failures
    print(("[ ok ] " if ok else "[FAIL] ") + what, flush=True)
    failures += 0 if ok else 1


def page(folder, manifest, files):
    folder.mkdir(parents=True)
    (folder / "manifest.json").write_text(json.dumps(manifest))
    for name, data in files.items():
        (folder / name).write_bytes(data)


def resource(root, rid, pages):
    d = root / "resources" / rid
    d.mkdir(parents=True)
    folders = ", ".join(f'"{f}"' for f, _, _ in pages)
    (d / "resource.toml").write_text(f'[resource]\nid = "{rid}"\nversion = "1.0.0"\nscripts = ["main.lua"]\n\n[client]\nui = [{folders}]\n')
    (d / "main.lua").write_text(f'msix.log.info("{rid} up")\n')
    for folder, manifest, files in pages:
        page(d / folder, manifest, files)


root = Path(tempfile.mkdtemp(prefix="sixm-uipages-"))
shutil.copytree(repo / "server" / "data" / "resources", root / "resources")
for name in ["runtime-capabilities.json", "appearance-catalogue.larp.json", "server.toml"]:
    shutil.copy(repo / "server" / "data" / name, root / name)
(root / "gameplay.toml").write_text('[gameplay]\nserver_id = "sixm-uipages-test"\ndatabase = "state/gameplay.db"\nauthentication = "synthetic"\n'
                                  'appearance_file = "runtime-capabilities.json"\n')
shop = {"id": "acme-shop", "version": "1.0.0", "title": "Shop", "entry": "index.html",
        "permissions": ["app.call:acme.shop.*", "app.events:acme.shop.*", "ui.focus"], "sixm": {"kind": "panel", "hotkey": "F5"}}
resource(root, "acme.shop", [("ui/shop", shop, {"index.html": b"<!doctype html><title>Shop</title><p>shop</p>",
                                                 "api.json": b'{"methods":{"acme.shop.buy":{"permission":"app.call:acme.shop.buy"}}}'})])
# Not one of the ids the server reserves, but the player has an interface installed with it. Written like 0.2.40's
# acme.hello test page: an inline script (blocked by the page's CSP) and app.call without api.json. Still sent,
# with a content_warning for each mistake.
clash = {"id": "dealership", "version": "1.0.0", "title": "Cars", "entry": "index.html", "permissions": ["app.call:acme.cars.*"],
         "sixm": {"kind": "panel"}}
resource(root, "acme.cars", [("ui/cars", clash, {"index.html": b"<p>cars</p><script>document.title='x'</script>"})])


class Server:
    def __init__(self):
        self.port = 31000 + (int(time.time() * 1000) % 90)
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

    def stop(self):
        try:
            self.proc.stdin.close()
        except OSError:
            pass
        self.proc.terminate()
        self.proc.wait(timeout=20)


def rows_of(text):
    out = []
    for line in text.splitlines():
        if line.startswith("{"):
            try:
                out.append(json.loads(line))
            except json.JSONDecodeError:
                pass
    return out


cache = root / "player-cache"
srv = Server()
try:
    content = next((r for r in srv.rows if r.get("event") == "content"), {})
    check(content.get("pages") == 2, f"the server sends both pages: {content}")
    warned = [r.get("warning", "") for r in srv.rows if r.get("event") == "content_warning"]
    check(any("inline <script>" in w and "Content-Security-Policy" in w for w in warned) and
          any("no api.json" in w for w in warned) and
          not any(r.get("resource") == "acme.shop" for r in srv.rows if r.get("event") == "content_warning"),
          f"the server warns about a page that would draw but do nothing (inline script, undeclared methods): {warned}")
    proc = subprocess.run([str(client), "--port", str(srv.port), "--login", "synthetic:alice", "--duration-ms", "8000",
                           "--content-cache", str(cache)], capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=90)
    rows = rows_of(proc.stdout)
finally:
    srv.stop()
ready = {r["id"]: r for r in rows if r.get("event") == "content_page" and r.get("state") == "ready"}
check(set(ready) == {"acme-shop", "dealership"}, f"both pages are downloaded and verified: {sorted(ready)}")
if "acme-shop" not in ready:
    print("1+ FAILED")
    sys.exit(1)

index = next(r for r in rows if r.get("event") == "content_index")
shop_dir = Path(ready["acme-shop"]["dir"])        # <cache>/pages/<digest>/acme-shop
shop_root, shop_digest = shop_dir.parent, shop_dir.parent.name
cars_dir = Path(ready["dealership"]["dir"])
# A page the server's checks would have refused (another resource's methods), as a modified server or a
# damaged cache could still hand it over: the client's own check must refuse it.
greedy_root = root / "greedy"
shutil.copytree(shop_dir, greedy_root / "acme-greedy")
greedy = dict(shop, id="acme-greedy", permissions=["app.call:bank.*", "ui.focus"])
greedy.pop("sixm")
(greedy_root / "acme-greedy" / "manifest.json").write_text(json.dumps(greedy))

# A page only its resource opens (sixm.listed = false): taken like any other, marked for the F8 menu to leave out.
quiet_root = root / "quiet"
shutil.copytree(shop_dir, quiet_root / "acme-quiet")
(quiet_root / "acme-quiet" / "manifest.json").write_text(json.dumps(dict(shop, id="acme-quiet", sixm={"kind": "fullscreen", "listed": False})))

args = [str(checker), str(host),
        "acme-shop", "acme.shop", shop_digest, str(shop_root),
        "dealership", "acme.cars", cars_dir.parent.name, str(cars_dir.parent),
        "acme-greedy", "acme.shop", "f" * 64, str(greedy_root),
        "acme-quiet", "acme.shop", "e" * 64, str(quiet_root)]
proc = subprocess.run(args, capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=120)
out = rows_of(proc.stdout)
said = [r["text"] for r in out if r.get("event") == "ui"]
pages = {r["id"]: r for r in out if r.get("event") == "page"}
summary = next((r for r in out if r.get("event") == "summary"), {})
removed = next((r for r in out if r.get("event") == "removed"), {})
check(proc.returncode == 0 and not any(r.get("event") == "prepare_failed" for r in out), f"the in-game UI prepares (exit {proc.returncode})")

p = pages.get("acme-shop", {})
check(set(pages) == {"acme-shop", "acme-quiet"} and summary.get("added") == 2 and summary.get("refused") == 2,
      f"two pages accepted, two refused: {sorted(pages)} {summary}")
menu = {r["id"]: r["listed"] for r in out if r.get("event") == "menu"}
check(menu == {"acme-shop": True, "acme-quiet": False}, f"the page with listed = false stays out of F8 > Online > Server Pages: {menu}")
check(p.get("domain") == "page-acme-shop" and ".pg" + shop_digest[:12] in p.get("container", ""),
      f"the page gets a UI host and AppContainer of its own: {p.get('domain')} {p.get('container')}")
expected_args = f'--domain page-acme-shop --resources acme-shop --content-root "{shop_root}"'
check(p.get("args", "").lower() == expected_args.lower(), f"the UI host reads it from the content cache: {p.get('args')}")
check(p.get("hotkey") != 0x74, "active HUD keeps its own F5")
binding = next((e for e in out if e.get("event") == "binding" and e.get("id") == "acme-shop"), {})
check(binding.get("withHud") == 0x72 and binding.get("withoutHud") == 0x74 and binding.get("restored") == 0x72,
      f"server F5 uses available F3 while HUD is enabled, then reclaims F5: {binding}")
check(p.get("own_call") is True and p.get("other_call") is False and p.get("script_call") is False,
      f"it may call its own resource's methods only: own {p.get('own_call')}, bank {p.get('other_call')}, script {p.get('script_call')}")
pad = next((e for e in out if e.get("event") == "controller"), {})
check(pad.get("opens") == "acme-shop", f"RB + D-pad Down opens the server's page, not an installed one: {pad}")
check(summary.get("enabled_under_profile") == 2, f"the server's [ui] profile does not disable the server's own pages: {summary}")
check(any("dealership" in t and "installed interface" in t for t in said), "a page using an installed interface's id is refused: " +
      next((t for t in said if "dealership" in t and "server page" in t), "(nothing said)"))
check(any("acme-greedy" in t and "app.call:bank.*" in t for t in said), "a page asking for another resource's methods is refused by the client: " +
      next((t for t in said if "acme-greedy" in t), "(nothing said)"))
check(removed.get("removed") == 2 and removed.get("domains") == removed.get("domains_before", 0) - 2,
      f"a page the server no longer sends is removed with its UI host: {removed}")

# The UI host with exactly those arguments: it validates the content root and finds the page's manifest,
# then stops before CEF starts (exit 2: no game connection). Refused roots exit 3.
probe = subprocess.run(f'"{host}" --domain page-probe --resources acme-shop --content-root "{root / "missing"}"', capture_output=True, timeout=30)
if probe.returncode != 3:
    print(f"[skip] {host} has no --content-root (exit {probe.returncode}); build MSix-runtime f45a712 or later", flush=True)
else:
    run = subprocess.run(f'"{host}" {p.get("args", "")}', capture_output=True, timeout=30)
    check(run.returncode == 2, f"the UI host accepts the page's folder in the content cache (exit {run.returncode})")
    run = subprocess.run(f'"{host}" --domain menus --resources acme-shop --content-root "{shop_root}"', capture_output=True, timeout=30)
    check(run.returncode == 3, f"... and never serves it in the first-party menus domain (exit {run.returncode})")
    (shop_dir / "manifest.json").rename(shop_dir / "manifest.moved")
    run = subprocess.run(f'"{host}" {p.get("args", "")}', capture_output=True, timeout=30)
    check(run.returncode == 3, f"... and refuses the folder once the page's manifest is gone (exit {run.returncode})")

# The page on screen: the real UI host draws into an offscreen texture on this machine's GPU (no window), the
# overlay's order (its device exists before the server's page arrives). 0.2.40 never handed that device to a
# server page's bridge: the page loaded, took the keyboard and never showed a frame.
if probe.returncode == 3:
    hello = {"id": "acme-hello", "version": "1.0.0", "title": "Hello", "entry": "index.html",
             "permissions": ["app.call:acme.hello.*", "ui.focus"], "sixm": {"kind": "panel", "width": 420, "height": 220}}
    # The button covers the middle of the panel (the checker clicks there); its code is in a .js file (the page's
    # CSP blocks inline scripts) and its method is declared in api.json (or msix.request never leaves the page).
    page(root / "render" / "acme-hello", hello,
         {"index.html": b'<!doctype html><meta charset="utf-8"><script src="/_msix/msix-ui.js"></script>'
                        b'<style>html,body{margin:0;height:100%;background:#1a1020}#ping{position:fixed;left:40px;top:20px;right:20px;'
                        b'bottom:20px;background:#e84a8a;color:#fff;border:0}</style><button id="ping" type="button">Ask the server</button>'
                        b'<script src="hello.js"></script>',
          "hello.js": b"document.getElementById('ping').addEventListener('click', async () => {\n"
                      b"  try { const r = await msix.request('acme.hello.ping', {}); document.title = r.text; } catch (e) { document.title = 'error'; }\n"
                      b"});\n",
          "api.json": b'{"methods":{"acme.hello.ping":{"permission":"app.call:acme.hello.ping"}}}'})
    run = subprocess.run([str(checker), "--render", str(host), "acme-hello", "acme.hello", "0" * 64, str(root / "render")],
                         capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=180)
    out = rows_of(run.stdout)
    if any(r.get("event") == "no_device" for r in out):
        print("[skip] no D3D11 hardware device for the offscreen render check", flush=True)
    else:
        shown = next((r for r in out if r.get("step") == "page shown"), {})
        blank = next((r for r in out if r.get("step") == "blank page closed"), {})
        inp = next((r for r in out if r.get("step") == "input"), {})
        check(shown.get("ok") is True and shown.get("pixel") == "#1a1020" and shown.get("keyboard_to_page") is True,
              f"a server page opened over the game reaches the screen: {shown}")
        calls = inp.get("calls", [])
        check(inp.get("ok") is True and inp.get("call_by_key") is True and inp.get("call_by_click") is True and len(calls) == 2 and
              all('"method":"acme.hello.ping"' in c for c in calls),
              f"input reaches the page: Tab+Enter and a click each make it call acme.hello.ping, and the calls reach the game: {inp}")
        check(blank.get("ok") is True and blank.get("had_keyboard") is True,
              f"a page that cannot be shown is closed and gives the keyboard back: {blank}")

shutil.rmtree(root, ignore_errors=True)
print(f"{'ALL PASSED' if not failures else str(failures) + ' FAILED'}")
sys.exit(1 if failures else 0)
