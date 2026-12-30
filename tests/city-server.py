"""The city page's money against the real server and economy: the online preset starts every resource, a player deposits,
withdraws, buys a business, and finds all of it after a restart.
With interact-tests as well: a player buys a business with press E at its street point
and starts a supply run there. (Its person needs a real game: the stand-in lets the people it runs walk away.)
usage: city-server.py <sixm-server> <sixm-client> [interact-tests]   (no game, no window)"""
import json, os, shutil, subprocess, sys, tempfile, time
from pathlib import Path

repo = Path(__file__).resolve().parents[1]
server, client = Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve()
failed = []


def check(ok, text):
    print("[ ok ]" if ok else "[FAIL]", text)
    if not ok:
        failed.append(text)


root = Path(tempfile.mkdtemp(prefix="sixm-city-"))
preset = (repo / "server/presets/online/gameplay.toml").read_text(encoding="utf-8")
(root / "resources").mkdir()
shutil.copytree(repo / "server/data/resources/gameplay.characters", root / "resources/gameplay.characters")
names = [l.split('"')[1] for l in preset.split("[grants]")[1].splitlines() if l.startswith('"') and '" = [' in l]
for name in names:
    if (repo / "server/examples" / name).is_dir():
        shutil.copytree(repo / "server/examples" / name, root / "resources" / name)
for name in ["server.toml", "vehicle-catalogue.json"]:
    shutil.copy(repo / "server/presets/online" / name, root / name)
for name in ["runtime-capabilities.json", "appearance-catalogue.larp.json"]:
    shutil.copy(repo / "server/data" / name, root / name)
(root / "gameplay.toml").write_text(preset.replace('authentication = "sixm"', 'authentication = "synthetic"').replace("command_burst = 10", "command_burst = 60"),
                                    encoding="utf-8")


def ui(i, method, **params):
    return "ui " + json.dumps({"id": i, "method": method, "params": params})


def act(i, tab, action, **more):
    return ui(i, "online.city.act", tab=tab, action=action, **more)


def play(seconds, at=None, presses=(), **players):
    """Runs the server with these stand-in players (name = commands); returns ({name: {id: reply}}, server log).
    at: where they come in. presses: options of the prompts the first of them presses.
    With `at` they walk up and down the 20 m east of it."""
    port = 30950 + int(time.time() * 1000) % 40
    with tempfile.TemporaryFile(mode="w+t", encoding="utf-8", errors="replace") as log:
        p = subprocess.Popen([str(server), "--data", str(root), "--port", str(port), "--run-ms", str(seconds * 1000), "--diagnostics-ms", "0", "--console", "1",
                              *(["--world-id", "9", "--spawn-x", str(at[0]), "--spawn-y", str(at[1]), "--spawn-z", str(at[2])] if at else [])],
                             cwd=root, stdin=subprocess.PIPE, stdout=log, stderr=subprocess.STDOUT, text=True,
                             env={k: v for k, v in os.environ.items() if k != "SIXM_MODE"})
        time.sleep(3)
        p.stdin.write("resource list\n")
        p.stdin.flush()
        running, out = {}, {}
        for name, commands in players.items():
            (root / f"{name}.cmd").write_text("\n".join(["pause 2500", *commands]) + "\n")
            running[name] = subprocess.Popen([str(client), "--port", str(port), "--login", f"synthetic:{name}", "--commands-file", str(root / f"{name}.cmd"),
                                              "--duration-ms", str((seconds - 4) * 1000),
                                              *(["--shared-world", "1"] if at else []), *(["--interact-pid", str(os.getpid())] if presses and not running else [])], stdout=open(root / f"{name}.out", "w", encoding="utf-8"),
                                             stderr=subprocess.DEVNULL)
        for option in presses:
            g = subprocess.run([str(sys.argv[3]), "game", str(os.getpid()), option], capture_output=True, text=True, timeout=60)
            check(g.returncode == 0, f"the prompt has '{option}', pressed: {(g.stdout + g.stderr).strip()}")
            time.sleep(1.5)
        for name, c in running.items():
            c.wait(timeout=seconds + 30)
            out[name] = {}
            for line in (root / f"{name}.out").read_text(encoding="utf-8", errors="replace").splitlines():
                row = json.loads(line) if line.startswith("{") else {}
                if row.get("event") == "result" and row.get("text", "").startswith("{"):
                    reply = json.loads(row["text"])
                    out[name][reply.get("id")] = reply
        try:
            p.communicate(timeout=seconds + 30)
        except subprocess.TimeoutExpired:
            p.kill()
        log.seek(0)
        text = log.read()
    return out, text


