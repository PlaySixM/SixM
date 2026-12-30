"""AI players alone on a real server: every game of arcade.core played by good (.9) and bad (.2) ones, in real time, no client.

python tests/arcade-ai.py <sixm-server> [matches of each game] [game,...] [other combat numbers: firearm_damage=50,melee_damage=70]

Prints one line for each game: how often a good one was before a bad one, how long a round took, how many got home or were out, beside
what went wrong. The same numbers from the stand-in: arcade.core/test/fair.lua. Prints ARCADE AI PASSED.
"""
import json
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import time
from collections import defaultdict
from pathlib import Path

server = Path(sys.argv[1]).resolve()
each = int(sys.argv[2]) if len(sys.argv) > 2 else 2
repo = Path(__file__).resolve().parents[1]
core = repo / "server" / "examples" / "arcade.core"
GAMES = sys.argv[3].split(",") if len(sys.argv) > 3 else re.search(r"^games = \[(.*?)\]", (core / "config.toml").read_text(encoding="utf8"), re.S | re.M)[1].replace('"', "").split(",")
GAMES = [g.strip() for g in GAMES if g.strip()]
COMBAT = [line.replace("=", " = ") for line in sys.argv[4].split(",")] if len(sys.argv) > 4 else []
TEAMS = {"clash", "flagrun"}
root = Path(tempfile.mkdtemp(prefix="sixm-arcade-ai-"))
DRIVER = r'''
do
  local M, K, A = require("match"), require("kit"), require("ai")
  local work, running, nth = {}, 0, 0
  for k = 1, EACH do for _, id in ipairs(LIST) do work[#work + 1] = {id = id, k = k} end end
  local function begin(w)
    nth = nth + 1
    local def = require("games." .. w.id)
    local a = msix.arena.open({id = "try-" .. nth, origin = {x = 0, y = 0, z = 400}, kill_z = K.KILL, rules = {damage = "none"}}).arena
    local list = {}
    for i = 1, 6 do
      local r = msix.arena.ai_add({arena = a, name = "Bot " .. string.char(64 + i)})
      list[i] = {session = r.session, pid = -i, name = "Bot " .. string.char(64 + i), ai = true, skill = (TEAMS[w.id] and i or i + w.k) % 2 == 0 and .9 or .2, inside = false}
    end
    running = running + 1
    M.start({arena = a, def = def, players = list, rounds = def.rounds and def.rounds(6) or 1, robots = true, seed = 100 + w.k, on_outside = function(e) msix.log.error("arcade-ai: " .. w.id .. ": not in: " .. e.name) end,
      on_end = function(m)
        running = running - 1
        local out, home, up = 0, 0, 0
        for _, p in ipairs(m.r.players) do if p.home then home = home + 1 elseif p.alive then up = up + 1 else out = out + 1 end end
        local rows = {}
        for _, e in ipairs(m.results) do rows[#rows + 1] = e.skill .. ":" .. e.place end
        local ms = 0
        for _, l in ipairs(m.lengths) do ms = ms + l end
        msix.log.info("RESULT " .. w.id .. " " .. ms // math.max(1, #m.lengths) .. " " .. home .. " " .. out .. " " .. up .. " " .. (m.was_broken and "broken" or "whole") .. " " .. table.concat(rows, ","))
        msix.timer.after(50, function() msix.arena.close({arena = a}) end)
      end})
  end
  msix.timer.every(500, function()
    while running < 20 and #work > 0 do begin(table.remove(work, 1)) end
    if running == 0 and #work == 0 then msix.log.info("RESULT done"); running = -1 end
  end)
end
'''


def main():
    data = root / "data"
    shutil.copytree(repo / "server" / "data" / "resources", data / "resources")
    for rid in ["gameplay.lifecycle", "vehicles.freeroam", "online.freeroam", "online.chat", "arcade.core"]:
        shutil.copytree(repo / "server" / "examples" / rid, data / "resources" / rid)
    main_lua = data / "resources" / "arcade.core" / "main.lua"
    lists = "LIST = {" + ",".join(f'"{g}"' for g in GAMES) + "} EACH = " + str(each) + " TEAMS = {clash = true, flagrun = true}\n"
    main_lua.write_text(main_lua.read_text(encoding="utf8") + "\nlocal LIST, EACH, TEAMS\n" + lists + DRIVER, encoding="utf8")
    for name in ["runtime-capabilities.json", "appearance-catalogue.larp.json"]:
        shutil.copy(repo / "server" / "data" / name, data / name)
    for name in ["server.toml", "vehicle-catalogue.json"]:
        shutil.copy(repo / "server" / "presets" / "online" / name, data / name)
    (data / "gameplay.toml").write_text('mode = "arcade"\n\n[gameplay]\nserver_id = "sixm-arcade-test"\ndatabase = "state/gameplay.db"\nauthentication = "synthetic"\n\n[arena]\nenabled = true\nmax_ai = 128\n'
                                        + ("\n[combat]\n" + "\n".join(COMBAT) + "\n" if COMBAT else ""))
    longest = 240 + 260 * (each * len(GAMES) // 20 + 1)
    p = subprocess.Popen([str(server), "--data", str(data), "--port", "0", "--world-id", "9", "--stop-file", ".sixm-stop-" + "0c" * 16, "--run-ms", str(longest * 1000)], cwd=root,
                         stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    late = threading.Timer(longest + 20, p.kill)
    late.daemon = True   # it must not keep a finished run alive
    late.start()
    games, faults, done = defaultdict(list), [], False
    with open(root / "server.jsonl", "wb") as keep:
        for raw in p.stdout:
            keep.write(raw)
            keep.flush()
            try:
                row = json.loads(raw)
            except (json.JSONDecodeError, UnicodeDecodeError):
                continue
            if row.get("event") != "resource_log":
                if "fail" in str(row.get("event")) or "error" in str(row.get("event")):
                    faults.append(raw.decode("utf8", "replace").strip()[:300])
                continue
            text = str(row.get("message", row.get("text", "")))
            if text.startswith("RESULT done"):
                done = True
                break
            if text.startswith("RESULT "):
                _, g, ms, home, out, up, whole, rows = text.split(" ", 7)
                games[g].append((int(ms), int(home), int(out), int(up), whole, [(float(s), int(q)) for s, q in (r.split(":") for r in rows.split(",") if r)]))
            elif row.get("level") in ("error", "warn"):
                faults.append(text[:300])
    p.kill()
    bad = 0
    for g in GAMES:
        runs = games[g]
        if len(runs) < each:
            bad += 1
            print(f"[FAIL] {g}: {len(runs)} of {each} matches came to an end")
        if not runs:
            continue
        won = total = 0
        for r in runs:
            bad += r[4] != "whole"
            for s, a in r[5]:
                for t, b in r[5]:
                    if s > .5 > t:
                        total += 1
                        won += 1 if a < b else .5 if a == b else 0
        n = len(runs) * 6
        print(f"{g:10} good over bad {won / max(1, total):.2f}  round {sum(r[0] for r in runs) / len(runs) / 1000:5.1f} s  home {sum(r[1] for r in runs) / n:.2f}  out {sum(r[2] for r in runs) / n:.2f}"
              + ("  BROKEN" if any(r[4] != "whole" for r in runs) else ""))
    for f in sorted(set(faults)):
        bad += 1
        print(f"[FAIL] {faults.count(f)} x {f}")
    print("ARCADE AI PASSED" if not bad and done else f"FAILED (evidence {root})")
    return 0 if not bad and done else 1


sys.exit(main())
