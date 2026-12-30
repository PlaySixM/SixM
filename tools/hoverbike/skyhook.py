"""The Skyhook: SixM's one-rider jet hover bike. All of it is made here, in code.

Metres, x right, y forward, z up, origin = the origin of the bike it is carried by. The rider's contact points are
fixed (measured poses): seat top (0, -.25, .21), grips (+-.27, .486, .32), pegs (+-.30, -.205, -.255). It hovers with
its origin .90 above the ground; the fins' feet hang at -.76.
"""
import numpy as np
from scipy.interpolate import PchipInterpolator

import forge
from forge import Part, block, bolt, grid, join, lathe, mirrored, outward, plate, rounded, seg, tube, unit

AXIS = -.267                                   # height of the jet's axis
OUTLET = .102                                  # and of the tail's own outlet
NOZZLE = np.array([0., -1.47, AXIS])
MUZZLE = np.array([.128, 1.10, .238])          # the rocket muzzles beside the lamp
HINGE = np.array([.105, 0., -.552])            # the fins' hinge, a line along the belly, right side
SPREAD = 24.                                   # degrees the fins rise in flight


class Kit:
    """Collects parts; `both` adds the mirrored twin."""

    def __init__(self, lod):
        self.lod, self.parts = lod, []

    def add(self, p, least=9):
        """least: the last level of detail this part is in."""
        if self.lod <= least:
            self.parts.append(p)

    def both(self, p, least=9):
        if self.lod <= least:
            self.parts += [p, mirrored(p)]


# ---- bodies through cross sections -----------------------------------------------------------------------------------------
def soften(points, radius, n=3):
    """A closed line in 3D with its corners rounded; always the same number of points, so rings can be joined."""
    p = np.asarray(points, float)
    r = np.broadcast_to(np.asarray(radius, float), (len(p),))
    n = 1 if forge.ROUGH else seg(n, 1)
    out = []
    for i in range(len(p)):
        a, b, c = p[i - 1], p[i], p[(i + 1) % len(p)]
        if n == 1:
            out.append(b)
            continue
        s, e = [b + unit(q - b) * min(r[i], .45 * np.linalg.norm(q - b)) for q in (a, c)]
        out += [(1 - t) ** 2 * s + 2 * t * (1 - t) * b + t * t * e for t in np.linspace(0, 1, n + 1)]
    return np.array(out)


def slim(stations, by):
    """The same sections, narrower."""
    return [(y, [(p[0] * by,) + tuple(p[1:]) for p in q]) for y, q in stations]


def loft(rings, mat, caps=(True, True), smooth=32., tag=None, inside=False):
    """A skin over closed rings of equal length, ends closed flat. inside: seen from within."""
    q = np.asarray(rings, float)
    pos, tri = grid(q, closed_v=True)
    n, m = q.shape[:2]
    tri = [tri]
    for end, on, turn in ((0, caps[0], False), (n - 1, caps[1], True)):
        if on:
            ring = q[end] - q[end].mean(0)
            _, _, axes = np.linalg.svd(ring)
            laid = ring @ axes[:2].T  # flat, so that a hollow outline is closed properly
            if forge.area2(laid) < 0:
                laid[:, 1] *= -1
            t = forge.ears(laid) + end * m
            tri.append(t if not turn else t[:, ::-1])
    tri = np.concatenate(tri)
    keep = np.linalg.norm(np.cross(pos[tri[:, 1]] - pos[tri[:, 0]], pos[tri[:, 2]] - pos[tri[:, 0]]), axis=1) > 1e-13
    p = outward(Part(pos, tri[keep], mat, smooth, tag))
    if inside:
        p.tri = p.tri[:, ::-1]
    return p


def through(stations, count, mirror=True, radius=.012, corner=3, straight=False):
    """Rings through (y, [(x, z), ...]) sections (or [(x, y, z), ...] ones). mirror: the points run from the top middle
    down the right side to the bottom middle."""
    y = np.array([s[0] for s in stations], float)
    k = np.array([[(p[0], s[0], p[1]) if len(p) == 2 else p for p in s[1]] for s in stations], float)
    order = np.argsort(y)
    y, k = y[order], k[order]
    if count <= len(y) or straight or forge.ROUGH:
        at = y
    else:  # all the stations and points evenly between them
        at = np.unique(np.round(np.concatenate([y, np.linspace(y[0], y[-1], seg(count))]), 5))
        at = at[np.concatenate([[True], np.diff(at) > .004])]
        at[-1] = y[-1]
    rows = PchipInterpolator(y, k, axis=0)(at)
    r = np.broadcast_to(np.asarray(radius, float), (k.shape[1],))
    out = []
    for q in rows:
        if mirror:
            left = q[1:-1][::-1] * (-1, 1, 1)
            out.append(soften(np.concatenate([q, left]), np.concatenate([r, r[1:-1][::-1]]), corner))
        else:
            out.append(soften(q, r, corner))
    return np.array(out)


def wall(points, low, high, mat, bevel=.004, **how):
    """A plate drawn in (y, z), standing between two x."""
    p = plate(points, low, high, mat, bevel, **how)
    return outward(p.basis((0, 1, 0), (0, 0, 1), (1, 0, 0)))


