"""0.2.43: a server whose account check gets no answer (a community VPS that cannot reach the account service).

0.2.42 refused every login with "unavailable: account status could not be confirmed" and logged nothing: the operator
saw "admit", "join" and "movement_refused: no active character", the player "The server refused the account login".
Real server and client, a development join token, and an issuer address nothing listens on:

  - the startup check logs account_check ok=false and writes state/account-status.json (the doctor reads it);
  - online_status_unavailable = "refuse": the login is refused, logged as login_refused (stage account_status, with
    why), and the player's text says it is the server's problem, not the account;
  - the community default ("admit"): the login is admitted on its verified join token and logged as login_unchecked,
    and the character is active;
  - an official realm cannot admit unchecked logins.

  python tests/account-check.py <directory with sixm-server, sixm-client, sixm-auth-dev and data/>
"""
import json
import os
from pathlib import Path
import shutil
import socket
import subprocess
import sys
import tempfile
import time

EXE = ".exe" if os.name == "nt" else ""


def run(*args):
    return subprocess.run([str(a) for a in args], check=True, capture_output=True, text=True, timeout=30)


def closed_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()  # nothing listens here: connections are refused at once
    return port


def events(log):
    out = []
    for row in log.read_text(errors="replace").splitlines():
        if row.startswith("{") and row.endswith("}"):
            try:
                out.append(json.loads(row))
            except ValueError:
                pass
    return out


def configure(data, issuer, keys, unavailable=None, realm=None):
    config = data / "gameplay.toml"
    lines = config.read_text().splitlines()
    replacements = {"server_id": '"account-check"', "authentication": '"sixm"', "issuer": json.dumps(issuer),
                    "jwks_file": json.dumps((keys / "jwks.json").as_posix())}
    for index, line in enumerate(lines):
        key = line.partition("=")[0].strip()
        if key in replacements:
            lines[index] = key + " = " + replacements.pop(key)
            if key == "issuer" and unavailable:
                lines[index] += "\nonline_status_unavailable = " + json.dumps(unavailable)
    assert not replacements, replacements
    if realm:
        lines += ["", "[online]", "realm = " + json.dumps(realm)]
    config.write_text("\n".join(lines) + "\n")


def start(build, data, log_path):
    log = log_path.open("w")
    server = subprocess.Popen([str(build / ("sixm-server" + EXE)), "--data", str(data), "--port", "0", "--tls", "required",
                               "--require-account-status", "1"], stdout=log, stderr=subprocess.STDOUT)
    for _ in range(300):
        found = events(log_path)
        listen = next((e for e in found if e["event"] == "listen"), None)
        checked = next((e for e in found if e["event"] == "account_check"), None)
        if listen and checked:
            return server, listen, checked
        if server.poll() is not None:
            raise RuntimeError(log_path.read_text())
        time.sleep(.05)
    raise RuntimeError("no listen/account_check event:\n" + log_path.read_text())


def stop(server):
    server.terminate()
    try:
        server.wait(timeout=15)
    except subprocess.TimeoutExpired:
        server.kill()


def login(build, keys, issuer, listen, root):
    token = root / "credential"
    run(build / ("sixm-auth-dev" + EXE), "sign", keys, "--iss", issuer, "--aud", "pin:" + listen["pin"],
        "--sub", "sxm_checkplayer1", "--name", "CheckOne", "--out", token)
    result = subprocess.run([str(build / ("sixm-client" + EXE)), "--port", str(listen["port"]), "--tls-pin", listen["pin"],
                             "--login-file", str(token), "--duration-ms", "800"], capture_output=True, text=True, timeout=60)
    found = [json.loads(r) for r in result.stdout.splitlines() if r.startswith('{"event":"login"')]
    assert found, result.stdout + result.stderr
    return found[0]


