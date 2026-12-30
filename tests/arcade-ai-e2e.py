"""SixM Arcade with AI players on a real server: one person alone in a room, all thirty games, each a whole match.

python tests/arcade-ai-e2e.py <sixm-server> <sixm-client> [set, or game,game/game,...] [seconds] [a released sixm-client]

The arcade is the real one with its own settings, [arena] max_ai too. The people are sixm-client --arena-bot wait: they come in as a
game does, call what the page calls (arcade.core.pick, quick, tour, create, leave) and play by what they see (client/arena_brain.hpp).
arcade_ai_eyes.lua looks on in a copy of the resource. Sets "one" and "two": fifteen games each, four servers side by side. Set
"more": people coming, leaving, crashing, watching, a team game, a Tour, a private match. Set "full": eight rooms on one server.
Set "old": a client that knows no arenas beside a match (a released one: its path is the last argument).
Nothing opens a window. Prints ARCADE AI PASSED.
"""
import json
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

server, client = Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve()
WHAT = sys.argv[3] if len(sys.argv) > 3 else "one"
longest = int(sys.argv[4]) if len(sys.argv) > 4 else 360
released = Path(sys.argv[5]).resolve() if len(sys.argv) > 5 else client
repo = Path(__file__).resolve().parents[1]
root = Path(tempfile.mkdtemp(prefix="sixm-arcade-ai-"))
processes, failures, lock = [], 0, threading.Lock()
STOP = ".sixm-stop-" + "0c" * 16
MODEL = "ambient_activewear"
# Game: how many a good match has (AI players: one less with one person), what the AI players must have done at least, in the whole match:
# a count of the eyes, or "score", "home", "out": how many times one of them scored, came home, was out.
GAMES = {
    "trapdoor": (8, {"step_ai": 60, "out": 8}), "callout": (8, {"step_ai": 20}), "paint": (8, {"step_ai": 400}), "quiz": (8, {"score": 4}),  # callout: one round, and it ends 12 s after the only person fell: 30 to 50 steps, 0 to 7 falls seen
    "glass": (8, {"step_ai": 20, "fell_ai": 2, "score": 7}), "ringout": (8, {"shoved_by_ai": 5, "out": 7}), "beam": (8, {"out": 6}), "gaps": (6, {"out": 4, "score": 5}),
    "skyline": (8, {"score": 7, "home": 2}), "tide": (8, {"step_ai": 80}), "tilt": (6, {"score": 5}), "hotcase": (6, {"out": 1}), "crown": (6, {"score": 3}),
    "lastspace": (6, {"out": 2}), "derby": (6, {"car_hit_by_ai": 6, "out": 3}), "carfloor": (6, {"step_ai": 40, "out": 6}), "ladder": (6, {"hit_by_ai": 15, "score": 3}),
    "clash": (8, {"hit_by_ai": 15, "score": 3}), "laststand": (6, {"hit_by_ai": 8, "died_ai": 3}), "outbreak": (6, {"hit_by_ai": 4, "score": 4}), "freeze": (8, {"home": 5, "score": 14}),
    "minefield": (8, {"score": 14, "home": 3}), "shuffle": (8, {"score": 4}), "flagrun": (8, {"score": 1}), "traps": (6, {"score": 5}), "trails": (6, {"out": 1}),  # a round ends 12 s after the only person is cut, often within 15 s: 1 to 6 out in 10 matches
    "sixty": (6, {"step_ai": 100}), "swap": (6, {"score": 4}), "pickup": (6, {"score": 8, "home": 2}), "pindown": (6, {"score": 4}),
}
EVEN = {"clash", "flagrun"}
SETS = {
    "one": [["trapdoor", "derby", "clash", "quiz"], ["ringout", "carfloor", "ladder", "glass"], ["skyline", "hotcase", "paint", "lastspace"], ["tilt", "callout", "crown"]],
    "two": [["freeze", "laststand", "sixty", "beam"], ["minefield", "traps", "trails", "gaps"], ["shuffle", "swap", "outbreak", "tide"], ["flagrun", "pickup", "pindown"]],
    "full": [["trapdoor", "derby", "clash", "ringout", "paint", "laststand", "pickup", "quiz"]],
}


def check(ok, what):
    global failures
    with lock:
        print(("[ ok ] " if ok else "[FAIL] ") + what, flush=True)
        failures += 0 if ok else 1
    return ok