# ---- the body ------------------------------------------------------------------------------------------------------------
def cowl(k):
    """The beak: a flat top panel running back from the hexagonal lamp, then the open cockpit between two high cheeks."""
    # top middle, panel edge, the cheek's peak, widest crease, lower edge, bottom middle
    front = [(1.300, [(0, .305), (.030, .305), (.036, .304), (.064, .259), (.038, .213), (0, .213)]),
             (1.190, [(0, .335), (.040, .336), (.052, .345), (.092, .272), (.066, .204), (0, .200)]),
             (1.082, [(0, .362), (.050, .364), (.072, .386), (.118, .282), (.095, .196), (0, .184)])]
    back = [(1.082, front[-1][1]), (1.076, [(0, .322), (.050, .323), (.073, .388), (.120, .282), (.096, .195), (0, .183)]),
            (1.00, [(0, .318), (.060, .320), (.084, .410), (.138, .284), (.116, .176), (0, .160)]),
            (.90, [(0, .318), (.074, .320), (.101, .430), (.160, .286), (.146, .155), (0, .134)]),
            (.80, [(0, .322), (.086, .322), (.116, .440), (.178, .284), (.166, .146), (0, .118)]),
            (.735, [(0, .660, .326), (.092, .660, .326), (.126, .775, .441), (.184, .715, .278), (.172, .700, .145), (0, .700, .108)])]
    r = (.004, .003, .004, .010, .012, .004)
    for part, n in ((front, 8), (back, 12)):
        k.add(loft(through(part, n, radius=r, straight=k.lod > 1), "paint", smooth=24))
    face = np.array([(.034, .300), (.0585, .259), (.034, .218), (-.034, .218), (-.0585, .259), (-.034, .300)])
    ring = lambda steps: np.array([[(x * a, 1.300 + y, .259 + (z - .259) * a) for x, z in face] for a, y in steps])
    k.add(loft(ring(((1.10, -.012), (1.10, .010), (1.04, .014), (.90, .014), (.84, -.010), (.0, -.012))), "dark", (False, False), 20))
    k.add(loft(ring(((.80, -.006), (.70, .002), (.0, .006))), "lamp", (False, False), 40))
    # the cockpit: a leaning display, four knobs, the plate the bars stand on
    tilt = lambda p, at: p.turn((1, 0, 0), 38).move(at)
    k.add(tilt(block((.098, .056, .012), "dark", .003), (0, 1.047, .343)), 2)
    k.add(tilt(block((.086, .044, .004), "screen", .001), (0, 1.043, .350)), 2)
    for i in range(4):
        x = -.036 + i * .024
        k.add(lathe([(0, .0085), (.008, .0080), (.010, .0060), (.010, 0)], "steel", 14, .001, axis="z").move((x, 1.004, .318)), 1)
        k.add(lathe([(0, .0060), (.0115, .0052), (.0118, 0)], "void", 12, 0, axis="z").move((x, 1.004, .318)), 0)
    hexa = [(.030, -.095), (.066, -.052), (.066, .040), (.040, .075), (-.040, .075), (-.066, .040), (-.066, -.052), (-.030, -.095)]
    k.add(plate(hexa, .318, .334, "dark", .003).move((0, .690, 0)), 2)
    if k.lod < 1:
        for x, y in ((.048, .02), (.048, -.04), (-.048, .02), (-.048, -.04)):
            k.add(bolt((x, .69 + y, .334), (0, 0, 1), "steel", .0045, "socket"))


SHOULDER = [  # y, then: inner top, crease, widest, lower edge, inner edge below, inner wall
    (1.09, [(.060, .275), (.100, .280), (.112, .240), (.092, .198), (.050, .200), (.045, .240)]),
    (.95, [(.100, .285), (.150, .290), (.166, .230), (.140, .163), (.090, .165), (.080, .230)]),
    (.82, [(.135, .290), (.200, .286), (.218, .212), (.186, .112), (.130, .118), (.115, .210)]),
    (.72, [(.150, .288), (.235, .266), (.250, .182), (.215, .072), (.155, .082), (.135, .185)]),
    (.63, [(.160, .270), (.240, .220), (.258, .130), (.225, .012), (.165, .026), (.145, .140)]),
    (.50, [(.165, .175), (.235, .132), (.252, .058), (.226, -.064), (.168, -.050), (.150, .050)]),
    (.30, [(.172, .030), (.228, -.008), (.242, -.060), (.224, -.142), (.172, -.130), (.158, -.050)]),
    (.12, [(.182, -.098), (.220, -.135), (.230, -.160), (.222, -.205), (.180, -.200), (.170, -.150)]),
    (.035, [(.200, -.190), (.218, -.198), (.222, -.206), (.216, -.218), (.200, -.216), (.196, -.204)])]


