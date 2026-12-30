"""SixM Arcade's arenas on a real server with headless players (docs/developers/ARENA.md, client/arena_trial.hpp).

python tests/arena-e2e.py <sixm-server> <sixm-client> [load | ai | ai-load | games [folder of arcade.core]]

The players stand on the stage the server describes, walk off it, are shoved, shot, killed, thrown out, crash and come back. One is
behind a relay that delays every byte by 200 ms and stops now and then: nothing may happen to that player for it. Every way out ends
in the lobby, unfrozen. "load": sixteen players in one arena, then four arenas of four, and what a step and the messages cost.
"ai": one person among AI players that live in the server: seen, named, shoved, shot, shooting, driving, and never counted.
"ai-load": forty-eight of them in six arenas, a person in each, one of those behind the slow line: the cost of a tick, and how they move there.
"games": the mode as it is, with arcade.core: three rooms of four players who play without a hand of their own, through one match.
Nothing opens a window. Prints ARENA PASSED.
"""
import json
import math
import random
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

server, client = Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve()
repo = Path(__file__).resolve().parents[1]
root = Path(tempfile.mkdtemp(prefix="sixm-arena-"))
processes, failures = [], 0
STOP = ".sixm-stop-" + "0a" * 16
LOBBY = (100.0, 200.0, 5.0)

LUA = r'''
-- The test's hands: script t <function> key=value ... ; "at", "origin", "by" are x,y,z[,heading].
local VECTOR = {at = true, origin = true, by = true, go = true}
local function value(key, text)
  if VECTOR[key] then
    local n = {}
    for v in text:gmatch("[^,]+") do n[#n + 1] = tonumber(v) end
    return {x = n[1], y = n[2], z = n[3], heading = n[4]}
  end
  if text == "true" then return true elseif text == "false" then return false end
  if key == "id" and text:match("%a") or key == "session" or key == "model" or key == "state" then return text end
  return tonumber(text) or text
end
local function plates(n, first, y)  -- n x n plates of 4 m, 4 m apart, ids from `first`, `y` further on
  local out = {}
  for i = 0, n * n - 1 do out[#out + 1] = {id = (first or 1) + i, kind = "tile", x = (i % n) * 4, y = (y or 0) + math.floor(i / n) * 4, z = 0, colour = "cyan"} end
  return out
end
local special = {
  build = function(a) a.pieces, a.n = plates(a.n or 4, a.first, a.y), nil a.first, a.y = nil, nil return a end,
  loadout = function(a) a.weapons, a.weapon, a.ammo = a.weapon and {{name = a.weapon, ammo = a.ammo or 30}} or {}, nil, nil return a end,
  bot = function(a) return {arena = a.arena, session = a.session, goal = {title = "bot", text = (a.text:gsub("_", " "))}} end,
  ai_do = function(a)
    local o = {session = a.session, go = a.go, mps = a.mps, face = a.face, hop = a.hop, shove = a.shove, shoot = a.shoot, aim = a.aim, ram = a.ram, bold = a.bold}
    for _, k in ipairs({"face", "shove", "shoot", "ram"}) do if o[k] then o[k] = tostring(o[k]) end end
    return {arena = a.arena, orders = {o}}
  end,
  set = function(a) if a.id then a.ids, a.id = {a.id}, nil end return a end,
}
msix.commands.register("t", "t <function> key=value ...", function(args)
  local fn, a = args[1], {}
  for i = 2, #args do local k, v = args[i]:match("^([%w_]+)=(.*)$") a[k] = value(k, v) end
  if special[fn] then a = special[fn](a) end
  if fn == "bot" then fn = "hud" end
  local ok, r = pcall(msix.arena[fn], a)
  if not ok then return "error " .. tostring(r) end
  if fn == "open" then return "arena " .. r.arena end
  if fn == "ai_add" then return "added " .. r.session end
  if fn == "state" then
    local out = {}
    for _, p in ipairs(r.players) do out[#out + 1] = ("%s,%.2f,%.2f,%.2f,%s,%s"):format(p.session, p.x, p.y, p.z, tostring(p.alive), tostring(p.piece)) end
    return "state " .. table.concat(out, " ")
  end
  return "ok " .. tostring(r)
end)
-- n AI players into an arena, who run somewhere else twice a second, every second one shooting.
msix.commands.register("t-crowd", "t-crowd <arena> <n>", function(args)
  local arena, who = tonumber(args[1]), {}
  for i = 1, tonumber(args[2]) do
    who[i] = msix.arena.ai_add{arena = arena, name = "Walker " .. i}.session
    msix.arena.enter{arena = arena, session = who[i], at = {x = (i - 1) % 8 * 4, y = 4}}
  end
  msix.arena.loadout{arena = arena, weapons = {{name = "weapon_smg", ammo = 30}}}
  local function again()
    local orders = {}
    for i, s in ipairs(who) do
      orders[i] = {session = s, go = {x = math.random(0, 28), y = math.random(0, 28)}, mps = 5.5, shoot = i % 2 == 0 and who[i - 1] or nil}
    end
    if pcall(msix.arena.ai_do, {arena = arena, orders = orders}) then msix.timer.after(500, again) end
  end
  again()
  return "ok"
end)
msix.commands.register("t-where", "t-where <session>", function(args)
  local p = msix.world.player_pose{session = args[1]}
  return p and ("x=%.0f y=%.0f z=%.0f"):format(p.x, p.y, p.z) or "nowhere"
end)
for _, name in ipairs({"ready", "step", "fell", "died", "hit", "shoved", "cut", "car_hit", "car_lost", "key", "left"}) do
  msix.on("arena." .. name, function(e)
    print("E " .. name .. " " .. tostring(e.arena) .. " " .. tostring(e.session) .. " " .. tostring(e.killer or e.by or e.piece or e.reason or e.key or e.slow or ""))
  end)
end
'''


