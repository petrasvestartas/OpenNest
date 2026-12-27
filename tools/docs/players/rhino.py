"""Results that Rhino itself calculated from the example files, written by dump.cs with the values of rhino_jobs.py."""

import json
import math
import os

import geo
import rhino_jobs
from shapely.geometry import Polygon
from shapely.ops import unary_union

DUMP = None  # folder with <name>_<combination>.json


class Result:
    """Values of one solved file. The numbers are those of the objects in the file."""

    def __init__(self, ex, name, key):
        self.d = json.load(open(os.path.join(DUMP, f"{name}_{key}.json"), encoding="utf-8"))
        self.ex = ex

    def node(self, n):
        return self.d[self.ex.nodes[n].guid]

    def tree(self, n, k=0, side="out"):
        return [b["items"] for b in self.node(n)[side][k]]

    def all(self, n, k=0, side="out"):
        return [i for b in self.tree(n, k, side) for i in b]


def kinds(ex):
    """How Grasshopper draws every wire: 0 one item, 1 list, 2 data tree. None without a result from Rhino."""

    if ex.name not in rhino_jobs.JOBS:
        return None

    file = os.path.join(DUMP, f"{ex.name}_{next(rhino_jobs.combos(ex.name))[0]}.json")
    d, out = json.load(open(file, encoding="utf-8")), []

    for a, k, _, _ in ex.wires:
        tree = d.get(ex.nodes[a].guid, {"out": []})["out"]
        tree = tree[k] if k < len(tree) else []
        out.append(2 if len(tree) > 1 else 1 if tree and len(tree[0]["items"]) > 1 else 0)

    return out


def xy(curve):
    """Curve of a dump to a ring without its closing point."""
    p = [(q[0], q[1]) for q in curve["c"]]

    return p[:-1] if curve.get("closed") and math.dist(p[0], p[-1]) < 1e-3 else p


def flat(o):
    """Outlines of a planar thing in the XY plane."""

    if "c" in o:
        return [xy(o)]

    return [xy({"c": r, "closed": True}) for f in o["faces"] for r in f["loops"]]


def is_line(o):
    """An open curve: never an outline or a hole."""
    return "c" in o and not o["closed"] and math.dist(o["c"][0], o["c"][-1]) > 1e-3


def pose(t):
    t = t["t"]
    assert abs(t[0] * t[5] - t[1] * t[4] - 1) < 1e-6 and abs(t[10] - 1) < 1e-6, (
        "not a turn in the plane"
    )

    return t[3], t[7], math.atan2(t[4], t[0])


def back(p, x, y, a):
    c, s = math.cos(a), math.sin(a)
    return [(c * (u - x) + s * (v - y), c * (v - y) - s * (u - x)) for u, v in p]


def same(a, b, tol):
    return len(a) == len(b) and all(
        len(r) == len(q) and all(math.dist(u, v) < tol for u, v in zip(r, q)) for r, q in zip(a, b)
    )


class Shapes:
    """Parts as they were drawn: a placed part turned back. Equal ones are stored once."""

    def __init__(self, ex, shift=(0, 0)):
        self.ex, self.shift, self.known = ex, shift, []

    def find(self, rings, marks=None):
        size = max(math.dist(p, rings[0][0]) for p in rings[0])

        for i, r, m in self.known:
            if (
                same(r, rings, 1e-4 * size)
                and (m or marks or None) == (marks or m or None)
                or (same(r, rings, 1e-4 * size) and same(m or [], marks or [], 1e-3 * size))
            ):
                return i

        dx, dy = self.shift
        i = self.ex.shape(
            [[(x + dx, y + dy) for x, y in r] for r in rings],
            [[(x + dx, y + dy) for x, y in r] for r in marks or []] or None,
        )
        self.known.append((i, rings, marks))

        return i

    def place(self, i, x, y, a):
        """The pose for the shape as it is stored, that is with the shift before and after the move."""
        dx, dy = self.shift
        c, s = math.cos(a), math.sin(a)

        return i, x + dx - (c * dx - s * dy), y + dy - (s * dx + c * dy), a


