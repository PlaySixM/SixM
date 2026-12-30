"""Drive the developer CLI and real server checks from a clean folder."""
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

repo = Path(__file__).resolve().parents[1]
tool = repo / "tools/content/sixm-content.py"
server = Path(sys.argv[1]).resolve()


def build(src, dest, error=None):
    p = subprocess.run([sys.executable, tool, src, dest, "--server", server], capture_output=True, text=True, timeout=120)
    if error:
        assert p.returncode and error in p.stderr, (error, p.stderr, p.stdout)
        return
    assert not p.returncode, p.stderr
    manifest = json.loads((dest / "assets.json").read_text())
    for name, entry in manifest["files"].items():
        data = (dest / "stream" / name).read_bytes()
        assert entry == {"bytes": len(data), "sha256": hashlib.sha256(data).hexdigest()}
    assert manifest["bytes"] == sum(f["bytes"] for f in manifest["files"].values())
    return manifest


with tempfile.TemporaryDirectory(prefix="sixm authoring ") as tmp:
    root = Path(tmp)
    sample = repo / "server/examples/content-source/marina.showroom"
    first = build(sample, root / "lot")
    assert set(first["files"]) == {"models/coupe.sxm", "textures/badge.png"}
    build(sample, root / "lot", "never overwritten")
    src = root / "example"
    src.mkdir()
    out = root / "game"
    recipe = src / "resource.toml"
    header = '[resource]\nid = "test.model"\n'
    recipe.write_text(header + '[stream.models]\ncone = "cone.gltf"\n')
    buf = struct.pack("<9f3H", 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 1, 2)
    (src / "data.bin").write_bytes(buf)
    doc = {"asset": {"version": "2.0"}, "buffers": [{"uri": "data.bin", "byteLength": len(buf)}],
           "bufferViews": [{"buffer": 0, "byteLength": 36}, {"buffer": 0, "byteOffset": 36, "byteLength": 6}],
           "accessors": [{"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3"},
                         {"bufferView": 1, "componentType": 5123, "count": 3, "type": "SCALAR"}],
           "meshes": [{"primitives": [{"attributes": {"POSITION": 0}, "indices": 1}]}]}
    gltf = src / "cone.gltf"
    for count, message in [(65536, "65535"), (4, "buffer view")]:
        doc["accessors"][0]["count"] = count
        gltf.write_text(json.dumps(doc))
        build(src, out, message)
        assert not out.exists()
    doc["accessors"][0]["count"] = 3
    gltf.write_text(json.dumps(doc))
    recipe.write_text(header + '[stream.models]\ncone = "cone.gltf"\n[stream.sounds]\nbeep = "beep.opus"\n')
    sound = src / "beep.opus"
    sound.write_bytes(b"wrong")
    build(src, out, "Ogg Opus")
    assert not out.exists()
    sound.write_bytes((repo / "server/examples/example.stream/stream/sounds/horn.opus").read_bytes())
    expected = {"models/cone.sxm", "sounds/beep.opus"}
    try:
        from PIL import Image
    except ImportError:
        print("DDS skipped, Pillow is optional")
    else:
        Image.new("RGBA", (32, 32), "green").save(src / "sign.dds")
        recipe.write_text(recipe.read_text() + '[stream.textures]\nsign = "sign.dds"\n')
        expected.add("textures/sign.png")
    assert set(build(src, out)["files"]) == expected
    assert not any(p.suffix in {".lua", ".dll", ".asi", ".exe", ".zdr"} for p in (out / "stream").rglob("*"))
    print("Content builder passed", sorted(expected))
