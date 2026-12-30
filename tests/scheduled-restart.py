#!/usr/bin/env python3
""""restart schedule" on a real server (server/process_restart.hpp, server#13), headless:

  a roleplay server starts over as a new process (Linux: the same process id; Windows: the exit status start.ps1 waits
  for) and runs exactly its mode's resources again; where the process cannot start over, the resources restart in it with
  the same list instead of every installed one.

  python tests/scheduled-restart.py <sixm-server>
"""
import json
import os
import secrets
import shutil
import signal
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

server = Path(sys.argv[1]).resolve()
repo = Path(__file__).resolve().parents[1]
failures = 0
ROLEPLAY = ["gameplay.characters", "gameplay.lifecycle", "online.chat", "roleplay.chat", "roleplay.core", "roleplay.jobs"]


def check(ok, what):
    global failures
    print(("[ ok ] " if ok else "[FAIL] ") + what, flush=True)
    failures += 0 if ok else 1


root = Path(tempfile.mkdtemp(prefix="sixm-scheduled-restart-"))
shutil.copytree(repo / "server/data/resources", root / "resources")
for rid in ["gameplay.lifecycle", "online.chat", "online.bank", "vehicles.freeroam", "roleplay.core", "roleplay.chat", "roleplay.jobs"]:
    shutil.copytree(repo / "server/examples" / rid, root / "resources" / rid)
for name in ["runtime-capabilities.json", "appearance-catalogue.larp.json", "server.toml"]:
    shutil.copy(repo / "server/data" / name, root / name)
shutil.copy(repo / "server/presets/online/vehicle-catalogue.json", root / "vehicle-catalogue.json")
(root / "gameplay.toml").write_text('mode = "roleplay"\n\n[gameplay]\nserver_id = "sixm-restart-test"\ndatabase = "state/gameplay.db"\n'
                                    'authentication = "synthetic"\n\n[resources]\n"start-" = ["gameplay.shops", "gameplay.apartments"]\n')


class Run:
    def __init__(self, env=None, extra=()):
        e = {k: v for k, v in os.environ.items() if k not in ("SIXM_MODE", "SIXM_RESTART_EXIT")}
        e.update(env or {})
        self.rows, self.log = [], []
        self.proc = subprocess.Popen([str(server), "--data", str(root), "--bind", "127.0.0.1", "--port", "0", "--console", "1", "--diagnostics-ms", "0",
                                      *extra], cwd=root, env=e, creationflags=0x08000000 if os.name == "nt" else 0, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                                     encoding="utf-8", errors="replace", bufsize=1)
        self.pump = threading.Thread(target=self._pump, daemon=True)
        self.pump.start()

    def _pump(self):
        for line in self.proc.stdout:
            self.log.append(line.rstrip())
            if line.startswith("{"):
                try:
                    self.rows.append(json.loads(line))
                except json.JSONDecodeError:
                    pass

    def seen(self, match, seconds, what, count=1):
        end = time.time() + seconds
        while time.time() < end:
            found = [r for r in list(self.rows) if match(r)]
            if len(found) >= count:
                return found[count - 1]
            time.sleep(0.05)
        raise AssertionError(f"timed out waiting for {what}; log:\n" + "\n".join(self.log[-40:]))

    def command(self, line):
        n = len([r for r in self.rows if r.get("event") == "console"])
        self.proc.stdin.write(line + "\n")
        self.proc.stdin.flush()
        return self.seen(lambda r: r.get("event") == "console", 20, f"the reply to {line!r}", n + 1)

    def started(self):
        return sorted(l.split()[0] for l in self.command("resource list")["output"].splitlines() if l.endswith(" started"))


def failed(rows):
    return [r for r in rows if r.get("event") in ("resource_failed", "resource_problem")]


ready = lambda r: r.get("event") == "gameplay_ready"

# 1. The process starts over.
s = Run({"SIXM_RESTART_EXIT": "75"} if os.name == "nt" else None)
try:
    s.seen(ready, 60, "the start")
    check(s.started() == ROLEPLAY, f"the mode's resources at the start: {s.started()}")
    check(s.command("restart schedule 1s new prices")["ok"], "restart schedule")
    s.seen(lambda r: r.get("event") == "process_restart", 30, "the process restart")
    closing = s.seen(lambda r: r.get("event") == "closing_notice", 5, "the closing sentence")
    check(closing["text"] == "Server restarting: new prices. Reconnect in a minute.", f"players are told why: {closing['text']!r}")
    if os.name == "nt":
        check(s.proc.wait(timeout=20) == 75, "the server ends with the status start.ps1 waits for")
        s = Run({"SIXM_RESTART_EXIT": "75"})
        s.seen(ready, 60, "the second start")
    else:
        s.seen(ready, 60, "the second start", 2)
        check(s.proc.poll() is None, "the same process id serves again")
        pins = [r["pin"] for r in s.rows if r.get("event") == "listen"]
        check(len(pins) == 2 and pins[0] == pins[1], "it listens again with the same TLS key")
    check(s.started() == ROLEPLAY, f"after the restart, exactly the mode's resources: {s.started()}")
    check(not failed(s.rows), f"nothing failed: {failed(s.rows)}")
finally:
    s.proc.kill()
    s.proc.wait()

