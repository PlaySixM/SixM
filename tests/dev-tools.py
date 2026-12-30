#!/usr/bin/env python3
"""Resource developer tools (server/dev_tools.hpp, server/resource_commands.hpp), headless:

  offline: sixm-server --new-resource (with and without a page), --test-resource on the new
  resource and on every example with a test.lua, --check-resources (syntax errors with file and
  line, missing grants, bad dependencies), refused ids;
  live: resource watch (a saved file restarts the resource, a syntax error is reported with file
  and line and retried after the fix), resource info, the startup warning for permissions that
  were requested and not granted, msix.players.allowed, and an official realm refusing the watch.

  python tests/dev-tools.py <sixm-server>
"""
import json
import os
import queue
import re
import secrets
import shutil
import signal
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

server = Path(sys.argv[1]).resolve()
repo = Path(__file__).resolve().parents[1]
failures = 0


def check(ok, what):
    global failures
    print(("[ ok ] " if ok else "[FAIL] ") + what, flush=True)
    failures += 0 if ok else 1


def tool(*args, cwd=None):
    p = subprocess.run([str(server), *map(str, args)], cwd=cwd, capture_output=True, text=True, encoding="utf-8", errors="replace",
                       timeout=120)
    return p.returncode, p.stdout + p.stderr


# ---- offline tools ---------------------------------------------------------------------------------

work = Path(tempfile.mkdtemp(prefix="sixm-dev-tools-"))
resources = work / "resources"
resources.mkdir()
code, out = tool("--new-resource", "acme.fish-market", "--dir", resources, "--ui")
made = resources / "acme.fish-market"
check(code == 0 and (made / "resource.toml").exists() and (made / "test.lua").exists() and (made / "ui" / "fish-market" / "manifest.json").exists(),
      "--new-resource --ui writes the manifest, scripts, tests and a page")
page = json.loads((made / "ui" / "fish-market" / "manifest.json").read_text())
check("app.call:acme.fish-market.*" in page["permissions"] and "app.events:acme.fish-market.*" in page["permissions"],
      "the page may call the resource's methods and receive its events, nothing else")
# A page that is never sent, or whose methods are not in api.json, does nothing in game (0.2.41 bug report).
manifest = (made / "resource.toml").read_text()
check(re.search(r'^\[client\]\s*\nui = \["ui/fish-market"\]', manifest, re.M) is not None,
      "--new-resource --ui lists the page under [client] ui, so the server sends it to players")
api = json.loads((made / "ui" / "fish-market" / "api.json").read_text())
called = set(re.findall(r"msix\.request\('([^']+)'", (made / "ui" / "fish-market" / "app.js").read_text()))
registered = set(re.findall(r'register_method\(\{method = "([^"]+)"', (made / "main.lua").read_text()))
check(called and called == set(api["methods"]) and called <= registered and
      all(api["methods"][m] == {"permission": "app.call:" + m} for m in called),
      f"api.json lists every method the page calls, each with its own permission, and main.lua registers them: {sorted(called)}")
code, out = tool("--new-resource", "acme.plain-ui-check", "--dir", resources)
check(code == 0 and "[client]" not in (resources / "acme.plain-ui-check" / "resource.toml").read_text(),
      "--new-resource without --ui has no [client] table")
shutil.rmtree(resources / "acme.plain-ui-check")
code, out = tool("--test-resource", made)
check(code == 0 and "SUMMARY 6 passed, 0 failed" in out, f"the new resource's tests pass: {out.strip().splitlines()[-1:]}")
code, out = tool("--new-resource", "acme.plain", "--dir", resources)
check(code == 0 and not (resources / "acme.plain" / "ui").exists(), "--new-resource without --ui writes no page")
code, out = tool("--test-resource", resources / "acme.plain")
check(code == 0 and "SUMMARY 5 passed, 0 failed" in out, "the plain resource's tests pass")
code, out = tool("--new-resource", "acme.plain", "--dir", resources)
check(code == 1 and "already exists" in out, "an existing folder is never overwritten")
code, out = tool("--new-resource", "Acme.Bad", "--dir", resources)
check(code == 1 and "is not a resource id" in out, "an invalid id is refused with the rule")
code, out = tool("--new-resource", "host", "--dir", resources)
check(code == 1 and "reserved" in out, "'host' is reserved")

with open(made / "test.lua", "a", encoding="utf-8") as f:
    f.write('\ntest("a failing case", function(s) test.eq(s:command("acme-fish-market-hello", {"Ada"}), "nope") end)\n')
