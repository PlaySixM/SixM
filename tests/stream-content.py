"""Server-sent game content (docs/developers/STREAM_CONTENT.md): sounds, textures and models a resource sends players.

Checks, with a real server and client:
  - a resource's [client] stream folder is checked and offered: sound, texture, model; the status reply lists it;
  - folders with a damaged sound or a raw game file are refused with the reason, the resource still runs;
  - with --stream-consent all the player gets every file byte for byte, checked twice (hash and kind);
  - a second visit downloads nothing (the cache, by hash);
  - with --stream-consent required only the required files come; with none (the default) the client does not ask at all;
  - a damaged file in the player's cache is noticed and downloaded again;
  - a restarted resource offers its changed files to a player already in the server;
  - a server with [stream] off offers nothing, even to a client that agreed;
  - a client without a content cache joins as before;
  - msix.sound.play: the player's client plays the server's sound in its own mixer (mock audio hears the 440 Hz tone);
    a sound far away with to = "near" is not sent; --stream-sounds 0 plays nothing; no grant, no sounds;
  - --check-resources reports the same stream problems.

  - with a session folder and sixm-compile: the PNG becomes a texture dictionary the game module can read
    (session.txt names it with its SHA-256; sixm-compile info reads it back); a second visit builds nothing;

  python tests/stream-content.py <sixm-server> <sixm-client> <stream-tests> [<sixm-compile>]
"""
import hashlib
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
tests = Path(sys.argv[3]).resolve()
compiler = Path(sys.argv[4]).resolve() if len(sys.argv) > 4 and sys.argv[4] else None
repo = Path(__file__).resolve().parents[1]
failures = 0


def check(ok, what):
    global failures
    print(("[ ok ] " if ok else "[FAIL] ") + what, flush=True)
    failures += 0 if ok else 1


root = Path(tempfile.mkdtemp(prefix="sixm-stream-"))
files = root / "files"
subprocess.run([str(tests), "make-files", str(files)], check=True, capture_output=True)
shutil.copytree(repo / "server" / "data" / "resources", root / "resources")
for name in ["runtime-capabilities.json", "appearance-catalogue.larp.json", "server.toml"]:
    shutil.copy(repo / "server" / "data" / name, root / name)
base_toml = ('[gameplay]\nserver_id = "sixm-stream-test"\ndatabase = "state/gameplay.db"\nauthentication = "synthetic"\n'
             'appearance_file = "runtime-capabilities.json"\n')
(root / "gameplay.toml").write_text(base_toml + '\n[stream]\nenabled = true\n\n[player_commands]\nallowed = ["character-create", "character-select"]\n\n'
                                  '[grants]\n"test.horn" = ["sixm.sound"]\n"gameplay.characters" = ["sessions.read", "sessions.manage", '
                                  '"characters.manage", "characters.data", "commands.register"]\n')


def resource(rid, stream_files, stream_toml=None, lua=None, permissions=""):
    d = root / "resources" / rid
    (d / "stream").mkdir(parents=True)
    (d / "resource.toml").write_text(f'[resource]\nid = "{rid}"\nversion = "1.0.0"\nscripts = ["main.lua"]\n{permissions}\n[client]\nstream = "stream"\n')
    (d / "main.lua").write_text(lua or f'msix.log.info("{rid} up")\n')
    for rel, src in stream_files.items():
        (d / "stream" / rel).parent.mkdir(parents=True, exist_ok=True)
        (d / "stream" / rel).write_bytes(src if isinstance(src, bytes) else (files / src).read_bytes())
    if stream_toml:
        (d / "stream" / "stream.toml").write_text(stream_toml)
    return d


shop = resource("test.stream", {"sounds/horn.opus": "tone.opus", "signs/open.png": "sign.png", "models/cube.sxm": "cube.sxm"},
                '[sounds]\nrequired = true\n\n[[texture]]\ndictionary = "test_stream_signs"\nfiles = ["signs/open.png"]\n\n'
                '[[model]]\nname = "test_stream_cube"\nfile = "models/cube.sxm"\ndonor = "prop_bin_01a"\n')
