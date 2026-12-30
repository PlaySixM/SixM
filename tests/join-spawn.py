#!/usr/bin/env python3
"""Where a player joins on a community server (server/join_spawn.hpp), headless, with the released preset's spawn flags:

  the stock [[vitals.spawn_points]], and own points without join = true (hospitals): the marina, as before; points with
  join = true: the first one, from any distance ("placement":"any", what every released game takes), and the game's
  report from there enters the world; a second player is placed beside the first.
  A player whose game is away gets 250 inputs through at once (a stalled line) and comes back; only an endless flood closes.

  python tests/join-spawn.py <sixm-server> <join-peer>
"""
import json
import math
import shutil
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

server, peer = (Path(p).resolve() for p in sys.argv[1:3])
repo = Path(__file__).resolve().parents[1]
failures = 0
MARINA = (-33.074890, 43.542465)
CITY = (812.5, -240.0, 21.0)
FLAGS = ["--require-runtime-ready", "1", "--require-spawn-target", "1", "--marina-spawns", "1", "--world-id", "7001", "--spawn-x", "-33.074890",
         "--spawn-y", "43.542465", "--spawn-z", "2.792256", "--spawn-heading", "28.472508"]
BASE = 'mode = "roleplay"\n\n[gameplay]\nserver_id = "sixm-join-test"\ndatabase = "state/gameplay.db"\nauthentication = "synthetic"\n'
BASE += '\n[character_appearance]\ncatalogue_file = "appearance-catalogue.larp.json"\nreportable_base_models = ["lucia", "ambient_activewear"]\n'
POINTS = ''.join(f'\n[[vitals.spawn_points]]\nname = "{n}"\nx = {x}\ny = {y}\nz = {z}\nheading = 270.0\n{j}' for n, x, y, z, j in
                 [("hospital", -400.0, 300.0, 10.0, ""), ("city", *CITY, "join = true\n"), ("airport", -900.0, 1200.0, 14.0, "join = true\n")])


def check(ok, what):
    global failures
    print(("[ ok ] " if ok else "[FAIL] ") + what, flush=True)
    failures += 0 if ok else 1


class Process:
    def __init__(self, args, cwd):
        self.rows, self.log = [], []
        self.proc = subprocess.Popen([str(a) for a in args], cwd=cwd, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                     text=True, encoding="utf-8", errors="replace", bufsize=1)
        threading.Thread(target=self._pump, daemon=True).start()

    def _pump(self):
        for line in self.proc.stdout:
            self.log.append(line.rstrip())
            if line.startswith("{"):
                try:
                    self.rows.append(json.loads(line))
                except json.JSONDecodeError:
                    pass

    def wait(self, match, seconds, what):
        end = time.time() + seconds
        while time.time() < end:
            for r in list(self.rows):
                if (v := match(r)):
                    return v
            time.sleep(0.05)
        raise AssertionError(f"timed out waiting for {what}; log:\n" + "\n".join(self.log[-30:]))

    def stop(self):
        self.proc.kill()
        self.proc.wait()


def world(gameplay):
    root = Path(tempfile.mkdtemp(prefix="sixm-join-"))
    shutil.copytree(repo / "server/data/resources", root / "resources")
    for rid in ["gameplay.lifecycle", "online.chat", "roleplay.core", "roleplay.chat", "roleplay.jobs"]:
        shutil.copytree(repo / "server/examples" / rid, root / "resources" / rid)
    for name in ["runtime-capabilities.json", "appearance-catalogue.larp.json", "server.toml"]:
        shutil.copy(repo / "server/data" / name, root / name)
    shutil.copy(repo / "server/presets/online/vehicle-catalogue.json", root / "vehicle-catalogue.json")
    (root / "gameplay.toml").write_text(gameplay)
    return root


