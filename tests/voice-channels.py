#!/usr/bin/env python3
"""msix.voice on a real server (server/voice_channels.hpp, docs/developers/VOICE_CHANNELS.md) with stand-in players and synthetic
sound: a channel reaches its member in another instance and nobody beside the speaker, a call ends when one leaves, an older
client is in neither and hears people nearby as before, and a stopped resource leaves no channel. No microphone, no speakers.

  python tests/voice-channels.py <sixm-server> <sixm-client>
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
RIGHTS = ["commands.register", "instances.manage", "sixm.voice"]
PROBE = '''
local v, who = msix.voice, {}
local function cmd(name, fn) msix.commands.register(name, name .. " <session>", fn) end
local function bad(fn, q) return not pcall(fn, q) end
local early = {}
msix.on("session.character_activated", function(e)  -- where a script puts people back: it must work this early
  early[e.session] = v.join({session = e.session, channel = "hall"}) and v.leave({session = e.session, channel = "hall"})
end)
cmd("iam", function(a)
  who[a[2]] = a[1]
  if a[2] == "bob" then
    msix.instances.place({character_id = msix.resources.call("gameplay.characters", "character_of", a[1]), instance = "cellar"})
  end
  return "hello " .. a[2]
end)
cmd("setup", function()
  local a, b, d, e = who.alice, who.bob, who.dave, who.eve
  local joined = v.join({session = a, channel = "police"}) and v.join({session = b, channel = "police"})
  local old = v.join({session = d, channel = "police"}) or v.call({a = d, b = who.carol})
  local call = v.call({a = e, b = b})
  local twice = v.call({a = e, b = who.carol}) or v.call({a = a, b = a})
  local s, t, o = v.status({session = a}), v.status({session = b}), v.status({session = d})
  return string.format("early=%s joined=%s old=%s call=%s twice=%s alice=%s:%d:%s bob=%s dave=%s:%d stranger=%s:%s refused=%s", tostring(early[a] and early[b] and not early[d]), tostring(joined), tostring(old),
    tostring(call), tostring(twice), tostring(s.supported), #s.channels, s.talks_to, tostring(t.call == e), tostring(o.supported), #o.channels,
    tostring(v.join({session = "999", channel = "police"})), tostring(v.status({session = "999"})),
    tostring(bad(v.join, {session = a, channel = "proximity"}) and bad(v.join, {session = a, channel = "a b"}) and bad(v.join, {channel = "police"}) and
      bad(v.talk_to, {session = a}) and bad(v.call, {a = a})))
end)
cmd("hush", function(a) return "hush " .. tostring(v.talk_to({session = a[1], channel = "proximity"})) end)
cmd("again", function(a) return "again " .. tostring(v.talk_to({session = a[1], channel = "police"})) end)
for _, name in ipairs({"voice.talk_start", "voice.talk_stop", "voice.call_ended"}) do
  msix.on(name, function(e)
    local function named(s) for n, x in pairs(who) do if x == s then return n end end end
    local pair = e.a and {named(e.a), named(e.b)} or {named(e.session)}
    table.sort(pair)
    msix.log.info("heard", name, table.concat(pair, "+"), e.channel or e.reason, e.resource)
  end)
end
'''


def check(ok, what):
    global failures
    print(("[ ok ] " if ok else "[FAIL] ") + what, flush=True)
    failures += 0 if ok else 1


root = Path(tempfile.mkdtemp(prefix="sixm-voice-"))
shutil.copytree(repo / "server/data/resources", root / "resources")
shutil.copy(repo / "server/data/runtime-capabilities.json", root / "runtime-capabilities.json")
shutil.copy(repo / "server/data/server.toml", root / "server.toml")
(root / "gameplay.toml").write_text(f'''[gameplay]
server_id = "voice-channels"
database = "state/gameplay.db"
authentication = "synthetic"
appearance_file = "runtime-capabilities.json"
[player_commands]
allowed = ["iam", "setup", "hush", "again"]
[grants]
"gameplay.characters" = ["sessions.read", "sessions.manage", "characters.manage", "characters.data", "commands.register"]
"probe.voice" = {json.dumps(RIGHTS)}
''')
probe = root / "resources/probe.voice"
probe.mkdir()
(probe / "resource.toml").write_text(f'''[resource]
id = "probe.voice"
version = "1.0.0"
scripts = ["main.lua"]
permissions = {json.dumps(RIGHTS)}
[dependencies]
"gameplay.characters" = "^2.0"
''')
(probe / "main.lua").write_text(PROBE)
# Alice holds the radio key all the time; Dave (a client from before channels) and Eve speak with an open microphone.
players = {
    "bob": (["iam bob"], ["--voice-mode", "ptt"], 12000),  # alone in another instance before anybody else is there
    "carol": (["iam carol"], ["--voice-mode", "ptt"], 16000),
    "dave": (["iam dave"], ["--voice-mode", "open", "--voice-tone", "650", "--voice-channels", "0"], 16000),
    "eve": (["iam eve"], ["--voice-mode", "open", "--voice-tone", "850"], 16000),
    "alice": (["iam alice", "pause 1500", "setup", "pause 7000", "hush", "pause 1200", "again"],
              ["--voice-mode", "ptt", "--voice-radio", "1", "--voice-tone", "450"], 16000),
}
log = open(root / "log.txt", "w+", encoding="utf-8")
p = subprocess.Popen([str(server), "--data", str(root), "--bind", "127.0.0.1", "--port", "0", "--diagnostics-ms", "0", "--console", "1", "--voice", "1"],
                     cwd=root, stdin=subprocess.PIPE, stdout=log, stderr=subprocess.STDOUT)
said = lambda: (root / "log.txt").read_text(encoding="utf-8", errors="replace")
try:
    port, end = None, time.time() + 60
    while not port and time.time() < end:
        for line in said().splitlines():
            if '"event":"listen"' in line:
                port = json.loads(line)["port"]
        time.sleep(0.1)
    running = {}
    out = lambda who: (root / f"{who}.txt").read_text(encoding="utf-8", errors="replace")
    for who, (lines, options, ms) in players.items():
        (root / f"{who}.cmd").write_text("\n".join(["pause 1500", *lines]) + "\n")
        running[who] = subprocess.Popen(
            [str(client), "--port", str(port), "--login", f"synthetic:{who}", "--commands-file", str(root / f"{who}.cmd"), "--duration-ms", str(ms),
             "--voice", "1", "--voice-backend", "mock", "--voice-settings", str(root / f"{who}.cfg"), *options,
             "--voice-listen", "450", "--voice-listen", "650", "--voice-listen", "850"], stdout=open(root / f"{who}.txt", "w"))
        end = time.time() + 20
        while who == "bob" and "hello bob" not in out(who) and time.time() < end:
            time.sleep(0.1)
        time.sleep(0.2)
    end = time.time() + 40
    while "again true" not in out("alice") and time.time() < end and running["alice"].poll() is None:
        time.sleep(0.1)
    time.sleep(1.2)
    p.stdin.write(b"resource stop probe.voice\n")
    p.stdin.flush()
    for c in running.values():
        c.wait(60)
    rows = {who: [json.loads(l) for l in out(who).splitlines() if l.startswith("{")] for who in players}
    one = lambda who, event: next((r for r in rows[who] if r.get("event") == event), {})
    tone = {who: {t["hz"]: t["rms"] for t in one(who, "voice_audio").get("tones", [])} for who in players}
    entity = {who: {str(r["player"]) for r in rows[who] if r.get("event") == "voice_rx"} for who in players}
    heard = [json.loads(l)["message"].split("\t") for l in said().splitlines() if '"resource_log"' in l and '"probe.voice"' in l]
    heard = [" ".join(h[1:]) for h in heard if h[0] == "heard"]
    if "-v" in sys.argv:
        print(tone, entity, heard, *[r.get("text") for r in rows["alice"] if r.get("text")], sep="\n")
    texts = [r.get("text", "") for r in rows["alice"]]
    want = "early=true joined=true old=false call=true twice=false alice=true:1:police bob=true dave=false:0 stranger=false:nil refused=true"
    check(any(want in t for t in texts), f"join, call, status and what is refused: {[t for t in texts if 'joined=' in t]}")
    check(tone["bob"][450] > 0.02, f"the channel's member hears Alice in another instance: {tone['bob']}")
    check(tone["bob"][850] > 0.02, f"and Eve, who called him: {tone['bob']}")
    check(tone["bob"][650] < 0.01, f"but not Dave, who is somewhere else: {tone['bob']}")
    check(all(tone[w][450] < 0.01 for w in ("carol", "dave", "eve")) and tone["carol"][650] > 0.02 and tone["dave"][850] > 0.02,
          f"beside Alice nobody hears the radio, and everybody hears the voices nearby, the older client too: {tone}")
    check(len(entity["carol"]) == 2 and len(entity["dave"]) == 1 and len(entity["eve"]) == 1,
          f"not one record of Alice's voice reaches a player outside the channel: {entity}")
    tx = [(r["talking"], r.get("radio", False)) for r in rows["alice"] if r.get("event") == "voice_tx"]
    check(tx == [(True, True), (False, False), (True, True), (False, False)], f"Alice's radio key works while she has a channel to speak into: {tx}")
    check(heard[:1] == ["voice.talk_start alice police probe.voice"] and "voice.call_ended bob+eve left probe.voice" in heard and
          heard[-2:] == ["voice.talk_stop alice police probe.voice", "voice.talk_start alice police probe.voice"], f"the script hears of it: {heard}")
finally:
    p.kill()
    p.wait()
    log.close()
    if failures:
        print(said()[-3000:])
    shutil.rmtree(root, ignore_errors=True)
print("voice channels:", "passed" if not failures else f"{failures} FAILED")
sys.exit(1 if failures else 0)
