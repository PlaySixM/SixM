"""The join token's perks on a real server: signed tokens of a development issuer over TLS, the official preset, online.perks on.
A badge in the chat and the player list, the gift once, a later time, the word gone, odd claims that must not stop a join.
usage: perks-server.py <sixm-server> <sixm-client> <sixm-auth-dev> [old]   (no game, no window)
old: the server is an earlier release (its own resources beside this repository's are not needed): the claim must change nothing."""
import json, os, shutil, subprocess, sys, tempfile, time
from pathlib import Path

repo = Path(__file__).resolve().parents[1]
server, client, authdev = (Path(p).resolve() for p in sys.argv[1:4])
OLD = sys.argv[4:] == ["old"]
HIDDEN = {"creationflags": subprocess.CREATE_NO_WINDOW} if os.name == "nt" else {}
failed, processes = [], []


def check(ok, text):
    print("[ ok ]" if ok else "[FAIL]", text, flush=True)
    if not ok:
        failed.append(text)


root = Path(tempfile.mkdtemp(prefix="sixm-perks-"))
data = root / "data"
preset = (repo / "server/presets/online/gameplay.toml").read_text(encoding="utf-8")
(data / "resources").mkdir(parents=True)
names = [l.split('"')[1] for l in preset.split("[grants]")[1].splitlines() if l.startswith('"') and '" = [' in l]
for name in names:
    source = repo / ("server/data/resources" if name == "gameplay.characters" else "server/examples") / name
    if source.is_dir() and not (OLD and name == "online.perks"):
        shutil.copytree(source, data / "resources" / name)
for name in ["server.toml", "vehicle-catalogue.json"]:
    shutil.copy(repo / "server/presets/online" / name, data / name)
for name in ["runtime-capabilities.json", "appearance-catalogue.larp.json"]:
    shutil.copy(repo / "server/data" / name, data / name)
if OLD:  # nothing of this version: the permission and the resource are not known there
    preset = "\n".join(l for l in preset.splitlines() if not l.startswith('"online.perks"'))
    toml = data / "resources/online.progression/config.toml"
    toml.write_text(toml.read_text(encoding="utf-8").replace(', "online.perks"', ""), encoding="utf-8")


def rows(path):
    out = []
    for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
        if line.startswith("{") and line.endswith("}"):
            try:
                out.append(json.loads(line))
            except ValueError:
                pass
    return out


def launch(name, *args, stdin=None):
    path = root / f"{name}.log"
    p = subprocess.Popen([str(a) for a in args], cwd=root, stdin=stdin, stdout=path.open("w", encoding="utf-8"), stderr=subprocess.STDOUT,
                         text=True, env={k: v for k, v in os.environ.items() if k != "SIXM_MODE"}, **HIDDEN)
    processes.append(p)
    return p, path


def wait_for(path, event, seconds=60):
    end = time.time() + seconds
    while time.time() < end:
        for row in rows(path):
            if row.get("event") == event:
                return row
        time.sleep(.1)
    raise RuntimeError(f"no {event}: {path.read_text(encoding='utf-8', errors='replace')[-3000:]}")


subprocess.run([str(authdev), "keygen", str(root / "keys"), "--kid", "key-one"], check=True, capture_output=True, **HIDDEN)
_, issuer_log = launch("issuer", authdev, "serve", root / "keys", "--port", "0")
issuer = f"http://127.0.0.1:{wait_for(issuer_log, 'listen')['port']}"


def start(name, enabled=True):
    text = preset.replace('issuer = "https://auth.sixm.win"', f'issuer = "{issuer}"').replace("require_online_status = true", "require_online_status = false")
    text = text.replace("command_burst = 10", "command_burst = 60")
    assert issuer in text
    if not OLD:
        text += f'\n[resource_config."online.perks"]\nenabled = {str(enabled).lower()}\ngift_after_join_s = 0\nlink = "example.com/perks"\n'
    (data / "gameplay.toml").write_text(text, encoding="utf-8")
    p, log = launch(name, server, "--data", data, "--port", "0", "--tls", "required", "--diagnostics-ms", "0", "--console", "1", stdin=subprocess.PIPE)
    listen = wait_for(log, "listen")
    wait_for(log, "auth_ready")
    return p, log, listen["port"], next(r["pin"] for r in rows(log) if r.get("pin"))