def nest(
    ex,
    name,
    node,
    knobs=(),
    run=None,
    sheets=None,
    uses=(),
    shift=(0, 0),
    gap=None,
    edge=None,
    msg=None,
    fixed=None,
    title=None,
    noun="parts",
    live=None,
    note=None,
    grow=None,
    stock=None,
    extend=None,
):
    """One solver of a file. gap, edge: distances to check, grow: Offset of Sheets, functions of the values. fixed: combination, if no
    value can be changed. The outputs Sheets and Borders are the outlines the solver sees: sheets without their margin, parts grown by
    their Offset. The real sheet is that one grown again, the real parts are in All Geometry."""
    from examples import control
    from examples import count

    jobs, solver, shapes, known = (
        rhino_jobs.JOBS[name][3],
        ex.nodes[node].name,
        Shapes(ex, shift),
        {},
    )
    controls = []

    for j, k in enumerate(knobs):
        if k is None:
            continue

        obj, port, values = jobs[j]
        label, default, more = (*k, {})[:3]
        to = (
            (obj, port)
            if port is not None
            else next(((w[2], w[3]) for w in ex.wires if w[0] == obj), None)
        )
        controls.append(
            (
                j,
                control(
                    f"{ex.name}{node}-{j}",
                    label,
                    values,
                    default,
                    node=obj if port is None else None,
                    inp=to,
                    **more,
                ),
            )
        )

    def fn(v):
        key = fixed or "-".join(str(c["v"].index(v[c["id"]])) for _, c in controls) or "x"
        r = Result(ex, name, key)
        borders, moves, ids = r.tree(node, 1), r.all(node, 3), r.all(node, 4)
        assert len(borders) == len(moves) == len(ids), (ex.name, len(borders), len(moves), len(ids))
        values = {c["l"]: v[c["id"]] for _, c in controls}

        if solver != "OpenNest1":
            # Borders has the branches {part;copy}, the others {part}: first object of all copies,
            # second object of all copies ...
            part, whole, extra = {}, [], []

            for q in r.node(node)["out"][1]:
                part.setdefault(q["path"].rsplit(";", 1)[0], []).append(q["items"])

            for copies, objects, attributes in zip(
                part.values(), r.tree(node, 2), r.tree(node, 6) or [[]] * len(part), strict=True
            ):
                n = len(copies)

                for c, border in enumerate(copies):
                    mine = sorted(
                        objects[c::n], key=is_line
                    )  # marks may stand between the outline and its holes
                    whole.append(mine[: len(border)])
                    extra.append(mine[len(border) :] + attributes[c::n])

            borders = whole
        else:
            extra = [[]] * len(borders)

            if len(borders) != len(moves):
                raise ValueError(f"{ex.name}: {len(borders)} parts, {len(moves)} moves")

        areas = geo.nested(
            [xy(c) for c in r.all(node, 0) or r.all(stock, 1)]
        )  # no part, no sheet: then the one of the Sheets component

        if grow and grow(values):
            areas = [
                geo.rings(geo.shape(a).buffer(grow(values), join_style="mitre", mitre_limit=20))
                for a in areas
            ]

        parts, places, plain = [], [], []

        for curves, t, sheet, more in zip(borders, moves, ids, extra):
            x, y, a = pose(t)
            rings = sorted((xy(c) for c in curves), key=lambda q: -Polygon(q).area)
            drawn = [back(q, x, y, a) for q in rings]
            lines = [back(q, x, y, a) for o in more for q in outlines(o, rings[0])]
            i = shapes.find(drawn, lines)
            places.append((*shapes.place(i, x, y, a), int(sheet)))
            parts.append(rings)
            plain.append((len(parts) - 1, 0, 0, 0, int(sheet)))

        if areas:
            geo.check(
                parts,
                areas,
                plain,
                gap(values) if gap else 0,
                edge(values) if edge else 0,
                f"{ex.name} {values}",
            )

        out = []

        for a in areas:
            i = next(
                (
                    i
                    for i, q in known.items()
                    if same(q, [[(x - a[0][0][0], y - a[0][0][1]) for x, y in g] for g in a], 1e-3)
                ),
                None,
            )

            if i is None:
                i = ex.shape(a)
                known[i] = [[(x - a[0][0][0], y - a[0][0][1]) for x, y in g] for g in a]
                first[i] = a[0][0]

            out.append(
                (i, a[0][0][0] - first[i][0] + shift[0], a[0][0][1] - first[i][1] + shift[1])
            )

        n = len({p[4] for p in places if p[4] >= 0})
        layout = {
            "sh": out,
            "p": places,
            "info": count(places, noun=noun) + (note(r, places, values) if note else ""),
            "msg": {node: msg(r, n)} if msg else {},
            "panels": {
                w[2]: "\n".join(map(str, ids))
                for w in ex.wires
                if w[0] == node and w[1] == 4 and ex.nodes[w[2]].kind == "panel"
            },
        }

        return extend(r, places, layout) if extend else layout

    first = {}
    ex.solve(node, [c for _, c in controls], fn, run=run, sheets=sheets, uses=uses, name=title)

    if live:
        ex.solves[-1]["live"] = live(ex)


