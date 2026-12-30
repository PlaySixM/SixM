"""SixM Online creator: the clothing and cosmetic pieces a character can wear over its person (tools/creator/pieces.txt).

A creator person is one of the game's own people (gen_creator_catalogue.py). On top of that person's outfit the creator
puts pieces of the game's clothing catalogue (catalog_sp: `clothing` and `cosmetic`, 6,311 items), one per slot (T-shirt,
trousers, hat...) plus tattoos. The pieces, their categories, the bodies they fit and their English names come from
Kerosene's Wardrobe catalogue (MIT, the base of SixMMenu.asi: src/wardrobe_catalog.inc, generated there from the game's
item catalogue and text; the same table SixMMenu.asi already ships). This script keeps the facts SixM needs:

    slot|item|body|group|parts|name|colour

slot: the creator's slot (SLOTS); item: the catalogue item id (8 hex); body m (men), f (women) or a (either); group: the
colour variants of one piece share it (same slot, name and body); parts: the catalogue category whose MetaPed parts the
piece takes off and replaces (its game type, creator_pieces.hpp creatorPieceParts); name and colour: what menus show.

    python tools/creator/gen_creator_pieces.py --wardrobe <Kerosene fork>/src/wardrobe_catalog.inc
    python tools/creator/gen_creator_pieces.py --launcher-json <path>     the launcher's copy (sixm.creator-pieces.v1)
Then gen_creator_catalogue.py puts pieces.txt into online.creator's config and adapters/larp/creator_pieces.inc.
"""
import argparse
import json
import pathlib
import re
import unicodedata

HERE = pathlib.Path(__file__).resolve().parent
OUT = HERE / "pieces.txt"

# (slot id, tab, label, catalogue category index) in the creator's order. The catalogue's 43 categories are Kerosene's
# kCats (wardrobe_catalog.inc). Chest hair (41) and the empty cosmetic Other (42) are not offered.
SLOTS = [
    ("hair", "you", "Hair", 31), ("hair_colour", "you", "Hair colour", 32), ("beard", "you", "Beard", 33),
    ("beard_colour", "you", "Beard and brow colour", 34), ("brows", "you", "Brows", 35), ("makeup", "you", "Makeup", 36),
    ("nails", "you", "Nails", 37), ("piercings", "you", "Piercings", 39), ("grills", "you", "Grills", 40),
    ("tshirts", "tops", "T-shirts and tanks", 0), ("shirts", "tops", "Shirts", 1), ("jumpers", "tops", "Jumpers", 2),
    ("hoodies", "tops", "Hoodies", 3), ("jackets", "tops", "Jackets and coats", 4), ("vests", "tops", "Vests", 5),
    ("bras", "tops", "Bras and bikini tops", 6), ("bodysuits", "tops", "Bodysuits", 7),
    ("dresses", "tops", "Dresses and jumpsuits", 8), ("coveralls", "tops", "Full suits", 9),
    ("trousers", "legs", "Trousers", 10), ("shorts", "legs", "Shorts", 11), ("skirts", "legs", "Skirts", 12),
    ("underwear", "legs", "Underwear", 13), ("leggings", "legs", "Leggings", 14), ("socks", "legs", "Socks", 16),
    ("shoes", "shoes", "Shoes", 15),
    ("hats", "extras", "Hats", 17), ("helmets", "extras", "Helmets", 18), ("glasses", "extras", "Glasses", 20),
    ("masks", "extras", "Masks", 19), ("headphones", "extras", "Headphones", 21), ("gloves", "extras", "Gloves", 26),
    ("watches", "extras", "Watches", 23), ("bracelets", "extras", "Bracelets", 24), ("necklaces", "extras", "Necklaces", 22),
    ("rings", "extras", "Rings", 25), ("bags", "extras", "Bags", 27), ("armour", "extras", "Body armour", 28),
    ("costumes", "extras", "Costumes and uniforms", 29), ("other", "extras", "Other", 30),
    ("ink", "ink", "Tattoos", 38),
]
NEVER_UNLOCKED = 16  # catalogue flag: never given in the game (unfinished pieces)


