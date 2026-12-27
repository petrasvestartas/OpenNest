"""Cuts a sheet in the computer and says what goes wrong: a second opinion on tool paths, made without the code that makes them.

    findings = simulate(sheet, thickness, parts, moves, tool)

The material is a stack of slices. Every slice loses what the tool sweeps at its height, move after move in cutting order. The tool is
a cylinder with a flat end, upright or leaning, with a holder above it. Lengths in one unit, z = 0 is the lower side of the sheet.

It is geometry only. Not in it: forces, bending and heat, chips, the machine's own limits, clamps, how a leaning head turns between two moves,
tools with another shape than a cylinder. "No findings" means: none of the codes below, for this tool and this order.
"""

import math
from dataclasses import dataclass
from dataclasses import field

import numpy as np
from shapely.geometry import MultiPoint
from shapely.geometry import Point
from shapely.geometry import Polygon
from shapely.ops import unary_union
from shapely.strtree import STRtree

CODES = {
    "own": "the tool cuts into the part it follows",
    "neighbour": "the tool cuts into another part",
    "outside": "the tool leaves the sheet",
    "table": "the tool goes deeper into the table than allowed",
    "short": "the cut is deeper than the cutting length of the tool",
    "holder": "the holder touches the material",
    "rapid": "a move above the material goes through it",
    "joined": "the part is still joined to the sheet above the tabs",
    "left": "material stays on the part",
    "loose": "the part comes free and the tool goes on beside it",
    "scrap": "a loose piece that is no part",
    "tab": "a tab is missing or narrower than wanted",
}


@dataclass
class Tool:
    diameter: float
    cutting: float = math.inf  # length that cuts
    free: float = math.inf  # from the end of the tool to the holder
    holder: float = 0.0  # diameter of the holder


@dataclass
class Part:
    """Rings of the lower and of the upper side, outline first; point i of one belongs to point i of the other."""

    name: object
    low: list
    high: list = None

    def __post_init__(self):
        self.low = [np.asarray(r, float)[:, :2] for r in self.low]
        self.high = (
            self.low if self.high is None else [np.asarray(r, float)[:, :2] for r in self.high]
        )

    def section(self, f):
        """The part at the height f, 0 = lower, 1 = upper side."""
        rings = [Polygon((1 - f) * a + f * b).buffer(0) for a, b in zip(self.low, self.high)]

        return rings[0].difference(unary_union(rings[1:])) if len(rings) > 1 else rings[0]

    def moved(self, m):
        """m: 2 x 3 matrix."""
        m = np.asarray(m, float)

        def put(rings):
            return [r @ m[:, :2].T + m[:, 2] for r in rings]

        return Part(self.name, put(self.low), put(self.high))


@dataclass
class Move:
    """The end of the tool along points (n x 3). axis: towards the holder, one for all or one per point. part: the one it follows."""

    points: object
    part: object = None
    axis: object = (0.0, 0.0, 1.0)
    rapid: bool = False

    def poses(self, step=math.radians(1)):
        """Points and axes, with steps in between where the axis turns."""
        p = np.atleast_2d(np.asarray(self.points, float))
        a = np.broadcast_to(np.asarray(self.axis, float), p.shape)
        a = a / np.linalg.norm(a, axis=1)[:, None]

        if (a[:, 2] <= 0.05).any():
            raise ValueError("the tool lies flat or points up")

        P, A = [p[0]], [a[0]]

        for i in range(1, len(p)):
            turn = math.acos(min(1.0, max(-1.0, float(a[i - 1] @ a[i]))))
            n = max(1, math.ceil(turn / step))

            for k in range(1, n + 1):
                f = k / n
                b = (1 - f) * a[i - 1] + f * a[i]
                P.append((1 - f) * p[i - 1] + f * p[i])
                A.append(b / np.linalg.norm(b))

        return np.array(P), np.array(A)


