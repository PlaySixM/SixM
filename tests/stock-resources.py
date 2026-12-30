#!/usr/bin/env python3
"""Stock resources after a server update (server/stock_resources.hpp, server#12), on a real server, headless:

  a resource nobody edited gets the package's files (its old folder kept in backups/), line endings are no edit,
  an edited one stays and is named, "resource update" takes the rest of the package's files and keeps the owner's,
  an owner's resource is never touched, [resources] update_unedited = false turns it off;
  an update takes nothing away: a version that needs a permission or a dependency this server does not have stays out,
  with everything that depends on it; one that does not start goes back; a server killed halfway finds whole folders.

  python tests/stock-resources.py <sixm-server>
"""
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

binary = Path(sys.argv[1]).resolve()
repo = Path(__file__).resolve().parents[1]
failures = 0


def check(ok, what):
    global failures
    print(("[ ok ] " if ok else "[FAIL] ") + what, flush=True)
    failures += 0 if ok else 1


tmp = Path(tempfile.mkdtemp(prefix="sixm-stock-"))
package, data = tmp / "server", tmp / "data"
# The server package: the program, its libraries, a preset with four resources and the list of known files.
(package / "bin").mkdir(parents=True)
for f in binary.parent.iterdir():
    if f.is_file() and (f.name == binary.name or f.suffix == ".dll" or ".so" in f.suffixes):  # Linux: libmsix_*.so.0.5.2
        shutil.copy2(f, package / "bin" / f.name)
server = package / "bin" / binary.name
MANIFEST = '[resource]\nid = "{}"\nname = "Test"\nversion = "{}"\nscripts = ["main.lua"]\nconfig = "config.toml"\n'
old = {"online.plain": "one", "online.crlf": "one", "online.edited": "one"}
known = []


def write(folder, rid, version, config="price = 1\n", number="1.0.0", permissions=(), needs=None, lua=""):
    d = folder / rid
    shutil.rmtree(d, ignore_errors=True)
    d.mkdir(parents=True)
    manifest = MANIFEST.format(rid, number) + f"permissions = {json.dumps(list(permissions))}\n"
    if needs:
        manifest += "[dependencies]\n" + "".join(f'"{k}" = "{v}"\n' for k, v in needs.items())
    for name, text in {"resource.toml": manifest, "main.lua": f'msix.log.info("{rid} {version}")\n{lua}', "config.toml": config}.items():
        (d / name).write_bytes(text.encode())
        if rid.startswith("online."):
            known.append(f"{hashlib.sha256(text.encode()).hexdigest()} {rid}/{name}")


stock = package / "presets/freeroam/resources"
for rid in old:
    write(data / "resources", rid, "old")
    write(stock, rid, "new")
    (stock / rid / "extra.lua").write_bytes(b"-- added by the new version\n")
write(data / "resources", "acme.own", "mine")
crlf = data / "resources/online.crlf/main.lua"
crlf.write_bytes(crlf.read_bytes().replace(b"\n", b"\r\n"))
(package / "presets/stock-resources.txt").write_text("\n".join(sorted(set(known))) + "\n", newline="\n")
(data / "resources/online.edited/config.toml").write_text("price = 99\n")
for name in ["runtime-capabilities.json", "appearance-catalogue.larp.json", "server.toml"]:
    shutil.copy(repo / "server/data" / name, data / name)
CONFIG = '[gameplay]\nserver_id = "sixm-stock-test"\ndatabase = "state/gameplay.db"\nauthentication = "synthetic"\nappearance_file = "runtime-capabilities.json"\n'


def run(config, *console):
    (data / "gameplay.toml").write_text(config)
    # --console reads the lines at once; the timed run ends the server.
    p = subprocess.run([str(server), "--data", str(data), "--bind", "127.0.0.1", "--port", "0", "--console", "1", "--run-ms", "2500",
                        "--diagnostics-ms", "0"], cwd=data, input="".join(c + "\n" for c in console), capture_output=True, text=True,
                       encoding="utf-8", errors="replace", timeout=60)
    rows = []
    for line in p.stdout.splitlines():
        if line.startswith("{"):
            rows.append(json.loads(line))
    check(p.returncode == 0, f"the server runs and stops: {p.stderr[-300:]}")
    if "--verbose" in sys.argv:
        print(p.stdout)
    return rows


def of(rows, name):
    return {r["resource"]: r for r in rows if r.get("event") == name}


def main_lua(rid):
    return (data / "resources" / rid / "main.lua").read_text()


