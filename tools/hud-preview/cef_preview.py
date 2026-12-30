"""SixM CEF page preview: renders the in-game CEF pages (MSix UI examples/ui/resources: chat, players, hud,
notifications) in headless Microsoft Edge with a stub `msix` object and sample data, at the view size the game
gives them, and lays each over a game frame (a hud-preview render) where the game places the view.

  python cef_preview.py --ui <MSix>/examples/ui/resources --out <dir> --frame <hud-preview png> [--frame ...]

Needs Microsoft Edge and Pillow. Nothing is sent anywhere: the pages load from disk, msix answers from the fixtures
below. The chat view is the anchored 420 x 480 box of adapters/ui/game_ui.cpp (CSS pixels, assumed to be game
pixels: the host's scaling is not in this repository); the HUD-kind views (players, hud, notifications) cover the
whole frame.
"""
import argparse
import json
import pathlib
import re
import subprocess
import tempfile

from PIL import Image

EDGE = r"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe"

STUB = r"""
(() => {
  const F = __FIXTURE__;
  const handlers = {};
  const copy = (v) => JSON.parse(JSON.stringify(v));
  window.msix = {
    hosted: true,
    on(name, fn) { (handlers[name] = handlers[name] || []).push(fn); },
    request(method) {
      if (!Object.prototype.hasOwnProperty.call(F.requests, method))
        return Promise.reject(Object.assign(new Error('stub: ' + method), { code: 'unknown_method' }));
      const r = F.requests[method];
      return r && r.__error ? Promise.reject(Object.assign(new Error(r.__error), { code: r.__error })) : Promise.resolve(copy(r));
    },
    ui: { close() {}, focus() { return Promise.resolve(); } },
    script: { on() {} },
  };
  const emit = (e) => (handlers[e.name] || []).forEach((fn) => fn(copy(e.data)));
  window.addEventListener('DOMContentLoaded', () => F.events.forEach((e) => setTimeout(() => emit(e), e.at || 0)));
})();
"""

PLAYERS = {
    "server": "SixM Online", "capacity": 32,
    "players": [
        {"name": "You", "me": True, "ping_ms": 38, "voice": "on"},
        {"name": "Marisol", "ping_ms": 52, "voice": "talking"},
        {"name": "host_sam", "role": "owner", "ping_ms": 24, "voice": "on"},
        {"name": "mod_kay", "role": "moderator", "ping_ms": 75, "voice": "on"},
        {"name": "dockside_dan", "ping_ms": 131, "voice": "off"},
        {"name": "Tommy", "ping_ms": 220, "voice": "unavailable"},
    ],
}
SESSION = {
    "state": "connected", "server": "SixM Online", "rtt": {"state": "measured", "ms": 38}, "players": 7, "capacity": 32,
    "profile": {"name": "freeroam", "hud_modules": ["vitals", "vehicle"]},
    "native": {"objective": True, "race": True, "notifications": True, "health": True, "gps": True, "blips": True,
               "panel": True, "session": True},
}
PAGES = {
    "chat": {
        "view": ("anchored", 420, 480, 20),  # bottom left, margin 20
        "requests": {"online.players": "You\nMarisol\nhost_sam\nmod_kay\ndockside_dan\nTommy\nlena_v"},
        "events": [
            {"name": "online.chat", "data": {"from": "SixM", "text": "Welcome to SixM Online. Type /help for commands.", "kind": "notice"}},
            {"name": "online.chat", "data": {"from": "Marisol", "text": "anyone up for a race at vice dock?"}},
            {"name": "online.chat", "data": {"from": "host_sam", "role": "owner", "text": "race starts in 2 min, meet at the marina"}},
            {"name": "online.chat", "data": {"from": "dockside_dan", "text": "omw"}},
            {"name": "online.chat", "data": {"from": "", "text": "Commands: /help /players /tp <name>", "kind": "reply"}},
        ],
    },
    "players": {"view": ("hud",), "requests": {"online.players.list": PLAYERS}, "events": []},
    "notifications": {
        "view": ("hud",),
        "requests": {},
        "events": [
            {"name": "notify.push", "data": {"kind": "success", "title": "Race won", "text": "+$2,500 race winnings"}},
            {"name": "notify.push", "data": {"kind": "info", "title": "Marisol joined", "text": "7 players in SixM Online"}},
            {"name": "notify.push", "data": {"kind": "warning", "title": "Server restart", "text": "The server restarts in 10 minutes."}},
        ],
    },
    "hud": {
        "view": ("hud",),
        "requests": {"sixm.session.get": SESSION, "hud.snapshot": {}},
        "events": [{"name": "hud.status", "at": 200, "data": {"speed": 84, "speed_unit": "km/h", "gear": 3, "fuel": 62}}],
    },
}


