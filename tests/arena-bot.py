"""A test player that plays SixM Arcade by itself on a server for real games (--arena-bot, client/arena_trial.hpp).

python tests/arena-bot.py <sixm-server> <sixm-client>

It is refused beside a game and with anything but a synthetic login; it comes in by the server's spawn offer, as a game does, with a
model everybody can draw; two of them open a room, play a match and lose it by themselves. Nothing opens a window.
Prints ARENA BOT PASSED.
"""
import json
import shutil
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

server, client = (Path(p).resolve() for p in sys.argv[1:3])
repo = Path(__file__).resolve().parents[1]
root = Path(tempfile.mkdtemp(prefix="sixm-arena-bot-"))
MODEL = "ambient_activewear"
failures = 0


def check(ok, what):
    global failures
    print(("[ ok ] " if ok else "[FAIL] ") + what, flush=True)
    failures += 0 if ok else 1


class Process:
    def __init__(self, *args):
        self.rows, self.log = [], []
        self.proc = subprocess.Popen([str(a) for a in args], cwd=root, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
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

    def wait(self, match, seconds):
        end = time.time() + seconds
        while time.time() < end:
            for r in list(self.rows):
                if match(r):
                    return r
            time.sleep(0.05)
        return None

    def stop(self):
        self.proc.kill()
        self.proc.wait()


def refused(*args):
    r = subprocess.run([str(client), "--port", "1", "--duration-ms", "1000", *args], cwd=root, capture_output=True, text=True, timeout=20)
    return r.returncode != 0 and "--arena-bot" in r.stdout + r.stderr


check(refused("--arena-bot", "quick"), "refused without a login")
check(refused("--arena-bot", "quick", "--login", "account:somebody"), "refused with somebody's account")
check(refused("--arena-bot", "quick", "--login", "synthetic:ann", "--larp-pid", "4"), "refused beside a game")
check(refused("--arena-bot", "quick now", "--login", "synthetic:ann"), "refused with more than one word")
check(refused("--arena-bot", "quick", "--arena-bot-model", "x\" 1", "--login", "synthetic:ann"), "refused with a model that is no name")

shutil.copytree(repo / "server/data/resources", root / "resources")
for rid in ["gameplay.lifecycle", "vehicles.freeroam", "online.freeroam", "online.chat", "arcade.core"]:
    shutil.copytree(repo / "server/examples" / rid, root / "resources" / rid)
config = root / "resources/arcade.core/config.toml"
config.write_text(config.read_text(encoding="utf-8").replace("lobby_s = 20 ", "lobby_s = 3 "), encoding="utf-8")
for name in ["runtime-capabilities.json", "appearance-catalogue.larp.json", "server.toml"]:
    shutil.copy(repo / "server/data" / name, root / name)
shutil.copy(repo / "server/presets/online/vehicle-catalogue.json", root / "vehicle-catalogue.json")
(root / "gameplay.toml").write_text(f'''mode = "arcade"
[gameplay]
server_id = "sixm-arena-bot-test"
database = "state/gameplay.db"
authentication = "synthetic"
[vehicles]
catalogue_file = "vehicle-catalogue.json"
[character_appearance]
catalogue_file = "appearance-catalogue.larp.json"
reportable_base_models = ["{MODEL}"]
''')
s = Process(server, "--data", root, "--bind", "127.0.0.1", "--port", "0", "--diagnostics-ms", "0", "--require-runtime-ready", "1", "--require-spawn-target", "1",
            "--marina-spawns", "1", "--world-id", "7001", "--spawn-x", "-33.07489", "--spawn-y", "43.542465", "--spawn-z", "2.792256", "--spawn-heading", "28.472508")
bots = {}
try:
    port = (s.wait(lambda r: r.get("event") == "listen" and r["port"], 60) or {}).get("port")
    check(port, "a server that wants a game's whole join")
    bot = lambda r, *what: r.get("event") == "arena_bot" and r["what"] in what
    for name, plays in [("ann", "trapdoor"), ("bob", "follow")]:
        bots[name] = Process(client, "--port", port, "--login", f"synthetic:{name}", "--shared-world", "1", "--duration-ms", "170000", "--arena-bot", plays, "--arena-bot-model", MODEL)
        check(s.wait(lambda r: r.get("event") == "gameplay_spawn" and r["session"] == 1 + 3 * (len(bots) - 1), 25), f"{name} is a person in the lobby")
    for name, b in bots.items():
        check(b.wait(lambda r: bot(r, "enter"), 40), f"{name} went into a room and onto the stage alone")
    for name, b in bots.items():
        check(b.wait(lambda r: bot(r, "go"), 30), f"{name} was let go")
    lost = next((n for _ in range(1600) for n, b in bots.items() if any(bot(r, "watching") for r in b.rows) or time.sleep(0.03)), None)
    check(lost, "one of them fell through and watches")
    # The lobby is some 420 m under the stage: the way from there to the stage is no walk.
    walked = [max((abs(r["x"] - q["x"]) + abs(r["y"] - q["y"]) for r, q in zip(at, at[1:])), default=0) if (at := [r for r in b.rows if bot(r, "at") and not r["held"] and r["z"] > -100]) else 0 for b in bots.values()]
    check(all(1 < w < 15 for w in walked), f"both walked about: {walked}")
    check(not [r for r in s.rows if r.get("level") == "error" or r.get("event") in ("arena_lost", "protocol_error")], "nothing went wrong on the server")
finally:
    if failures:
        for name, p in [("server", s), *bots.items()]:
            print(f"---- {name}\n" + "\n".join(l[:300] for l in p.log if '"remote"' not in l and '"local_pose"' not in l)[-4000:])
    for p in [*bots.values(), s]:
        p.stop()
    time.sleep(0.3)
    shutil.rmtree(root, ignore_errors=True)
print("ARENA BOT PASSED" if not failures else f"ARENA BOT FAILED ({failures})")
sys.exit(failures != 0)
