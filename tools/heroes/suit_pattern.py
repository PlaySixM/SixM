"""SixM Heroes: our own pattern for the game's one-piece race suit (docs/developers/HERO_LOOKS.md, "Own costume").

The suit has no picture of its colours. It has a map that says which layer every spot is (1 the item's colour, 2 and 3
black, 4 white), so a new costume is a new map. The pattern is decided here in the body's own space (x across, y to the
back, z up, metres) and laid into the map through the mesh's texture coordinates. Written: pattern/<men|women>.png, all
of it ours: spots the mesh does not use get the nearest spot of the pattern, nothing of the game's map is kept.

    python tools/heroes/suit_pattern.py <men.gltf> <women.gltf>      (the meshes, exported from your own copy of the game)

The meshes are read only; do not commit them. pattern/recipe.json says which map of the game each picture replaces.
"""
import json
import os
import pathlib
import sys

import numpy as np

HERE = pathlib.Path(__file__).resolve().parent / "pattern"
MAIN, BLACK, WHITE = 1, 2, 4
W, H = 1024, 512
BODY = {"men": dict(top=0.0, arm=0.235, cuff=0.43), "women": dict(top=-0.06, arm=0.20, cuff=0.395)}


def pattern(p, b):
    x, y, z = np.abs(p[:, 0]), p[:, 1], p[:, 2]
    top = b["top"]
    out = np.full(len(p), MAIN)
    arm = x > b["arm"]
    chest, leg = ~arm & (z > -0.10), ~arm & (z <= 0.02)
    # the wings: a broad white V from the shoulders to the breastbone, front and back, a dark edge under it
    v, w = z - top - (0.255 + 0.62 * x), 0.085
    for side, lift in ((chest & (y < 0), 0.03), (chest & (y >= 0), 0.0)):
        q = v - lift
        out[side & (np.abs(q) < w / 2)] = WHITE
        out[side & (q <= -w / 2) & (q > -w / 2 - 0.022)] = BLACK
    # dark flanks, drawn in at the waist and running out on the thigh
    out[~arm & (z < 0.27 + top) & (z > -0.62) & (x > 0.13 + np.where(z < 0.04 + top, 0.21, 0.20) * np.abs(z - top - 0.04))] = BLACK
    # white shins and gauntlets, cut on a slant, with a dark edge
    s = z + 0.60 + 0.55 * y
    out[leg & (s < 0)] = WHITE
    out[leg & (s >= 0) & (s < 0.022)] = BLACK
    a = x - (b["cuff"] + 0.35 * (z - 0.10))
    out[arm & (a > 0)] = WHITE
    out[arm & (a <= 0) & (a > -0.02)] = BLACK
    out[(z > 0.555 + top * 1.8) & ~arm] = BLACK  # the collar
    return out


def mesh(path):
    g = json.load(open(path, encoding="utf8"))
    data = [open(os.path.join(os.path.dirname(path), b["uri"]), "rb").read() for b in g["buffers"]]
    kind = {5123: np.uint16, 5125: np.uint32, 5126: np.float32}
    wide = {"SCALAR": 1, "VEC2": 2, "VEC3": 3}

    def read(i):
        a = g["accessors"][i]
        v = g["bufferViews"][a["bufferView"]]
        t, n = np.dtype(kind[a["componentType"]]), wide[a["type"]]
        at, stride = v.get("byteOffset", 0) + a.get("byteOffset", 0), v.get("byteStride", 0) or n * t.itemsize
        raw = np.frombuffer(data[v["buffer"]], np.uint8)[at:]
        rows = np.lib.stride_tricks.as_strided(raw, (a["count"], n * t.itemsize), (stride, 1)).copy()
        return rows.view(t).reshape(a["count"], n)

    q = g["meshes"][0]["primitives"][0]
    return read(q["attributes"]["POSITION"]), read(q["attributes"]["TEXCOORD_0"]), read(q["indices"]).ravel().reshape(-1, 3)


def bake(path, body):
    from scipy.ndimage import distance_transform_edt
    p, uv, tris = mesh(path)
    where = np.full((H, W, 3), np.nan)
    for t in tris:
        u = uv[t] - np.floor(uv[t].mean(0))
        q = u * [W, H] - 0.5
        lo, hi = np.floor(q.min(0)).astype(int), np.ceil(q.max(0)).astype(int) + 1
        x, y = np.meshgrid(np.arange(lo[0], hi[0]), np.arange(lo[1], hi[1]))
        d = (q[1, 0] - q[0, 0]) * (q[2, 1] - q[0, 1]) - (q[1, 1] - q[0, 1]) * (q[2, 0] - q[0, 0])
        if abs(d) < 1e-9:
            continue
        b1 = ((x - q[0, 0]) * (q[2, 1] - q[0, 1]) - (y - q[0, 1]) * (q[2, 0] - q[0, 0])) / d
        b2 = ((q[1, 0] - q[0, 0]) * (y - q[0, 1]) - (q[1, 1] - q[0, 1]) * (x - q[0, 0])) / d
        b0 = 1 - b1 - b2
        k = (b0 >= -0.02) & (b1 >= -0.02) & (b2 >= -0.02)
        where[y[k] % H, x[k] % W] = sum(b[k][:, None] * p[t[i]] for i, b in enumerate((b0, b1, b2)))
    used = ~np.isnan(where[..., 0])
    out = np.zeros((H, W), int)
    out[used] = pattern(where[used], body)
    near = distance_transform_edt(~used, return_distances=False, return_indices=True)
    return out[near[0], near[1]]


def main():
    from PIL import Image
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    HERE.mkdir(exist_ok=True)
    for name, path in zip(BODY, sys.argv[1:]):
        layers = bake(path, BODY[name])
        # the game reads layer n from the value 4n - 2 (2, 6, 10, 14 ...)
        Image.fromarray((layers * 4 - 2).astype(np.uint8)).save(HERE / f"{name}.png", optimize=True)
        print(name, {int(k): int(n) for k, n in zip(*np.unique(layers, return_counts=True))})


if __name__ == "__main__":
    main()