def check(ok, what):
    global failures
    print(("[ ok ] " if ok else "[FAIL] ") + what, flush=True)
    failures += 0 if ok else 1
    return ok


class Relay:
    """A TCP line that delays every piece by delay +- jitter ms, in order, and stops for stall ms every few seconds."""

    def __init__(self, port, delay, jitter, stall, every):
        self.port, self.delay, self.jitter, self.stall, self.every = port, delay, jitter, stall, every
        self.random = random.Random(7)
        self.listener = socket.create_server(("127.0.0.1", 0))
        self.at = self.listener.getsockname()[1]
        threading.Thread(target=self.serve, daemon=True).start()

    def serve(self):
        while True:
            try:
                near, _ = self.listener.accept()
            except OSError:
                return
            far = socket.create_connection(("127.0.0.1", self.port))
            for s in (near, far):
                s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            for a, b in ((near, far), (far, near)):
                threading.Thread(target=self.pipe, args=(a, b), daemon=True).start()

    def pipe(self, a, b):
        pieces, more, begun = [], threading.Condition(), time.monotonic()

        def send():
            while True:
                with more:
                    while not pieces:
                        more.wait()
                    due, data = pieces.pop(0)
                time.sleep(max(0, due - time.monotonic()))
                try:
                    if data is None:
                        b.shutdown(socket.SHUT_WR)
                        return
                    b.sendall(data)
                except OSError:
                    return

        threading.Thread(target=send, daemon=True).start()
        last = 0
        while True:
            try:
                data = a.recv(65536) or None
            except OSError:
                data = None
            now = time.monotonic()
            due = now + (self.delay + self.random.uniform(-self.jitter, self.jitter)) / 1000
            if (now - begun) % self.every < self.stall / 1000 and now - begun > self.every:
                due = now + self.stall / 1000
            last = max(last, due)
            with more:
                pieces.append((last, data))
                more.notify()
            if data is None:
                return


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
    def __init__(self, name, port, seconds, trial=True, more=()):
        super().__init__(name, client, ["--port", port, "--login", f"synthetic:{name.split('.')[0]}", "--shared-world", 1, "--smooth-sync", 1, "--duration-ms", seconds * 1000,
                                        *(["--arena-trial", 1, "--vehicles", 1] if trial else []), *more])
        w = self.wait("active", 30)
        if not w:
            raise SystemExit(f"FAILED: {name} never got in (evidence {root})")
        self.id, self.entity = str(w["session"]), w["entity"]

    def said(self, what, since=0, seconds=8):
        return self.wait("arena_bot", seconds, since, what=what)

    def at(self):
        r = self.rows("arena_bot", what="at")
        return (r[-1]["x"], r[-1]["y"], r[-1]["z"]) if r else None


class Server(Program):
    def __init__(self, data, *more):
        super().__init__("server", server, ["--data", data, "--port", 0, "--world-id", 9, "--spawn-x", LOBBY[0], "--spawn-y", LOBBY[1], "--spawn-z", LOBBY[2],
                                            "--console", 1, "--diagnostics-ms", 2000, "--stop-file", STOP, *more])
        listen = self.wait("listen", 30)
        if not listen:
            raise SystemExit(f"FAILED: the server never listened (evidence {root})")
        self.port = listen["port"]

    def say(self, line):
        since = len(self.lines)
        self.p.stdin.write((line + "\n").encode())
        self.p.stdin.flush()
        r = self.wait("console", 10, since)
        return r["output"] if r else ""

    def t(self, fn, **args):
        out = self.say("script t " + fn + "".join(f" {k}={str(v).lower() if isinstance(v, bool) else v}" for k, v in args.items()))
        if "error" in out:
            print("       ", fn, args, "->", out, flush=True)
        return out

    def open(self, **args):
        return int(self.t("open", id=f"trial-{len(self.lines)}", origin="-1200,-1600,420,0", kill_z=-6, **args).split("arena ")[1].split()[0].strip('"'))

    def bot(self, arena, who, *words):
        return self.t("bot", arena=arena, session=who.id, text="_".join(map(str, words)))

    def events(self, name=None, who=None, since=0):
        out = []
        for r in self.lines[since:]:
            if r.get("event") == "resource_log" and r.get("resource") == "arena.trial":
                w = (r.get("message") or r.get("text") or "").split(" ")
                if w[0] == "E" and (name is None or w[1] == name) and (who is None or w[3] == who.id):
                    out.append(w[1:])
        return out

    def event(self, name, who, since=0, seconds=10):
        end = time.time() + seconds
        while time.time() < end:
            if found := self.events(name, who, since):
                return found[0]
            time.sleep(.02)
        return None

    def state(self, arena):
        out = self.t("state", arena=arena)
        text = out[out.index("state ") + 6:].strip().strip('"') if "state " in out else ""
        return {p.split(",")[0]: p.split(",") for p in text.split()}

    def stop(self):
        (root / "data" / STOP).write_text("")

    def mark(self):
        return len(self.lines)


