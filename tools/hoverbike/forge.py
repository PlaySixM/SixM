"""Hard-surface modelling in code: panels cut out of smooth surfaces, bevelled plates, turned parts, tubes.

Metres, x right, y forward, z up. Every maker returns a Part: positions, triangles, one material name. Normals come
last (Part.finish): averaged by face size inside an angle, so flats stay flat and only the bevels turn the light.
"""
import numpy as np
from scipy.interpolate import CubicSpline

FINE = 1.0  # segments are multiplied by this
ROUGH = False  # far levels: no rolled edges, no fillets


def seg(n, least=1):
    return max(least, int(round(n * FINE)))


class Part:
    def __init__(self, pos, tri, mat, smooth=38., tag=None):
        self.pos, self.tri = np.asarray(pos, float).reshape(-1, 3), np.asarray(tri, int).reshape(-1, 3)
        self.mat, self.smooth, self.tag = mat, smooth, tag
        self.mirror = None  # set by mirrored(): shares the texture space of the part it was made from

    def copy(self):
        p = Part(self.pos.copy(), self.tri.copy(), self.mat, self.smooth, self.tag)
        p.mirror = self.mirror
        return p

    def move(self, d):
        self.pos = self.pos + np.asarray(d, float)
        return self

    def turn(self, axis, degrees, about=(0, 0, 0)):
        a = np.asarray(axis, float)
        a = a / np.linalg.norm(a)
        k = np.array([[0, -a[2], a[1]], [a[2], 0, -a[0]], [-a[1], a[0], 0]])
        t = np.radians(degrees)
        r = np.eye(3) + np.sin(t) * k + (1 - np.cos(t)) * (k @ k)
        c = np.asarray(about, float)
        self.pos = (self.pos - c) @ r.T + c
        return self

    def scale(self, s):
        s = np.broadcast_to(np.asarray(s, float), (3,))
        self.pos = self.pos * s
        if np.prod(s) < 0:
            self.tri = self.tri[:, ::-1]
        return self

    def basis(self, x, y, z, at=(0, 0, 0)):
        """Local axes to the given world directions, then to a place."""
        m = np.stack([np.asarray(x, float), np.asarray(y, float), np.asarray(z, float)], 1)
        self.pos = self.pos @ m.T + np.asarray(at, float)
        if np.linalg.det(m) < 0:
            self.tri = self.tri[:, ::-1]
        return self


def join(parts, mat=None, tag=None):
    pos, tri, n = [], [], 0
    for p in parts:
        pos.append(p.pos), tri.append(p.tri + n)
        n += len(p.pos)
    return Part(np.concatenate(pos), np.concatenate(tri), mat or parts[0].mat, parts[0].smooth, tag or parts[0].tag)


def unit(v):
    v = np.asarray(v, float)
    return v / np.maximum(np.linalg.norm(v, axis=-1, keepdims=True), 1e-12)


def grid(pos, closed_u=False, closed_v=False, flip=False):
    """Triangles of a (nu, nv) grid of points."""
    nu, nv = pos.shape[:2]
    a = np.arange(nu * nv).reshape(nu, nv)
    if closed_u:
        a = np.concatenate([a, a[:1]], 0)
    if closed_v:
        a = np.concatenate([a, a[:, :1]], 1)
    q = np.stack([a[:-1, :-1], a[1:, :-1], a[1:, 1:], a[:-1, 1:]], -1).reshape(-1, 4)
    p = pos.reshape(-1, 3)
    # the shorter diagonal of each quad
    d1, d2 = np.linalg.norm(p[q[:, 0]] - p[q[:, 2]], axis=1), np.linalg.norm(p[q[:, 1]] - p[q[:, 3]], axis=1)
    t = np.where((d1 <= d2)[:, None, None], np.stack([q[:, [0, 1, 2]], q[:, [0, 2, 3]]], 1), np.stack([q[:, [0, 1, 3]], q[:, [1, 2, 3]]], 1)).reshape(-1, 3)
    return p, (t[:, ::-1] if flip else t)


