#!/usr/bin/env python3
"""Resource console commands on a real server (server/resource_commands.hpp), headless:

  resource refresh, resource ensure <id> (start, restart with edited files, unknown ids found
  by a rescan, missing and broken resources), the official realm's refusal to add resources at
  run time, and a server with its console open that still exits after a stop request.

  python tests/resource-console.py <sixm-server> [sixm-client] [has-larp-extension: 0 or 1]
"""
import json
import os
import queue
import re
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
client = Path(sys.argv[2]).resolve() if len(sys.argv) > 2 else server.with_name("sixm-client" + server.suffix)
# The server emits population_stats even when a headless client has no game adapter.
population_args = ["--population", "1"] if sys.argv[3:4] == ["1"] else []
source = Path(__file__).resolve().parents[1] / "server" / "data"
failures = 0


def check(ok, what):
    global failures
    print(("[ ok ] " if ok else "[FAIL] ") + what, flush=True)
    failures += 0 if ok else 1


def resource(root, rid, text, manifest=None):
    folder = root / "resources" / rid
    folder.mkdir(parents=True, exist_ok=True)
    (folder / "resource.toml").write_text(manifest or f'[resource]\nid = "{rid}"\nversion = "1.0.0"\nscripts = ["main.lua"]\n')
    (folder / "main.lua").write_text(f'msix.log.info("{text}")\n')


class Server:
    def __init__(self, root, quiet=None, interval=0):
        self.root = root
        self.stop_file = ".sixm-stop-" + secrets.token_hex(16)
        args = [str(server), "--data", str(root), "--bind", "127.0.0.1", "--port", "0", "--console", "1", "--diagnostics-ms", str(interval)]
        if quiet is not None:
            args += ["--console-quiet", str(quiet)]
        if interval:
            args += ["--world-id", "17", "--spawn-x", "120", "--spawn-y", "-45", "--spawn-z", "32"]
        if os.name == "nt":  # Windows supervisors stop the server with its stop file
            args += ["--stop-file", self.stop_file]
        self.proc = subprocess.Popen(args, cwd=root, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                     text=True, encoding="utf-8", errors="replace", bufsize=1)
        self.lines = queue.Queue()
        self.log = []
        self.rows = []  # every JSON row, so a check can find one printed before the console reply
        threading.Thread(target=self._pump, daemon=True).start()
        self.port = str(self.wait(lambda r: r.get("event") == "listen", 60, "listening")["port"])

    def _pump(self):
        for line in self.proc.stdout:
            self.log.append(line.rstrip("\n"))
            if line.startswith("{"):
                try:
                    row = json.loads(line)
                    self.rows.append(row)
                    self.lines.put(row)
                except json.JSONDecodeError:
                    pass
        self.lines.put(None)

    def wait(self, match, seconds, what):
        end = time.time() + seconds
        while time.time() < end:
            try:
                row = self.lines.get(timeout=max(0.05, end - time.time()))
            except queue.Empty:
                break
            if row is None:
                break
            if match(row):
                return row
        raise AssertionError(f"timed out waiting for {what}; log:\n" + "\n".join(self.log[-30:]))

    def command(self, line):
        self.proc.stdin.write(line + "\n")
        self.proc.stdin.flush()
        return self.wait(lambda r: r.get("event") == "console", 20, f"console reply to {line!r}")

    def logged(self, rid, text, seconds=10):
        match = lambda r: r.get("event") == "resource_log" and r.get("resource") == rid and text in r.get("message", "")
        if any(match(r) for r in list(self.rows)):
            return True
        return self.wait(lambda r: r.get("event") == "resource_log" and r.get("resource") == rid and text in r.get("message", ""),
                         seconds, f"{rid} logging {text!r}")

    def stop(self):
        if os.name == "nt":
            (self.root / self.stop_file).write_text("")
        else:
            self.proc.send_signal(signal.SIGINT)
        try:
            return self.proc.wait(timeout=20)
        except subprocess.TimeoutExpired:
            self.proc.kill()
            return None


def world(official=False):
    root = Path(tempfile.mkdtemp(prefix="sixm-resource-console-"))
    shutil.copytree(source, root, dirs_exist_ok=True)
    if official:
        gameplay = root / "gameplay.toml"
        gameplay.write_text(gameplay.read_text() + '\n[online]\nrealm = "official"\n')
    return root


