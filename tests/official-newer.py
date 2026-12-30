#!/usr/bin/env python3
"""An official realm whose owner kept their own files, on a real server, headless (server/newer_resources.hpp).

A money resource that is new (online.underworld, online.business, online.city, online.perks) stays off when online.progression's
currency_resources does not list it or gameplay.toml does not grant it, with one line saying what to add; everything else
runs. The isolation is no weaker: an unknown resource with a currency permission, a forbidden one and an older online.*
resource that fails still refuse the start.

  python tests/official-newer.py <sixm-server>
"""
import json
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

server = Path(sys.argv[1]).resolve()
repo = Path(__file__).resolve().parents[1] / "server"
NEW = {"online.underworld": [], "online.business": [], "online.city": ["online.business"], "online.perks": []}
failures = 0


def check(ok, what):
    global failures
    print(("[ ok ] " if ok else "[FAIL] ") + what, flush=True)
    failures += 0 if ok else 1


def resource(root, rid, permissions, needs=(), script='msix.log.info("runs")\n'):
    folder = root / "resources" / rid
    folder.mkdir(parents=True)
    (folder / "resource.toml").write_text(
        f'[resource]\nid = "{rid}"\nversion = "1.0.0"\nscripts = ["main.lua"]\npermissions = {json.dumps(permissions)}\n'
        "[dependencies]\n" + "".join(f'"{n}" = "^1.0"\n' for n in needs))
    (folder / "main.lua").write_text(script)


def run(listed=(), granted=(), extra=None, start=None, override=False):
    """Starts an official server with online.progression and stand-ins for the new resources; returns (exit code, rows)."""
    root = Path(tempfile.mkdtemp(prefix="sixm-official-newer-"))
    try:
        shutil.copytree(repo / "data", root, dirs_exist_ok=True)
        for r in ("banking", "jobs", "shops", "apartments"):  # the roleplay reference resources: no place on an online realm
            shutil.rmtree(root / "resources" / f"gameplay.{r}")
        shutil.copytree(repo / "examples" / "online.progression", root / "resources" / "online.progression")
        policy = root / "resources" / "online.progression" / "config.toml"
        text, n = re.subn(r"currency_resources = \[.*?\]", "currency_resources = " + json.dumps(["online.activities", *([] if override else listed)]),
                          policy.read_text(encoding="utf-8"), flags=re.S)
        assert n == 1, "online.progression's currency_resources"
        policy.write_text(text, encoding="utf-8")
        manifest = (root / "resources" / "online.progression" / "resource.toml").read_text(encoding="utf-8")
        grants = {"online.progression": json.loads(re.search(r"permissions = (\[.*?\])", manifest).group(1))}
        for rid, needs in NEW.items():
            resource(root, rid, ["economy.admin", "timers"], needs)
            if rid in granted:
                grants[rid] = ["economy.admin", "timers"]
        if extra:
            extra(root, grants)
        cfg = root / "gameplay.toml"
        text = cfg.read_text(encoding="utf-8") + '\n[online]\nrealm = "official"\n'
        if start:
            text += "\n[resources]\nstart = " + json.dumps(start) + "\n"
        if override:  # the policy from gameplay.toml replaces the file's [official]
            text += ('\n[resource_config."online.progression".official]\nforbidden_resources = ["sandbox.freeroam"]\n'
                     'currency_permissions = ["economy.admin", "economy.transfer"]\ncurrency_resources = ' + json.dumps(list(listed)) + "\n")
        lines = "".join(f'"{k}" = {json.dumps(v)}\n' for k, v in grants.items())
        text = text.replace("\n[grants]\n", "\n[grants]\n" + lines, 1) if "\n[grants]\n" in text else text + "\n[grants]\n" + lines
        cfg.write_text(text, encoding="utf-8")
        done = subprocess.run([str(server), "--data", str(root), "--bind", "127.0.0.1", "--port", "0", "--run-ms", "1500"], cwd=root,
                              capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=60)
        rows = []
        for line in done.stdout.splitlines():
            if line.startswith("{"):
                try:
                    rows.append(json.loads(line))
                except json.JSONDecodeError:
                    pass
        if "-v" in sys.argv:
            print(done.stdout[-6000:], done.stderr[-2000:])
        return done.returncode, rows
    finally:
        shutil.rmtree(root, ignore_errors=True)


def off(rows):
    return {r["resource"]: r["message"] for r in rows if r.get("event") == "resource_off"}


def runs(rows, rid):
    return any(r.get("event") == "resource_log" and r.get("resource") == rid and r.get("message") == "runs" for r in rows)


def progression(rows):
    return any(r.get("event") == "resource_log" and r.get("resource") == "online.progression" for r in rows)


def refused(rows):
    return " ".join(r.get("error", "") for r in rows if r.get("event") == "online_realm_refused")


def older(root, grants):  # stands in for every other online.* resource: needs progression, as they do
    resource(root, "online.older", ["timers"], ["online.progression"])
    grants["online.older"] = ["timers"]