# ---- smooth surfaces -------------------------------------------------------------------------------------------------
class Skin:
    """A surface through a net of points: net[i][j], i along the body (at the given stations), j round it. u runs over
    the stations' own values, v over 0..1 (even steps of the columns, or `v`)."""

    def __init__(self, stations, net, v=None):
        self.net = np.asarray(net, float)
        self.u = np.asarray(stations, float)
        self.v = np.linspace(0, 1, self.net.shape[1]) if v is None else np.asarray(v, float)
        self.along = CubicSpline(self.u, self.net, axis=0, bc_type="natural")

    def __call__(self, u, v):
        u, v = np.broadcast_arrays(np.asarray(u, float), np.asarray(v, float))
        shape = u.shape
        u, v = u.ravel(), v.ravel()
        out = np.zeros((len(u), 3))
        keys, back = np.unique(np.round(u, 9), return_inverse=True)
        rows = self.along(keys)
        for i in range(len(keys)):
            m = back == i
            out[m] = CubicSpline(self.v, rows[i], axis=0, bc_type="natural")(v[m])
        return out.reshape(shape + (3,))

    def normal(self, u, v, e=1e-4):
        a, b = self(np.asarray(u) + e, v) - self(np.asarray(u) - e, v), self(u, np.asarray(v) + e) - self(u, np.asarray(v) - e)
        return unit(np.cross(a, b))


def curve(points, n):
    """n points along a smooth line through points (2 points: straight), in the points' own spacing."""
    p = np.asarray(points, float)
    if len(p) == 2:
        return p[0] + (p[1] - p[0]) * np.linspace(0, 1, n)[:, None]
    t = np.concatenate([[0], np.cumsum(np.linalg.norm(np.diff(p, axis=0), axis=1))])
    return CubicSpline(t / t[-1], p, axis=0, bc_type="natural")(np.linspace(0, 1, n))


def panel(skin, south, north, mat, west=None, east=None, n=(16, 10), lift=0., gap=.003, r=.0025, depth=.012, flip=False, rim=3, tag=None, bulge=0.):
    """A sheet cut out of a skin. south and north are lines of (u, v), both running the same way; west joins their
    starts and east their ends (straight if left out). The sheet is `gap`/2 smaller all round, its edge rolls over
    with radius r and goes `depth` down."""
    na, nb = seg(n[0], 1 if ROUGH else 2) + 1, seg(n[1], 1 if ROUGH else 2) + 1
    s, no = curve(south, na), curve(north, na)
    we, ea = curve(west or [s[0], no[0]], nb), curve(east or [s[-1], no[-1]], nb)
    a, b = np.linspace(0, 1, na)[:, None, None], np.linspace(0, 1, nb)[None, :, None]
    uv = (1 - b) * s[:, None] + b * no[:, None] + (1 - a) * we[None] + a * ea[None] - (
        (1 - a) * (1 - b) * s[0] + a * (1 - b) * s[-1] + (1 - a) * b * no[0] + a * b * no[-1])
    p = skin(uv[..., 0], uv[..., 1])
    nrm = skin.normal(uv[..., 0], uv[..., 1])
    if flip:
        nrm = -nrm
    if bulge:
        a1, b1 = np.linspace(-1, 1, na)[:, None, None], np.linspace(-1, 1, nb)[None, :, None]
        p = p + nrm * bulge * (1 - a1 ** 2) * (1 - b1 ** 2)
    p = p + nrm * lift
    # inwards by gap/2 + r, in the sheet's own plane
    def inset(q, by):
        q = q.copy()
        for axis in (0, 1):
            q = np.moveaxis(q, axis, 0)
            for end, inner in ((0, 1), (-1, -2)):
                d = q[inner] - q[end]
                length = np.linalg.norm(d, axis=-1, keepdims=True)
                q[end] = q[end] + d * np.minimum(by / np.maximum(length, 1e-9), .8)
            q = np.moveaxis(q, 0, axis)
        return q
    if ROUGH:
        pos, tri = grid(p)
        if np.dot(np.cross(p[1, 0] - p[0, 0], p[0, 1] - p[0, 0]), nrm[0, 0]) < 0:
            tri = tri[:, ::-1]
        return Part(pos, tri, mat, 50, tag)
    rim = seg(rim, 1)
    p = inset(p, gap / 2 + r)
    rings = [(r * np.sin(t), -r * (1 - np.cos(t))) for t in np.linspace(0, np.pi / 2, rim + 1)[1:]] + [(r, -depth)]
    loop = [(i, 0) for i in range(na)] + [(na - 1, j) for j in range(1, nb)] + [(i, nb - 1) for i in range(na - 2, -1, -1)] + [(0, j) for j in range(nb - 2, 0, -1)]
    li, lj = np.array([q[0] for q in loop]), np.array([q[1] for q in loop])
    edge, en = p[li, lj], nrm[li, lj]
    out = np.zeros_like(edge)
    ei, ej = np.clip(li, 1, na - 2), np.clip(lj, 1, nb - 2)
    out = unit((edge - p[ei, lj]) * (li != ei)[:, None]) * (li != ei)[:, None] + unit((edge - p[li, ej]) * (lj != ej)[:, None]) * (lj != ej)[:, None]
    out = out - en * (out * en).sum(-1, keepdims=True)
    pos, tri = grid(p)
    face = np.cross(p[1, 0] - p[0, 0], p[0, 1] - p[0, 0])
    if np.dot(face, nrm[0, 0]) < 0:
        tri = tri[:, ::-1]
        turned = True
    else:
        turned = False
    all_pos, all_tri = [pos], [tri]
    first = li * nb + lj
    count, m = len(pos), len(loop)
    prev = first
    for o, d in rings:
        all_pos.append(edge + out * o + en * d)
        cur = np.arange(m) + count
        count += m
        a0, a1, b0, b1 = prev, np.roll(prev, -1), cur, np.roll(cur, -1)
        t = np.concatenate([np.stack([a0, b0, b1], 1), np.stack([a0, b1, a1], 1)])
        all_tri.append(t[:, ::-1] if turned else t)
        prev = cur
    return Part(np.concatenate(all_pos), np.concatenate(all_tri), mat, 34, tag)


