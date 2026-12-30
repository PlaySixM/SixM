"""The account check under load and abuse, with the real server and client and a local TLS account service:

  1. a used token is refused without a request, and an inactive one is asked about once;
  2. a full server (96 players) rejoins within a minute, though only 8 checks run at a time;
  3. one account cannot try without end: it is told how long to wait, others get in meanwhile;
     a player who reconnects while the check runs takes it over;
  4. a busy service (429) is asked again: the player waits a little and gets in;
  5. the standing question: only "ended" removes a player; 404, 500, nonsense and no answer do not.

  python3 tests/login-checks.py <directory with sixm-server, sixm-client, sixm-auth-dev and data/>     (Linux)
"""
import concurrent.futures
import http.server
import json
import os
from pathlib import Path
import re
import shutil
import ssl
import subprocess
import sys
import tempfile
import threading
import time

PLAYERS = 96


def run(*args):
    return subprocess.run([str(a) for a in args], check=True, capture_output=True, text=True, timeout=60)


class Service:
    """The account service: tokens it issued are active until revoked; `busy` answers 429 that many times."""

    def __init__(self, root):
        self.issued, self.asked, self.standing = {}, [], []
        self.busy, self.delay, self.answer = 0, 0.0, None
        self.running = self.most = 0
        self.lock = threading.Lock()
        service = self

        class Handler(http.server.BaseHTTPRequestHandler):
            def log_message(self, *args):
                pass

            def reply(self, status, body):
                self.send_response(status)
                self.end_headers()
                self.wfile.write(body if isinstance(body, bytes) else json.dumps(body).encode())

            def do_POST(self):
                body = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
                if self.path == "/v1/join-token/standing":
                    service.standing.append(len(body["tokens"]))
                    status, answer = service.answer(body["tokens"]) if service.answer else (404, {})
                    return self.reply(status, answer)
                with service.lock:
                    service.asked.append(body["token"])
                    service.running += 1
                    service.most = max(service.most, service.running)
                    busy = service.busy > 0
                    service.busy -= busy
                time.sleep(service.delay)
                with service.lock:
                    service.running -= 1
                if busy:
                    return self.reply(429, b"")
                self.reply(200, {"active": service.issued.get(body["token"]) == body["audience"]})

        class Server(http.server.ThreadingHTTPServer):
            request_queue_size = 128
            daemon_threads = True

            def handle_error(self, *args):
                pass

        self.http = Server(("127.0.0.1", 0), Handler)
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.load_cert_chain(root / "cert", root / "key")
        self.http.socket = context.wrap_socket(self.http.socket, server_side=True)
        threading.Thread(target=self.http.serve_forever, daemon=True).start()
        self.origin = f"https://127.0.0.1:{self.http.server_port}"


def events(path):
    out = []
    for row in path.read_text(errors="replace").splitlines():
        if row.startswith("{") and row.endswith("}"):
            try:
                out.append(json.loads(row))
            except ValueError:
                pass
    return out


