#!/usr/bin/env python3
"""Weapons, restraints and the engine per player on a real server (server/player_loadout.hpp, docs/developers/WEAPONS_AND_CONTROL.md):
the notices a script's calls send, what is refused, what comes back after a respawn, /engineon by the menu policy, the
account id, and the checks of online.blips.

  python tests/player-control.py <sixm-server> <sixm-client>
"""
import json
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

server, client = Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve()
repo = Path(__file__).resolve().parents[1]
failures = 0
RIGHTS = ["commands.register", "vitals.manage", "sessions.read", "sixm.weapons", "sixm.players.control", "sixm.players.identity", "sixm.ui.send"]
PROBE = '''
local w, p = msix.weapons, msix.players
local function cmd(name, fn) msix.commands.register(name, name .. " <session>", fn) end
local function bad(fn, ...) return not pcall(fn, ...) end
cmd("arm", function(a)
  local s = a[1]
  local gave = w.give({session = s, weapon = "0x5875B5DC", ammo = 30})
  local none = w.list({session = s})
  local set = w.set({session = s, weapons = {{weapon = "0x5875B5DC", ammo = 60}, {weapon = "WEAPON_KNIFE"}}})
  w.remove({session = s, weapon = "WEAPON_KNIFE"})
  local list = w.list({session = s})
  return string.format("gave=%s before=%s set=%s list=%d:%s:%d stranger=%s refused=%s", tostring(gave), tostring(none), tostring(set), #list,
    list[1].weapon, list[1].ammo, tostring(w.give({session = "999", weapon = "WEAPON_PISTOL"})),
    tostring(bad(w.give, {session = s, weapon = "a gun"}) and bad(w.set, {session = s}) and bad(w.give, {session = s, weapon = "WEAPON_PISTOL", ammo = -1})))
end)
cmd("cuff", function(a)
  local s = a[1]
  p.control({session = s, pose = "cuffed", weapons = false, vehicles = false})
  local now = p.controlled({session = s})
  return string.format("pose=%s weapons=%s freeze=%s refused=%s", now.pose, tostring(now.weapons), tostring(now.freeze),
    tostring(bad(p.control, {session = s, pose = "dance"}) and bad(p.control, {session = s, froze = true})))
end)
cmd("uncuff", function(a) p.control({session = a[1]}) return "free " .. tostring(p.controlled({session = a[1]})) end)
cmd("kill", function(a)
  return "health " .. p.damage({character_id = msix.session.character({session = a[1]}), amount = 100000, cause = "test"}).health
end)
cmd("whoami", function(a) return "id " .. tostring(p.identity({session = a[1]})) .. " " .. tostring(p.identity({session = "999"})) end)
cmd("places", function(a)
  local function send(b) msix.ui.send({session = a[1], name = "online.blips", data = {layer = "t", blips = {b}}}) end
  send({id = "a", kind = "area_red", x = 1.0, y = 2.0, z = 3.0, radius = 250})
  send({id = "b", kind = "castle", x = 1.0, y = 2.0, z = 3.0})
  return "refused " .. tostring(bad(send, {id = "c", kind = "area_red", x = 1.0, y = 2.0, z = 3.0, radius = 2}))
end)
'''


def check(ok, what):
    global failures
    print(("[ ok ] " if ok else "[FAIL] ") + what, flush=True)
    failures += 0 if ok else 1


