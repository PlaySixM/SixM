#!/usr/bin/env python3
"""Server modes (server/modes.hpp, docs/developers/SERVER_MODES.md) on a real server, headless:

  roleplay from one line in gameplay.toml (its resources start, the others stay installed and
  stopped, the player gets the mode and its client options, /money, /me, plain chat, /jobs);
  freeroam from SIXM_MODE; online from --server-mode (which wins); a custom mode in modes/ that extends
  roleplay; [resources] start without a mode; a full gameplay.toml that hides the mode's settings
  (reported); refusals: an unknown mode, a bad [client] option, a circle of extends.

  python tests/server-modes.py <sixm-server> <sixm-client>
"""
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
import tomllib
from pathlib import Path

server = Path(sys.argv[1]).resolve()
client = Path(sys.argv[2]).resolve()
repo = Path(__file__).resolve().parents[1]
failures = 0
MINIMAL = '[gameplay]\nserver_id = "sixm-mode-test"\ndatabase = "state/gameplay.db"\nauthentication = "synthetic"\n'
ROLEPLAY = ["gameplay.apartments", "gameplay.characters", "gameplay.lifecycle", "gameplay.shops", "online.chat",
            "roleplay.chat", "roleplay.core", "roleplay.jobs"]


def check(ok, what):
    global failures
    print(("[ ok ] " if ok else "[FAIL] ") + what, flush=True)
    failures += 0 if ok else 1
    return ok


def world(gameplay):
    root = Path(tempfile.mkdtemp(prefix="sixm-modes-"))
    shutil.copytree(repo / "server" / "data" / "resources", root / "resources")
    for rid in ["gameplay.lifecycle", "vehicles.freeroam", "online.freeroam", "online.chat", "online.progression", "online.activities",
                "online.races", "online.missions", "online.pool", "online.sessions", "online.homes", "online.garage", "online.creator", "online.minigolf", "online.social", "online.property", "online.dealer", "online.builder", "online.furniture", "online.bank", "online.street", "online.jobs.taxi", "online.jobs.courier", "online.business", "online.city", "online.robberies", "online.underworld", "online.messages", "online.texts", "online.perks", "powers.freeroam", "roleplay.core", "roleplay.chat", "roleplay.jobs"]:
        shutil.copytree(repo / "server" / "examples" / rid, root / "resources" / rid)
    for name in ["runtime-capabilities.json", "appearance-catalogue.larp.json", "server.toml"]:
        shutil.copy(repo / "server" / "data" / name, root / name)
    shutil.copy(repo / "server" / "presets" / "online" / "vehicle-catalogue.json", root / "vehicle-catalogue.json")
    (root / "gameplay.toml").write_text(gameplay)
    return root


def run(root, extra=(), env=None, console=("resource list",), seconds=6, player=None):
    """Starts the server; runs `console` lines and an optional stand-in player; returns (rows, player rows, code)."""
    port = 30600 + (int(time.time() * 1000) % 300)
    args = [str(server), "--data", str(root), "--port", str(port), "--run-ms", str(seconds * 1000), "--diagnostics-ms", "0", "--console", "1", *extra]
    e = dict(os.environ)
    e.pop("SIXM_MODE", None)
    e.update(env or {})
    # A full Windows stdout pipe can stall the server while waiting for the
    # stand-in client. Capture on disk until both processes have finished.
    log_out = tempfile.TemporaryFile(mode="w+t", encoding="utf-8", errors="replace")
    p = subprocess.Popen(args, cwd=root, stdin=subprocess.PIPE, stdout=log_out, stderr=subprocess.STDOUT, text=True, env=e,
                         encoding="utf-8", errors="replace")
    time.sleep(2.5)
    player_rows = []
    try:
        for line in console:
            p.stdin.write(line + "\n")
        p.stdin.flush()
    except OSError:
        pass
    if player and p.poll() is None:
        (root / "player.cmd").write_text("\n".join(["pause 2500", *player]) + "\n")
        out = subprocess.run([str(client), "--port", str(port), "--login", "synthetic:alice", "--commands-file", str(root / "player.cmd"),
                              "--duration-ms", str((seconds - 3) * 1000)], capture_output=True, text=True, encoding="utf-8", errors="replace",
                             timeout=seconds + 30)
        player_rows = [json.loads(l) for l in out.stdout.splitlines() if l.startswith("{")]
    try:
        p.communicate(timeout=seconds + 30)
    except subprocess.TimeoutExpired:
        p.kill()
        p.communicate()
    log_out.seek(0)
    out = log_out.read()
    log_out.close()
    rows, text = [], []
    for line in out.splitlines():
        if line.startswith("{"):
            try:
                rows.append(json.loads(line))
                continue
            except json.JSONDecodeError:
                pass
        text.append(line)
    return rows, player_rows, p.returncode, "\n".join(text)