def stop(p):
    p.stdin.close()
    p.terminate()
    p.wait(timeout=30)


count = 0


def join(run, player, perks, commands, seconds):
    """A player's game: signs in with a fresh token carrying `perks` (None: no claim) and says these commands."""
    global count
    count += 1
    name = f"{player.lower()}-{count}"
    _, _, port, pin = run
    token = root / f"{name}.token"
    subprocess.run([str(authdev), "sign", str(root / "keys"), "--iss", issuer, "--aud", "pin:" + pin, "--sub", f"sxm_{player.lower()}00001",
                    "--name", player, "--out", str(token), *(["--perks", perks] if perks is not None else [])], check=True, capture_output=True, **HIDDEN)
    (root / f"{name}.cmd").write_text("\n".join(commands) + "\n")
    return launch(name, client, "--port", port, "--tls-pin", pin, "--login-file", token, "--commands-file", root / f"{name}.cmd",
                  "--duration-ms", seconds * 1000)


def said(path):
    return [r.get("text", "") for r in rows(path) if r.get("event") == "result"]


def events(path, name):
    out = []
    for r in rows(path):
        for v in r.values():
            if isinstance(v, str) and f'"{name}"' in v:
                try:
                    d = json.loads(v)
                except ValueError:
                    continue
                if d.get("name") == name:
                    out.append(d["data"])
    return out


def ui(i, method, **params):
    return "ui " + json.dumps({"id": i, "method": method, "params": params})


def replies(path):
    out = {}
    for t in said(path):
        if t.startswith("{"):
            d = json.loads(t)
            out[d.get("id")] = d.get("result") or d
    return out


if 86400 - time.time() % 86400 < 300:  # one UTC day for the whole run
    time.sleep(86400 - time.time() % 86400 + 1)
now = int(time.time())
BANK = ui(1, "online.city.view", tab="bank")
AGAIN = ui(2, "online.city.view", tab="bank")
LIST = ui(3, "online.players.list")
ODD = ['{"holder":-5}', '{"holder":99999999999999999999999}', '"yes"', '{"holder":"%d"}' % now, '{"holder":%d}' % (now + 86400), '[]', '{"more":{"a":[1]}}']


def finish(*players):
    for p, _ in players:
        p.wait(timeout=120)