def sheet_of(skin, u, v, mat, n=(24, 24), lift=0., flip=False, tag=None):
    """A plain piece of a skin (the dark inner hull behind the panels)."""
    a, b = np.linspace(*u, seg(n[0], 2) + 1), np.linspace(*v, seg(n[1], 2) + 1)
    p, nrm = skin(a[:, None], b[None]), skin.normal(a[:, None], b[None])
    pos, tri = grid(p + nrm * lift)
    if flip:
        nrm = -nrm
    if np.dot(np.cross(p[1, 0] - p[0, 0], p[0, 1] - p[0, 0]), nrm[0, 0]) < 0:
        tri = tri[:, ::-1]
    return Part(pos, tri, mat, 50, tag)


# ---- plates ----------------------------------------------------------------------------------------------------------
def rounded(points, radius, n=4):
    """A polygon with its corners rounded; radius is one number or one per corner."""
    p = np.asarray(points, float)
    radius = np.broadcast_to(np.asarray(radius, float), (len(p),))
    n = seg(n, 1)
    out = []
    for i in range(len(p)):
        a, b, c = p[i - 1], p[i], p[(i + 1) % len(p)]
        u, v = unit(a - b), unit(c - b)
        ang = np.arccos(np.clip(u @ v, -1, 1))
        if radius[i] < 1e-6 or ang > np.pi - .02:
            out.append(b)
            continue
        d = min(radius[i] / np.tan(ang / 2), .48 * np.linalg.norm(a - b), .48 * np.linalg.norm(c - b))
        rr = d * np.tan(ang / 2)
        centre = b + unit(u + v) * rr / np.sin(ang / 2)
        s, e = b + u * d - centre, b + v * d - centre
        total = np.arctan2(s[0] * e[1] - s[1] * e[0], s @ e)
        for t in np.linspace(0, total, n + 1):
            out.append(centre + np.array([s[0] * np.cos(t) - s[1] * np.sin(t), s[0] * np.sin(t) + s[1] * np.cos(t)]))
    return np.array(out)


def area2(p):
    x, y = p[:, 0], p[:, 1]
    return .5 * np.sum(x * np.roll(y, -1) - np.roll(x, -1) * y)