out, log = play(24, alice=[ui(2, "online.city.view", tab="bank"), act(3, "bank", "deposit", amount=60000), act(4, "bank", "withdraw", amount=10000),
               "pause 1500", ui(5, "online.city.view", tab="bank", sub="log"), act(6, "business", "buy", id="down-time-cafe", amount=45000),
               act(7, "business", "buy", id="down-time-cafe", amount=45000, sure=True), "pause 1500", ui(8, "online.city.view", tab="business"),
               ui(9, "online.city.view", tab="homes"), ui(10, "online.city.view", tab="jobs"), "pause 1500", ui(11, "online.city.view", tab="goals"),
               ui(15, "online.city.view", tab="here"), ui(16, "online.city.start"),
               act(12, "jobs", "start", id="courier"), act(13, "jobs", "start", id="taxi"), act(14, "business", "supply", id="down-time-cafe")])
r = out["alice"]
listing = next((json.loads(l)["output"] for l in log.splitlines() if l.startswith("{") and '"console"' in l and " started" in l), "")
for name in ["online.jobs.courier", "online.business", "online.city", "online.property", "online.furniture", "online.jobs.taxi"]:
    check(any(l.split()[0] == name and l.endswith(" started") for l in listing.splitlines()), f"{name} started")
check("resource_failed" not in log and "resource_permissions_missing" not in log, "nothing failed to start, no grant is missing")


def sold_by(v):
    """The homes that can be sold; the free one is only listed."""
    return [x["id"] for x in v.get("rows", []) if not x.get("info")]


def result(i):
    return r.get(i, {}).get("result") or {}


start = result(2)
check(start.get("cash", 0) >= 100000, f"the bank shows the player's money: {start.get('cash')} and {start.get('bank')}")
check(r.get(3, {}).get("ok") and r.get(4, {}).get("ok"), f"deposit and withdraw: {r.get(3)} {r.get(4)}")
lines = [(x["title"], x["right"]) for x in result(5).get("rows", [])]
check(len(lines) >= 4 and any(x[1] == "+$60,000" for x in lines), f"the payments: {lines}")
check(result(6).get("ask", {}).get("amount") == 45000, f"buying asks first: {r.get(6)}")
check("is yours" in str(result(7).get("text")), f"then buys: {r.get(7)}")
after = result(8)
check(after.get("cash", 0) + after.get("bank", 0) == start.get("cash", 0) + start.get("bank", 0) - 45000, "exactly the price is gone")
check(after.get("rows", [{}])[0].get("acts", [{}])[0].get("a") == "collect", f"it is theirs: {after.get('rows', [{}])[0]}")
check([len(result(i).get("rows", [])) for i in (9, 10, 11)] == [2, 6, 4], f"homes, jobs and goals answer: {[r.get(i, {}).get('message', len(result(i).get('rows', []))) for i in (9, 10, 11)]}")
now = result(15)
sections = [x["acts"][0].get("open") for x in now.get("rows", [])[now.get("here", 0):]]
check(sections == ["homes", "business", "jobs", "goals", "bank"], f"what is here, then every section one step away: {now}")
check(not result(16).get("tab"), f"nothing asked for a section: {r.get(16)}")
check([r.get(i, {}).get("code") for i in (12, 13)] == ["invalid"] * 2, f"no vehicle: refused with a sentence: {[r.get(i, {}).get('message') for i in (12, 13)]}")
check(r.get(14, {}).get("ok"), f"a supply run can be taken on foot, the car comes later: {r.get(14)}")

out, log = play(14, alice=[ui(1, "online.city.view", tab="business"), act(2, "business", "sell", id="down-time-cafe", amount=27000, sure=True), "pause 1500",
               ui(3, "online.city.view", tab="business"), act(4, "business", "sell", id="down-time-cafe", amount=27000, sure=True)])
r = out["alice"]
check(result(1).get("cash") == after.get("cash") and result(1).get("rows", [{}])[0].get("acts", [{}])[0].get("a") == "collect", "after a restart: the same money, still theirs")
check(result(3).get("bank") == (result(1).get("bank") or 0) + 27000 and r.get(4, {}).get("code") == "not_owner", f"sold once: {r.get(2)} {r.get(4)}")

# A home from Alice to Bob while she is away; then both are here and Bob sends her money.
HOME = "starlet-motel"
out, log = play(15, alice=[ui(1, "online.property.buy", id=HOME), "pause 3000", act(2, "homes", "list", id=HOME, amount=10000, sure=True), "pause 1500",
                           ui(3, "online.city.view", tab="bank")])
