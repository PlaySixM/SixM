#!/usr/bin/env python3
"""Connections that never send a byte are closed after --silent-wait-ms (server/main.cpp), so they cannot hold an address's
places before login; one that sent the start of a handshake keeps its time, and a player gets in meanwhile.

  python tests/silent-connection.py <sixm-server> <sixm-client>
"""
import json
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path

server, client = Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve()
failures = 0


def check(ok, what):
    global failures
    print(("[ ok ] " if ok else "[FAIL] ") + what, flush=True)
    failures += 0 if ok else 1


def closed_after(s, limit):
    """Seconds until the server closed the socket; None while it is open."""
    start = time.time()
    while time.time() - start < limit:
        s.settimeout(0.2)
        try:
            if s.recv(4096) == b"":
                return time.time() - start
        except (socket.timeout, TimeoutError):
            pass
        except OSError:
            return time.time() - start
    return None


root = Path(tempfile.mkdtemp(prefix="sixm-silent-"))
for tls in ([], ["--tls-dir", str(root / "tls")]):
    log = open(root / "server.txt", "w", encoding="utf-8")
    p = subprocess.Popen([str(server), "--port", "0", "--hz", "20", "--silent-wait-ms", "2000", *tls], cwd=root, stdin=subprocess.DEVNULL,
                         stdout=log, stderr=subprocess.STDOUT)
    try:
        listen, end = None, time.time() + 30
        while not listen and time.time() < end:
            listen = next((json.loads(l) for l in (root / "server.txt").read_text(encoding="utf-8", errors="replace").splitlines()
                           if '"event":"listen"' in l), None)
            time.sleep(0.05)
        kind = "TLS" if tls else "plain"
        silent, talking = (socket.create_connection(("127.0.0.1", listen["port"])) for _ in range(2))
        talking.sendall(b"\x16\x03" if tls else b"\x09")  # the start of a ClientHello; the start of a frame
        pin = ["--tls", "1", "--tls-pin", listen["pin"]] if tls else []
        r = subprocess.run([str(client), "--port", str(listen["port"]), *pin, "--duration-ms", "1500"], capture_output=True, text=True, timeout=30)
        check('"event":"active"' in r.stdout, f"{kind}: a player gets in {'' if 'active' in r.stdout else (r.stdout + r.stderr)[-300:]}")
        took = closed_after(silent, 9)
        check(took is not None, f"{kind}: the silent connection is closed ({took and round(took, 1)} s after the player)")
        check(closed_after(talking, 1.5) is None, f"{kind}: one that began to talk stays")
        silent.close(), talking.close()
    finally:
        p.kill()
        p.wait()
        log.close()
print("silent connection:", "passed" if not failures else f"{failures} FAILED")
sys.exit(1 if failures else 0)