def page_html(ui: pathlib.Path, page: str, stub: pathlib.Path) -> str:
    html = (ui / page / "index.html").read_text(encoding="utf-8")
    html = html.replace('src="/_msix/msix-ui.js"', f'src="{stub.as_uri()}"')
    base = (ui / page).as_uri() + "/"
    # Animations held at 2 s in, so every screenshot shows the settled state (fade-ins done, the list's 4 s fade not
    # yet out), whatever headless Edge's timing.
    settle = ("<style>*, *::before, *::after { animation-delay: -2s !important; animation-play-state: paused !important; "
              "transition: none !important; }</style>")
    return re.sub(r"<head>", f'<head>\n  <base href="{base}">\n  {settle}', html, count=1)


def shoot(html_path: pathlib.Path, png: pathlib.Path, w: int, h: int):
    profile = tempfile.mkdtemp(prefix="sixm-cef-preview-")
    subprocess.run([EDGE, "--headless=new", "--disable-gpu", "--hide-scrollbars", "--no-first-run",
                    f"--user-data-dir={profile}", "--allow-file-access-from-files", "--force-device-scale-factor=1",
                    "--default-background-color=00000000", f"--window-size={w},{h}", "--virtual-time-budget=2500",
                    f"--screenshot={png}", html_path.as_uri()], check=True, capture_output=True, timeout=60)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--ui", required=True, type=pathlib.Path)
    ap.add_argument("--out", required=True, type=pathlib.Path)
    ap.add_argument("--frame", action="append", default=[], type=pathlib.Path, help="hud-preview render(s) to lay the views on")
    ap.add_argument("--only", default="")
    a = ap.parse_args()
    a.ui, a.out = a.ui.resolve(), a.out.resolve()
    a.out.mkdir(parents=True, exist_ok=True)
    work = a.out / "_pages"
    work.mkdir(exist_ok=True)
    for page, spec in PAGES.items():
        if a.only and a.only != page:
            continue
        fixture = {"requests": spec["requests"], "events": spec["events"]}
        stub = work / f"{page}-stub.js"
        stub.write_text(STUB.replace("__FIXTURE__", json.dumps(fixture)), encoding="utf-8")
        html = work / f"{page}.html"
        html.write_text(page_html(a.ui, page, stub), encoding="utf-8")
        for frame_path in a.frame:
            frame = Image.open(frame_path).convert("RGBA")
            fw, fh = frame.size
            view = spec["view"]
            vw, vh = (view[1], view[2]) if view[0] == "anchored" else (fw, fh)
            shot = work / f"{page}-{vw}x{vh}.png"
            if view[0] == "anchored":
                # Headless Edge keeps a minimum window width: lay the page out in an iframe of the view's exact size.
                frame_html = work / f"{page}-frame.html"
                frame_html.write_text(f'<!doctype html><html><body style="margin:0;background:transparent">'
                                      f'<iframe src="{html.as_uri()}" style="border:0;width:{vw}px;height:{vh}px;display:block" '
                                      f'allowtransparency="true"></iframe></body></html>', encoding="utf-8")
                shoot(frame_html, shot, max(vw, 800), max(vh, 600))
                layer = Image.open(shot).convert("RGBA").crop((0, 0, vw, vh))
            else:
                shoot(html, shot, vw, vh)
                layer = Image.open(shot).convert("RGBA")
            x, y = (view[3], fh - view[3] - vh) if view[0] == "anchored" else (0, 0)
            frame.alpha_composite(layer, (x, y))
            out = a.out / f"cef-{page}-{fw}x{fh}.png"
            frame.convert("RGB").save(out)
            print(out)


if __name__ == "__main__":
    main()