def iterations(r, node):
    k = r.ex.nodes[node].port("Iterations")
    return r.all(node, k, "in")[0]


def outlines(o, border):
    """Lines that show an attribute on a part: points become small crosses."""

    if not isinstance(o, dict):
        return []

    if "p" in o:
        s = max(math.dist(q, border[0]) for q in border) * 0.02
        x, y = o["p"][:2]

        return [[(x - s, y), (x + s, y)], [(x, y - s), (x, y + s)]]

    if "c" in o:
        return [[(p[0], p[1]) for p in o["c"]]]

    return [[(p[0], p[1]) for p in r] for f in o.get("faces", []) for r in f["loops"]]


# ---- flat pictures of things in space ------------------------------------------------------------
class Scene:
    """Draws solids from far away, without perspective. eye points from the thing to the viewer."""

    def __init__(self, eye=(-1, -1.6, 1.1), scale=1.0, at=(0, 0)):
        n = math.hypot(*eye)
        self.eye = e = [v / n for v in eye]
        m = math.hypot(e[0], e[1])
        self.right = [-e[1] / m, e[0] / m, 0]
        self.up = [
            e[1] * self.right[2] - e[2] * self.right[1],
            e[2] * self.right[0] - e[0] * self.right[2],
            e[0] * self.right[1] - e[1] * self.right[0],
        ]
        self.scale, self.at = scale, at

    def __call__(self, p):
        return tuple(
            round(self.at[k] + self.scale * sum(a * b for a, b in zip(axis, p)), 6)
            for k, axis in enumerate((self.right, self.up))
        )

    def tone(self, n):
        """Three greys: top, right and left faces of a solid."""
        side = sum(a * b for a, b in zip(n, self.right))

        return "fill3" if n[2] > 0.6 else "fill2" if side > 0 else "fill"

    def faces(self, o, both=False):
        """[(tone, rings)] of the faces that look at the viewer."""
        out = []

        if "mesh" in o:
            v, sides = o["mesh"]["v"], {}

            for f in o["mesh"]["f"]:
                a, b, c = (v[i] for i in f[:3])
                n = cross(sub(b, a), sub(c, a))
                m = math.hypot(*n) or 1
                n = [q / m for q in n]
                sides.setdefault((*(round(q, 2) + 0.0 for q in n), round(dot(n, a), 1)), []).append(
                    [v[i] for i in f]
                )

            # Round things: many small sides become one shape without lines.
            size = {k: sum(area3(q) for q in p) for k, p in sides.items()}
            small = [k for k in sides if size[k] < 0.06 * sum(size.values())]

            if len(small) > 8:
                whole = unary_union(
                    [
                        Polygon([self(p) for p in q]).buffer(1e-3)
                        for k in small
                        for q in sides.pop(k)
                    ]
                )
                out += [(-1e9, "fill", geo.rings(g)) for g in getattr(whole, "geoms", [whole])]

            for key, polys in sides.items():
                if dot(key[:3], self.eye) > 1e-3 or both:
                    whole = unary_union([Polygon([self(p) for p in q]).buffer(1e-4) for q in polys])

                    for g in getattr(whole, "geoms", [whole]):
                        out.append(
                            (
                                max(dot(self.eye, p) for q in polys for p in q),
                                self.tone(key[:3]),
                                geo.rings(g),
                            )
                        )

            return [q[1:] for q in sorted(out, key=lambda q: q[0])]

        for f in o["faces"]:
            if f["flat"]:
                n = f["n"] if dot(f["n"], self.eye) > 0 else [-q for q in f["n"]]

                if (not o["solid"] or both or dot(f["n"], self.eye) > 1e-3) and abs(
                    dot(n, self.eye)
                ) > 1e-3:
                    out.append(
                        (
                            sum(dot(self.eye, p) for p in f["loops"][0]) / len(f["loops"][0]),
                            self.tone(n),
                            sorted(
                                ([self(p) for p in r[:-1]] for r in f["loops"]),
                                key=lambda r: -Polygon(r).area,
                            ),
                        )
                    )
            else:
                for m in f["mesh"]:
                    out += [(0, *q) for q in self.faces(m, both=True)]

        return [q[1:] for q in sorted(out, key=lambda q: q[0])]

    def solids(self, things, both=False):
        """Draw list, the hidden things first. Two things are compared where their boxes lie beside each other."""
        boxes = [box(o) for o in things]
        before = {i: set() for i in range(len(things))}

        for i, a in enumerate(boxes):
            for j, b in enumerate(boxes):
                if (
                    i != j
                    and any(
                        (a[1][k] <= b[0][k] + 1e-3 and self.eye[k] > 0)
                        or (a[0][k] >= b[1][k] - 1e-3 and self.eye[k] < 0)
                        for k in range(3)
                    )
                    and not any(
                        (b[1][k] <= a[0][k] + 1e-3 and self.eye[k] > 0)
                        or (b[0][k] >= a[1][k] - 1e-3 and self.eye[k] < 0)
                        for k in range(3)
                    )
                ):
                    before[j].add(i)

        out, done = [], set()

        def draw(i):
            if i in done:
                return

            done.add(i)

            for j in sorted(before[i]):
                draw(j)

            out.extend({"c": c, "r": r, "z": True} for c, r in self.faces(things[i], both))

        for i in sorted(
            before, key=lambda i: dot(self.eye, [(p + q) / 2 for p, q in zip(*boxes[i])])
        ):
            draw(i)

        return out

    def lines(self, o, c="thin"):
        curves = o["edges"] if "edges" in o else [o["c"]]
        return {"c": c, "r": [[self(p) for p in e] for e in curves]}


def area3(p):
    n = [0, 0, 0]

    for a, b in zip(p[1:], p[2:]):
        n = [u + v for u, v in zip(n, cross(sub(a, p[0]), sub(b, p[0])))]

    return math.hypot(*n) / 2


def dot(a, b):
    return sum(x * y for x, y in zip(a, b))


def sub(a, b):
    return [x - y for x, y in zip(a, b)]


def cross(a, b):
    return [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]


def box(o):
    p = (
        o["mesh"]["v"]
        if "mesh" in o
        else o["c"]
        if "c" in o
        else [q for e in o["edges"] for q in e]
    )
    return [min(q[k] for q in p) for k in range(3)], [max(q[k] for q in p) for k in range(3)]
