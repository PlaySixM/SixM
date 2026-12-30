"""SixM Online creator: writes tools/creator/people.txt, every adult human of the game the creator offers as a person.

The creator's base person is any of the game's own people (an NPC ped model): that is where a character's face, hair,
skin and body come from on a build with no face sliders. This script
takes every ped model that has a kit in the game's ped catalogues and keeps the adult humans:

    --catalogue <peds.tsv>   openrage-cli rpf9 catalogue peds <game>/packs.rpf --exe <game>/game_scarlett_master.exe
                             (one row per look: kit = the model key, murmur64 of the model name; tags carry male/female)
    --peds <peds.txt>        Kerosene's ped list (category|model name...), for the names and the kinds of people
    --bodies <ped_bodies.inc> Kerosene's body list (joaat32 of the name, m/f/M/F/b/k/i), for the body of untagged kits

and writes `body|model|group` lines (group: the creator's "Show" filter, creator_catalogue.hpp). Left out: animals,
mannequins, children and infants, the arcade player models (gen_creator_catalogue.py RETIRED), the story protagonists
(the story character is its own choice), and the kinds gen_creator_catalogue.py EXCLUDEs (nudity, swimwear...).
Nothing is read from the game here; only names and hashes (facts) are kept.

    python tools/creator/gen_creator_people.py --catalogue peds.tsv --peds peds.txt --bodies ped_bodies.inc
Then gen_creator_outfits.py --catalogue peds.tsv and gen_creator_catalogue.py.
"""
import argparse
import importlib.util
import pathlib
import re

HERE = pathlib.Path(__file__).resolve().parent
OUT = HERE / "people.txt"

# Kerosene's kinds of people -> the creator's group (the "Show" filter). None: not offered.
KINDS = {
    "Ambient Male": "", "Ambient Female": "",  # by age, from the name (a_<body>_<age>_...)
    "Gangs": "g", "Criminals & Prisoners": "g",
    "Police & Law": "l", "Security & Guards": "l", "SWAT & Tactical": "l", "Military & Coast Guard": "l",
    "Fire & Medical": "w", "Service & Workers": "w", "Shops & Retail": "w", "Food & Drink": "w", "Trades & Labor": "w",
    "Drivers & Transport": "w", "Tattoo & Salons": "w",
    "Beach & Water": "b", "Sports & Fitness": "b",
    "Nightlife & Entertainment": "n",
    "Story Characters": "s", "Story Missions": "s", "Random Events": "s", "Mission & Other": "s",
    "Exploration & Secrets": "s",
    "Player & Protagonists": None, "Mannequins": None, "Arcade Games": None,
}


def joaat(s):
    h = 0
    for c in s.lower().encode():
        h = (h + c) & 0xFFFFFFFF
        h = (h + (h << 10)) & 0xFFFFFFFF
        h ^= h >> 6
    h = (h + (h << 3)) & 0xFFFFFFFF
    h ^= h >> 11
    return (h + (h << 15)) & 0xFFFFFFFF


def load_generator():
    spec = importlib.util.spec_from_file_location("gen_creator_catalogue", HERE / "gen_creator_catalogue.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--catalogue", required=True)
    p.add_argument("--peds", required=True)
    p.add_argument("--bodies", required=True)
    a = p.parse_args()
    gen = load_generator()

    kits, tagged = set(), {}
    for line in pathlib.Path(a.catalogue).read_text(encoding="utf-8").splitlines()[1:]:
        c = line.split("\t")
        if len(c) < 3 or not c[0].startswith("hash_"):
            continue
        key = int(c[0][5:], 16)
        kits.add(key)
        for g in re.findall(r"=(male|female)\b", c[2]):
            tagged.setdefault(key, set()).add(g)
    bodies = {}
    for m in re.finditer(r"\{0x([0-9A-Fa-f]{8})u, '(.)',", pathlib.Path(a.bodies).read_text(encoding="utf-8")):
        bodies[int(m.group(1), 16)] = m.group(2)

    rows, seen, skipped = [], set(), {}
    for line in pathlib.Path(a.peds).read_text(encoding="utf-8").splitlines():
        if not line or line.startswith("#") or "|" not in line:
            continue
        parts = line.split("|")
        kind, name = parts[0].strip(), parts[1].strip().lower()
        group = KINDS.get(kind, None if kind.startswith("Animals") else "s")
        why = None
        if group is None:
            why = "kind " + kind.split("/")[0]
        elif not re.fullmatch(r"[a-z0-9_]{1,63}", name):
            why = "name"
        elif name in seen:
            continue
        elif gen.murmur64(name) not in kits:
            why = "no kit in the game"
        elif name in gen.RETIRED or any(x in name for x in gen.EXCLUDE):
            why = "excluded kind"
        body = None
        if not why:
            t = tagged.get(gen.murmur64(name), set())
            b = bodies.get(joaat(name))
            if len(t) == 1:
                body = t.pop()
            elif b in ("m", "M", "b"):
                body = "male"
            elif b in ("f", "F"):
                body = "female"
            elif re.match(r"^(a|g|s|u|m|cmp|csb|ig)_([mf])_", name):
                body = "male" if re.match(r"^\w+?_m_", name) else "female"
            if b in ("k", "i") or "_c_" in name:
                why = "child"
            elif not body:
                why = "body unknown"
        if why:
            skipped[why] = skipped.get(why, 0) + 1
            continue
        if not group:
            group = gen.group_of(name)
        seen.add(name)
        rows.append((body, name, group))

    order = {"y": 0, "x": 1, "m": 2, "o": 3, "g": 4, "l": 5, "w": 6, "b": 7, "n": 8, "s": 9}
    rows.sort(key=lambda r: (order.get(r[2], 10), r[1]))
    lines = [
        "# SixM Online creator: the game's own people offered after the hand-picked ones (tools/creator/gen_creator_catalogue.py).",
        "# GENERATED by tools/creator/gen_creator_people.py: every adult human ped model with a kit in the game's ped",
        "# catalogues (OpenRage `rpf9 catalogue peds` of packs.rpf, game build 1.0.2.1), named and grouped from Kerosene's",
        "# ped list. body|model name|group (the creator's Show filter: y/x/m/o locals by age, g gangs, l police and security,",
        "# w workers, b beach and sport, n nightlife, s story and mission people).",
    ] + ["%s|%s|%s" % r for r in rows]
    OUT.write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")
    print("%d people (%d male, %d female) written to %s; left out: %s" % (
        len(rows), sum(r[0] == "male" for r in rows), sum(r[0] == "female" for r in rows), OUT.name,
        ", ".join("%s %d" % kv for kv in sorted(skipped.items()))))


if __name__ == "__main__":
    main()
