"""Pictures of the built bike: gallery.py <build folder> <out.jpg> <view,view,...> [key=value ...]
keys: blades 0..1, colour RRGGBB, level 0..3, samples, width, height, sky studio|dusk, maps full|game|matte|chart (the last three: what the
game can draw today), fine 1|2 (rendered larger, then made smaller), columns."""
import os
import sys

import cv2
import numpy as np

import preview
import shots
import skyhook
import surface

# about the colours of the chart's cells used (looked at in the player's own game, not copied from it)
CELLS = {(3, 3): (.13, .05, .22), (4, 1): (.012, .012, .013), (0, 3): (.035, .035, .037), (0, 0): (.42, .42, .43), (0, 2): (.07, .072, .08), (1, 2): (.20, .22, .25), (3, 1): (.12, .14, .17), (3, 0): (.25, .07, .03),
         (0, 1): (.70, .70, .68), (2, 4): (.85, .85, .85), (4, 4): (.60, .02, .02), (4, 2): (.70, .14, .35), (3, 2): (.03, .07, .33)}
MIRROR = np.diag([-1., 1., 1.])


class Bike:
    def __init__(self, folder):
        self.props = {}
        for n in ("shell", "works", "blade", "glass"):
            self.props[n] = (np.load(os.path.join(folder, n + ".npz")), np.load(os.path.join(folder, n + ".tex.npy")).astype(np.float32))

    def put(self, s, colour="243340", blades=0., level=0, maps="full", lights=1., turn=None, move=(0, 0, 0), hide=()):
        """Adds the bike to a scene."""
        colour = shots.hexcolour(colour)
        turn = np.eye(3) if turn is None else turn
        for n, (d, tex) in self.props.items():
            if n in hide or f"pos{level}" not in d:
                continue
            pos, nrm, uv, mat = (d[f"{k}{level}"] for k in ("pos", "nrm", "uv", "mat"))
            tri = np.arange(len(pos)).reshape(-1, 3)
            rgb = s.texture((surface.coloured if maps == "full" else surface.for_stock)(tex, colour))
            glow = {"lamp": 1.2, "hot": 2.2, "screen": .5}
            if maps == "full":
                mr = s.texture(np.stack([tex[..., 6], tex[..., 4], tex[..., 5]], -1))
                body = s.material((1, 1, 1), albedo=rgb, mr=mr)
                coat = s.material((1, 1, 1), albedo=rgb, mr=mr, coat=1)
            else:  # one colour texture on a stock material: one of the game's one-value surfaces for everything, nothing glows
                body = coat = s.material((1, 1, 1), albedo=rgb, rough=.42 if maps == "game" else .84)
                glow = {}
            if maps == "chart":  # the donor's own colour chart: one flat colour a material
                rgb = None
            of = {"paint": coat, "glass": s.material((.50, .52, .56), glass=1)}
            for m, k in glow.items():
                if m in mat:
                    c = shots.hexcolour(surface.FLAT[m][0]) * k * lights
                    of[m] = s.material((1, 1, 1), albedo=rgb, rough=.2) if m == "screen" or lights <= 0 else s.material(emit=c)
            if maps == "chart":
                import export
                for m in set(mat) - {"glass"}:
                    of[m] = s.material(CELLS[export.CHART[m]], rough=.42)
            ids = np.array([of.get(m, body) for m in mat], np.int32)
            if maps == "full" and lights > 0:
                for i in np.flatnonzero((mat == "glow") | (mat == "tail")):
                    c, k = surface.fire(*pos[tri[i]].mean(0))
                    ids[i] = s.material(emit=c * k * lights)
            if n != "blade":
                s.add(pos, nrm, uv, tri, ids, turn, move)
                continue
            r, at = skyhook.fin_pose(blades)
            p, q = pos @ r.T + at, nrm @ r.T
            for m in (np.eye(3), MIRROR):
                s.add(p @ m.T, q @ m.T, uv, tri if m[0, 0] > 0 else tri[:, ::-1], ids, turn, move)


def studio_floor(s):
    s.sky = shots.studio(2048)
    # a floor that turns up into a wall, as in a photographer's studio: no horizon, no lamps in the picture
    run = [(0, 0), (4, 0), (9.5, 0)] + [(9.5 + 2.8 * np.sin(a), 2.8 - 2.8 * np.cos(a)) for a in np.linspace(.1, np.pi / 2, 14)] + [(12.3, 3.2)]
    run, ring = np.array(run), np.linspace(0, 2 * np.pi, 97)
    slope = np.gradient(run, axis=0)
    slope /= np.linalg.norm(slope, axis=1, keepdims=True)
    pos = np.stack([np.outer(run[:, 0], np.cos(ring)), np.outer(run[:, 0], np.sin(ring)), np.repeat(run[:, 1:] - .90, 97, 1)], -1).reshape(-1, 3)
    nrm = np.stack([np.outer(-slope[:, 1], np.cos(ring)), np.outer(-slope[:, 1], np.sin(ring)), np.repeat(slope[:, :1], 97, 1)], -1).reshape(-1, 3)
    a = (np.arange(len(run) - 1)[:, None] * 97 + np.arange(96)).ravel()
    tri = np.concatenate([np.stack([a, a + 97, a + 98], 1), np.stack([a, a + 98, a + 1], 1)])
    s.add(pos, nrm, pos[:, :2], tri, s.material((.052, .052, .058), rough=.46))


if __name__ == "__main__":
    opt = dict(a.split("=") for a in sys.argv[4:])
    bike = Bike(sys.argv[1])
    s = shots.Scene()
    bike.put(s, opt.get("colour", "243340"), float(opt.get("blades", 0)), int(opt.get("level", 0)), opt.get("maps", "full"))
    studio_floor(s)
    size = (int(opt.get("width", 1000)), int(opt.get("height", 640)))
    views = sys.argv[3].split(",")
    fine = int(opt.get("fine", 1))
    pics = [s.render(*preview.VIEWS[v][:2], preview.VIEWS[v][2], (size[0] * fine, size[1] * fine), int(opt.get("samples", 32)), up=(0, 1, 0) if v == "top" else (0, 0, 1), exposure=float(opt.get("exposure", .85))) for v in views]
    cv2.imwrite(sys.argv[2], shots.sheet(pics, int(opt.get("columns", 2 if len(pics) > 1 else 1)), size[0]), [cv2.IMWRITE_JPEG_QUALITY, 93])