class Game:
    def __init__(self, root, build, keys, service, name, *extra):
        self.root, self.build, self.keys, self.service = root, build, keys, service
        self.log = root / (name + ".log")
        data = root / name
        shutil.copytree(build / "data", data, ignore=shutil.ignore_patterns("state"))
        config = data / "gameplay.toml"
        wanted = {"server_id": '"login-checks"', "authentication": '"sixm"', "issuer": json.dumps(service.origin) + '\nonline_status_unavailable = "refuse"',
                  "jwks_file": json.dumps(str(keys / "jwks.json"))}
        lines = config.read_text().splitlines()
        for i, line in enumerate(lines):
            key = line.partition("=")[0].strip()
            if key in wanted:
                lines[i] = key + " = " + wanted.pop(key)
        assert not wanted, wanted
        config.write_text("\n".join(lines) + "\n")
        server = data / "server.toml"
        text, changed = re.subn(r"(?m)^max_players\s*=.*$", "max_players = 128", server.read_text())
        assert changed == 1
        server.write_text(text)
        self.process = subprocess.Popen([str(build / "sixm-server"), "--data", str(data), "--port", "0", "--tls", "required",
                                         "--require-account-status", "1", *extra], stdout=self.log.open("w"), stderr=subprocess.STDOUT,
                                        env={**os.environ, "SSL_CERT_FILE": str(root / "cert")})
        for _ in range(300):
            found = events(self.log)
            listen = next((e for e in found if e["event"] == "listen"), None)
            if listen and any(e["event"] == "account_check" for e in found):
                self.port, self.pin = listen["port"], listen["pin"]
                service.asked.clear()
                return
            if self.process.poll() is not None:
                break
            time.sleep(.05)
        raise RuntimeError(self.log.read_text())

    def token(self, player, active=True):
        path = self.root / f"token-{player}-{time.monotonic_ns()}"
        run(self.build / "sixm-auth-dev", "sign", self.keys, "--iss", self.service.origin, "--aud", "pin:" + self.pin,
            "--sub", "sxm_" + player, "--name", player, "--out", path)
        token = path.read_text().strip()
        if active:
            self.service.issued[token.removeprefix("sixm:")] = "pin:" + self.pin
        return token

    def play(self, token, ms=500):
        """Joins, signs in and stays `ms`: (login event or None, everything the client said)."""
        path = self.root / f"credential-{time.monotonic_ns()}-{threading.get_ident()}"
        path.write_text(token)  # the client deletes the file it reads
        out = subprocess.run([str(self.build / "sixm-client"), "--port", str(self.port), "--tls-pin", self.pin, "--login-file", str(path),
                              "--duration-ms", str(ms), "--timeout-ms", "20000"], capture_output=True, text=True, timeout=120).stdout
        said = [json.loads(r) for r in out.splitlines() if r.startswith("{") and r.endswith("}")]
        return next((e for e in said if e["event"] == "login"), None), said

    def stop(self):
        self.process.terminate()
        self.process.wait(timeout=20)
        assert self.process.returncode == 0, self.process.returncode


