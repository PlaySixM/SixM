"""SixM Online character creator: writes the creator catalogue (Tier A: choose who you are among the game's own people).

GTA VI has no face sliders: every person the game draws (an ambient ped model) has its own face and body. The creator
lets a player choose a body (Male or Female) and then a face, which is one of the game's own people. This script holds
the hand-picked list (adult ambient people in everyday clothes, plus the game's online player models) and writes:

  server/examples/online.creator/config.toml   the server's catalogue (online.creator checks every choice against it)
  adapters/larp/creator_catalogue.inc          the same list for the game module, the F8 menu and peer models
  adapters/larp/creator_outfits.inc            each person's outfits (outfits.txt, from gen_creator_outfits.py)
  adapters/larp/creator_pieces.inc             the clothing pieces and slots (pieces.txt, from gen_creator_pieces.py)
  server/data/appearance-catalogue.larp.json   every creator person as a catalogue model, so the server accepts it as
                                               the observed model of a player (runtime-model) and peers draw it
  server/presets/online/gameplay.toml          reportable_base_models (between the creator markers)
  deploy/hosting/gameplay.toml.in              the same, for community servers (mode online runs online.creator)

Model keys are the low 64 bits of MurmurHash3_x64_128 (seed 0) of the lower-case model name, as Kerosene computes them
(Kerosene-SixM src/util.cpp modelKey, checked against the game's player key 0x6B13B6B43F959856 "player_story000_00").
Not every name is spawnable on every build: the game module checks IS_MODEL_A_PED with the full key before it uses one.

    python tools/creator/gen_creator_catalogue.py [--peds <kerosene-peds.txt>]   write everything
    python tools/creator/gen_creator_catalogue.py --check                       fail when a written file is stale

--peds checks every chosen name against Kerosene's ped list (category|model): Ambient Male / Ambient Female / Player &
Protagonists only. No children, animals, nudists, swimwear or other odd outfits are chosen (EXCLUDE).
"""
import argparse
import hashlib
import json
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
CONFIG = ROOT / "server/examples/online.creator/config.toml"
INC = ROOT / "adapters/larp/creator_catalogue.inc"
OUTFITS = pathlib.Path(__file__).resolve().parent / "outfits.txt"
OUTFITS_INC = ROOT / "adapters/larp/creator_outfits.inc"
PIECES_INC = ROOT / "adapters/larp/creator_pieces.inc"
LARP = ROOT / "server/data/appearance-catalogue.larp.json"
PRESET = ROOT / "server/presets/online/gameplay.toml"
HOSTING = ROOT / "deploy/hosting/gameplay.toml.in"
BEGIN = "# creator models begin (tools/creator/gen_creator_catalogue.py)"
END = "# creator models end"

PICKED = pathlib.Path(__file__).resolve().parent / "picked.txt"  # body|model name|label: the people offered first


def picked():
    rows = [l.split("|") for l in PICKED.read_text(encoding="utf-8").splitlines() if l and not l.startswith("#")] if PICKED.exists() else []
    return [(b, [(r[1], r[2]) for r in rows if r[0] == b]) for b in ("male", "female")]


# Not offered (0.2.41.1): the "Street Trash" beat-'em-up arcade player models. The owner checked in game (LarpCity 1.3.0)
# that a player in one can only walk, even with 0.2.41's run assist, personality carry and locomotion clears: the game's
# own player control never asks this ped to run (GET_PED_DESIRED_MOVE_BLEND_RATIO stays below 1.5, IS_PED_SPRINTING
# stays false), while Streetwear on the same build runs at once. Their records in packs/base/data/metapeds.zmt are the
# only humans with an arcade brawling style (+0xAC 0x0E1858AC, 0x2EDCAC85; all 2,441 ambient humans have bs_ai) and an
# arcade personality (+0xE8 joaat "player_arcade_male" / "player_arcade_female"), which _SET_PED_PERSONALITY does not
# replace. They stay in the appearance catalogue (unchanged etag, so 0.2.41 and 0.2.41.1 games and servers agree) but
# are left out of the creator, the game module's list and the reportable models: a saved look of one is "removed"
# (online.creator asks the character to make a new one) and a server that still offers one is refused by the game.
RETIRED = {"ag_beu_player01_m_00", "ag_beu_player03_m_00", "ag_beu_player02_f_00"}
EXCLUDE = ("nude", "nudist", "swim", "sexy", "homeless", "vagrant", "junkie", "tweaker", "hospital", "scuba", "child",
           "_c_", "animal", "beach", "revealing", "twerk", "shirtless")