def body_top(k):
    k.both(loft(through(SHOULDER, 34, False, (.01, .010, .035, .010, .008, .02), 4), "paint", smooth=30))
    # louvres where the shoulder falls away behind the bars
    top = PchipInterpolator([q[0] for q in SHOULDER[::-1]], [(np.array(q[1][0]) + q[1][1]) / 2 for q in SHOULDER[::-1]])
    for i in range(6):
        y = .690 - i * .026
        (x, z), (_, z1) = top(y), top(y - .01)
        fall = np.degrees(np.arctan2(z - z1, .01))
        k.both(block((.062, .017, .003), "void", 0).turn((1, 0, 0), fall).move((x, y, z + .0015)), 1)
        k.both(block((.064, .013, .0035), "paint", .001).turn((1, 0, 0), fall - 24).move((x, y + .006, z + .0065)), 1)
    collar = [(.735, [(0, .300), (.120, .298), (.165, .255), (.160, .170), (0, .160)]), (.640, [(0, .318), (.112, .314), (.168, .262), (.164, .150), (0, .130)]), (.585, [(0, .338), (.098, .332), (.164, .268), (.162, .130), (0, .115)])]
    k.add(loft(through(collar, 5, radius=(.004, .014, .012, .010, .004)), "paint", smooth=26))
    tank = [(.592, [(0, .578, .352), (.084, .578, .346), (.155, .592, .268), (.160, .592, .130), (0, .592, .115)]),
            (.545, [(0, .369), (.088, .363), (.156, .268), (.161, .116), (0, .104)]),
            (.473, [(0, .373), (.092, .366), (.157, .262), (.160, .108), (0, .100)]),
            (.36, [(0, .361), (.092, .352), (.152, .246), (.156, .086), (0, .086)]),
            (.22, [(0, .324), (.084, .314), (.137, .220), (.142, .086), (0, .086)]),
            (.06, [(0, .260), (.066, .251), (.117, .182), (.124, .089), (0, .089)]),
            (-.03, [(0, -.056, .208), (.050, -.050, .202), (.098, .006, .156), (.102, .026, .091), (0, .026, .091)])]
    k.add(loft(through(tank, 26, radius=(.03, .007, .012, .010, .004), corner=4), "paint", smooth=26))
    # filler cap
    k.add(block((.082, .086, .010), "dark", .004).turn((1, 0, 0), 4).move((0, .488, .3715)), 1)
    k.add(block((.068, .072, .012), "steel", .003).turn((1, 0, 0), 4).move((0, .488, .3735)), 2)
    k.add(block((.018, .012, .004), "gun", .001).turn((1, 0, 0), 4).move((0, .462, .3790)), 0)
    seat = [(.05, [(0, .010, .200), (.074, .016, .192), (.106, .048, .146), (.111, .078, .092), (0, .078, .092)]),
            (-.12, [(0, .205), (.080, .200), (.106, .160), (.110, .092), (0, .092)]),
            (-.30, [(0, .206), (.082, .201), (.108, .160), (.112, .092), (0, .092)]),
            (-.45, [(0, .213), (.082, .208), (.110, .160), (.114, .092), (0, .092)]),
            (-.545, [(0, .252), (.080, .246), (.110, -.535, .185), (.106, -.520, .088), (0, -.520, .088)]),
            (-.588, [(0, .312), (.076, .305), (.108, -.570, .215), (.104, -.555, .084), (0, -.555, .084)]),
            (-.628, [(0, .326), (.076, .319), (.106, -.612, .222), (.102, -.600, .080), (0, -.600, .080)])]
    k.add(loft(through(slim(seat, .885), 26, radius=(.03, .022, .03, .008, .004), corner=4), "leather", smooth=45))
    # the tail: high at the seat, running out into a slanted open tube
    tail = [(-.595, [(0, -.632, .327), (.076, -.632, .320), (.107, -.612, .222), (.110, -.520, .064), (.078, -.505, .029), (0, -.505, .029)]),
            (-.70, [(0, .302), (.075, .295), (.106, .205), (.106, .060), (.076, .029), (0, .029)]),
            (-.88, [(0, .247), (.070, .236), (.101, .165), (.100, .062), (.070, .027), (0, .024)]),
            (-1.02, [(0, .203), (.060, .184), (.092, .130), (.092, .066), (.060, .026), (0, .012)])]
    rings = through(slim(tail, .91), 20, radius=(.05, .02, .05, .03, .03, .03), corner=4)
    cut = rings[0].copy()  # the rearmost
    high = np.clip((cut[:, 2] - .012) / .191, 0, 1)
    cut[:, 1] = -1.345 + high * .285
    cut[:, 2] -= high * .014  # the top line goes on falling to the rim
    middle = np.array([0, 0, .108])
    lip = np.array([middle + (q - middle) * (1, 1, 1) for q in cut])
    full = np.concatenate([lip[None], rings])
    inner = [lip, *(np.column_stack([lip[:, 0] * s, np.minimum(lip[:, 1] + d, -.90) if d else lip[:, 1], .108 + (lip[:, 2] - .108) * s]) for s, d in ((.955, .004), (.93, .06)))]
    deep = np.column_stack([lip[:, 0] * .88, np.full(len(lip), -.93), .108 + (lip[:, 2] - .108) * .88])
    k.add(loft(full, "paint", (False, True), 34))
    k.add(loft(np.array(inner + [deep]), "dark", (False, True), 40, inside=True))
    ring = [(-1.030, .073), (-1.092, .0745), (-1.098, .0725), (-1.096, .0700), (-1.060, .057), (-1.055, .0545)]
    k.add(lathe(ring[::-1], "steel", 44, .001).move((0, 0, OUTLET)), 2)
    k.add(lathe([(-1.057, .055), (-1.030, .050), (-1.010, .046), (-1.000, .044)][::-1], "heat", 36, .001).move((0, 0, OUTLET)), 2)
    k.add(ember(-1.012, .0455, "tail", OUTLET), 2)
    # the bright tubes under the seat
    bend = [(.142, .205, .000), (.139, .192, .030), (.134, .165, .050), (.128, .120, .057)]
    path = [*forge.curve(bend, seg(8, 3)), (.121, -.40, .057), (.121, -1.050, .057)]
    k.both(tube(path, .0240, "steel", (26, 20), smooth_path=False, bevel=.003))
    k.both(lathe([(-1.052, .0185), (-1.053, 0)][::-1], "void", 16, 0).move((.121, 0, .057)), 1)
    k.both(tube([(.1295, .128, .0565), (.1325, .150, .0545)], .0275, "gun", (2, 20), smooth_path=False, bevel=.002), 1)