def event(rows, name):
    return next((r for r in rows if r.get("event") == name), None)


def started(rows):
    listing = next((r for r in rows if r.get("event") == "console" and " started" in r.get("output", "")), None)
    if not listing:
        return None
    return sorted(l.split()[0] for l in listing["output"].splitlines() if l.endswith(" started"))


def profile(player_rows):
    for r in player_rows:
        if r.get("event") == "notice" and '"ui.profile"' in r.get("text", ""):
            return json.loads(r["text"])["data"]
    return {}


def replies(player_rows):
    out = {}
    for r in player_rows:
        if r.get("event") == "result" and r.get("text", "").startswith("{"):
            reply = json.loads(r["text"])
            out[reply.get("id")] = reply
    return out


def say(i, text):
    return 'ui ' + json.dumps({"id": i, "method": "online.chat.send", "params": {"text": text}})


# 1. Roleplay from one line in gameplay.toml.
root = world('mode = "roleplay"\n\n' + MINIMAL)
rows, player, code, _ = run(root, seconds=14, player=[
    'ui {"id":20,"method":"characters.list","params":{}}',
    'ui {"id":21,"method":"characters.create","params":{"name":"Alice Walker","appearance":{"schema":1,"archetype":"citizen","skin_tone":2}}}',
    "pause 800", say(1, "/money"), say(2, "/me waves"), "pause 1000", say(3, "hello there"),
                                                       say(4, "/duty"), say(5, "/spawncar adder"), say(6, "/jobs")])
mode = event(rows, "mode")
check(mode and mode["name"] == "roleplay" and mode["from"] == "gameplay.toml" and mode["chain"] == ["roleplay"], f"roleplay from gameplay.toml: {mode}")
check(started(rows) == ROLEPLAY, f"exactly the roleplay resources start: {started(rows)}")
check(not [r for r in rows if r.get("event") in ("resource_failed", "resource_permissions_missing")], "no failures and no missing grants")
p = profile(player)
check(p.get("mode") == "roleplay" and p.get("options", {}).get("nametags", {}).get("show") == "staff" and
      "vehicles" not in p["options"]["menu"]["sections"] and p["options"]["world"]["wanted_level"] is True,
      f"the player gets the mode and its client options: {p.get('mode')}, {p.get('options')}")
check("economy" in p.get("hud_modules", []) and "bank" in p.get("resources", []), "the roleplay HUD and pages")
r = replies(player)
check(r.get(1, {}).get("result", {}).get("result") == "Cash $500.00, bank $2,500.00", f"/money shows the starting money: {r.get(1)}")
check(r.get(2, {}).get("result", {}).get("result", "").startswith("sent"), f"/me: {r.get(2)}")
check(r.get(3, {}).get("ok") and r[3]["result"]["result"].startswith("sent"), f"plain chat is roleplay.chat's local chat: {r.get(3)}")
check(r.get(4, {}).get("result", {}).get("result") == "You have no job", f"/duty without a job: {r.get(4)}")
check(not r.get(5, {}).get("ok", True) and "Unknown command /spawncar" in r[5].get("message", ""), f"no car spawning in roleplay: {r.get(5)}")
check("Police [police]" in r.get(6, {}).get("result", {}).get("result", ""), "/jobs lists the jobs")

# 1b. Without a picker the same account must resume its last character.
check((event(rows,"login") or {}).get("character") == "" and
      r.get(20,{}).get("result",{}).get("characters") == [], f"first login waits for creation: {r.get(20)}")
first = r.get(21,{}).get("result",{}).get("character_id")
check(first, f"character created from the page: {r.get(21)}")
rows, player, _, _ = run(root, seconds=9, player=[
    'ui {"id":22,"method":"characters.list","params":{}}',
    "ui " + json.dumps({"id":23,"method":"characters.select","params":{"character_id":first}})])
