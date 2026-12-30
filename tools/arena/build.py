"""SixM Arcade's own pieces: build.py <out folder> [preview folder]

One box with cut edges a piece (shared/arena.hpp Kind), its lines and symbol lying on it, as the files a player's SixM builds
the game's props from (<name>.sxm, content/own-models): every kind in all eight colours, a symbol on tiles and slabs.
Glass has none: only the game's own pane can be seen through. Colours, sizes and symbols are read from shared/arena.hpp and
adapters/larp/arena_symbols.hpp, so they cannot differ. With a preview folder: pictures by day and at dusk without a window
(tools/hoverbike/render.cpp, SIXM_RENDER names the program). Python 3 with numpy and opencv."""
import os
import re
import sys

import cv2
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(ROOT, "tools", "hoverbike"))
import export  # noqa: E402
import shots  # noqa: E402


def read(path):
    with open(os.path.join(ROOT, path), encoding="utf-8") as f:
        return f.read()


rules, signs = read("shared/arena.hpp"), read("adapters/larp/arena_symbols.hpp")
COLOURS = re.findall(r'"(\w+)"', re.search(r"colourNames\{(.*?)\}", rules).group(1))
RGB = [int(v, 16) for v in re.findall(r"0x(\w+)", re.search(r"colourRgb\{(.*?)\}", rules).group(1))]
SYMBOLS = re.findall(r'"(\w*)"', re.search(r"symbolNames\{(.*?)\}", rules).group(1))
SIZE = {n: tuple(float(v.strip(" f")) for v in s.split(",")) for n, s in re.findall(r'\{"(\w+)", \{([^}]*)\}\}', rules)}
STROKES = {}
for name, body in re.findall(r"constexpr std::array (\w+)\{(.*?)\};", signs, re.S):
    STROKES[name] = [[float(v.strip(" f")) for v in q.split(",")] for q in re.findall(r"ArenaStroke\{([^}]*)\}", body)]

# The colours are the stock prop's own: the texture of its shader 3 is a chart of 5 x 5 flat colours, and a face is a spot of it
# (column, row). A picture inside the model is not drawn by the game (12-27, in the game), and this way nothing is painted at all.
CHART = [["B9B9B4", "7C8A7E", "3B2A22", "A4512D", "1F7F80"], ["E6E6E2", "8B8B8B", "3F8A4A", "4A5568", "17171A"], ["2F3A46", "6F8499", "6CC24A", "2F5FB3", "C27C93"],
         ["2B2B2D", "1F4A33", "C79A3A", "5E2F5C", "7A1F24"], ["F2D23C", "F0A02C", "F8F8F8", "58B4E8", "D93A34"]]
NIGHT, WHITE, AMBER, SKY, SLATE, PINK = (4, 1), (2, 4), (1, 4), (3, 4), (0, 2), (4, 2)
# The field, its edge and its symbol, by the names of shared/arena.hpp.
LOOK = {"base": (SLATE, SKY, None), "coral": ((4, 4), WHITE, NIGHT), "amber": (AMBER, WHITE, NIGHT), "lime": ((2, 2), WHITE, NIGHT), "cyan": (SKY, WHITE, NIGHT),
        "violet": ((3, 3), WHITE, WHITE), "white": (WHITE, NIGHT, NIGHT), "dark": (NIGHT, PINK, PINK)}
RAISED = .012  # metres a line or a symbol lies above its face


def rgb(v):
    return np.array([v >> 16 & 255, v >> 8 & 255, v & 255], np.float32)


def spot(swatch, a=0., b=0.):
    """A point of a swatch; a and b, -.5 to .5, move it a little, so that a face has a direction for its surface."""
    return (swatch[0] + .5 + a * .1) / 5, (swatch[1] + .5 - b * .1) / 5


