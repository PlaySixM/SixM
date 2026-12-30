"""Pictures of a model without a window: writes a scene for render.cpp, runs it and develops the result."""
import os
import struct
import subprocess
import tempfile

import cv2
import numpy as np

RENDER = os.environ.get("SIXM_RENDER", "")
THREADS = int(os.environ.get("SIXM_RENDER_THREADS", "5"))


def srgb(c):
    """sRGB 0-1 to linear."""
    c = np.asarray(c, np.float32)
    return np.where(c <= .04045, c / 12.92, ((c + .055) / 1.055) ** 2.4)


def hexcolour(t):
    return srgb([int(t[i:i + 2], 16) / 255 for i in (0, 2, 4)])


def rotation(axis, angle):
    a = np.asarray(axis, float)
    a = a / np.linalg.norm(a)
    k = np.array([[0, -a[2], a[1]], [a[2], 0, -a[0]], [-a[1], a[0], 0]])
    return np.eye(3) + np.sin(angle) * k + (1 - np.cos(angle)) * (k @ k)


class Scene:
    def __init__(self):
        self.materials, self.textures, self.tris, self.mats = [], [], [], []
        self.sky = None
        self.background = (0, 0, 0, 0)

    def texture(self, rgb):
        self.textures.append(np.asarray(rgb, np.float32))
        return len(self.textures) - 1

    def material(self, base=(.5, .5, .5), metal=0., rough=.5, coat=0., emit=(0, 0, 0), coat_rough=.06, albedo=-1, mr=-1, normal=-1, glass=0):
        self.materials.append(struct.pack("<10f4i", *map(float, base), metal, rough, coat, *map(float, emit), coat_rough, albedo, mr, normal, glass))
        return len(self.materials) - 1

    def add(self, pos, nrm, uv, tri, material, turn=None, move=(0, 0, 0)):
        pos, nrm = np.asarray(pos, np.float32), np.asarray(nrm, np.float32)
        if turn is not None:
            pos, nrm = pos @ np.asarray(turn, np.float32).T, nrm @ np.asarray(turn, np.float32).T
        pos = pos + np.asarray(move, np.float32)
        v = np.concatenate([pos, nrm, np.asarray(uv, np.float32)], 1).astype(np.float32)
        tri = np.asarray(tri)
        self.tris.append(v[tri].reshape(-1, 24))
        self.mats.append(np.broadcast_to(np.asarray(material, np.int32), (len(tri),)).astype(np.int32))

    def ground(self, material, size=30., z=0.):
        s = size
        self.add([[-s, -s, z], [s, -s, z], [s, s, z], [-s, s, z]], [[0, 0, 1]] * 4, [[0, 0], [s, 0], [s, s], [0, s]], [[0, 1, 2], [0, 2, 3]], material)

    def render(self, eye, target, fov=30, size=(1600, 900), samples=64, lens=0., focus=0., up=(0, 0, 1), denoise=True, exposure=1., fine=1):
        """fine: rendered so many times larger and averaged down, for clean edges."""
        with tempfile.TemporaryDirectory() as d:
            path, out = os.path.join(d, "s.bin"), os.path.join(d, "o.raw")
            tris, mats = np.concatenate(self.tris), np.concatenate(self.mats)
            with open(path, "wb") as f:
                f.write(struct.pack("<12f", *eye, *target, *up, fov, lens, focus))
                f.write(struct.pack("<4f", *self.background))
                f.write(struct.pack("<i", len(self.materials)) + b"".join(self.materials))
                f.write(struct.pack("<i", len(self.textures)))
                for t in self.textures + [self.sky]:
                    f.write(struct.pack("<2i", t.shape[1], t.shape[0]))
                    f.write(np.asarray(t, np.float32).tobytes())
                f.write(struct.pack("<i", len(tris)))
                f.write(tris.tobytes())
                f.write(mats.tobytes())
            subprocess.run([RENDER, path, out, str(size[0] * fine), str(size[1] * fine), str(samples), str(THREADS)], check=True, stdout=subprocess.DEVNULL,
                           creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
            image = np.fromfile(out, np.float32).reshape(size[1] * fine, size[0] * fine, 9)
        if fine > 1:
            image = np.dstack([cv2.resize(np.minimum(image[..., i:i + 3], 40), tuple(size), interpolation=cv2.INTER_AREA) for i in (0, 3, 6)])
            samples *= fine * fine
        c, albedo, normal = image[..., :3], image[..., 3:6], image[..., 6:]
        if denoise:  # in bands, so that a large picture stays under a gigabyte
            edge, bands = 32, []
            for y in range(0, size[1], 512):
                lo, hi = max(y - edge, 0), min(y + 512 + edge, size[1])
                bands.append(smooth(c[lo:hi], albedo[lo:hi], normal[lo:hi], samples)[y - lo:y - lo + min(512, size[1] - y)])
            c = np.concatenate(bands)
        return develop(c * exposure)


def smooth(c, albedo, normal, samples):
    """Edge-aware a-trous filter over the light alone (the surface's own colour is divided out first)."""
    light = c / (albedo + .02)
    around = np.stack([np.roll(light, (i, j), (0, 1)) for i in (-1, 0, 1) for j in (-1, 0, 1) if i or j])
    around.sort(0)
    light = np.clip(light, around[1], around[-2])  # single wild pixels
    kernel = [1 / 16, 1 / 4, 3 / 8, 1 / 4, 1 / 16]
    strength = 2.2 / np.sqrt(samples)
    for step in (1, 2, 4, 8):
        total, weight = np.zeros_like(light), np.zeros(light.shape[:2] + (1,), np.float32)
        lum = np.log1p(light.mean(-1, keepdims=True))
        for i in range(-2, 3):
            for j in range(-2, 3):
                shift = lambda a: np.roll(a, (i * step, j * step), (0, 1))
                w = kernel[i + 2] * kernel[j + 2]
                w = w * np.exp(-np.square(shift(normal) - normal).sum(-1, keepdims=True) / .01)
                w = w * np.exp(-np.square(shift(albedo) - albedo).sum(-1, keepdims=True) / .002)
                w = w * np.exp(-np.abs(shift(lum) - lum) / (strength + 1e-4))
                total += shift(light) * w
                weight += w
        light = total / np.maximum(weight, 1e-6)
        strength *= .6
    return light * (albedo + .02)


def develop(c):
    """Bloom, filmic curve, sRGB, 8 bit BGR."""
    bright = np.maximum(c - 1.2, 0)
    bloom = sum(cv2.GaussianBlur(np.minimum(bright, 20), (0, 0), s) for s in (3, 10, 28)) / 3
    c = c + bloom * .18
    m1 = np.array([[.59719, .35458, .04823], [.076, .90834, .01566], [.0284, .13383, .83777]], np.float32)
    m2 = np.array([[1.60475, -.53108, -.07367], [-.10208, 1.10813, -.00605], [-.00327, -.07276, 1.07602]], np.float32)
    v = c @ m1.T
    v = (v * (v + .0245786) - .000090537) / (v * (.983729 * v + .432951) + .238081)
    v = np.clip(v @ m2.T, 0, 1)
    v = np.where(v <= .0031308, v * 12.92, 1.055 * v ** (1 / 2.4) - .055)
    return (v[..., ::-1] * 255 + .5).astype(np.uint8)


def studio(width=512):
    """Soft boxes over a dark room: the usual way to judge a car's surfaces."""
    h = width // 2
    th, ph = np.meshgrid((np.arange(h) + .5) / h * np.pi, ((np.arange(width) + .5) / width - .5) * 2 * np.pi, indexing="ij")
    d = np.stack([np.sin(th) * np.cos(ph), np.sin(th) * np.sin(ph), np.cos(th)], -1)
    s = np.zeros((h, width, 3), np.float32) + np.array([.17, .18, .21], np.float32) * (.6 + .7 * np.clip(d[..., 2:], 0, 1))

    def box(at, u, wide, high, colour, power, edge=.04):
        n = np.asarray(at, float) / np.linalg.norm(at)
        a = np.asarray(u, float) - np.dot(u, n) * n
        a /= np.linalg.norm(a)
        b = np.cross(n, a)
        k = d @ n
        x, y = d @ a / np.maximum(k, 1e-3), d @ b / np.maximum(k, 1e-3)
        m = (k > 0) * np.clip((wide - abs(x)) / edge, 0, 1) * np.clip((high - abs(y)) / edge, 0, 1)
        nonlocal s
        s = s + (m[..., None] * np.asarray(colour) * power).astype(np.float32)
    box((.2, .1, 1), (0, 1, 0), 1.2, .35, (1, .98, .95), 5.5)
    box((1, .45, .45), (0, 1, 0), .8, .16, (1, .96, .9), 9)
    box((-1, .2, .35), (0, 1, 0), 1., .14, (.8, .9, 1), 6)
    box((.25, -1, .3), (1, 0, 0), .5, .25, (.85, .9, 1), 5)
    box((-.35, 1, .25), (1, 0, 0), .6, .2, (1, .93, .85), 4)
    return s


def noon(width=1024):
    """A clear day: blue above, pale at the horizon, the sun high at the front left, light ground below."""
    h = width // 2
    th, ph = np.meshgrid((np.arange(h) + .5) / h * np.pi, ((np.arange(width) + .5) / width - .5) * 2 * np.pi, indexing="ij")
    d = np.stack([np.sin(th) * np.cos(ph), np.sin(th) * np.sin(ph), np.cos(th)], -1)
    z = d[..., 2:]
    t = np.clip(z, 0, 1) ** .5
    s = np.where(z > 0, (1 - t) * np.array([.95, .98, 1.02]) + t * np.array([.20, .38, .80]), np.array([.40, .34, .25]))
    sun = np.array([-.50, .42, .76]) / np.linalg.norm([-.50, .42, .76])
    a = d @ sun
    return (s + (np.clip((a - .9975) / .0015, 0, 1) * 260)[..., None] * np.array([1, .95, .86]) + (np.clip(a, 0, 1) ** 24 * .7)[..., None]).astype(np.float32)


def dusk(width=1024):
    """An evening sky with the sun just up: what a street in the game looks like at 19:00, roughly."""
    h = width // 2
    th, ph = np.meshgrid((np.arange(h) + .5) / h * np.pi, ((np.arange(width) + .5) / width - .5) * 2 * np.pi, indexing="ij")
    d = np.stack([np.sin(th) * np.cos(ph), np.sin(th) * np.sin(ph), np.cos(th)], -1)
    z = d[..., 2:]
    t = np.clip(z, 0, 1) ** .55
    s = (1 - t) * np.array([1.15, .62, .42]) + t * np.array([.16, .27, .55])
    sun = np.array([.75, .45, .22])
    sun /= np.linalg.norm(sun)
    k = np.clip(d @ sun, 0, 1)[..., None]
    s = s + np.array([1.6, .8, .35]) * k ** 6 * .8 + np.array([1, .62, .32]) * 520 * (k > np.cos(np.radians(1.4)))
    s = np.where(z < 0, np.array([.12, .10, .10]) * np.ones_like(s), s)
    return s.astype(np.float32)


def sheet(images, columns, width):
    """Several pictures as one."""
    out = []
    for i in images:
        out.append(cv2.resize(i, (width, int(i.shape[0] * width / i.shape[1])), interpolation=cv2.INTER_AREA))
    while len(out) % columns:
        out.append(np.zeros_like(out[0]))
    return np.concatenate([np.concatenate(out[i:i + columns], 1) for i in range(0, len(out), columns)], 0)