code, out = tool("--test-resource", made)
check(code == 1 and 'FAIL a failing case: test.lua:' in out and 'expected "nope"' in out, "a failing test names test.lua and the line")
(made / "main.lua").write_text((made / "main.lua").read_text() + "\nmsix.timer.after(10, function() error('boom in a timer') end)\n")
(made / "test.lua").write_text('test("timer", function(s) s:advance(20) end)\n')
code, out = tool("--test-resource", made)
check(code == 1 and "script error in timer: main.lua:" in out and "boom in a timer" in out, "a script error in a timer fails the case with file and line")

code, out = tool("--check-resources", resources)
check(code == 0 and "requests 'commands.register', 'store', 'ui.methods', 'ui.events'" in out and '"acme.fish-market" = [' in out,
      "--check-resources warns about permissions without grants and prints the [grants] line")
(work / "gameplay.toml").write_text('[grants]\n"acme.fish-market" = ["commands.register", "store", "ui.methods", "ui.events"]\n'
                                    '"acme.plain" = ["commands.register", "store"]\n')
code, out = tool("--check-resources", resources)
check(code == 0 and "0 errors, 0 warnings" in out, f"with gameplay.toml next to resources/ the grants are found: {out.strip().splitlines()[-1:]}")
(resources / "acme.plain" / "broken.lua").write_text("local x = \nmsix.on('a', function() end\n")
dep = resources / "acme.needy"
dep.mkdir()
(dep / "resource.toml").write_text('[resource]\nid = "acme.needy"\nversion = "1.0.0"\nscripts = ["main.lua"]\n[dependencies]\n"acme.plain" = "^2.0"\n')
(dep / "main.lua").write_text("")
code, out = tool("--check-resources", resources)
check(code == 1 and "acme.plain/broken.lua:3: ')' expected" in out, "--check-resources reports a syntax error with file and line")
check("acme.needy" in out and "acme.plain" in out and "2.0" in out, "--check-resources reports a dependency with an unsuitable version")
code, out = tool("--test-resource", resources / "acme.needy")
check(code == 1 and "test.lua: not found" in out, "--test-resource without test.lua says where tests go")

# The examples and the server data's resources check cleanly together (warnings are grants).
code, out = tool("--check-resources", repo / "server" / "examples", repo / "server" / "data" / "resources", "--config",
                 repo / "server" / "data" / "gameplay.toml")
check(code == 0 and " 0 errors" in out, f"server/examples with server/data/resources: {out.strip().splitlines()[-1:]}")

# A mode's resources and grants check cleanly (the built-in modes against the repository's resources).
for name in ["arcade", "freeroam", "heroes", "online", "roleplay"]:
    code, out = tool("--check-resources", repo / "server" / "examples", repo / "server" / "data" / "resources", "--config",
                     work / "no-gameplay.toml", "--mode", name)
    check(code == 0 and " 0 errors, 0 warnings" in out, f"--check-resources --mode {name}: {out.strip().splitlines()[-1:]}")
code, out = tool("--check-resources", resources, "--mode", "roleplay", "--config", work / "no-gameplay.toml")
check(code == 1 and "mode roleplay starts roleplay.core, which is not in" in out, "--mode names the mode's resources that are missing")

# The drive judge shared by online.street, the jobs and online.business is one file, copied (a resource requires only its own).
judges = [repo / "server" / "examples" / r / "judge.lua" for r in ("online.street", "online.jobs.taxi", "online.jobs.courier", "online.business")]
check(len({j.read_bytes() for j in judges}) == 1, "judge.lua is identical in online.street, the jobs and online.business")
# The same for the press-E helper and the look of the pages (street edits both; copies are found, so a new one is checked too).
for name, least in (("prompt.lua", 4), ("menu.css", 3)):
    copies = [f for f in (repo / "server" / "examples").rglob(name) if name == "menu.css" or "msix.interact" in f.read_text(encoding="utf-8")]
    texts = {f.read_bytes().replace(b"\r\n", b"\n") for f in copies}
    check(len(copies) >= least and len(texts) == 1, f"{name} is identical in its {len(copies)} copies")

# Every example with tests passes them. Four check what the game lists hold, so they wait until the lists are filled.
lists = {"online.city": repo / "tools/creator/people.txt", "online.creator": repo / "tools/creator/people.txt",
         "online.furniture": repo / "tools/furniture/make_catalogue.py", "online.robberies": repo / "tools/data/robbery-places-table.py"}
def filled(path):
    return path.exists() and any(line.strip() and not line.startswith("#") for line in path.read_text(encoding="utf-8").splitlines())