def middle(k):
    """What holds it together: the dark spine, the twin block, the side boxes with their louvres."""
    spine = [(.60, [(0, .16), (.08, .15), (.08, -.02), (0, -.04)]), (.30, [(0, .10), (.09, .095), (.075, -.08), (0, -.10)]), (.0, [(0, .10), (.09, .095), (.07, -.10), (0, -.12)]),
             (-.45, [(0, .10), (.10, .092), (.10, -.06), (0, -.08)]), (-1.0, [(0, .05), (.10, .045), (.09, -.02), (0, -.04)])]
    k.add(loft(through(spine, 8, radius=.01), "void", smooth=30))
    # side boxes
    k.both(block((.004, .003, .062), "void", 0).move((.1925, -.62, -.01)), 1)
    k.both(block((.088, .003, .003), "void", 0).move((.150, -.62, .0205)), 1)
    k.both(block((.088, .003, .003), "void", 0).move((.150, -.17, .0205)), 1)
    box = [(-.075, -.170), (-.128, .020), (-1.035, .020), (-1.035, -.052), (-.40, -.150)]
    k.both(wall(box, .105, .192, "paint", .006))
    grille = [(-.30, -.022), (-.70, -.022), (-.70, -.088), (-.33, -.140)]
    k.both(wall(grille, .188, .1945, "void", .001), 2)
    for i in range(9):
        y = -.325 - i * .044
        k.both(block((.006, .007, .115 - i * .007), "dark", .0015).turn((1, 0, 0), 12).move((.196, y, -.078 + i * .003)), 1)
    ring = lambda x, y0, y1, z, t: [(x, y0, z), (x, y0 * .7 + y1 * .3, z + t), (x, y1, z), (x, y0 * .7 + y1 * .3, z - t)]
    k.both(loft(np.array([ring(.180, -.86, -1.06, -.036, .012), ring(.205, -.88, -1.03, -.036, .009), ring(.240, -.925, -1.035, -.032, .004)]), "dark", smooth=20), 2)
    k.both(wall([(-.925, -.046), (-1.045, -.050), (-1.050, -.016), (-.95, -.012)], .237, .243, "dark", .002), 2)
    # the twin: finned barrels, heads, the ribbed hose
    for y0, tilt in ((.085, 24), (-.030, -10)):
        for i in range(8):
            k.add(block((.235 - .006 * (i % 2), .098, .0062), "gun", .0015).move((0, 0, i * .0165)).turn((1, 0, 0), tilt).move((0, y0, -.155)), 1)
        k.add(block((.19, .080, .150), "dark", .006).move((0, 0, .055)).turn((1, 0, 0), tilt).move((0, y0, -.155)))
    k.both(block((.052, .078, .078), "steel", .008).turn((1, 0, 0), 14).move((.165, .245, .015)))
    hose = forge.curve([(.150, .195, -.015), (.188, .130, -.030), (.196, .060, -.085), (.180, -.010, -.150), (.150, -.075, -.165)], 26)
    k.both(tube(hose, .0265, "rubber", (26, 14), smooth_path=False, scale=[1.0, .86] * 13), 2)


def ember(y, r, mat, at):
    """A glowing floor that faces the rear, in rings so that its colours have places to be."""
    n = 1 if forge.ROUGH else 6
    p = lathe([(y - .010 * (1 - q * q), r * q) for q in np.linspace(1, 0, n + 1)], mat, 32, 0).move((0, 0, at))
    a, b, c = (p.pos[p.tri[:, i]] for i in range(3))
    if np.cross(b - a, c - a)[:, 1].sum() > 0:
        p.tri = p.tri[:, ::-1]
    return p


def rivets(k, r, rows, count, size=.0028):
    """Rows of small flat rivets round the jet's axis; near the camera only."""
    if k.lod:
        return
    five = np.arange(5) * 2 * np.pi / 5
    one = np.concatenate([np.stack([np.cos(five) * size * f, np.sin(five) * size * f, np.full(5, h)], 1) for f, h in ((1, 0), (.7, .0013))])
    rim = [q for i in range(5) for q in ((i, (i + 1) % 5, 5 + (i + 1) % 5), (i, 5 + (i + 1) % 5, 5 + i))] + [(5, 6, 7), (5, 7, 8), (5, 8, 9)]
    pos, tri = [], []
    for y in rows:
        for a in np.arange(count) * 2 * np.pi / count:
            out, along = np.array([np.cos(a), 0, np.sin(a)]), np.array([np.sin(a), 0, -np.cos(a)])
            tri.append(np.array(rim) + 10 * len(tri))
            pos.append(out * (r - .0002) + (0, y, 0) + one[:, :1] * along + one[:, 1:2] * (0, 1, 0) + one[:, 2:] * out)
    k.add(Part(np.concatenate(pos), np.concatenate(tri), "gun", 20).move((0, 0, AXIS)))