def held(how):
    """Its game goes away once it is in the world; then `how` (tests/join_peer.cpp). What it printed, and the server's log."""
    root = world(BASE)
    s = Process([server, "--data", root, "--bind", "127.0.0.1", "--port", "0", "--diagnostics-ms", "0", *FLAGS], root)
    try:
        port = s.wait(lambda r: r.get("event") == "listen" and r["port"], 60, "the listener")
        c = Process([peer, port, "Hanna", "ambient_activewear", "500", how], root)
        code = c.proc.wait(30)
        time.sleep(0.5)
        return code, c.rows, s.rows
    finally:
        s.stop()
        time.sleep(0.3)
        shutil.rmtree(root, ignore_errors=True)


def scenario(gameplay, players=("Alice",)):
    root = world(gameplay)
    s = Process([server, "--data", root, "--bind", "127.0.0.1", "--port", "0", "--diagnostics-ms", "0", *FLAGS], root)
    peers, offers, entered = [], [], []
    try:
        port = s.wait(lambda r: r.get("event") == "listen" and r["port"], 60, "the listener")
        for who in players:
            c = Process([peer, port, who, "ambient_activewear", "20000"], root)
            peers.append(c)
            offers.append(c.wait(lambda r: r.get("name") == "session.spawn_target" and r["data"], 20, f"{who}'s spawn offer"))
            entered.append(c.wait(lambda r: r.get("name") == "session.spawned", 15, f"{who} in the world"))
        return offers, entered, s.rows
    finally:
        for c in peers:
            c.stop()
        s.stop()
        time.sleep(0.3)
        shutil.rmtree(root, ignore_errors=True)


def at(offer, point, within=0.1):
    return math.dist((offer["x"], offer["y"]), point[:2]) < within


offers, entered, rows = scenario(BASE)
check(at(offers[0], MARINA) and entered, f"the stock points: the marina, as before: {offers[0]}")
check(not [r for r in rows if r.get("event") == "join_spawn"], "and nothing said about it")

offers, entered, rows = scenario(BASE + POINTS, ("Alice", "Bob"))
check(at(offers[0], CITY) and abs(offers[0]["z"] - CITY[2]) < 0.1 and offers[0].get("placement") == "any" and offers[0]["heading"] == -90,
      f"the owner's first point with join = true, from any distance: {offers[0]}")
check(at(offers[1], CITY, 6) and not at(offers[1], CITY, 2), f"the next player beside it: {offers[1]}")
check(len(entered) == 2, "both enter the world there")
check([r["points"] for r in rows if r.get("event") == "join_spawn"] == [2], "the server says so at the start")

offers, _, rows = scenario(BASE + POINTS.replace("join = true\n", ""))
check(at(offers[0], MARINA), f"no point marked: the marina, as before: {offers[0]}")
check(any(r.get("event") == "join_spawn" and r["points"] == 0 and "join = true" in r["message"] for r in rows), "and the server says how to change it")

code, said, rows = held("burst")
check(any(r.get("event") == "player_held" for r in rows), "a player whose game went away is held")
check(code == 0 and len([r for r in said if r.get("name") == "session.spawned"]) == 2 and any(r.get("event") == "gameplay_resume" for r in rows)
      and not [r for r in rows if r.get("event") == "reject"], "250 inputs at once: the session lives on and the player comes back where it was")
code, said, rows = held("flood")
closed = [r for r in said if r.get("name") == "closed"]
check(code == 0 and closed and closed[0]["after_ms"] > 8000, f"inputs without end are closed, after many seconds: {closed}")
rejects = [r for r in rows if r.get("event") == "reject"]
check([(r["reason"], r["source"], "session" in r) for r in rejects] == [(7, "held-inputs", True)], f"and the log names the check: {rejects}")
check([r["end"] for r in rows if r.get("event") == "cleanup"] == ["removed"], "...and that the server ended the session")

print("join-spawn:", "PASSED" if not failures else f"{failures} FAILED", flush=True)
sys.exit(1 if failures else 0)