def play(commands, menu="", console=(), watch=False, cut=0):
    """One player's session: what their game was told, and the server's log rows (`watch`: what a second player's was told; `cut`: after so many seconds the game is killed and comes back: what the second one was told). `console`: (seconds, line) for the server."""
    root = Path(tempfile.mkdtemp(prefix="sixm-control-"))
    shutil.copytree(repo / "server/data/resources", root / "resources")
    shutil.rmtree(root / "resources/gameplay.lifecycle", ignore_errors=True)
    shutil.copytree(repo / "server/examples/gameplay.lifecycle", root / "resources/gameplay.lifecycle")
    for name in ["runtime-capabilities.json", "server.toml"]:
        shutil.copy(repo / "server/data" / name, root / name)
    (root / "gameplay.toml").write_text(f'''[gameplay]
server_id = "player-control"
database = "state/gameplay.db"
authentication = "synthetic"
appearance_file = "runtime-capabilities.json"
[population]
keep_out = ["100 -20.5 30 25"]
[player_commands]
allowed = ["arm", "cuff", "uncuff", "kill", "whoami", "places"]
[[vitals.spawn_points]]
name = "spawn.default"
x = 5.0
y = 5.0
z = 1.0
heading = 0.0
[resource_config."gameplay.lifecycle"]
respawn_delay_ms = 1000
[grants]
"gameplay.characters" = ["sessions.read", "sessions.manage", "characters.manage", "characters.data", "commands.register"]
"gameplay.lifecycle" = ["vitals.read", "vitals.manage", "timers"]
"probe.control" = {json.dumps(RIGHTS)}
{menu}''')
    probe = root / "resources/probe.control"
    probe.mkdir()
    (probe / "resource.toml").write_text(f'''[resource]
id = "probe.control"
name = "Probe"
version = "1.0.0"
scripts = ["main.lua"]
permissions = {json.dumps(RIGHTS)}
''')
    (probe / "main.lua").write_text(PROBE)
    log = open(root / "log.txt", "w+", encoding="utf-8")
    p = subprocess.Popen([str(server), "--data", str(root), "--bind", "127.0.0.1", "--port", "0", "--diagnostics-ms", "0", "--console", "1"],
                         cwd=root, stdin=subprocess.PIPE, stdout=log, stderr=subprocess.STDOUT)
    said = lambda: (root / "log.txt").read_text(encoding="utf-8", errors="replace")
    try:
        port, end = None, time.time() + 60
        while not port and time.time() < end:
            for line in said().splitlines():
                if '"event":"listen"' in line:
                    port = json.loads(line)["port"]
            time.sleep(0.1)
        (root / "player.cmd").write_text("\n".join(["pause 1500", *commands]) + "\n")
        ms = 4500 + sum(int(c.split()[1]) for c in commands if c.startswith("pause "))
        c = subprocess.Popen([str(client), "--port", str(port), "--login", "synthetic:alice", "--commands-file", str(root / "player.cmd"),
                              "--duration-ms", str(ms)], stdout=open(root / "alice.txt", "w"))
        if watch:
            w = subprocess.Popen([str(client), "--port", str(port), "--login", "synthetic:bob", "--duration-ms", str(ms - 500)],
                                 stdout=open(root / "bob.txt", "w"))
        if cut:
            time.sleep(cut)
            c.kill()
            c.wait()
            time.sleep(1)
            c = subprocess.Popen([str(client), "--port", str(port), "--login", "synthetic:alice", "--duration-ms", "5000"], stdout=open(root / "again.txt", "w"))
        for after, line in console:
            time.sleep(after)
            p.stdin.write((line + "\n").encode())
            p.stdin.flush()
        def told(proc, name):
            proc.wait(60)
            out = (root / name).read_text(encoding="utf-8", errors="replace")
            texts = [r.get("text", "") for r in map(json.loads, (l for l in out.splitlines() if l.startswith("{")))]
            return texts, [(e["name"], e["data"]) for e in (json.loads(t) for t in texts if t.startswith("{") and '"name"' in t)]
        texts, events = told(c, "again.txt" if cut else "alice.txt")
        return texts, events, told(w, "bob.txt")[1] if watch else [json.loads(l) for l in said().splitlines() if l.startswith("{")]
    finally:
        p.kill()
        p.wait()
        log.close()
        shutil.rmtree(root, ignore_errors=True)


def of(events, name):
    return [d for n, d in events if n == name]


