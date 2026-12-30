#!/usr/bin/env python3
"""Character names in every alphabet on a real server: from the page's characters.create, the character-create command and
the login name; a look-alike of a name in use is refused, a retired one is free again; character_names = "latin".

  python tests/character-names.py <sixm-server> <sixm-client>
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
failures = 0


def check(ok, what):
    global failures
    print(("[ ok ] " if ok else "[FAIL] ") + what.encode("ascii", "backslashreplace").decode(), flush=True)
    failures += 0 if ok else 1


def play(commands, option=""):
    root = Path(tempfile.mkdtemp(prefix="sixm-names-"))
    shutil.copytree(repo / "server/data/resources/gameplay.characters", root / "resources/gameplay.characters")
    for name in ["runtime-capabilities.json", "server.toml"]:
        shutil.copy(repo / "server/data" / name, root / name)
    (root / "gameplay.toml").write_text(f'''[gameplay]
server_id = "names"
database = "state/gameplay.db"
authentication = "synthetic"
appearance_file = "runtime-capabilities.json"
max_characters = 8
{option}
[player_commands]
allowed = ["character-create", "character-retire", "characters"]
[resource_config."gameplay.characters"]
auto_create = false
[grants]
"gameplay.characters" = ["sessions.read", "sessions.manage", "characters.manage", "characters.data", "commands.register"]
''', encoding="utf-8")
    log = open(root / "log.txt", "w+", encoding="utf-8")
    p = subprocess.Popen([str(server), "--data", str(root), "--bind", "127.0.0.1", "--port", "0", "--diagnostics-ms", "0"], cwd=root,
                         stdin=subprocess.DEVNULL, stdout=log, stderr=subprocess.STDOUT)
    try:
        port, end = None, time.time() + 60
        while not port and time.time() < end:
            for line in (root / "log.txt").read_text(encoding="utf-8", errors="replace").splitlines():
                if '"event":"listen"' in line:
                    port = json.loads(line)["port"]
            time.sleep(0.1)
        (root / "p.cmd").write_text("\n".join(["pause 1500", *commands]) + "\n", encoding="utf-8")
        with open(root / "p.txt", "w") as out:
            subprocess.run([str(client), "--port", str(port), "--login", "synthetic:alice", "--commands-file", str(root / "p.cmd"), "--duration-ms",
                            str(3000 + 700 * len(commands))], stdout=out, timeout=60)
        rows = [json.loads(l) for l in (root / "p.txt").read_text(encoding="utf-8", errors="replace").splitlines() if l.startswith("{")]
        if "-v" in sys.argv:
            print(*[ascii(r) for r in rows if r.get("event") in ("result", "notice")], sep="\n")
        return [(r["ok"], r["text"]) for r in rows if r.get("event") == "result"]
    finally:
        p.kill()
        p.wait()
        log.close()
        shutil.rmtree(root, ignore_errors=True)


def page(name):
    return "ui " + json.dumps({"id": 1, "method": "characters.create", "params": {"name": name, "appearance": {"archetype": "citizen", "skin_tone": 2, "schema": 1}}}, ensure_ascii=False)


r = play([page("\u0410\u0442\u043e\u043c"), "character-create Atom", page("Atom"), page("\u0410tom"), "character-create \u0645\u062d\u0645\u062f \u0639\u0644\u064a", "characters",
          "character-retire \u0410\u0442\u043e\u043c", "character-create Atom", "characters"])
said = [t for _, t in r]
check(r[0][0] and "\u0410\u0442\u043e\u043c" in said[0], f"the page makes a Cyrillic name: {said[0][:120]}")
check(not r[1][0] and "taken" in said[1], f"the command refuses its Latin twin: {said[1]}")
check('"name_taken"' in said[2] and '"invalid_name"' in said[3] and "one alphabet" in said[3], f"so does the page, and a mix of two alphabets: {said[2:4]}")
check(r[4][0] and said[5].endswith("\u0645\u062d\u0645\u062f \u0639\u0644\u064a"), f"an Arabic name by command: {said[5]}")
check(r[6][0] and r[7][0] and "Atom" in said[8], f"the retired name is free again: {said[6:9]}")
r = play([page("\u0410\u0442\u043e\u043c"), page("Jos\u00e9")], 'character_names = "latin"')
check("Latin alphabet" in r[0][1] and r[1][0] and "Jos\u00e9" in r[1][1], f"character_names = \"latin\": {r}")
print("character names:", "passed" if not failures else f"{failures} FAILED")
sys.exit(1 if failures else 0)
