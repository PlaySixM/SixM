"""Website team -> server operators through the dashboard agent, against a stand-in issuer and a real server.

The stand-in issuer speaks the agent protocol on loopback HTTP and answers heartbeats with a "team". The real
dedicated server runs with its management API (the agent's native key) and SixM account logins signed by a
local fixture key. Checked:
  * an issuer that refuses unknown capabilities (today's dashboard) still gets heartbeats: the agent drops the
    in-game capabilities and keeps them out; a newer one receives them ("ingame.kick", ...);
  * the team becomes website operators; changes and removals follow; a local operator is never changed;
    a heartbeat without "team" changes nothing; an invalid team is ignored;
  * the roster reports each operator's role as its group;
  * a website moderator who joins has the in-game commands of the role, and no more;
  * dashboard moderation and in-game moderation share one ban list.

  python tests/host-operators.py <build dir with sixm-server, sixm-client, sixm-auth-dev>
"""
import contextlib
import datetime as dt
import hashlib
import http.client
import http.server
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
import threading
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "deploy" / "management"))
import agent as agent_module
from agent import Agent, Native

MOD, ADMIN, LOCAL, BANNED, BANNED2 = (f"sxm_000000000{n}" for n in range(1, 6))
KNOWN = {"kick", "ban", "unban", "mute", "whitelist.add", "whitelist.remove"}  # today's issuer
failures = 0


def check(ok, what):
    global failures
    print(("  [ ok ] " if ok else "  [FAIL] ") + what, flush=True)
    failures += 0 if ok else 1


class Issuer(http.server.BaseHTTPRequestHandler):
    """The account issuer's agent endpoints, as SERVER_MANAGEMENT_CONTRACT.md describes them."""
    sid = credential = None
    strict = True
    team = None
    heartbeats = []
    last = 0

    def log_message(self, *args):
        pass

    def do_POST(self):
        cls = type(self)
        body = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
        ok = (self.path == f"/v1/developer/agent/{cls.sid}/heartbeat" and self.headers["Authorization"] == "Bearer " + cls.credential
              and body.get("protocol") == 1 and body.get("sequence", 0) > cls.last)
        if ok:
            cls.last = body["sequence"]
        caps = body.get("capabilities", [])
        status = 401 if not ok else 400 if cls.strict and set(caps) - KNOWN else 200
        cls.heartbeats.append((status, body))
        reply = {"accepted": True, "serverId": cls.sid, "commands": []}
        if cls.team is not None:
            reply["team"] = cls.team
        data = json.dumps(reply if status == 200 else {"error": "Invalid capability."}).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)


def run(*args):
    return subprocess.run(args, check=True, capture_output=True, text=True, timeout=20)


def free_port():
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        return sock.getsockname()[1]


def fixture(kind, player, duration=None):
    now = dt.datetime.now(dt.timezone.utc)
    return dict(id="act_" + secrets.token_hex(12), actor=LOCAL, kind=kind, state="queued", reason="Dashboard fixture",
                playerId=player, durationMinutes=duration, createdAt=now.isoformat(),
                expiresAt=(now + dt.timedelta(seconds=60)).isoformat())