# 1b. A stop while the server closes for the restart wins: "systemctl stop", Ctrl+Break.
CTRL_BREAK = """import ctypes, sys
k = ctypes.windll.kernel32
k.FreeConsole()
keep = ctypes.WINFUNCTYPE(ctypes.c_int, ctypes.c_uint)(lambda event: 1)  # the key reaches this helper as well
ready = k.AttachConsole(int(sys.argv[1])) and k.SetConsoleCtrlHandler(keep, 1)
print("ready" if ready else "no console", flush=True)
sys.stdin.readline()
sys.exit(not k.GenerateConsoleCtrlEvent(1, 0))
"""
caught = 0
# Windows closes within milliseconds: at once each time, until the key came while it closed.
for delay in (0,) * 6 if os.name == "nt" else (0, 0.02, 0.05, 0.1, 0.2, 0.4):
    if caught:
        break
    s = Run({"SIXM_RESTART_EXIT": "75"} if os.name == "nt" else None)
    keys = None
    try:
        s.seen(ready, 60, "the start")
        if os.name == "nt":  # its console is held open before, so the key is pressed at once
            keys = subprocess.Popen([sys.executable, "-c", CTRL_BREAK, str(s.proc.pid)], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
            check(keys.stdout.readline().strip() == "ready", "the server's console")
        s.command("restart schedule 1s")
        if os.name == "nt":  # seen() looks every 50 ms, longer than the closing takes
            end = time.time() + 30
            while time.time() < end and not any('"scheduled_restart"' in line for line in list(s.log)):
                time.sleep(0.00005)
        s.seen(lambda r: r.get("event") == "scheduled_restart", 30, "the restart")
        time.sleep(delay)
        if os.name == "nt":
            keys.stdin.write("now\n")
            keys.stdin.flush()
            ended = s.proc.wait(timeout=30)
            caught += ended == 0
            check(keys.wait(timeout=30) == 0 and ended in (0, 75), f"Ctrl+Break during the restart: {'the server stops' if ended == 0 else 'it had ended already'}: {ended}")
        else:
            s.proc.send_signal(signal.SIGTERM)
            try:
                ended = s.proc.wait(timeout=30)
            except subprocess.TimeoutExpired:
                ended = "still running"
            check(ended == 0, f"a stop {delay} s into the restart ends the server: {ended}")
    finally:
        s.proc.kill()
        s.proc.wait()
        if keys and keys.poll() is None:
            keys.kill()

if os.name != "nt":  # the console reader outlives the closing: a stop it took would be lost with it (4 % of the tries below)
    s = Run()
    try:
        s.seen(lambda r: r.get("event") == "listen", 60, "the start")
        s.command("resource list")
        stops = sum(1 << (n - 1) for n in (signal.SIGINT, signal.SIGTERM, signal.SIGHUP))
        masks = {t.name: int(next(l for l in (t / "status").read_text().splitlines() if l.startswith("SigBlk")).split()[1], 16) & stops
                 for t in Path(f"/proc/{s.proc.pid}/task").iterdir()}
        check(masks.pop(str(s.proc.pid)) == 0 and list(masks.values()).count(stops) == 1, f"the main thread takes stop signals, the console reader does not: {masks}")
    finally:
        s.proc.kill()
        s.proc.wait()

if os.name != "nt":  # at the change of the process itself, as soon as the line about it is out
    for sig in (signal.SIGTERM, signal.SIGINT) * 5:
        s = Run()
        try:
            s.seen(ready, 60, "the start")
            s.command("restart schedule 1s")
            end = time.time() + 30
            while time.time() < end and not any('"process_restart"' in line for line in list(s.log)):
                time.sleep(0.00005)
            s.proc.send_signal(sig)
            try:
                ended = s.proc.wait(timeout=30)
            except subprocess.TimeoutExpired:
                ended = "still running"
            check(ended == 0, f"{sig.name} while the process changes ends the server: {ended}")
        finally:
            s.proc.kill()
            s.proc.wait()

check(caught or os.name != "nt", "a stop that came while the server closed was seen")

# 2. A supervisor's run (--stop-file) keeps its process: the resources restart in it, with the same list.
s = Run(extra=["--stop-file", ".sixm-stop-" + secrets.token_hex(16)])
try:
    s.seen(ready, 60, "the managed start")
    s.command("restart schedule 1s")
    s.seen(lambda r: r.get("event") == "scheduled_restart" and r["process"] is False, 30, "the restart in place")
    time.sleep(1)
    check(s.proc.poll() is None and not [r for r in s.rows if r.get("event") == "process_restart"], "the process stays")
    check(s.started() == ROLEPLAY, f"restarted in place, exactly the mode's resources: {s.started()}")
    check(not failed(s.rows), f"nothing failed: {failed(s.rows)}")
finally:
    s.proc.kill()
    s.proc.wait()

# 3. roleplay.core and online.bank both have a /money (resources#12): both run, whichever starts first.
config = root / "gameplay.toml"
plain = config.read_text()
bank = '[grants]\n"online.bank" = ["economy.read", "economy.admin", "sessions.read", "sixm.players.status", "sixm.players.permissions", "store", "sixm.ui.send", "commands.register", "ui.methods"]\n'
for start in ['"start+" = ["online.bank"]\n', 'start = ["online.bank", ' + ", ".join(f'"{r}"' for r in ROLEPLAY) + "]\n"]:
    config.write_text((plain + start if "+" in start else plain.split("[resources]")[0] + "[resources]\n" + start) + bank)
    s = Run()
    try:
        s.seen(ready, 60, "the start with online.bank")
        check(s.started() == sorted(ROLEPLAY + ["online.bank"]) and not failed(s.rows), f"with online.bank ({start.strip()[:22]}...): {s.started()} {failed(s.rows)}")
    finally:
        s.proc.kill()
        s.proc.wait()
time.sleep(0.3)
shutil.rmtree(root, ignore_errors=True)

print("scheduled-restart:", "PASSED" if not failures else f"{failures} FAILED", flush=True)
sys.exit(1 if failures else 0)
