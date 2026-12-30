"""SixM Arcade's games on a real server with headless players: whole matches, one crash in the middle, one Tour.

python tests/arcade-e2e.py <sixm-server> <sixm-client> [seconds] [set, or game=players,...]

Set "tour": five rooms at once, Trapdoor, Ring Out, Gun Ladder, Scrapyard and a Tour of five games, three players each; in Ring Out one
player's game is killed and comes back. Set "rest": every other game of the first twenty once, all at the same time, two players each.
Set "new": the second ten, two to four players each. The players are
sixm-client --arena-trial 1 (client/arena_trial.hpp): they stand, walk and fall on the stage the server describes; what they want to do
arcade.core/test/hands.lua tells them, in the copy this test runs. Nothing opens a window. Prints ARCADE PASSED.
"""
import json
import shutil
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

server, client = Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve()
longest = int(sys.argv[3]) if len(sys.argv) > 3 else 600
repo = Path(__file__).resolve().parents[1]
root = Path(tempfile.mkdtemp(prefix="sixm-arcade-"))
processes, failures = [], 0
STOP = ".sixm-stop-" + "0b" * 16
LOBBY = (100.0, 200.0, 5.0)
SETS = {
    "tour": {"trapdoor": 3, "ringout": 3, "ladder": 3, "derby": 3, "tour": 3},
    "rest": {**dict.fromkeys(["callout", "paint", "quiz", "glass", "beam", "gaps", "skyline", "tide", "tilt", "hotcase", "crown", "lastspace", "carfloor", "laststand", "outbreak"], 2), "clash": 4},
    "new": {"freeze": 3, "minefield": 2, "shuffle": 2, "flagrun": 4, "traps": 3, "trails": 2, "sixty": 2, "swap": 3, "pickup": 2, "pindown": 3},
}
WHAT = sys.argv[4] if len(sys.argv) > 4 else "tour"   # a set, or games of your own: skyline=2,paint=3
ROOMS = SETS.get(WHAT) or {g.split("=")[0]: int((g + "=2").split("=")[1]) for g in WHAT.split(",")}
GAMES = [g for g in ROOMS if g != "tour"] + (["carfloor"] if "tour" in ROOMS else [])

EYES = 'local H = require("test.hands")\nH.watch()\n'      # in front of main.lua: what is built, what the server refuses
HANDS = '\nH.play(rooms, players)\n'                        # behind it: the players' hands (test/hands.lua)


def check(ok, what):
    global failures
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


class Player(Program):
    def __init__(self, name, port):
        super().__init__(name, client, ["--port", port, "--login", f"synthetic:{name.split('.')[0]}", "--shared-world", 1, "--smooth-sync", 1, "--vehicles", 1,
                                        "--duration-ms", (longest + 60) * 1000, "--arena-trial", 1])
        w = self.wait("active", 30)
        if not w:
            raise SystemExit(f"FAILED: {name} never got in (evidence {root})")
        self.id, self.entity = str(w["session"]), w["entity"]

    def said(self, what, since=0, seconds=8):
        return self.wait("arena_bot", seconds, since, what=what)


class Server(Program):
    def __init__(self, data):
        super().__init__("server", server, ["--data", data, "--port", 0, "--world-id", 9, "--spawn-x", LOBBY[0], "--spawn-y", LOBBY[1], "--spawn-z", LOBBY[2],
                                            "--console", 1, "--diagnostics-ms", 2000, "--stop-file", STOP, "--run-ms", (longest + 60) * 1000])
        listen = self.wait("listen", 30)
        if not listen:
            raise SystemExit(f"FAILED: the server never listened (evidence {root})")
        self.port = listen["port"]

    def say(self, line):
        since = len(self.lines)
        self.p.stdin.write((line + "\n").encode())
        self.p.stdin.flush()
        r = self.wait("console", 10, since)
        return str(r["output"]) if r else ""

    def see(self, p):
        """state game phase round leg members final results of a player's room."""
        out = self.say(f"script hands see {p.id}")
        w = out[out.index("see "):].replace('"', " ").replace("\\n", " ").split() if "see " in out else ["see", "none"]
        return w[1:] if len(w) >= 9 else None