@dataclass
class Finding:
    code: str
    part: object = None  # name
    move: int = -1
    at: tuple = None  # x, y
    value: float = 0.0  # mm: how deep, how wide, how far
    other: object = None  # name of the part that is followed

    def __str__(self):
        who = f"part {self.part}: " if self.part is not None else ""
        by = f", while it follows part {self.other}" if self.other is not None else ""
        where = f" at {self.at[0]:.1f}, {self.at[1]:.1f}" if self.at else ""

        return f"{who}{CODES[self.code]}{by}, {self.value:.2f}{where}"


@dataclass
class Result:
    findings: list
    heights: list  # 0 to 1
    rest: list  # material left, one per height
    free: dict = field(default_factory=dict)  # part -> (move, share of it) at which it came loose

    def codes(self):
        return sorted({f.code for f in self.findings})

    def of(self, code):
        return [f for f in self.findings if f.code == code]


EVERY = 32  # moves between two copies of the sheet that are kept
ROUND = np.linspace(0, 2 * math.pi, 64, endpoint=False)


def tool_section(p, a, z, radius, begin=0.0, end=math.inf):
    """Points of the cylinder with the end p and the axis a at the height z, between begin and end along the axis; None = nothing there.

    The cylinder is cut by the plane in an ellipse, and its flat ends cut the ellipse straight.
    """
    along = (z - p[2]) / a[2]
    lean = math.hypot(a[0], a[1])

    if lean < 1e-9:
        if not begin <= along <= end:
            return None

        return p[:2] + radius * np.column_stack([np.cos(ROUND), np.sin(ROUND)])

    e = a[:2] / lean
    u, w = radius / a[2] * np.cos(ROUND), radius * np.sin(ROUND)
    lo, hi = (begin - along) / lean, (end - along) / lean

    if lo >= radius / a[2] or hi <= -radius / a[2]:
        return None

    keep = (u >= lo) & (u <= hi)
    pts = [np.column_stack([u, w])[keep]]

    for x in (lo, hi):  # where the flat end crosses the ellipse
        if abs(x) < radius / a[2]:
            y = radius * math.sqrt(1 - (x * a[2] / radius) ** 2)
            pts.append(np.array([[x, y], [x, -y]]))

    q = np.vstack(pts)

    return p[:2] + a[:2] / a[2] * (z - p[2]) + q[:, :1] * e + q[:, 1:] * np.array([-e[1], e[0]])


def sweep(P, A, z, radius, begin=0.0, end=math.inf):
    """Pieces of what the cylinder covers at the height z, one per step: between two places with the same axis the hull is exact."""
    s = [tool_section(p, a, z, radius, begin, end) for p, a in zip(P, A)]

    if len(s) == 1:
        s = s * 2

    out = []

    for x, y in zip(s, s[1:]):
        q = [v for v in (x, y) if v is not None]
        h = MultiPoint(np.vstack(q)).convex_hull if q else None
        out.append(h if h is not None and h.geom_type == "Polygon" else Polygon())

    return out


def pieces(g):
    return [x for x in getattr(g, "geoms", [g]) if x.geom_type == "Polygon" and x.area > 1e-6]


def depth(area):
    """Width of the widest place."""

    if area.is_empty or area.area < 1e-9:
        return 0.0

    lo, hi = 0.0, math.sqrt(area.area)

    for _ in range(30):
        m = (lo + hi) / 2

        if area.buffer(-m).is_empty:
            hi = m
        else:
            lo = m

    return 2 * lo


def into(area, part):
    """How deep the area reaches into the part, and where: the part shrinks until it no longer meets the area."""
    area = unary_union(pieces(area))  # a touch alone is no depth, and lines among areas stop GEOS

    if area.is_empty:
        return 0.0, None

    lo, hi, at = 0.0, math.sqrt(part.area), None

    for _ in range(24):
        m = (lo + hi) / 2
        x = part.buffer(-m).intersection(area)

        if x.is_empty:
            hi = m
        else:
            lo, at = m, spot(x)

    return lo, at


def spot(area):
    q = (
        max(pieces(area), key=lambda g: g.area).representative_point()
        if pieces(area)
        else area.representative_point()
    )
    return (q.x, q.y)