again = replies(player)
check((event(rows,"login") or {}).get("character") == "" and
      [c["character_id"] for c in again.get(22,{}).get("result",{}).get("characters",[])] == [first] and
      again.get(23,{}).get("result",{}).get("character_id") == first, f"returning player selects saved character: {again.get(23)}")
(root / "gameplay.toml").write_text('mode = "roleplay"\n' + MINIMAL + '\n[ui]\nresources = ["hud", "chat"]\n')
rows, player, _, _ = run(root, seconds=8, player=['ui {"id":24,"method":"characters.list","params":{}}'])
check(first and (event(rows, "login") or {}).get("character") == "Alice Walker" and event(rows, "mode_warning") and
      [c["character_id"] for c in replies(player).get(24,{}).get("result",{}).get("characters",[]) if c["selected"]] == [first] and
      "character" not in profile(player).get("resources", []), "rejoin without picker resumes the same character")
(root / "gameplay.toml").write_text('mode = "roleplay"\n\n' + MINIMAL)

# 2. Freeroam from SIXM_MODE (the Pterodactyl egg's variable), same data folder.
rows, player, code, _ = run(root, env={"SIXM_MODE": "freeroam"}, seconds=9, player=["pause 500"])
mode = event(rows, "mode")
check(mode and mode["name"] == "freeroam" and mode["from"] == "SIXM_MODE", f"SIXM_MODE wins over gameplay.toml: {mode}")
check(started(rows) == ["gameplay.characters", "gameplay.lifecycle", "online.chat", "online.freeroam", "vehicles.freeroam"],
      f"the freeroam resources: {started(rows)}")
check(profile(player).get("options", {}).get("nametags", {}).get("show") == "all", "freeroam shows name tags to everyone")

# 3. Online from --server-mode, which wins over SIXM_MODE.
rows, _, code, _ = run(root, extra=["--server-mode", "online"], env={"SIXM_MODE": "freeroam"})
mode = event(rows, "mode")
check(mode and mode["chain"] == ["freeroam", "online"] and mode["from"] == "--server-mode", f"--server-mode wins; online extends freeroam: {mode}")
check({"online.races", "online.missions", "online.pool", "online.sessions", "vehicles.freeroam"} <= set(started(rows) or []), "online adds its resources to freeroam's")

# 3a. Heroes: freeroam's resources and its own, with powers on; the other modes have them off.
check(event(rows, "powers") is None, "powers are off in the online mode")
rows, _, code, _ = run(root, extra=["--server-mode", "heroes"])
mode = event(rows, "mode")
check(mode and mode["chain"] == ["freeroam", "heroes"] and (event(rows, "powers") or {}).get("enabled") is True, f"heroes extends freeroam and turns powers on: {mode}")
strength, spawn = event(rows, "power_strength") or {}, event(rows, "power_safe_spawn") or {}
check(all(strength.get(k) is True for k in ("on", "players", "people", "cars")) and spawn.get("radius") == 60, f"with strength, but not around the spawn: {strength} {spawn}")
check(started(rows) == ["gameplay.characters", "gameplay.lifecycle", "online.chat", "online.freeroam", "powers.freeroam", "vehicles.freeroam"] and
      not [r for r in rows if r.get("event") in ("resource_failed", "resource_permissions_missing")], f"the heroes resources: {started(rows)}")

# 3ab. Arcade: arenas on, the games' resource, and none of the open world's: no menu for players, no stars, no cars of the
# player's own. The other modes have arenas off.
check(event(rows, "arenas") is None, "arenas are off in the heroes mode")
arcade = repo / "server" / "examples" / "arcade.core"
if check(arcade.is_dir(), "arcade.core is here"):
    shutil.copytree(arcade, root / "resources" / "arcade.core")
    rows, _, code, _ = run(root, extra=["--server-mode", "arcade"])
    mode = event(rows, "mode")
    check(mode and mode["chain"] == ["freeroam", "arcade"] and (event(rows, "arenas") or {}).get("enabled") is True, f"arcade extends freeroam and turns arenas on: {mode}")
    check(started(rows) == ["arcade.core", "gameplay.characters", "gameplay.lifecycle", "online.chat", "online.freeroam"] and
          not [r for r in rows if r.get("event") in ("resource_failed", "resource_permissions_missing", "mode_warning")], f"the arcade's resources: {started(rows)}")

