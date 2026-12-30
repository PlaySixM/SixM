#!/usr/bin/env python3
"""The F8 menu's policy on a real server (gameplay.toml [menu], server/menu_policy.hpp), headless:

  the player's game is told its policy ("player.menu"); the server refuses the menu's actions a blocked feature covers
  (online.freeroam.spawn, online.players.teleport) and the typed commands behind them (spawncar), whoever sends them;
  a resource hears each refusal and each blocked press the menu reports (sixm.menu.blocked); a resource changes the
  policy at runtime (msix.menu.set_policy: the player becomes an admin) and the game is told at once; [economy]
  game_wallet sends "player.wallet" and takes "wallet-observed" for msix.players.game_wallet; a bad [menu] stops the
  server with the reason.

  python tests/menu-policy.py <sixm-server> <sixm-client>
"""
import json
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

GAMEPLAY = '''[gameplay]
server_id = "sixm-menu-policy-test"
database = "state/gameplay.db"
resources = "resources"
authentication = "synthetic"
appearance_file = "runtime-capabilities.json"

[player_commands]
allowed = ["spawncar", "menu-grant", "wallet-read", "character-create", "character-select"]

[grants]
"test.menu" = ["sixm.menu.read", "sixm.menu.manage", "sixm.players.wallet", "commands.register"]
"gameplay.characters" = ["sessions.read", "sessions.manage", "characters.manage", "characters.data", "commands.register"]

[menu]
mode = "everyone"

[menu.features]
vehicle_spawn = false
teleport = ["admin"]
noclip = false

[economy]
game_wallet = "mirror"
game_wallet_cap = 15000
'''
RESOURCE_TOML = '''[resource]
id = "test.menu"
name = "menu policy test"
version = "1.0.0"
scripts = ["main.lua"]
permissions = ["sixm.menu.read", "sixm.menu.manage", "sixm.players.wallet", "commands.register"]
'''
MAIN_LUA = '''
msix.on("sixm.menu.blocked", function(e)
  msix.log.info("BLOCKED " .. e.feature .. " " .. e.source .. " " .. tostring(e.method) .. " " .. tostring(e.session))
end)
msix.commands.register("menu-grant", "menu-grant <session>", function(args)
  local before = msix.menu.get_policy(args[1])
  local p = msix.menu.set_policy(args[1], {roles = {"admin"}})
  return "teleport " .. tostring(before.features.teleport) .. "->" .. tostring(p.features.teleport) .. " roles " .. table.concat(p.roles, ",")
end)
msix.commands.register("wallet-read", "wallet-read <session>", function(args)
  local w = msix.players.game_wallet(args[1])
  if not w then return "none" end
  return "cash " .. tostring(w.cash) .. " bank " .. tostring(w.bank) .. " mirror " .. w.mirror .. " cap " .. w.cap
end)
'''


def check(ok, what):
    global failures
    print(("[ ok ] " if ok else "[FAIL] ") + what, flush=True)
    failures += 0 if ok else 1


def world(gameplay):
    root = Path(tempfile.mkdtemp(prefix="sixm-menu-policy-"))
    (root / "resources" / "test.menu").mkdir(parents=True)
    (root / "resources" / "test.menu" / "resource.toml").write_text(RESOURCE_TOML)
    (root / "resources" / "test.menu" / "main.lua").write_text(MAIN_LUA)
    shutil.copytree(repo / "server" / "data" / "resources" / "gameplay.characters", root / "resources" / "gameplay.characters")
    for name in ["runtime-capabilities.json", "server.toml"]:
        shutil.copy(repo / "server" / "data" / name, root / name)
    (root / "gameplay.toml").write_text(gameplay)
    return root


def ui(i, method, params=None):
    return "ui " + json.dumps({"id": i, "method": method, "params": params or {}})


def run(root, player, seconds=12, console=()):
    """console: (seconds after start, line) for the server's console, e.g. an operator change while the player plays."""
    port = 30900 + (int(time.time() * 1000) % 90)
    p = subprocess.Popen([str(server), "--data", str(root), "--port", str(port), "--run-ms", str(seconds * 1000), "--diagnostics-ms", "0",
                          "--console", "1"], cwd=root, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                         encoding="utf-8", errors="replace")

    def type_lines():
        for at, line in console:
            time.sleep(max(0, at - (time.time() - started)))
            try:
                p.stdin.write(line + "\n")
                p.stdin.flush()
            except OSError:
                return
    started = time.time()
    threading.Thread(target=type_lines, daemon=True).start()
    time.sleep(2.5)
    player_rows = []
    if p.poll() is None:
        (root / "player.cmd").write_text("\n".join(["pause 2000", *player]) + "\n")
        out = subprocess.run([str(client), "--port", str(port), "--login", "synthetic:alice", "--commands-file", str(root / "player.cmd"),
                              "--duration-ms", str((seconds - 4) * 1000)], capture_output=True, text=True, encoding="utf-8",
                             errors="replace", timeout=seconds + 30)
        player_rows = [json.loads(l) for l in out.stdout.splitlines() if l.startswith("{")]
    try:
        out, _ = p.communicate(timeout=seconds + 30)
    except subprocess.TimeoutExpired:
        p.kill()
        out, _ = p.communicate()
    return out, player_rows, p.returncode