def ears(p):
    """Triangles of a simple polygon (counter-clockwise)."""
    idx, out = list(range(len(p))), []
    cross = lambda a, b, c: (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0])
    guard = 0
    while len(idx) > 3 and guard < 100000:
        best, at = -1, None
        for k in range(len(idx)):
            i, j, l = idx[k - 1], idx[k], idx[(k + 1) % len(idx)]
            a, b, c = p[i], p[j], p[l]
            area = cross(a, b, c)
            if area <= 1e-14:
                continue
            others = [m for m in idx if m not in (i, j, l)]
            q = p[others]
            d1 = (b[0] - a[0]) * (q[:, 1] - a[1]) - (b[1] - a[1]) * (q[:, 0] - a[0])
            d2 = (c[0] - b[0]) * (q[:, 1] - b[1]) - (c[1] - b[1]) * (q[:, 0] - b[0])
            d3 = (a[0] - c[0]) * (q[:, 1] - c[1]) - (a[1] - c[1]) * (q[:, 0] - c[0])
            if np.any((d1 >= -1e-13) & (d2 >= -1e-13) & (d3 >= -1e-13)):
                continue
            sides = np.linalg.norm(b - a) ** 2 + np.linalg.norm(c - b) ** 2 + np.linalg.norm(a - c) ** 2
            quality = area / sides
            if quality > best:
                best, at = quality, k
        if at is None:
            at = min(range(len(idx)), key=lambda k: abs(cross(p[idx[k - 1]], p[idx[k]], p[idx[(k + 1) % len(idx)]])))
        out.append((idx[at - 1], idx[at], idx[(at + 1) % len(idx)]))
        idx.pop(at)
        guard += 1
    out.append(tuple(idx))
    return np.array(out)


def shrink(p, by):
    """A polygon moved inwards by `by` on every side."""
    e = unit(np.roll(p, -1, 0) - p)
    n = np.stack([-e[:, 1], e[:, 0]], 1)
    a, b = np.roll(n, 1, 0), n
    k = 1 + (a * b).sum(1)
    return p + (a + b) / np.maximum(k, .35)[:, None] * by


def plate(points, low, high, mat, bevel=.002, rim=2, tag=None, taper=0.):
    """A polygon in x, y pushed up from low to high in z, both edges bevelled round."""
    p = np.asarray(points, float)
    if area2(p) < 0:
        p = p[::-1]
    t = np.linspace(0, np.pi / 2, seg(rim, 1) + 1)
    if ROUGH:
        t, bevel = t[-1:], 0
    levels = [(bevel * (1 - np.cos(a)), low + bevel * (1 - np.sin(a))) for a in t[::-1]]  # from the bottom cap out to the side
    levels += [(taper + bevel * (1 - np.cos(a)), high - bevel * (1 - np.sin(a))) for a in t]
    rings = [np.column_stack([shrink(p, i), np.full(len(p), z)]) for i, z in levels]
    pos = np.concatenate(rings)
    n = len(p)
    tri = []
    for k in range(len(rings) - 1):
        a = np.arange(n) + k * n
        b = a + n
        tri += [np.stack([a, np.roll(a, -1), np.roll(b, -1)], 1), np.stack([a, np.roll(b, -1), b], 1)]
    cap = ears(rings[0][:, :2])
    tri += [cap[:, ::-1], cap + (len(rings) - 1) * n]
    return Part(pos, np.concatenate(tri), mat, 34, tag)


def block(size, mat, bevel=.003, corner=None, tag=None):
    """A box about the origin, all edges bevelled."""
    x, y, z = np.asarray(size, float) / 2
    c = bevel * 1.5 if corner is None else corner
    return plate(rounded([(-x, -y), (x, -y), (x, y), (-x, y)], c, 3), -z, z, mat, bevel, tag=tag)


# ---- turned parts and tubes ---------------------------------------------------------------------------------------------
def fillet_line(points, r, n=3):
    """An open line in 2D with its inner corners rounded."""
    p = np.asarray(points, float)
    if r <= 0:
        return p
    r = np.broadcast_to(np.asarray(r, float), (len(p),))
    out = [p[0]]
    n = seg(n, 1)
    for i in range(1, len(p) - 1):
        a, b, c = p[i - 1], p[i], p[i + 1]
        u, v = unit(a - b), unit(c - b)
        ang = np.arccos(np.clip(u @ v, -1, 1))
        if r[i] < 1e-6 or ang > np.pi - .05:
            out.append(b)
            continue
        d = min(r[i] / np.tan(ang / 2), .45 * np.linalg.norm(a - b), .45 * np.linalg.norm(c - b))
        s, e = b + u * d, b + v * d
        for t in np.linspace(0, 1, n + 1):
            out.append((1 - t) ** 2 * s + 2 * t * (1 - t) * b + t * t * e)
    out.append(p[-1])
    return np.array(out)