PISTOL = 0x5875B5DC
texts, events, rows = play(["whoami", "arm", "places", "cuff", "kill", "pause 4000", "engineon", "uncuff"])
loadout, control = of(events, "player.loadout"), of(events, "player.control")
if "-v" in sys.argv:
    print("\n".join(texts))
check(any("gave=true before=nil set=true list=1:0x5875B5DC:60 stranger=false refused=true" in t for t in texts),
      f"give, set, remove and list; a stranger is false and bad calls are errors: {[t for t in texts if 'gave=' in t]}")
check(loadout[:1] == [{"serial": 1, "clear": False, "take": [], "give": [{"hash": PISTOL, "ammo": 30}]}], f"the give as the game reads it: {loadout[:1]}")
check(len(loadout) > 2 and loadout[1]["clear"] and loadout[1]["give"][0] == {"hash": PISTOL, "ammo": 60} and "ammo" not in loadout[1]["give"][1] and
      loadout[2]["take"] == [loadout[1]["give"][1]["hash"]], f"the set clears first; a weapon without ammo has none named; the remove: {loadout[1:3]}")
check(loadout[3:] == [{"serial": 4, "clear": True, "take": [], "give": [{"hash": PISTOL, "ammo": 60}]}], f"after the respawn the list again, once: {loadout[3:]}")
cuffed = {"pose": "cuffed", "weapons": False, "vehicles": False}
check(any("pose=cuffed weapons=false freeze=false refused=true" in t for t in texts) and control == [cuffed, cuffed, {}],
      f"cuffed, still cuffed after the respawn, then free: {control}")
check(any("not_allowed: a car starts with its key" in t for t in texts) and not of(events, "player.engine"), "/engineon is for staff where the menu is")
check(any(t.endswith("id synthetic:alice nil") for t in texts), f"the account id: {[t for t in texts if 'id s' in t]}")
check(any("refused true" in t for t in texts) and of(events, "online.blips")[0]["blips"][0]["radius"] == 250, "an area reaches the game, one of 2 m is refused")
check([r["kind"] for r in rows if r.get("event") == "map_kind_unknown"] == ["castle"], "and the log names a kind the game has no icon for")
check(of(events, "world.keep_out") == [{"places": [{"x": 100, "y": -20.5, "z": 30, "radius": 25}]}], f"[population] keep_out reaches the game: {of(events, 'world.keep_out')}")

texts, events, rows = play(["arm", "cuff", "engineon", "engineoff", "pause 3000", "engineon"], '[menu]\nmode = "everyone"\n', [(3.5, "resource stop probe.control")])
check(of(events, "player.engine") == [{"on": True}, {"on": False}, {"on": True}], f"a menu for everyone: /engineon and /engineoff reach the game: {of(events, 'player.engine')}")
check(of(events, "player.control") == [cuffed, {}], f"the resource stopped: nobody stays cuffed: {of(events, 'player.control')}")
_, events, others = play(["cuff", "pause 1500", "kill", "pause 3500", "uncuff", "pause 1500"], watch=True)
seen = [d["poses"] for d in of(others, "player.poses")]
check([[p["pose"] for p in l] for l in seen] == [["cuffed"], [], ["cuffed"], []] and seen[0][0]["entity"].isdigit() and seen[0] == seen[2],
      f"another player sees the pose, not on the dead body, again after the respawn, and its end: {seen}")
check(all(d["poses"] == [] for d in of(events, "player.poses")), "nobody is told of their own")
texts, events, rows = play(["arm", "cuff", "pause 20000"], cut=5)
check(of(events, "player.control") == [cuffed], f"a lost connection opens no handcuffs: {of(events, 'player.control')}")
check([(d["clear"], d["give"]) for d in of(events, "player.loadout")] == [(True, [{"hash": PISTOL, "ammo": 60}])], f"and the weapons a script set are there again: {of(events, 'player.loadout')}")
print("player control:", "passed" if not failures else f"{failures} FAILED")
sys.exit(1 if failures else 0)