resource("test.badsound", {"broken.opus": "broken.opus"})
resource("test.raw", {"car.ztd": b"RSC8\x00\x00\x00\x00"})
# Plays its horn for everyone every second, and a far one only for players near it (nobody).
resource("test.horn", {"horn.opus": "tone.opus"}, None,
         'msix.timer.every(1000, function()\n'
         '  local ok, id = pcall(msix.sound.play, {name = "horn", to = "all", volume = 1})\n'
         '  msix.log.info("horn " .. tostring(ok) .. " " .. tostring(id))\n'
         '  local ok2, why = pcall(msix.sound.play, {name = "horn", to = "near", at = {x = 90000, y = 90000, z = 0}, range = 20})\n'
         '  local ok3, why3 = pcall(msix.sound.play, {name = "nope", to = "all"})\n'
         '  msix.log.info("missing " .. tostring(ok3) .. " " .. tostring(why3))\n'
         'end)\n', permissions='permissions = ["sixm.sound"]\n')
resource("test.nogrant", {"beep.opus": "tone.opus"}, None,
         'msix.timer.every(1000, function()\n'
         '  local ok, why = pcall(msix.sound.play, {name = "beep", to = "all"})\n'
         '  msix.log.info("nogrant " .. tostring(ok) .. " " .. tostring(why))\n'
         'end)\n', permissions='permissions = ["sixm.sound"]\n')


class Server:
    def __init__(self):
        self.port = 31000 + (int(time.time() * 1000) % 90)
        self.proc = subprocess.Popen([str(server), "--data", str(root), "--port", str(self.port), "--diagnostics-ms", "0", "--console", "1"],
                                     cwd=root, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                                     encoding="utf-8", errors="replace", bufsize=1)
        self.rows = []
        threading.Thread(target=self._pump, daemon=True).start()
        end = time.time() + 60
        while time.time() < end and not any(r.get("event") == "listen" for r in self.rows):
            time.sleep(0.1)

    def _pump(self):
        for line in self.proc.stdout:
            if line.startswith("{"):
                try:
                    self.rows.append(json.loads(line))
                except json.JSONDecodeError:
                    pass

    def command(self, line):
        self.proc.stdin.write(line + "\n")
        self.proc.stdin.flush()

    def stop(self):
        try:
            self.proc.stdin.close()
        except OSError:
            pass
        self.proc.terminate()
        self.proc.wait(timeout=20)


def play(srv, cache, consent=None, seconds=8, during=None, extra=()):
    args = [str(client), "--port", str(srv.port), "--login", "synthetic:alice", "--duration-ms", str(seconds * 1000)]
    if cache:
        args += ["--content-cache", str(cache)]
    if consent:
        args += ["--stream-consent", consent]
    proc = subprocess.Popen([*args, *extra], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, encoding="utf-8", errors="replace")
    if during:
        threading.Timer(4, during).start()
    out, _ = proc.communicate(timeout=seconds + 60)
    return [json.loads(l) for l in out.splitlines() if l.startswith("{")], out


def events(rows, name):
    return [r for r in rows if r.get("event") == name]


def cached(cache, data):
    h = hashlib.sha256(data).hexdigest()
    p = cache / "blobs" / h[:2] / h
    return p.exists() and p.read_bytes() == data


