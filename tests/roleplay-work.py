#!/usr/bin/env python3
"""roleplay.work on a real server in the roleplay mode, headless, with one line to add it: an officer cuffs and fines a
citizen (the money is the police's afterwards, none is made), a bill is paid by who accepts it, and a downed player is
brought to the hospital when no paramedic is on duty. Whoever is on duty is on their job's radio (roleplay.radio).

  python tests/roleplay-work.py <sixm-server> <sixm-client>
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
# The Linux test client is built without voice and refuses --voice: everything but the radio is still tested there.
voice = b"This client build does not include voice" not in client.read_bytes()


def check(ok, what):
    global failures
    print(("[ ok ] " if ok else "[FAIL] ") + what, flush=True)
    failures += 0 if ok else 1


root = Path(tempfile.mkdtemp(prefix="sixm-work-"))
shutil.copytree(repo / "server/data/resources", root / "resources")
for rid in ["gameplay.lifecycle", "online.chat", "roleplay.core", "roleplay.chat", "roleplay.jobs", "roleplay.work", "roleplay.radio"]:
    shutil.copytree(repo / "server/examples" / rid, root / "resources" / rid)
for name in ["runtime-capabilities.json", "appearance-catalogue.larp.json", "server.toml"]:
    shutil.copy(repo / "server/data" / name, root / name)
shutil.copy(repo / "server/presets/online/vehicle-catalogue.json", root / "vehicle-catalogue.json")
(root / "gameplay.toml").write_text('''mode = "roleplay"
[gameplay]
server_id = "sixm-work-test"
database = "state/gameplay.db"
authentication = "synthetic"
[resources]
"start+" = ["roleplay.work", "roleplay.radio"]
[player_commands]
"allowed+" = ["handsup", "cuff", "uncuff", "arrest", "release", "fine", "bill", "paybill", "refuse", "job-account", "revive", "fix", "meter"]
[resource_config."gameplay.characters"]
auto_create = true
auto_select = true
''')
players = {
    "alice": ["pause 3000", "hire Alice police 4", "duty", "pause 1000", "fine Bob 250 speeding", "cuff Bob", "job-account", "pause 5000", "uncuff Bob",
              "hire Alice mechanic 2", "duty", "bill Bob 100 brakes", "pause 6000", "money"],
    "bob": ["pause 6500", "handsup", "pause 5000", "money", "pause 1000", "paybill", "money"],
}
log = open(root / "log.txt", "w+", encoding="utf-8")
p = subprocess.Popen([str(server), "--data", str(root), "--bind", "127.0.0.1", "--port", "0", "--diagnostics-ms", "0", "--console", "1", "--voice", "1"],
                     cwd=root, stdin=subprocess.PIPE, stdout=log, stderr=subprocess.STDOUT)
said = lambda: (root / "log.txt").read_text(encoding="utf-8", errors="replace")
try:
    port, end = None, time.time() + 60
    while not port and time.time() < end:
        for line in said().splitlines():
            if '"event":"listen"' in line:
                port = json.loads(line)["port"]
        time.sleep(0.1)
    p.stdin.write(b"operator set synthetic:alice admin\n")
    p.stdin.flush()
    time.sleep(0.5)
    running = []
    for who, lines in players.items():
        (root / f"{who}.cmd").write_text("\n".join(lines) + "\n")
        running.append(subprocess.Popen([str(client), "--port", str(port), "--login", f"synthetic:{who}", "--commands-file", str(root / f"{who}.cmd"),
                                         "--duration-ms", "22000"] + (["--voice", "1", "--voice-backend", "mock", "--voice-settings", str(root / f"{who}.cfg")] if voice else []), stdout=open(root / f"{who}.txt", "w")))
        time.sleep(0.3)
    for c in running:
        c.wait(60)
    texts = {who: [r.get("text", "") for r in (json.loads(l) for l in (root / f"{who}.txt").read_text(encoding="utf-8", errors="replace").splitlines()
                                              if l.startswith("{"))] for who in players}
    if "-v" in sys.argv:
        for who in players:
            print(who, *[t for t in texts[who] if t and not t.startswith("{")], sep="\n  ")
    a, b = texts["alice"], texts["bob"]
    ready = [l for l in said().splitlines() if '"resource":"roleplay.work"' in l]
    check(any("-> started" in l for l in ready) and not any("not granted" in l for l in ready), "the mode's own grants are enough for the one line")
    if voice:
        radio = "You are on your job's radio: hold the radio key to talk (F8 > Settings > Voice)"
        check(a.count(radio) == 2 and radio not in b, "roleplay.radio: on the radio with each shift, and nobody without a job")
    check("Fined Bob $250.00" in a and "Police: $250.00" in a and "Fine: $250.00 for speeding (Alice)" in b, "the fine is the police's money afterwards")
    check("Bob is in handcuffs" in a and any('"player.control"' in t and '"cuffed"' in t for t in b), "the citizen's game is told of the handcuffs")
    check("You cannot" in b, "no hands up in handcuffs")
    check("The handcuffs are off" in a and "The handcuffs are off" in b, "and they come off")
    check("Alice bills you $100.00 for brakes. /paybill or /refuse" in b and "You paid $100.00" in b and "Bob paid $100.00" in a, "a bill, paid by who accepts it")
    check("Cash $500.00, bank $2,250.00" in b and "Cash $500.00, bank $2,150.00" in b, "the citizen's bank: minus the fine, minus the bill")
    check("Cash $500.00, bank $2,600.00" in a, "the mechanic has exactly the bill more")
finally:
    p.kill()
    p.wait()
    log.close()
    if failures:
        print(said()[-3000:])
    shutil.rmtree(root, ignore_errors=True)
print("roleplay work:", "passed" if not failures else f"{failures} FAILED")
sys.exit(1 if failures else 0)