# 3aa. A full gameplay.toml from before modes, its own command list and the mode line in the wrong place (in game, 12-24): the
# server says that no mode is on. At the top, what the file does not have comes from the mode, and the commands its list
# leaves out are named.
full = MINIMAL + '\n[player_commands]\nallowed = ["characters", "chat"]\n\n[grants]\n"test.other" = ["store"]\n\n[listing]\nregion = "local"\n'
def warnings(rows): return [r.get("message", "") for r in rows if r.get("event") == "mode_warning"]
(root / "gameplay.toml").write_text(full + 'mode = "heroes"\n')
rows, _, code, _ = run(root)
check(event(rows, "mode") is None and any("No mode is on" in w and "[listing]" in w and 'mode = "heroes"' in w for w in warnings(rows)),
      f"a mode under [listing] is pointed out: {warnings(rows)}")
(root / "gameplay.toml").write_text(full + 'mode = "online"\n')
rows, _, code, _ = run(root)
check(not warnings(rows), f"the preset's own word for the server list is not: {warnings(rows)}")
(root / "gameplay.toml").write_text('mode = "heroes"\n\n' + full)
rows, _, code, _ = run(root)
check((event(rows, "powers") or {}).get("enabled") is True and "powers.freeroam" in (started(rows) or []) and
      not [r for r in rows if r.get("event") == "resource_permissions_missing"], "[powers], the resource and its grant come from the mode")
check(any('"hero"' in w and "allowed+" in w for w in warnings(rows)), f"the command the file's own list leaves out is named: {warnings(rows)}")
# The list setup writes has all of freeroam's commands: heroes adds its own to it, unless "allowed-" takes one out.
stock = tomllib.loads((repo / "server" / "modes" / "freeroam.toml").read_text(encoding="utf-8"))["player_commands"]["allowed"] + ["taxi"]
def defaults(rows): return [r.get("message", "") for r in rows if r.get("event") == "mode_defaults"]
(root / "gameplay.toml").write_text('mode = "heroes"\n\n' + MINIMAL + "\n[player_commands]\nallowed = " + json.dumps(stock) + "\n")
rows, _, code, _ = run(root)
check(any('"hero", "heroes"' in m for m in defaults(rows)) and not any("cannot use" in w for w in warnings(rows)), f"heroes brings its commands to the starter's list: {defaults(rows)} {warnings(rows)}")
(root / "gameplay.toml").write_text('mode = "heroes"\n\n' + MINIMAL + "\n[player_commands]\nallowed = " + json.dumps(stock) + '\n"allowed-" = ["heroes"]\n')
rows, _, code, _ = run(root)
check(any('"hero".' in m for m in defaults(rows)), f"but not one the owner took out: {defaults(rows)}")
(root / "gameplay.toml").write_text('mode = "roleplay"\n\n' + MINIMAL)

# 3b. The people at the shops are in the mode, as in the preset; a server's own site is added to them with "sites+". The mode's
# text is the repository's, so this does not depend on when the server was built.
online = (repo / "server" / "modes" / "online.toml").read_text(encoding="utf-8")
preset = tomllib.loads((repo / "server" / "presets" / "online" / "gameplay.toml").read_text(encoding="utf-8"))
check(tomllib.loads(online)["population"]["sites"] == preset["population"]["sites"], "the mode's sites are the preset's")
(root / "modes").mkdir()
(root / "modes" / "online.toml").write_text(online, encoding="utf-8")
(root / "resources" / "test.sites").mkdir()
(root / "resources" / "test.sites" / "resource.toml").write_text(
    '[resource]\nid = "test.sites"\nversion = "1.0.0"\nscripts = ["main.lua"]\npermissions = ["sixm.npcs"]\n')
(root / "resources" / "test.sites" / "main.lua").write_text(
    'msix.timer.after(1000, function()\n  local n = {}\n  for _, s in ipairs(msix.npcs.sites()) do n[#n + 1] = s.name end\n'
    '  msix.log.info("sites: " .. table.concat(n, " "))\nend)\n')