def box(kind, cut, colour):
    """Corners of a box with its edges cut by `cut` metres, the origin in the middle of the top: pos, normal, uv a corner."""
    size = np.array(SIZE[kind])
    middle, half = np.array([0, 0, -size[2] / 2]), size / 2
    field, line, ink = LOOK[colour]
    plate = kind in ("tile", "slab", "floor", "ramp")
    pos, nrm, uv = [], [], []

    def face(points, normals, swatch):
        c = np.cross(points[1] - points[0], points[2] - points[0])
        if np.dot(c, sum(normals)) < 0:
            points, normals = points[::-1], normals[::-1]
        corner = ((-.5, -.5), (.5, -.5), (.5, .5), (-.5, .5))
        for i in range(1, len(points) - 1):
            for k in (0, i, i + 1):
                pos.append(points[k] + middle), nrm.append(normals[k]), uv.append(spot(swatch, *corner[k % 4]))
    for axis in range(3):
        for sign in (1, -1):
            n = np.eye(3)[axis] * sign
            u, v = np.eye(3)[(axis + 1) % 3], np.eye(3)[(axis + 2) % 3]
            hu, hv = half[(axis + 1) % 3] - cut, half[(axis + 2) % 3] - cut
            face([n * half[axis] + u * a * hu + v * b * hv for a, b in ((1, 1), (-1, 1), (-1, -1), (1, -1))], [n] * 4,
                 field if axis == 2 or not plate else NIGHT)
    if cut:
        for a in range(3):  # the twelve cut edges
            for b in range(a + 1, 3):
                c = 3 - a - b
                for sa in (1, -1):
                    for sb in (1, -1):
                        na, nb, w = np.eye(3)[a] * sa, np.eye(3)[b] * sb, np.eye(3)[c] * (half[c] - cut)
                        pa, pb = na * half[a] + nb * (half[b] - cut), nb * half[b] + na * (half[a] - cut)
                        face([pa + w, pb + w, pb - w, pa - w], [na, nb, nb, na], line)
        for sa in (1, -1):
            for sb in (1, -1):
                for sc in (1, -1):
                    s = np.array([sa, sb, sc])
                    pts = [s * (half - cut * (1 - np.eye(3)[k])) for k in range(3)]
                    face(pts, [np.eye(3)[k] * s[k] for k in range(3)], line)

    def side(axis, sign):
        """A face to lie on: from its own two directions, in metres from its middle, to the piece."""
        n = np.eye(3)[axis] * sign
        up = np.eye(3)[1] if axis == 2 else np.eye(3)[2]
        right = np.cross(up, n)
        wide, high = (abs(np.dot(size, v)) for v in (right, up))
        return wide, high, lambda pts, swatch: face([n * (half[axis] + RAISED) + right * x + up * y for x, y in pts], [n] * len(pts), swatch)

    def bar(lay, p, q, thick, swatch):
        p, q = np.array(p, float), np.array(q, float)
        way = (q - p) / max(1e-6, np.linalg.norm(q - p))
        off = np.array([-way[1], way[0]]) * thick / 2
        lay([p + off, q + off, q - off, p - off], swatch)
    tops = [(2, 1)] if plate else [(1, 1), (1, -1)] if kind == "wall" else [(2, 1), (0, 1), (0, -1), (1, 1), (1, -1)] if kind == "block" else []
    for axis, sign in tops:
        wide, high, lay = side(axis, sign)
        if cut:  # a line all around, and the seams of what is made of several plates
            t, x, y = min(.14, min(wide, high) * .05), wide / 2 - cut - .02, high / 2 - cut - .02
            for p, q in (((-x, y - t / 2), (x, y - t / 2)), ((-x, -y + t / 2), (x, -y + t / 2)), ((-x + t / 2, -y + t), (-x + t / 2, y - t)), ((x - t / 2, -y + t), (x - t / 2, y - t))):
                bar(lay, p, q, t, line)
            grid = 0 if kind in ("tile", "block") else 4 if kind in ("slab", "floor") else 2
            for k in np.arange(grid, wide - .01, grid) if grid else ():
                bar(lay, (k - wide / 2, -y + t), (k - wide / 2, y - t), .07, NIGHT)
            for k in np.arange(grid, high - .01, grid) if grid else ():
                bar(lay, (-x + t, k - high / 2), (x - t, k - high / 2), .07, NIGHT)
        symbol = SYMBOLS[COLOURS.index(colour)] if kind in ("tile", "slab") else ""
        if symbol and ink:
            r = min(wide, high) * .30
            for a, b, c, d in STROKES[symbol]:
                p, q = np.array([a, b]) * r, np.array([c, d]) * r
                way = (q - p) / max(1e-6, np.linalg.norm(q - p))
                bar(lay, p - way * r * .05, q + way * r * .05, r * .23, ink)
    if kind == "beam":  # bands across: a thing that moves
        for axis, sign in ((2, 1), (2, -1), (1, 1), (1, -1)):
            wide, high, lay = side(axis, sign)
            for k in np.arange(-wide / 2 + .8, wide / 2 - .4, 1.6):
                y, lean = high / 2 - cut, high * .25
                lay([(k - .28 + lean, y), (k + .28 + lean, y), (k + .28 - lean, -y), (k - .28 - lean, -y)], AMBER if colour in ("base", "dark", "violet") else NIGHT)
    if kind == "pillar":
        for axis, sign in ((0, 1), (0, -1), (1, 1), (1, -1)):
            wide, high, lay = side(axis, sign)
            for k in (high / 2 - .5, -high / 2 + .5):
                bar(lay, (-wide / 2 + cut, k), (wide / 2 - cut, k), .18, line)
    return np.array(pos, np.float32), np.array(nrm, np.float32), np.array(uv, np.float32)


