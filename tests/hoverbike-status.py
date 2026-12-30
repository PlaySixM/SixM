#!/usr/bin/env python3
"""What a launcher learns about hoverbikes before it starts the game (docs/developers/HOVERBIKE_LOOK.md, "On a player's PC").

A real server and the client's status query, headless:
  - [hoverbike] enabled = true: "hoverbike": true in the status reply, on a server nobody has joined;
  - enabled = false, and no [hoverbike] at all (SixM Online, and what a server before 0.2.48 answers): no such field, and
    apart from it the same reply.

  python tests/hoverbike-status.py <sixm-server> <sixm-client>
"""
import json
import queue
import shutil
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

server = Path(sys.argv[1]).resolve()
client = Path(sys.argv[2]).resolve()
repo = Path(__file__).resolve().parents[1]
failures = 0


def check(ok, what):
    global failures
    print(("[ ok ] " if ok else "[FAIL] ") + what, flush=True)
    failures += 0 if ok else 1


def status(name, table):
    """The status reply of a server whose gameplay.toml ends with this table."""
    root = Path(tempfile.mkdtemp(prefix=f"sixm-bike-{name}-"))
    shutil.copytree(repo / "server" / "data", root / "data", ignore=shutil.ignore_patterns("state"))
    config = root / "data" / "gameplay.toml"
    text = config.read_text(encoding="utf-8")
    assert "[hoverbike]" not in text, "the development server has hoverbikes off by leaving the table out"
    config.write_text(text + "\n" + table, encoding="utf-8")
    proc = subprocess.Popen([str(server), "--data", str(root / "data"), "--bind", "127.0.0.1", "--port", "0", "--diagnostics-ms", "0"], cwd=root,
                            stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, encoding="utf-8", errors="replace")
    lines = queue.Queue()
    threading.Thread(target=lambda: [lines.put(line) for line in proc.stdout], daemon=True).start()
    try:
        port, log, end = None, [], time.time() + 30
        while port is None and time.time() < end and (proc.poll() is None or not lines.empty()):
            try:
                log.append(lines.get(timeout=0.2).rstrip("\n"))
            except queue.Empty:
                continue
            if log[-1].startswith('{"event":"listen"'):
                port = json.loads(log[-1])["port"]
        if port is None:
            raise AssertionError(f"{name}: the server did not listen:\n" + "\n".join(log[-20:]))
        asked = subprocess.run([str(client), "--port", str(port), "--query", "1", "--timeout-ms", "3000"], capture_output=True, text=True, encoding="utf-8", timeout=15)
        rows = [json.loads(line) for line in asked.stdout.splitlines() if line.startswith("{")]
        rows = [row for row in rows if row.get("event") == "status"]
        if len(rows) != 1:
            raise AssertionError(f"{name}: no status: {asked.stdout}{asked.stderr}")
        return rows[0]
    finally:
        proc.kill()
        proc.wait()
        for _ in range(20):
            shutil.rmtree(root, ignore_errors=True)
            if not root.exists():
                break
            time.sleep(0.1)


bike = status("on", "[hoverbike]\nenabled = true\n")
off = status("off", "[hoverbike]\nenabled = false\n")
none = status("none", "")
arena = status("arena", "[arena]\nenabled = true\n")
check(bike.get("hoverbike") is True, "a server with hoverbikes says so to someone who has not joined")
check("hoverbike" not in off, "switched off: no such field")
check("hoverbike" not in none, "not in the server's settings: no such field")
check(arena.get("arena") is True and "hoverbike" not in arena, "a server with arenas says that the same way")
check("arena" not in bike and "arena" not in off and "arena" not in none, "every other server says nothing about arenas")


def rest(row):  # what differs from one start of a server to the next is left out
    return {k: v for k, v in row.items() if k not in ("hoverbike", "ping_ms", "tls_pin", "peer_pin", "issuer")}


check(rest(bike) == rest(off) == rest(none), "nothing else in the reply changed")
if failures:
    sys.exit(1)
print("HOVERBIKE STATUS PASSED")
