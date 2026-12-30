"""Texture space for coded parts: charts by direction, packed into one square; what is small gets a flat swatch."""
import numpy as np

import forge

SWATCH = 12  # texels


def charts(p, limit=52.):
    """Faces grouped into pieces that lie roughly in one plane."""
    pos, tri = p.pos, p.tri
    e = np.cross(pos[tri[:, 1]] - pos[tri[:, 0]], pos[tri[:, 2]] - pos[tri[:, 0]])
    area = np.linalg.norm(e, axis=1) / 2
    n = forge.unit(e)
    _, weld = np.unique(np.round(pos / 2e-5).astype(np.int64), axis=0, return_inverse=True)
    t = weld.reshape(-1)[tri]
    edges = {}
    near = [[] for _ in range(len(t))]
    for i, f in enumerate(t):
        for a, b in ((f[0], f[1]), (f[1], f[2]), (f[2], f[0])):
            k = (min(a, b), max(a, b))
            j = edges.setdefault(k, i)
            if j != i:
                near[i].append(j)
                near[j].append(i)
    label = np.full(len(t), -1)
    cos = np.cos(np.radians(limit))
    count = 0
    for s in np.argsort(-area):
        if label[s] >= 0:
            continue
        label[s] = count
        stack, mean = [s], n[s].copy()
        ref = n[s]
        while stack:
            i = stack.pop()
            for j in near[i]:
                if label[j] < 0 and n[j] @ ref > cos:
                    label[j] = count
                    stack.append(j)
                    mean += n[j] * area[j] / max(area[s], 1e-12)
        count += 1
    return label, n, area


def flat(p, label, n, area):
    """Each chart laid flat, metres, longest side level. Returns [(faces, corners (f, 3, 2), size)]."""
    out = []
    for c in range(label.max() + 1):
        f = np.flatnonzero(label == c)
        z = forge.unit((n[f] * area[f, None]).sum(0) + 1e-15)
        x = forge.unit(np.cross([0, 0, 1.], z) if abs(z[2]) < .9 else np.cross([0, 1., 0], z))
        q = p.pos[p.tri[f]].reshape(-1, 3) @ np.stack([x, np.cross(z, x)], 1)
        best = None
        for a in np.radians(np.arange(0, 90, 15)):
            r = q @ np.array([[np.cos(a), -np.sin(a)], [np.sin(a), np.cos(a)]])
            s = np.ptp(r, axis=0)
            if best is None or s[0] * s[1] < best[0]:
                best = (s[0] * s[1], r)
        r = best[1]
        if np.ptp(r[:, 0]) < np.ptp(r[:, 1]):
            r = np.stack([r[:, 1], -r[:, 0]], 1)
        r = r - r.min(0)
        out.append((f, r.reshape(-1, 3, 2), r.max(0)))
    return out


def pack(sizes, width):
    """Skyline packing of texel rectangles (w >= h). Places, and the height used."""
    order = np.argsort(-sizes[:, 1] * 10000 - sizes[:, 0])
    sky = np.zeros(width, int)
    at = np.zeros((len(sizes), 2), int)
    for i in order:
        w, h = sizes[i]
        if w > width:
            return None, 1 << 30
        view = np.lib.stride_tricks.sliding_window_view(sky, w)[::4].max(1)
        x = int(view.argmin())
        y = int(view[x])
        x *= 4
        at[i] = x, y
        sky[x:x + w] = y + h
    return at, int(sky.max())


def unwrap(levels, size, pad=3, small=.016, weights=None):
    """levels: a list of part lists, nearest first. Gives every part uv (faces, 3, 2) in 0..1 and returns the texels a
    metre has at the nearest level, and the swatches {material: texel}."""
    rects, owners, swatch = [], [], {}
    for level, parts in enumerate(levels):
        for p in parts:
            p.nrm = forge.finish(p)
            p.uv = None
            if p.mirror is not None:
                continue
            if np.ptp(p.pos, axis=0).max() < small or level >= 2 and np.ptp(p.pos, axis=0).max() < .05:
                swatch.setdefault(p.mat, None)
                continue
            for f, q, s in flat(p, *charts(p)):
                if s[0] * s[1] < 1e-7 or s.max() < .002:
                    swatch.setdefault(p.mat, None)
                    owners.append((p, f, None, None))
                    continue
                k = (1., .38, .2, .1)[level] * (weights or {}).get(p.mat, 1.)
                rects.append(s * k)
                owners.append((p, f, q * k, len(rects) - 1))
    rects = np.array(rects)
    low, high = 50., 6000.
    n = len(swatch)
    for _ in range(18):
        mid = (low * high) ** .5
        px = np.ceil(rects * mid).astype(int) + 1 + 2 * pad
        px = np.concatenate([px, np.full((n, 2), SWATCH)])
        _, used = pack(px, size)
        low, high = (mid, high) if used <= size else (low, mid)
    px = np.concatenate([np.ceil(rects * low).astype(int) + 1 + 2 * pad, np.full((n, 2), SWATCH)])
    at, used = pack(px, size)
    for i, m in enumerate(swatch):
        swatch[m] = at[len(rects) + i] + SWATCH / 2
    for parts in levels:
        for p in parts:
            if p.mirror is None:
                m = swatch.get(p.mat)
                p.uv = np.broadcast_to((m if m is not None else np.zeros(2)) / size, (len(p.tri), 3, 2)).copy()
    for p, f, q, r in owners:
        if q is not None:
            p.uv[f] = (q * low + at[r] + pad + .5) / size
    for parts in levels:
        for p in parts:
            if p.mirror is not None:
                p.uv = p.mirror.uv[:, ::-1]  # scale() turned the corners round
                assert len(p.uv) == len(p.tri)
    return low, swatch