MODELS = json.dumps(preset["population"]["models"])
for name, key in [("online", '"sites+"'), ("online", "sites"), ("roleplay", '"sites+"'), (None, '"sites+"')]:  # no list to add to: "sites+" is the list
    (root / "gameplay.toml").write_text(MINIMAL + ('' if name else 'appearance_file = "runtime-capabilities.json"\n') +
                                        f'\n[resources]\n{chr(34) + "start+" + chr(34) if name else "start"} = ["test.sites"]\n' +
                                        ('' if name == "online" else '\n[population]\nenabled = true\nmodels = ' + MODELS + '\n') + '\n[grants]\n"test.sites" = ["sixm.npcs"]\n\n'
                                        f'[[population.{key}]]\nname = "my_bank"\nx = 100.0\ny = 200.0\nz = 3.0\nradius_m = 80\n')
    rows, _, code, _ = run(root, extra=["--server-mode", name] if name else [])
    names = next((r["message"].split(": ", 1)[1].split() for r in rows if str(r.get("message", "")).startswith("sites: ")), None)
    want = ["my_bank"] + ([s["name"] for s in preset["population"]["sites"]] if name == "online" and "+" in key else [])
    check(names is not None and sorted(names) == sorted(want), f"{key} in gameplay.toml, mode {name}: {names}")
(root / "gameplay.toml").write_text('mode = "roleplay"\n\n' + MINIMAL)

# 4. A custom mode in modes/ that extends roleplay.
(root / "modes" / "townlife.toml").write_text('[mode]\nname = "townlife"\nextends = "roleplay"\n\n[resources]\n"start-" = ["roleplay.jobs"]\n\n'
                                              '[player_commands]\n"allowed-" = ["job", "jobs", "duty", "hire", "fire", "promote"]\n\n'
                                              '[client.nametags]\nshow = "none"\n')
(root / "gameplay.toml").write_text('mode = "townlife"\n\n' + MINIMAL)
rows, player, code, _ = run(root, seconds=9, player=["pause 500"])
mode = event(rows, "mode")
check(mode and mode["chain"] == ["roleplay", "townlife"] and mode["source"].endswith("townlife.toml"), f"a custom mode: {mode}")
check(started(rows) == [x for x in ROLEPLAY if x != "roleplay.jobs"], f"\"start-\" removes a resource: {started(rows)}")
check(profile(player).get("options", {}).get("nametags") == {"distance_m": 15, "roles": True, "show": "none"},
      "the custom mode changes one option and keeps the rest")

# 5. [resources] start without a mode (FiveM's ensure lines).
(root / "gameplay.toml").write_text(MINIMAL + 'appearance_file = "runtime-capabilities.json"\n\n[resources]\nstart = ["gameplay.characters", "gameplay.banking"]\n'
                                    '\n[grants]\n"gameplay.characters" = ["sessions.read", "sessions.manage", "characters.manage", "characters.data", "commands.register"]\n'
                                    '"gameplay.banking" = ["economy.read", "economy.transfer", "commands.register"]\n')
rows, _, code, _ = run(root)
check(event(rows, "mode") is None and started(rows) == ["gameplay.banking", "gameplay.characters"], f"[resources] start alone: {started(rows)}")

# 6. A full gameplay.toml from before modes, with the mode line added: the server says what it hides.
full = (repo / "server" / "data" / "gameplay.toml").read_text()
(root / "gameplay.toml").write_text('mode = "roleplay"\n' + full)
rows, _, code, _ = run(root)
mode = event(rows, "mode")
check(mode and "player_commands.allowed" in mode["replaced_by_gameplay_toml"] and "ui.resources" in mode["replaced_by_gameplay_toml"],
      f"settings gameplay.toml replaces are reported: {mode and mode['replaced_by_gameplay_toml'][:6]}")

# 6a. The files SixM gives out plus the mode line, nothing else touched. Arcade: its own settings win over values nobody edited.
# The other modes start from server/data/gameplay.toml too, but its own list of commands replaces theirs: they say which are missing.
def given(path, mode, *edits, extra=""):
    text = (repo / "server" / path / "gameplay.toml").read_text(encoding="utf-8").replace('authentication = "sixm"', 'authentication = "synthetic"')
    for old, new in edits:
        assert old in text, old
        text = text.replace(old, new, 1)
    (root / "gameplay.toml").write_text(f'mode = "{mode}"\n' + text + extra, encoding="utf-8")
    shutil.rmtree(root / "state", ignore_errors=True)
    return run(root)[0]


