"""Bakes and paints the textures of a group of parts: colour, a paint mask (servers choose the colour), roughness and
metal. Everything is a function of the place on the bike, so seams in texture space do not show."""
import os
import struct
import subprocess
import tempfile

import cv2
import numpy as np

import shots
import skyhook


def hash3(i, seed):
    h = (i[:, 0].astype(np.uint32) * np.uint32(374761393)) ^ (i[:, 1].astype(np.uint32) * np.uint32(668265263)) ^ (i[:, 2].astype(np.uint32) * np.uint32(2147483647)) ^ np.uint32(seed * 1274126177 & 0xFFFFFFFF)
    h = (h ^ (h >> np.uint32(13))) * np.uint32(1274126177)
    h = (h ^ (h >> np.uint32(15))) * np.uint32(2246822519)
    return ((h ^ (h >> np.uint32(16))) & np.uint32(0xFFFFFF)).astype(np.float32) / 0xFFFFFF


def noise(p, scale, seed=0, octaves=1):
    """Smooth 3D noise 0..1; scale: cells a metre, one number or one per axis."""
    total, weight, w = 0, 0, 1.
    s = np.broadcast_to(np.asarray(scale, np.float32), (3,)).copy()
    for o in range(octaves):
        q = p * s + 100
        i = np.floor(q).astype(np.int64)
        f = (q - i).astype(np.float32)
        f = f * f * (3 - 2 * f)
        v = 0
        for c in range(8):
            d = np.array([c & 1, c >> 1 & 1, c >> 2 & 1])
            k = np.prod(np.where(d, f, 1 - f), axis=1)
            v = v + k * hash3(i + d, seed + o * 17)
        total, weight, w, s = total + v * w, weight + w, w * .5, s * 2.03
    return total / weight


def step(a, b, x):
    t = np.clip((x - a) / (b - a), 0, 1)
    return t * t * (3 - 2 * t)


