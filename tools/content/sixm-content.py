#!/usr/bin/env python3
"""Build a data-only SixM resource with the installed server's own validators."""
import argparse
import base64
import hashlib
import json
import math
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile
import tomllib

MIB = 1024 * 1024
DONOR = "prop_am_camera_action_01a"


def check(ok, message):
    if not ok:
        raise ValueError(message)


def source(root, name, limit):
    check(isinstance(name, str) and re.fullmatch(r"[a-zA-Z0-9_-][a-zA-Z0-9_./-]*", name),
          f"Invalid source path {name!r}")
    path = (root / name).resolve(strict=True)
    check(path.is_relative_to(root) and path.is_file(), f"{name} must be a file inside the source folder")
    check(0 < path.stat().st_size <= limit, f"{name} must be 1 to {limit} bytes")
    return path


def integer(n, limit, what):
    check(type(n) is int and 0 <= n <= limit, f"{what} must be an integer from 0 to {limit}")
    return n


def gltf_obj(path, output):
    """One static mesh, baked transforms. Convert right-handed Y up to right-handed Z up."""
    doc = json.loads(path.read_bytes())
    check(doc["asset"]["version"] == "2.0" and not doc.get("extensionsRequired"), "Export plain glTF 2.0")
    check(len(doc["meshes"]) == 1 and len(doc["buffers"]) == 1 and not doc.get("skins"),
          "Export one static mesh with one buffer")
    nodes = doc.get("nodes", [])
    check(sum("mesh" in n for n in nodes) <= 1 and all(n.get("mesh", 0) == 0 and not
          {"translation", "rotation", "scale", "matrix", "skin"}.intersection(n) for n in nodes),
          "Apply transforms and join instances before exporting")
    buf = doc["buffers"][0]
    uri = buf["uri"]
    if uri.startswith("data:application/octet-stream;base64,"):
        data = base64.b64decode(uri.split(",", 1)[1], validate=True)
    else:
        check(uri.lower().endswith(".bin"), "Use a local .bin or embedded buffer")
        data = source(path.parent, uri, 32 * MIB).read_bytes()
    check(len(data) == buf["byteLength"], "Buffer byteLength does not match the file")

    def read(index, shape, maximum):
        a = doc["accessors"][integer(index, len(doc["accessors"]) - 1, "Accessor")]
        check(a["type"] == shape and "sparse" not in a and not a.get("normalized"),
              f"Use dense {shape} accessors without normalization")
        kind = a["componentType"]
        check(kind in ((5121, 5123, 5125) if shape == "SCALAR" else (5126,)),
              "Use float32 geometry and unsigned integer indices")
        view = doc["bufferViews"][integer(a["bufferView"], len(doc["bufferViews"]) - 1, "Buffer view")]
        check(view["buffer"] == 0, "Only one buffer is supported")
        item = struct.Struct("<" + {"VEC3": "3", "VEC2": "2", "SCALAR": ""}[shape]
                             + {5126: "f", 5121: "B", 5123: "H", 5125: "I"}[kind])
        stride = integer(view.get("byteStride", item.size), 252, "Stride")
        start = integer(view.get("byteOffset", 0), len(data), "View start")
        end = start + integer(view["byteLength"], len(data), "View length")
        offset = start + integer(a.get("byteOffset", 0), len(data), "Accessor start")
        count = integer(a["count"], maximum, f"{shape} count")
        check(count > 0 and stride >= item.size and offset + (count - 1) * stride + item.size <= end <= len(data),
              f"{shape} data exceeds its buffer view or has an invalid stride")
        for i in range(count):
            values = item.unpack_from(data, offset + i * stride)
            check(all(map(math.isfinite, values)), "Geometry contains a non-finite number")
            yield values

    base = uv = normal = triangles = 0
    with output.open("w", encoding="ascii") as out:
        primitives = doc["meshes"][0]["primitives"]
        check(1 <= len(primitives) <= 64, "Use 1 to 64 mesh parts")
        for part in primitives:
            check(part.get("mode", 4) == 4 and not part.get("targets"), "Export static triangles")
            attrs = part["attributes"]
            print("usemtl slot" + str(integer(part.get("material", 0), 3, "Donor material")), file=out)
            count = 0
            for x, y, z in read(attrs["POSITION"], "VEC3", min(65535, 524288 - base)):
                print("v", x, -z, y, file=out)
                count += 1
            has_uv, has_normal = "TEXCOORD_0" in attrs, "NORMAL" in attrs
            if has_uv:
                for i, (u, v) in enumerate(read(attrs["TEXCOORD_0"], "VEC2", count), 1):
                    print("vt", u, 1 - v, file=out)
                check(i == count, "UV count differs from vertex count")
            if has_normal:
                for i, (x, y, z) in enumerate(read(attrs["NORMAL"], "VEC3", count), 1):
                    print("vn", x, -z, y, file=out)
                check(i == count, "Normal count differs from vertex count")
            indices = (i for i, in read(part["indices"], "SCALAR", 3000000)) if "indices" in part else range(count)
            face = []
            for i in indices:
                check(i < count, "Triangle index exceeds vertex count")
                corner = str(base + i + 1)
                if has_uv or has_normal:
                    corner += "/" + (str(uv + i + 1) if has_uv else "")
                if has_normal:
                    corner += "/" + str(normal + i + 1)
                face.append(corner)
                if len(face) == 3:
                    triangles += 1
                    check(triangles <= 1000000, "Too many triangles (maximum 1000000)")
                    print("f", *face, file=out)
                    face.clear()
            check(not face, "Incomplete triangle")
            base += count
            uv += count if has_uv else 0
            normal += count if has_normal else 0