def prepare(extra=""):
    data = root / "data"
    shutil.copytree(repo / "server" / "data" / "resources", data / "resources")
    for rid in ["gameplay.lifecycle", "vehicles.freeroam", "online.freeroam", "online.chat"]:
        shutil.copytree(repo / "server" / "examples" / rid, data / "resources" / rid)
    mine = data / "resources" / "arena.trial"
    mine.mkdir()
    (mine / "resource.toml").write_text('[resource]\nid = "arena.trial"\nname = "Arena trial"\nversion = "1.0.0"\nscripts = ["main.lua"]\npermissions = ["sixm.arena", "commands.register", "world.read"]\n')
    (mine / "main.lua").write_text(LUA)
    for name in ["runtime-capabilities.json", "appearance-catalogue.larp.json"]:
        shutil.copy(repo / "server" / "data" / name, data / name)
    for name in ["server.toml", "vehicle-catalogue.json"]:
        shutil.copy(repo / "server" / "presets" / "online" / name, data / name)
    # The arcade mode with the test's resource in place of the games.
    (data / "gameplay.toml").write_text('mode = "arcade"\n\n[gameplay]\nserver_id = "sixm-arena-test"\ndatabase = "state/gameplay.db"\nauthentication = "synthetic"\n\n'
                                        '[resources]\n"start+" = ["arena.trial"]\n"start-" = ["arcade.core"]\n\n[grants]\n"arena.trial" = ["sixm.arena", "commands.register", "world.read"]\n' + extra)
    return data


def games_of_the_arcade():
    """arcade.core's own matches: a game on foot, one with cars, one with weapons."""
    core = Path(sys.argv[4]) if len(sys.argv) > 4 else repo / "server" / "examples" / "arcade.core"
    if not core.is_dir():
        print("SKIPPED: there is no arcade.core here")
        shutil.rmtree(root, ignore_errors=True)
        sys.exit(77)
    data = prepare()
    shutil.copytree(core, data / "resources" / "arcade.core")
    text = (data / "gameplay.toml").read_text()
    (data / "gameplay.toml").write_text(text.replace('"start-" = ["arcade.core"]', "") + '\n[resource_config."arcade.core"]\nlobby_s = 4\nresults_s = 4\n')
    s = Server(data, "--run-ms", 230000)
    check(not [r for r in s.lines if r.get("event") in ("resource_failed", "resource_permissions_missing", "mode_warning")], "the arcade mode starts with arcade.core")
    rooms = {game: [Player(f"{game[:4]}{k}", s.port, 210) for k in range(4)] for game in ("trapdoor", "derby", "clash")}
    time.sleep(1.5)
    for game, group in rooms.items():
        for p in group:
            s.say(f"script arcade {p.id} {game}")
    for game, group in rooms.items():
        check(all(p.said("enter", 0, 40) for p in group), f"{game}: everybody is on the stage")
        check(all(p.said("go", 0, 30) for p in group), f"{game}: and is let go")
    check(all(p.said("car", 0, 5) for p in rooms["derby"]), "derby: everybody has a car")
    check(all(p.said("loadout", 0, 5) for p in rooms["clash"]), "clash: everybody has weapons")
    check(len({r["arena"] for r in s.rows("arena_opened")}) == 3, "each room has an arena of its own")
    time.sleep(60)
    for game, group in rooms.items():
        for p in group:
            s.say(f"script arcade {p.id} leave")
    time.sleep(3)
    for game, group in rooms.items():
        check(all(p.said("leave", 0, 5) for p in group), f"{game}: everybody is back in the lobby")
    check(len(s.rows("arena_closed")) == 3, "and the empty arenas are closed")
    bad = [r for r in s.lines if r.get("resource") == "arcade.core" and r.get("level") in ("warn", "error")]
    check(not bad, f"arcade.core has nothing to complain about: {bad[:3]}")
    s.stop()
    check(s.wait("arena_stats", 30) is not None, "the server stops")


def lobby(p, since=0):
    """The player's own game was told to go back where it was, and is no longer held."""
    left = p.said("leave", since)
    return left is not None