def lathe(profile, mat, n=32, r=.0015, axis="y", tag=None, squash=(1, 1), start=0., sweep=360., power=2.):
    """(along, radius) turned round the y axis. The outside is on the left of the line walked from back to front."""
    q = fillet_line(profile, 0 if ROUGH else r, 2)
    m = seg(n, 5 if ROUGH else 6)
    full = sweep >= 359.9
    t = np.radians(start) + np.linspace(0, np.radians(sweep), m + (0 if full else 1), endpoint=not full)
    c, s = np.cos(t), np.sin(t)
    if power != 2:
        k = (np.abs(c) ** power + np.abs(s) ** power) ** (-1 / power)
        c, s = c * k, s * k
    pos = np.stack([q[:, 1, None] * c * squash[0], np.broadcast_to(q[:, 0, None], (len(q), len(t))), q[:, 1, None] * s * squash[1]], -1)
    p, tri = grid(pos, closed_v=full)
    keep = np.linalg.norm(np.cross(p[tri[:, 1]] - p[tri[:, 0]], p[tri[:, 2]] - p[tri[:, 0]]), axis=1) > 1e-14
    part = Part(p, tri[keep], mat, 36, tag)
    if axis == "x":
        part.basis((0, 1, 0), (1, 0, 0), (0, 0, 1))
    elif axis == "z":
        part.basis((1, 0, 0), (0, 0, 1), (0, 1, 0))
    return part


def frames(path):
    """Tangent, side and up along a line, without twist."""
    p = np.asarray(path, float)
    t = unit(np.gradient(p, axis=0))
    side = np.zeros_like(p)
    ref = np.array([0, 0, 1.]) if abs(t[0][2]) < .9 else np.array([0, 1., 0])
    side[0] = unit(np.cross(t[0], ref))
    for i in range(1, len(p)):
        s = side[i - 1] - t[i] * (side[i - 1] @ t[i])
        side[i] = unit(s)
    return t, side, np.cross(side, t)


def tube(points, radius, mat, n=(24, 12), section=None, caps=True, tag=None, smooth_path=True, up=None, scale=None, power=2., bevel=0.):
    """A round (radius) or shaped (section: a closed line in side, up) bar along a line."""
    path = curve(points, seg(n[0], 2) + 1) if smooth_path else np.asarray(points, float)
    t, side, u = frames(path)
    if up is not None:
        side = unit(np.cross(t, np.asarray(up, float)))
        u = np.cross(side, t)
    if section is None:
        a = np.linspace(0, 2 * np.pi, seg(n[1], 5), endpoint=False)
        c, s = np.cos(a), np.sin(a)
        k = (np.abs(c) ** power + np.abs(s) ** power) ** (-1 / power)
        section = np.stack([c * k, s * k], 1) * radius
    section = np.asarray(section, float)
    if area2(section) < 0:
        section = section[::-1]
    grow = np.ones(len(path)) if scale is None else np.interp(np.linspace(0, 1, len(path)), np.linspace(0, 1, len(scale)), scale)
    if caps and bevel > 0 and not ROUGH:
        path = np.concatenate([path[:1], path[:1] + t[:1] * bevel, path[1:-1], path[-1:] - t[-1:] * bevel, path[-1:]])
        side, u = [np.concatenate([q[:1], q, q[-1:]]) for q in (side, u)]
        size = np.abs(section).max()
        grow = np.concatenate([[grow[0] * (1 - bevel / size)], grow, [grow[-1] * (1 - bevel / size)]])
    pos = path[:, None] + (side[:, None] * section[None, :, :1] + u[:, None] * section[None, :, 1:]) * grow[:, None, None]
    p, tri = grid(pos, closed_v=True, flip=True)
    if caps:
        cap = ears(section)
        tri = np.concatenate([tri, cap[:, ::-1], cap + (len(path) - 1) * len(section)])
    # outward: the first ring's normal must look away from the path
    part = Part(p, tri, mat, 40, tag)
    f = p[tri[0]]
    if np.dot(np.cross(f[1] - f[0], f[2] - f[0]), f.mean(0) - path[0]) < 0:
        part.tri = part.tri[:, ::-1]
    return part