def slices(moves, thickness, wanted, diameter):
    """Heights from 0 to 1: the wanted ones, one between every two depths the tool goes to, so that no tab or pocket is missed, and so
    many that a leaning cut separates neighbouring slices too: it moves sideways by less than half its width from one to the next."""
    level = sorted(
        {0.0, 1.0}
        | {
            round(float(z) / thickness, 6)
            for m in moves
            if not m.rapid
            for z in np.atleast_2d(np.asarray(m.points, float))[:, 2]
            if 0 < z < thickness
        }
    )
    out = set(wanted)

    for a, b in zip(level, level[1:]):
        if not any(a < h < b for h in out):
            out.add((a + b) / 2)

        if b - a > 1e-3 and b < 1:
            out |= {b - 1e-4, b + 1e-4}

    axes = (
        np.vstack([np.atleast_2d(np.asarray(m.axis, float)) for m in moves])
        if moves
        else np.array([[0, 0, 1.0]])
    )
    lean = float((np.hypot(axes[:, 0], axes[:, 1]) / np.linalg.norm(axes, axis=1)).max())
    most = 0.5 * diameter / lean / thickness if lean > 1e-9 else 1
    done = sorted(out)

    for a, b in zip([0.0] + done, done + [1.0]):
        n = math.ceil((b - a) / most)
        out |= {a + (b - a) * i / n for i in range(1, n)}

    return sorted(out)


class Stack:
    """The material: one area per height. What hangs together over all heights is one body."""

    def __init__(self, sheet, heights):
        self.sheet = sheet
        self.rest = [sheet for _ in heights]

    def cut(self, gone):
        self.rest = [r if g.is_empty else r.difference(g) for r, g in zip(self.rest, gone)]

    def copy(self):
        s = Stack(self.sheet, [])
        s.rest = list(self.rest)

        return s

    def bodies(self):
        """Lists of (slice, piece), and whether the body reaches the edge of the sheet: the sheet is held there."""
        nodes = [(k, g) for k, r in enumerate(self.rest) for g in pieces(r)]
        up = list(range(len(nodes)))

        def root(i):
            while up[i] != i:
                up[i] = up[up[i]]
                i = up[i]

            return i

        level = {}

        for i, (k, _) in enumerate(nodes):
            level.setdefault(k, []).append(i)

        for k, ids in level.items():
            below = level.get(k - 1, [])

            if not below:
                continue

            tree = STRtree([nodes[j][1] for j in below])

            for i in ids:
                for q in tree.query(nodes[i][1], predicate="intersects"):
                    j = below[q]

                    if root(i) != root(j) and nodes[i][1].intersection(nodes[j][1]).area > 1e-6:
                        up[root(i)] = root(j)

        edge = self.sheet.exterior.buffer(1e-6)
        found = {}

        for i, n in enumerate(nodes):
            found.setdefault(root(i), []).append(n)

        return [(b, any(g.intersects(edge) for _, g in b)) for b in found.values()]


def bridge(rest, body, at, reach):
    """Width of the material that joins the area `body` with what is `reach` away from it, near the point `at`."""
    near = rest.intersection(Point(at).buffer(2.5 * reach))
    far = near.difference(body.buffer(0.95 * reach))

    def joins(w):
        g = near.buffer(-w / 2, quad_segs=4)
        return any(
            x.distance(body) <= w / 2 + 1e-6 and x.distance(far) <= w / 2 + 1e-6 for x in pieces(g)
        )

    if far.is_empty or not joins(1e-4):
        return 0.0

    lo, hi = 1e-4, 4 * reach

    for _ in range(20):
        m = (lo + hi) / 2
        lo, hi = (m, hi) if joins(m) else (lo, m)

    return lo