ALLOWED_CATEGORIES = {"Ambient Male": "male", "Ambient Female": "female", "Player & Protagonists": None, "Gangs": None}


def murmur64(name: str) -> int:
    """Low 64 bits of MurmurHash3_x64_128 (seed 0) of the lower-case name."""
    data = name.lower().encode()
    mask = (1 << 64) - 1
    c1, c2 = 0x87C37B91114253D5, 0x4CF5AD432745937F

    def rotl(x, r):
        return ((x << r) | (x >> (64 - r))) & mask

    def fmix(k):
        k ^= k >> 33
        k = (k * 0xFF51AFD7ED558CCD) & mask
        k ^= k >> 33
        k = (k * 0xC4CEB9FE1A85EC53) & mask
        k ^= k >> 33
        return k

    h1 = h2 = 0
    n = len(data) // 16
    for i in range(n):
        k1 = int.from_bytes(data[i * 16:i * 16 + 8], "little")
        k2 = int.from_bytes(data[i * 16 + 8:i * 16 + 16], "little")
        k1 = (k1 * c1) & mask; k1 = rotl(k1, 31); k1 = (k1 * c2) & mask; h1 ^= k1
        h1 = rotl(h1, 27); h1 = (h1 + h2) & mask; h1 = (h1 * 5 + 0x52DCE729) & mask
        k2 = (k2 * c2) & mask; k2 = rotl(k2, 33); k2 = (k2 * c1) & mask; h2 ^= k2
        h2 = rotl(h2, 31); h2 = (h2 + h1) & mask; h2 = (h2 * 5 + 0x38495AB5) & mask
    tail = data[n * 16:]
    k1 = k2 = 0
    for i in range(len(tail) - 1, 7, -1):
        k2 ^= tail[i] << ((i - 8) * 8)
    if len(tail) > 8:
        k2 = (k2 * c2) & mask; k2 = rotl(k2, 33); k2 = (k2 * c1) & mask; h2 ^= k2
    for i in range(min(len(tail), 8) - 1, -1, -1):
        k1 ^= tail[i] << (i * 8)
    if tail:
        k1 = (k1 * c1) & mask; k1 = rotl(k1, 31); k1 = (k1 * c2) & mask; h1 ^= k1
    h1 ^= len(data); h2 ^= len(data)
    h1 = (h1 + h2) & mask; h2 = (h2 + h1) & mask
    h1 = fmix(h1); h2 = fmix(h2)
    h1 = (h1 + h2) & mask
    return h1


PEOPLE = pathlib.Path(__file__).resolve().parent / "people.txt"
# Words in the game's model names, as the menus show them (the rest are capitalised as they are).
WORDS = {"genpop": "Local", "genpopcuban": "Little Cuba", "hiphop": "Hip-Hop", "streetwear": "Streetwear",
         "hypebeast": "Hypebeast", "skatewear": "Skater", "nightlife": "Night Out", "activewear": "Activewear",
         "daywear": "Daywear", "corporate": "Executive", "criminalcity": "Street Hustler", "motocrosscity": "Moto Rider",
         "motorcycleclassic": "Biker", "hipsterarty": "Artist", "streetartist": "Street Artist", "touristhigh": "Tourist",
         "touristsnowbird": "Snowbird", "touristinternational": "Tourist", "retireeparty": "Party Retiree",
         "retireebeachlocal": "Beach Local", "retireebeachwearparty": "Party Retiree", "genpopretireecasual": "Retiree",
         "genpopruralretiree": "Country Retiree", "sugardaddy": "Sugar Daddy", "bigshot": "Big Shot", "yachtwear": "Yachting",
         "localnightlife": "Club Local", "eccentricraver": "Eccentric", "basketball": "Baller", "cyclist": "Cyclist",
         "golfer": "Golfer", "raver": "Raver", "activewearmature": "Activewear", "cashcity": "Cash City", "fap": "FAP",
         "finalchapter": "Final Chapter", "guardia": "La Guardia", "kingfishers": "Kingfishers", "koltandassoc": "Kolt",
         "m7mara": "M7 Mara", "polillanegra": "Polilla Negra", "san4san": "San4San", "italian": "Italian", "mafia": "Mafia",
         "coa": "Coastal", "cartel": "Cartel", "fro": "Frontier", "grd": "Guard", "ldr": "Leader", "cooks": "Cook",
         "barbw": "Barbwire", "cigar": "Cigar", "exotc": "Exotic", "clubgay": "Club", "clubgaycasual": "Club Casual",
         "internationalbros": "International", "gaydaywear": "Daywear"}