r = out["alice"]
check(r.get(1, {}).get("ok") and "for sale" in str(result(2).get("text")), f"bought and put up for sale: {r.get(1, {}).get('message', '')} {r.get(2)}")
hers = result(3)
out, log = play(18, bob=[ui(6, "online.city.view", tab="homes", sub="mine"), ui(1, "online.city.view", tab="homes"), act(7, "homes", "buy", id="1"), act(2, "homes", "buy", id="1", amount=10000, sure=True), "pause 2500",
                         ui(3, "online.city.view", tab="homes", sub="mine"), ui(4, "online.city.view", tab="homes"),
                         act(5, "homes", "buy", id="1", amount=10000, sure=True),
                         act(8, "homes", "list", id=HOME, amount=8500, sure=True), ui(9, "online.city.view", tab="bank")])
r = out["bob"]
check(any(x["id"] == "1" and x["right"] == "$10,000" for x in result(1).get("rows", [])), f"Bob sees it: {result(1).get('rows')}")
check("You bought" in str(result(2).get("text")), f"and buys it: {r.get(2)}")
check(sold_by(result(3)) == [HOME] and len(result(3)["rows"]) == 2 and result(3).get("cash") == 90000, f"it is his, for the price: {result(3)}")
check(r.get(5, {}).get("code") == "not_found", "once")
asked = result(7).get("ask", {}).get("text", "")
check(", furnished" in asked and "buys it back for $5,100" in asked, f"the furniture resource said that it moves the pieces: {asked}")
check(r.get(8, {}).get("code") == "unavailable" and "from a player" in r.get(8, {}).get("message", ""), f"not sold on at once: {r.get(8)}")
left = next((x["text"] for x in result(9).get("rows", []) if x["id"] == "send"), "")
check(left in ("$3,500 left today", "$98,500 left today"), f"the $1,500 above its own price count as sent: {left}")
check(sold_by(result(6)) == [], f"nothing to sell yet: {result(6).get('rows')}")
check('"level":"error"' not in log, "no errors in the server's log")
out, log = play(18, alice=["pause 500", ui(1, "online.city.view", tab="bank"), ui(2, "online.city.view", tab="homes", sub="mine"), "pause 7000",
                           ui(3, "online.city.view", tab="bank")],
                bob=[act(1, "bank", "deposit", amount=5000), "pause 1500", ui(2, "online.city.view", tab="bank", sub="send"),
                     # Alice's session number is one of these; the others are not here. The last round is the same yes again.
                     *[act(10 * n + k, "bank", "send", id=str(k), amount=3000, **({"sure": True} if n > 1 else {})) for n in (1, 2, 3) for k in range(1, 9)]])
r = out["alice"]
check(result(1).get("bank") == hers.get("bank", 0) + 9500, f"Alice was paid while she was away, less 5 %: {hers.get('bank')} -> {result(1).get('bank')}")
check(sold_by(result(2)) == [], f"she no longer owns it: {result(2).get('rows')}")
check(result(3).get("bank") == result(1).get("bank", 0) + 3000, f"Bob's $3,000 arrived, once: {result(3).get('bank')}; {[x.get('result', x.get('message')) for x in out['bob'].values()]}")
if len(sys.argv) > 3:
    here = [ui(1, "online.city.view", tab="here")]
    out, log2 = play(30, at=(-242.9, -112.1, 2.2), presses=["buy", "confirm"], carl=["pause 16000", *here])
    rows = (out["carl"].get(1, {}).get("result") or {}).get("rows", [])
    check(rows and rows[0]["id"] == "business:washed-ashore" and rows[0]["acts"][0]["a"] == "collect", f"press E bought it, City shows it here: {rows[:1]}")
    out, log3 = play(34, at=(-242.9, -112.1, 2.2), presses=["supply"], carl=["pause 20000", *here])
    rows = (out["carl"].get(1, {}).get("result") or {}).get("rows", [])
    check(any("Load at the supplier" in str(x.get("text")) for x in rows), f"the supply run began with press E: {rows[:2]}")
    log = log2 + log3
    check('"level":"error"' not in log, "no errors in the server's log with press E")
if failed:
    print("\n".join(l for l in log.splitlines() if "error" in l or "warn" in l)[-4000:])
print("city-server:", "FAILED" if failed else "PASSED")
shutil.rmtree(root, ignore_errors=True)
sys.exit(1 if failed else 0)