def intake(k):
    """The big round duct low at the front, its fan, and the shroud raked back round it."""
    k.add(lathe([(.545, .188), (.552, .206), (.70, .213), (.752, .211), (.757, .207), (.752, .203), (.66, .196), (.60, .178), (.575, .176)], "steel", 72, .002).move((0, 0, AXIS)))
    k.add(lathe([(.60, .180), (.612, .172), (.585, .160), (.50, .158), (.48, 0)], "dark", 48, 0).move((0, 0, AXIS)))
    k.add(lathe([(.45, .150), (.50, .166), (.548, .194)], "dark", 40, 0).move((0, 0, AXIS)))
    k.add(outward(lathe([(.50, .046), (.545, .045), (.585, .032), (.605, .012), (.608, 0)], "fan", 28, .002)).move((0, 0, AXIS)))
    count = 18
    for i in range(count if k.lod < 2 else 9):
        s = np.linspace(.040, .157, seg(6, 2) + 1)
        a = -.55 * (s / .157) ** 1.3
        lead = np.stack([s * np.sin(a), np.full(len(s), .566) - .012 * s / .157, s * np.cos(a)], 1)
        b = a + .30 - .03 * s / .157
        trail = np.stack([s * np.sin(b), np.full(len(s), .508), s * np.cos(b)], 1)
        p = np.stack([lead, trail], 1)
        pos, tri = grid(p)
        pos = np.concatenate([pos, pos + (0, -.003, 0)])
        blade = Part(pos, np.concatenate([tri, tri[:, ::-1] + len(pos) // 2]), "fan", 50)
        k.add(blade.turn((0, 1, 0), i * 360 / (count if k.lod < 2 else 9)).move((0, 0, AXIS)), 2)
    # the spinner's swirl, rivets behind the lip
    if k.lod < 2:
        t = np.linspace(.3, 4.0 * np.pi, 40)
        r = .0032 * t
        k.add(tube(np.stack([r * np.cos(t), .6075 - .45 * r ** 1.35, r * np.sin(t)], 1), .0011, "steel", (40, 5), smooth_path=False, caps=False).move((0, 0, AXIS)), 1)
    rivets(k, .2115, (.700, .575), 60)
    # the shroud: a U round the duct; front edge leans back towards the top, top edge falls to the rear
    def ring(t, out):
        """t: 0 at the front edge, 1 at the rear; out: offset outwards."""
        horn = -.066 + (-.218 + .066) * t
        r = .243 + out - .008 * t
        pts = []
        for a in np.linspace(0, 1, seg(30, 8) + 1):
            if a < .22:
                s = a / .22
                z = horn + (AXIS - horn) * s
                x = (.196 + .010 * t + out) + (r - .196 - .010 * t - out) * np.sin(s * np.pi / 2)
            else:
                q = (a - .22) / .78 * np.pi / 2
                x, z = r * np.cos(q), AXIS - r * np.sin(q)
            pts.append((x, z))
        p = np.array(pts)
        p = np.concatenate([p, p[-2::-1] * (-1, 1)])
        low = np.clip((-.066 - p[:, 1]) / .444, 0, 1)
        front, rear = .527 + low * .241, .035 + .13 * np.clip((low - .35) / .65, 0, 1)
        return np.column_stack([p[:, 0], front + (rear - front) * t, p[:, 1]])
    ts = np.linspace(0, 1, seg(8, 1) + 1)
    outer, inner = np.array([ring(t, 0) for t in ts]), np.array([ring(t, -.027) for t in ts])
    lips = [ring(0, -.027), ring(0, -.022) + (0, .006, 0), ring(0, -.007) + (0, .006, 0)]  # a broad rounded front edge
    q = np.concatenate([inner[::-1], np.array(lips[1:]), outer])
    pos, tri = grid(q)
    shroud = Part(pos, tri, "paint", 34)
    e = pos[tri[-1]]
    if np.cross(e[1] - e[0], e[2] - e[0])[0] * e[:, 0].mean() < 0:
        shroud.tri = tri[:, ::-1]
    k.add(shroud)
    # its upper edge and rear are closed
    for s in (0, -1):
        edge = np.stack([inner[:, s], outer[:, s]], 1)
        pos, tri = grid(edge)
        p = Part(pos, tri, "paint", 30)
        e = pos[tri[0]]
        if np.cross(e[1] - e[0], e[2] - e[0])[2] < 0:
            p.tri = tri[:, ::-1]
        k.add(p)
    # under the beak: the ring fan and three radiators
    k.add(lathe([(-.016, .118), (.016, .124), (.020, .112), (-.010, .104), (-.016, .118)], "dark", 36, .001, axis="z", squash=(1, .80)).turn((1, 0, 0), -24).move((0, .80, .108)), 2)
    k.add(lathe([(-.004, 0), (-.004, .108), (.004, .108), (.004, 0)], "void", 30, 0, axis="z", squash=(1, .80)).turn((1, 0, 0), -24).move((0, .80, .106)), 2)
    def radiator(size, turns, at, count):
        """A framed core of thin upright fins."""
        w, h = size
        parts = [block((w + .020, .016, h + .020), "dark", .003), block((w, .004, h), "void", 0).move((0, .0095, 0))]
        if k.lod < 1:
            parts += [block((w / count * .42, .005, h - .004), "fan", 0).move(((i + .5 - count / 2) * w / count, .0125, 0)) for i in range(count)]
        for p in parts:
            for axis, angle in turns:
                p = p.turn(axis, angle)
            yield p.move(at)
    for p in radiator((.150, .056), (((1, 0, 0), -20),), (0, .632, -.006), 26):
        k.add(p, 2)
    for p in radiator((.044, .070), (((1, 0, 0), -26), ((0, 0, 1), -24)), (.148, .650, .030), 9):
        k.both(p, 2)
    neck = [(.60, [(0, .20), (.10, .19), (.13, .02), (0, -.02)]), (.40, [(0, .20), (.12, .19), (.15, -.06), (0, -.09)]), (.10, [(0, .10), (.12, .09), (.15, -.18), (0, -.20)])]
    k.add(loft(through(neck, 6, radius=.01), "void", smooth=30))


def jet(k):
    """The engine: gear case in the middle, a dark core with pipes, a riveted casing, a cone and the hot nozzle."""
    core = [(.20, .150), (.05, .170), (-.27, .176), (-.285, .186), (-.33, .186), (-.345, .172), (-.40, .172), (-.41, .184), (-.45, .184), (-.46, .170), (-.60, .170), (-.61, .186), (-.655, .186)]
    k.add(lathe(core[::-1], "gun", 48, .002).move((0, 0, AXIS)))
    case = [(-.655, .176), (-.655, .2005), (-.80, .2005), (-.803, .2045), (-.812, .2045), (-.815, .2005), (-.985, .2005), (-.988, .2045), (-.997, .2045), (-1.0, .2005), (-1.172, .200), (-1.175, .211), (-1.182, .213),
            (-1.200, .213), (-1.207, .211), (-1.210, .196), (-1.213, .166)]
    k.add(lathe(case[::-1], "steel", 72, .001).move((0, 0, AXIS)))
    rivets(k, .2005, (-.672, -.785, -.830, -.970, -1.012, -1.155), 72)
    rivets(k, .2130, (-1.191,), 84)
    cone = [(-1.205, .164), (-1.26, .163), (-1.36, .152), (-1.420, .140), (-1.455, .120), (-1.470, .112), (-1.474, .107), (-1.468, .103), (-1.42, .104), (-1.33, .110), (-1.20, .112)]
    k.add(lathe(cone[::-1], "heat", 60, .002).move((0, 0, AXIS)))
    k.add(ember(-1.250, .1105, "glow", AXIS))
    k.add(lathe([(-1.466, .1035), (-1.475, .1045), (-1.4765, .1070), (-1.472, .1085)], "hot", 48, 0).move((0, 0, AXIS)), 2)
    for i in range(16 if k.lod < 1 else 8):
        k.add(block((.004, .060, .044), "gun", .001).turn((0, 0, 1), 28).move((0, -1.31, .084)).turn((0, 1, 0), i * 360 / (16 if k.lod < 1 else 8)).move((0, 0, AXIS)), 1)
    # gear case plates
    plate1 = [(.150, -.300), (.110, -.215), (.03, -.200), (-.200, -.205), (-.228, -.230), (-.232, -.320), (-.290, -.345), (-.312, -.400), (-.300, -.490), (-.240, -.545), (-.02, -.558), (.110, -.530), (.150, -.440)]
    k.both(wall(rounded(plate1, .022, 4), .08, .232, "gear", .006))
    plate2 = [(-.055, -.300), (-.115, -.262), (-.175, -.262), (-.175, -.455), (-.055, -.442)]
    k.both(wall(rounded(plate2, .012, 3), .228, .254, "gear", .004), 2)
    plate3 = [(-.17, -.325), (-.245, -.325), (-.275, -.375), (-.275, -.43), (-.235, -.500), (-.17, -.500)]
    k.both(wall(rounded(plate3, .018, 3), .228, .244, "gear", .004), 2)
    k.both(lathe([(.225, .108), (.262, .108), (.268, .104), (.270, .096), (.268, .090), (.268, 0)], "gun", 40, .002, axis="x").move((0, .064, -.345)))
    if k.lod < 1:
        for a in range(8):
            t = np.radians(a * 45 + 22)
            k.both(bolt((.268, .064 + .080 * np.cos(t), -.345 + .080 * np.sin(t)), (1, 0, 0), "steel", .0050, "flush"))
        for y, z in ((.125, -.25), (-.0, -.215), (-.10, -.217), (-.205, -.235), (-.285, -.37), (-.295, -.47), (-.225, -.532), (-.12, -.54), (.0, -.545), (.10, -.52)):
            k.both(bolt((.232, y, z), (1, 0, 0), "steel", .0052))
    # pipes over the core
    for z, r, y0, y1 in ((-.135, .010, -.33, -.74), (-.165, .010, -.35, -.70), (-.325, .009, -.33, -.64), (-.36, .009, -.31, -.64), (-.395, .008, -.33, -.62)):
        x = np.sqrt(max(.196 ** 2 - (z - AXIS) ** 2, .01)) + .008
        path = [(x - .03, y0 + .03, z + .03), (x, y0, z), (x, (y0 + y1) / 2, z), (x + .004, y1, z)]
        k.both(tube(path, r, "steel", (12, 10), smooth_path=False), 1)
    k.both(tube([(.170, -.70, -.135), (.212, -.79, -.150), (.216, -.845, -.20), (.214, -.850, -.32), (.216, -.79, -.36), (.214, -.70, -.36)], .009, "steel", (30, 10)), 1)
    # struts from the side boxes to the engine, plate of the rear nozzle
    k.both(tube([(.186, -.305, -.125), (.190, -.325, -.19), (.200, -.36, -.27)], 0, "gun", (8, 4), section=[(-.004, -.016), (.004, -.016), (.004, .016), (-.004, .016)]), 2)
    k.both(tube([(.186, -.79, -.075), (.195, -.805, -.13), (.200, -.835, -.20)], 0, "gun", (8, 4), section=[(-.004, -.014), (.004, -.014), (.004, .014), (-.004, .014)]), 2)
    k.both(wall([(-.665, -.225), (-.805, -.225), (-.805, -.375), (-.665, -.375)], .17, .214, "steel", .004), 2)
    if k.lod < 1:
        for y in (-.682, -.788):
            for z in (-.240, -.300, -.360):
                k.both(bolt((.214, y, z), (1, 0, 0), "gun", .0045))
    # the bent nozzles, front on the shroud and rear on the casing
    for y, x0 in ((.331, .200), (-.736, .186)):
        path = [(x0, y, -.302), (x0 + .034, y, -.302), (x0 + .060, y, -.312), (x0 + .072, y, -.340), (x0 + .073, y, -.372), (x0 + .073, y, -.395)]
        k.both(tube(path, .040, "steel", (18, 24), caps=False))
        k.both(lathe([(-.448, .034), (-.462, .034), (-.462, .041), (-.440, .0415), (-.437, .044), (-.430, .044), (-.427, .0415), (-.410, .0415), (-.407, .044), (-.400, .044), (-.394, .040)], "heat", 24, 0, axis="z").move((x0 + .073, y, 0)), 2)
        k.both(lathe([(-.449, 0), (-.450, .036)], "void", 16, 0, axis="z").move((x0 + .073, y, 0)), 2)
        k.both(lathe([(x0 - .004, .054), (x0 + .006, .054), (x0 + .010, .044)], "dark", 24, 0, axis="x").move((0, y, -.302)), 1)


def controls(k):
    """Bars, switch gear, pegs, the small winglets and the rocket muzzles."""
    grip = np.array([(.222, .522, .340), (.27, .486, .320), (.405, .385, .264)])
    bar = [(0, .585, .432), (.080, .585, .432), (.120, .578, .426), (.165, .553, .388), (.200, .535, .352), (.235, .512, .334)]
    k.both(tube(bar, .0125, "steel", (22, 14)))
    a, b = grip[0], grip[2]
    d = unit(b - a)
    along = lambda s0, s1, r, mat, bevel=.002, n=18: tube([a + d * s0, a + d * s1], r, mat, (2, n), smooth_path=False, bevel=bevel)
    length = np.linalg.norm(b - a)
    k.both(along(0, length, .0160, "rubber", .003))
    for i in range(6):
        k.both(along(.046 + i * .0225, .0665 + i * .0225, .0185, "rubber", .002), 1)
    k.both(along(length - .012, length + .004, .0195, "dark", .003), 1)
    k.both(along(-.016, .034, .0265, "dark", .004), 2)
    # switches on the riders' side of the boxes
    back, up = unit(np.cross(d, (0, 0, 1))), unit(np.cross(np.cross(d, (0, 0, 1)), d))
    back = back if back[1] < 0 else -back
    up = up if up[2] > 0 else -up
    face = unit(back + up * .7)
    for u, w, size, mat in ((.004, .009, (.017, .011, .007), "red"), (.024, .009, (.010, .010, .006), "red"), (.004, -.010, (.012, .007, .006), "red"), (.022, -.010, (.007, .007, .006), "steel")):
        across = unit(np.cross(face, d))
        k.both(block(size, mat, .0012).basis(d, across, face, a + d * u + across * w + face * .0245), 1)
    k.add(block((.036, .042, .036), "dark", .003).turn((0, 1, 0), 40).move((.158, .558, .392)), 2)
    if k.lod < 1:
        for x in (-.011, .011):
            k.add(bolt(np.array((.158, .537, .392)) + (x, 0, -x), (0, -1, 0), "steel", .0035, "socket"))
    # the short control tube on the left bar
    s, e = np.array([-.212, .570, .438]), np.array([-.128, .612, .474])
    f = unit(e - s)
    k.add(tube([s, e], .0185, "dark", (2, 20), smooth_path=False, bevel=.003), 2)
    for i in range(3):
        p = s + f * (.020 + i * .024)
        k.add(tube([p, p + f * .003], .0195, "rubber", (2, 20), smooth_path=False), 0)
    for i, mat in ((0, "red"), (1, "green"), (2, "red")):
        k.add(block((.013, .010, .006), mat, .001).basis(f, unit(np.cross((0, -.8, .6), f)), (0, -.8, .6), s + f * (.018 + i * .024) + np.array((0, -.8, .6)) * .0175), 1)
    k.add(tube([(-.165, .553, .388), (-.170, .575, .420), (-.170, .590, .452)], .006, "dark", (5, 8), smooth_path=False), 1)
    k.add(tube([(-.158, .557, .395), (-.172, .549, .381)], .0160, "dark", (2, 16), smooth_path=False, bevel=.001), 1)
    riser = [(.735, .326), (.648, .326), (.560, .430), (.566, .448), (.606, .449), (.640, .420)]
    k.add(wall(rounded(riser, .008, 3), -.033, .033, "dark", .004))
    # pegs: where the feet are. Flat, tapering, ribbed
    peg = np.array([[(x, y, z + s) for y, s in ((-.205 - w, -.007), (-.205 + w, -.007), (-.205 + w, .007), (-.205 - w, .007))] for x, w, z in ((.238, .013, -.258), (.352, .024, -.255))])
    k.both(loft(peg, "dark", smooth=20), 2)
    for i in range(9):
        k.both(block((.004, .034 + i * .0016, .003), "rubber", 0).move((.262 + i * .0105, -.205, -.2470)), 0)
    k.both(block((.030, .030, .030), "gun", .004).move((.236, -.205, -.262)), 1)
    # the foot lever, left; the brake, right
    k.add(tube([(-.250, -.17, -.270), (-.252, -.10, -.33), (-.254, -.06, -.36)], .0055, "steel", (4, 8), smooth_path=False), 1)
    k.add(tube([(-.250, -.06, -.36), (-.318, -.06, -.36)], .0095, "dark", (2, 12), smooth_path=False, bevel=.002), 1)
    k.add(tube([(.250, -.17, -.270), (.252, -.08, -.30), (.262, -.03, -.29)], .0055, "steel", (4, 8), smooth_path=False), 1)
    k.add(block((.040, .034, .008), "dark", .002).move((.276, -.022, -.288)), 1)
    # front winglets: a thick root, a thin swept blade, a leaning end plate
    ring = lambda x, y0, y1, z, t: [(x, y0, z), (x, y0 * .7 + y1 * .3, z + t), (x, y1, z), (x, y0 * .7 + y1 * .3, z - t)]
    k.both(loft(np.array([ring(.215, .875, .560, .192, .020), ring(.292, .815, .585, .190, .015), ring(.300, .800, .592, .190, .009), ring(.402, .715, .570, .198, .005)]), "dark", smooth=20))
    k.both(wall([(.735, .186), (.560, .180), (.552, .214), (.700, .222)], .398, .407, "dark", .002))
    # muzzles beside the lamp
    m = lathe([(-.075, .012), (-.075, .0165), (.030, .0165), (.034, .0140), (.034, .0105), (-.02, .0100), (-.021, 0)], "gun", 18, .001)
    k.both(m.move(MUZZLE))


def belly(k):
    """The flat beam under everything, which carries the fins."""
    s = [(.600, [(0, -.520), (.085, -.520), (.100, -.535), (.098, -.545), (0, -.548)]), (.50, [(0, -.510), (.100, -.512), (.112, -.545), (.104, -.592), (0, -.594)]),
         (-.13, [(0, -.500), (.106, -.502), (.112, -.545), (.106, -.596), (0, -.598)]), (-.26, [(0, -.490), (.106, -.492), (.112, -.535), (.106, -.575), (0, -.577)]),
         (-.74, [(0, -.450), (.106, -.462), (.112, -.525), (.106, -.572), (0, -.574)]), (-.825, [(0, -.470), (.100, -.480), (.106, -.520), (.100, -.535), (0, -.537)])]
    k.add(loft(through(s, 8, radius=(.004, .008, .012, .008, .004), straight=True), "paint", smooth=28))


def body(lod=0):
    k = Kit(lod)
    forge.FINE, forge.ROUGH = (1., .55, .30, .18)[lod], lod >= 2
    for part in (cowl, body_top, middle, intake, jet, controls, belly):
        part(k)
    forge.FINE, forge.ROUGH = 1., False
    return k.parts


def glass(lod=0):
    """The lens over the lamp and over the dials."""
    if lod >= 3:
        return []
    face = np.array([(.030, .294), (.0505, .259), (.030, .224), (-.030, .224), (-.0505, .259), (-.030, .294)])
    return [loft(np.array([[(x * a, 1.300 + y, .259 + (z - .259) * a) for x, z in face] for a, y in ((1., 0.), (.9, .006), (0., .010))]), "glass", (False, False), 50)]


# ---- the fins ------------------------------------------------------------------------------------------------------------
def fins(lod=0):
    """Both right fins, in the bike's own place, as they stand below it when it hovers. One prop: they turn together."""
    forge.FINE, forge.ROUGH = (1., .55, .30, .18)[lod], lod >= 2
    k = Kit(lod)
    for outline, foot, drop, thick in (
            # (sideways from the hinge, y) round the blade; the foot's middle; height lost per metre sideways
            ([(0., .620), (0., .235), (.200, .385), (.262, .350), (.640, .905), (.640, 1.085)], (.640, .995, .200), .335, .013),
            ([(0., -.500), (.255, -.985), (.255, -1.120), (0., -.800)], (.255, -1.055, .165), .72, .012)):
        p = plate(rounded(outline, [.004, .010, .010, .010, .004, .004] if len(outline) > 4 else .004, 2), -thick, 0, "paint", .0045)
        # thinner towards the tip, hanging down
        out = p.pos[:, 0]
        p.pos[:, 2] = p.pos[:, 2] * (1 - .45 * np.clip(out / foot[0], 0, 1)) - out * drop
        p.pos = p.pos + (HINGE[0], 0, HINGE[2])
        k.add(outward(p))
        z = HINGE[2] - foot[0] * drop
        k.add(plate(rounded([(-.030, -foot[2] / 2), (.026, -foot[2] / 2), (.026, foot[2] / 2), (-.030, foot[2] / 2)], .012, 3), -.018, .002, "rubber", .004).move((HINGE[0] + foot[0], foot[1], z)))
    forge.FINE, forge.ROUGH = 1., False
    return k.parts


def fin_pose(t):
    """(turn, place) of the right fins' prop: t 0 as it stands .. 1 spread. The left ones are its mirror image."""
    a = np.radians(-SPREAD * t)  # the outer end rises
    c, s = np.cos(a), np.sin(a)
    r = np.array([[c, 0, s], [0, 1, 0], [-s, 0, c]])
    return r, HINGE - r @ HINGE