AGES = {"y": "Young", "x": "Adult", "m": "Middle-aged", "o": "Older"}
# The words the game's style names are run together from (daywearcountryclubcasual = Daywear Country Club Casual).
VOCAB = sorted(set("""activewear tennis alt fashion art buyer camper rv park cellerica addict executive mansion recruit
criminal city crime rural inner scammer daywear country club casual elegant elegan entrepreneur bohemian refined refi
environmental protestors fitness gay genpop basic fishing patriots poor redneck shabby towners weird gladesmen griffith
ranch hiker hip hop house husbands international bros local motocross race motorcycle sport mountain biker mud party
new ager pilot hobby raceway ambrosia recreational hunters hippie ryde me premium driver shopping speedway crowd sports
fan swamp folk tourist shooting lodge vacation street trailer truck surf unstable urban vice phony wealthy old money yoga
boat owner snowbird rising pop shop keeper leisure eccentric nightclub promoter euro plastic surgery girl general
my ways flushers beach retiree cuban""".split()), key=len, reverse=True)
NAMES = {"genpop": "", "me": "Me", "rv": "RV", "elegan": "Elegant", "refi": "Refined", "ryde": "Ryde", "my": "My",
         "ways": "Ways", "hip": "Hip", "hop": "Hop"}


def split_words(token):
    """Longest-match split of a run-together style name; unknown stretches stay as they are."""
    out, i, rest = [], 0, ""
    while i < len(token):
        for w in VOCAB:
            if token.startswith(w, i):
                if rest:
                    out.append(rest)
                    rest = ""
                out.append(w)
                i += len(w)
                break
        else:
            rest += token[i]
            i += 1
    if rest:
        out.append(rest)
    words = [NAMES.get(w, w.capitalize()) for w in out]
    return " ".join(w for w in words if w) or "Local"


GROUPS = "pyxmoglwbns"  # the "Show" filter's order (creator_catalogue.hpp CreatorFace::group)


def group_of(name):
    """p: the game's online player models; g: gangs; y/x/m/o: an ambient person's age (a_<body>_<age>_...). The other
    groups (l police and security, w workers, b beach and sport, n nightlife, s story and mission people) come from
    people.txt (gen_creator_people.py)."""
    if name.startswith("ag_"):
        return "p"
    if name.startswith("g_"):
        return "g"
    age = name.split("_")[2] if name.startswith("a_") else "x"
    return age if age in AGES else "x"


def other_label(name):
    """A person who is not an ambient local or a gang member: the words of the model name after its prefix
    (s_m_x_mc_firefighteruniform_00 -> Firefighteruniform; cs_abe_gonzales -> Abe Gonzales)."""
    t = [w for w in name.split("_") if w and not w.isdigit()]
    if len(t) > 3 and t[1] in ("m", "f") and len(t[0]) <= 3:
        t = t[3:]
        if len(t) > 1 and len(t[0]) == 2:
            t = t[1:]  # an area code (aa, kl, bv...)
    elif len(t) > 1:
        t = t[1:]
    words = [WORDS.get(w) or (w.upper() if len(w) <= 2 else w.capitalize()) for w in t]
    label = " ".join(words) or "Person"
    while len(label) > 21 and " " in label:
        label = label.rsplit(" ", 1)[0]
    return label[:21]