for example in sorted((repo / "server" / "examples").iterdir()):
    if example.name in lists and not filled(lists[example.name]):
        print(f"[skip] example {example.name}: the game lists are empty (tools/gamedata/README.md)", flush=True)
    elif (example / "test.lua").exists():
        code, out = tool("--test-resource", example)
        last = [l for l in out.splitlines() if l.startswith("SUMMARY")]
        check(code == 0, f"example {example.name}: {last[-1] if last else out.strip()[-300:]}")


# ---- live server -----------------------------------------------------------------------------------

class Server:
    def __init__(self, root):
        self.root = root
        self.stop_file = ".sixm-stop-" + secrets.token_hex(16)
        args = [str(server), "--data", str(root), "--bind", "127.0.0.1", "--port", "0", "--console", "1", "--diagnostics-ms", "0"]
        if os.name == "nt":
            args += ["--stop-file", self.stop_file]
        self.proc = subprocess.Popen(args, cwd=root, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                     text=True, encoding="utf-8", errors="replace", bufsize=1)
        self.lines = queue.Queue()
        self.log, self.rows = [], []
        threading.Thread(target=self._pump, daemon=True).start()
        self.wait(lambda r: r.get("event") == "listen", 60, "listening")

    def _pump(self):
        for line in self.proc.stdout:
            self.log.append(line.rstrip("\n"))
            if line.startswith("{"):
                try:
                    row = json.loads(line)
                    self.rows.append(row)
                    self.lines.put(row)
                except json.JSONDecodeError:
                    pass
        self.lines.put(None)

    def wait(self, match, seconds, what):
        if any(match(r) for r in list(self.rows)):
            return next(r for r in list(self.rows) if match(r))
        end = time.time() + seconds
        while time.time() < end:
            try:
                row = self.lines.get(timeout=max(0.05, end - time.time()))
            except queue.Empty:
                break
            if row is None:
                break
            if match(row):
                return row
        raise AssertionError(f"timed out waiting for {what}; log:\n" + "\n".join(self.log[-30:]))

    def command(self, line):
        self.rows = [r for r in self.rows if r.get("event") != "console"]
        self.proc.stdin.write(line + "\n")
        self.proc.stdin.flush()
        return self.wait(lambda r: r.get("event") == "console", 20, f"console reply to {line!r}")

    def stop(self):
        if os.name == "nt":
            (self.root / self.stop_file).write_text("")
        else:
            self.proc.send_signal(signal.SIGINT)
        try:
            return self.proc.wait(timeout=20)
        except subprocess.TimeoutExpired:
            self.proc.kill()
            return None


def world(official=False, grants=""):
    root = Path(tempfile.mkdtemp(prefix="sixm-dev-tools-world-"))
    shutil.copytree(repo / "server" / "data", root, dirs_exist_ok=True)
    gameplay = root / "gameplay.toml"
    text = gameplay.read_text().replace("[grants]", "[grants]\n" + grants, 1)
    if official:
        text += '\n[online]\nrealm = "official"\n'
    gameplay.write_text(text)
    return root


def write(root, rid, main, permissions=None):
    folder = root / "resources" / rid
    folder.mkdir(parents=True, exist_ok=True)
    perms = "" if permissions is None else "permissions = [" + ", ".join(f'"{p}"' for p in permissions) + "]\n"
    (folder / "resource.toml").write_text(f'[resource]\nid = "{rid}"\nversion = "1.2.3"\nscripts = ["main.lua"]\n{perms}')
    (folder / "main.lua").write_text(main)