def games():
    s = Server(prepare(), "--run-ms", 230000)
    check(bool(s.rows("arenas", enabled=True)), "the arcade mode turns arenas on")
    check(not [r for r in s.lines if r.get("event") in ("resource_failed", "resource_permissions_missing")], "the server started every resource")
    relay = Relay(s.port, 200, 40, 500, 6)
    ann, bob, lag = Player("ann", s.port, 210), Player("bob", s.port, 210), Player("lag", relay.at, 210)
    old = Player("oldie", s.port, 40, trial=False)
    time.sleep(1.5)
    check("true" in s.t("supported", session=ann.id) and "false" in s.t("supported", session=old.id), "a game too old for arenas is told apart")

    a = s.open()
    s.t("rules", arena=a, damage="all", shove=True)
    s.t("build", arena=a, n=4)
    everyone = (ann, bob, lag)
    since = s.mark()
    for k, p in enumerate(everyone):
        check("ok true" in s.t("enter", arena=a, session=p.id, at=f"{k * 4},0,0,0"), f"{p.name} enters")
    check("ok true" not in s.t("enter", arena=a, session=old.id, at="0,4,0,0"), "the old game is never sent in")
    for p in everyone:
        e = s.event("ready", p, since, 14)
        check(e is not None and e[3] == "", f"{p.name}'s game stands on the stage, before the 15 s are over: {e}")
    time.sleep(1.2)
    st = s.state(a)
    check(len(st) == 3 and all(abs(float(st[p.id][3])) < .3 and st[p.id][4] == "true" for p in everyone), f"the server sees all three stand on it: {st}")
    check(not s.events("fell", since=since), "nobody fell")
    seen = ann.rows("arena_bot", what="at")[-1]
    check(seen["pieces"] == 16 and sorted(e for e in seen["seen"] if e != ann.entity) == sorted([bob.entity, lag.entity]), f"ann has 16 pieces and sees the two others, not the lobby: {seen}")

    # Walking makes steps; the one with the slow line gets them as well.
    since = s.mark()
    for p in (ann, lag):
        s.bot(a, p, "walk", (0 if p is ann else 8), 12)
    time.sleep(4.5)
    for p in (ann, lag):
        steps = [int(e[3]) for e in s.events("step", p, since)]
        want = [5, 9, 13] if p is ann else [7, 11, 15]
        check(steps == want, f"{p.name} steps on the plates in order: {steps}")

    # A plate falls away under the slow one: one clear event, and the server puts them back.
    since = s.mark()
    s.t("set", arena=a, id=15, state="fall", in_ms=600)
    check(s.event("fell", lag, since) is not None, "the plate falls away under lag, and lag with it")
    time.sleep(1)
    check(len(s.events("fell", lag, since)) == 1, "falling is said once")
    s.t("place", arena=a, session=lag.id, at="8,0,0,0")
    time.sleep(2)
    check(abs(float(s.state(a)[lag.id][3])) < .3 and len(s.events("fell", lag, since)) == 1, f"lag stands again: {s.state(a)[lag.id]}")

    # Frozen players stay; a shove from the server throws.
    s.t("freeze", arena=a, session=bob.id, on=True)
    time.sleep(.3)
    s.bot(a, bob, "walk", 4, 12)
    time.sleep(1)
    held = s.state(a)[bob.id]
    check(abs(float(held[2])) < .3, f"a frozen player does not walk: {held}")
    s.t("freeze", arena=a, session=bob.id, on=False)
    s.bot(a, bob, "stop")
    time.sleep(.3)
    s.bot(a, bob, "key")
    check(s.event("key", bob) is not None, "a key reaches the resource")
    s.t("push", arena=a, session=bob.id, by="0,4,3")
    check(bob.said("pushed") is not None, "a push reaches the game that runs the player")
    time.sleep(1.5)

    # Weapons and death: the arena decides, not the hospital.
    since, own = s.mark(), len(bob.lines)
    s.t("place", arena=a, session=ann.id, at="0,0,0,0")
    s.t("place", arena=a, session=bob.id, at="0,4,0,0")
    s.t("loadout", arena=a, session=ann.id, health=100, armour=0)
    time.sleep(1)
    s.bot(a, bob, "hurt", 0)
    died = s.event("died", bob, since)
    check(died is not None and bob.said("dead", own) is not None, f"a death is the arena's: {died}")
    time.sleep(1.5)
    check(not bob.rows("gameplay_event", name="gameplay.player.died") and len(s.events("died", bob, since)) == 1, "said once, and no hospital")
    s.t("place", arena=a, session=bob.id, at="4,0,0,0")
    time.sleep(1)
    check(s.state(a)[bob.id][4] == "true", "and a place brings them back to life")
    s.t("spectate", arena=a, session=bob.id, on=True)
    check(bob.said("watching") is not None, "bob watches")
    s.t("spectate", arena=a, session=bob.id, on=False)
    s.t("place", arena=a, session=bob.id, at="4,0,0,0")

    # Shots and shoves: only where the arena's rules allow them, though the mode itself has no PvP.
    s.t("place", arena=a, session=ann.id, at="0,0,0,0")
    s.t("place", arena=a, session=bob.id, at="0,3,0,180")
    for p in (ann, bob):
        s.bot(a, p, "armed")
    s.t("rules", arena=a, damage="none", shove=True)
    time.sleep(1.5)
    since = s.mark()
    s.bot(a, ann, "shoot", bob.entity, "5875B5DC")
    time.sleep(.6)
    check(not s.events("hit", since=since), "no damage where the rules say none")
    s.t("rules", arena=a, damage="all")
    time.sleep(.2)
    for shot in range(14):
        s.bot(a, ann, "shoot", bob.entity, "5875B5DC")
        time.sleep(.5)
        if s.events("died", bob, since):
            break
    hits, died = s.events("hit", bob, since), s.events("died", bob, since)
    check(len(hits) == 2 and hits[0][3] == ann.id and len(died) == 1 and died[0][3] == ann.id, f"ann shoots bob, twice four hits of 25 for 200 health: {len(hits)}, {died}")
    s.t("place", arena=a, session=bob.id, at="0,1.2,0,180")
    time.sleep(1.2)
    since = s.mark()
    s.bot(a, ann, "shove", bob.entity)
    e = s.event("shoved", bob, since)
    check(e is not None and e[3] == ann.id, f"ann shoves bob: {e}")
    time.sleep(1)

    # A car of the arena, driven over the stage, and taken away again.
    since, own = s.mark(), len(lag.lines)
    check("ok true" in s.t("car", arena=a, session=lag.id, model="blista2", at="8,0,0.5,0"), "lag gets a car")
    check(lag.said("car", own) is not None, "and is told so")
    time.sleep(2)
    check(lag.id in s.state(a) and not s.events("fell", lag, since) and not s.events("car_lost", lag, since), "it stands on the stage with lag in it")
    s.t("uncar", arena=a, session=lag.id)
    s.t("place", arena=a, session=lag.id, at="8,0,0,0")
    time.sleep(2)
    check(not s.events("fell", lag, since), "and lag stands without it")

    # A game that cannot build the stage is let out, and may stay in the lobby.
    own = len(lag.lines)
    s.bot(a, lag, "cannot")
    e = s.event("left", lag, since)
    check(e is not None and e[3] == "cannot" and lobby(lag, own), f"a game that cannot build it is let out: {e}")
    time.sleep(2)
    s.t("enter", arena=a, session=lag.id, at="8,0,0,0")
    time.sleep(3)

    # Leaving: back in the lobby, seen there by the old client's world, and in again.
    since, own = s.mark(), len(ann.lines)
    s.t("leave", session=ann.id)
    check(lobby(ann, own) and s.event("left", ann, since)[3] == "left", "ann leaves")
    time.sleep(1.5)
    check(ann.id not in s.state(a), "and is out of the arena")
    s.t("enter", arena=a, session=ann.id, at="0,0,0,0")
    check(s.event("ready", ann, since) is not None, "and may come again")

    # A crash: the arena goes on with one event; the player comes back to the lobby, not into a stage without a game.
    since = s.mark()
    bob.p.kill()
    left = s.event("left", bob, since, 40)
    check(left is not None and left[3] == "quit", f"a crashed game is out of the arena: {left}")
    again = Player("bob.2", s.port, 110)
    time.sleep(2)
    check(again.id not in s.state(a) and not again.rows("arena_bot", what="stage"), "bob is back in the lobby")
    s.t("enter", arena=a, session=again.id, at="4,0,0,0")
    check(s.event("ready", again, since) is not None, "and can be sent in again")

    # A game that hangs: the server goes on after 15 s, and nobody is thrown off the server.
    # (mute comes first, then a new stage it cannot answer)
    s.bot(a, again, "mute")
    time.sleep(.5)
    since = s.mark()
    b = s.open()
    s.t("build", arena=b, n=2)
    s.t("enter", arena=b, session=again.id, at="0,0,0,0")
    slow = s.event("ready", again, since, 20)
    check(slow is not None and slow[3] == "true", f"a game that answers nothing is only slow: {slow}")
    check(again.p.poll() is None and not again.rows("disconnected"), "and stays connected")

    # A resource that stops takes nobody with it.
    own = {p: len(p.lines) for p in (ann, lag)}
    s.say("resource stop arena.trial")
    for p in (ann, lag):
        check(lobby(p, own[p]), f"the resource stops: {p.name} is back in the lobby")
    time.sleep(2)
    s.say("resource start arena.trial")
    time.sleep(1)
    check("error" in s.t("state", arena=a), "its arenas are gone")

    # The server stops while somebody is inside.
    since = s.mark()
    c = s.open()
    s.t("build", arena=c, n=2)
    s.t("enter", arena=c, session=ann.id, at="0,0,0,0")
    check(s.event("ready", ann, since) is not None, "ann is in a third arena")
    s.stop()
    check(s.wait("arena_stats", 30) is not None, "the server closes its arenas when it stops")
    check(not [r for r in s.lines if any(w in r.get("event", "") for w in ("kick", "strike", "violation"))], "nobody was punished")
    print("       ", s.rows("arena_stats"), flush=True)
    s.p.wait(30)
    (root / "data" / STOP).unlink(missing_ok=True)

    # The server is started again, and then dies with ann on a stage: nothing of the arena is in what was saved.
    s = Server(root / "data", "--run-ms", 60000)
    ann = Player("ann.2", s.port, 50)
    time.sleep(1)
    since = s.mark()
    d = s.open()
    s.t("build", arena=d, n=2)
    s.t("enter", arena=d, session=ann.id, at="0,0,0,0")
    check(s.event("ready", ann, since) is not None, "a restarted server has arenas again")
    time.sleep(1)
    s.p.kill()
    s.p.wait()
    s = Server(root / "data", "--run-ms", 60000)
    ann, bob = Player("ann.3", s.port, 40), Player("bob.3", s.port, 40)
    met = ann.wait("remote", 15, player_name="bob")
    check(met is not None and abs(met["z"] - LOBBY[2]) < 5 and not ann.rows("arena_bot", what="stage"), f"after a crash of the server ann is in the lobby with the others: {met}")
    me = s.say(f"script t-where {ann.id}")
    check("z=5" in me, f"with her feet on the ground there: {me}")