for start in (None, ["online.progression", "online.older", *NEW]):
    how = "with a start list" if start else "without a start list"
    code, rows = run(granted=NEW, extra=older, start=start)
    said = off(rows)
    check(code == 0 and not refused(rows) and runs(rows, "online.older"), f"an owner's old list: the realm runs ({how}, exit {code}) {refused(rows)}")
    check(set(said) == set(NEW) and not any(runs(rows, r) for r in NEW), f"only the new resources are off ({how}): {sorted(said)}")
    check(all(f'"{r}" to currency_resources' in said.get(r, "") and "[grants]" not in said.get(r, "") for r in NEW), "one line each says what to add")
    check(not any(r.get("event") == "resource_failed" and r.get("resource") in NEW for r in rows), "and no second line calls them missing or failed")

code, rows = run(listed=NEW, extra=older)
said = off(rows)
check(code == 0 and runs(rows, "online.older") and set(said) == set(NEW), f"listed, not granted: the realm runs (exit {code}) {refused(rows)}")
check(bool(said) and all('"economy.admin"' in m and "[grants]" in m and "currency_resources" not in m for m in said.values()), "the line names the grants")

code, rows = run(listed=NEW, granted=NEW, extra=older)
check(code == 0 and not off(rows) and all(runs(rows, r) for r in NEW), f"listed and granted: all of them run (exit {code}) {off(rows)}")
code, rows = run(listed=NEW, granted=NEW, extra=older, override=True)
check(code == 0 and not off(rows) and all(runs(rows, r) for r in NEW), "the list in gameplay.toml's [resource_config] counts too")

code, rows = run(listed=["online.underworld", "online.city", "online.perks"], granted=NEW)
check(code == 0 and runs(rows, "online.underworld") and set(off(rows)) == {"online.business", "online.city"} and
      "it needs online.business" in off(rows).get("online.city", ""), f"one is missing: it and what needs it are off, the others run {off(rows)}")


def broken(root, grants):
    (root / "resources" / "online.underworld" / "main.lua").write_text('error("broken")\n')


code, rows = run(listed=NEW, granted=NEW, extra=broken)
check(code == 0 and runs(rows, "online.city") and any(r.get("event") == "resource_failed" and r.get("resource") == "online.underworld" for r in rows),
      "a new resource that breaks is named and does not stop the realm")

# ---- the isolation ---------------------------------------------------------------------------------------------------


def third(root, grants):
    resource(root, "someone.shop", ["economy.admin"])
    grants["someone.shop"] = ["economy.admin"]


for lists, what in ((NEW, "with the new list"), ((), "with an old list")):
    code, rows = run(listed=lists, granted=NEW, extra=third)
    check(code == 1 and "refuses resource someone.shop: it holds economy.admin" in refused(rows), f"an unknown resource with economy.admin: refused {what}")


def sandbox(root, grants):
    resource(root, "sandbox.freeroam", [])


code, rows = run(granted=NEW, extra=sandbox)
check(code == 1 and "refuses resource sandbox.freeroam" in refused(rows), "a forbidden resource: refused")


def dead(root, grants):
    resource(root, "online.older", [], script='error("broken")\n')


code, rows = run(listed=NEW, granted=NEW, extra=dead)
check(code == 1 and "online.older" in refused(rows), "an older online resource that fails: refused")
code, rows = run(listed=NEW, granted=NEW, extra=lambda root, grants: grants.pop("online.progression"))
check(code == 1 and "sixm.online.policy" in refused(rows), "progression without its policy permission: refused")

# ---- the two new resources without money (online.messages, online.texts) ---------------------------------------------
# What they are without a [grants] line: one fails at its first command, the other starts and only warns.
PLAIN = {"online.messages": 'msix.commands.register("texts", "texts", function() end)\n', "online.texts": 'msix.log.info("runs")\n'}


def plain(granted):
    def add(root, grants):
        older(root, grants)
        for rid, script in PLAIN.items():
            permissions = ["commands.register"] if rid == "online.messages" else ["sixm.ui.send"]
            resource(root, rid, permissions, script=script)
            if granted:
                grants[rid] = permissions
    return add


code, rows = run(listed=NEW, granted=NEW, extra=plain(False))
said = off(rows)
check(code == 0 and not refused(rows) and runs(rows, "online.older") and all(runs(rows, r) for r in NEW),
      f"online.messages and online.texts without a [grants] line: the realm runs (exit {code}) {refused(rows)}")
check(set(said) == set(PLAIN) and all("[grants]" in m and "currency_resources" not in m for m in said.values()),
      f"only those two are off, and the line names the grant: {said}")
check(not any(r.get("event") == "resource_failed" and r.get("resource") in PLAIN for r in rows), "neither is reported as failed")
code, rows = run(listed=NEW, granted=NEW, extra=plain(True))
check(code == 0 and not off(rows) and runs(rows, "online.texts") and not any(r.get("event") == "resource_failed" for r in rows),
      f"granted: both start (exit {code}) {off(rows)}")

print("official-newer:", "PASSED" if not failures else f"{failures} FAILED", flush=True)
sys.exit(1 if failures else 0)