# Off: nothing changes.
rows = run(CONFIG + "\n[resources]\nupdate_unedited = false\n")
check(not of(rows, "resource_updated") and "old" in main_lua("online.plain"), "update_unedited = false keeps every resource")

rows = run(CONFIG)
check(sorted(of(rows, "resource_updated")) == ["online.crlf", "online.plain"], f"unedited resources are updated: {sorted(of(rows, 'resource_updated'))}")
check("new" in main_lua("online.plain") and (data / "resources/online.plain/extra.lua").exists(), "with the package's files, new ones too")
check(any(r.get("message") == "online.plain new" for r in rows), "the updated code is what runs")
saved = list((data / "backups/resources").glob("*/online.plain"))
check(len(saved) == 1 and "old" in (saved[0] / "main.lua").read_text() and (saved[0].parent / "online.crlf").is_dir(),
      "the old folders of one update are kept together in backups/resources")
kept = of(rows, "resource_outdated")
check(list(kept) == ["online.edited"] and "config.toml" in kept["online.edited"]["message"] and "resource update online.edited" in kept["online.edited"]["message"],
      f"an edited resource stays and is named: {kept}")
check("old" in main_lua("online.edited"), "its files are as they were")
check(main_lua("acme.own") == 'msix.log.info("acme.own mine")\n', "the owner's own resource is not touched")

rows = run(CONFIG, "resource update online.edited", "resource update acme.own", "resource update ../../x")
replies = [r for r in rows if r.get("event") == "console"]
check(not of(rows, "resource_updated"), "a second start has nothing to update")
check(replies[0]["ok"] and "your own files stay: config.toml" in replies[0]["output"], f"resource update: {replies[0]}")
check("new" in main_lua("online.edited") and (data / "resources/online.edited/config.toml").read_text() == "price = 99\n",
      "the package's code with the owner's config")
check(not replies[1]["ok"] and not replies[2]["ok"], "a resource the package does not have is refused")
rows = run(CONFIG)
check(not of(rows, "resource_outdated"), "nothing left to say")



def world(installed, offered):
    """A data folder and a package with only these resources: {id: write() arguments}."""
    global known
    shutil.rmtree(data / "resources")
    shutil.rmtree(data / "backups", ignore_errors=True)
    shutil.rmtree(stock)
    known = []
    for rid, args in offered.items():
        write(stock, rid, "new", **args)
    for rid, args in installed.items():
        write(data / "resources", rid, "old", **args)
    (package / "presets/stock-resources.txt").write_text("\n".join(sorted(set(known))) + "\n", newline="\n")


def listed():
    (package / "presets/stock-resources.txt").write_text("\n".join(sorted(set(known))) + "\n", newline="\n")


def versions(*ids):
    return ["new" if "new" in main_lua(r) else "old" for r in ids]


def running(rows):
    return sorted({r["resource"] for r in rows if r.get("event") == "resource_log"} - set(of(rows, "resource_failed")))


# homes 1.5 needs a new permission; garage 2.1 needs homes 1.5; shop has nothing to do with them. (0.2.38 data folders.)
homes = ({"number": "1.2.0", "permissions": ["store"]}, {"number": "1.5.0", "permissions": ["store", "ui.methods"]})
garage = ({"number": "2.0.0", "needs": {"online.homes": "^1.0"}}, {"number": "2.1.0", "needs": {"online.homes": "^1.5"}})
ids = ["online.garage", "online.homes", "online.shop"]
old_ones, new_ones = dict(zip(ids, [garage[0], homes[0], {}])), dict(zip(ids, [garage[1], homes[1], {"number": "1.1.0"}]))
STORE = CONFIG + '\n[grants]\n"online.homes" = ["store"]\n'
world(old_ones, new_ones)
rows = run(STORE)
held = of(rows, "resource_held")
check(versions(*ids) == ["old", "old", "new"] and running(rows) == ids and not of(rows, "resource_failed"),
      f"a permission that is not granted: the resource stays, and what depends on it; the rest is updated: {versions(*ids)} {of(rows, 'resource_failed')}")
check(list(held) == ["online.homes"] and all(w in held["online.homes"]["message"] for w in ["1.2.0", "1.5.0", '"ui.methods"', "[grants]", "online.garage"]),
      f"one line says what to add: {held}")
