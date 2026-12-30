#!/usr/bin/env python3
"""[network] upnp on a real server with a stand-in router on this machine: the calls it gets, a router that keeps mappings
for good only, a port another device has, a shared address, a description that points elsewhere, and the port given back.

  python tests/upnp-server.py <sixm-server>
"""
import json
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import time
from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path

server = Path(sys.argv[1]).resolve()
repo = Path(__file__).resolve().parents[1]
failures = 0
STOP = ".sixm-stop-" + "0" * 32
SERVICE = "urn:schemas-upnp-org:service:WANIPConnection:1"


def check(ok, what):
    global failures
    print(("[ ok ] " if ok else "[FAIL] ") + what, flush=True)
    failures += 0 if ok else 1


class Router(BaseHTTPRequestHandler):
    calls, owner, outside, permanent, control = [], None, "203.0.113.7", False, "/ctl"

    def log_message(self, *_):
        pass

    def answer(self, status, body):
        body = body.encode()
        self.send_response(status)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        self.answer(200, f"<root><device><serviceList><service><serviceType>{SERVICE}</serviceType><controlURL>{Router.control}</controlURL>"
                         "</service></serviceList></device></root>")

    def do_POST(self):
        body = self.rfile.read(int(self.headers["Content-Length"])).decode()
        action = self.headers["SOAPAction"].strip('"').split("#")[1]
        args = dict(re.findall(r"<(New\w+)>([^<]*)</", body))
        Router.calls.append((action, args))
        fault = "<s:Envelope><s:Body><s:Fault><detail><UPnPError><errorCode>{}</errorCode></UPnPError></detail></s:Fault></s:Body></s:Envelope>"
        if action == "GetSpecificPortMappingEntry" and not Router.owner:
            return self.answer(500, fault.format(714))
        if action == "AddPortMapping" and Router.permanent and args["NewLeaseDuration"] != "0":
            return self.answer(500, fault.format(725))
        out = {"GetSpecificPortMappingEntry": f"<NewInternalClient>{Router.owner}</NewInternalClient>",
               "GetExternalIPAddress": f"<NewExternalIPAddress>{Router.outside}</NewExternalIPAddress>"}.get(action, "")
        self.answer(200, f'<s:Envelope><s:Body><u:{action}Response xmlns:u="{SERVICE}">{out}</u:{action}Response></s:Body></s:Envelope>')


httpd = HTTPServer(("127.0.0.1", 0), Router)
threading.Thread(target=httpd.serve_forever, daemon=True).start()


def run(network, args=(), **router):
    Router.calls = []
    for k, v in {"owner": None, "outside": "203.0.113.7", "permanent": False, "control": "/ctl", **router}.items():
        setattr(Router, k, v)
    root = Path(tempfile.mkdtemp(prefix="sixm-upnp-"))
    shutil.copytree(repo / "server/data", root / "data")
    toml = root / "data/gameplay.toml"
    toml.write_text(toml.read_text(encoding="utf-8") + network, encoding="utf-8")
    with open(root / "log.txt", "w", encoding="utf-8") as log:
        p = subprocess.Popen([str(server), "--data", str(root / "data"), "--bind", "127.0.0.1", "--port", "0", "--diagnostics-ms", "0", "--stop-file",
                              STOP, *args], cwd=root, stdin=subprocess.DEVNULL, stdout=log, stderr=subprocess.STDOUT)
        try:
            read = lambda: (root / "log.txt").read_text(encoding="utf-8", errors="replace")
            end = time.time() + 40
            while time.time() < end and '"event":"upnp"' not in read() and p.poll() is None and not (network == "" and '"event":"listen"' in read()):
                time.sleep(0.1)
            time.sleep(1)
            (root / "data" / STOP).write_text("")
            start = time.time()
            try:
                p.wait(20)
            except subprocess.TimeoutExpired:
                check(False, "the server stops")
            took = time.time() - start
        finally:
            p.kill()
            p.wait()
    text = read()
    shutil.rmtree(root, ignore_errors=True)
    rows = [json.loads(l) for l in text.splitlines() if l.startswith("{")]
    port = next((r["port"] for r in rows if r.get("event") == "listen"), None)
    return [r for r in rows if r.get("event") == "upnp"], port, text, took


ON = f'\n[network]\nupnp = true\nupnp_router = "http://127.0.0.1:{httpd.server_port}/rootDesc.xml"\n'
said, port, _, took = run(ON)
add = [a for n, a in Router.calls if n == "AddPortMapping"]
check([r["state"] for r in said] == ["open", "closed"], f"the port is opened and given back: {said}")
check(len(add) == 1 and add[0] == {"NewRemoteHost": "", "NewExternalPort": str(port), "NewProtocol": "TCP", "NewInternalPort": str(port),
                                   "NewInternalClient": "127.0.0.1", "NewEnabled": "1", "NewPortMappingDescription": "SixM server", "NewLeaseDuration": "3600"},
      f"what the router is asked: {add}")
check(Router.calls[-1][0] == "DeletePortMapping" and Router.calls[-1][1]["NewExternalPort"] == str(port), "and the last call takes that port back")
said, *_ = run(ON, permanent=True)
check([a["NewLeaseDuration"] for n, a in Router.calls if n == "AddPortMapping"] == ["3600", "0"] and said[0]["state"] == "open", "a router that keeps mappings for good")
said, *_ = run(ON, owner="192.168.1.50")
check([r["state"] for r in said] == ["failed"] and "another device" in said[0]["text"] and [n for n, _ in Router.calls] == ["GetSpecificPortMappingEntry"],
      f"another device's port is left alone: {said}")
said, *_ = run(ON, outside="100.70.1.2")
check("provider shares" in said[0]["text"], "a shared address is said")
said, *_ = run(ON, control="http://10.0.0.9/ctl")
check(not Router.calls and said[0]["state"] == "failed" and "another machine" in said[0]["text"], f"a description that points elsewhere: {said}")
said, *_ = run("")
check(not said and not Router.calls, "off without the setting")
said, *_ = run("", ["--upnp", "1"])
check(said and "this machine only" in said[0]["text"], f"--upnp 1 on a server that listens on this machine only: {said}")
_, _, text, _ = run("\n[network]\nport = 5\n")
check("[network] port does nothing here" in text and '"listen"' in text, "a setting it does not know is named, and the server starts")
_, _, text, _ = run("\n[network]\nupnp = 5\n")
check("[network] has upnp" in text and '"listen"' not in text, "a wrong value is refused")
print("upnp server:", "passed" if not failures else f"{failures} FAILED")
sys.exit(1 if failures else 0)