LISTS = {"freeroam", "heroes", "online", "roleplay"}
for name in sorted(p.stem for p in (repo / "server" / "modes").glob("*.toml")):
    rows = given("data", name)
    works = event(rows, "gameplay_ready") is not None
    if name in LISTS:
        said = warnings(rows)
        check(works and len(said) == 1 and "allowed+" in said[0] and not any("own values" in m for m in defaults(rows)),
              f"{name} starts with the stock gameplay.toml and names the commands its list leaves out: {[w[:90] for w in said]}")
    else:
        check(works and not warnings(rows) and not event(rows, "mode")["replaced_by_gameplay_toml"], f"{name} starts with the stock gameplay.toml and has its commands: {warnings(rows)}")
for path in ("presets/online", "presets/private-freeroam", "presets/modes"):
    rows = given(path, "arcade", *([('mode = "roleplay"', "")] if path.endswith("modes") else []))
    check(event(rows, "gameplay_ready") and not warnings(rows) and not event(rows, "mode")["replaced_by_gameplay_toml"] and
          started(rows) == ["arcade.core", "gameplay.characters", "gameplay.lifecycle", "online.chat", "online.freeroam"], f"arcade with {path}: {warnings(rows)} {started(rows)}")
rows = given("data", "arcade", ("start_hour = 12", "start_hour = 9"), ('"example.backend" =', '"example.backend2" = ["store"]\n"example.backend" ='))
check(event(rows, "gameplay_ready") and event(rows, "mode")["replaced_by_gameplay_toml"] == ["world.start_hour"], "what the owner changed in it stays")
rows = given("data", "arcade", ('allowed = ["characters",', 'allowed = ["tour", "characters",'))
check(any('"arcade"' in m and "Added" in m for m in defaults(rows)) and not warnings(rows), f"a list of the owner's own gets /arcade: {defaults(rows)}")
rows = given("data", "arcade", ('allowed = ["characters",', '"allowed-" = ["arcade"]\nallowed = ["tour", "characters",'))
check(not any('"arcade"' in m and "Added" in m for m in defaults(rows)), "unless they take it out")
(root / "gameplay.toml").write_text('mode = "arcade"\n' + MINIMAL + "\n[world]\nstart_hour = 12\nstart_minute = 0\n")
rows, _, code, _ = run(root)
check(event(rows, "mode")["replaced_by_gameplay_toml"] == ["world.start_hour", "world.start_minute"], "in a file of the owner's own every line counts")

# 6b. The template for servers set up by mode (server/presets/modes/gameplay.toml) boots as it is,
# with development logins instead of SixM accounts.
template = (repo / "server" / "presets" / "modes" / "gameplay.toml").read_text()
(root / "gameplay.toml").write_text(template.replace('authentication = "sixm"', 'authentication = "synthetic"'))
shutil.rmtree(root / "state", ignore_errors=True)
rows, _, code, _ = run(root)
check(event(rows, "gameplay_ready") and started(rows) == ROLEPLAY, f"the modes template boots in roleplay: {started(rows)}")

# 6c. Winter clothes ([population.winter]): on in the Online mode as soon as the weather is a snow weather.
SNOW = '\n[world.dynamic_weather]\ntypes = [{name = "snow", weight = 1, level = 0}]\n'
CLEAR = '\n[world.dynamic_weather]\ntypes = [{name = "clear", weight = 1, level = 0}]\n'
STREETWEAR = "a_m_y_aa_streetwear_casual_mixed_mid_00"
for more, on, what in [(SNOW, True, "it snows"), (CLEAR, False, "it does not snow"), (SNOW + "\n[population.winter]\nenabled = false\n", False, "switched off"),
                       (SNOW + f'\n[population.winter]\nlooks = ["{STREETWEAR}: 3, 7,12"]\npeople = ["{STREETWEAR}"]\n', 1, "a list of the server's own")]:
    (root / "gameplay.toml").write_text('mode = "online"\n\n' + MINIMAL + more)
    shutil.rmtree(root / "state", ignore_errors=True)
    rows, _, code, text = run(root, player=["pause 500"])
    winter = event(rows, "winter_clothes")
    check(event(rows, "gameplay_ready") and bool(winter and winter["on"]) == bool(on) and (on is not True or winter["models"] > 100) and (on != 1 or on is True or winter["models"] == 1),
          f"winter clothes, {what}: {winter} {text.strip()[-160:]}")