check((data / "gameplay.toml").read_text() == STORE, "gameplay.toml is not written")
reply = [r for r in run(STORE, "resource update online.homes", "resource update online.garage") if r.get("event") == "console"]
check(not reply[0]["ok"] and "ui.methods" in reply[0]["output"] and not reply[1]["ok"] and "online.homes ^1.5" in reply[1]["output"],
      f"resource update refuses it too: {reply}")
rows = run(STORE + '\n[resources]\nstart = ["online.shop"]\n')
check(not of(rows, "resource_held"), "a server that does not start them is not asked for anything")
rows = run(STORE.replace('["store"]', '["store", "ui.methods"]'))
check(versions(*ids) == ["new"] * 3 and running(rows) == ids and not of(rows, "resource_failed"),
      f"with the permission granted they are updated together: {versions(*ids)} {running(rows)} {[r for r in rows if r.get('event') == 'resource_put_back']}")

# An edited homes stays: garage stays with it, and comes along after "resource update online.homes".
GRANTED = STORE.replace('["store"]', '["store", "ui.methods"]')
world(old_ones, new_ones)
(data / "resources/online.homes/config.toml").write_text("price = 99\n")
rows = run(GRANTED)
check(versions(*ids) == ["old", "old", "new"] and running(rows) == ids and not of(rows, "resource_failed"), f"an edited resource keeps what depends on it: {versions(*ids)}")
check("online.garage" in of(rows, "resource_outdated")["online.homes"]["message"], "and the line about it names them")
run(GRANTED, "resource update online.homes")
rows = run(GRANTED)
check(versions(*ids) == ["new"] * 3 and running(rows) == ids, "after resource update the next start brings the rest")

# An own resource that needs the old version keeps it.
world({**old_ones, "acme.map": {"needs": {"online.shop": "~1.0"}}}, new_ones)
rows = run(GRANTED)
check(versions("online.shop") == ["old"] and "acme.map" in running(rows) and "acme.map" in of(rows, "resource_held")["online.shop"]["message"],
      f"an own resource that needs the old version keeps it: {of(rows, 'resource_held')}")

# A new version that does not start goes back, with what depends on it; it is not tried again until something changes.
broken = {**new_ones, "online.homes": {"number": "1.5.0", "permissions": ["store"], "lua": 'error("needs a setting")\n'}}
world(old_ones, broken)
rows = run(GRANTED)
back = [r for r in rows if r.get("event") == "resource_put_back"]
check(versions(*ids) == ["old", "old", "new"] and not of(rows, "resource_failed"), f"a version that does not start goes back: {versions(*ids)} {of(rows, 'resource_failed')}")
check(len(back) == 1 and "needs a setting" in back[0]["message"] and "online.garage" in back[0]["message"], f"and the log says why: {back}")
rows = run(GRANTED)
check(not of(rows, "resource_updated") and not [r for r in rows if r.get("event") == "resource_put_back"] and running(rows) == ids and
      list(of(rows, "resource_held")) == ["online.homes"], f"the next start does not try it again: {of(rows, 'resource_updated')} {of(rows, 'resource_held')}")
# The next package repairs homes: garage was not at fault and comes with it.
write(stock, "online.homes", "new", number="1.5.1", permissions=["store"])
listed()
rows = run(GRANTED)
check(sorted(of(rows, "resource_updated")) == ["online.garage", "online.homes"] and running(rows) == ids,
      f"a working version later brings the ones that only went back with it: {sorted(of(rows, 'resource_updated'))} {of(rows, 'resource_held')}")
world(old_ones, broken)
run(GRANTED)
rows = run(GRANTED + "\n# a setting changed\n")
check([r for r in rows if r.get("event") == "resource_put_back"] and running(rows) == ids, "a changed gameplay.toml tries it again")

# An own resource that ran before and does not start with the new version of what it uses.
world({**old_ones, "acme.map": {"needs": {"online.shop": "^1.0"}, "lua": 'msix.resources.call("online.shop", "price")\n'}}, new_ones)
with open(data / "resources/online.shop/main.lua", "a") as f:
    f.write('msix.exports.define("price", function() return 1 end)\n')
known.append(hashlib.sha256((data / "resources/online.shop/main.lua").read_bytes()).hexdigest() + " online.shop/main.lua")
(package / "presets/stock-resources.txt").write_text("\n".join(sorted(set(known))) + "\n", newline="\n")
rows = run(GRANTED)
check(versions(*ids) == ["new", "new", "old"] and not of(rows, "resource_failed"), f"an own resource that needs what the new version lost: {versions(*ids)} {of(rows, 'resource_failed')}")

