"""Real dedicated-server enforcement. Optional --pairing uses a private staging registration."""
import argparse
import contextlib
import datetime as dt
import hashlib
import json
import os
from pathlib import Path
import re
import secrets
import shutil
import socket
import sqlite3
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "deploy" / "management"))
from agent import Agent, Native

TARGET = "sxm_0000000001"


def run(*args):
    return subprocess.run(args, check=True, capture_output=True, text=True, timeout=20)


def fixture(kind, duration=None):
    now = dt.datetime.now(dt.timezone.utc)
    return dict(id="act_" + secrets.token_hex(12), actor="sxm_0000000002", kind=kind,
                state="queued", reason="Private fixture moderation", playerId=TARGET, durationMinutes=duration,
                createdAt=now.isoformat(), expiresAt=(now + dt.timedelta(seconds=60)).isoformat())


def test(root, build, pairing, allowlist=False):
    def exe(name):
        return build / (name + (".exe" if os.name == "nt" else ""))
    data = root / "data"
    keys = root / "keys"
    run(exe("sixm-auth-dev"), "keygen", keys, "--kid", "community")
    shutil.copytree(build / "data", data, ignore=shutil.ignore_patterns("state", "logs"))
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        port = sock.getsockname()[1]
    secret = "msx_" + secrets.token_urlsafe(32)
    cfgfile = data / "server.toml"
    config = cfgfile.read_text().split("[management_api]")[0]
    if allowlist:
        config, changed = re.subn(r"(?m)^allowlist = false$", "allowlist = true", config)
        assert changed == 1
    cfgfile.write_text(config + f"""
[management_api]
enabled = true
address = "127.0.0.1"
port = {port}
requests_per_minute = 2000
[[management_api.keys]]
name = "dashboard"
sha256 = "{hashlib.sha256(secret.encode()).hexdigest()}"
[[roles]]
name = "dashboard"
permissions = ["server.status", "players.list", "players.kick", "bans.manage", "allowlist.read", "allowlist.manage"]
[access.assignments]
"api:dashboard" = ["dashboard"]
""")
    source = data / "gameplay.toml"
    text = source.read_text()
    issuer = "https://private-fixture.invalid"
    for k, v in {"issuer": issuer, "jwks_file": (keys / "jwks.json").as_posix(),
                 "server_id": "community-test", "authentication": "sixm"}.items():
        text, count = re.subn("^" + k + r" = .*", k + " = " + json.dumps(v), text, flags=re.M)
        assert count == 1
    source.write_text(text)
    cfg = dict(nativeServerId=re.search(r'(?m)^id = "([^"]+)"', cfgfile.read_text()).group(1),
               nativeCredential=secret, managementPort=port, capabilities=["ban", "unban", "kick", "whitelist.add", "whitelist.remove"],
               issuer="https://auth.example.org", credential="sm1_" + secrets.token_urlsafe(32),
               registrationId="srv_" + secrets.token_hex(12))
    if pairing:
        info = json.loads(pairing.read_bytes())
        assert info["issuer"] == cfg["issuer"] and info["protocol"] == 1
        cfg.update(registrationId=info["serverId"], credential=info["credential"])
    native = Native(cfg)
    # Live retries must retain the durable sequence on the paired machine.
    journal = pairing.parent / "native-acceptance.sqlite" if pairing else root / "agent.sqlite"
    with (root / "server.log").open("w") as log, contextlib.closing(sqlite3.connect(journal)) as db:
        server = subprocess.Popen([exe("sixm-server"), "--bind", "127.0.0.1", "--port", "0", "--data", data,
                                   "--diagnostics-ms", "0", "--tls", "required"], stdout=log, stderr=log)
        try:
            for _ in range(160):
                rows = (root / "server.log").read_text(errors="replace").splitlines()
                listen = next((json.loads(l) for l in rows if l.startswith('{"event":"listen"') and l.endswith("}")), None)
                if listen:
                    break
                if server.poll() is not None:
                    raise RuntimeError("dedicated server startup failed: " + " ".join(rows[-3:])[:500])
                time.sleep(.1)
            assert listen, "no listener"
            def launch_client(duration_ms):
                token = root / "credential"
                run(exe("sixm-auth-dev"), "sign", keys, "--iss", issuer, "--aud", "pin:" + listen["pin"],
                    "--sub", TARGET, "--name", "NativeTrial", "--out", token)
                return subprocess.Popen([exe("sixm-client"), "--host", "127.0.0.1", "--port", str(listen["port"]),
                          "--duration-ms", str(duration_ms), "--login-file", token, "--tls-pin", listen["pin"]],
                          stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True)
            def join():
                with launch_client(900) as peer:
                    output = peer.communicate(timeout=10)[0]
                return next(e for e in map(json.loads, output.splitlines()) if e["event"] == "login")

            agent = Agent(cfg, db, native)
            caps = native.snapshot()["capabilities"]
            if allowlist:
                assert set(caps) == {"ban", "unban", "kick", "whitelist.add", "whitelist.remove"}
                receipts = []
                agent.ack = lambda aid, state: receipts.append((aid, state))
                denied = join()
                assert not denied["ok"] and "allowlist" in denied["text"].lower(), denied
                agent.action(fixture("whitelist.add"), caps)
                assert receipts[-1][1] == "completed" and join()["ok"]
                agent.action(fixture("whitelist.remove"), caps)
                denied = join()
                assert receipts[-1][1] == "completed" and not denied["ok"] and "allowlist" in denied["text"].lower(), denied
                print("Passed actual roster allowlisting, admission and removal.")
                return
            assert join()["ok"], "initial admission"
            assert set(caps) == {"ban", "unban", "kick"}, caps
            if pairing:
                standing = launch_client(240000)
                for _ in range(60):
                    if any(p["playerId"] == TARGET for p in native.snapshot().get("players", [])):
                        break
                    time.sleep(.2)
                else:
                    raise RuntimeError("trial account absent from roster")
                agent.poll()
                print("STAGING HEARTBEAT ACCEPTED with native fixture in roster.", flush=True)
                # Website operator queues typed actions for this disposable identity.
                for expected in ("ban", "unban"):
                    end = time.monotonic() + 240
                    while time.monotonic() < end:
                        agent.poll()
                        done = db.execute("SELECT intent FROM actions WHERE sid=? AND state='completed'",
                                          (agent.sid,)).fetchall()
                        if any(json.loads(i)[0:2] == [expected, TARGET] and
                               json.loads(i)[-2] >= started - 5 for i, in done):
                            break
                        time.sleep(3)
                    else:
                        raise RuntimeError("staging action not delivered: " + expected)
                    result = join()
                    assert result["ok"] == (expected == "unban"), result["text"]
                    if expected == "ban":
                        assert "ban" in result["text"].lower(), result["text"]
                    print("VERIFIED", expected, "admission", result["ok"], flush=True)
            else:
                acks = []
                def ack(aid, state):
                    acks.append((aid, state))
                agent.ack = ack
                with launch_client(8000) as connected:
                    for _ in range(50):
                        if any(p["playerId"] == TARGET for p in native.snapshot().get("players", [])):
                            break
                        time.sleep(.1)
                    kick = fixture("kick")
                    agent.action(kick, caps)
                    assert acks[-1] == (kick["id"], "completed")
                    assert all(p["playerId"] != TARGET for p in native.snapshot().get("players", []))
                    connected.communicate(timeout=10)
                assert join()["ok"], "kick does not ban"
                for duration in (None, 10):
                    ban = fixture("ban", duration)
                    agent.action(ban, caps)
                    rejected = join()
                    assert rejected["ok"] is False and "ban" in rejected["text"].lower(), rejected
                    # A redelivered ban after an unban may only retransmit its result.
                    restore = fixture("unban")
                    agent.action(restore, caps)
                    restarted = Agent(cfg, db, native)
                    restarted.ack = ack
                    restarted.action(ban, caps)
                    assert acks[-1] == (ban["id"], "completed") and join()["ok"]
                interrupted = fixture("ban")
                class LostResult(BaseException):
                    pass
                original = native.apply
                def lose(_):
                    raise LostResult()
                native.apply = lose
                try:
                    agent.action(interrupted, caps)
                except LostResult:
                    pass
                native.apply = original
                agent.action(interrupted, caps)
                assert acks[-1] == (interrupted["id"], "failed") and join()["ok"]
                expired = fixture("ban")
                expired["expiresAt"] = expired["createdAt"]
                before = len(acks)
                agent.action(expired, caps)
                assert len(acks) == before
                print("Passed actual TLS admission, permanent and temporary bans, unban, duplicate, interrupted and expired delivery.")
        finally:
            if "standing" in locals():
                standing.terminate()
                standing.communicate(timeout=10)
            server.terminate()
            server.wait(timeout=10)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    parser.add_argument("--pairing", type=Path)
    args = parser.parse_args()
    started = time.time()
    with tempfile.TemporaryDirectory(prefix="sixm-community-") as directory:
        test(Path(directory), args.build.resolve(), args.pairing)
    if not args.pairing:
        with tempfile.TemporaryDirectory(prefix="sixm-community-") as directory:
            test(Path(directory), args.build.resolve(), None, allowlist=True)