def test(root, build):
    keys = root / "keys"
    run(build / "sixm-auth-dev", "keygen", keys, "--kid", "lc")
    run("openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1", "-subj", "/CN=localhost",
        "-addext", "subjectAltName=IP:127.0.0.1", "-keyout", root / "key", "-out", root / "cert")
    service = Service(root)
    game = Game(root, build, keys, service, "one", "--account-recheck-s", "0")
    try:
        # 1. used and inactive tokens
        used = game.token("repeater")
        login, _ = game.play(used)
        assert login["ok"], login
        for _ in range(10):
            login, _ = game.play(used, 100)
            assert not login["ok"] and login["text"].startswith("replayed"), login
        assert len(service.asked) == 1, service.asked
        inactive = game.token("signedout", active=False)
        for _ in range(5):
            login, _ = game.play(inactive, 100)
            assert not login["ok"] and "no longer active" in login["text"], login
        assert len(service.asked) == 2, service.asked
        # The refusals did not use up the player's own allowance.
        assert game.play(game.token("repeater"))[0]["ok"]
        print("used and inactive tokens cost no requests")

        # 2. a full server rejoins; every check takes 1.5 seconds, so they wait in line
        tokens = [game.token(f"player{i:04d}") for i in range(PLAYERS)]
        service.asked.clear()
        service.delay, service.most = 1.5, 0
        began = time.time()
        with concurrent.futures.ThreadPoolExecutor(PLAYERS) as pool:
            joins = []
            for t in tokens:  # all within 12 seconds: more than 8 checks at once can keep up with
                joins.append(pool.submit(game.play, t, 40000))
                time.sleep(.12)
            logins = [f.result()[0] for f in joins]
        failed = [e for e in logins if not e or not e["ok"]]
        assert not failed, (len(failed), failed[:3])
        assert len(service.asked) == PLAYERS and service.most <= 8, (len(service.asked), service.most)
        print(f"{PLAYERS} players signed in ({time.time() - began:.0f} s with 40 s of play), at most {service.most} checks at once")
        service.delay = 0

        # 3. one account without end
        texts = []
        for _ in range(8):
            login, _ = game.play(game.token("endless"), 50)
            if not login["ok"]:
                texts.append(login["text"])
        assert texts and all(t.startswith("rate-limited: too many login attempts") and "Wait " in t and "Your account is fine" in t for t in texts), texts
        assert "Too many login attempts" in login.get("message", "Too many login attempts"), login
        assert game.play(game.token("somebody"))[0]["ok"]
        seconds = int(texts[-1].split("Wait ")[1].split()[0])
        time.sleep(seconds + .5)
        assert game.play(game.token("endless"))[0]["ok"], "after the wait the same player gets in"
        print("one account is slowed down, told how long, and gets in afterwards")

        # The connection breaks while the check runs and the player comes back with the same token: one request, and the
        # newer connection gets the answer.
        service.asked.clear()
        service.delay = 3
        token = game.token("reconnects")
        with concurrent.futures.ThreadPoolExecutor(2) as pool:
            old = pool.submit(game.play, token, 6000)
            time.sleep(1)
            new = pool.submit(game.play, token, 6000)
            (first, _), (second, _) = old.result(), new.result()
        service.delay = 0
        assert second and second["ok"], second
        assert first and not first["ok"] and "newer connection" in first["text"], first
        assert len(service.asked) == 1, len(service.asked)
        print("a player who reconnects during the check takes it over")

        # 4. a busy service
        service.asked.clear()
        service.busy = 2
        login, _ = game.play(game.token("patient"), 9000)
        assert login and login["ok"], login
        assert len(service.asked) == 3, service.asked
        print("a busy service is asked again and the player gets in")
    finally:
        game.stop()

    # 5. standing, asked every second here
    game = Game(root, build, keys, service, "two", "--account-recheck-s", "1")
    try:
        stay, go = game.token("staysingame"), game.token("suspendedone")
        suspended = set()
        good = lambda tokens: (200, {"results": ["ended" if t in suspended else "ok" for t in tokens]})
        odd = [lambda t: (500, {}), lambda t: (200, b"<html>ended</html>"), lambda t: (200, {"results": ["ended"] * (len(t) + 1)}),
               lambda t: (429, b""), lambda t: (200, {"results": ["unknown"] * len(t)}), good]
        service.answer, service.standing = odd[0], []
        with concurrent.futures.ThreadPoolExecutor(2) as pool:
            one, two = pool.submit(game.play, stay, 16000), pool.submit(game.play, go, 16000)
            for answer in odd:
                service.answer = answer
                time.sleep(2)
            assert not any(e["event"] in ("account_ended", "reject") for e in events(game.log)), events(game.log)[-5:]
            assert sum(service.standing) >= 8, service.standing
            suspended.add(go.removeprefix("sixm:"))
            time.sleep(2.5)
            ended = [e for e in events(game.log) if e["event"] == "account_ended"]
            assert len(ended) == 1, ended
            assert one.result()[0]["ok"] and two.result()[0]["ok"]
        rejected = [e for e in events(game.log) if e["event"] == "reject"]
        assert len(rejected) == 1, rejected
        # An account service from before this question: asked once, then left alone.
        service.answer, service.standing = None, []
        game.play(game.token("oldservice"), 4000)
        assert len(service.standing) == 1, service.standing
        assert len([e for e in events(game.log) if e["event"] == "account_ended"]) == 1
        print("standing: only a clear \"ended\" removes a player")
    finally:
        game.stop()


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="sixm-login-checks-") as tmp:
        test(Path(tmp), Path(sys.argv[1]).resolve())
    print("ok")