# One that never started does not hold the update.
world({**old_ones, "acme.broken": {"needs": {"online.shop": "^1.0"}, "lua": 'error("always")\n'}}, new_ones)
run(GRANTED)
rows = run(GRANTED)
check(versions(*ids) == ["new"] * 3 and list(of(rows, "resource_failed")) == ["acme.broken"], f"a resource that never ran does not hold the update for ever: {versions(*ids)}")

# Killed between the two renames, and while the new folder was being made.
world(old_ones, new_ones)
moved = data / "backups/resources/1700000000000/online.shop"
moved.parent.mkdir(parents=True)
(data / "resources/online.shop").rename(moved)
(data / "backups/.next-online.shop").mkdir()
(data / "backups/resources/state.txt").write_text("pending online.shop 1700000000000 0\n", newline="\n")
rows = run(CONFIG + '\n[resources]\nstart = ["online.shop"]\n[grants]\n"online.homes" = ["store", "ui.methods"]\n')
check(versions("online.shop") == ["new"] and "online.shop" in running(rows) and not list((data / "backups").glob(".next-*")), "a server killed halfway: nothing is missing")

# The same during "resource update" on a server that does not update by itself.
world(old_ones, new_ones)
moved.parent.mkdir(parents=True)
(data / "resources/online.shop").rename(moved)
(data / "backups/resources/state.txt").write_text("pending online.shop 1700000000000 0\n", newline="\n")
rows = run(STORE + "\n[resources]\nupdate_unedited = false\n")
check((data / "resources/online.shop").is_dir() and versions(*ids) == ["old"] * 3 and running(rows) == ids, "with update_unedited = false too")

# Two starts in a row never ended (a crash, a kill): which one was at fault is not known. All go back, and all are tried
# again when the package changes one of them.
world(old_ones, new_ones)
for rid in ids:
    moved.with_name(rid).parent.mkdir(parents=True, exist_ok=True)
    (data / "resources" / rid).rename(moved.with_name(rid))
    shutil.copytree(stock / rid, data / "resources" / rid)
(data / "backups/resources/state.txt").write_text("".join(f"pending {r} 1700000000000 2\n" for r in ids), newline="\n")
rows = run(GRANTED)
check(versions(*ids) == ["old"] * 3 and running(rows) == ids, f"starts that never ended: all go back: {versions(*ids)}")
rows = run(GRANTED)
check(versions(*ids) == ["old"] * 3 and not of(rows, "resource_updated"), "and are not tried again with the same package")
write(stock, "online.homes", "new", number="1.5.1", permissions=["store", "ui.methods"])
listed()
rows = run(GRANTED)
check(versions(*ids) == ["new"] * 3 and running(rows) == ids, f"a package with one of them changed tries all: {versions(*ids)} {of(rows, 'resource_held')}")

# The owner edits the new folder to repair a start that never ends: the edit is kept for good, and the log names it.
world({"online.shop": {}}, {"online.shop": {"number": "1.1.0"}})
moved.parent.mkdir(parents=True)
(data / "resources/online.shop").rename(moved)
shutil.copytree(stock / "online.shop", data / "resources/online.shop")
(data / "resources/online.shop/config.toml").write_text("price = 7\n")
(data / "backups/resources/state.txt").write_text("pending online.shop 1700000000000 2\n", newline="\n")
rows = run(CONFIG)
said = [r["text"] for r in rows if r.get("event") == "warning" and "edited-" in r.get("text", "")]
mine = list((data / "backups/resources").glob("edited-*/online.shop/config.toml"))
check(versions("online.shop") == ["old"] and len(mine) == 1 and mine[0].read_text() == "price = 7\n" and len(said) == 1 and mine[0].parent.parent.name in said[0],
      f"an edited folder that has to go is kept and named: {said}")
for n in range(8):
    (data / f"backups/resources/180000000000{n}/x").mkdir(parents=True)
write(stock, "online.shop", "new", number="1.2.0")
listed()
rows = run(CONFIG)
check(list(of(rows, "resource_updated")) == ["online.shop"] and mine[0].exists() and len(list((data / "backups/resources").glob("[0-9]*"))) == 5,
      "later updates delete old backups, not that one")