srv = Server()
try:
    refused = {r["resource"]: r["error"] for r in events(srv.rows, "stream_refused")}
    check("test.badsound" in refused and "Ogg Opus" in refused["test.badsound"], f"a damaged sound is refused: {refused.get('test.badsound')}")
    check("test.raw" in refused and "game files are never sent" in refused["test.raw"], f"a raw game file is refused: {refused.get('test.raw')}")
    offer = next(iter(events(srv.rows, "stream")), {})
    check(offer.get("files") == 5 and offer.get("sounds") == 3 and offer.get("textures") == 1 and offer.get("models") == 1,
          f"the server offers the valid resources' five files: {offer}")
    check(any(r.get("event") == "resource_log" and r.get("resource") == "test.badsound" and "up" in r.get("message", "") for r in srv.rows),
          "a resource whose stream folder is refused still runs")

    cache = root / "player-cache"
    rows, out = play(srv, cache, "all")
    offers, manifest, ready = events(rows, "stream_offer"), events(rows, "stream_manifest"), events(rows, "stream_ready")
    check(offers and offers[0].get("files") == 5 and offers[0].get("consent") == "all", f"the client sees the offer: {offers[:1]}")
    check(manifest and manifest[0].get("to_download") == 3, f"first visit: three different files to download (the sounds are one file): {manifest[:1]}")
    ok_files = {r["path"] for r in events(rows, "stream_file") if r.get("state") == "ready"}
    check(ok_files == {"sounds/horn.opus", "signs/open.png", "models/cube.sxm", "horn.opus", "beep.opus"},
          f"every file arrives and passes its checks: {sorted(ok_files)}")
    check(ready and ready[0].get("files") == 5 and ready[0].get("sounds") == 3, f"stream_ready: {ready[:1]}")
    check(all(cached(cache, (files / n).read_bytes()) for n in ["tone.opus", "sign.png", "cube.sxm"]), "every file is in the cache byte for byte")

    approval = f"{offers[0]['digest']}.{offers[0]['bytes']}.{offers[0]['required_bytes']}.3.1.1"
    for invalid in ("0" * 64 + approval[64:], approval[:64] + ".1.0.3.1.1"):
        rows, _ = play(srv, cache, "all", seconds=3, extra=("--stream-approval", invalid))
        check(events(rows, "stream_refused") and not events(rows, "stream_file") and not events(rows, "stream_ready")
              and events(rows, "active"), "changed digest or understated bytes cannot use the cache or kick the player")
    rows, _ = play(srv, cache, "all", seconds=5, extra=("--stream-approval", approval))
    manifest = events(rows, "stream_manifest")
    check(manifest and manifest[0].get("to_download") == 0 and events(rows, "stream_ready"), f"second visit: nothing downloaded: {manifest[:1]}")

    req_cache = root / "required-cache"
    rows, _ = play(srv, req_cache, "required", seconds=6)
    manifest = events(rows, "stream_manifest")
    ok_files = {r["path"] for r in events(rows, "stream_file") if r.get("state") == "ready"}
    check(manifest and manifest[0].get("to_download") == 1 and manifest[0].get("skipped") == 4 and ok_files == {"sounds/horn.opus"},
          f"consent 'required': only the required sound: {manifest[:1]} {sorted(ok_files)}")

    rows, _ = play(srv, root / "none-cache", None, seconds=5)
    check(any(r.get("event") == "active" for r in rows) and not any(r.get("event", "").startswith("stream") for r in rows),
          "no consent: the client does not ask for stream content and joins as before")

    # A damaged cached file is noticed and downloaded again.
    png = (files / "sign.png").read_bytes()
    h = hashlib.sha256(png).hexdigest()
    (cache / "blobs" / h[:2] / h).write_bytes(b"damaged")
    rows, _ = play(srv, cache, "all", seconds=6)
    manifest = events(rows, "stream_manifest")
    check(manifest and manifest[0].get("to_download") == 1 and cached(cache, png), f"a damaged cached file is downloaded again: {manifest[:1]}")

    # A changed sound reaches a player already in the server when its resource restarts.
    new_tone = (files / "tone.opus").read_bytes()
    def change():
        # Same packets, another serial number: a different, valid file.
        data = bytearray(new_tone)
        (shop / "stream" / "sounds" / "horn.opus").write_bytes(bytes(data))
        (shop / "stream" / "sounds" / "horn2.opus").write_bytes(bytes(data))
        srv.command("resource restart test.stream")
    rows, _ = play(srv, cache, "all", seconds=12, during=change)
    offers = events(rows, "stream_offer")
    sounds = {r["path"] for r in events(rows, "stream_file") if r.get("state") == "ready" and r.get("kind") == "sound"}
    check(len(offers) >= 2 and "sounds/horn2.opus" in sounds, f"a restarted resource offers its new sound to a player in the server ({len(offers)} offers, {sorted(sounds)})")

    rows, _ = play(srv, None, None, seconds=5)
    check(any(r.get("event") == "active" for r in rows) and not any(r.get("event", "").startswith(("stream", "content")) for r in rows),
          "a client without a content cache joins and gets nothing")

    # Server sounds: the client's own mixer plays them (the mock audio output measures the 440 Hz tone).
    # A player in the world (a character): sounds go to active sessions.
    mock = ["--voice", "1", "--voice-backend", "mock", "--voice-listen", "440", "--voice-listen", "1000",
            "--commands", "character-create Alice;character-select Alice"]
    rows, out = play(srv, cache, "all", seconds=8, extra=mock)
    plays = [r for r in events(rows, "sound_play") if r.get("ok")]
    audio = next(iter(events(rows, "voice_audio")), {})
    tones = {t["hz"]: t["rms"] for t in audio.get("tones", [])}
    stats = next(iter(events(rows, "sound_stats")), {})
    check(len(plays) >= 3 and all(r.get("resource") == "test.horn" and r.get("name") == "horn" for r in plays),
          f"the horn plays every second for the player ({len(plays)} plays)")
    check(tones.get(440, 0) > 0.01 and tones.get(440, 0) > 5 * tones.get(1000, 0),
          f"the mixer outputs the 440 Hz tone, not other noise: {tones}")
    check(stats.get("started", 0) >= 3 and stats.get("decode_errors") == 0, f"sound_stats: {stats}")
    logs = [r.get("message", "") for r in srv.rows if r.get("event") == "resource_log"]
    check(any("missing false" in m and "sends no sound" in m for m in logs), "an unknown sound name is refused with the reason")
    check(any(m.startswith("nogrant false") and "sixm.sound" in m for m in logs), "a resource without the sixm.sound grant cannot play sounds")
    check(not any(r.get("positional") for r in plays), "the far sound with to = \"near\" reached nobody")

    rows, _ = play(srv, cache, "all", seconds=5, extra=mock + ["--stream-sounds", "0"])
    check(not events(rows, "sound_play"), "--stream-sounds 0: the player hears no server sounds")

    # Game files: the texture becomes a dictionary in the session folder the game module reads.
    if compiler and compiler.exists():
        session = root / "session"
        stage = ["--stream-stage", str(session), "--stream-compiler", str(compiler)]
        rows, _ = play(srv, cache, "all", seconds=10, extra=stage)
        builds = events(rows, "stream_build")
        ztd = next((r for r in builds if r.get("target") == "test_stream_signs"), {})
        check(ztd.get("state") == "ready" and ztd.get("textures") == 1, f"the dictionary is built: {builds}")
        cube = next((r for r in builds if r.get("kind") == "model"), {})
        check(cube.get("state") == "failed" and "prop_bin_01a" in cube.get("error", ""),
              f"a model on a donor this SixM does not know is refused with the reason: {cube}")
        listed = (session / "session.txt").read_text().splitlines() if (session / "session.txt").exists() else []
        built = session / "test_stream_signs.ztd"
        ok = len(listed) == 2 and listed[0] == "sixm.stream-session.v1" and built.exists() and \
            listed[1] == hashlib.sha256(built.read_bytes()).hexdigest() + " 0 test_stream_signs.ztd"
        check(ok, f"session.txt lists the dictionary with its SHA-256: {listed}")
        info = subprocess.run([str(compiler), "info", str(built)], capture_output=True, text=True)
        check(info.returncode == 0 and "open (" in info.stdout and "64x32 dxgi 71" in info.stdout and "0x1f03" in info.stdout,
              f"sixm-compile reads the dictionary back: {info.stdout.strip()[:200]}")
        # Replacement on a "stock" dictionary (the one just built stands in for the game's): a texture it has is replaced at
        # its own size and format, a new one is added, the dictionary keeps its row words.
        body = built.read_bytes()
        v_words, p_words = int.from_bytes(body[8:12], "little"), int.from_bytes(body[12:16], "little")
        base = root / "stock-body.bin"
        base.write_bytes(body[16:])
        rgba = root / "red-40x40.rgba"
        rgba.write_bytes(bytes([255, 0, 0, 255]) * 1600)
        replaced = root / "replaced.ztd"
        made = subprocess.run([str(compiler), "ztd", "--base", str(base), "--base-words", f"{v_words:#x},{p_words:#x}", "--out", str(replaced),
                               f"open={40}x{40}:{rgba}", f"extra={40}x{40}:{rgba}"], capture_output=True, text=True)
        back = subprocess.run([str(compiler), "info", str(replaced)], capture_output=True, text=True)
        check(made.returncode == 0 and "open replaced 64x32" in made.stdout and "extra added 32x32" in made.stdout and
              "open (" in back.stdout and "extra (" in back.stdout and "64x32 dxgi 71" in back.stdout,
              f"a stock dictionary's texture is replaced at its own shape, a new one added: {made.stdout.strip()[:160]} {made.stderr.strip()[:160]}")
        rows, _ = play(srv, cache, "all", seconds=6, extra=stage)
        again = next((r for r in events(rows, "stream_build") if r.get("target") == "test_stream_signs"), {})
        check(again.get("state") == "ready" and (root / "player-cache" / "built").exists(), "a second visit takes the built dictionary from the cache")
        original = built.read_bytes()
        # Corrupt the dictionary actually used by this session, even if a
        # previous offer left another dictionary in the cache.
        dictionary, = [p for p in (cache / "built").glob("*.ztd") if p.read_bytes() == original]
        dictionary.write_bytes(b"damaged dictionary")
        rows, output = play(srv, cache, "all", seconds=6, extra=stage)
        restored = dictionary.exists() and dictionary.read_bytes() == original
        receipt = Path(str(dictionary) + ".ok")
        valid = receipt.exists() and receipt.read_text().strip() == hashlib.sha256(original).hexdigest()
        sessions = events(rows, "stream_session")
        published = sessions and sessions[-1].get("files") == 1 and built.read_bytes() == original
        check(restored and valid and published,
              "a corrupt compiled dictionary is rebuilt before use" +
              ("" if restored and valid and published else
               f": restored={restored}, receipt={valid}, sessions={sessions}, builds={events(rows, 'stream_build')}, tail={output[-400:]}"))
        # A changed texture while the game still has the old dictionary: never written over, the old one stays listed.
        listed_before = (session / "session.txt").read_text()
        bytes_before = built.read_bytes()
        # Another valid PNG in place of open.png.
        (shop / "stream" / "signs" / "open.png").write_bytes((repo / "tests" / "fixtures" / "stream" / "rgba-37x23.png").read_bytes())
        srv.command("resource restart test.stream")
        time.sleep(2)
        rows, _ = play(srv, cache, "all", seconds=8, extra=stage)
        sticky = next((r for r in events(rows, "stream_build") if r.get("target") == "test_stream_signs"), {})
        check(sticky.get("state") == "sticky" and built.read_bytes() == bytes_before and (session / "session.txt").read_text() == listed_before,
              f"a changed dictionary the game already has is not written over (sticky until a restart): {sticky}")
    else:
        print("[skip] no sixm-compile: game files not checked")
finally:
    srv.stop()

# [stream] off: nothing offered, the capability is not granted.
(root / "gameplay.toml").write_text(base_toml)
srv = Server()
try:
    check(not events(srv.rows, "stream") and not events(srv.rows, "stream_refused"), "[stream] off: the server reads no stream folder")
    rows, _ = play(srv, root / "off-cache", "all", seconds=8)
    check(any(r.get("event") == "active" for r in rows) and not events(rows, "stream_offer"), "[stream] off: an agreeing client gets no offer")
finally:
    srv.stop()

code = subprocess.run([str(server), "--check-resources", str(root / "resources")], capture_output=True, text=True, encoding="utf-8", errors="replace")
text = code.stdout
check(code.returncode == 1 and "test.badsound: [client] stream" in text and "test.raw: [client] stream" in text and "test.stream: [client]" not in text,
      f"--check-resources reports the stream problems: {[l for l in text.splitlines() if 'stream' in l][:3]}")

shutil.rmtree(root, ignore_errors=True)
print(f"{'ALL PASSED' if not failures else str(failures) + ' FAILED'}")
sys.exit(1 if failures else 0)