def auto_label(name):
    if not name.startswith(("a_", "g_")):
        return other_label(name)
    t = name.split("_")
    if name.startswith("g_"):
        words = [w for w in t[3:] if not w.isdigit()]
        return " ".join(WORDS.get(w, w.capitalize()) for w in words)[:24]
    # a_<body>_<age>_<area>_<style>_<context>_<ethnicity>_<income>_<nn>, or a shorter a_<body>_<age>_<name>_<nn>
    style = t[4] if len(t) > 5 else t[3]
    label = WORDS.get(style) or split_words(style)
    while len(label) > 18 and " " in label:  # room for " (Sport)" and a number
        label = label.rsplit(" ", 1)[0]
    if len(t) > 5 and t[5] in ("formal", "sport", "nightlife") and t[5] not in style:
        suffix = " (" + {"formal": "Formal", "sport": "Sport", "nightlife": "Night"}[t[5]] + ")"
        if len(label + suffix) <= 21:  # room for a number after it
            label += suffix
    return label[:21]


def faces():
    out = []
    for body, rows in picked():
        for name, label in rows:
            out.append({"id": name, "body": body, "label": label, "key": murmur64(name), "group": group_of(name)})
    # Then every other person the game has (people.txt, checked against the game's ped catalogues), in list order.
    taken = {f["id"] for f in out}
    # A model the appearance catalogue already has under another name (ambient_activewear) stays that model.
    doc = json.loads(LARP.read_text(encoding="utf-8"))
    lines = [l.split("|") for l in PEOPLE.read_text(encoding="utf-8").splitlines() if l and not l.startswith("#")]
    offered = taken | {l[1] for l in lines}
    reserved = {int(v["runtime"]["model_key"], 16) for k, v in doc["models"].items()
                if k not in offered and v.get("runtime", {}).get("model_key")}
    seen = {}
    for f in out:
        seen[(f["body"], f["label"])] = seen.get((f["body"], f["label"]), 0) + 1
    lines = [(l[0], l[1], l[2] if len(l) > 2 and l[2] else group_of(l[1])) for l in lines]
    lines.sort(key=lambda l: GROUPS.find(l[2]))  # locals by age, then gangs, police, workers... (stable)
    for body, name, group in lines:
        if name in taken or any(x in name for x in EXCLUDE) or murmur64(name) in reserved:
            continue
        label = auto_label(name)
        n = seen.get((body, label), 0) + 1
        seen[(body, label)] = n
        if n > 1:
            label = (label[:21] + " " + str(n))[:24]
        taken.add(name)
        out.append({"id": name, "body": body, "label": label, "key": murmur64(name), "group": group})
    return out


# The server's appearance catalogue holds at most 1,024 models (msix_gameplay 0.5.2 refuses a larger /models: "has more
# than 1024 models"), and every creator person must be in it so other players see them (runtime-model). So the creator
# offers at most that many minus the catalogue's own models (lucia, jason, ambient_activewear) and the retired people.
# Who is kept when the game has more (0.2.42: 2,042 adult humans): the hand-picked, then locals by age, nightlife, beach
# and sport, gangs, police and security, workers and last the story's named people, each group whole while it fits; the
# group that does not fit keeps men and women in turn.
CATALOGUE_MAX_MODELS = 1024
KEEP_ORDER = "pyxmonbglws"


def capped(rows, room):
    if len(rows) <= room:
        return rows
    hand = {n for _, rows_ in picked() for n, _ in rows_}
    keep = [f for f in rows if f["id"] in hand]
    for g in KEEP_ORDER:
        group = [f for f in rows if f["group"] == g and f["id"] not in hand]
        if len(keep) + len(group) <= room:
            keep += group
            continue
        men = [f for f in group if f["body"] == "male"]
        women = [f for f in group if f["body"] == "female"]
        while len(keep) < room and (men or women):
            for side in (women, men):
                if side and len(keep) < room:
                    keep.append(side.pop(0))
        break
    ids = {f["id"] for f in keep}
    return [f for f in rows if f["id"] in ids]  # in the list's own order


