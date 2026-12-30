"""Builds the Skyhook: build.py <folder> [size]. Writes model.npz pieces and textures; nothing here needs the game."""
import os
import sys

import numpy as np

import forge
import skyhook
import surface
import unwrap

GROUPS = {"shell": ("paint", "dark", "leather", "lamp", "tail", "screen", "void", "red", "green", "rubber", "gear", "heat", "glow", "hot", "fan")}  # the rest is "works"; a prop holds about 50,000 triangles a level (sixm-compile: 65,536 corner references)


def group_of(p):
    for g, mats in GROUPS.items():
        if p.mat in mats:
            return g
    return "works"


def assemble():
    """{prop: [parts of each level]}; "blade" is both right fins in one prop, the left ones its mirror image."""
    out = {"shell": [], "works": [], "blade": [], "glass": []}
    for lod in range(4):
        body = skyhook.body(lod)
        for g in ("shell", "works"):
            out[g].append([p for p in body if group_of(p) == g])
        out["blade"].append(skyhook.fins(lod))
        out["glass"].append(skyhook.glass(lod))
    return out


def main(folder, size=2048):
    os.makedirs(folder, exist_ok=True)
    props = assemble()
    solid = None
    for name in ("shell", "works", "blade", "glass"):
        levels = props[name]
        px = {"shell": size, "works": size, "blade": size // 2, "glass": 128}[name]
        density, _ = unwrap.unwrap(levels, px, weights={"void": .2, "rubber": .5, "dark": .7, "leather": .75, "gun": .7})
        if solid is None:
            solid = [[p for g in ("shell", "works") for p in props[g][lod]] for lod in range(4)]
            for p in sum(solid, []):
                p.nrm = forge.finish(p)
        own = [p for parts in levels for p in parts if p.mirror is None]
        shade = solid if name in ("shell", "works") else levels
        baked, part = surface.bake_levels([(shade[i], [p for p in parts if p.mirror is None]) for i, parts in enumerate(levels) if parts], px, 96 if size >= 2048 else 48)
        tex = surface.paint(baked, part, own, px)
        np.save(os.path.join(folder, name + ".tex.npy"), tex.astype(np.float16))
        data = {}
        for i, parts in enumerate(levels):
            if parts:
                data[f"pos{i}"] = np.concatenate([p.pos[p.tri].reshape(-1, 3) for p in parts]).astype(np.float32)
                data[f"nrm{i}"] = np.concatenate([p.nrm.reshape(-1, 3) for p in parts]).astype(np.float32)
                data[f"uv{i}"] = np.concatenate([p.uv.reshape(-1, 2) for p in parts]).astype(np.float32)
                data[f"mat{i}"] = np.concatenate([[p.mat] * len(p.tri) for p in parts])
        np.savez(os.path.join(folder, name + ".npz"), **data)
        print(name, px, "texels, %.0f a metre;" % density, "triangles", [sum(len(p.tri) for p in q) for q in levels])


if __name__ == "__main__":
    main(sys.argv[1], int(sys.argv[2]) if len(sys.argv) > 2 else 2048)