def main(build, root):
    def exe(name):
        return build / (name + (".exe" if os.name == "nt" else ""))
    data, keys = root / "data", root / "keys"
    run(exe("sixm-auth-dev"), "keygen", keys, "--kid", "operators")
    shutil.copytree(build / "data", data, ignore=shutil.ignore_patterns("state", "logs"))
    port, secret = free_port(), "msx_" + secrets.token_urlsafe(32)
    cfgfile = data / "server.toml"
    cfgfile.write_text(cfgfile.read_text().split("[management_api]")[0] + f"""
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
permissions = ["server.status", "players.list", "players.kick", "bans.read", "bans.manage", "sixm.operators.read", "sixm.operators.manage"]
[access.assignments]
"api:dashboard" = ["dashboard"]
""")
    issuer = "https://private-fixture.invalid"
    text = (data / "gameplay.toml").read_text()
    for k, v in {"issuer": issuer, "jwks_file": (keys / "jwks.json").as_posix(), "server_id": "operators-test", "authentication": "sixm"}.items():
        text, count = re.subn("^" + k + r" = .*", k + " = " + json.dumps(v), text, flags=re.M)
        assert count == 1, k
    (data / "gameplay.toml").write_text(text)
    # A local owner the website must never change.
    (data / "operators.toml").write_text(f'[[operator]]\nid = "{LOCAL}"\nrole = "owner"\nsource = "local"\n')

    stand_in = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Issuer)
    threading.Thread(target=stand_in.serve_forever, daemon=True).start()
    issuer_port = stand_in.server_address[1]
    agent_module.http.client.HTTPSConnection = lambda host, timeout=8: http.client.HTTPConnection("127.0.0.1", issuer_port, timeout=timeout)
    cfg = dict(nativeServerId=re.search(r'(?m)^id = "([^"]+)"', cfgfile.read_text()).group(1), nativeCredential=secret,
               managementPort=port, capabilities=["ban", "unban", "kick"], issuer="https://auth.example.org",
               credential="sm1_" + secrets.token_urlsafe(32), registrationId="srv_" + secrets.token_hex(12))
    Issuer.sid, Issuer.credential = cfg["registrationId"], cfg["credential"]
    native = Native(cfg)

    def operators():
        return {o["id"]: (o["role"], o["source"]) for o in native.command("operator list")["result"]["operators"]}

    with (root / "server.log").open("w") as log, contextlib.closing(sqlite3.connect(root / "agent.sqlite")) as db:
        server = subprocess.Popen([exe("sixm-server"), "--bind", "127.0.0.1", "--port", "0", "--data", data,
                                   "--diagnostics-ms", "0", "--tls", "required"], stdout=log, stderr=log)
        try:
            listen = None
            for _ in range(200):
                rows = (root / "server.log").read_text(errors="replace").splitlines()
                listen = next((json.loads(l) for l in rows if l.startswith('{"event":"listen"') and l.endswith("}")), None)
                if listen or server.poll() is not None:
                    break
                time.sleep(.1)
            assert listen, "dedicated server startup failed"

            print("today's issuer (unknown capabilities refused)")
            Issuer.team = [{"playerId": MOD, "role": "moderator"}, {"playerId": ADMIN, "role": "admin"}, {"playerId": LOCAL, "role": "viewer"}]
            agent = Agent(cfg, db, native)
            agent.poll()
            (first, sent1), (second, sent2) = Issuer.heartbeats[-2:]
            check(first == 400 and "ingame.kick" in sent1["capabilities"], "the first heartbeat lists the in-game commands and is refused")
            check(second == 200 and set(sent2["capabilities"]) == {"ban", "unban", "kick"} and sent2["sequence"] > sent1["sequence"],
                  "the agent sends it again without them (new sequence)")
            agent.poll()
            check(Issuer.heartbeats[-1][0] == 200 and len(Issuer.heartbeats) == 3, "and leaves them out from then on")
            ops = operators()
            check(ops.get(MOD) == ("moderator", "website") and ops.get(ADMIN) == ("admin", "website"), "the team became website operators")
            check(ops.get(LOCAL) == ("owner", "local"), "a local owner is not changed by the team")

            print("a dashboard that lists in-game commands")
            Issuer.strict = False
            agent = Agent(cfg, db, native)
            agent.poll()
            caps = set(Issuer.heartbeats[-1][1]["capabilities"])
            check(Issuer.heartbeats[-1][0] == 200 and {"kick", "ban", "unban", "ingame.kick", "ingame.ban", "ingame.time",
                                                        "ingame.resource-restart", "ingame.players"} <= caps,
                  "heartbeat capabilities: " + ", ".join(sorted(caps)))

            # Dashboard moderation: a ban through the agent ends in the server's ban list.
            acks = []
            agent.ack = lambda aid, state: acks.append((aid, state))
            agent.action(fixture("ban", BANNED, 60), Issuer.heartbeats[-1][1]["capabilities"])
            check(acks[-1][1] == "completed" and "sixm:" + BANNED in native.command("ban list")["message"], "a dashboard ban is in the ban list")

            # The website moderator joins and uses the in-game commands of the role.
            token = root / "credential"
            run(exe("sixm-auth-dev"), "sign", keys, "--iss", issuer, "--aud", "pin:" + listen["pin"], "--sub", MOD, "--name", "WebMod", "--out", token)
            say = lambda i, t: 'ui {"id":%d,"method":"online.chat.send","params":{"text":%s}}' % (i, json.dumps(t))
            (root / "mod.commands").write_text("\n".join(["pause 2500", say(1, "/players"), say(2, "/time 12"), say(3, "/bans"),
                                                          say(4, "/unban " + BANNED), say(5, "/ban " + BANNED2 + " 10 in-game ban"), "pause 4000"]) + "\n")
            client = subprocess.Popen([exe("sixm-client"), "--host", "127.0.0.1", "--port", str(listen["port"]), "--duration-ms", "9000",
                                       "--login-file", token, "--tls-pin", listen["pin"], "--commands-file", root / "mod.commands"],
                                      stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True)
            roster = []
            for _ in range(60):
                roster = native.snapshot().get("players", [])
                if roster:
                    break
                time.sleep(.2)
            check(any(p["playerId"] == MOD and p.get("group") == "moderator" for p in roster), "the roster reports the operator's role as its group")
            output = client.communicate(timeout=20)[0]
            results = [json.loads(json.loads(l)["text"]) for l in output.splitlines() if l.startswith('{"event":"result"')]
            check(len(results) == 5, f"the moderator's five commands were answered ({len(results)})")
            if len(results) == 5:
                check(results[0]["ok"] and "WebMod" in results[0]["result"]["result"] and "moderator" in results[0]["result"]["result"],
                      "/players: the website moderator has view")
                check(not results[1]["ok"] and "configure permission" in results[1]["message"], "/time: a moderator has no configure")
                check(results[2]["ok"] and "sixm:" + BANNED in results[2]["result"]["result"], "/bans shows the dashboard's ban")
                check(results[3]["ok"] and "sixm:" + BANNED not in native.command("ban list")["message"], "/unban in game lifts the dashboard's ban")
                check(results[4]["ok"] and "sixm:" + BANNED2 in native.command("ban list")["message"], "/ban in game is in the server's ban list")
            agent.action(fixture("unban", BANNED2), Issuer.heartbeats[-1][1]["capabilities"])
            check(acks[-1][1] == "completed" and "sixm:" + BANNED2 not in native.command("ban list")["message"],
                  "and the dashboard lifts the in-game ban: one ban list")
            audit = (data / "logs" / "audit.log").read_text(errors="replace")
            check('"actor":"sixm:' + MOD + '"' in audit and "command ban add" in audit and "api:dashboard" in audit,
                  "the audit log names the website moderator and the dashboard key")

            print("team changes")
            Issuer.team = [{"playerId": MOD, "role": "developer"}]
            agent.poll()
            ops = operators()
            check(ops.get(MOD) == ("developer", "website") and ADMIN not in ops and ops.get(LOCAL) == ("owner", "local"),
                  "a role change and a removal follow; the local owner stays")
            Issuer.team = None
            agent.poll()
            check(operators().get(MOD) == ("developer", "website"), "a heartbeat without a team changes nothing")
            Issuer.team = [{"playerId": MOD, "role": "god"}]
            agent.poll()
            check(operators().get(MOD) == ("developer", "website"), "an invalid team is ignored")
            Issuer.team = []
            agent.poll()
            ops = operators()
            check(MOD not in ops and ops.get(LOCAL) == ("owner", "local"), "an empty team removes every website operator, and only those")
            file = (data / "operators.toml").read_text()
            check(LOCAL in file and MOD not in file, "operators.toml follows")
        finally:
            server.terminate()
            server.wait(timeout=10)
            stand_in.shutdown()


if __name__ == "__main__":
    build = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory(prefix="sixm-operators-") as directory:
        main(build, Path(directory))
    print("HOST OPERATORS PASSED" if not failures else f"HOST OPERATORS FAILED ({failures})")
    sys.exit(1 if failures else 0)
