"""A simple way of a leaning tool around a plate, and the room it needs on the sheet. A prototype: numpy and shapely, not used by OpenNest.

    ways, share = leaning(part, thickness, diameter)
    outline = room(footprint(part), swept(ways, thickness, diameter / 2), diameter)

Nest `outline` with a spacing and a margin of the tool diameter: then no way of a tool reaches a neighbour or the edge of the sheet.
The solvers see nothing but an outline that is a little larger where the tool leans outwards.
"""

import math

import numpy as np
import shapely
from cut_sim import Move
from cut_sim import pieces
from cut_sim import sweep
from cut_sim import tool_section
from shapely.geometry import LineString
from shapely.geometry import MultiPoint
from shapely.geometry import Point
from shapely.geometry import Polygon
from shapely.ops import unary_union


def leaning(part, thickness, d):
    """A simple way of a leaning tool that cuts with its side. In every corner the axis is parallel to the corner line, along an edge it turns
    from one corner line to the next, and at convex corners the tool rolls around the line. Slots first. Where the tool would cut into the part
    the move is shorter or left out. Returns the moves, and the share of every edge that is cut."""
    levels, r = np.linspace(0, 1, 9), d / 2
    shape = [part.section(f).buffer(-0.02) for f in levels]

    for g in shape:
        shapely.prepare(g)

    def stand(middle, normal, line):
        """The tool beside a point at half the thickness, along `line`, its axis r away along `normal`: its end and its axis."""
        a = line / np.linalg.norm(line)
        c = np.array([*middle, thickness / 2]) + r * normal
        z = -r * math.hypot(a[0], a[1]) - 0.1  # the whole flat end is below the sheet

        return c + a * (z - c[2]) / a[2], a

    def bad(p, a):
        return any(
            shapely.intersects(g, Polygon(tool_section(p, a, f * thickness, r)))
            for f, g in zip(levels, shape)
        )

    moves, share = [], []

    for k in range(len(part.low))[::-1]:
        b, t = part.low[k], part.high[k]
        way = 1 if Polygon(b).exterior.is_ccw == (k == 0) else -1
        edges = []

        for i in range(len(b)):
            j = (i + 1) % len(b)
            u = max(b[j] - b[i], t[j] - t[i], key=lambda v: float(v @ v))

            if u @ u < 1e-4:
                continue

            n = np.array([u[1], -u[0]]) / math.hypot(*u) * way
            normal = np.array([*n, -float((t[i] - b[i]) @ n) / thickness])
            edges.append(
                (
                    (b[i] + t[i]) / 2,
                    (b[j] + t[j]) / 2,
                    normal / np.linalg.norm(normal),
                    np.array([*(t[i] - b[i]), thickness]),
                    np.array([*(t[j] - b[j]), thickness]),
                )
            )

        for (A, B, n, g, h), (_, _, n2, _, _) in zip(edges, edges[1:] + edges[:1]):

            def at(q):
                return stand((1 - q) * A + q * B, n, (1 - q) * g + q * h)

            free = [q for q in np.linspace(0, 1, 17) if not bad(*at(q))]
            ends = []

            for good, no in (
                ((free[0], max(0, free[0] - 1 / 16)), (free[-1], min(1, free[-1] + 1 / 16)))
                if free
                else ()
            ):
                for _ in range(12 if good != no else 0):
                    m = (good + no) / 2
                    good, no = (good, m) if bad(*at(m)) else (m, no)

                ends.append(good)

            share.append(ends[1] - ends[0] if free else 0)

            if free:
                turn = math.acos(min(1, float(at(ends[0])[1] @ at(ends[1])[1])))
                poses = [at(q) for q in np.linspace(*ends, math.ceil(turn / 0.02) + 2)]
                moves.append(Move([p for p, _ in poses], part.name, [a for _, a in poses]))

            a = h / np.linalg.norm(h)
            turn = math.atan2(float(np.cross(n, n2) @ a), float(n @ n2)) * way

            if turn > 1e-3:
                poses = []

                for q in np.linspace(0, way * turn, max(2, math.ceil(turn / 0.1) + 1)):
                    poses.append(stand(B, n * math.cos(q) + np.cross(a, n) * math.sin(q), h))

                if not any(bad(*x) for x in poses):
                    moves.append(Move([p for p, _ in poses], part.name, a))

    return moves, share


def fill(area):
    """Without the holes."""
    return unary_union([Polygon(x.exterior) for x in pieces(area)])


def footprint(part):
    """The outline of a plate from above: both sides and the walls between them."""
    a, b = part.low[0], part.high[0]
    walls = [MultiPoint([a[i], a[i - 1], b[i], b[i - 1]]).convex_hull for i in range(len(a))]
    sides = [Polygon(a).buffer(0), Polygon(b).buffer(0)]

    return fill(
        unary_union(sides + [x for x in walls if x.geom_type == "Polygon"]).buffer(
            1e-3, join_style=2
        )
    )


def swept(ways, thickness, radius, heights=17):
    """What the tool covers between the two sides of the sheet, from above."""
    out, levels = [], np.linspace(0, thickness, heights)

    for m in ways:
        P, A = m.poses(math.radians(0.5))
        s = [sweep(P, A, z, radius) for z in levels]

        for low, high in zip(
            s, s[1:]
        ):  # from one height to the next the section slides: the hull of both
            for x, y in zip(low, high):
                q = [shapely.get_coordinates(g) for g in (x, y) if not g.is_empty]

                if q:
                    out.append(MultiPoint(np.vstack(q)).convex_hull)

    return unary_union(out)


def beyond(way, outline, d):
    """How far the way reaches out of what lies within d of the outline."""
    rest = pieces(way.difference(outline.buffer(d, quad_segs=64)))

    return max(
        (outline.distance(Point(p)) - d for g in rest for p in g.exterior.coords), default=0.0
    )


def room(part, way, d, tolerance=0.02):
    """The outline that holds the part, and the way of its tool within d: a neighbour whose own outline stays d away is never touched.

    Every point of the way that is L > d away from the part pulls the outline L - d towards it. Elsewhere the outline stays the part.
    Holes are filled: no other part can lie in them.
    """
    tol, edge = d / 100, part.exterior
    pulls = []

    for g in pieces(way.difference(part.buffer(d + tolerance, quad_segs=32))):
        far = shapely.get_coordinates(shapely.segmentize(g.exterior, d / 8))
        near = shapely.get_coordinates(
            shapely.line_interpolate_point(
                edge, shapely.line_locate_point(edge, shapely.points(far))
            )
        )
        away = far - near
        long = np.hypot(*away.T)
        away /= long[:, None]
        tip = near + away * np.maximum(long - d + tol, tol)[:, None]
        near = near - away * tol

        for k in range(len(far) - 1):
            if math.dist(near[k], near[k + 1]) <= 3 * d / 8 + math.dist(far[k], far[k + 1]):
                pulls.append(MultiPoint([near[k], near[k + 1], tip[k], tip[k + 1]]).convex_hull)
            else:  # the two points belong to different edges of the part
                pulls += [
                    LineString([near[m], tip[m]]).buffer(tol, quad_segs=1) for m in (k, k + 1)
                ]

    if not pulls:
        return part

    more = unary_union([x for x in pulls if x.geom_type == "Polygon"]).difference(part.buffer(-tol))
    more = [x.simplify(tol).buffer(tol, join_style=2) for x in pieces(more)]
    outline = max(
        pieces(fill(unary_union([part] + more).buffer(1e-3, join_style=2))), key=lambda g: g.area
    )
    miss = beyond(way, outline, d)

    return outline if miss <= tolerance else outline.buffer(miss, join_style=2)
