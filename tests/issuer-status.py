"""Account admission through the real dedicated server and a local TLS issuer."""
import http.server
import json
import os
from pathlib import Path
import shutil
import ssl
import subprocess
import sys
import tempfile
import threading
import time


def run(*args, **kwargs):
    return subprocess.run(args, check=True, capture_output=True, text=True, timeout=20, **kwargs)


def test(root, build):
    keys = root / "keys"
    run(build / "sixm-auth-dev", "keygen", keys, "--kid", "rc")
    run("openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1",
        "-subj", "/CN=localhost", "-addext", "subjectAltName=IP:127.0.0.1",
        "-keyout", root / "key", "-out", root / "cert")
    issued = {}
    requests = []

    class Issuer(http.server.BaseHTTPRequestHandler):
        def log_message(self, *args):
            pass

        def do_POST(self):
            body = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
            requests.append(self.path)
            accepted = issued.get(body["token"])
            active = accepted is not None and accepted == body["audience"]
            self.send_response(200 if self.path == "/v1/join-token/status" else 404)
            self.end_headers()
            self.wfile.write(json.dumps({"active": active}).encode())

    with http.server.ThreadingHTTPServer(("127.0.0.1", 0), Issuer) as issuer:
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.load_cert_chain(root / "cert", root / "key")
        issuer.socket = context.wrap_socket(issuer.socket, server_side=True)
        thread = threading.Thread(target=issuer.serve_forever, daemon=True)
        thread.start()
        origin = f"https://127.0.0.1:{issuer.server_port}"
        data = root / "data"
        shutil.copytree(build / "data", data, ignore=shutil.ignore_patterns("state"))
        config = data / "gameplay.toml"
        lines = config.read_text().splitlines()
        replacements = {"server_id": '"rc-admission"', "authentication": '"sixm"', "issuer": json.dumps(origin),
                        "jwks_file": json.dumps(str(keys / "jwks.json"))}
        for index, line in enumerate(lines):
            key = line.partition("=")[0].strip()
            if key in replacements:
                lines[index] = key + " = " + replacements.pop(key)
        assert not replacements
        config.write_text("\n".join(lines) + "\n")
        with (root / "server.log").open("w") as log:
            server = subprocess.Popen([build / "sixm-server", "--data", data, "--port", "0",
                "--tls", "required", "--require-account-status", "1"], stdout=log, stderr=log,
                env={**os.environ, "SSL_CERT_FILE": str(root / "cert")})
            try:
                for _ in range(120):
                    events = [json.loads(row) for row in (root / "server.log").read_text().splitlines()
                              if row.startswith("{") and row.endswith("}")]
                    listen = next((e for e in events if e["event"] == "listen"), None)
                    checked = next((e for e in events if e["event"] == "account_check"), None)
                    if listen and checked:  # 0.2.43: the account check is tried once at startup
                        break
                    if server.poll() is not None:
                        raise RuntimeError((root / "server.log").read_text())
                    time.sleep(.05)
                assert listen and checked["ok"] is True and "answered in" in checked["detail"], checked
                pin = listen["pin"]
                for accepted in (False, True):
                    token_file = root / "credential"
                    run(build / "sixm-auth-dev", "sign", keys, "--iss", origin, "--aud", "pin:" + pin,
                        "--sub", "sxm_e2eplayer1", "--name", "PlayerOne", "--out", token_file)
                    if accepted:
                        issued[token_file.read_text().strip().removeprefix("sixm:")] = "pin:" + pin
                    result = run(build / "sixm-client", "--port", str(listen["port"]), "--tls-pin", pin,
                                 "--login-file", token_file, "--duration-ms", "800")
                    login = next(e for e in map(json.loads, result.stdout.splitlines()) if e["event"] == "login")
                    assert login["ok"] is accepted, login
                    if not accepted:
                        assert "no longer active" in login["text"] and login["text"].startswith("not_accepted"), login
                # The startup check and one check per login; the refusal is logged with its stage, and an account the
                # service answered for never marks the check as failing.
                assert requests == ["/v1/join-token/status"] * 3
                events = [json.loads(row) for row in (root / "server.log").read_text().splitlines()
                          if row.startswith("{") and row.endswith("}")]
                refused = [e for e in events if e["event"] == "login_refused"]
                assert len(refused) == 1 and refused[0]["stage"] == "account_status" and refused[0]["reason"] == "not_accepted", refused
                status = json.loads((data / "state" / "account-status.json").read_text())
                assert status["state"] == "ok" and status["refused_logins"] == 0, status
            finally:
                server.terminate()
                server.wait(timeout=15)
                issuer.shutdown()
                thread.join()
            assert server.returncode == 0, server.returncode


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="sixm-auth-status-") as tmp:
        test(Path(tmp), Path(sys.argv[1]).resolve())
    print("Active credential admitted, inactive credential refused over verified TLS; shutdown clean.")
