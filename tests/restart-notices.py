#!/usr/bin/env python3
"""Restart notices on a real gameplay server (0.2.41.1), headless:

  restart notice <delay> [reason] announces to every player and reaches "now" by itself (it restarts nothing),
  status and cancel, restart reason, the command inbox <data>/operator-commands.txt for services without a console,
  min_client_version in gameplay.toml, and the closing sentence the server logs when it stops.

  python tests/restart-notices.py <sixm-server>
"""
import json
import os
import queue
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
source = Path(__file__).resolve().parents[1] / "server" / "data"
failures = 0


def check(ok, what):
    global failures
    print(("[ ok ] " if ok else "[FAIL] ") + what, flush=True)
    failures += 0 if ok else 1


class Server:
    def __init__(self, root, extra=()):
        self.root = root
        self.stop_file = ".sixm-stop-" + secrets.token_hex(16)
        args = [str(server), "--data", str(root), "--bind", "127.0.0.1", "--port", "0", "--console", "1", "--diagnostics-ms", "0", *extra]
        if os.name == "nt":
            args += ["--stop-file", self.stop_file]
        self.proc = subprocess.Popen(args, cwd=root, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                     text=True, encoding="utf-8", errors="replace", bufsize=1)
        self.lines = queue.Queue()
        self.log = []
        self.rows = []
        threading.Thread(target=self._pump, daemon=True).start()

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

    def seen(self, match, seconds, what):
        """A row printed at any time (also one the queue already passed while waiting for a console reply)."""
        end = time.time() + seconds
        while time.time() < end:
            for row in list(self.rows):
                if match(row):
                    return row
            time.sleep(0.05)
        raise AssertionError(f"timed out waiting for {what}; log:\n" + "\n".join(self.log[-30:]))

    def command(self, line):
        self.proc.stdin.write(line + "\n")
        self.proc.stdin.flush()
        return self.wait(lambda r: r.get("event") == "console", 20, f"console reply to {line!r}")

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


def world(extra_gameplay=""):
    root = Path(tempfile.mkdtemp(prefix="sixm-restart-notices-"))
    shutil.copytree(source, root, dirs_exist_ok=True)
    if extra_gameplay:
        gameplay = root / "gameplay.toml"
        text = gameplay.read_text()
        gameplay.write_text(text.replace("[gameplay]\n", "[gameplay]\n" + extra_gameplay + "\n", 1))
    return root


root = world('min_client_version = "0.2.41.1"')
s = Server(root)
try:
    s.seen(lambda r: r.get("event") == "listen", 60, "listening")
    # 0.2.47: the status names the server's release beside the minimum, so an older launcher learns that a newer SixM exists.
    client = server.with_name(server.name.replace("sixm-server", "sixm-client"))
    port = next(r["port"] for r in s.rows if r.get("event") == "listen")
    out = subprocess.run([str(client), "--host", "127.0.0.1", "--port", str(port), "--query", "1", "--timeout-ms", "4000"],
                         capture_output=True, text=True, timeout=30).stdout
    status = next((json.loads(l) for l in out.splitlines() if '"status"' in l), {})
    release = (Path(__file__).resolve().parents[1] / "shared" / "release.hpp").read_text(encoding="utf-8").split('clientRelease = "')[1].split('"')[0]
    check(status.get("release") == release and status.get("min_client_version") == "0.2.41.1", f"status names release {release}: {out[-400:]!r}")
    r = s.command("restart notice 4s SixM 0.2.41.1 update")
    check(r["ok"] and "Server restart in 4 seconds: SixM 0.2.41.1 update." in r["output"], f"restart notice announces: {r['output']!r}")
    a = s.seen(lambda r: r.get("event") == "announce", 5, "first announcement")
    check(a["text"].startswith("Server restart in 4 seconds"), "the first announcement goes to every player")
    r = s.command("restart notice status")
    check(r["ok"] and "restart in" in r["output"] and "update" in r["output"], f"status: {r['output']!r}")
    now = s.seen(lambda r: r.get("event") == "announce" and "restarting now" in r.get("text", ""), 10, "the 'now' announcement")
    check(now["text"] == "Server restarting now: SixM 0.2.41.1 update. Reconnect in a minute.", f"now: {now['text']!r}")
    s.seen(lambda r: r.get("event") == "restart_notice" and r.get("due"), 5, "due")
    check(s.proc.poll() is None, "a restart notice restarts nothing by itself")
    r = s.command("restart notice 10 later")
    check(r["ok"], "a second notice")
    r = s.command("restart notice cancel")
    check(r["ok"] and "cancelled" in r["output"], "cancel")
    s.seen(lambda r: r.get("event") == "announce" and "called off" in r.get("text", ""), 5, "the cancel announcement")
    r = s.command("restart notice cancel")
    check(not r["ok"], "cancel with nothing running fails")
    r = s.command("restart notice soon")
    check(not r["ok"] and "usage" in r["output"], "a bad delay gets the usage")
    # A service without console input: commands from <data>/operator-commands.txt.
    staged = root / "staged-commands.txt"
    staged.write_text("# a comment line\nrestart reason maintenance; back soon\n", encoding="utf-8")
    os.replace(staged, root / "operator-commands.txt")
    r = s.wait(lambda r: r.get("event") == "console", 10, "the inbox command's reply")
    check(r["ok"] and "Server restarting: maintenance, back soon. Reconnect in a minute." in r["output"], f"inbox: {r['output']!r}")
    inbox = [row for row in s.rows if row.get("event") == "operator_inbox"]
    check(inbox and inbox[-1]["commands"] == 1, "the inbox ran one command (comments skipped)")
    time.sleep(1.5)
    check(not (root / "operator-commands.txt").exists() and not (root / ".operator-commands.reading").exists(), "the inbox file is deleted")
finally:
    code = s.stop()
check(code == 0, f"the server stopped (exit code {code})")
closing = [row for row in s.rows if row.get("event") == "closing_notice"]
check(closing and closing[-1]["text"] == "Server restarting: maintenance, back soon. Reconnect in a minute.", f"closing sentence: {closing}")

root = world('min_client_version = "0.2.x"')
s = Server(root)
try:
    s.proc.wait(timeout=60)
except subprocess.TimeoutExpired:
    s.proc.kill()
check(s.proc.returncode not in (0, None) and any("min_client_version" in line for line in s.log), "an invalid min_client_version stops the start")
print("restart-notices:", "PASSED" if not failures else f"{failures} FAILED", flush=True)
sys.exit(1 if failures else 0)