def test(root, build):
    keys = root / "keys"
    run(build / ("sixm-auth-dev" + EXE), "keygen", keys, "--kid", "ac")
    issuer = f"https://127.0.0.1:{closed_port()}"

    # ---- refuse: the 0.2.42 behaviour, now logged and explained ------------------------------------------------
    data = root / "refuse"
    shutil.copytree(build / "data", data, ignore=shutil.ignore_patterns("state"))
    configure(data, issuer, keys, unavailable="refuse")
    server, listen, checked = start(build, data, root / "refuse.log")
    try:
        assert checked["ok"] is False and "no answer from the account service" in checked["detail"], checked
        assert "every SixM login is refused" in checked["detail"], checked
        status = json.loads((data / "state" / "account-status.json").read_text())
        assert status["state"] == "failing" and status["issuer"] == issuer and status["unavailable"] == "refuse", status
        answer = login(build, keys, issuer, listen, root)
        assert answer["ok"] is False, answer
        assert answer["text"].startswith("unavailable: this server could not check your SixM account"), answer
        assert "not with your account" in answer["text"], answer
        # The client words it for the player (client/login_refusal.hpp, SIXM-AUTH-1006), the join script shows it.
        assert "could not check your SixM account" in answer["message"] and "Your account is fine" in answer["message"], answer
        found = events(root / "refuse.log")
        refused = [e for e in found if e["event"] == "login_refused"]
        assert len(refused) == 1 and refused[0]["stage"] == "account_status" and refused[0]["reason"] == "unavailable", refused
        assert "no answer from the account service " + issuer in refused[0]["detail"], refused
        assert not any(e["event"] == "login" for e in found), "a refused login must not reach the account system"
        status = json.loads((data / "state" / "account-status.json").read_text())
        assert status["state"] == "failing" and status["refused_logins"] == 1 and status["unchecked_logins"] == 0, status
    finally:
        stop(server)
    # The hosting doctor reports it (0.2.42's said "Nothing to fix"). It also asks sixm.win for the newest version and the
    # account service's discovery document; their results do not matter here.
    kit = Path(__file__).resolve().parents[1] / "deploy" / "hosting" / "artifact"
    doctor = (["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(kit / "doctor.ps1"), "-Data", str(data)]
              if os.name == "nt" else ["bash", str(kit / "doctor.sh"), "--data", str(data)])
    said = subprocess.run(doctor, capture_output=True, text=True, timeout=120, env={**os.environ, "SIXM_DOWNLOADS": "http://127.0.0.1:9"})
    out = said.stdout + said.stderr
    assert said.returncode == 1, out
    assert "[FAIL] This " in out and "cannot make the account check (" + issuer + "/v1/join-token/status" in out, out
    assert "the server refuses every SixM login" in out, out
    assert "[FAIL] The running server's account check fails" in out and "It refused 1 SixM login(s)" in out, out

    # ---- the community default: admitted on the verified join token ---------------------------------------------
    data = root / "admit"
    shutil.copytree(build / "data", data, ignore=shutil.ignore_patterns("state"))
    configure(data, issuer, keys)
    server, listen, checked = start(build, data, root / "admit.log")
    try:
        assert checked["ok"] is False and "admitted on their verified join token" in checked["detail"], checked
        answer = login(build, keys, issuer, listen, root)
        assert answer["ok"] is True and "playing CheckOne" in answer["text"], answer
        found = events(root / "admit.log")
        assert any(e["event"] == "login_unchecked" for e in found), found
        logged = [e for e in found if e["event"] == "login"]
        assert len(logged) == 1 and logged[0]["character"] == "CheckOne", logged
        assert not any(e["event"] == "login_refused" for e in found)
        status = json.loads((data / "state" / "account-status.json").read_text())
        assert status["state"] == "failing" and status["unchecked_logins"] == 1 and status["unavailable"] == "admit", status
        # A forged token is still refused: the account check never replaces the token's own verification.
        forged = root / "forged"
        run(build / ("sixm-auth-dev" + EXE), "keygen", forged, "--kid", "ac")
        token = root / "forged-credential"
        run(build / ("sixm-auth-dev" + EXE), "sign", forged, "--iss", issuer, "--aud", "pin:" + listen["pin"],
            "--sub", "sxm_checkplayer2", "--name", "Forger", "--out", token)
        result = subprocess.run([str(build / ("sixm-client" + EXE)), "--port", str(listen["port"]), "--tls-pin", listen["pin"],
                                 "--login-file", str(token), "--duration-ms", "800"], capture_output=True, text=True, timeout=60)
        refused = [json.loads(r) for r in result.stdout.splitlines() if r.startswith('{"event":"login"')]
        assert refused and refused[0]["ok"] is False and refused[0]["text"].startswith("bad_signature"), result.stdout
        found = events(root / "admit.log")
        assert any(e["event"] == "login_refused" and e["stage"] == "join_token" for e in found), found
    finally:
        stop(server)

    # ---- an official realm refuses to run with "admit" ----------------------------------------------------------
    data = root / "official"
    shutil.copytree(build / "data", data, ignore=shutil.ignore_patterns("state"))
    configure(data, issuer, keys, unavailable="admit", realm="official")
    result = subprocess.run([str(build / ("sixm-server" + EXE)), "--data", str(data), "--port", "0", "--tls", "required",
                             "--require-account-status", "1"], capture_output=True, text=True, timeout=60)
    assert result.returncode != 0 and "official realm refuses logins it cannot check" in result.stdout + result.stderr, result


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="sixm-account-check-") as tmp:
        test(Path(tmp), Path(sys.argv[1]).resolve())
    print("Unreachable account service: logged at startup and per login, refused or admitted as configured, explained to the player.")