root = world()
s = Server(root)
try:
    r = s.command("resource ensure test.absent")
    check(not r["ok"] and "unknown resource test.absent" in r["output"], "ensure of a missing resource fails with its folder name")
    resource(root, "test.hello", "hello v1")
    r = s.command("resource refresh")
    check(r["ok"] and "test.hello" in r["output"] and "stopped" in r["output"], "refresh adds a new folder, stopped")
    r = s.command("resource refresh")
    check(r["ok"] and "no new resources" in r["output"], "a second refresh finds nothing new")
    r = s.command("resource ensure test.hello")
    check(r["ok"] and "started" in r["output"], "ensure starts a stopped resource")
    s.logged("test.hello", "hello v1")
    check(True, "the new resource ran its script")
    resource(root, "test.hello", "hello v2")
    r = s.command("resource ensure test.hello")
    check(r["ok"] and "restarted" in r["output"], "ensure restarts a running resource")
    s.logged("test.hello", "hello v2")
    check(True, "the restart loaded the edited script")
    resource(root, "test.lazy", "lazy v1")
    r = s.command("resource ensure test.lazy")
    check(r["ok"] and "found by a rescan" in r["output"], "ensure of a new folder rescans and starts it")
    s.logged("test.lazy", "lazy v1")
    resource(root, "test.broken", "never", manifest='[resource]\nid = "test.broken"\nscripts = ["main.lua"]\n')
    r = s.command("resource refresh")
    check(r["ok"] and re.search(r"problem in test.broken: .*version", r["output"]) is not None, f"refresh reports a broken manifest: {r['output']!r}")
    r = s.command("resource ensure test.broken")
    check(not r["ok"] and "test.broken" in r["output"], "ensure of a broken resource fails with the reason")
    r = s.command("resource list")
    check(r["ok"] and re.search(r"test\.hello 1\.0\.0 [Ss]tarted", r["output"]) is not None, "resource list shows the ensured resource running")
    r = s.command("help")
    check("resource refresh" in r["output"] and "resource ensure" in r["output"], "help lists both commands")
finally:
    code = s.stop()
check(code == 0, f"the server exits after a stop request with its console open (exit code {code})")

root = world(official=True)
s = Server(root)
try:
    resource(root, "test.sneaky", "should not run")
    r = s.command("resource refresh")
    check(not r["ok"] and "official realm" in r["output"], "an official realm refuses refresh")
    r = s.command("resource ensure test.sneaky")
    check(not r["ok"] and "official realm" in r["output"], "an official realm refuses to ensure an unknown resource")
    r = s.command("resource ensure gameplay.characters")
    check(r["ok"] and "restarted" in r["output"], "an official realm still restarts a known resource")
finally:
    code = s.stop()
check(code == 0, f"official server stopped (exit code {code})")

# Reproduce a command typed across server browser polls. Keep a real player session
# as a positive control so suppressing all cleanup events cannot pass this test.
for quiet in (1, 0, None):
    root = world()
    cfg = root / "gameplay.toml"
    cfg.write_text(cfg.read_text().replace('[population]\nenabled = false',
                   '[population]\nenabled = true\nseed = 7\nspots = ["170 -45 32"]\n'
                   'models = ["2D0764B63AE0CB7E", "2A183FEB65E84A8C"]'))
    s = Server(root, quiet, 250)
    try:
        base = [str(client), "--port", s.port]
        s.proc.stdin.write("resour")
        s.proc.stdin.flush()
        for _ in range(4):
            probe = subprocess.run(base + ["--query", "1"], capture_output=True, text=True, timeout=10, check=True)
            assert any(json.loads(line).get("event") == "status" for line in probe.stdout.splitlines() if line.startswith("{"))
        check(s.command("ce list")["ok"], f"partial command survives four status queries (quiet={quiet})")
        player = subprocess.run(base + ["--login-stdin", "1", "--shared-world", "1", *population_args, "--duration-ms", "1200"],
                                input="synthetic:probe\n", capture_output=True, text=True, timeout=12)
        if player.returncode:
            raise AssertionError(player.stdout + player.stderr + "\n".join(s.log[-10:]))
        s.wait(lambda r: r.get("event") == "cleanup" and r["session"] > 0, 10, "player disconnect")
        check(not s.command("resource ensure test.absent")["ok"], "command errors remain visible")
        events = {r.get("event") for r in s.rows}
        polls = sum(r.get("event") == "cleanup" and r.get("session") == 0 for r in s.rows)
        check(polls == 0, f"browser probes never clean up a player (quiet={quiet}, got {polls})")
        for event in ("population_stats", "peer_stats", "net_stats"):
            check((event in events) == (not quiet), f"{event} follows console verbosity (quiet={quiet})")
    finally:
        code = s.stop()
        shutil.rmtree(root)
    check(code == 0, f"clean shutdown (quiet={quiet})")
print("resource-console:", "PASSED" if not failures else f"{failures} FAILED", flush=True)
sys.exit(1 if failures else 0)