def prepare():
    data = root / "data"
    shutil.copytree(repo / "server" / "data" / "resources", data / "resources")
    for rid in ["gameplay.lifecycle", "vehicles.freeroam", "online.freeroam", "online.chat", "arcade.core"]:
        shutil.copytree(repo / "server" / "examples" / rid, data / "resources" / rid)
    main = data / "resources" / "arcade.core" / "main.lua"
    main.write_text(EYES + main.read_text(encoding="utf8") + HANDS, encoding="utf8")
    for name in ["runtime-capabilities.json", "appearance-catalogue.larp.json"]:
        shutil.copy(repo / "server" / "data" / name, data / name)
    for name in ["server.toml", "vehicle-catalogue.json"]:
        shutil.copy(repo / "server" / "presets" / "online" / name, data / name)
    (data / "gameplay.toml").write_text('mode = "arcade"\n\n[gameplay]\nserver_id = "sixm-arcade-test"\ndatabase = "state/gameplay.db"\nauthentication = "synthetic"\n\n'
                                        f'[resource_config."arcade.core"]\ngames = {json.dumps(GAMES)}\nlobby_s = 4\nai = {{enabled = false}}\nresults_s = 5\nwelcome_s = 0\nqueue = {{max_matches = 16}}\n')
    return data


def right(results, n):
    """The places of a result: n rows, sorted, equal points or a gap as 1, 1, 3."""
    rows = [tuple(map(int, r.split(":")[:2])) for r in results.split(",")]
    places = [r[0] for r in rows]
    return len(rows) == n and places == sorted(places) and all(p == places.index(p) + 1 for p in places) and len({r[1] for r in rows}) == n


def main():
    s = Server(prepare())
    check(not [r for r in s.lines if r.get("event") in ("resource_failed", "resource_permissions_missing", "mode_warning")], "the arcade starts")
    rooms = {name: [Player(f"{name}{k}", s.port) for k in range(n)] for name, n in ROOMS.items()}
    time.sleep(1.5)
    for name, group in rooms.items():
        for p in group:
            s.say(f"script hands entity {p.id} {p.entity}")
            s.say(f"script arcade {p.id} {name}")
    began = time.time()
    for name, group in rooms.items():
        check(all(p.said("enter", 0, 30) for p in group) and all(p.said("go", 0, 30) for p in group), f"{name}: everybody is on the stage and let go")
    open_, legs, crashed = dict(rooms), [], None
    while open_ and time.time() - began < longest:
        time.sleep(.5)
        for name, group in list(open_.items()):
            w = s.see(group[-1])   # (the last: in Ring Out the first one crashes)
            if not w:
                check(False, f"{name}: the room is gone")
                del open_[name]
                continue
            state, game, phase, turn, leg, members, final, results = w[:8]
            if name == "ringout" and not crashed and state == "playing" and phase == "play" and turn == "1":
                group[0].p.kill()
                crashed = time.time()
                back = Player("ringout0.2", s.port)
                group[0] = back
                s.say(f"script hands entity {back.id} {back.entity}")
                check(back.said("enter", 0, 20) is not None, "ringout: a crashed game comes back into the match by itself")
            if state != "results":
                continue
            took = time.time() - began
            if name != "tour":
                check(right(results, len(group)), f"{name}: a whole match in {took:.0f} s, places {results}")
                for p in group:
                    s.say(f"script arcade {p.id} leave")
                check(all(p.said("leave", 0, 8) for p in group), f"{name}: everybody is back in the lobby")
                del open_[name]
            elif not legs or legs[-1][0] != leg:
                legs.append((leg, game))
                check(right(results, 3), f"tour: game {leg} in {took:.0f} s, places {results}")
                if final == "final":
                    for p in group:
                        s.say(f"script arcade {p.id} leave")
                    check(all(p.said("leave", 0, 8) for p in group), "tour: everybody is back in the lobby")
                    del open_[name]
    check(not open_, f"every room came to its end: {list(open_)}")
    if "tour" in ROOMS:
        check(len(legs) == 5, f"the Tour had five games: {[leg[1] for leg in legs]}")
    time.sleep(3)
    check(len(s.rows("arena_closed")) == len(s.rows("arena_opened")) == len(ROOMS), f"every arena closed: {len(s.rows('arena_opened'))}, {len(s.rows('arena_closed'))}")
    refused = s.say("script hands refused")
    check("refused 0 " in refused or crashed and "refused " in refused, f"the server refused no call: {refused[:900]}")
    bad = [r for r in s.lines if r.get("resource") == "arcade.core" and r.get("level") in ("warn", "error")]
    check(not bad, f"arcade.core has nothing to complain about: {[str(b.get('message') or b)[:160] for b in bad[:5]]}")
    check(not [r for r in s.lines if any(w in r.get("event", "") for w in ("kick", "strike", "violation"))], "nobody was punished")
    dead = [p.name for g in rooms.values() for p in g if p.p.poll() is not None]
    check(not dead, f"every player is still connected: {dead}")
    (root / "data" / STOP).write_text("")
    check(s.wait("arena_stats", 30) is not None, "the server stops")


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
print("ARCADE PASSED")
