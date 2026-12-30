"""Only service.json (and the private official/ folder) names a service of one distribution. This test reads the program's
code and data and fails on an address, id or key of the official services anywhere else, so that a build made from this
source never talks to them by accident. Run: python tests/service_places.py [source folder]"""
import pathlib
import re
import sys

root = pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else pathlib.Path(__file__).resolve().parents[1])
WORDS = re.compile(r"sixm\.win|pooop\.fun|discord\.gg/", re.I)
FOLDERS = ["CMakeLists.txt", "cmake", "adapters", "client", "server", "shared", "networking", "protocol", "directory", "sdk",
           "content", "tools/creator", "tools/data", "tools/gamedata", "tools/menu", "tools/furniture", "service.json"]
# The files of the phone's market page belong to that service (CMakeLists.txt builds without them); the presets of the
# official servers name their account service, as every server's own gameplay.toml does.
OWN = re.compile(r"^(client/(phone_(market\.cpp|panel|mobile|surface|grant)|handset_lab)|server/presets/)")
bad = []
for top in FOLDERS:
    base = root / top
    for p in ([base] if base.is_file() else sorted(base.rglob("*"))):
        if not p.is_file() or p.suffix.lower() in (".sxm", ".png", ".opus") or "__pycache__" in p.parts:
            continue
        name = p.relative_to(root).as_posix()
        if OWN.match(name):
            continue
        for n, line in enumerate(p.read_text(encoding="utf-8", errors="replace").splitlines(), 1):
            if WORDS.search(line):
                bad.append(f"{name}:{n}: {line.strip()[:160]}")
print("\n".join(bad) if bad else "service places: only service.json names a service")
sys.exit(1 if bad else 0)