def count(port):
    """What the server says of itself to somebody who has not joined."""
    out = subprocess.run([str(client), "--port", str(port), "--query", "1"], cwd=root, capture_output=True, text=True, timeout=20,
                         creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0)).stdout
    row = next((json.loads(line) for line in out.splitlines() if '"event":"status"' in line), {})
    return row.get("players"), out


def ai():
    """One person among AI players that live in the server."""
    s = Server(prepare("\n[arena]\nenabled = true\nmax_ai = 6\n"), "--run-ms", 180000)
    check(not [r for r in s.lines if r.get("event") in ("resource_failed", "resource_permissions_missing")], "the server started every resource")
    ann = Player("ann", s.port, 170, more=["--player-states", 1])
    old = Player("oldie", s.port, 30, trial=False)
    time.sleep(1)
    a = s.open()
    s.t("rules", arena=a, damage="all", shove=True)
    s.t("build", arena=a, n=6)
    names = ["Rosa", "Bo", "Kim", "Ines", "Theo"]
    them = {}
    for name in names:
        out = s.t("ai_add", arena=a, name=name)
        them[name] = out.split("added ")[1].split()[0].strip('"') if "added " in out else ""
    check(all(v.startswith("ai:") for v in them.values()), f"five AI players are made: {them}")
    s.t("ai_add", arena=a, name="Sixth")
    check("max_ai" in s.t("ai_add", arena=a, name="Seventh"), "a seventh is one too many here ([arena] max_ai = 6)")
    since = s.mark()
    s.t("enter", arena=a, session=ann.id, at="8,8,0,0")
    for k, name in enumerate(names):
        check("ok true" in s.t("enter", arena=a, session=them[name], at=f"{k * 4},0,0,0"), f"{name} enters")
    time.sleep(2.5)

    def seen(name, at=-1):
        rows = ann.rows("remote", player_name=name + " (AI)")
        return rows[at] if rows else {}

    check(all(seen(n) for n in names), f"ann's game is told of all five, by name: {sorted({r['player_name'] for r in ann.rows('remote')} - {'oldie'})}")
    check(len({seen(n)["entity"] for n in names}) == 5 and len({seen(n)["player"] for n in names}) == 5, "each is somebody of their own")
    looks = [r["text"] for r in ann.rows("notice") if "peer.appearance" in r["text"]]
    check(all(any(f'"{seen(n)["entity"]}"' in t and "a_" in t and "_casual_" in t or f'"{seen(n)["entity"]}"' in t and "_sport_" in t for t in looks) for n in names), "with an ordinary body each")
    check(any("online.outfits" in r["text"] and '"outfit"' in r["text"] for r in ann.rows("notice")), "and their clothes")
    check(not old.rows("remote", player_name="Rosa (AI)"), "nobody in the lobby sees them")
    check(all(s.events("ready", None, since) and any(e[2] == them[n] for e in s.events("ready", None, since)) for n in names), "each is ready as a person is")
    old.p.wait(40)
    time.sleep(1)
    check(count(s.port)[0] == 1, f"the server still says one player: {count(s.port)[0]}")
    listed = s.say("players") + s.say("status")
    check("(AI)" not in listed and "ai:" not in listed, "and lists nobody of them")

    # Walking, as ann's game draws it: smooth, at the speed of a run, feet on the plates.
    rosa = seen("Rosa")["entity"]
    mark = len(ann.lines)
    s.t("ai_do", arena=a, session=them["Rosa"], go="0,18", mps=5.5)
    time.sleep(5)
    trail, looked = [], 0
    for r in ann.lines[mark:]:
        looked = r.get("sample_ms", looked)   # when ann's game looked: a busy PC looks less often than ten times a second
        if r.get("event") == "remote" and r["entity"] == rosa and looked:
            trail.append({**r, "ms": looked})
    steps = [math.dist((p["x"], p["y"]), (q["x"], q["y"])) / max(q["ms"] - p["ms"], 50) * 100 for p, q in zip(trail, trail[1:])]
    check(abs(math.dist((trail[0]["x"], trail[0]["y"]), (trail[-1]["x"], trail[-1]["y"])) - 18) < 1.2, "Rosa runs across the stage")
    check(max(steps) < 1.6, f"without a jump: at most {max(steps):.2f} m in a tenth of a second")
    check(max(r["z"] for r in trail) - min(r["z"] for r in trail) < .15, "and on the ground")
    s.t("ai_do", arena=a, session=them["Rosa"], hop=True)
    time.sleep(1)
    check(max(r["z"] for r in ann.rows("remote", mark, entity=rosa)) - trail[-1]["z"] > .5 and seen("Rosa")["jump"], "Rosa hops")

    # The floor goes away under one, another walks off, and they come back.
    since = s.mark()
    s.t("set", arena=a, id=5, state="fall", in_ms=300)
    s.t("ai_do", arena=a, session=them["Kim"], go="8,-30", bold=True)
    time.sleep(3)
    fell = {e[2] for e in s.events("fell", None, since)}
    check(fell == {them["Theo"], them["Kim"]}, f"Theo's plate falls away, Kim walks off the edge, nobody else falls: {fell}")
    s.t("place", arena=a, session=them["Kim"], at="8,0,0,0")
    s.t("place", arena=a, session=them["Theo"], at="12,0,0,0")
    time.sleep(1)
    st = s.state(a)
    check(all(abs(float(st[them[n]][3])) < .3 and st[them[n]][4] == "true" for n in names), "all stand again")

    # Shoves, both ways.
    since = s.mark()
    s.t("place", arena=a, session=ann.id, at="8,8,0,0")
    s.t("place", arena=a, session=them["Bo"], at="8,9.3,0,180")
    time.sleep(1)
    own = len(ann.lines)
    s.t("ai_do", arena=a, session=them["Bo"], shove=ann.id)
    check(s.event("shoved", ann, since) is not None and ann.said("pushed", own) is not None, "Bo shoves ann")
    time.sleep(1.5)
    s.t("place", arena=a, session=ann.id, at="8,8,0,0")
    s.t("place", arena=a, session=them["Bo"], at="8,9.3,0,180")
    time.sleep(1.2)
    mark = len(ann.lines)
    s.bot(a, ann, "shove", seen("Bo")["entity"])
    time.sleep(1.2)
    check([e for e in s.events("shoved", None, since) if e[2] == them["Bo"] and e[3] == ann.id], "ann shoves Bo")
    bo = ann.rows("remote", mark, player_name="Bo (AI)")
    check(any(r["posture"] == 3 for r in bo) and math.dist((bo[0]["x"], bo[0]["y"]), (bo[-1]["x"], bo[-1]["y"])) > 1, "who flies away and lies there, as ann's game is told")

    # Shots, both ways, by the arena's rules.
    s.bot(a, ann, "armed")
    s.t("loadout", arena=a, weapon="weapon_pistol", health=100, armour=0)
    s.t("place", arena=a, session=ann.id, at="8,16,0,180")
    s.t("place", arena=a, session=them["Ines"], at="8,6,0,0")
    time.sleep(2.5)
    since = s.mark()
    for shot in range(14):
        s.bot(a, ann, "shoot", seen("Ines")["entity"], "5875B5DC")
        time.sleep(.5)
        if s.events("died", since=since):
            break
    died = [e for e in s.events("died", since=since) if e[2] == them["Ines"]]
    hits = [e for e in s.events("hit", since=since) if e[2] == them["Ines"]]
    check(len(hits) == 2 and len(died) == 1 and died[0][3] == ann.id, f"ann shoots Ines, twice four hits of 25 for 200 health: {len(hits)}, {died}")
    check(any("player.hit" in r["text"] and "Ines (AI)" in r["text"] for r in ann.rows("notice")), "and her game marks the hits")
    time.sleep(.5)
    check(seen("Ines")["posture"] == 6, "Ines lies dead")
    s.t("place", arena=a, session=them["Ines"], at="8,6,0,0")
    time.sleep(1.5)
    check(seen("Ines")["posture"] == 0 and s.state(a)[them["Ines"]][4] == "true", "and is alive again when placed")
    since, own = s.mark(), len(ann.lines)
    s.t("ai_do", arena=a, session=them["Ines"], shoot=ann.id, aim=1)
    began = time.time()
    died = s.event("died", ann, since, 25)
    check(died is not None and died[3] == them["Ines"], f"Ines shoots ann, after {time.time() - began:.1f} s: {died}")
    shown = ann.rows("remote", own, player_name="Ines (AI)")
    check(shown[-1]["weapon"] != 0 and any(r["weapon_flags"] & 2 for r in shown) and len({r["shots"] for r in shown}) > 2, "with a weapon, aim and shots ann's game shows")
    s.t("ai_do", arena=a, session=them["Ines"])
    s.t("place", arena=a, session=ann.id, at="8,16,0,180")
    time.sleep(1)

    # Watching one who is far away: the cars ann's game is told of are those round them, not those round ann.
    s.t("build", arena=a, n=2, first=100, y=380)
    s.t("build", arena=a, n=2, first=200, y=-300)
    s.t("place", arena=a, session=ann.id, at="2,-298,0,0")
    s.t("car", arena=a, session=them["Kim"], model="blista2", at="2,382,0,0")
    time.sleep(3)
    mark = len(ann.lines)
    time.sleep(.5)
    check(ann.rows("remote", mark, player_name="Kim (AI)") and not ann.rows("vehicle", mark), "Kim is 680 m away in a car: ann is told of Kim, as of everybody in an arena, and not of the car")
    s.t("spectate", arena=a, session=ann.id, on=True)
    time.sleep(1)
    s.bot(a, ann, "watch", seen("Kim")["entity"])
    s.t("ai_do", arena=a, session=them["Kim"], go="4,384", mps=2)
    time.sleep(2)
    mark = len(ann.lines)
    time.sleep(.5)
    check(ann.rows("vehicle", mark), "ann watches Kim and sees the car")
    s.t("ai_remove", session=them["Kim"])
    time.sleep(2)
    mark = len(ann.lines)
    time.sleep(.5)
    check(ann.rows("remote", mark, player_name="Rosa (AI)") and not ann.rows("vehicle", mark), "Kim and the car are taken away: ann looks at somebody who is still there")
    s.t("place", arena=a, session=ann.id, at="8,16,0,180")
    time.sleep(1)

    # A car.
    mark = len(ann.lines)
    check("ok true" in s.t("car", arena=a, session=them["Theo"], model="blista2", at="0,0,0,0"), "Theo gets a car")
    time.sleep(1.5)
    s.t("ai_do", arena=a, session=them["Theo"], go="0,19", mps=8)
    time.sleep(4)
    cars = ann.rows("vehicle", mark)
    check(cars and math.dist((cars[0]["x"], cars[0]["y"]), (cars[-1]["x"], cars[-1]["y"])) > 10 and max(c["speed"] for c in cars) > 4, f"and drives it: {len(cars)} {cars[-1:]}")
    theo = seen("Theo")
    check(cars and any('"seats"' in r["text"] and f'"{theo["player"]}"' in r["text"] for r in ann.rows("notice")), "ann's game knows who is at the wheel")
    s.t("uncar", arena=a, session=them["Theo"])
    time.sleep(1)
    check(not ann.rows("vehicle", len(ann.lines) - 5), "the car is taken away again")

    # Out, and everything of theirs with them.
    s.t("ai_remove", session=them["Bo"])
    time.sleep(1)
    mark = len(ann.lines)
    time.sleep(.6)
    check(not ann.rows("remote", mark, player_name="Bo (AI)") and ann.rows("remote", mark, player_name="Rosa (AI)"), "Bo is taken away, the others stay")
    check(them["Bo"] not in s.state(a), "and is in no list")
    own = len(ann.lines)
    s.say("resource stop arena.trial")
    check(lobby(ann, own), "the resource stops: ann is back in the lobby")
    time.sleep(1.5)
    mark = len(ann.lines)
    time.sleep(.6)
    check(not [r for r in ann.lines[mark:] if "(AI)" in str(r.get("player_name"))], "with no AI player")
    check(count(s.port)[0] == 1, "one player, as before")
    s.stop()
    r = s.wait("arena_stats", 30) or {}
    left = s.wait("shutdown", 10) or {}
    check(left.get("entities", 9) <= 1, f"nothing of them is left in the world: {left}")
    check(r.get("ai_p95_us", 1e9) < 1500, f"five of them cost {r.get('ai_p50_us')} us a tick, 95% {r.get('ai_p95_us')} us")
    check(not [r for r in s.lines if any(w in r.get("event", "") for w in ("kick", "strike", "violation"))], "nobody was punished")