root = world(grants='"test.allowed" = ["commands.register", "sixm.players.permissions"]\n')
write(root, "test.greedy", 'msix.log.info("greedy up")\n', ["store", "commands.register"])
write(root, "test.allowed", '''
msix.commands.register("allowed-probe", "", function(args)
  local ok, err = pcall(msix.players.allowed, {session = "nobody", permission = "Bad Name"})
  return {unknown = msix.players.allowed({session = "no-such-session", permission = "acme.shop.admin"}), invalid = tostring(err)}
end)
''', ["commands.register", "sixm.players.permissions"])
s = Server(root)
try:
    s.wait(lambda r: r.get("event") == "gameplay_ready", 60, "gameplay ready")
    row = s.wait(lambda r: r.get("event") == "resource_permissions_missing" and r.get("resource") == "test.greedy", 5, "missing grants")
    check("'store', 'commands.register'" in row["message"] and '[grants] "test.greedy" = ["store", "commands.register"]' in row["message"],
          "the server warns at start about permissions requested and not granted, with the fix")
    r = s.command("resource info test.greedy")
    check(r["ok"] and "test.greedy 1.2.3: started" in r["output"].lower() and "not granted" in r["output"], "resource info shows state, version and missing grants")
    r = s.command("resource info test.nothing")
    check(not r["ok"] and "unknown resource" in r["output"], "resource info of an unknown id fails")
    r = s.command("script allowed-probe")
    check(r["ok"] and '"unknown":false' in r["output"].replace(" ", "") and "permission is 1-64" in r["output"],
          f"msix.players.allowed: false for an unknown session, refuses a bad permission name: {r['output'][:200]}")

    r = s.command("resource watch on")
    check(r["ok"] and "on" in r["output"], "resource watch on")
    write(root, "test.watched", 'msix.log.info("watched v1")\n')
    s.command("resource ensure test.watched")
    s.wait(lambda r: r.get("event") == "resource_log" and r.get("resource") == "test.watched" and "watched v1" in r.get("message", ""), 10, "v1")
    time.sleep(0.8)  # the watcher picks the new resource up on its next poll
    (root / "resources" / "test.watched" / "main.lua").write_text('msix.log.info("watched v2")\n')
    row = s.wait(lambda r: r.get("event") == "resource_reload" and r.get("resource") == "test.watched", 15, "reload after a save")
    check(row["ok"], "a saved file restarts the running resource")
    s.wait(lambda r: r.get("event") == "resource_log" and r.get("resource") == "test.watched" and "watched v2" in r.get("message", ""), 10, "v2")
    check(True, "the restart runs the saved script")
    s.rows.clear()
    (root / "resources" / "test.watched" / "main.lua").write_text('msix.log.info("watched v3"\n')
    row = s.wait(lambda r: r.get("event") == "resource_reload" and r.get("resource") == "test.watched", 15, "reload of a broken file")
    check(not row["ok"] and "main.lua:" in row["message"], f"a syntax error is reported with file and line: {row['message'][:160]}")
    s.rows.clear()
    (root / "resources" / "test.watched" / "main.lua").write_text('msix.log.info("watched v4")\n')
    row = s.wait(lambda r: r.get("event") == "resource_reload" and r.get("resource") == "test.watched", 15, "reload after the fix")
    check(row["ok"], "the fixed file is loaded on the next save")
    r = s.command("resource watch off")
    check(r["ok"] and "off" in r["output"], "resource watch off")
    r = s.command("help")
    check("resource watch" in r["output"] and "resource info" in r["output"], "help lists resource watch and resource info")
finally:
    code = s.stop()
check(code == 0, f"server stopped (exit code {code})")

# A player runs an allowed resource command from the chat: "/greet there" (the '/' line the operator
# commands do not know). A stand-in client logs in with a development login.
client = server.with_name("sixm-client.exe" if os.name == "nt" else "sixm-client")
root = world(grants='"test.chat" = ["commands.register"]\n')
gameplay = root / "gameplay.toml"
gameplay.write_text(gameplay.read_text().replace("allowed = [", 'allowed = ["greet", ', 1))
write(root, "test.chat", 'msix.commands.register("greet", "", function(args) return "hello " .. (args[2] or "?") .. " from " .. args[1] end)\n',
      ["commands.register"])
s = Server(root)
try:
    port = s.wait(lambda r: r.get("event") == "listen", 5, "port")["port"]
    lines = ['pause 3000', 'ui {"id":1,"method":"online.chat.send","params":{"text":"/greet there"}}',
             'ui {"id":2,"method":"online.chat.send","params":{"text":"/nothing-here"}}']
    (root / "alice.commands").write_text("\n".join(lines) + "\n")
    p = subprocess.run([str(client), "--port", str(port), "--login", "synthetic:alice", "--commands-file", str(root / "alice.commands"),
                        "--duration-ms", "9000"], capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=60)
    replies = {}
    for line in p.stdout.splitlines():
        if line.startswith("{") and '"event":"result"' in line:
            text = json.loads(line).get("text", "")
            if text.startswith("{"):
                reply = json.loads(text)
                replies[reply.get("id")] = reply
    greet = replies.get(1, {})
    check(greet.get("ok") and greet.get("result", {}).get("command") and greet["result"]["result"].startswith("hello there from "),
          f"/greet in the chat runs the allowed resource command with the player's session: {greet}")
    nothing = replies.get(2, {})
    check(not nothing.get("ok", True) and "Unknown command /nothing-here" in nothing.get("message", ""), f"an unknown /command stays refused: {nothing}")
finally:
    s.stop()

root = world(official=True)
s = Server(root)
try:
    r = s.command("resource watch on")
    check(not r["ok"] and "official realm" in r["output"], "an official realm refuses resource watch")
finally:
    s.stop()

shutil.rmtree(work, ignore_errors=True)
print("dev-tools:", "PASSED" if not failures else f"{failures} FAILED", flush=True)
sys.exit(1 if failures else 0)