# The only file that is newer in the package is the one the owner edited.
world({"online.shop": {}}, {"online.shop": {}})
(data / "resources/online.shop/main.lua").write_text('msix.log.info("online.shop mine")\n')
message = of(run(CONFIG), "resource_outdated").get("online.shop", {}).get("message", "")
check("main.lua" in message and "newer" in message, f"the edited file is the one that changed: {message}")
run(CONFIG, "resource update online.shop")
check(not of(run(CONFIG), "resource_outdated") and "mine" in main_lua("online.shop"), "resource update says it was looked at; the file stays")

# A freeroam server that switches to Roleplay: what its start list needs and it never had comes from the package.
world({"online.shop": {}}, {"online.shop": {}})
extras = package / "optional/roleplay"
for rid in ["roleplay.core", "roleplay.chat"]:
    write(extras, rid, "new")
SWITCHED = CONFIG + '\n[resources]\nstart = ["online.shop", "roleplay.core", "roleplay.chat"]\n'
rows = run(CONFIG)
check(not of(rows, "resource_added") and not (data / "resources/roleplay.core").exists(), "a freeroam server gets nothing")
rows = run(SWITCHED)
check(sorted(of(rows, "resource_added")) == ["roleplay.chat", "roleplay.core"] and running(rows) == ["online.shop", "roleplay.chat", "roleplay.core"],
      f"switching the mode adds its resources and starts them: {of(rows, 'resource_added')} {running(rows)}")
(data / "resources/roleplay.core/config.toml").write_text("price = 5\n")
shutil.rmtree(data / "resources/roleplay.chat")
rows = run(SWITCHED)
check(not of(rows, "resource_added") and not (data / "resources/roleplay.chat").exists() and
      (data / "resources/roleplay.core/config.toml").read_text() == "price = 5\n", "one the owner took out stays out, an edited one stays")

# Resources that came with this server version and that the mode starts (online.messages, online.texts and later ones).
STARTS = CONFIG + '\n[resources]\nstart = ["online.shop", "online.new", "online.asks", "online.uses", "online.races"]\n'
world({"online.shop": {}}, {"online.shop": {}, "online.new": {}, "online.asks": {"permissions": ["store"]}, "online.uses": {"needs": {"online.asks": ">=1.0.0"}},
                            "online.races": {}})
rows = run(STARTS)
held = {k: v["message"] for k, v in of(rows, "resource_held").items()}
check(list(of(rows, "resource_added")) == ["online.new"] and running(rows) == ["online.new", "online.shop"], f"a new one is added and runs: {running(rows)}")
check(sorted(held) == ["online.asks", "online.uses"] and '"store"' in held["online.asks"] and "online.asks" in held["online.uses"],
      f"one without its grant stays out, with what needs it, and the log says what to add: {held}")
failed = of(rows, "resource_failed")
check(list(failed) == ["online.races"] and "presets" in failed["online.races"]["error"] and "start-" in failed["online.races"]["error"],
      f"none of them is a failure; one that earlier packages had is, with what to copy: {failed}")
rows = run(STARTS + '\n[grants]\n"online.asks" = ["store"]\n')
check(sorted(of(rows, "resource_added")) == ["online.asks", "online.uses"] and running(rows) == ["online.asks", "online.new", "online.shop", "online.uses"],
      f"with the grant both come: {running(rows)}")
shutil.rmtree(data / "resources/online.new")
rows = run(STARTS)
check(not of(rows, "resource_added") and not (data / "resources/online.new").exists() and "online.new" in of(rows, "resource_failed"), "one the owner took out stays out")
# An owner's folder of that name, or that id in another folder, is the owner's.
world({"online.shop": {}}, {"online.shop": {}, "online.new": {}, "online.asks": {}})
(data / "resources/online.new").mkdir()
(data / "resources/online.new/notes.txt").write_text("mine")
write(data / "resources", "online.asks", "mine")
rows = run(STARTS)
check([p.name for p in (data / "resources/online.new").iterdir()] == ["notes.txt"] and "mine" in main_lua("online.asks") and not of(rows, "resource_added"),
      "nothing is copied over an owner's folder")
for name, text in {"update_unedited = false": STARTS + "update_unedited = false\n", "an official server": STARTS + '\n[online]\nrealm = "official"\n'}.items():
    world({"online.shop": {}}, {"online.shop": {}, "online.new": {}})
    rows = run(text)
    message = of(rows, "resource_held").get("online.new", {}).get("message", "")
    check("copy the folder" in message and not (data / "resources/online.new").exists() and running(rows) == ["online.shop"] and
          "online.new" not in of(rows, "resource_failed"), f"{name}: only named: {message}")