class Program:
    """A program whose lines are kept as they come."""

    def __init__(self, name, exe, args):
        self.name, self.lines = name, []
        self.p = subprocess.Popen([str(exe), *map(str, args)], cwd=root, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                  creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        processes.append(self.p)
        threading.Thread(target=self.read, daemon=True).start()

    def read(self):
        with open(root / f"{self.name}.jsonl", "ab") as keep:
            for raw in self.p.stdout:
                keep.write(raw)
                keep.flush()
                try:
                    row = json.loads(raw)
                except (json.JSONDecodeError, UnicodeDecodeError):
                    continue
                if isinstance(row, dict):
                    row["_at"] = time.time()
                    self.lines.append(row)

    def rows(self, event, since=0, **want):
        return [r for r in self.lines[since:] if r.get("event") == event and all(r.get(k) == v for k, v in want.items())]

    def wait(self, event, seconds=20, since=0, **want):
        end = time.time() + seconds
        while time.time() < end:
            if found := self.rows(event, since, **want):
                return found[0]
            time.sleep(.02)
        return None

    def type(self, line):
        self.p.stdin.write((line + "\n").encode())
        self.p.stdin.flush()


class Person(Program):
    """Somebody whose game is not there: calls what the page calls, and plays by itself."""

    def __init__(self, s, name, exe=client, bot=True, arenas=True):
        self.calls, self.server, self.clicked = 0, s, 0
        plays = ["--arena-bot", "wait", "--arena-bot-model", MODEL] if bot else ["--smooth-sync", 1, "--vehicles", 1, *(["--arena-trial", 1] if arenas else [])]
        super().__init__(f"{s.name}-{name}", exe, ["--port", s.port, "--login", f"synthetic:{name.split('.')[0]}", "--shared-world", 1, "--duration-ms", (longest + 120) * 1000,
                                                      "--interactive", 1, *plays])
        w = self.wait("active", 30)
        if not w:
            raise SystemExit(f"FAILED: {name} never got in (evidence {root})")
        self.id, self.entity = str(w["session"]), w["entity"]

    def ui(self, method, seconds=8, **params):
        """The reply of a call of the page: its result, or {"code": ...}."""
        if method != "state":   # the room takes four clicks a second from one person
            time.sleep(max(0, self.clicked + .3 - time.time()))
            self.clicked = time.time()
        self.calls += 1
        since = len(self.lines)
        self.type("ui " + json.dumps({"id": self.calls, "method": "arcade.core." + method, "params": params}))
        end = time.time() + seconds
        while time.time() < end:
            for r in self.rows("result", since):
                try:
                    m = json.loads(r["text"])
                except (json.JSONDecodeError, KeyError):
                    continue
                if isinstance(m, dict) and str(m.get("id")) == str(self.calls):
                    return m.get("result") if m.get("ok", True) and "result" in m else m.get("error") or m
            time.sleep(.02)
        return {"code": "silent"}

    def room(self):
        return self.ui("state").get("room") or {}

    def until(self, fn, seconds):
        end = time.time() + seconds
        while time.time() < end:
            if fn(r := self.room()):
                return r
            time.sleep(.4)
        return None

    def said(self, what, since=0, seconds=8):
        return self.wait("arena_bot", seconds, since, what=what)


class Server(Program):
    def __init__(self, name, whole=True):   # whole: it wants a game's whole join, as the real ones do
        self.data = root / name
        prepare(self.data)
        join = ["--require-runtime-ready", 1, "--require-spawn-target", 1, "--marina-spawns", 1] if whole else []
        super().__init__(name, server, ["--data", self.data, "--bind", "127.0.0.1", "--port", 0, "--diagnostics-ms", 2000, *join, "--world-id", 7001, "--spawn-x", -33.07489, "--spawn-y", 43.542465, "--spawn-z", 2.792256, "--spawn-heading", 28.472508, "--console", 1, "--stop-file", STOP,
                                        "--run-ms", (longest + 120) * 1000])
        listen = self.wait("listen", 60)
        if not listen:
            raise SystemExit(f"FAILED: the server never listened (evidence {root})")
        self.port, self.talk = listen["port"], threading.Lock()

    def say(self, line):
        with self.talk:
            since = len(self.lines)
            self.type(line)
            r = self.wait("console", 10, since)
        return str(r["output"]) if r else ""

    def eyes(self, *what):
        out = self.say("script eyes " + " ".join(map(str, what)))
        out = out[out.index("eyes ") + 5:] if "eyes " in out else ""
        return out.replace('"', " ").replace("\\n", " ").strip()

    def seen(self, *what):
        """What the eyes say of a match, as a table; numbers are numbers."""
        return {k: int(v) if re.fullmatch(r"-?\d+", v) else v for k, v in re.findall(r"(\w+)=(\S+)", self.eyes(*what))}

    def players(self):
        """What the server says of itself to somebody who has not joined."""
        out = subprocess.run([str(client), "--port", str(self.port), "--query", "1"], cwd=root, capture_output=True, text=True, timeout=20, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0)).stdout
        return next((json.loads(line) for line in out.splitlines() if '"event":"status"' in line), {}).get("players")

    def stop(self):
        """The end of every server of this test: nobody left over, nothing refused, nothing complained about."""
        time.sleep(1)
        check(self.eyes("room") == "room=48", f"{self.name}: no AI player is left over, all 48 are free again: {self.eyes('room')}, {self.eyes('ai')}")
        refused = self.eyes("refused")
        check(refused.startswith("0"), f"{self.name}: the server refused no call: {refused[:900]}")
        bad = [r for r in self.lines if r.get("resource") == "arcade.core" and r.get("level") in ("warn", "error")]
        check(not bad, f"{self.name}: arcade.core has nothing to complain about: {[str(b.get('message') or b)[:200] for b in bad[:5]]}")
        check(not [r for r in self.lines if any(w in r.get("event", "") for w in ("kick", "strike", "violation", "protocol_error"))], f"{self.name}: nobody was punished")
        ticks = sorted(r["tick_p99_us"] for r in self.rows("net_stats") if "tick_p99_us" in r)
        (self.data / STOP).write_text("")
        r = self.wait("arena_stats", 30) or {}
        middle = ticks[len(ticks) // 2] if ticks else None
        check(middle is not None and middle < 10000, f"{self.name}: a tick at the 99th percentile: middle {middle} us, worst window {ticks[-1:]} (under 10000 of 50000); "
              f"AI bodies {r.get('ai_p50_us')} us a tick, 95% {r.get('ai_p95_us')} us, most {r.get('ai_max_us')} us; largest message {r.get('largest')}")
        left = self.wait("shutdown", 10) or {}
        check(left.get("entities", 99) == 0 or left.get("entities") is None, f"{self.name}: nothing of them is left in the world: {left}")


def prepare(data):
    shutil.copytree(repo / "server/data/resources", data / "resources")
    for rid in ["gameplay.lifecycle", "vehicles.freeroam", "online.freeroam", "online.chat", "arcade.core"]:
        shutil.copytree(repo / "server/examples" / rid, data / "resources" / rid)
    core = data / "resources" / "arcade.core"
    shutil.copy(repo / "tests/arcade_ai_eyes.lua", core / "test/eyes.lua")
    main = core / "main.lua"
    main.write_text('require("test.eyes").watch()\n' + main.read_text(encoding="utf8") + '\nrequire("test.eyes").answer()\n', encoding="utf8")
    for name in ["runtime-capabilities.json", "appearance-catalogue.larp.json", "server.toml"]:
        shutil.copy(repo / "server/data" / name, data / name)
    shutil.copy(repo / "server/presets/online/vehicle-catalogue.json", data / "vehicle-catalogue.json")
    (data / "gameplay.toml").write_text(f'''mode = "arcade"
[gameplay]
server_id = "sixm-arcade-ai-test"
database = "state/gameplay.db"
authentication = "synthetic"
[vehicles]
catalogue_file = "vehicle-catalogue.json"
[character_appearance]
catalogue_file = "appearance-catalogue.larp.json"
reportable_base_models = ["{MODEL}"]
''')


def did(s, game):
    """What the AI players scored, how often they came home and were out, and the rounds in words."""
    got, rounds = {"score": 0, "home": 0, "out": 0}, []
    for k in range(1, 7):
        r = s.seen("round", game, k)
        if not r:
            break
        rounds.append(f"{r['ms'] / 1000:.0f}s{' alone' if r['alone'] == 'true' else ''} {r['list']}")
        for one in str(r["list"]).split(","):
            pid, _, score, end = one.split(":")
            if not pid.startswith("+"):
                got["score"] += float(score) > 0
                got["home"] += end.startswith("h")
                got["out"] += end.startswith("o")
    return got, rounds


def match(s, p, game, table):
    """One person and AI players, a whole match of a game, from the menu back to the world."""
    fill, wants = GAMES[game]
    began = time.time()
    r = p.ui("pick", game=game).get("room") or {}
    if not check(r.get("state") == "lobby" and 0 < r.get("in_ms", 0) <= 12000 and r.get("ai"), f"{game}: a room with a clock of {r.get('in_ms')} ms, {len(r.get('ai') or [])} AI players in view"):
        return
    shown = len(r["ai"])
    while time.time() - began < 14 and r.get("state") == "lobby":
        shown = len(r.get("ai") or []) or shown
        time.sleep(.3)
        r = p.room()
    go = p.said("go", 0, 25)
    took = go["_at"] - began if go else 99
    check(took < 22, f"{game}: from the menu to GO in {took:.1f} s")
    time.sleep(1)
    m = s.seen("match", game)
    check(m.get("ai") == shown and (shown == fill - 1 or WHAT == "full" and shown >= 2), f"{game}: {m.get('ai')} AI players, {shown} were shown, {fill} make a good match")
    end = p.until(lambda r: r.get("state") == "results" or not r, longest - (time.time() - began))
    m = s.seen("match", game)
    length = time.time() - began
    if max([0, *(int(x) for x in str(m.get("still", "0")).split(","))]) > 12:
        print(f"       {game}: stood long: {s.eyes('stuck', game)}", flush=True)
    if not check(end and end.get("results"), f"{game}: it came to its end by itself, with places ({length:.0f} s, {m})"):
        return
    places = [x["place"] for x in end["results"]]
    check(len(places) == m["ai"] + 1 and places == sorted(places) and all(x == places.index(x) + 1 for x in places) and sum(bool(x.get("ai")) for x in end["results"]) == m["ai"],
          f"{game}: a place for each of {m['ai'] + 1}: {places}")
    check(m["missing"] == 0, f"{game}: all of them stood on the stage at GO {m.get('who', '')}")
    moved, still = [float(x) for x in str(m["moved"]).split(",")], [int(x) for x in str(m["still"]).split(",")]
    got, rounds = did(s, game)
    got.update({k: v for k, v in m.items() if isinstance(v, int)})
    check(sum(x > 5 for x in moved) >= len(moved) - 1, f"{game}: they move: {moved} m, longest on one spot {still} s")
    check(m["hung"] <= 5, f"{game}: nobody hangs in the air: {m['hung'] / 2} s at most {m.get('hung_at', '')}")
    # A full server has fewer AI players for each room.
    wants = {k: max(1, n * got.get("ai", 0) // (fill - 1)) for k, n in wants.items()}
    check(all(got.get(k, 0) >= n for k, n in wants.items()), f"{game}: they play it: {({k: got.get(k, 0) for k in wants})}, at least {wants}")
    check(m["faults"] == 0 and m["broken"] == "false" and m["rounds"] == m["round"], f"{game}: without a mistake: {m['rounds']} of {m['of']} rounds")
    since = len(p.lines)
    p.ui("leave")
    check(p.said("leave", since) is not None and not p.room(), f"{game}: back in the world")
    table[game] = {"players": m["ai"] + 1, "s": round(length), "wait": round(took), "did": got, "rounds": rounds, "moved": moved, "still": still}


def group(name, games, table):
    s = Server(name)
    people = {g: Person(s, g) for g in games}
    end = time.time() + 30
    while time.time() < end and len(s.rows("gameplay_spawn")) < len(games):
        time.sleep(.1)
    time.sleep(1)
    rounds = [threading.Thread(target=safely, args=(match, s, p, g, table)) for g, p in people.items()]
    for t in rounds:
        t.start()
        time.sleep(.3)
    counted = []
    while any(t.is_alive() for t in rounds):
        counted.append(s.players())
        time.sleep(5)
    check(set(counted) == {len(games)}, f"{name}: the server counts people only: {sorted(set(counted))} of {len(games)}")
    time.sleep(1)
    since = {p: len(p.lines) for p in people.values()}
    time.sleep(.5)
    check(not [r for p in people.values() for r in p.lines[since[p]:] if "(AI)" in str(r.get("player_name"))], f"{name}: no AI player is in anybody's sight any more")
    dead = [p.name for p in people.values() if p.p.poll() is not None]
    check(not dead, f"{name}: every person is still connected: {dead}")
    s.stop()


def enter(s, *names):
    people = [Person(s, n) for n in names]
    s.wait("gameplay_spawn", 30, 0)
    end = time.time() + 30
    while time.time() < end and len(s.rows("gameplay_spawn")) < len(names):
        time.sleep(.1)
    time.sleep(1)
    return people


def robots(room):
    return [p for p in room.get("players", []) if p.get("ai")]


def free(s, seconds=8):
    """How long until the server has all its AI players back."""
    began = time.time()
    while time.time() - began < seconds:
        if s.eyes("room") == "room=48":
            return time.time() - began
        time.sleep(.2)
    return None


def coming():
    """Somebody comes in the middle, watches an AI player, and plays in its place from the next round on."""
    s = Server("coming")
    ann, ben = enter(s, "ann", "ben")
    ann.ui("pick", game="trapdoor")
    check(ann.said("go", 0, 30) is not None, "coming: ann plays with AI players")
    before = ann.room()
    open_ = next((o for o in ben.ui("state").get("open") or [] if o.get("watch")), {})
    check(open_.get("players") == 1 and open_.get("ai") == 7, f"coming: the list says one person and seven AI players: {open_}")
    r = ben.ui("join", room=open_.get("room")).get("room") or {}
    check(any(p.get("me") and p.get("watch") for p in r.get("players", [])), "coming: ben watches first")
    w = ben.said("watches", 0, 12)
    time.sleep(6)
    them = {r["entity"] for r in ben.rows("remote") if "(AI)" in r["player_name"]}
    looked = {int(r["more"]) for r in ben.rows("arena_bot", what="watches")}
    mark = len(ben.lines)
    time.sleep(.5)
    check(w is not None and looked & them and len({r["entity"] for r in ben.rows("remote", mark)} & them) == 7, f"coming: looks at one after the other, AI players too, and sees all seven: {sorted(looked)} of {sorted(them)}")
    r = ann.until(lambda r: r.get("round") == 2 and r.get("state") == "playing" and any(p["name"] == "Ben" and not p.get("watch") for p in r["players"]), 150) or {}
    check(len(robots(r)) == 6 and len(r.get("players", [])) == 8, f"coming: in round 2 ben has the place of one of them: {len(robots(r))} AI players, {len(r.get('players', []))} in all")
    gone = {p["name"] for p in robots(before)} - {p["name"] for p in robots(r)}
    check(len(gone) == 1 and s.eyes("room") == "room=42", f"coming: {gone} went, the server has it back: {s.eyes('room')}")
    check(ben.said("go", ben.lines.index(w), 20) is not None, "coming: ben is let go with the others")
    end = ann.until(lambda r: r.get("state") == "results", 240) or {}
    rows = end.get("results") or []
    check(len(rows) == 8 and sum(bool(x.get("ai")) for x in rows) == 6 and {"Ann", "Ben"} <= {x["name"] for x in rows} and not gone & {x["name"] for x in rows}, f"coming: eight places, two of people: {[(x['place'], x['name'], x['points']) for x in rows]}")
    m = s.seen("match", "trapdoor")
    check(m.get("missing") == 0 and m.get("faults") == 0, f"coming: everybody had a place on the stage in every round: {m.get('missing')} {m.get('who', '')}")
    for p in (ann, ben):
        p.ui("leave")
    check(free(s) is not None, "coming: all AI players are gone with them")
    s.stop()


def leaving():
    """The only person goes, by the menu and by a crash, in every part of a match."""
    s = Server("leaving")
    ann, bob = enter(s, "ann", "bob")
    for game, when in [("glass", "play"), ("derby", "play"), ("clash", "loading")]:
        since = len(ann.lines)
        ann.ui("pick", game=game)
        ok = ann.said("go" if when == "play" else "enter", since, 35)
        time.sleep(3 if when == "play" else .5)
        had = s.eyes("room")
        ann.ui("leave")
        t = free(s)
        check(ok is not None and had != "room=48" and t is not None and t < 3, f"leaving: {game}, ann leaves while it is {when}ing: {had}, all gone after {t} s" .replace("loadinging", "loading"))
        check(ann.said("leave", since) is not None and not ann.room(), f"leaving: {game}: ann is back in the world")
    bob.ui("pick", game="paint")
    check(bob.said("go", 0, 35) is not None, "leaving: bob plays")
    time.sleep(2)
    bob.p.kill()
    t = free(s, 20)
    check(t is not None, f"leaving: bob's game crashes: the room and its AI players are gone after {t} s")
    check(not [o for o in ann.ui("state").get("open") or []], "leaving: and no room is left in the list")
    bob, = enter(s, "bob.2")
    check(not bob.room() and bob.ui("pick", game="paint").get("room", {}).get("state") == "lobby", "leaving: bob comes back and can play again")
    bob.ui("leave")
    s.stop()


def together():
    """Two people and AI players in two teams, a party of two, and one who crashes and comes back."""
    s = Server("together")
    ann, ben, cid, dee, eve, fay = enter(s, "ann", "ben", "cid", "dee", "eve", "fay")
    ann.ui("pick", game="clash")
    ben.ui("pick", game="clash")
    pid = dee.ui("state").get("pid")
    cid.ui("party_invite", pid=pid)
    dee.ui("party_answer", **{"from": cid.ui("state").get("pid"), "yes": True})
    cid.ui("pick", game="flagrun")
    eve.ui("pick", game="crown")
    fay.ui("pick", game="crown")
    for p in (ann, ben, cid, dee, eve, fay):
        check(p.said("go", 0, 45) is not None, f"together: {p.name} plays")
    time.sleep(1)
    m, f, c = s.seen("match", "clash"), s.seen("match", "flagrun"), s.seen("match", "crown")
    check(m.get("teams") == "1+3/1+3", f"together: two strangers: one in each team, three AI players with each: {m.get('teams')}")
    check(f.get("teams") in ("2+2/0+4", "0+4/2+2"), f"together: a party of two stays together, and the teams are even: {f.get('teams')}")
    check(c.get("people") == 2 and c.get("ai") == 4, f"together: two people and four AI players for the crown: {c.get('people')}, {c.get('ai')}")
    time.sleep(8)
    eve.p.kill()
    r = fay.until(lambda r: any(p.get("away") for p in r.get("players", [])), 20) or {}
    check(any(p.get("away") and p["name"] == "Eve" for p in r.get("players", [])) and len(robots(r)) == 4, "together: eve's game crashes: the place is kept, the AI players play on")
    eve = Person(s, "eve.2")
    r = eve.until(lambda r: bool(r), 6)
    if not r:
        eve.ui("rejoin")
        r = eve.until(lambda r: bool(r), 6) or {}
    check(eve.said("enter", 0, 15) is not None and any(p.get("me") for p in r.get("players", [])), "together: eve is back in the match")
    check(eve.said("go", 0, 20) is not None or eve.said("playing", 0, 1) is not None, "together: and plays on")
    r = eve.until(lambda r: any(p.get("me") and not p.get("watch") for p in r.get("players", [])), 20) or {}
    check(len(robots(r)) == 4 and not any(p.get("away") for p in r.get("players", [])), f"together: the same four AI players, nobody twice: {[p['name'] for p in r.get('players', [])]}")
    ends = {p.name: p.until(lambda r: r.get("state") == "results", 260) or {} for p in (fay, ann, cid)}
    for who, r in ends.items():
        rows = r.get("results") or []
        check(sum(not x.get("ai") for x in rows) == 2 and len(rows) in (6, 8), f"together: {who}: places for two people and {len(rows) - 2} AI players")
    for p in (ann, ben, cid, dee, eve, fay):
        p.ui("leave")
    check(free(s) is not None, "together: all AI players are gone")
    s.stop()


def others():
    """Quick play with its vote, a private match with and without AI players, a Tour of which two games are played."""
    s = Server("others")
    ann, ben, cid = enter(s, "ann", "ben", "cid")
    r = ann.ui("quick").get("room") or {}
    check(r.get("state") == "vote" and len(r["vote"]["choices"]) == 4 and r.get("ai"), f"others: quick play opens a vote, with {len(r.get('ai') or [])} AI players in view")
    game = r["vote"]["choices"][1]["game"]
    ann.ui("vote", game=game)
    began = time.time()
    r = ann.until(lambda r: r.get("state") in ("loading", "playing"), 10) or {}
    check(r.get("game", {}).get("id") == game and time.time() - began < 6, f"others: ann's vote is everybody's: {game}, at once ({time.time() - began:.1f} s)")
    r = ben.ui("create", game="ringout", ai=False).get("room") or {}
    check(r.get("code") and not r.get("can_start") and ben.ui("start").get("code") == "need_players", "others: a private match without AI players wants a second person")
    time.sleep(.3)
    r = ben.ui("settings", ai=True, level="easy", rounds=1).get("room") or {}
    check(r.get("can_start") and len(r.get("ai") or []) == 7, f"others: with them it can start: {len(r.get('ai') or [])} in view")
    time.sleep(.3)
    ben.ui("start")
    check(ben.said("go", 0, 20) is not None and s.seen("match", "ringout").get("ai") == 7, "others: and does")
    r = cid.ui("tour").get("room") or {}
    check(r.get("kind") == "tour" and r.get("state") == "lobby", "others: a Tour")
    r = ben.until(lambda r: r.get("state") == "results", 120) or {}
    check(len(r.get("results") or []) == 8, "others: the private match has its places")
    r = ben.until(lambda r: r.get("state") == "lobby", 25) or {}
    check(r.get("can_start") and r.get("code"), "others: and is ready for the next one")
    r = cid.until(lambda r: r.get("state") == "results", 330) or {}
    first = r.get("game", {}).get("id")
    t = r.get("tour") or {}
    check(t.get("leg") == 1 and t.get("legs") == 5 and len(t.get("rows") or []) == 1, f"others: the Tour's first game was {first}: {t}")
    mark = len(cid.lines)
    r = cid.until(lambda r: r.get("state") == "playing", 40) or {}
    check((r.get("tour") or {}).get("leg") == 2 and r["game"]["id"] != first and robots(r) and cid.said("go", mark, 15) is not None, f"others: the second is {r.get('game', {}).get('id')}, with {len(robots(r))} AI players")
    for p in (ann, ben, cid):
        p.ui("leave")
    check(free(s) is not None, "others: all AI players are gone")
    s.stop()


def old():
    """A game from before the Arcade beside a match: it is told so, sees nothing of it, and nothing happens to it."""
    s = Server("old", whole=False)
    ann, was = Person(s, "ann", bot=False), Person(s, "was", exe=released, bot=False, arenas=False)
    time.sleep(2)
    r = was.ui("state")
    check(r.get("supported") is False and not r.get("room"), f"old: its page is told that it cannot: {({k: r.get(k) for k in ('supported', 'online', 'code')})}")
    for call, params in [("pick", {"game": "ringout"}), ("quick", {}), ("tour", {}), ("create", {})]:
        time.sleep(.3)
        r = was.ui(call, **params)
        check(r.get("code") == "unsupported" and r.get("message"), f"old: {call}: {r}")
    ann.ui("pick", game="ringout")
    check(ann.said("go", 0, 30) is not None, "old: ann plays beside it")
    time.sleep(5)
    was.ui("join", room=(was.ui("state").get("open") or [{}])[0].get("room", 1))
    check(not was.rows("arena_bot") and not [r for r in was.lines if "(AI)" in str(r.get("player_name")) or "sixm.arena" in str(r.get("text"))], "old: it is told of no stage and no AI player")
    check(s.players() == 2 and was.p.poll() is None, "old: two people on the server, and it is still connected")
    ann.ui("leave")
    s.stop()


SCENES = {"more": [coming, leaving, together, others], "old": [old]}


def safely(fn, *args):
    try:
        fn(*args)
    except BaseException as e:
        import traceback
        check(False, f"{args[-2] if len(args) > 1 else fn.__name__}: {e!r} {traceback.format_exc()[-600:]}")


def main():
    table = {}
    if scenes := SCENES.get(WHAT) or [f for f in (coming, leaving, together, others) if f.__name__ == WHAT]:
        threads = [threading.Thread(target=safely, args=(f,)) for f in scenes]
        for t in threads:
            t.start()
        for t in threads:
            t.join()
        return
    sets = SETS.get(WHAT) or [s.split(",") for s in WHAT.split("/")]   # a / starts another server
    threads = [threading.Thread(target=safely, args=(group, f"server{k + 1}", games, table)) for k, games in enumerate(sets)]
    for t in threads:
        t.start()
    for t in threads:
        t.join()
    for game, row in table.items():
        print("TABLE", game, json.dumps(row), flush=True)
    check(len(table) == len({g for games in sets for g in games}), f"{len(table)} games played through")


try:
    main()
finally:
    for p in processes:
        if p.poll() is None:
            p.kill()
        p.wait()
if failures:
    print(f"FAILED: {failures} (evidence {root})")
    sys.exit(1)
shutil.rmtree(root, ignore_errors=True)
print("ARCADE AI PASSED")
