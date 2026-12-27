"""Plane geometry for the players: Rhino curves and surfaces to rings, parts with holes, solver runs, checks."""

import math

import rhino3dm
from compas.geometry import Polyline
from compas_nest import nest_geo
from compas_nest import nest_sheets
from shapely import affinity
from shapely.geometry import Polygon
from shapely.strtree import STRtree


def ring(curve):
    """Closed curve to a list of (x, y) without the closing point."""
    pts = [(p.X, p.Y) for p in points(curve)]

    return pts[:-1] if len(pts) > 2 and math.dist(pts[0], pts[-1]) < 1e-6 else pts


def points(curve):
    if isinstance(curve, rhino3dm.PolylineCurve):
        return [curve.Point(i) for i in range(curve.PointCount)]

    if isinstance(curve, rhino3dm.LineCurve):
        return [curve.PointAtStart, curve.PointAtEnd]

    if isinstance(curve, rhino3dm.PolyCurve):
        out = []

        for k in range(curve.SegmentCount):
            out += points(curve.SegmentCurve(k))[1 if k else 0 :]

        return out

    n = curve.ToNurbsCurve()

    if n.Degree == 1:
        return [n.PointAt(n.GrevilleParameter(i)) for i in range(len(n.Points))]

    d, count = n.Domain, max(48, 12 * len(n.Points))

    return [n.PointAt(d.T0 + (d.T1 - d.T0) * i / count) for i in range(count + 1)]


def loops(brep):
    """Boundary loops of a planar surface, joined from its edges; the largest first."""
    left = [[(p.X, p.Y) for p in points(e)] for e in brep.Edges]
    out = []

    while left:
        chain = left.pop(0)
        grown = True

        while grown and math.dist(chain[0], chain[-1]) > 1e-3:
            grown = False

            for k, c in enumerate(left):
                q = (
                    c
                    if math.dist(chain[-1], c[0]) < 1e-3
                    else c[::-1]
                    if math.dist(chain[-1], c[-1]) < 1e-3
                    else None
                )

                if q:
                    chain += q[1:]
                    left.pop(k)
                    grown = True
                    break

        out.append(chain[:-1])

    return sorted(out, key=lambda r: -Polygon(r).area)


def nested(rings):
    """Flat list of rings to parts [outline, hole, ...]: a ring inside another one is its hole. Order of the outlines is kept."""
    polys = [Polygon(r) for r in rings]
    owner = [
        min(
            (
                j
                for j, q in enumerate(polys)
                if j != i and q.area > p.area and q.buffer(1e-6).contains(p.representative_point())
            ),
            key=lambda j: polys[j].area,
            default=None,
        )
        for i, p in enumerate(polys)
    ]

    return [
        [r] + [rings[j] for j, o in enumerate(owner) if o == i]
        for i, r in enumerate(rings)
        if owner[i] is None
    ]


def line(r):
    return Polyline([[x, y, 0] for x, y in [*r, r[0]]])


def solve(solver, parts, sheets, copies=1, rotations=0):
    """parts, sheets: lists of [outline, hole, ...] where they were drawn. Returns placements (part, x, y, angle, sheet) in
    these coordinates, one per copy; sheet -1 = not placed, the part stays where it is."""
    geo, sh = nest_geo(), nest_sheets()

    def per(v, i):
        return v[i % len(v)] if isinstance(v, (list, tuple)) else v

    for i, p in enumerate(parts):
        geo.add_part(
            line(p[0]),
            holes=[line(h) for h in p[1:]],
            copies=per(copies, i),
            rotations=per(rotations, i) or 0,
        )

    for s in sheets:
        sh.add_sheet(line(s[0]), holes=[line(h) for h in s[1:]])

    solver.verbose = False
    r = solver.solve(geo, sh)
    out = []

    for p in r.placements:
        k = p["sheet_id"]
        ox, oy = r.sheet_origins[k] if k >= 0 else (0, 0)
        out.append(
            (p["part_index"], ox + p["tx"], oy + p["ty"], p["angle"], k)
            if k >= 0
            else (p["part_index"], 0, 0, 0, -1)
        )

    return out


def shape(rings):
    return Polygon(rings[0], rings[1:]).buffer(0)


def placed(part, p):
    return affinity.translate(
        affinity.rotate(part, p[3], origin=(0, 0), use_radians=True), p[1], p[2]
    )


def check(parts, sheets, places, gap=0.0, edge=0.0, name="", eps=2e-4):
    """No overlap, inside the sheets, distances kept (tolerance: eps of the largest part). Raises if not."""
    polys, areas = [shape(p) for p in parts], [shape(s) for s in sheets]
    size = max(math.dist(p.bounds[:2], p.bounds[2:]) for p in polys)
    tol = eps * size
    on = [(p, placed(polys[p[0]], p)) for p in places if p[4] >= 0]

    for p, q in on:
        assert areas[p[4]].buffer(tol, join_style="mitre").covers(q) and (
            not edge or areas[p[4]].boundary.distance(q) >= edge - 2 * tol
        ), f"{name}: part {p[0]} leaves sheet {p[4]}"

    tree = STRtree([q for _, q in on])

    for i, (p, q) in enumerate(on):
        for j in tree.query(q.buffer(gap + tol)):
            if j <= i or on[j][0][4] != p[4]:
                continue

            other = on[j][1]

            if gap:
                assert q.distance(other) >= gap - 2 * tol, (
                    f"{name}: {p[0]} and {on[j][0][0]} are {q.distance(other):.3f} apart, not {gap}"
                )
            else:
                a = q.intersection(other).area
                assert a <= tol * size / 4, f"{name}: {p[0]} and {on[j][0][0]} overlap by {a:.3f}"


def rings(polygon):
    """Outline and holes of a shapely polygon as open lists of points."""
    return [[tuple(p) for p in r.coords][:-1] for r in (polygon.exterior, *polygon.interiors)]
