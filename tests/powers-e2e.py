"""Powers on a real server with real clients (docs/developers/POWERS.md): one player flies, the others see it.

python tests/powers-e2e.py <sixm-server> <sixm-client>

The flight is scripted (--power-trial "fly:<start ms>:<ms>:<m/s>": up, circles at that speed, down on the same spot); every
client prints where it shows each player ten times a second on the machine's one clock, so the viewers' pictures can be laid
over the flyer's own path. Viewers: one on a clean line; one through a relay that delays every byte, varies the delay and
stops now and then (the transport is TCP: a lost packet is such a stop, then a burst); one that joins in the middle of the
flight; one of an older version, which knows no powers. Also: a player whose powers are taken in the air, one who leaves in
the air. Nothing opens a window. Prints POWERS PASSED.

With a third argument "strength": super strength on the server's street (--move-trial): a hero punches a person, slams the
ground among players, lifts a car, throws it. The same viewers, and every body must fly the same way for all of them.

With "heat": heat vision at a person, at players, at a car. With "owncar": a car a player spawned and got out of is lifted and
thrown, first by a player on a clean line, then by the one behind the slow relay.

With "hex": the hexlord's bolt, ward, cage, gate, storm and banishing (--hex-trial): two of them, a player who only looks, one
who comes in the middle, one whose client knows powers but not these, and one who knows none.

With "rockets": a hoverbike's homing rockets at street cars, on a server without powers (docs/developers/HOVERBIKE.md).
"""
import json
import math
import random
import re
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time
import tomllib
from pathlib import Path

server, client = Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve()
older = Path(sys.argv[4]).resolve() if len(sys.argv) > 4 else None  # with "hex": a client of an earlier version, instead of --no-hex
repo = Path(__file__).resolve().parents[1]
root = Path(tempfile.mkdtemp(prefix="sixm-powers-"))
processes = []
failures = 0


def check(ok, what):
    global failures
    print(("[ ok ] " if ok else "[FAIL] ") + what, flush=True)
    failures += 0 if ok else 1


