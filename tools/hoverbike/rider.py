"""A plain figure in the riding pose, for pictures only: shows the size of the bike and that hands, seat and feet meet it."""
import numpy as np

import forge
import shots

SUIT, SKIN, HAT = "26282D", "1A1B1E", "0E0F12"


def limb(points, radii):
    """A soft tube through joints, thick and thin as given."""
    p = forge.curve(points, 24)
    at = np.linspace(0, 1, len(radii))
    r = np.interp(np.linspace(0, 1, 24), at, radii)
    body = forge.tube(p, 1., "suit", (24, 18), smooth_path=False, scale=list(r))
    return [body] + [ball(q, k) for q, k in ((p[0], r[0]), (p[-1], r[-1]))]


def ball(at, r, squash=(1, 1, 1), mat="suit"):
    a = np.linspace(-np.pi / 2, np.pi / 2, 15)
    p = forge.outward(forge.lathe([(np.sin(t), max(np.cos(t), 0)) for t in a], mat, 24, 0, axis="z"))
    p.pos = p.pos * (np.array(squash) * r) + at
    p.smooth = 80
    return p


def figure():
    out = limb([(0, -.25, .315), (0, -.12, .50), (0, .06, .70), (0, .11, .80)], [.135, .125, .150, .085])
    for p in out:  # the trunk is wider than deep
        p.pos = p.pos * (1.22, 1, 1)
    for s in (-1, 1):
        out += limb([(.10 * s, -.21, .30), (.215 * s, .135, .115)], [.092, .062])
        out += limb([(.215 * s, .135, .115), (.285 * s, -.215, -.155)], [.060, .043])
        out += limb([(.292 * s, -.262, -.205), (.300 * s, -.190, -.213), (.305 * s, -.045, -.222)], [.044, .044, .034])
        out += limb([(.175 * s, .10, .755), (.285 * s, .245, .545)], [.062, .044])
        out += limb([(.285 * s, .245, .545), (.295 * s, .435, .350)], [.043, .033])
        out += [ball((.300 * s, .462, .322), .046, (.9, 1, .9), "skin")]
    out += limb([(0, .10, .80), (0, .145, .91)], [.060, .056])
    out += [ball((0, .175, .985), .128, (.92, 1.08, 1.05), "hat")]
    return out


def add(s):
    """Into a scene of shots.py."""
    ids = {"suit": s.material(shots.hexcolour(SUIT), rough=.75), "skin": s.material(shots.hexcolour(SKIN), rough=.6), "hat": s.material(shots.hexcolour(HAT), rough=.25, coat=1)}
    for p in figure():
        n = forge.finish(p).reshape(-1, 3)
        pos = p.pos[p.tri].reshape(-1, 3)
        s.add(pos, n, np.zeros((len(pos), 2)), np.arange(len(pos)).reshape(-1, 3), ids[p.mat])