def bake(solid, own, size, rays=96):
    """solid: parts that cast shade; own: parts with texture space. Returns per texel arrays and the triangle's part."""
    def raw(parts, uv):
        rows = []
        for p in parts:
            u = p.uv.reshape(-1, 2) if uv else np.zeros((len(p.tri) * 3, 2))
            rows.append(np.concatenate([p.pos[p.tri].reshape(-1, 3), p.nrm.reshape(-1, 3), u], 1).astype(np.float32).reshape(-1, 24))
        return np.concatenate(rows)
    with tempfile.TemporaryDirectory() as d:
        a, b = os.path.join(d, "a"), os.path.join(d, "b")
        with open(a, "wb") as f:
            for q in (raw(solid, False), raw(own, True)):
                f.write(struct.pack("<i", len(q)))
                f.write(q.tobytes())
        subprocess.run([shots.RENDER, "bake", a, b, str(size), str(rays), str(shots.THREADS)], check=True, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        out = np.fromfile(b, np.float32).reshape(size * size, 9)
    part = np.repeat(np.arange(len(own)), [len(p.tri) for p in own])
    return out, part


def bake_levels(levels, size, rays=96):
    """levels: (solid, own) of each level of detail. Each is shaded by itself: a far level lies a little under the near
    one and would be dark all over."""
    whole, parts, first = None, [], 0
    for solid, own in levels:
        out, part = bake(solid, own, size, rays)
        out[:, 8] += np.where(out[:, 8] > 0, first, 0)
        first += len(part)
        parts += own
        whole = out if whole is None else np.where(whole[:, 8:] > 0, whole, out)
    return whole, np.repeat(np.arange(len(parts)), [len(p.tri) for p in parts])


FLAT = {  # colour (sRGB), metal, roughness
    "paint": ("C8C8C8", .55, .26), "dark": ("1D1E20", .10, .50), "void": ("08080A", 0, .9), "steel": ("A8A49D", 1, .29), "gun": ("626262", .9, .40), "gear": ("746F66", .85, .46), "rubber": ("1B1B1C", 0, .74),
    "leather": ("211F1D", 0, .80), "heat": ("8E877E", 1, .38), "lamp": ("E9EEF2", 0, .12), "tail": ("D0662A", 0, .3), "glow": ("F09A28", 0, .3), "hot": ("FFA23A", 0, .3), "fan": ("A3A5A8", .35, .42), "red": ("B4160E", 0, .38),
    "green": ("2B7A33", 0, .38), "screen": ("20313C", 0, .15), "glass": ("55585C", 0, .05)}
WARM = ("tail", "glow", "hot")
BURNT = [shots.hexcolour(c) for c in ("8E877E", "8D7D69", "6E5A4C", "453A36", "231F1E", "161413")]


def paint(baked, part, own, size, wear=1.):
    """Colour without paint, paint mask, roughness, metal and shade, all (size, size, n), edges grown outwards."""
    cover = baked[:, 8] > 0
    b = baked[cover]
    p, n, ao, edge = b[:, :3], b[:, 3:6], b[:, 6], b[:, 7]
    owner = part[b[:, 8].astype(int) - 1]
    names = sorted({q.mat for q in own})
    mat = np.array([names.index(q.mat) for q in own])[owner]
    base = np.zeros((len(p), 3), np.float32)
    metal, rough, mask = (np.zeros(len(p), np.float32) for _ in range(3))
    for i, m in enumerate(names):
        c, a, r = FLAT[m]
        k = mat == i
        base[k], metal[k], rough[k], mask[k] = shots.hexcolour(c), a, r, m == "paint"
    of = lambda *ms: np.isin(mat, [names.index(m) for m in ms if m in names])
    big, mid = noise(p, 9, 1, 3), noise(p, 55, 2, 3)
    drag = noise(p, (260, 7, 260), 4, 2)  # brushed along the bike
    vary = np.where(of("paint"), .35, 1.)  # the coat is clean, bare metal is not
    base *= (1 + ((big - .5) * .20 + (mid - .5) * .16) * vary)[:, None]
    rough = rough + ((big - .5) * .10 + (mid - .5) * .10) * vary

    # turned and brushed metal
    k = of("steel", "gun", "heat")
    if k.any():
        ring = noise(np.stack([p[k][:, 1] * 0, p[k][:, 1], np.zeros(k.sum(), np.float32)], 1), 700, 5, 2)
        base[k] *= (1 + (ring - .5) * .18 + (drag[k] - .5) * .16)[:, None]
        rough[k] += (ring - .5) * .12
    # the casing in sheets: thin dark joints along it and round it, stains running back from them
    k = of("steel") & (np.abs(np.hypot(p[:, 0], p[:, 2] - skyhook.AXIS) - .2005) < .0035) & (p[:, 1] < -.65)
    if k.any():
        q, a = p[k], np.degrees(np.arctan2(p[k][:, 2] - skyhook.AXIS, p[k][:, 0]))
        joint = np.minimum.reduce([np.abs(a - c) * .0035 for c in (62, 118, -28, -152)])
        base[k] *= (1 - .75 * (joint < .0011))[:, None]
        base[k] *= (1 - .30 * step(.45, .75, mid[k]) * step(-.80, -1.18, q[:, 1]))[:, None]
    # the hot end: straw, brown, black
    k = of("heat")
    if k.any():
        q = p[k]
        t = np.where(q[:, 1] < -1.19, step(-1.24, -1.45, q[:, 1]), .15 + .55 * step(-.395, -.455, q[:, 2])) + (mid[k] - .5) * .18
        x = np.linspace(0, 1, len(BURNT))
        base[k] = np.stack([np.interp(t, x, np.array(BURNT)[:, i]) for i in range(3)], 1) * (1 + (drag[k] - .5) * .25)[:, None]
        rough[k] += .22 * step(.3, .9, t)
        metal[k] *= 1 - .6 * step(.4, 1, t)
    k = of("leather")
    if k.any():
        cell = noise(p[k], 420, 6, 2)
        base[k] *= (.72 + .60 * cell)[:, None]
        rough[k] += (cell - .5) * .12
    k = of("gear")
    if k.any():
        base[k] *= (.80 + .45 * noise(p[k], 130, 12, 3))[:, None]

    # wear along edges: castings and black parts to bare metal, the coat hardly at all
    use = (.50 + .45 * step(.05, -.40, p[:, 2])) * wear * np.where(of("paint"), .30, 1.) * of("paint", "dark", "gear", "gun")
    bare = step(.42, .56, edge * use * (.25 + 1.25 * noise(p, 260, 9, 3)))
    base = base * (1 - bare[:, None]) + shots.hexcolour("9C9A96") * bare[:, None]
    mask *= 1 - bare
    metal = np.maximum(metal, bare)
    rough = np.where(bare > .5, .38, rough)
    # dirt: in the corners, oil round the gear case
    dirt = np.clip((1 - step(.18, .62, ao)) * (.35 + .7 * mid) + .18 * step(-.30, -.50, p[:, 2]) * drag * ~of("paint"), 0, .8) * np.where(of("paint"), .5, 1.)
    lit = of("lamp", "screen", "red", "green", *WARM)
    dirt[lit] = 0
    k = of("glow", "tail")
    if k.any():
        base[k] = fire(p[k, 0], p[k, 1], p[k, 2])[0]
    base = base * (1 - dirt[:, None]) + shots.hexcolour("1E1B18") * dirt[:, None]
    mask *= 1 - dirt
    metal *= 1 - dirt * .8
    rough = rough + dirt * .35
    shade = np.where(lit, 1, .38 + .62 * np.clip(ao * 1.08, 0, 1))
    k = of("fan")  # deep in the duct, and still to be seen: the game draws no light into a hole
    shade[k] = .62 + .38 * shade[k]
    dirt_free = of("steel") & (p[:, 1] < -1.02) & (p[:, 2] > 0)  # the outlet's ring
    shade[dirt_free] = np.maximum(shade[dirt_free], .8)
    base *= shade[:, None]
    k = of("lamp")
    base[k] *= (.55 + .45 * (np.mod(p[k, 0] * 260, 1) < .62) * (np.mod(p[k, 2] * 70, 1) < .90))[:, None]
    k = of("screen")
    if k.any():  # the display: a bar, a level line, two rows of small marks
        u, v = p[k, 0] / .043, (p[k, 1] - 1.043) / .0175
        on = ((np.abs(v + .62) < .13) & (u < .35) & (np.abs(u) < .85)) | (np.abs(v - .05) < .05) & (np.abs(u) < .8) | (np.abs(v - .60) < .10) & (np.mod(u * 5, 1) < .45) & (np.abs(u) < .8)
        base[k] = np.where(on[:, None], shots.hexcolour("BFD2D0"), shots.hexcolour("3D5558"))

    out = np.zeros((size * size, 7), np.float32)
    out[cover] = np.concatenate([base, mask[:, None], np.clip(rough, .06, 1)[:, None], np.clip(metal, 0, 1)[:, None], shade[:, None]], 1)
    return grow(out.reshape(size, size, 7), cover.reshape(size, size))


def grow(a, have, times=12):
    """Colour spreads into the empty texels round each piece, so that mips do not pick up black."""
    a, have = a.copy(), have.copy()
    mean = a[have].mean(0)
    for _ in range(times):
        w = cv2.blur(have.astype(np.float32), (3, 3))
        s = cv2.blur(a * have[..., None], (3, 3)) if a.shape[2] <= 4 else np.concatenate([cv2.blur(a[..., i:i + 4] * have[..., None], (3, 3)).reshape(have.shape + (-1,)) for i in range(0, a.shape[2], 4)], 2)
        new = (~have) & (w > 0)
        a[new] = s[new] / w[new][:, None]
        have |= new
    a[~have] = mean
    return a


def coloured(tex, colour):
    """The colour a server chose, on the mask. colour: linear rgb."""
    m, lum = tex[..., 3:4], tex[..., 6:7]
    return tex[..., :3] * (1 - m) + np.asarray(colour, np.float32) * lum * m


def fire(x, y, z):
    """The floors of the big nozzle and of the tail's outlet, hottest in the middle: linear colour and strength."""
    big = np.asarray(y) < -1.1
    r = np.clip(np.hypot(x, z - np.where(big, skyhook.AXIS, skyhook.OUTLET)) / np.where(big, .108, .044), 0, 1)
    a = np.arctan2(z - np.where(big, skyhook.AXIS, skyhook.OUTLET), x)
    swirl = .5 + .5 * np.sin(a * 3 + r * 9 + 1.7 * np.sin(a * 2 - r * 14))
    keys, at = np.array([shots.hexcolour(c) for c in ("FFE2A0", "FFB23C", "D9701A", "7A2C0C", "3A1206")]), (0, .30, .62, .88, 1)
    c = np.stack([np.interp(r, at, keys[:, i]) for i in range(3)], -1) * (.55 + .75 * swirl)[..., None]
    return c, (np.where(big, 2.6, 2.4) * (1 - .55 * r))[..., None]


def for_stock(tex, colour):
    """The same for a material that is not metal and has one gloss (what the game's donor prop draws): bare metal is
    painted darker and greyer, as metal looks where it mirrors a dim street, and corners keep their baked shade."""
    rgb, metal, shade = coloured(tex, colour), tex[..., 5:6], tex[..., 6:7]
    grey = rgb.mean(-1, keepdims=True)
    rgb = rgb * (1 - metal) + (grey + (rgb - grey) * .62) * .48 * metal
    return rgb * (.45 + .55 * shade)
