"""Quick look at the model without textures: preview.py <out.jpg> <view,view...> [blade 0..1] [level]."""
import sys

import cv2
import numpy as np

import forge
import shots
import skyhook

LOOK = {  # base colour (sRGB), metal, roughness, clear coat, light
    "paint": ("243340", .35, .30, 1, 0), "dark": ("1D1E20", .1, .5, 0, 0), "void": ("08080A", 0, .9, 0, 0), "steel": ("B4B1AB", 1, .30, 0, 0), "gun": ("4C4D4F", .9, .42, 0, 0), "fan": ("77797C", .5, .4, 0, 0), "gear": ("55534E", .85, .5, 0, 0),
    "rubber": ("141415", 0, .74, 0, 0), "leather": ("1B1A19", 0, .8, 0, 0), "heat": ("6E5A4C", 1, .4, 0, 0), "lamp": ("E9EEF2", 0, .1, 0, 1.2), "tail": ("D0662A", 0, .3, 0, 1.), "glow": ("F09A28", 0, .3, 0, 1.6),
    "hot": ("FFA23A", 0, .3, 0, 2.), "red": ("B4160E", 0, .4, 0, 0), "green": ("2B7A33", 0, .4, 0, 0), "screen": ("3D5558", 0, .15, 0, .3), "glass": ("9A9FA8", 0, .05, 0, 0)}
VIEWS = {  # eye, target, field of view
    "front34": ((-4.45, 3.45, .62), (0, -.05, -.27), 19.5), "rear34": ((-4.0, -3.9, .80), (0, -.10, -.27), 20), "side": ((-5.6, -.12, .02), (0, -.12, -.25), 18.5), "front": ((0, 5.6, .45), (0, 0, -.27), 19),
    "back": ((0, -5.6, .85), (0, 0, -.30), 19), "top": ((0, -.1, 5.6), (0, -.1, -.2), 18), "nose": ((-1.5, 2.1, .55), (0, .85, .2), 24), "deck": ((-.55, -.85, 1.25), (0, .62, .25), 34), "tail": ((-.75, -3.3, .75), (0, -1.1, -.10), 18),
    "flank": ((-2.2, -.3, .05), (0, -.35, -.17), 32), "intake": ((-.9, 2.6, .25), (0, .5, -.12), 22), "rider": ((-4.6, 3.3, .75), (0, -.05, .10), 22), "aloft": ((-3.9, 3.3, -1.1), (0, -.05, -.25), 21)}


def scene(parts, look=LOOK, out=None):
    s = out or shots.Scene()
    ids = {}
    for p in parts:
        if p.mat not in ids:
            c, metal, rough, coat, light = look[p.mat]
            c = shots.hexcolour(c)
            ids[p.mat] = s.material(c, metal, rough, coat, emit=c * light, glass=int(p.mat == "glass"))
        n = forge.finish(p)
        t = np.arange(len(p.tri) * 3).reshape(-1, 3)
        s.add(p.pos[p.tri].reshape(-1, 3), n.reshape(-1, 3), np.zeros((len(t) * 3, 2)), t, ids[p.mat])
    return s


def posed(lod, blades):
    parts = skyhook.body(lod) + skyhook.glass(lod)
    turn, at = skyhook.fin_pose(blades)
    for p in skyhook.fins(lod):
        p.pos = p.pos @ turn.T + at
        parts += [p, forge.mirrored(p)]
    return parts


if __name__ == "__main__":
    views = sys.argv[2].split(",")
    s = scene(posed(int(sys.argv[4]) if len(sys.argv) > 4 else 0, float(sys.argv[3]) if len(sys.argv) > 3 else 0))
    s.sky = shots.studio()
    s.ground(s.material((.05, .05, .055), rough=.35), z=-.90)
    size = (1000, 640)
    cv2.imwrite(sys.argv[1], shots.sheet([s.render(*VIEWS[v][:2], VIEWS[v][2], size, 32, up=(0, 1, 0) if v == "top" else (0, 0, 1), exposure=.55) for v in views], 2 if len(views) > 1 else 1, 1000))