try:
    if OLD:
        run = start("old")
        for perks in ['{"holder":%d}' % (now - 90 * 86400), '{"holder":%d,"badge":false,"new":[1]}' % (now - 90 * 86400), *ODD]:
            c = join(run, "Ada", perks, ["pause 500", "balance"], 3)
            finish(c)
            login = next((r for r in rows(c[1]) if r.get("event") == "login"), {})
            check(login.get("ok") is True, f"an earlier release lets them in with perks = {perks}: {login.get('text')}")
        stop(run[0])
    else:
        run = start("off", enabled=False)
        a = join(run, "Ada", '{"holder":%d}' % (now - 90 * 86400), ["pause 3000", "perks", "chat hello", ui(3, "online.players.list")], 8)
        finish(a)
        check(rows(a[1]) and any(r.get("event") == "login" and r.get("ok") for r in rows(a[1])), "off: joins")
        text = a[1].read_text(encoding="utf-8")
        check("MEMBER" not in text and "Daily gift" not in text, "off: no badge and no gift")
        check(any("unknown" in t.lower() for t in said(a[1])), f"off: no /perks: {said(a[1])}")
        stop(run[0])

        run = start("on")
        a = join(run, "Ada", '{"holder":%d}' % (now - 90 * 86400), ["pause 2500", BANK, "chat hello", "pause 36000", AGAIN, "perks", LIST], 44)
        time.sleep(1)
        b = join(run, "Bea", '{"holder":%d,"badge":false}' % (now - 3600), ["pause 2500", BANK, "pause 3000", "chat hi", "pause 32000", AGAIN, "perks", LIST], 43)
        c = join(run, "Cy", None, ["pause 40000", "perks"], 43)
        odd = [join(run, f"Odd{chr(97 + i)}", perks, ["pause 1000", "perks"], 5) for i, perks in enumerate(ODD)]
        finish(a, b, c, *odd)
        ra, rb = replies(a[1]), replies(b[1])
        cash = [ra.get(i, {}).get("cash") for i in (1, 2)]
        check(None not in cash and cash[1] - cash[0] == 10000, f"the gift is in the wallet: {cash}")
        lines = [d.get("text") for d in events(a[1], "online.notify")]
        check(lines.count("Daily gift: +$10,000") == 1, f"one line about it: {lines}")
        check([rb.get(i, {}).get("cash") for i in (1, 2)] == [rb.get(1, {}).get("cash")] * 2 and rb.get(1, {}).get("cash") is not None,
              "an hour is not 24: no gift")
        names = {r["name"]: r for r in rb.get(3, {}).get("players", [])}
        check(names.get("Ada [MEMBER]", {}).get("badge") == "MEMBER" and "Bea" in names and "Cy" in names, f"the player list: {sorted(names)}")
        chat = [(d.get("from"), d.get("name_color")) for d in events(b[1], "online.chat")]
        check(("Ada [MEMBER]", "yellow") in chat or ("Ada [MEMBER]", "yellow") in [(d.get("from"), d.get("name_color")) for d in events(a[1], "online.chat")],
              f"the chat: {chat}")
        check(("Bea", None) in [(d.get("from"), d.get("name_color")) for d in events(a[1], "online.chat")], "a hidden badge stays hidden")
        check(any("Badge: MEMBER. Daily gift: $10,000, paid today" in t for t in said(a[1])), f"/perks: {said(a[1])[-2:]}")
        check(any("Badge: hidden. Daily gift: $10,000, the first one in 2" in t for t in said(b[1])), f"/perks: {said(b[1])[-2:]}")
        check(any(t.startswith("You have no perks here") for t in said(c[1])), f"/perks for the others: {said(c[1])}")
        for perks, o in zip(ODD, odd):
            check(any(r.get("event") == "login" and r.get("ok") for r in rows(o[1])) and any(t.startswith("You have no perks here") for t in said(o[1])),
                  f"joins, without perks: {perks}")
        # Back with a new token: a later time, then none. Nothing more is paid today.
        a = join(run, "Ada", '{"holder":%d}' % (now - 7200), ["pause 2500", BANK, "pause 34000", AGAIN, "perks"], 41)
        finish(a)
        ra = replies(a[1])
        check(ra.get(1, {}).get("cash") == ra.get(2, {}).get("cash") == cash[1], f"back with a later time: nothing more: {ra.get(1, {}).get('cash')}")
        check(any("paid today, the next one in" in t for t in said(a[1])), f"/perks: {said(a[1])[-1:]}")
        a = join(run, "Ada", None, ["pause 2500", "perks", "chat again", LIST], 7)
        finish(a)
        check(any(t.startswith("You have no perks here") for t in said(a[1])) and "Ada" in [r["name"] for r in replies(a[1]).get(3, {}).get("players", [])],
              "back without the word: no perks, no badge")
        stop(run[0])
        check("resource_failed" not in run[1].read_text(encoding="utf-8", errors="replace") and "resource_permissions_missing" not in run[1].read_text(encoding="utf-8", errors="replace"),
              "nothing failed to start, no grant is missing")

        run = start("again")
        a = join(run, "Ada", '{"holder":%d}' % (now - 90 * 86400), ["pause 2500", BANK, "pause 34000", AGAIN], 40)
        finish(a)
        ra = replies(a[1])
        check(ra.get(1, {}).get("cash") == ra.get(2, {}).get("cash") == cash[1], "after a restart: still one gift today")
        stop(run[0])

        shutil.rmtree(data / "resources/online.perks")
        run = start("without")
        a = join(run, "Ada", '{"holder":%d}' % (now - 90 * 86400), ["pause 1500", "chat hello"], 5)
        finish(a)
        check(any(r.get("event") == "login" and r.get("ok") for r in rows(a[1])), "a server without the resource's folder starts and lets them in")
        stop(run[0])
finally:
    for p in processes:
        if p.poll() is None:
            p.kill()
print(f"{len(failed)} failed (logs in {root})" if failed else "perks: ok")
if not failed:
    shutil.rmtree(root, ignore_errors=True)
sys.exit(bool(failed))