for bad, says in [(f'looks = ["{STREETWEAR}: 40"]', "looks 0 to 39"), ('looks = ["nobody: 1"]', "<person model>"), (f'looks = ["{STREETWEAR}: -1"]', "looks 0 to 39"),
                  (f'looks = ["{STREETWEAR}: 3"]\npeople = ["a_m_y_aa_hiphop_casual_mixed_mid_00"]', "no warm looks known"), ("look = []", "unknown key")]:
    (root / "gameplay.toml").write_text('mode = "online"\n\n' + MINIMAL + "\n[population.winter]\n" + bad + "\n")
    rows, _, code, text = run(root, seconds=3)
    check(code != 0 and says in text, f"winter clothes, {bad!r} is refused: {text.strip()[-160:]}")

# 7. Refusals, with readable messages.
(root / "gameplay.toml").write_text('mode = "nope"\n\n' + MINIMAL)
rows, _, code, text = run(root, seconds=3)
check(code != 0 and 'mode "nope" does not exist' in text and "arcade, freeroam, heroes, online, roleplay" in text, f"an unknown mode: {text.strip()[-160:]}")
(root / "gameplay.toml").write_text('mode = "roleplay"\n\n' + MINIMAL + '\n[client.nametags]\nshow = "sometimes"\n')
rows, _, code, text = run(root, seconds=3)
check(code != 0 and "nametags.show" in text, f"a bad [client] option: {text.strip()[-160:]}")
(root / "gameplay.toml").write_text('mode = "roleplay"\n\n' + MINIMAL + '\n[client.world]\nlock_on = "no"\n')
rows, _, code, text = run(root, seconds=3)
check(code != 0 and "world.lock_on is true or false" in text, f"a [client.world] switch that is not a bool: {text.strip()[-160:]}")
(root / "gameplay.toml").write_text('mode = "roleplay"\n\n' + MINIMAL + '\n[client.world]\nlock_on = false\nidle_camera = false\n[client.hud]\nhide = ["online_map", "status"]\n')
rows, _, code, text = run(root)
check(event(rows, "gameplay_ready"), f"[client.world] lock_on and idle_camera and [client.hud] online_map and status are accepted: {text.strip()[-160:]}")
(root / "modes" / "a.toml").write_text('[mode]\nname = "a"\nextends = "b"\n')
(root / "modes" / "b.toml").write_text('[mode]\nname = "b"\nextends = "a"\n')
(root / "gameplay.toml").write_text('mode = "a"\n\n' + MINIMAL)
rows, _, code, text = run(root, seconds=3)
check(code != 0 and "circle" in text, f"a circle of extends: {text.strip()[-160:]}")

# 8. [presence]: whether players' Discord shows the server. Sent with ui.profile only when off; anything else stops the server.
shutil.rmtree(root / "modes", ignore_errors=True)
(root / "gameplay.toml").write_text('mode = "freeroam"\n\n' + MINIMAL + '\n[presence]\nenabled = false\n')
rows, player, code, _ = run(root, seconds=9, player=["pause 500"])
check(profile(player).get("presence") == {"enabled": False}, f"[presence] off reaches the player: {profile(player).get('presence')}")
(root / "gameplay.toml").write_text('mode = "freeroam"\n\n' + MINIMAL)
rows, player, code, _ = run(root, seconds=9, player=["pause 500"])
check(profile(player) and "presence" not in profile(player), "no [presence]: the event is as before")
for bad, words in [('enabled = "no"', "enabled must be true or false"), ('details = "Roleplay"', "details is not a setting (only enabled)"),
                   ('state = "\u202eevil"', "state is not a setting")]:
    (root / "gameplay.toml").write_text('mode = "freeroam"\n\n' + MINIMAL + '\n[presence]\n' + bad + '\n', encoding="utf-8")
    rows, _, code, text = run(root, seconds=3)
    check(code != 0 and words in text, f"[presence] {ascii(bad[:20])}: {ascii(text.strip()[-160:])}")

# 9. [world] open_places (adapters/larp/open_places.hpp): true or false, anything else stops the server.
(root / "gameplay.toml").write_text('mode = "freeroam"\n\n' + MINIMAL + '\n[world]\nopen_places = "yes"\n')
rows, _, code, text = run(root, seconds=3)
check(code != 0 and "[world] open_places must be true or false" in text, f"[world] open_places = \"yes\": {ascii(text.strip()[-160:])}")

shutil.rmtree(root, ignore_errors=True)
print("server-modes:", "PASSED" if not failures else f"{failures} FAILED", flush=True)
sys.exit(1 if failures else 0)