def ai_load():
    """What forty-eight AI players cost a real server, and how they look at 200 ms."""
    s = Server(prepare(), "--run-ms", 120000)
    relay = Relay(s.port, 200, 40, 0, 1000)
    people = [Player(f"p{k}", relay.at if k == 0 else s.port, 90) for k in range(6)]
    time.sleep(1.5)
    for p in people:
        a = s.open()
        s.t("build", arena=a, n=8)
        s.t("enter", arena=a, session=p.id, at="12,12,0,0")
        check("ok" in s.say(f"script t-crowd {a} 8"), f"eight AI players beside {p.name}")
    time.sleep(6)
    before, marks = s.mark(), [len(p.lines) for p in people]
    time.sleep(16)
    check(count(s.port)[0] == 6, "the server says six players")
    for p, mark in zip(people[:2], marks):
        tracks = {}
        for r in p.lines[mark:]:
            if r.get("event") == "remote" and "(AI)" in r["player_name"]:
                tracks.setdefault(r["entity"], []).append((r["x"], r["y"]))
        steps = sorted(math.dist(a, b) for t in tracks.values() for a, b in zip(t, t[1:]))
        check(len(tracks) == 8 and steps[len(steps) * 99 // 100] < 1.1 and steps[-1] < 2.5,
              f"{p.name} sees eight of them move smoothly: a tenth of a second is {steps[len(steps) // 2]:.2f} m, 99% {steps[len(steps) * 99 // 100]:.2f}, most {steps[-1]:.2f}")
    ticks = sorted(r["tick_p99_us"] for r in s.rows("net_stats", before) if "tick_p99_us" in r)
    check(ticks and ticks[len(ticks) // 2] < 5000, f"the server's tick at the 99th percentile {ticks} us (under 5000 of 50000)")
    s.stop()
    r = s.wait("arena_stats", 30) or {}
    print("       ", r, flush=True)
    check(r.get("ai_p95_us", 1e9) < 1500, f"forty-eight cost {r.get('ai_p50_us')} us a tick, 95% {r.get('ai_p95_us')} us, most {r.get('ai_max_us')} us (95% under 1500)")


def load():
    """What a step costs with sixteen players inside, and what they are sent."""
    s = Server(prepare(), "--run-ms", 120000)
    players = [Player(f"p{k:02}", s.port, 100) for k in range(16)]
    time.sleep(2)

    def measure(name, rooms):
        since = s.mark()
        for a, group in rooms:
            for k, p in enumerate(group):
                s.t("enter", arena=a, session=p.id, at=f"{k % 8 * 4},{k // 8 * 4},0,0")
        ready = [s.event("ready", p, since, 16) for _, group in rooms for p in group]
        check(all(e and e[3] == "" for e in ready), f"{name}: all sixteen stand on their stage")
        for a, group in rooms:
            for k, p in enumerate(group):
                s.bot(a, p, "walk", k % 8 * 4, 12)  # the plates that fall are further out
        before = s.mark()
        bytes0 = [p.rows("arena_bot", what="at")[-1]["bytes"] for p in players]
        began = time.time()
        for turn in range(16):  # as a round does it: something about the pieces and a HUD four times a second
            for a, group in rooms:
                s.t("set", arena=a, id=40 + turn, state="fall" if turn % 2 else "warn", in_ms=300)
            time.sleep(.25)
        took = time.time() - began
        time.sleep(1)
        sent = [(p.rows("arena_bot", what="at")[-1]["bytes"] - b) / took for p, b in zip(players, bytes0)]
        windows = [r for r in s.rows("net_stats", before) if "tick_p99_us" in r]
        ticks = [r["tick_p99_us"] for r in windows]
        print("       ", [(r["tick_p50_us"], r["tick_p99_us"], r["slowest_output_us"], round(r["tick_late_max_ms"]), round(r["loop_max_ms"])) for r in windows], flush=True)
        # The middle one of the two-second windows: a pause of the whole PC hits one of them, a slow server all.
        middle = sorted(ticks)[len(ticks) // 2] if ticks else -1
        check(0 <= middle < 5000, f"{name}: the server's tick at the 99th percentile {middle} us, {max(ticks, default=-1)} in the worst window (under 5000 of 50000)")
        check(max(sent) < 6000, f"{name}: {max(sent):.0f} bytes a second to one player about the arena (under 6000)")
        fell = s.events("fell", since=since)
        check(not fell, f"{name}: nobody fell without a reason: {fell}")

    one = s.open()
    s.t("build", arena=one, n=8)
    measure("sixteen in one arena", [(one, players)])
    s.t("close", arena=one)
    time.sleep(2)
    rooms = []
    for g in range(4):
        a = s.open()
        s.t("build", arena=a, n=8)
        rooms.append((a, players[g * 4:g * 4 + 4]))
    measure("four arenas of four", rooms)
    s.stop()
    r = s.wait("arena_stats", 30) or {}
    check(r.get("p99_us", 1e9) < 3000 and r.get("p50_us", 1e9) < 500, f"an arena step: {r.get('p50_us')} us, 99% {r.get('p99_us')} us, longest {r.get('max_us')} us")
    check(r.get("largest", 1e9) <= 4096, f"the largest message is {r.get('largest')} bytes (at most 4096)")


try:
    {"load": load, "ai": ai, "ai-load": ai_load, "games": games_of_the_arcade}.get("".join(sys.argv[3:4]), games)()
finally:
    for p in processes:
        if p.poll() is None:
            p.kill()
        p.wait()
if failures:
    print(f"FAILED: {failures} (evidence {root})")
    sys.exit(1)
shutil.rmtree(root, ignore_errors=True)
print("ARENA PASSED")