def notices(rows, name):
    out = []
    for r in rows:
        if r.get("event") == "notice" and f'"{name}"' in r.get("text", ""):
            try:
                out.append(json.loads(r["text"]))
            except json.JSONDecodeError:
                pass
    return out


def results(rows):
    return [r for r in rows if r.get("event") == "result"]


root = world(GAMEPLAY)
out, player, code = run(root, [
    "character-create Alice",
    "character-select Alice",
    "pause 500",
    ui(1, "online.freeroam.spawn", {"model": "adder"}),
    ui(5, "online.freeroam.flight"),
    "pause 300",
    ui(2, "online.players.teleport", {"player": "1"}),
    "pause 300",
    ui(3, "sixm.menu.blocked", {"feature": "noclip"}),
    "pause 300",
    "spawncar adder",
    "pause 300",
    "menu-grant",
    "pause 1500",
    ui(4, "online.players.teleport", {"player": "1"}),
    "pause 300",
    "wallet-observed 14200 51000 on",
    "pause 600",
    "wallet-read",
], seconds=14)
policies = notices(player, "player.menu")
check(len(policies) >= 1 and policies[0]["data"]["enabled"] is True and policies[0]["data"]["features"]["vehicle_spawn"] is False
      and policies[0]["data"]["features"]["teleport"] is False and policies[0]["data"]["features"]["weapons"] is True,
      f"the game is told its policy at join: {policies[0]['data'] if policies else None}")
check(all(not n["script"] for n in policies), "player.menu is the server's own event (script false)")
res = results(player)
texts = [r.get("text", "") for r in res]
spawn = next((json.loads(t) for t in texts if t.startswith("{") and json.loads(t).get("id") == 1), None)
flight = next((json.loads(t) for t in texts if t.startswith("{") and json.loads(t).get("id") == 5), None)
check(flight and not flight["ok"] and flight["code"] == "menu_disabled", "flight blocked on a restricted server")
check(spawn and spawn["ok"] is False and spawn["code"] == "menu_disabled" and "Disabled on this server" in spawn["message"],
      f"the server refuses a blocked MenuAction (online.freeroam.spawn): {spawn}")
tp = [json.loads(t) for t in texts if t.startswith("{") and json.loads(t).get("id") in (2, 4)]
check(len(tp) == 2 and tp[0]["code"] == "menu_disabled" and tp[1].get("code") != "menu_disabled",
      f"teleport: refused without the admin role, past the policy once a resource made the player an admin: {[t.get('code') for t in tp]}")
check(any("menu_disabled" in t for t in texts if not t.startswith("{")), f"the typed command behind it (spawncar) is refused too")
check(any(t.startswith("teleport false->true roles admin") for t in texts), f"msix.menu.set_policy at runtime: {[t for t in texts if 'teleport' in t]}")
check(len(policies) >= 2 and policies[-1]["data"]["features"]["teleport"] is True and policies[-1]["data"]["features"]["vehicle_spawn"] is False,
      "the change reaches the player's game at once (a second player.menu)")
check("BLOCKED vehicle_spawn server online.freeroam.spawn" in out, "a resource hears the server's refusal (sixm.menu.blocked, source server)")
check("BLOCKED noclip menu" in out, "and the menu's report of a blocked press (source menu)")
check("BLOCKED teleport server online.players.teleport" in out, "teleport refusal reported")
wallet = notices(player, "player.wallet")
check(wallet and wallet[0]["data"] == {"mode": "mirror", "cap": 15000, "bank": False}, f"[economy] game_wallet: player.wallet {wallet[0]['data'] if wallet else None}")
check(any(t == "cash 14200 bank 51000 mirror on cap 15000" for t in texts), f"msix.players.game_wallet reads the last report: {[t for t in texts if t.startswith('cash') or t == 'none']}")

# mode = "roles": no menu without the role; the operator role given while playing opens it (admin is listed; an owner
# would be one too).
root = world(GAMEPLAY.replace('mode = "everyone"', 'mode = "roles"\nroles = ["admin"]'))
out, player, code = run(root, ["pause 6000"], seconds=12, console=[(7.5, "operator set synthetic:alice admin")])
policies = notices(player, "player.menu")
check(len(policies) >= 2 and policies[0]["data"]["enabled"] is False and all(v is False for v in policies[0]["data"]["features"].values()),
      f"roles: a player without the role gets no menu ({policies[0]['data'] if policies else None})")
check(len(policies) >= 2 and policies[-1]["data"]["enabled"] is True and policies[-1]["data"]["features"]["teleport"] is True,
      f"roles: made an admin on the console while playing, the menu opens within a second ({[p['data']['enabled'] for p in policies]})")

# A server with a bad [menu] does not start, and says why.
root = world(GAMEPLAY.replace('teleport = ["admin"]', 'teleport = "admins only"'))
out, _, code = run(root, [], seconds=4)
check(code != 0 and "features.teleport" in out, f"a bad [menu] stops the server: {out.strip()[-160:]}")
root = world(GAMEPLAY.replace('game_wallet = "mirror"', 'game_bank = "mirror"'))
out, _, code = run(root, [], seconds=4)
check(code != 0 and "BuckMe cannot be mirrored" in out, f"game_bank = \"mirror\" is refused with the reason: {out.strip()[-200:]}")
print("menu-policy: " + ("all checks passed" if failures == 0 else f"{failures} failed"))
sys.exit(1 if failures else 0)