def launch(exe, args, name):
    out = open(root / f"{name}.jsonl", "wb")
    err = open(root / f"{name}.err", "wb")
    p = subprocess.Popen([str(exe), *map(str, args)], cwd=root, stdout=out, stderr=err, stdin=subprocess.DEVNULL,
                         creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    processes.append(p)
    return p


def rows(name, event=None):
    text = (root / f"{name}.jsonl").read_text(encoding="utf-8", errors="replace")
    out = []
    for line in text[:text.rfind("\n") + 1].splitlines():
        if line.startswith("{"):
            try:
                r = json.loads(line)
            except json.JSONDecodeError:
                continue
            if event is None or r.get("event") == event:
                out.append(r)
    return out


def wait_for(name, event, seconds=30):
    end = time.time() + seconds
    while time.time() < end:
        found = rows(name, event)
        if found:
            return found[0]
        time.sleep(.05)
    raise SystemExit(f"FAILED: {name} never said {event} (evidence {root})")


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
                due = now + self.stall / 1000  # a lost packet: nothing gets through until it is sent again
            last = max(last, due)
            with more:
                pieces.append((last, data))
                more.notify()
            if data is None:
                return


def prepare(extra=""):
    data = root / "data"
    shutil.copytree(repo / "server" / "data" / "resources", data / "resources")
    for rid in ["gameplay.lifecycle", "vehicles.freeroam", "online.freeroam", "online.chat", "powers.freeroam"]:
        shutil.copytree(repo / "server" / "examples" / rid, data / "resources" / rid)
    for name in ["runtime-capabilities.json", "appearance-catalogue.larp.json"]:
        shutil.copy(repo / "server" / "data" / name, data / name)
    for name in ["server.toml", "vehicle-catalogue.json"]:
        shutil.copy(repo / "server" / "presets" / "online" / name, data / name)
    (data / "gameplay.toml").write_text('mode = "heroes"\n\n[gameplay]\nserver_id = "sixm-powers-test"\ndatabase = "state/gameplay.db"\n'
                                        'authentication = "synthetic"\n\n[menu]\nmode = "everyone"\n\n[resource_config."powers.freeroam"]\ncooldown_ms = 0\n' + extra)
    return data


def player(name, port, trial, ms, commands=(), more=(), exe=None):
    (root / f"{name}.cmd").write_text("\n".join(commands or ["pause 1000"]) + "\n")
    args = ["--port", port, "--login", f"synthetic:{name}", "--shared-world", 1, *(["--smooth-sync", 1] if trial else []), "--commands-file", root / f"{name}.cmd", "--duration-ms", ms]
    return launch(exe or client, args + (["--power-trial", trial] if trial else []) + list(more), name)


def path_of(name):
    return [(r["t"], r["x"], r["y"], r["z"]) for r in rows(name, "power_track") if r["player"] == "self"]


def seen(viewer, entity, flying_only=False):
    return [(r["t"], r["x"], r["y"], r["z"]) for r in rows(viewer, "power_track")
            if r["player"] == entity and (r["active"] or not flying_only)]


def at(path, t):
    """The path at time t (ms), between its points; None outside it."""
    if not path or t < path[0][0] or t > path[-1][0]:
        return None
    lo, hi = 0, len(path) - 1
    while hi - lo > 1:
        mid = (lo + hi) // 2
        lo, hi = (mid, hi) if path[mid][0] <= t else (lo, mid)
    a, b = path[lo], path[hi]
    f = (t - a[0]) / max(1, b[0] - a[0])
    return tuple(a[i] + (b[i] - a[i]) * f for i in (1, 2, 3))


def lay_over(path, picture):
    """How far behind the picture is (ms), and its distance to the path there: median and 95th percentile (m)."""
    best = None
    for lag in range(0, 1201, 10):
        d = sorted(math.dist(p[1:], q) for p in picture if (q := at(path, p[0] - lag)))
        if len(d) < 20:
            continue
        fit = (d[len(d) // 2], lag, d[int(len(d) * .95)], len(d))
        best = min(best, fit) if best else fit
    return best


def flyer_entity(viewer, name):
    """The entity whose drawn path is this flyer's."""
    path = path_of(name)
    fits = [(fit[0], e) for e in {r["player"] for r in rows(viewer, "power_track")} if (fit := lay_over(path, seen(viewer, e, True)))]
    return min(fits)[1] if fits else None


def run():
    data = prepare()
    launch(server, ["--data", data, "--port", 0, "--world-id", 9, "--spawn-x", 100, "--spawn-y", 200, "--run-ms", 48000, "--diagnostics-ms", 0], "server")
    port = wait_for("server", "listen")["port"]
    check(any(r.get("event") == "powers" and r["enabled"] for r in rows("server")), "the heroes mode turns powers on")
    relay = Relay(port, 110, 40, 350, 4)

    old = player("oldie", port, "", 32000)
    player("wanda", port, "watch", 34000)
    player("lagger", relay.at, "watch", 34000)
    ann = player("ann", port, "fly:7000:20000:45", 36000)
    # Their powers are taken at about 13 s, in the air; the scripted client goes on claiming to fly.
    player("bob", port, "fly:7000:14000:30", 34000, ["pause 11000", "hero off", "pause 1000"])
    carl = player("carl", port, "fly:7000:25000:30", 16000)
    began = time.time()
    wait_for("ann", "power_track")
    time.sleep(8)
    player("later", port, "watch", 18000)
    for p in processes[1:]:
        p.wait(timeout=max(1, 60 - (time.time() - began)))
    codes = {p.args[p.args.index("--login") + 1].split(":")[1]: p.returncode for p in processes[1:]}
    check(not any(codes.values()), f"every client ended by itself, the old one too: {codes}")

    admits = [str(r["caps"]).split(",") for r in rows("server", "admit")]
    check(sum("powers" in a for a in admits) == 6 and len(admits) == 7, "powers are agreed with the six clients that know them, not with the old one")
    grant = (rows("ann", "power_grant") or [{}])[0]
    check(grant.get("powers") == 15 and grant.get("flight_mps") == 45 and grant.get("look") == 1, f"the flyer is told its powers: {grant}")
    check(not [r for r in rows("server") if r.get("event") in ("resource_failed", "resource_permissions_missing")], "the server started every resource")

    path = path_of("ann")
    top = max((math.dist(a[1:], b[1:]) / (b[0] - a[0]) * 1000 for a, b in zip(path, path[1:]) if b[0] > a[0]), default=0)
    check(len(path) > 150 and 40 < top < 55, f"the flyer flew: {len(path)} points, {top:.0f} m/s")
    for viewer, max_lag, near in (("wanda", 400, 1.5), ("lagger", 900, 4.0), ("later", 400, 1.5)):
        entity = flyer_entity(viewer, "ann")
        fit = entity and lay_over(path, seen(viewer, entity, True))
        check(bool(fit) and fit[1] <= max_lag and fit[2] <= near,
              f"{viewer} sees the same flight: " + (f"{fit[1]} ms behind, {fit[0]:.2f} m off, {fit[2]:.2f} m at the 95th percentile, {fit[3]} points" if fit else "not seen"))
        if not fit:
            continue
        shown = [r for r in rows(viewer, "power_presented") if r["player"] == entity]
        flying = [r for r in shown if r["active"]]
        check(flying and flying[0]["look"] == 1 and shown[-1]["active"] == 0, f"{viewer} is shown the state with its trail, and its end")
        if viewer == "later":
            check(flying[0]["rebase"] and flying[0]["elapsed_ms"] > 5000, f"the late joiner sees it already flying: {flying[0]['elapsed_ms']} ms in")
        else:
            # Started where it stands: the take-off is drawn together with the first metres, not after them.
            check(abs(flying[0]["z"] - path[0][3]) < 6, f"{viewer} sees the take-off on the ground: {flying[0]['z'] - path[0][3]:.1f} m up")
        landed = [r for r in shown if not r["active"]][-1]
        check(abs(landed["z"] - path[0][3]) < 6, f"{viewer} sees it end on the ground: {landed['z'] - path[0][3]:.1f} m up")

    states = rows("server", "power_state")
    taken = [r for r in states if r["why"] == "server" and not r["active"]]
    check(len(taken) >= 1, f"powers taken in the air end the state at once: {taken}")
    check(len(rows("server", "power_not_shown")) >= 1, "claims after that are not shown")
    bob = flyer_entity("wanda", "bob")
    mine = [r for r in rows("wanda", "power_presented") if r["player"] == bob]
    check(bob is not None and mine and mine[-1]["active"] == 0 and sum(1 for a, b in zip(mine, mine[1:]) if b["active"] and not a["active"]) == 0,
          "and the viewer sees them end once")
    carls = flyer_entity("wanda", "carl")
    left = max((r["t"] for r in rows("wanda", "power_track") if r["player"] == carls), default=0)
    last = path_of("carl")[-1][0]
    check(carls is not None and carl.returncode == 0 and left - last < 3000, f"a player who leaves in the air is gone {left - last} ms later")
    check(old.returncode == 0 and not (root / "oldie.err").read_text(errors="replace").strip(), "the old client stays, without an error")
    check(not [r for r in rows("server") if re.search("kick|strike|violation", r.get("event", ""))], "nobody is punished")


def body(name, entity, begin=0, end=1e18):
    return [(r["t"], r["x"], r["y"], r["z"]) for r in rows(name, "body_track") if r["entity"] == entity and begin <= r["t"] <= end]


def in_the_air(track, hit):
    """The part of a body's own path between the blow and the ground (the ground is at 0 here)."""
    up = next((k for k, p in enumerate(track) if p[0] >= hit and p[3] > .1), None)
    if up is None:
        return []
    down = next((k for k in range(up, len(track)) if track[k][3] <= .05), len(track) - 1)
    return track[max(up - 1, 0):down + 1]


def compare(path, picture):
    """Of a viewer's picture of that flight: the most it is off the path (m), the most it is late (ms), how far apart they land."""
    if not picture:
        return math.inf, math.inf, math.inf
    fine = [(a[0] + (b[0] - a[0]) * k / 10, [a[i] + (b[i] - a[i]) * k / 10 for i in (1, 2, 3)]) for a, b in zip(path, path[1:]) for k in range(11)]
    off = late = 0
    # A person moves in the owner's own track every 200 ms: that may begin a step into the flight. Where the body still lies in the
    # viewer's picture there is then nothing to compare it with. (Being late is still measured, by where it comes down.)
    waiting = path[0][3] > .1
    for t, *p in picture:
        waiting = waiting and p[2] <= .05
        if waiting or not path[0][0] <= t <= path[-1][0]:
            continue
        near = min(math.dist(p, q) for _, q in fine)
        off = max(off, near)
        late = max(late, t - max(s for s, q in fine if math.dist(p, q) <= near + .05))
    end = path[-1][1:3]
    landed = next((t for t, *p in picture if math.dist(p[:2], end) <= .75), None)
    late = max(late, landed - path[-1][0] if landed else math.inf)
    return off, late if late == math.inf else round(late), min(math.dist(p[1:3], end) for p in picture)


def strength():
    """Everybody stands at the spawn, so the safe zone round it is off here (tests/power_move_tests.cpp has its rules)."""
    # Without a game nobody looks for pavements and kerbs: the places are given here. Parked cars only, they stand still.
    ring = lambda n, r, tail="": ", ".join(f'"{100 + r * math.cos(2 * math.pi * k / n):.2f} {200 + r * math.sin(2 * math.pi * k / n):.2f} 0{tail}"' for k in range(n))
    data = prepare("\n[powers]\nsafe_spawn_m = 0\n\n[combat]\nteleport_protection_s = 3\nspawn_protection_s = 1\n"
                   "\n[population]\nseed = 7\nclasses = [\"pedestrians\", \"parked\"]\n"
                   f"spots = [{ring(10, 45)}]\nparked_spots = [{ring(8, 50, ' 90')}]\n")
    launch(server, ["--data", data, "--port", 0, "--world-id", 9, "--spawn-x", 100, "--spawn-y", 200, "--run-ms", 62000, "--diagnostics-ms", 0], "server")
    port = wait_for("server", "listen")["port"]
    on = (rows("server", "power_strength") or [{}])[0]
    check(on.get("on") and on.get("players") and on.get("people") and on.get("cars"), f"the heroes mode has super strength: {on}")
    relay = Relay(port, 110, 40, 350, 4)
    street = ["--population", 1, "--traffic", 1, "--npc-combat", 1]
    moves = "9000:slam,16000:person,24000:punch,27000:car,36000:lift,40000:hurl,44000:pose"
    hero = player("hank", port, "stand", 50000, more=street + ["--move-trial", moves])
    player("wanda", port, "stand", 50000, more=street)
    player("lagger", relay.at, "stand", 50000, more=street)
    old = player("oldie", port, "", 48000)
    began = time.time()
    wait_for("hank", "move_begun")
    # In the middle of the lift: it is told what lasts (the hero holds something), never the old blows.
    while time.time() - began < 45 and not [r for r in rows("hank", "move_begun") if r["move"] == 3]:
        time.sleep(.05)
    player("later", port, "stand", 9000, more=street)
    for p in processes[1:]:
        p.wait(timeout=max(1, 70 - (time.time() - began)))
    codes = [p.returncode for p in processes[1:]]
    check(not any(codes), f"every client ended by itself: {codes}")

    asked = [(r["move"], r["refused"]) for r in rows("server", "power_move")]
    check([m for m, why in asked if not why] == [2, 1, 3, 4, 7], f"the slam, the punch, the lift, the throw and the pose all happened: {asked}")
    names = {1: "punch", 2: "slam", 3: "lift", 4: "throw"}
    told = {v: {(r["id"], r["move"], r["entity"], r["kind"], r["pusher"], r["vx"], r["vy"], r["vz"]) for r in rows(v, "move_hit")} for v in ("hank", "wanda", "lagger")}
    check(told["hank"] == told["wanda"] == told["lagger"] and told["hank"], f"everyone is told the same hits: {[len(t) for t in told.values()]}")
    for move in (1, 2, 4):
        check(any(h[1] == move for h in told["hank"]), f"the {names[move]} hits something")
    # What is hit is pushed by the game that runs it, exactly one; what was lifted is the hero's by then.
    for hit in {(h[0], h[1], h[2]) for h in told["hank"] if h[1] in (1, 4) and h[3] != 2}:
        by = [v for v in ("hank", "wanda", "lagger") if any(r["mine"] for r in rows(v, "move_hit") if (r["id"], r["entity"]) == (hit[0], hit[2]))]
        check(by == ["hank"] if hit[1] == 4 else len(by) == 1, f"one game pushes what the {names[hit[1]]} hit: {by}")
    slam = [h for h in told["hank"] if h[1] == 2 and h[3] == 2]
    check(len(slam) == 2 and len({h[2] for h in slam}) == 2, f"the slam throws the two players beside the hero, the old client is left alone: {len(slam)}")

    flown = []
    for r in rows("hank", "move_hit"):
        if r["move"] not in (1, 4) or r["kind"] == 2:
            continue
        owner = next((v for v in ("hank", "wanda", "lagger") if any(h["mine"] for h in rows(v, "move_hit") if (h["id"], h["entity"]) == (r["id"], r["entity"]))), "hank")
        path = in_the_air(body(owner, r["entity"], r["t"] - 100, r["t"] + 6000), r["t"])
        check(len(path) >= 8, f"the {names[r['move']]} sends it through the air ({len(path)} samples of {owner})")
        if len(path) < 8:
            continue
        flown.append(r["move"])
        far = math.dist(path[0][1:3], path[-1][1:3])
        check(far > (12 if r["kind"] == 1 else 3), f"the {names[r['move']]} sends it {far:.1f} m")
        for viewer, late in (("hank", 700), ("wanda", 700), ("lagger", 1300)):
            if viewer == owner:
                continue
            off, behind, end = compare(path, body(viewer, r["entity"], path[0][0], path[-1][0] + 1500))
            check(off <= .6 and behind <= late and end <= .75,
                  f"{viewer} sees the same flight: at most {off:.2f} m off its line, {behind} ms late, comes down {end:.2f} m from the place")
    # A thrown car may knock down somebody walking by: one flight more, compared like the others.
    check(1 in flown and 4 in flown, f"both throws were compared: {flown}")
    for viewer in ("hank", "wanda", "lagger"):
        seen = [r["move"] for r in rows(viewer, "move_begun")]
        swing = next((r for r in rows(viewer, "move_begun") if r["move"] == 4), None)
        gone = next((r for r in rows(viewer, "move_hit") if r["move"] == 4), None)
        check(seen == [2, 1, 3, 4, 7], f"{viewer} is told every move once: {seen}")
        check(bool(swing and gone) and 0 < swing["in_ms"] <= 270 and gone["t"] >= swing["t"], f"{viewer} sees the arms swing before the car flies")
    lift = next((r for r in rows("hank", "move_begun") if r["move"] == 3), None)
    hurl = next((r for r in rows("hank", "move_hit") if r["move"] == 4), None)
    if lift and hurl:
        up = max((p[3] for p in body("wanda", lift["target"], lift["t"] + 1000, hurl["t"])), default=-99)
        check(up > 1.5, f"wanda sees the car over the hero's head: {up:.1f} m")
        holding = [r for r in rows("wanda", "power_presented") if r["active"] & 16]
        after = [r for r in rows("wanda", "power_presented") if r["t"] > hurl["t"] and holding and r["player"] == holding[0]["player"]]
        check(bool(holding) and bool(after) and not after[-1]["active"] & 16, "and is shown the hero holding it, and letting go")
    late = [r for r in rows("later", "power_presented") if r["active"] & 16]
    check(bool(late) and late[0]["rebase"], "the late joiner sees the hero holding something")
    check(not [r for r in rows("later", "move_begun") + rows("later", "move_hit") if r["move"] in (1, 2)], "and no blow from before it came")
    check(old.returncode == 0 and hero.returncode == 0 and not (root / "oldie.err").read_text(errors="replace").strip(), "the old client stays, without an error")
    check(not [r for r in rows("server") if re.search("kick|strike|violation|input_rejected", r.get("event", ""))], "nobody is punished")


def heat():
    """Heat vision: the same beam for every viewer, and the server alone decides what it hits."""
    ring = lambda n, r, tail="": ", ".join(f'"{100 + r * math.cos(2 * math.pi * k / n):.2f} {200 + r * math.sin(2 * math.pi * k / n):.2f} 0{tail}"' for k in range(n))
    data = prepare("\n[powers]\nsafe_spawn_m = 0\n\n[combat]\nteleport_protection_s = 3\nspawn_protection_s = 1\n"
                   "\n[population]\nseed = 7\nclasses = [\"pedestrians\", \"parked\"]\n"
                   f"spots = [{ring(10, 25)}]\nparked_spots = [{ring(8, 30, ' 90')}]\n")
    launch(server, ["--data", data, "--port", 0, "--world-id", 9, "--spawn-x", 100, "--spawn-y", 200, "--run-ms", 62000, "--diagnostics-ms", 0], "server")
    port = wait_for("server", "listen")["port"]
    on = (rows("server", "power_heat_vision") or [{}])[0]
    check(on.get("on") and on.get("players") and on.get("people") and on.get("cars"), f"the heroes mode has heat vision: {on}")
    relay = Relay(port, 110, 40, 350, 4)
    street = ["--population", 1, "--traffic", 1, "--npc-combat", 1]
    # At a person; from there at the players who stand where everybody came in; at a car.
    hero = player("hank", port, "stand", 50000, more=street + ["--move-trial", "9000:person,14000:beam,20000:home,26000:beam,32000:car,39000:beam"])
    player("wanda", port, "stand", 50000, more=street)
    player("lagger", relay.at, "stand", 50000, more=street)
    old = player("oldie", port, "", 48000)
    began = time.time()
    wait_for("hank", "beam_begun")
    while time.time() - began < 45 and len(rows("hank", "beam_begun")) < 2:
        time.sleep(.05)
    time.sleep(1)
    player("later", port, "stand", 9000, more=street)  # in the middle of the second beam
    for p in processes[1:]:
        p.wait(timeout=max(1, 70 - (time.time() - began)))
    codes = [p.returncode for p in processes[1:]]
    check(not any(codes), f"every client ended by itself: {codes}")

    begun = [r["t"] for r in rows("hank", "beam_begun")]
    check(len(begun) == 3, f"three beams: {begun}")
    pictures = {}
    for viewer, late in (("wanda", 500), ("lagger", 1100)):
        shown = [r for r in rows(viewer, "power_presented") if r["active"] & 32 or r["active"] == 0]
        lit = [(a["t"], b["t"]) for a, b in zip(shown, shown[1:]) if a["active"] & 32 and not b["active"] & 32]
        first = [e for e in lit if begun[0] <= e[0] < begun[0] + 1600]
        check(bool(first) and first[0][0] - begun[0] <= late, f"{viewer} sees it begin {first[0][0] - begun[0] if first else '-'} ms later")
        long = max((b - a for a, b in lit), default=0)
        check(2400 <= long <= 4200, f"and it runs dry after about three seconds: {long} ms")
        # The first beam follows somebody who walks: each new direction at once. The second stands still: once a second is enough.
        turning = {r["yaw"] for r in rows(viewer, "power_aim") if r["on"] and begun[0] < r["t"] < begun[0] + 3200 + late}
        check(len(turning) >= 8, f"{viewer} sees it turn: {len(turning)} directions in the first beam")
        aims = [r for r in rows(viewer, "power_aim") if r["on"] and begun[1] < r["t"] < begun[1] + 3200 + late]
        pictures[viewer] = aims
        check(len(aims) >= 2, f"{viewer} is told where the still one goes: {len(aims)} aims")
    turns = {v: {round(a["yaw"], 1) for a in p} for v, p in pictures.items()}
    check(turns["wanda"] == turns["lagger"] and len(turns["wanda"]) == 1, f"both see the same line: {turns}")
    hanks = [r for r in rows("hank", "power_track") if r["player"] == "self" and r["t"] > begun[1]]
    if hanks and turns["wanda"]:
        want = math.degrees(math.atan2(100 - hanks[0]["x"], 200 - hanks[0]["y"]))
        off = abs((want - next(iter(turns["wanda"])) + 180) % 360 - 180)
        check(off < 1.5, f"and it goes to where the hero looks: {off:.2f} degrees off")
    late = [r for r in rows("later", "power_presented") if r["active"] & 32]
    check(bool(late) and late[0]["rebase"] and bool([r for r in rows("later", "power_aim") if r["on"]]), "the late joiner sees the beam that is on, and where it goes")

    hits = {v: [r for r in rows(v, "move_hit") if r["move"] == 6] for v in ("hank", "wanda", "lagger")}
    burns = [r for v in hits.values() for r in v if r["kind"] == 0]
    check(bool(burns) and all(r["mine"] for r in burns) and len({r["entity"] for r in burns}) >= 1, f"a person is hurt by the one game that runs it: {len(burns)} blows")
    total = sum(r["damage"] for r in burns if r["t"] < begun[0] + 6000)
    check(60 <= total <= 190, f"for {total} in all, forty a second")
    cars = {v: [(r["entity"], r["id"]) for r in h if r["kind"] == 1] for v, h in hits.items()}
    check(len(cars["hank"]) == 1 and cars["hank"] == cars["wanda"] == cars["lagger"], f"the car burns for everybody, once: {cars}")
    seen_hits = rows("server", "power_beam_hit")
    players_hit = {r["victim"] for r in seen_hits if r["kind"] == "player"}
    check(len(players_hit) >= 1, f"a player in the beam is hit: {players_hit}")
    check(old.returncode == 0 and hero.returncode == 0 and not (root / "oldie.err").read_text(errors="replace").strip(), "the old client stays, without an error")
    check(not [r for r in rows("server") if re.search("kick|strike|violation|input_rejected", r.get("event", ""))], "nobody is punished")


def owncar():
    data = prepare("\n[powers]\nsafe_spawn_m = 0\n\n[population]\nseed = 7\nclasses = [\"parked\"]\nparked_spots = [\"160 200 0 90\"]\n")
    launch(server, ["--data", data, "--port", 0, "--world-id", 9, "--spawn-x", 100, "--spawn-y", 200, "--run-ms", 62000, "--diagnostics-ms", 0], "server")
    port = wait_for("server", "listen")["port"]
    relay = Relay(port, 110, 40, 350, 4)
    street = ["--population", 1, "--traffic", 1, "--npc-combat", 1, "--vehicles", 1]
    player("wanda", port, "stand", 50000, commands=["pause 2000", "spawncar ganado", "pause 2500", "getout"], more=street)
    wait_for("wanda", "active")
    # The first lift is asked for while wanda still sits in it.
    player("hank", port, "stand", 50000, more=street + ["--move-trial", "3000:owncar,4000:lift,9000:owncar,13000:lift,17000:hurl"])
    player("lagger", relay.at, "stand", 50000, more=street + ["--move-trial", "24000:owncar,33000:lift,37000:hurl"])
    old = player("oldie", port, "", 48000, more=["--vehicles", 1])
    began = time.time()
    time.sleep(42)
    player("later", port, "stand", 6000, more=street + ["--move-trial", "2500:owncar,3500:lift"])
    for p in processes[1:]:
        p.wait(timeout=max(1, 70 - (time.time() - began)))
    codes = [p.returncode for p in processes[1:]]
    check(not any(codes), f"every client ended by itself: {codes}")
    asked = [(r["move"], r["refused"]) for r in rows("server", "power_move")]
    check([m for m, why in asked if not why][:4] == [3, 4, 3, 4], f"both lifted it and threw it: {asked}")
    check(asked and asked[0][1] == "nothing-there", f"not while somebody sat in it: {asked[:1]}")
    everybody = ("hank", "wanda", "lagger")
    for thrower in ("hank", "lagger"):
        lift = next((r for r in rows(thrower, "move_begun") if r["move"] == 3 and r["mine"]), None)
        hurl = next((r for r in rows(thrower, "move_hit") if r["move"] == 4 and r["mine"]), None)
        check(bool(lift and hurl), f"{thrower} lifts and throws")
        if not (lift and hurl):
            continue
        car = lift["target"]
        path = in_the_air(body(thrower, car, hurl["t"] - 100, hurl["t"] + 6000), hurl["t"])
        far = math.dist(path[0][1:3], path[-1][1:3]) if path else 0
        check(len(path) >= 8 and far > 12, f"{thrower}'s throw goes {far:.1f} m in {len(path)} samples")
        for viewer in everybody:
            if viewer == thrower or len(path) < 8:
                continue
            up = max((p[3] for p in body(viewer, car, lift["t"] + 1500, hurl["t"])), default=-99)
            slow = 1500 if "lagger" in (viewer, thrower) else 700
            off, behind, end = compare(path, body(viewer, car, path[0][0], path[-1][0] + 2500))
            check(up > 1.5, f"{viewer} sees it over {thrower}'s head: {up:.1f} m")
            check(off <= .8 and behind <= slow and end <= .75, f"{viewer} sees the same flight: at most {off:.2f} m off its line, {behind} ms late, comes down {end:.2f} m from the place")
        check(not body(thrower, car)[-1][3] > .1 and not [r for r in rows(thrower, "body_track") if r["entity"] == car][-1]["owner"], f"it lies on the ground, and is not {thrower}'s any more")
    last = {v: [r for r in rows(v, "body_track")][-1] for v in everybody if rows(v, "body_track")}
    spot = {v: (round(r["x"], 1), round(r["y"], 1)) for v, r in last.items()}
    check(len(spot) == 3 and max(math.dist(a, b) for a in spot.values() for b in spot.values()) < .3, f"everybody has it in the same place at the end: {spot}")
    late = [r for r in rows("later", "move_target")]
    check(bool(late) and late[0]["entity"] == last["hank"]["entity"], "whoever comes later finds the same car there")
    check(not [r for r in rows("server") if re.search("kick|strike|violation|input_rejected|vehicle_sample_refused", r.get("event", ""))], "nobody is punished")
    check(old.returncode == 0 and not (root / "oldie.err").read_text(errors="replace").strip(), "the old client stays, without an error")


def putdown():
    """A car put down lands before its holder's feet, on every screen; one whose holder leaves goes back to where it was."""
    data = prepare("\n[powers]\nsafe_spawn_m = 0\n\n[population]\nseed = 7\nclasses = [\"parked\"]\nparked_spots = [\"160 200 0 90\"]\n")
    launch(server, ["--data", data, "--port", 0, "--world-id", 9, "--spawn-x", 100, "--spawn-y", 200, "--run-ms", 46000, "--diagnostics-ms", 0], "server")
    port = wait_for("server", "listen")["port"]
    relay = Relay(port, 110, 40, 350, 4)
    street = ["--population", 1, "--traffic", 1, "--npc-combat", 1, "--vehicles", 1]
    player("wanda", port, "stand", 36000, commands=["pause 2000", "spawncar ganado", "pause 1000", "getout"], more=street)
    wait_for("wanda", "active")
    player("lagger", relay.at, "stand", 34000, more=street + ["--move-trial", "6000:owncar,8000:lift,12000:drop"])
    player("hank", port, "stand", 25000, more=street + ["--move-trial", "17000:owncar,19000:lift"])  # and leaves with it in his hands
    for p in processes[1:]:
        p.wait(timeout=60)
    check(not any(p.returncode for p in processes[1:]), "every client ended by itself")
    lift, drop = (next((r for r in rows("lagger", "move_begun") if r["move"] == m and r["mine"]), None) for m in (3, 5))
    again = next((r for r in rows("hank", "move_begun") if r["move"] == 3 and r["mine"]), None)
    check(bool(lift and drop and again), "one lifts it and puts it down, the other takes it up after that")
    if not (lift and drop and again):
        return
    car = lift["target"]
    over = [p for p in body("lagger", car, lift["t"] + 1500, drop["t"]) if p[3] > 1.5]
    check(bool(over), "it was over the holder's head")
    for viewer in ("lagger", "wanda", "hank"):
        rest = body(viewer, car, drop["t"] + 3000, again["t"])
        check(bool(rest), f"{viewer} sees it after that")
        if over and rest:
            away = math.dist(over[-1][1:3], rest[-1][1:3])
            check(3.2 < away < 4.5 and abs(rest[-1][3]) < .1, f"{viewer} sees it on the ground {away:.2f} m before the holder's feet, at {rest[-1][3]:.2f}")
    stood = body("wanda", car, 0, again["t"])[-1]
    held = [p for p in body("wanda", car, again["t"]) if p[3] > 1.5]
    end = body("wanda", car)[-1]
    check(bool(held) and end[0] > held[-1][0], "wanda sees the second lift, and what comes after it")
    check(math.dist(stood[1:4], end[1:4]) < .3, f"its holder left: it is back where it stood, {math.dist(stood[1:4], end[1:4]):.2f} m off")
    check(len(rows("server", "power_car_back")) == 1, "put back once, by the server")
    check(not [r for r in rows("server") if re.search("kick|strike|violation|input_rejected", r.get("event", ""))], "nobody is punished")


def hexes():
    """What a cage, a bolt or a storm may touch is in tests/hex_power_tests.cpp; this is the whole way, on a real street."""
    ring = lambda n, r, tail="": ", ".join(f'"{100 + r * math.cos(2 * math.pi * k / n):.2f} {200 + r * math.sin(2 * math.pi * k / n):.2f} 0{tail}"' for k in range(n))
    data = prepare("\n[powers]\nsafe_spawn_m = 0\n\n[combat]\nteleport_protection_s = 3\nspawn_protection_s = 1\n"
                   "\n[population]\nseed = 7\nclasses = [\"pedestrians\", \"parked\"]\n"
                   f"spots = [{ring(10, 45)}]\nparked_spots = [{ring(8, 75, ' 90')}]\n")
    launch(server, ["--data", data, "--port", 0, "--world-id", 9, "--spawn-x", 100, "--spawn-y", 200, "--run-ms", 78000, "--diagnostics-ms", 0], "server")
    port = wait_for("server", "listen")["port"]
    on = (rows("server", "power_hex") or [{}])[0]
    check(on.get("on") and on.get("people") and not on.get("cage_players"), f"the heroes mode has them, and no player is held: {on}")
    relay = Relay(port, 110, 40, 350, 4)
    street = ["--population", 1, "--traffic", 1, "--npc-combat", 1]
    # Its name stands in config.toml and nowhere else: the hero with a bolt.
    config = tomllib.loads((repo / "server/examples/powers.freeroam/config.toml").read_text(encoding="utf-8"))
    hero = ["pause 5000", "hero " + next(h["id"] for h in config["heroes"] if "bolt" in h["powers"]), "pause 1000"]
    asks = "11000:gate@30,20000:bolt@person,22000:bolt@player,26000:ward,27000:struck,29000:cage@person,41000:storm@person,49000:banish@person,54000:flood,57000:bolt@car"
    doc = player("doc", port, "stand", 62000, hero, street + ["--move-trial", "14000:person", "--hex-trial", asks])
    player("eve", port, "stand", 64000, hero, street + ["--hex-trial", "11000:gate@-55,28000:bolt@ward"])
    player("lagger", relay.at, "stand", 64000, more=street)
    was = player("before", port, "stand", 60000, hero, street + ["--move-trial", "14000:car"] + ([] if older else ["--no-hex", 1]), older)
    old = player("oldie", port, "", 60000, exe=older)
    began = time.time()
    while time.time() - began < 45 and not [r for r in rows("lagger", "hex_show") if r["kind"] == 3]:
        time.sleep(.05)
    player("later", port, "stand", 26000, more=street)
    for p in processes[1:]:
        p.wait(timeout=max(1, 85 - (time.time() - began)))
    codes = [p.returncode for p in processes[1:]]
    check(not any(codes), f"every client ended by itself: {codes}")

    used = [(r["spell"], r["refused"]) for r in rows("server", "hex_use")]
    went = [s for s, why in used if not why]
    check(all(went.count(s) >= n for s, n in (("gate", 2), ("bolt", 4), ("ward", 1), ("struck", 1), ("cage", 1), ("storm", 1), ("banish", 1))), f"each of them happened: {went}")
    check(not [u for u in used[:used.index(("banish", ""))] if u[1]], f"and none was refused: {[u for u in used if u[1]][:5]}")
    ids = {r["id"] for r in rows("doc", "hex_bolt")}
    told = {v: {(r["id"], r["storm"], r["by"], r["x"], r["y"], json.dumps([{k: h[k] for k in h if k != "mine"} for h in r["hits"]])) for r in rows(v, "hex_bolt") if r["id"] in ids} for v in ("doc", "eve", "lagger")}
    check(told["doc"] and told["doc"] == told["eve"] == told["lagger"], f"everyone is told the same bolts: {[len(t) for t in told.values()]}")
    me = next(r["by"] for r in rows("doc", "hex_bolt") if r["mine"])
    mine = [r for r in rows("doc", "hex_bolt") if r["mine"] and not r["storm"]]
    asked = {r["serial"]: r for r in rows("doc", "hex_ask")}
    check(mine[0]["hits"] and mine[0]["hits"][0]["entity"] == asked[mine[0]["serial"]]["entity"] and mine[0]["hits"][0]["damage"] == 50, f"the bolt hits the person it was aimed at: {mine[0]['hits']}")
    check(mine[1]["hits"] and mine[1]["hits"][0]["kind"] == 2, f"and the player: {mine[1]['hits']}")
    for b in mine[:2]:
        for h in b["hits"]:
            by = [v for v in ("doc", "eve", "lagger") if any(g["mine"] for r in rows(v, "hex_bolt") if r["id"] == b["id"] for g in r["hits"] if g["entity"] == h["entity"])]
            check(len(by) == 1, f"one game pushes it: {by}")

    gates = rows("server", "player_gate")
    check(len(gates) == 2 and sorted(round(g["jump_m"]) for g in gates) == [30, 55], f"the gate's step is taken at once: {gates}")
    trail = [r for r in rows("lagger", "power_track") if r["player"] == me]
    jumps = [math.dist((a["x"], a["y"]), (b["x"], b["y"])) for a, b in zip(trail, trail[1:])]
    check(jumps and max(jumps) > 25 and not [j for j in jumps if 4 < j < 25], f"the others see a jump, not a flight: {sorted(jumps)[-3:]}")
    check(not [r for r in rows("server", "teleport_protection") if r.get("why") == "moved"], "and it gives no protection and no healing, as a teleport of 50 m would")

    ward = [r for r in rows("lagger", "hex_struck")]
    check(len(ward) >= 2 and ward[0]["share"] == .6 and ward[-1]["share"] < .6, f"the ward takes the street's blows and the other hero's bolt: {[r['share'] for r in ward]}")
    hit = next((r for r in rows("doc", "hex_bolt") if not r["mine"] and not r["storm"]), None)
    check(bool(hit) and not hit["hits"], "which throws nobody")
    cage = [r for r in rows("lagger", "hex_show") if r["kind"] == 3]
    people = {r["entity"] for r in rows("doc", "hex_ask")}
    players = {r["player"] for r in rows("doc", "power_track") if r["player"] != "self"} | {me}
    check(cage and cage[0]["members"] and set(cage[0]["members"]) & people and not set(cage[0]["members"]) & players, f"the cage holds the person, and no player: {cage and cage[0]['members']}")
    storm = [r for r in rows("lagger", "hex_bolt") if r["storm"]]
    check(12 <= len(storm) <= 16 and any(r["hits"] for r in storm) and not any(h["entity"] == me for r in storm for h in r["hits"]), f"the storm: {len(storm)} strokes, {sum(bool(r['hits']) for r in storm)} of them at somebody, never its hero")
    gone = next(r for r in rows("doc", "hex_ask") if r["spell"] == "banish")["entity"]
    end = next((r["t"] for r in rows("doc", "hex_end") if r["kind"] == 6), None)
    for v in ("doc", "eve", "lagger"):
        check(bool(end) and gone in {r["entity"] for r in rows(v, "npc_destroyed")}, f"the banished person is gone for {v}")

    late = rows("later", "hex_show")
    kinds = {r["kind"] for r in late if r["by"] == me}
    first = next((r for r in late if r["kind"] == 3), {"since_ms": 0, "left_ms": 0, "members": []})
    check({1, 2, 3} <= kinds and first["since_ms"] > 100 and abs(first["since_ms"] + first["left_ms"] - 10000) < 100, f"who comes later sees the glow, the ward and the cage, as old as they are: {sorted(kinds)}, {first['since_ms']} ms")
    check(not [r for r in rows("later", "hex_bolt") if r["id"] in {b["id"] for b in mine[:2]}], "and no bolt from before")
    for v in ("lagger", "later"):
        ends = [(r["kind"], r["how"]) for r in rows(v, "hex_end") if r["by"] == me]
        check((3, 1) in ends and ends[-1][0] == 1 and ends[-1][1] == 4 or v == "later", f"{v}: all of it ends, the glow with its hero: {ends}")
    check((1, 4) in [(r["kind"], r["how"]) for r in rows("lagger", "hex_end") if r["by"] == me], "when the hero leaves nothing of it stays")
    refused = [r for r in rows("doc", "hex_refused")]
    check(0 < len(refused) < 60 and mine[-1]["t"] > refused[-1]["t"], f"200 requests at once are dropped with {len(refused)} answers, and the next one works")

    grant = rows("before", "power_grant")[-1]
    check(grant["powers"] == 5 and not [e for e in rows("before") if e["event"].startswith("hex_")], f"a client from before has the hero's flight and strength: {grant['powers']}")
    check(rows("doc", "power_grant")[-1]["powers"] == 5 + 16 + 32 + 64 + 128 + 256 + 512, "and the new one all of it")
    for name, p in (("before", was), ("oldie", old)):
        check(p.returncode == 0 and not (root / f"{name}.err").read_text(errors="replace").strip(), f"the older client ({name}) stays, without an error")
    check(doc.returncode == 0 and not [r for r in rows("server") if re.search("kick|strike|violation|input_rejected", r.get("event", ""))], "nobody is punished")


def rockets():
    """The Skyhook's rockets on the street: a street car is locked, and every player is told and shown the same end of it."""
    ring = lambda n, r, tail="": ", ".join(f'"{85 + r * math.cos(2 * math.pi * k / n):.2f} {203 + r * math.sin(2 * math.pi * k / n):.2f} 0{tail}"' for k in range(n))  # round the circle the bike flies
    data = prepare()
    shutil.copytree(repo / "server" / "examples" / "example.hoverbike", data / "resources" / "example.hoverbike")
    street = (repo / "server" / "modes" / "heroes.toml").read_text(encoding="utf-8")
    models = re.search(r"^models = .*$", street, re.M).group(0)
    (data / "gameplay.toml").write_text(
        'mode = "freeroam"\n\n[gameplay]\nserver_id = "sixm-rockets-test"\ndatabase = "state/gameplay.db"\nauthentication = "synthetic"\n\n[menu]\nmode = "everyone"\n\n'
        '[resources]\n"start+" = ["example.hoverbike"]\n\n[player_commands]\n"allowed+" = ["hoverbike"]\n\n'
        '[grants]\n"example.hoverbike" = ["sixm.hoverbike", "world.read", "instances.read", "commands.register"]\n\n'
        '[hoverbike]\nenabled = true\nsafe_spawn_m = 0\nrocket_count = 4\nreload_s = 0\ncooldown_s = 6\n\n'
        '[combat]\nwitness_reports = true\n\n[vehicles]\ncatalogue_file = "vehicle-catalogue.json"\n\n'
        f'[population]\nenabled = true\nseed = 7\n{models}\nclasses = ["pedestrians", "parked"]\n'
        f'spots = [{ring(8, 53)}]\nparked_spots = [{ring(8, 50, " 90")}]\n\n[population.combat]\nenabled = true\n')
    launch(server, ["--data", data, "--port", 0, "--world-id", 9, "--spawn-x", 100, "--spawn-y", 200, "--run-ms", 62000, "--diagnostics-ms", 0], "server")
    port = wait_for("server", "listen")["port"]
    on = (rows("server", "hoverbike") or [{}])[0]
    check(on.get("enabled") and on.get("street_cars") and on.get("street_people"), f"hoverbikes and the street are on: {on}")
    check(not any(r.get("enabled") for r in rows("server", "powers")), "powers are not")
    relay = Relay(port, 110, 40, 350, 4)
    more = ["--population", 1, "--traffic", 1, "--npc-combat", 1, "--vehicles", 1]
    player("wanda", port, "stand", 46000, more=more)
    player("lagger", relay.at, "stand", 46000, more=more)
    player("ann", port, "stand", 46000, commands=["pause 9000", "hoverbike", "pause 1000"], more=more + ["--vehicle-drive", 15, "--hover-trial", "street"])
    old = player("oldie", port, "", 44000)
    began = time.time()
    for p in processes[1:]:
        p.wait(timeout=max(1, 70 - (time.time() - began)))
    codes = [p.returncode for p in processes[1:]]
    check(not any(codes), f"every client ended by itself: {codes}")
    check(not [r for r in rows("server") if r.get("event") in ("resource_failed", "resource_permissions_missing")], "the server started every resource")

    def told(name, what):
        return [n["data"] for r in rows(name, "hover_notice") if (n := json.loads(r["text"])).get("name") == f"sixm.hover.{what}"]

    fired = told("ann", "launch")
    check(len(fired) == 4 and all(r["target"] for r in fired), f"four rockets, each locked on a street car: {[r['target'] for r in fired]}")
    ends = {v: {e["id"]: (e["entity"], e["x"], e["y"], e["z"]) for e in told(v, "end")} for v in ("ann", "wanda", "lagger")}
    check(ends["ann"] == ends["wanda"] == ends["lagger"] and len(ends["ann"]) == 4, f"each ends once, the same for all three: {[len(e) for e in ends.values()]}")
    went = {r["id"]: r["target"] for r in fired}
    # A thrown car leaves its place empty, and the street may put another one there: right in the way of the next rocket after it.
    def place(entity, before):
        at = [r for r in rows("ann", "body_track") if r["entity"] == entity]
        return min(at, key=lambda r: abs(r["t"] - before)) if at else None

    def in_the_way(shot, met):
        hit = [r["t"] for r in rows("ann", "move_hit") if r["entity"] == met]
        other, goal = (place(met, hit[0]), place(shot["target"], hit[0])) if hit else (None, None)
        if not other or not goal:
            return False
        way = [goal[k] - shot[k] for k in "xyz"]
        length = math.sqrt(sum(w * w for w in way))
        along = sum(w * (other[k] - shot[k]) for w, k in zip(way, "xyz")) / length
        off = math.sqrt(max(0, sum((other[k] - shot[k]) ** 2 for k in "xyz") - along * along))
        return 0 < along < length and off < 3.5

    astray = [r for r in fired if ends["wanda"][r["id"]][0] != went[r["id"]]]
    check(len(astray) <= 1 and all(in_the_way(r, ends["wanda"][r["id"]][0]) for r in astray),
          f"each on the car it was locked on, or one that stood right in its way: {[e[0] for e in ends['wanda'].values()]}")

    names = ("ann", "wanda", "lagger")
    hits = {v: [r for r in rows(v, "move_hit") if r["move"] == 8] for v in names}
    same = {v: sorted((r["id"], r["entity"], r["kind"], r["pusher"], r["vx"], r["vy"], r["vz"], r["ms"], r["damage"]) for r in h) for v, h in hits.items()}
    check(bool(same["ann"]) and same["ann"] == same["wanda"] == same["lagger"], f"everyone is told the same hits: {[len(s) for s in same.values()]}")
    cars, people = [h for h in same["ann"] if h[2] == 1], [h for h in same["ann"] if h[2] == 0]
    check(any(h[7] == 8000 and h[8] == 450 for h in cars), f"a car burns for eight seconds and loses engine: {len(cars)} cars hit")
    check(bool(people) and all(h[8] > 0 for h in people), f"people beside it are hurt: {sorted({h[8] for h in people})}")
    for hit in {h[:2] for h in same["ann"]}:
        by = [v for v in names if any(r["mine"] for r in hits[v] if (r["id"], r["entity"]) == hit)]
        check(len(by) == 1, f"one game throws {hit[1]}: {by}")

    flown = 0
    for r in hits["ann"]:
        if [o for o in hits["ann"] if o["entity"] == r["entity"] and 0 < o["t"] - r["t"] < 5000]:
            continue
        owner = next((v for v in names if any(h["mine"] for h in hits[v] if (h["id"], h["entity"]) == (r["id"], r["entity"]))), "ann")
        path = in_the_air(body(owner, r["entity"], r["t"] - 100, r["t"] + 6000), r["t"])
        if len(path) < 8:
            continue
        flown += 1
        for viewer, late in (("ann", 700), ("wanda", 700), ("lagger", 1300)):
            if viewer == owner:
                continue
            off, behind, end = compare(path, body(viewer, r["entity"], path[0][0], path[-1][0] + 1500))
            check(off <= .6 and behind <= late and end <= .75,
                  f"{viewer} sees the {'car' if r['kind'] else 'person'} fly the same way: at most {off:.2f} m off its line, {behind} ms late, comes down {end:.2f} m from the place")
    check(flown >= 1, f"flights compared: {flown}")
    seen = [r for r in rows("server", "crime_witnessed") if r["crime"] == "explosion"]
    check(bool(seen) and seen[0]["raised"], f"somebody on the street saw it: stars, once per cooldown ({len(seen)} for four rockets)")
    check(old.returncode == 0 and not rows("oldie", "move_hit") and not (root / "oldie.err").read_text(errors="replace").strip(), "the old client stays, hears nothing of it, without an error")
    check(not [r for r in rows("server") if re.search("kick|strike|violation|input_rejected", r.get("event", ""))], "nobody is punished")


try:
    {"strength": strength, "heat": heat, "owncar": owncar, "putdown": putdown, "hex": hexes, "rockets": rockets}.get(sys.argv[3] if len(sys.argv) > 3 else "", run)()
finally:
    for p in processes:
        if p.poll() is None:
            p.kill()
            p.wait()
print(f"evidence {root}")
if failures:
    sys.exit(1)
print("POWERS PASSED")
shutil.rmtree(root, ignore_errors=True)
