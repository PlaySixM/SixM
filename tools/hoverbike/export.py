"""The built bike as the files a SixM server sends: export.py <build folder> <out folder> [colour RRGGBB] [atlas|chart]

Per prop a mesh (.sxm: shared/sxm.hpp) and, for `atlas`, its colour texture as PNG and raw RGBA for sixm-compile. Props:
skyhook_shell (with the glass on the donor's glass shader), skyhook_works, skyhook_blade_l, skyhook_blade_r.
`chart` draws every material with one flat cell of the donor's own 5 x 5 colour chart instead of our texture."""
import os
import struct
import sys

import cv2
import numpy as np

import shots
import surface

DISTANCES = (14., 34., 80., 300.)
CHART = {"paint": (0, 3), "dark": (4, 1), "void": (4, 1), "steel": (0, 0), "gun": (0, 2), "fan": (0, 2), "gear": (0, 2), "rubber": (4, 1), "leather": (4, 1), "heat": (0, 2), "lamp": (2, 4), "tail": (4, 4), "glow": (1, 4),
         "hot": (1, 4), "red": (4, 4), "green": (4, 1), "screen": (1, 2), "glass": (0, 2)}


def weld(pos, nrm, uv):
    key = np.concatenate([np.round(pos * 2e4), np.round(nrm * 200), np.round(uv * 16384)], 1).astype(np.int32)
    _, first, index = np.unique(key, axis=0, return_index=True, return_inverse=True)
    index = index.reshape(-1)
    order = np.argsort(first)  # keep the drawing order of the corners: neighbours stay together
    rank = np.empty_like(order)
    rank[order] = np.arange(len(order))
    first, index = first[order], rank[index]
    tri = index.reshape(-1, 3)
    tri = tri[(tri[:, 0] != tri[:, 1]) & (tri[:, 1] != tri[:, 2]) & (tri[:, 0] != tri[:, 2])]
    return pos[first], nrm[first], uv[first], tri


def sxm(levels, materials):
    """levels: [(distance, [(material slot, pos, nrm, uv, tri)])] -> bytes."""
    everything = np.concatenate([p[1] for _, parts in levels for p in parts])
    lo, hi = everything.min(0) - .001, everything.max(0) + .001
    out = [b"SXM1", struct.pack("<HH6fBBH", 1, 0, *lo, *hi, len(levels), len(materials), 0)]
    for m in materials:
        out.append(bytes([len(m)]) + m.encode())
    for distance, parts in levels:
        out.append(struct.pack("<fHH", distance, len(parts), 0))
        for slot, pos, nrm, uv, tri in parts:
            if len(pos) > 65535 or tri.size > 196605:
                raise SystemExit(f"a part is too big: {len(pos)} vertices, {len(tri)} triangles")
            out.append(struct.pack("<BBHII", slot, 3, 0, len(pos), tri.size))
            out += [a.astype("<f4").tobytes() for a in (pos, nrm, uv)]
            index = tri.astype("<u2").tobytes()
            out.append(index)
            out.append(b"\0" * (-sum(map(len, out)) % 4))  # to a multiple of 4 of the file
    return b"".join(out)


def main(source, out, colour="243340", mode="atlas"):
    os.makedirs(out, exist_ok=True)
    data = {n: np.load(os.path.join(source, n + ".npz")) for n in ("shell", "works", "blade", "glass")}
    for name, source_name, flip, extra in (("skyhook_shell", "shell", False, "glass"), ("skyhook_works", "works", False, None), ("skyhook_blade_r", "blade", False, None), ("skyhook_blade_l", "blade", True, None)):
        levels = []
        for i, distance in enumerate(DISTANCES):
            parts = []
            for slot, d in ((0, data[source_name]), (1, data[extra] if extra else None)):
                if d is None or f"pos{i}" not in d:
                    continue
                pos, nrm, uv, mat = (d[f"{k}{i}"] for k in ("pos", "nrm", "uv", "mat"))
                if mode == "chart" and slot == 0:
                    uv = np.repeat(np.array([[(CHART[m][0] + .5) / 5, (CHART[m][1] + .5) / 5] for m in mat], np.float32), 3, 0)
                if flip:
                    pos, nrm = pos * (-1, 1, 1), nrm * (-1, 1, 1)
                    pos, nrm, uv = (a.reshape(-1, 3, a.shape[1])[:, ::-1].reshape(-1, a.shape[1]) for a in (pos, nrm, uv))
                parts.append((slot,) + weld(pos, nrm, uv))
            levels.append((distance, parts))
        blob = sxm(levels, ["body", "glass"] if extra else ["body"])
        with open(os.path.join(out, name + ".sxm"), "wb") as f:
            f.write(blob)
        print(name, len(blob), "bytes;", [sum(len(p[4]) for p in parts) for _, parts in levels], "triangles,", [sum(len(p[1]) for p in parts) for _, parts in levels], "vertices")
        if mode == "atlas":
            rgb = surface.for_stock(np.load(os.path.join(source, source_name + ".tex.npy")).astype(np.float32), shots.hexcolour(colour))
            rgb = np.clip(rgb, 0, 1)
            rgb = np.where(rgb <= .0031308, rgb * 12.92, 1.055 * rgb ** (1 / 2.4) - .055)
            rgb = (rgb * 255 + .5).astype(np.uint8)
            cv2.imwrite(os.path.join(out, name + ".png"), rgb[..., ::-1])
            np.dstack([rgb, np.full(rgb.shape[:2], 255, np.uint8)]).tofile(os.path.join(out, name + ".rgba"))
            print("  texture", rgb.shape[1], "x", rgb.shape[0])


if __name__ == "__main__":
    main(*sys.argv[1:])