def run(server, *args):
    result = subprocess.run([server, *args], capture_output=True, encoding="utf8", errors="replace", timeout=90)
    check(result.returncode == 0, (result.stdout + result.stderr).strip() or "Server tool failed")


def build(root, output, server):
    recipe = tomllib.loads(source(root, "resource.toml", 256 * 1024).read_text("utf8"))
    rid = recipe["resource"]["id"]
    check(re.fullmatch(r"[a-z][a-z0-9_.-]{2,47}", rid), "Use a lowercase resource ID")
    prefix = re.sub("[^a-z0-9]", "_", rid) + "_"
    spec = recipe["stream"]
    check(not spec.get("vehicles"), "Vehicle handling and collision are unqualified. Use models for a display prop.")
    check(set(spec) <= {"models", "textures", "sounds"}, "Expected [stream.models], [stream.textures] or [stream.sounds]")
    check(all(isinstance(v, dict) for v in spec.values()) and 1 <= sum(map(len, spec.values())) <= 512,
          "List 1 to 512 named assets")
    check(not output.exists() and not output.is_symlink(), "Choose a new output directory. Existing data is never overwritten.")
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output.parent) as tmp:
        parent = Path(tmp) / "resources"
        staged = parent / rid
        dest = staged / "stream"
        dest.mkdir(parents=True)
        (staged / "resource.toml").write_text(
            f'[resource]\nid = "{rid}"\nversion = "1.0.0"\nscripts = ["main.lua"]\n\n[client]\nstream = "stream"\n', "utf8")
        # The server requires a script. This fixed stub stays outside the client stream.
        (staged / "main.lua").write_text("-- SixM content resource\n", "ascii")
        manifest, textures, entries = [], [], {}
        total = 0
        for group, items in spec.items():
            (dest / group).mkdir()
            for name, filename in sorted(items.items()):
                check(re.fullmatch("[a-z][a-z0-9_]{2,62}", name) and len(prefix + name) <= 63,
                      f"Invalid or too long asset name {name!r}")
                src = source(root, filename, {"models": 64, "textures": 16, "sounds": 8}[group] * MIB)
                ext = src.suffix.lower()
                target = dest / group / (name + {"models": ".sxm", "textures": ".png", "sounds": ".opus"}[group])
                if group == "models":
                    check(ext in (".obj", ".gltf"), f"{filename} needs OBJ or glTF 2.0. Export FBX to OBJ first.")
                    if ext == ".gltf":
                        obj = Path(tmp) / "mesh.obj"
                        gltf_obj(src, obj)
                        src = obj
                    run(server, "--make-sxm", src, target)
                    manifest.append(f'[[model]]\nname = "{prefix}{name}"\nfile = "models/{name}.sxm"\ndonor = "{DONOR}"\n')
                elif group == "textures":
                    check(ext in (".png", ".dds"), f"{filename} needs PNG or DDS")
                    if ext == ".dds":
                        from PIL import Image
                        with Image.open(src, formats=["DDS"]) as image:
                            check(max(image.size) <= 4096, f"{filename} exceeds 4096 pixels per side")
                            image.convert("RGBA").save(target)
                    else:
                        target.write_bytes(src.read_bytes())
                    textures.append(f"textures/{name}.png")
                else:
                    check(ext in (".ogg", ".opus"), f"{filename} needs Ogg Opus")
                    target.write_bytes(src.read_bytes())
                size = target.stat().st_size
                total += size
                check(total <= 128 * MIB, "Stream resource exceeds 128 MiB")
                entries[target.relative_to(dest).as_posix()] = dict(bytes=size, sha256=hashlib.sha256(target.read_bytes()).hexdigest())
        if textures:
            manifest.append(f'[[texture]]\ndictionary = "{prefix}textures"\nfiles = {json.dumps(textures)}\n')
        (dest / "stream.toml").write_text("\n".join(manifest), "utf8")
        (staged / "assets.json").write_text(json.dumps(dict(resource=rid, bytes=total, files=entries), indent=2) + "\n", "utf8")
        run(server, "--check-resources", parent)
        staged.rename(output)
        print(f"{rid} built in {output} ({len(entries)} files, {total} bytes). Models are display props only.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--server", type=Path, required=True, help="Path to your trusted SixM server executable")
    args = parser.parse_args()
    try:
        build(args.source.resolve(strict=True), args.output.absolute(), args.server.resolve(strict=True))
    except (ValueError, TypeError, AttributeError, OSError, ImportError, KeyError, IndexError, OverflowError,
            RecursionError, struct.error, subprocess.TimeoutExpired, NotImplementedError) as error:
        sys.exit(f"Build failed. {error}")