# A new one that needs the new version of an installed one comes only when that version does (online.city and
# online.property 1.4, 0.2.46). Otherwise it cannot start, and its failure undid every good update of the first start.
CITY = CONFIG + '\n[resources]\nstart = ["online.shop", "online.homes", "online.city", "online.new"]\n[grants]\n"online.homes" = ["store"]\n'
FULL = CITY.replace('["store"]', '["store", "ui.methods"]')
have = {"online.homes": homes[0], "online.shop": {}}
offer = {"online.homes": homes[1], "online.shop": {"number": "1.1.0"}, "online.city": {"needs": {"online.homes": "^1.5"}}, "online.new": {"needs": {"online.shop": "^1.1"}}}


def city_waits(rows, why):
    message = of(rows, "resource_held").get("online.city", {}).get("message", "")
    check(not (data / "resources/online.city").exists() and "online.homes ^1.5" in message and "1.2.0" in message and not of(rows, "resource_failed"),
          f"{why}: what needs it waits, and the log says so: {message} {of(rows, 'resource_failed')}")
    check(not [r for r in rows if r.get("event") == "resource_put_back"] and versions("online.homes", "online.shop") == ["old", "new"] and
          running(rows) == ["online.homes", "online.new", "online.shop"], f"{why}: the other update and the other new one stay: {versions('online.homes', 'online.shop')} {running(rows)}")


world(have, offer)
city_waits(run(CITY), "a grant is missing")
rows = run(FULL)
check(running(rows) == ["online.city", "online.homes", "online.new", "online.shop"] and versions("online.homes") == ["new"] and list(of(rows, "resource_added")) == ["online.city"],
      f"with the grant both come at one start: {running(rows)}")
world(have, offer)
(data / "resources/online.homes/config.toml").write_text("price = 99\n")
city_waits(run(FULL), "its owner edited it")
# Undone at an earlier start (state.txt: "failed", the hash of the package's files and of gameplay.toml).
world(have, offer)
lines = "".join(f"{hashlib.sha256((stock / 'online.homes' / n).read_bytes()).hexdigest()} {n}\n" for n in ["config.toml", "main.lua", "resource.toml"])
settings = FULL.replace("\n", os.linesep)
(data / "backups/resources").mkdir(parents=True)
(data / "backups/resources/state.txt").write_text(f"failed online.homes {hashlib.sha256((hashlib.sha256(lines.encode()).hexdigest() + settings).encode()).hexdigest()}\n", newline="\n")
city_waits(run(FULL), "it was undone before")
# Two starts with it never ended: this start puts the old one back.
world(have, offer)
moved.with_name("online.homes").parent.mkdir(parents=True)
(data / "resources/online.homes").rename(moved.with_name("online.homes"))
shutil.copytree(stock / "online.homes", data / "resources/online.homes")
(data / "backups/resources/state.txt").write_text("pending online.homes 1700000000000 2\n", newline="\n")
city_waits(run(FULL), "its starts never ended")

# A server without a mode gets none of them, but the log names them, once per server version.
world({"online.shop": {}}, {"online.shop": {}, "online.new": {}, "online.races": {}, "online.taken": {}})
write(data / "resources", "online.taken", "new")
listed()
(package / "VERSION").write_text("9.9.1\n")


def new_line(rows):
    return [r["message"] for r in rows if r.get("event") == "resources_new"]


said = new_line(run(CONFIG))
check(len(said) == 1 and "online.new" in said[0] and ("/docs/upgrading" in said[0] or "How to add them" not in said[0]) and "online.races" not in said[0] and "online.taken" not in said[0],
      f"without a mode the new ones are named with the page about them: {said}")
shutil.rmtree(data / "resources/online.taken")
check(not new_line(run(CONFIG)), "not at the next start")
(package / "VERSION").write_text("9.9.2\n")
said = new_line(run(CONFIG))
check(len(said) == 1 and "online.new" in said[0] and "online.taken" not in said[0], f"again with the next version, without the one its owner took out: {said}")
(package / "VERSION").write_text("9.9.3\n")
check(not new_line(run('mode = "roleplay"\n\n' + CONFIG)), "a server with a mode does not get the line")
write(data / "resources", "online.new", "new")
check(not new_line(run(CONFIG)), "nor one that has them all")
(package / "VERSION").unlink()

shutil.rmtree(tmp, ignore_errors=True)
print("stock-resources:", "PASSED" if not failures else f"{failures} FAILED", flush=True)
sys.exit(1 if failures else 0)