def simulate(
    sheet,
    thickness,
    parts,
    moves,
    tool,
    tabs=(),
    heights=(0.02, 0.25, 0.5, 0.75, 0.98),
    tolerance=0.05,
    table=0.0,
    over=0.0,
    left=None,
    held=None,
):
    """Cuts and returns a Result.

    tabs        (part, x, y, height, width) per tab, for the check that it is there at the end
    tolerance   smaller damage is not reported
    table       how deep the tool may go below the sheet
    over        how far it may leave the sheet
    left        material that may stay on a part, by default what a round tool leaves in a right inner corner
    held        a part with at least this area is held without tabs, for example by vacuum; None = only the sheet around it holds a part
    """
    heights = slices(moves, thickness, heights, tool.diameter)
    zs = [h * thickness for h in heights]
    r = tool.diameter / 2
    left = (1 - math.sqrt(0.5)) * r + tolerance if left is None else left
    want = {p.name: [p.section(h) for h in heights] for p in parts}
    core = {n: [s.buffer(-tolerance) for s in v] for n, v in want.items()}
    names = list(want)
    trees = [STRtree([core[n][k] for n in names]) for k in range(len(heights))]
    stack, out, free, ways = Stack(sheet, heights), [], {}, []
    states = [stack.copy()]
    frame = sheet.buffer(over + 1e-6, join_style=2)

    for m, move in enumerate(moves):
        P, A = move.poses()
        steps = [sweep(P, A, z, r) for z in zs]
        gone = [unary_union(s) for s in steps]

        # the machine: table, cutting length, holder, edge of the sheet
        lean = np.hypot(A[:, 0], A[:, 1])

        if not move.rapid:
            low = P[:, 2] - r * lean
            i = int(np.argmin(low))

            if low[i] < -table - 1e-6:
                out.append(Finding("table", None, m, tuple(P[i, :2]), -low[i], move.part))

            need = (thickness - P[:, 2]) / A[:, 2] + r * lean / A[:, 2]
            i = int(np.argmax(need))

            if need[i] > tool.cutting + 1e-6:
                out.append(
                    Finding("short", None, m, tuple(P[i, :2]), need[i] - tool.cutting, move.part)
                )

        if tool.holder > 0 and math.isfinite(tool.free):
            for k, z in [(k, z) for k, z in enumerate(zs)] + [(len(zs) - 1, thickness)]:
                hit = unary_union(sweep(P, A, z, tool.holder / 2, tool.free)).intersection(
                    stack.rest[k]
                )

                if depth(hit) > tolerance:
                    out.append(Finding("holder", None, m, spot(hit), depth(hit), move.part))
                    break

        cover = unary_union(gone)
        beyond = cover.difference(frame)

        if not move.rapid and depth(beyond) > tolerance:
            out.append(Finding("outside", None, m, spot(beyond), depth(beyond), move.part))

        if move.rapid:
            hit = max((g.intersection(s) for g, s in zip(gone, stack.rest)), key=lambda x: x.area)

            if depth(hit) > tolerance:
                out.append(Finding("rapid", None, m, spot(hit), depth(hit), move.part))

        # the parts
        worst = {}

        for k, g in enumerate(gone):
            if g.is_empty:
                continue

            for q in trees[k].query(g, predicate="intersects"):
                n = names[q]
                x = g.intersection(want[n][k])
                w = into(x, want[n][k])

                if w[0] > tolerance and w[0] > worst.get(n, (0,))[0]:
                    worst[n] = w

        for n, (w, at) in worst.items():
            own = n == move.part
            out.append(
                Finding("own" if own else "neighbour", n, m, at, w, None if own else move.part)
            )

        ways.append((P, steps))
        stack.cut(gone)

        if len(ways) % EVERY == 0:
            states.append(stack.copy())

    # when a part comes free. Material only goes away, so a part that is free stays free, and the
    # moment is found by halving
    known = {}

    def after(i):
        """The sheet after i moves: a full copy per move would need gigabytes."""
        s = states[i // EVERY].copy()

        for _, steps in ways[i - i % EVERY : i]:
            s.cut([unary_union(x) for x in steps])

        return s

    def is_loose(n, i):
        if i not in known:
            known[i] = loose(after(i), want, held)

        return n in known[i]

    for n in sorted(loose(stack, want, held), key=str):
        lo, hi = 0, len(moves)  # free after `hi` moves, not after `lo`

        while hi - lo > 1:
            mid = (lo + hi) // 2
            lo, hi = (lo, mid) if is_loose(n, mid) else (mid, hi)

        m, (P, steps) = hi - 1, ways[hi - 1]
        start = after(m)
        lo, hi = 0, len(steps[0])

        while hi - lo > 1:
            mid = (lo + hi) // 2
            s = start.copy()
            s.cut([unary_union(x[:mid]) for x in steps])
            lo, hi = (lo, mid) if n in loose(s, want, held) else (mid, hi)

        free[n] = (m, hi / len(steps[0]))

        for i in range(m, len(moves)):  # what the free part sees of the rest
            P, steps = ways[i]
            first = hi if i == m else 0
            length = beside(P, [x[first:] for x in steps], want[n], first)

            if length > tolerance:
                out.append(
                    Finding(
                        "loose",
                        n,
                        i,
                        tuple(P[min(first, len(P) - 1), :2]),
                        length,
                        None if moves[i].part == n else moves[i].part,
                    )
                )

    # what is there at the end
    top = max((t[3] / thickness for t in tabs), default=0.0)

    for n in names:
        worst = (0.0, None)

        for k, h in enumerate(heights):
            s = want[n][k]
            mine = [g for g in pieces(stack.rest[k]) if g.intersection(s).area > 1e-6]
            hangs = (
                [
                    x
                    for g in mine
                    for x in pieces(g.difference(s))
                    if x.difference(s.buffer(2 * tool.diameter)).area > 1e-6
                ]
                if h > top
                else []
            )

            if hangs:  # where it hangs on the rest, and how wide
                touch = max(
                    (c for x in hangs for c in pieces(x.intersection(s.buffer(tolerance)))),
                    key=lambda c: c.area,
                    default=hangs[0],
                )
                out.append(Finding("joined", n, -1, spot(touch), touch.area / tolerance))
                worst = (0.0, None)
                break

            if h > top:
                for g in mine:
                    for x in pieces(g.difference(s)):
                        far = max((Point(c).distance(s), c) for c in x.exterior.coords)

                        if far[0] > worst[0]:
                            worst = far

        if worst[0] > left:
            out.append(Finding("left", n, -1, tuple(worst[1][:2]), worst[0]))

    for n, x, y, high, wide in tabs:
        k = max((k for k, h in enumerate(heights) if h * thickness < high), default=0)
        w = bridge(stack.rest[k], want[n][k], (x, y), tool.diameter)

        if w < wide - tolerance:
            out.append(Finding("tab", n, -1, (x, y), w))

    for body, edge in stack.bodies():
        if edge or any(
            g.intersection(want[n][k]).area > 1e-6
            for k, g in body
            for n in names
            if g.intersects(want[n][k])
        ):
            continue

        k, g = max(body, key=lambda b: b[1].area)
        out.append(Finding("scrap", None, -1, spot(g), math.sqrt(g.area)))

    return Result(out, heights, stack.rest, free)


def loose(stack, want, held):
    """Names of the parts that hang on nothing."""
    out = set()

    for body, edge in stack.bodies():
        if edge:
            continue

        for n, s in want.items():
            if held is not None and s[0].area >= held:
                continue

            if any(
                g.intersects(s[k]) and g.intersection(s[k]).area > 0.5 * s[k].area for k, g in body
            ):
                out.add(n)

    return out


def beside(P, steps, section, first=0):
    """Length of the way on which the tool touches the part."""
    total = 0.0

    for i in range(len(steps[0])):
        if any(x[i].area > 0 and x[i].distance(s) < 1e-3 for x, s in zip(steps, section)):
            a, b = P[min(first + i, len(P) - 1)], P[min(first + i + 1, len(P) - 1)]
            total += float(np.linalg.norm(b - a))

    return total