def check_choices(rows, peds_path):
    assert murmur64("player_story000_00") == 0x6B13B6B43F959856, "murmur64 does not match the game's key"
    ids = set()
    for f in rows:
        assert re.fullmatch(r"[a-z0-9_]{1,63}", f["id"]), f["id"]
        assert f["id"] not in ids, "chosen twice: " + f["id"]
        ids.add(f["id"])
        assert all(32 <= ord(c) < 127 and c not in '"\\' for c in f["label"]) and 0 < len(f["label"]) <= 24, f["label"]
        assert not any(x in f["id"] for x in EXCLUDE), "excluded kind of person: " + f["id"]
        assert f["group"] in GROUPS, "%s has no group" % f["id"]
        if f["id"].startswith(("a_", "g_", "ag_")):
            gender = f["id"][2] if f["id"].startswith(("a_", "g_")) else f["id"][-4]  # a_/g_<m|f>_... and ag_..._<m|f>_00
            assert gender == f["body"][0], "%s is not %s" % (f["id"], f["body"])
    keys = [f["key"] for f in rows]
    assert len(set(keys)) == len(keys), "two people share a model key"
    if not peds_path:
        return
    category = {}
    for line in pathlib.Path(peds_path).read_text(encoding="utf-8").splitlines():
        if "|" in line and not line.startswith("#"):
            cat, name = line.split("|", 1)
            category.setdefault(name.split("|")[0].strip().lower(), cat.strip())  # category|model|key|name=...
    for f in rows:
        if f["id"].startswith("ag_"):
            continue  # the online player models are hand-picked (Arcade Games in the ped list)
        cat = category.get(f["id"])
        assert cat and not cat.startswith("Animals") and cat not in ("Mannequins", "Arcade Games"), \
            "%s is not a person in the ped list (%s)" % (f["id"], cat)
        want = ALLOWED_CATEGORIES.get(cat)
        assert want is None or want == f["body"], "%s is listed as %s" % (f["id"], cat)


def outfits_of(rows):
    """{person id: [outfit hash, ...]} from outfits.txt (gen_creator_outfits.py); a person missing there has none."""
    known = {}
    if OUTFITS.exists():
        for line in OUTFITS.read_text(encoding="utf-8").splitlines():
            if line and not line.startswith("#"):
                name, _, hashes = line.partition("|")
                known[name] = [int(h, 16) for h in hashes.split(",") if h]
    out = {}
    for f in rows:
        hashes = known.get(f["id"], [])
        assert len(set(hashes)) == len(hashes) and all(0 < h <= 0xFFFFFFFF for h in hashes), f["id"]
        out[f["id"]] = hashes
    return out


def outfits_inc_text(rows, outfits):
    lines = [
        "// GENERATED by tools/creator/gen_creator_catalogue.py from tools/creator/outfits.txt (gen_creator_outfits.py, the",
        "// game's ped catalogues): each creator person's outfits (its own looks, 32-bit hashes, in catalogue order). Do not",
        "// edit. Included by creator_outfits.hpp, which defines CreatorOutfitList.",
    ]
    flat, lists = [], []
    for f in rows:
        hashes = outfits[f["id"]]
        if hashes:
            lists.append("    CreatorOutfitList{0x%016Xull, %d, %d}," % (f["key"], len(flat), len(hashes)))
            flat += hashes
    lines.append("inline constexpr std::uint32_t creatorOutfitHashes[%d] = {" % max(1, len(flat)))
    for i in range(0, len(flat), 8):
        lines.append("    " + " ".join("0x%08Xu," % h for h in flat[i:i + 8]))
    if not flat:
        lines.append("    0u,")
    lines.append("};")
    lines.append("inline constexpr CreatorOutfitList creatorOutfitLists[%d] = {" % max(1, len(lists)))
    lines += lists or ["    CreatorOutfitList{0, 0, 0},"]
    lines.append("};")
    return "\n".join(lines) + "\n"


def config_text(rows, outfits=None):
    lines = [
        "# online.creator: the people a SixM Online character can be (Tier A creator). GENERATED by",
        "# tools/creator/gen_creator_catalogue.py from its hand-picked list: edit the script and run it again, not this file.",
        "# Each face is one of the game's own people: id = the game's model name, model_key = its 64-bit key (16 hex digits).",
        "",
        "# A first-time character (no saved look) is asked to create one this long after it enters the world.",
        "prompt_delay_s = 12",
        "",
    ]
    for f in rows:
        lines += ["[[faces]]", 'id = "%s"' % f["id"], 'body = "%s"' % f["body"], 'label = "%s"' % f["label"],
                  'model_key = "%016X"' % f["key"]]
        if outfits and outfits.get(f["id"]):
            # The person's own looks (gen_creator_outfits.py): an outfit a character keeps must be one of these.
            lines.append('outfits = "%s"' % ",".join("%08X" % h for h in outfits[f["id"]]))
        lines.append("")
    return "\n".join(lines)