def pieces():
    for kind in SIZE:
        if kind == "glass":
            continue
        for c in range(len(COLOURS)):
            yield f"arena_{kind}_{COLOURS[c]}", kind, c


def main(out, preview=None):
    os.makedirs(out, exist_ok=True)
    lines, made = [], {}
    for name, kind, colour in pieces():
        cut = min(.04, min(SIZE[kind]) * .1)
        near, far = box(kind, cut, COLOURS[colour]), box(kind, 0, COLOURS[colour])
        blob = export.sxm([(60., [(0,) + export.weld(*near)]), (500., [(0,) + export.weld(*far)])], ["body"])
        with open(os.path.join(out, name + ".sxm"), "wb") as f:
            f.write(blob)
        lines.append(f"sixm_{name} {name} 500 3 chart")
        made[name] = (near, name)
    print("\n".join(lines))
    if preview:
        pictures(preview, made)


def pictures(folder, made):
    os.makedirs(folder, exist_ok=True)

    def stage(sky):
        s = shots.Scene()
        s.sky = sky
        chart = np.array([[rgb(int(c, 16)) for c in row] for row in CHART], np.float32).repeat(32, 0).repeat(32, 1)
        ids = dict.fromkeys(made, s.material((1, 1, 1), rough=.6, albedo=s.texture(shots.srgb(chart / 255))))

        def put(name, at, turn=None):
            pos, nrm, uv = made[name][0]
            s.add(pos, nrm, uv, np.arange(len(pos)).reshape(-1, 3), ids[name], turn, at)
        for i in range(8):
            put(f"arena_tile_{COLOURS[i]}", (4 * (i % 4) - 6, 4 * (i // 4), 0))
        for i in range(4):
            put("arena_tile_base", (4 * i - 6, -4, 0))
        put("arena_floor_base", (0, 14, 0)), put("arena_slab_coral", (13, 0, 0)), put("arena_slab_cyan", (-13, 0, 0))
        put("arena_wall_base", (-6, 16, 4)), put("arena_block_base", (5, 10, 2)), put("arena_pillar_base", (7, 18, 6))
        put("arena_beam_base", (0, 13, .9), shots.rotation((0, 0, 1), .3)), put("arena_ramp_base", (12, 8, .9), shots.rotation((1, 0, 0), .25))
        return s
    for name, sky in (("day", shots.noon()), ("dusk", shots.dusk())):
        s = stage(sky)
        for view, eye, to, fov in (("stage", (-9, -19, 11), (0, 3, 0), 46), ("player", (-1, -7.5, 1.7), (0, 4, .3), 60)):
            cv2.imwrite(os.path.join(folder, f"{name}-{view}.png"), s.render(eye, to, fov, (1280, 720), 48))


if __name__ == "__main__":
    main(*sys.argv[1:])