def parse_wardrobe(path):
    text = pathlib.Path(path).read_text(encoding="utf-8")
    strs_block = re.search(r"static const char\* const kStr\[\] = \{(.*?)\n\};", text, re.S).group(1)
    strs = [json.loads(m.group(0)) for m in re.finditer(r'"(?:[^"\\]|\\.)*"', strs_block)]
    items_block = re.search(r"static const CatItem kItems\[\] = \{(.*?)\n\};", text, re.S).group(1)
    rows = []
    for m in re.finditer(r"\{0x([0-9A-Fa-f]{8})u, (\d+), (\d+), (\d+), (\d+), (\d+), (\d+)\}", items_block):
        item, cat, name, variant, gender, flags, parts = m.groups()
        rows.append({"item": int(item, 16), "cat": int(cat), "name": strs[int(name)], "colour": strs[int(variant)],
                     "gender": int(gender), "flags": int(flags), "parts": int(parts)})
    return rows


def plain(text):
    """ASCII for every menu and file that shows it (Ombre for Ombr\u00e9); no field separators or quotes."""
    text = unicodedata.normalize("NFKD", text).encode("ascii", "ignore").decode()
    return re.sub(r'[|"\\\r\n]', " ", text).strip()


def write_pieces(rows):
    by_cat = {cat: slot for slot, _, _, cat in SLOTS}
    groups, out, seen = {}, [], set()
    for r in rows:
        slot = by_cat.get(r["cat"])
        if slot is None or r["flags"] & NEVER_UNLOCKED or r["item"] in seen:
            continue
        seen.add(r["item"])
        body = "amf"[r["gender"]] if r["gender"] in (0, 1, 2) else "a"
        name = plain(r["name"]) or "Piece"
        colour = plain(r["colour"])
        g = groups.setdefault((slot, name, body), len(groups) + 1)
        out.append((slot, r["item"], body, g, r["parts"], name, colour))
    order = {s[0]: i for i, s in enumerate(SLOTS)}
    out.sort(key=lambda t: (order[t[0]], t[3]))  # by slot, then piece (its colours together, in catalogue order)
    lines = [
        "# SixM Online creator pieces. GENERATED by tools/creator/gen_creator_pieces.py from Kerosene's Wardrobe catalogue",
        "# (the game's clothing and cosmetic item catalogue, build 1.0.2.1): do not edit.",
        "# slot|item|body|group|parts|name|colour",
    ] + ["%s|%08X|%s|%d|%d|%s|%s" % t for t in out]
    OUT.write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")
    print("%d pieces in %d groups (%d slots); written %s" % (len(out), len(groups), len(SLOTS), OUT.name))


def read_pieces():
    rows = []
    for line in OUT.read_text(encoding="utf-8").splitlines():
        if line and not line.startswith("#"):
            slot, item, body, group, parts, name, colour = line.split("|")
            rows.append({"slot": slot, "item": int(item, 16), "body": body, "group": int(group), "parts": int(parts),
                         "name": name, "colour": colour})
    return rows


def launcher_json(path):
    doc = {"schema": "sixm.creator-pieces.v1",
           "source": "SixM tools/creator/pieces.txt (gen_creator_pieces.py, the game's clothing catalogue)",
           "slots": [{"id": s, "tab": t, "label": l} for s, t, l, _ in SLOTS],
           "pieces": [{"id": "%08X" % r["item"], "slot": r["slot"], "name": r["name"], "colour": r["colour"],
                       "body": r["body"], "group": r["group"]} for r in read_pieces()]}
    pathlib.Path(path).write_text(json.dumps(doc, separators=(",", ":")) + "\n", encoding="utf-8", newline="\n")
    print("%d pieces; written %s" % (len(doc["pieces"]), path))


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--wardrobe", help="Kerosene fork's src/wardrobe_catalog.inc")
    p.add_argument("--launcher-json", help="write the launcher's pieces JSON from pieces.txt")
    a = p.parse_args()
    if a.wardrobe:
        write_pieces(parse_wardrobe(a.wardrobe))
    if a.launcher_json:
        launcher_json(a.launcher_json)
    if not a.wardrobe and not a.launcher_json:
        p.error("--wardrobe or --launcher-json")


if __name__ == "__main__":
    main()