def load_pieces():
    """(slots, pieces) from gen_creator_pieces.py: its SLOTS and pieces.txt."""
    import importlib.util
    spec = importlib.util.spec_from_file_location("gen_creator_pieces", pathlib.Path(__file__).resolve().parent / "gen_creator_pieces.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    rows = mod.read_pieces() if mod.OUT.exists() else []
    slots = [s[0] for s in mod.SLOTS]
    items = set()
    for r in rows:
        assert r["slot"] in slots and r["body"] in "amf" and r["item"] and r["item"] not in items, r
        assert all(32 <= ord(c) < 127 and c not in '"\\' for c in r["name"] + r["colour"]), r
        items.add(r["item"])
    return mod.SLOTS, rows


def pieces_config_text(slots, pieces):
    lines = ["# The clothing and cosmetic pieces a look can wear over its person (tools/creator/gen_creator_pieces.py, the",
             "# game's clothing catalogue): slot = \"ITEM:body,...\" (8 hex digits; body m men, f women, a either).",
             "[pieces]"]
    for slot, _, _, _ in slots:
        here = ["%08X:%s" % (r["item"], r["body"]) for r in pieces if r["slot"] == slot]
        if here:
            lines.append('%s = "%s"' % (slot, ",".join(here)))
    return "\n".join(lines) + "\n"


def pieces_inc_text(slots, pieces):
    lines = [
        "// GENERATED by tools/creator/gen_creator_catalogue.py from tools/creator/pieces.txt (gen_creator_pieces.py, the",
        "// game's clothing catalogue): the creator's slots and pieces. Do not edit. Included by creator_pieces.hpp.",
        "// SIXM_CREATOR_SLOT(id, tab, label, catalogue category); SIXM_CREATOR_PIECE(item, slot index, body 'a'/'m'/'f',",
        "// colour group, parts category, name, colour), expanded only where the includer defines them.",
        "#ifdef SIXM_CREATOR_SLOT",
    ]
    for slot, tab, label, cat in slots:
        lines.append('SIXM_CREATOR_SLOT("%s", "%s", "%s", %d)' % (slot, tab, label, cat))
    lines += ["#endif", "#ifdef SIXM_CREATOR_PIECE"]
    index = {s[0]: i for i, s in enumerate(slots)}
    for r in pieces:
        lines.append('SIXM_CREATOR_PIECE(0x%08Xu, %d, \'%s\', %d, %d, "%s", "%s")' % (
            r["item"], index[r["slot"]], r["body"], r["group"], r["parts"], r["name"], r["colour"]))
    if not pieces:  # no list filled in (tools/gamedata/README.md): one row that is nothing
        lines.append('SIXM_CREATOR_PIECE(0, 255, \'-\', 0, 255, "", "")')
    lines.append("#endif")
    return "\n".join(lines) + "\n"


def larp_catalogue(rows, everyone=()):
    doc = json.loads(LARP.read_text(encoding="utf-8"))
    models = doc["models"]
    ids = {f["id"] for f in rows} | set(everyone)
    keep = {k: v for k, v in models.items() if k not in ids}
    known = {v["runtime"]["model_key"].upper(): k for k, v in keep.items()}
    for f in rows:
        key = "%016X" % f["key"]
        assert key not in known, "%s has the key of catalogue model %s" % (f["id"], known.get(key))
        keep[f["id"]] = {"label": "%s (%s)" % (f["label"], f["body"]), "archetype": "citizen", "support": "experimental",
                         "runtime": {"model_key": key}}
    doc["models"] = keep
    text = json.dumps(doc, indent=2) + "\n"
    etag = hashlib.sha256(json.dumps(doc, separators=(",", ":")).encode()).hexdigest()[:16]
    return text, etag


def inc_text(rows, etag):
    lines = [
        "// GENERATED by tools/creator/gen_creator_catalogue.py: the SixM Online creator's people (Tier A). Do not edit.",
        "// Included by creator_catalogue.hpp. Rows: SIXM_CREATOR_ROW(model key, catalogue id = the game's model name, label,",
        "// body 'm' or 'f', group: 'p' online player, 'y' young, 'x' adult, 'm' middle-aged, 'o' older, 'g' gang, 'l' police",
        "// and security, 'w' workers, 'b' beach and sport, 'n' nightlife, 's' story and mission people), expanded",
        "// only where the includer defines SIXM_CREATOR_ROW.",
        "// The etag of server/data/appearance-catalogue.larp.json with these models (peer.appearance and player.appearance).",
        '#define SIXM_CREATOR_APPEARANCE_ETAG "%s"' % etag,
        "#ifdef SIXM_CREATOR_ROW",
    ]
    for f in rows:
        lines.append('SIXM_CREATOR_ROW(0x%016Xull, "%s", "%s", \'%s\', \'%s\')' % (f["key"], f["id"], f["label"], f["body"][0], f["group"]))
    if not rows:  # no list filled in (tools/gamedata/README.md): one row that is nobody
        lines.append('SIXM_CREATOR_ROW(0, "", "", \'-\', \'-\')')
    lines.append("#endif")
    return "\n".join(lines) + "\n"


def with_reportable(path, rows, base):
    if not path.exists():  # a tree without our own server's settings
        return None
    text = path.read_text(encoding="utf-8")
    ids = base + [f["id"] for f in rows]
    body = [BEGIN, "reportable_base_models = ["]
    line = "  "
    for i, name in enumerate(ids):
        item = '"%s"%s' % (name, "," if i + 1 < len(ids) else "")
        if len(line) + len(item) + 1 > 118:
            body.append(line.rstrip())
            line = "  "
        line += item + " "
    body += [line.rstrip(), "]", END]
    block = "\n".join(body)
    if BEGIN in text:
        pattern = re.compile(re.escape(BEGIN) + r".*?" + re.escape(END), re.S)
        return pattern.sub(lambda _: block, text)
    pattern = re.compile(r'^reportable_base_models = \[[^\]]*\]$', re.M)
    assert pattern.search(text), "%s has no reportable_base_models line" % path
    return pattern.sub(lambda _: block, text, count=1)


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--peds", help="Kerosene's ped list (category|model) to check every choice against")
    p.add_argument("--check", action="store_true", help="fail when a written file is stale")
    a = p.parse_args()
    every = faces()
    check_choices(every, a.peds)
    retired = [f for f in every if f["id"] in RETIRED]
    everyone = {f["id"] for f in every}
    base = [k for k in json.loads(LARP.read_text(encoding="utf-8"))["models"] if k not in everyone]  # lucia, jason...
    rows = capped([f for f in every if f["id"] not in RETIRED], CATALOGUE_MAX_MODELS - len(base) - len(retired))
    # The retired people too, so their old looks still read as "removed"; people left out by the cap are not listed.
    larp, etag = larp_catalogue(rows + retired, everyone)
    outfits = outfits_of(rows)
    slots, pieces = load_pieces()
    outputs = {
        CONFIG: config_text(rows, outfits) + "\n" + pieces_config_text(slots, pieces),
        PIECES_INC: pieces_inc_text(slots, pieces),
        INC: inc_text(rows, etag),
        OUTFITS_INC: outfits_inc_text(rows, outfits),
        LARP: larp,
        PRESET: with_reportable(PRESET, rows, ["lucia", "jason", "ambient_activewear"]),
        HOSTING: with_reportable(HOSTING, rows, ["lucia", "ambient_activewear"]),
    }
    outputs = {k: v for k, v in outputs.items() if v is not None}
    stale = []
    for path, text in outputs.items():
        current = path.read_text(encoding="utf-8").replace("\r\n", "\n") if path.exists() else None
        if current != text:
            stale.append(path)
            if not a.check:
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text(text, encoding="utf-8", newline="\n")
    if a.check and stale:
        print("stale (run tools/creator/gen_creator_catalogue.py): " + ", ".join(str(s.relative_to(ROOT)) for s in stale))
        return 1
    print("%d people (%d male, %d female; %d retired), appearance catalogue etag %s%s" % (
        len(rows), sum(f["body"] == "male" for f in rows), sum(f["body"] == "female" for f in rows), len(RETIRED), etag,
        "" if a.check else ", %d file(s) written" % len(stale)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