def bolt(at, normal, mat, size=.006, head="hex", tag=None):
    """A fastener standing on a surface."""
    z = unit(normal)
    x = unit(np.cross(z, [0, 0, 1] if abs(z[2]) < .9 else [1, 0, 0]))
    y = np.cross(z, x)
    h = size * .55
    if head == "hex":
        washer = lathe([(0, size * 1.35), (h * .3, size * 1.35), (h * .3, size)], mat, 12, 0, axis="z")
        a = np.linspace(0, 2 * np.pi, 6, endpoint=False) + .3
        body = plate(np.stack([np.cos(a), np.sin(a)], 1) * size, h * .25, h * 1.5, mat, size * .12, 1)
        p = join([washer, body])
    else:  # a flush quarter-turn fastener: a ring and a slot
        p = lathe([(0, size * 1.1), (h * .5, size), (h * .5, size * .78), (h * .15, size * .7), (h * .3, 0)], mat, 12, 0, axis="z")
    p.basis(x, y, z, at)
    p.tag, p.smooth = tag or "bolt", 40
    # turned parts come out inside or outside by the axis swap: make sure
    return outward(p)


def outward(p):
    """Turns a closed part inside out if its volume is negative."""
    a, b, c = p.pos[p.tri[:, 0]], p.pos[p.tri[:, 1]], p.pos[p.tri[:, 2]]
    m = p.pos.mean(0)
    if np.einsum("ij,ij->", a - m, np.cross(b - m, c - m)) < 0:
        p.tri = p.tri[:, ::-1]
    return p


def mirrored(p):
    q = p.copy().scale((-1, 1, 1))
    q.mirror = p
    return q


# ---- normals ---------------------------------------------------------------------------------------------------------
def finish(p):
    """Corner normals: (corners, 3), averaged by size over the faces round a point that lie within the smooth angle."""
    pos, tri = p.pos, p.tri
    e = np.cross(pos[tri[:, 1]] - pos[tri[:, 0]], pos[tri[:, 2]] - pos[tri[:, 0]])
    keep = np.linalg.norm(e, axis=1) > 1e-13
    tri, e = tri[keep], e[keep]
    p.tri = tri
    face = unit(e)
    _, weld = np.unique(np.round(pos / 2e-5).astype(np.int64), axis=0, return_inverse=True)
    weld = weld.reshape(-1)
    corner = weld[tri].reshape(-1)
    order = np.argsort(corner, kind="stable")
    cuts = np.flatnonzero(np.diff(corner[order])) + 1
    limit = np.cos(np.radians(p.smooth))
    out = np.zeros((len(corner), 3))
    owner = np.arange(len(corner)) // 3
    for g in np.split(order, cuts):
        f = owner[g]
        n, w = face[f], e[f]
        near = (n @ n.T) >= limit
        out[g] = near @ w
    return unit(out).reshape(-1, 3, 3)


class Shape:
    """A smooth surface given as a function (u, v) -> point. Normals look away from `centre`."""

    def __init__(self, f, centre=lambda p: np.stack([p[..., 0] * 0, p[..., 1], p[..., 2] * 0], -1)):
        self.f, self.centre = f, centre

    def __call__(self, u, v):
        u, v = np.broadcast_arrays(np.asarray(u, float), np.asarray(v, float))
        return self.f(u, v)

    def normal(self, u, v, e=1e-4):
        u, v = np.broadcast_arrays(np.asarray(u, float), np.asarray(v, float))
        n = unit(np.cross(self.f(u + e, v) - self.f(u - e, v), self.f(u, v + e) - self.f(u, v - e)))
        p = self.f(u, v)
        s = np.sign((n * (p - self.centre(p))).sum(-1, keepdims=True))
        return n * np.where(s == 0, 1, s)


def line(keys):
    """A smooth function through (y, value, value ...) rows, highest y first or last."""
    k = np.array(sorted(keys), float)
    f = CubicSpline(k[:, 0], k[:, 1:], axis=0, bc_type="natural")
    return lambda y, n=0: f(np.clip(y, k[0, 0] - .05, k[-1, 0] + .05))[..., n]
