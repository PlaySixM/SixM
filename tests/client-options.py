#!/usr/bin/env python3
"""msix.players.set_client_options on a real server: one player's [client.world] options reach only as documented, an
unknown name is refused, and nil gives the server's own options back.

  python tests/client-options.py <sixm-server> <sixm-client>
"""
import json
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

server, client = Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve()
repo = Path(__file__).resolve().parents[1]
root = Path(tempfile.mkdtemp(prefix="sixm-client-options-"))
shutil.copytree(repo / "server/data/resources", root / "resources")
for name in ["runtime-capabilities.json", "server.toml"]:
    shutil.copy(repo / "server/data" / name, root / name)
(root / "gameplay.toml").write_text('''[gameplay]
server_id = "client-options"
database = "state/gameplay.db"
authentication = "synthetic"
appearance_file = "runtime-capabilities.json"
[player_commands]
allowed = ["duty"]
[client.world]
wanted_level = true
police_dispatch = false
[client.command_keys]
X = "duty"
[grants]
"probe.duty" = ["commands.register", "sixm.players.client"]
''')
probe = root / "resources/probe.duty"
probe.mkdir()
(probe / "resource.toml").write_text('''[resource]
id = "probe.duty"
name = "Duty"
version = "1.0.0"
scripts = ["main.lua"]
permissions = ["commands.register", "sixm.players.client"]
''')
(probe / "main.lua").write_text('''msix.commands.register("duty", "duty <session>", function(args)
  local s, set = args[1], msix.players.set_client_options
  set(s, {world = {wanted_level = false}})
  set(s, {world = {ambient_peds = false, police_dispatch = true}})
  set(s, nil)
  set(s, {command_keys = {K = "cuff"}})
  set(s, nil)
  local bad = 0
  for _, k in ipairs({{F = "duty"}, {F6 = "duty"}, {X = "/duty"}, {X = ""}, {X = 5}}) do
    if not pcall(set, s, {command_keys = k}) then bad = bad + 1 end
  end
  if bad ~= 5 then return "refused false" end
  local ok, why = pcall(set, s, {world = {gravity = false}})
  local ok2 = pcall(set, s, {hud = {hide = {}}})
  local ok3 = pcall(set, "nobody", {world = {wanted_level = false}})
  return "refused " .. tostring(not ok and not ok2 and not ok3) .. " " .. tostring(why)
end)
''')
log = open(root / "log.txt", "w+", encoding="utf-8")
p = subprocess.Popen([str(server), "--data", str(root), "--bind", "127.0.0.1", "--port", "0", "--diagnostics-ms", "0", "--console", "1"],
                     cwd=root, stdin=subprocess.PIPE, stdout=log, stderr=subprocess.STDOUT)
failures = 0


def check(ok, what):
    global failures
    print(("[ ok ] " if ok else "[FAIL] ") + what, flush=True)
    failures += 0 if ok else 1


try:
    port, end = None, time.time() + 60
    while not port and time.time() < end:
        for line in (root / "log.txt").read_text(encoding="utf-8", errors="replace").splitlines():
            if '"event":"listen"' in line:
                port = json.loads(line)["port"]
        time.sleep(0.1)
    (root / "player.cmd").write_text("pause 1500\nduty\n")
    out = subprocess.run([str(client), "--port", str(port), "--login", "synthetic:alice", "--commands-file", str(root / "player.cmd"),
                          "--duration-ms", "5000"], capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=60).stdout
    texts = [r.get("text", "") for r in map(json.loads, (l for l in out.splitlines() if l.startswith("{")))]
    told = [json.loads(t) for t in texts if '"client.options"' in t]
    check(all(t["script"] is False for t in told) and [t["data"] for t in told] == [
        {"world": {"wanted_level": False}},
        {"world": {"wanted_level": True, "ambient_peds": False, "police_dispatch": True}},
        {"world": {"ambient_peds": True, "police_dispatch": False}},
        {"world": {}, "command_keys": {"K": "cuff"}},
        {"world": {}, "command_keys": {"X": "duty"}}], f"the game hears each change, and the server's own values at the end: {told}")
    profile = [json.loads(t) for t in texts if '"ui.profile"' in t]
    check(profile and profile[-1]["data"]["options"]["command_keys"] == {"X": "duty"}, f"the server's keys come with its options: {profile}")
    check(any("refused true" in t and "gravity" in t for t in texts), f"unknown names, other sections and unknown sessions are refused: {[t for t in texts if 'refused' in t]}")
finally:
    p.kill()
    p.wait()
    log.close()
    if failures:
        print((root / "log.txt").read_text(encoding="utf-8", errors="replace")[-3000:])
    shutil.rmtree(root, ignore_errors=True)
print("client options:", "passed" if not failures else f"{failures} FAILED")
sys.exit(1 if failures else 0)
