"""Examples whose results come from Rhino (rhino.py): steps, sentences and values the reader can change."""
import os

import examples
import geo
import numpy as np
import pack3d
import rhino3dm
from examples import control, example, moved
from gen_players import DOCS, Example
from shapely.geometry import box as area_of
from rhino import Result, Scene, box, flat, nest, outlines, xy


def first(ex, name, key="x"):
    return Result(ex, name, key)


def given(ex, r, node, role="line", shift=(0, 0)):
    """Shows the curves or flat surfaces of a component where they were drawn."""
    rings = [[(x + shift[0], y + shift[1]) for x, y in q] for o in r.all(node) for q in flat(o)]
    return ex.show(node, geo.nested(rings), role)


def seen(ex, node, items):
    """Shows a picture of things in space as soon as the component is there."""
    for d in items:
        ex.inputs.append({"n": node, "s": [ex.shape(d["r"])], "role": d["c"]})


def picture(ex, node, fn, controls=(), uses=(), name=None):
    """A component without a solver: fn(values) -> draw list, or a layout."""
    def layout(v):
        d = fn(v)
        return d if isinstance(d, dict) else {"draw": d}
    ex.solve(node, list(controls), layout, uses=uses, name=name)


def choose(ex, name, j, label, default, **more):
    """A value from rhino_jobs.py."""
    import rhino_jobs
    obj, port, values = rhino_jobs.JOBS[name][3][j]
    to = (obj, port) if port is not None else next((w[2], w[3]) for w in ex.wires if w[0] == obj)
    return control(f"v{j}", label, values, default, node=obj if port is None else None, inp=to, **more)


def key(controls, v):
    return "-".join(str(c["v"].index(v[c["id"]])) for c in controls) or "x"


def closed(rings, c="fill"):
    return {"c": c, "r": rings, "z": True}


def model(path):
    """Objects of a Rhino file: (id, geometry, attributes)."""
    return [(str(o.Id), o.Geometry, o.Attributes) for o in rhino3dm.File3dm.Read(os.path.join(DOCS, "components", "files", path)).Objects]


# ---- parts and sheets ----------------------------------------------------------------------------------------------
@example
def geometry():
    ex = Example("geometry", "geometry/small_geometry.ghx", "Geometry: parts and copies", whole="geometry/geometry.ghx")
    given(ex, first(ex, "geometry", "2-0"), 3)
    nest(ex, "geometry", 2, [("Copies", 6), ("Offset", 0, {"help": "The gap between two parts is twice this value."})], run=5, sheets=0, uses=(3,), gap=lambda v: 2 * v["Offset"], edge=lambda v: v["Offset"])
    ex.step([3, 1], "**Geometry** turns outlines into parts. An outline inside another one is a hole.")
    ex.step([4], "**Copies**: how many of each.", main=1)
    ex.step([0], "**Sheets**, here with a stored outline.")
    ex.step([2], "**OpenNest2** nests them.")
    ex.step([5], "Set **Run** to True.", run=[0], main=2)
    return ex


@example
def long_part():
    ex = Example("long_part", "geometry/long_part.ghx", "A part longer than the sheet")
    ex.skip = {15, 16, 17}
    r = first(ex, "long_part", "1")
    given(ex, r, 0)
    given(ex, r, 3)
    ex.extra["apart"] = [0, 4, 6]
    nest(ex, "long_part", 5, run=6, sheets=2, uses=(3,), fixed="1", title="Free")
    nest(ex, "long_part", 9, [("Rotations", 4, {"help": "12 allows steps of 30 degrees."})], run=10, uses=(3,), shift=(1500, 0), title="With a limit", stock=2)
    nest(ex, "long_part", 11, run=14, uses=(13,), fixed="1", shift=(3000, 0), title="OpenNest1")
    given(ex, r, 12, shift=(3000, 0))
    given(ex, r, 13, shift=(3000, 0))
    ex.step([0, 1, 2], "A sheet of 1200 x 800.")
    ex.step([3, 4], "A part of 1250 x 100. **Rotations** stays empty.")
    ex.step([5], "**OpenNest2** may turn it freely.")
    ex.step([6], "Set **Run** to True: it fits at 28 degrees.", run=[0], main=5)
    ex.step([7, 8, 9], "**Rotations** 4: only quarter turns.", main=8)
    ex.step([10], "Now it fits nowhere and stays outside.", run=[1], main=9)
    ex.step([12, 13, 11, 14], "OpenNest1 has no limit per part.", run=[2], main=11)
    return ex


@example
def geometry_surface():
    ex = Example("geometry_surface", "geometry_srf/geometry_surface.ghx", "Geometry from planar surfaces")
    r = first(ex, "geometry_surface", "1")
    given(ex, r, 3, "solid")
    given(ex, r, 4)
    nest(ex, "geometry_surface", 10, [("Simplify", 100)], run=7, sheets=6, uses=(3,), msg=short)
    ex.step([3, 5], "Planar surfaces, one per part.")
    ex.step([11, 9], "**Geometry (Surfaces)** reads outlines and holes from them.")
    ex.step([4, 6], "**Sheets** from one curve.")
    ex.step([10, 8], "**OpenNestCollision** nests them.")
    ex.step([7], "Set **Run** to True.", run=[0], main=10)
    return ex


def short(r, n):
    return f"{n} sheet(s)"


@example
def rotation_per_part():
    ex = Example("rotation_per_part", "geometry_srf/rotation_per_part.ghx", "Three groups with their own rotation limit")
    ex.skip = {23}
    r = first(ex, "rotation_per_part", "0-1-1")
    for n in (1, 6, 11, 15):
        given(ex, r, n)

    def check(r, places, v):
        parts = [0] * 8 + [1] * 17 + [2] * 12
        assert len(places) == len(parts)
        for g, limit in ((0, v["Rotations, group 1"]), (1, v["Rotations, group 2"])):
            step = 6.283185307179586 / limit
            assert all(min(p[3] % step, step - p[3] % step) < 1e-4 for p, k in zip(places, parts) if k == g), v
        return ""
    nest(ex, "rotation_per_part", 17, [("Rotations, group 1", 1, {"help": "1 = as drawn, 2 = half turns"}), ("Rotations, group 2", 4, {"help": "4 = quarter turns"}), ("Offset", 8)], run=18, sheets=16, uses=(1, 6, 11),
         gap=lambda v: 2 * v["Offset"], grow=lambda v: 10, edge=lambda v: 10 + v["Offset"], note=check)
    ex.step([1, 2, 3], "Group 1: plates that must stay as drawn.")
    ex.step([4, 5], "8 **Copies**, **Rotations** 1: never turned.", main=3)
    ex.step([6, 7, 8, 9, 10], "Group 2: corner pieces, **Rotations** 4: quarter turns.", main=8)
    ex.step([11, 12, 13], "Group 3: strips, no limit.")
    ex.step([0], "One **Offset** for all.", main=13)
    ex.step([14], "**Merge** nests the three groups together.")
    ex.step([15, 16], "**Sheets**: 2500 x 1250.")
    ex.step([17], "The limit of a group wins over **Rotations** of the solver.")
    ex.step([18], "Set **Run** to True.", run=[0], main=17)
    ex.step([], "Change **Rotations** of a group and watch its parts.", main=3)
    return ex


@example
def sheets():
    ex = Example("sheets", "sheets/small_sheets.ghx", "Sheets of any shape, with holes", whole="sheets/sheets.ghx")
    given(ex, first(ex, "sheets", "1"), 3)
    nest(ex, "sheets", 2, [("Offset of Sheets", 10, {"help": "Distance to the edge and to the holes."})], run=5, sheets=0, grow=lambda v: v["Offset of Sheets"], gap=lambda v: 10, edge=lambda v: 5 + v["Offset of Sheets"])
    ex.step([3, 0], "**Sheets** takes any outline. A curve inside another one is a hole.")
    ex.step([4], "**Copies** is the total: 3 sheets.", main=0)
    ex.step([1, 2], "80 square parts.", main=1)
    ex.step([5], "Set **Run** to True. Holes stay empty.", run=[0], main=2)
    return ex


@example
def sheets_surfaces():
    ex = Example("sheets_surfaces", "sheets_surfaces/sheet_surface.ghx", "Sheets from surfaces")
    r = first(ex, "sheets_surfaces", "1")
    for n in (4, 5, 6, 7, 8):
        given(ex, r, n)
    given(ex, r, 11)
    ex.skip = {1, 2, 10}   # not connected to anything
    nest(ex, "sheets_surfaces", 23, [("Iterations", 100)], run=21, sheets=13, uses=(4, 5, 6, 7, 8), msg=short)
    ex.step([11, 12, 19, 20], "The sheets become surfaces and are laid flat.", main=20)
    ex.step([18, 13], "**Sheets (Surfaces)** keeps their shape and holes.")
    ex.step([4, 5, 6, 7, 8, 3, 9], "Five parts with holes.", main=9)
    ex.step([17, 22], "**Copies**: one number per part.")
    ex.step([23, 16], "**OpenNestCollision** takes both.", main=23)
    ex.step([21], "Set **Run** to True.", run=[0], main=23)
    return ex


@example
def merge():
    ex = Example("merge", "merge/merge.ghx", "Merge two groups of parts")
    r = first(ex, "merge", "1-0")
    given(ex, r, 10)
    for n, g in ((3, 17), (8, 18)):
        ex.inputs.append({"n": n, "s": [ex.shape([q]) for o in r.all(g, 4) for q in outlines(o, [(0, 0)])], "role": "line"})
    nest(ex, "merge", 16, [("Copies of group a", 2), ("Copies of group b", 1)], run=19, sheets=15, uses=(3, 8))
    ex.step([3, 0, 1, 2, 17], "Group a: layer a, 2 **Copies**.")
    ex.step([8, 5, 6, 7, 18], "Group b: layer b, 1 copy.")
    ex.step([11], "**Merge** joins them.")
    ex.step([10, 15], "One sheet outline.")
    ex.step([16], "One solver for both groups.")
    ex.step([19], "Set **Run** to True.", run=[0], main=16)
    ex.step([12], "The placed parts.", main=16)
    return ex


@example
def order_of_parts():
    ex = Example("order_of_parts", "opennest2/order_of_parts.ghx", "Twelve parts in their order")
    given(ex, first(ex, "order_of_parts", "1"), 2)
    nest(ex, "order_of_parts", 0, [("Input Order", True, {"names": ["Off", "On"]})], run=3, uses=(2,), msg=fitness(), gap=lambda v: 1, edge=lambda v: 1)
    ex.step([1, 2, 0], "Twelve parts, number 1 first.")
    ex.step([4], "**Input Order**: True places them one after another.", main=0)
    ex.step([3], "Set **Run** to True.", run=[0], main=0)
    return ex


# ---- solvers -------------------------------------------------------------------------------------------------------
@example
def cut_lines():
    ex = Example("cut_lines", "cut_lines/small_cut_lines.ghx", "Cut Lines after a solver", whole="cut_lines/cut_lines.ghx")
    ex.show(1, geo.nested([xy(c) for c in first(ex, "cut_lines", "2").all(1, 0, "in")]))

    def lines(r, places, layout):
        parts, sheets = [rings for rings, _, _ in ex.shapes], [moved(ex.shapes[i][0], x, y) for i, x, y in layout["sh"]]
        more, saved = examples.laser(places, parts, sheets, examples.LIBS)
        text = r.all(4, 2)[0]
        assert f"({saved:.1f} %)" in text, (saved, text)
        return layout | more | {"info": f"{saved:.1f} % less to cut", "msg": layout["msg"] | {4: r.node(4)["msg"]}, "panels": {5: text}}
    nest(ex, "cut_lines", 2, [("Copies", 6, {"help": "How many of each part."})], run=3, sheets=0, uses=(1,), extend=lines)
    ex.step([0, 1, 2], "**Offset** of Geometry is 0: the parts touch.")
    ex.step([4], "**Cut Lines** takes **Borders** and **Sheets**. Lines on the sheet edge need no cut.")
    ex.step([5], "**Saved** shows how much shorter the cut is.", main=4)
    ex.step([3], "Set **Run** to True, then start the laser.", run=[0], main=2)
    return ex


@example
def label():
    ex = Example("label", "label/small_label.ghx", "A name on every part", whole="label/label.ghx")
    ex.show(1, geo.nested([xy(c) for c in first(ex, "label", "0").all(1, 0, "in")]))

    def names(r, places, layout):
        lines = [[(p[0], p[1]) for p in c["c"]] for c in r.all(5)]
        return layout | {"draw": [{"r": lines, "c": "pen"}], "msg": layout["msg"] | {5: r.node(5)["msg"]}}
    nest(ex, "label", 2, [("Size", 0, {"names": ["Automatic", "30", "80"], "help": "Text height. A part with little room gets a smaller text."})], run=3, sheets=0, uses=(1,), gap=lambda v: 10, edge=lambda v: 5, extend=names)
    ex.step([0, 1, 2], "A solver, here with nine parts, two of each.")
    ex.step([5], "**Label** takes the same **Geometry** and the **Transforms** of the solver.")
    ex.step([4], "**Names**: one per part. Without names, the parts get numbers.", main=5)
    ex.step([3], "Set **Run** to True.", run=[0], main=2)
    return ex


@example
def nest_report():
    ex = Example("nest_report", "nest_report/small_nest_report.ghx", "The report beside the result", whole="nest_report/nest_report.ghx")
    ex.show(1, geo.nested([xy(c) for c in first(ex, "nest_report", "0").all(1, 0, "in")]))

    def report(r, places, layout):
        free = [[(p[0], p[1]) for p in c["c"]] for c in r.all(4, 3)]
        return layout | {"draw": [{"r": free, "c": "accent"}], "msg": layout["msg"] | {4: r.node(4)["msg"]}, "panels": {5: r.all(4)[0]}}
    nest(ex, "nest_report", 2, [("Copies", 4, {"help": "How many of each part."})], run=3, sheets=0, uses=(1,), gap=lambda v: 10, edge=lambda v: 5, extend=report)
    ex.step([0, 1, 2], "A solver with five parts.")
    ex.step([4], "**Nest Report** takes **Geometry**, and **Transforms** and **Sheets** of the solver.")
    ex.step([5], "A panel shows the **Report**. Pink: the largest **Free** rectangle of every sheet.", main=4)
    ex.step([3], "Set **Run** to True.", run=[0], main=2)
    return ex


@example
def nest_options():
    ex = Example("nest_options", "nest_options/nest_options.ghx", "NestOptions for OpenNest2")
    r = first(ex, "nest_options")
    for n in (2, 3, 4, 5, 7, 8):
        given(ex, r, n)
    nest(ex, "nest_options", 15, run=13, sheets=11, uses=(2, 3, 4, 5, 7))
    ex.step([8, 0, 11], "**Sheets**.")
    ex.step([2, 3, 4, 5, 7, 1, 6, 14, 12], "**Geometry** with **Copies** and **Rotations** per part.", main=12)
    ex.step([15], "**OpenNest2** has its options on the component ...")
    ex.step([16], "... or takes them from **NestOptions**, for example from sliders.")
    ex.step([13], "Set **Run** to True.", run=[0], main=15)
    return ex


def dome(ex, node, r, source, eye=(-1, -1.6, .9), scale=1.0):
    """Polygons in space, seen from the side: the far ones first."""
    s = Scene(eye, scale)
    things = [{"faces": [{"flat": True, "n": normal(o["c"]), "loops": [o["c"]]}], "edges": [o["c"]], "solid": False} for o in r.all(source)]
    things.sort(key=lambda o: sum(a * b for a, b in zip(s.eye, [sum(p[k] for p in o["edges"][0][:-1]) / (len(o["edges"][0]) - 1) for k in range(3)])))
    return s, [closed(q, c) for o in things for c, q in s.faces(o)]


def normal(p):
    n = [sum((a[(k + 1) % 3] - b[(k + 1) % 3]) * (a[(k + 2) % 3] + b[(k + 2) % 3]) for a, b in zip(p, p[1:])) for k in range(3)]
    m = sum(v * v for v in n) ** .5 or 1
    return [v / m for v in n]


def fitness():
    """OpenNest1 shows its own measure under the component."""
    return lambda r, n: r.node(next(x.i for x in r.ex.nodes if x.name == "OpenNest1"))["msg"]


@example
def opennest1():
    ex = Example("opennest1", "opennest1/small_opennest1.ghx", "OpenNest1", whole="opennest1/opennest1.ghx")
    given(ex, first(ex, "opennest1", "0-2"), 1)
    given(ex, first(ex, "opennest1", "0-2"), 2)
    nest(ex, "opennest1", 0, [("Spacing", 1), ("Rotations", 4)], run=3, uses=(1, 2), msg=fitness(), gap=lambda v: v["Spacing"], edge=lambda v: v["Spacing"])
    ex.step([1, 2], "A sheet and 26 parts.")
    ex.step([0], "**OpenNest1** takes both directly.")
    ex.step([3], "Set **Run** to True. The sheet is repeated as needed.", run=[0], main=0)
    return ex


@example
def opennest_collision():
    ex = Example("opennest_collision", "opennest_collision/small_opennestcollision.ghx", "OpenNestCollision", whole="opennest_collision/opennestcollision.ghx")
    r = first(ex, "opennest_collision", "2")
    given(ex, r, 3)
    given(ex, r, 4)
    nest(ex, "opennest_collision", 2, [("Iterations", 4000, {"help": "More iterations, denser layouts."})], run=5, sheets=0, uses=(4,), msg=rounds)
    ex.step([3, 0], "**Sheets** takes the outline.")
    ex.step([4, 1], "**Geometry** takes 48 curved parts.")
    ex.step([2], "**OpenNestCollision** pushes them until none overlap.")
    ex.step([5], "Set **Run** to True.", run=[0], main=2)
    return ex


def rounds(r, n):
    return r.node(2)["msg"].replace("→", "->")


@example
def opennest_constructive():
    ex = Example("opennest_constructive", "opennest_constructive/small_opennestconstructive.ghx", "OpenNestConstructive", whole="opennest_constructive/opennestconstructive.ghx")
    r = first(ex, "opennest_constructive", "1")
    given(ex, r, 3)
    given(ex, r, 4)
    nest(ex, "opennest_constructive", 2, [("Offset", 5, {"help": "The gap between two parts is twice this value."})], run=5, sheets=0, uses=(4,), msg=lambda r, n: f"10 s  ->  {n} sheet(s)", gap=lambda v: 2 * v["Offset"], edge=lambda v: v["Offset"])
    ex.step([3, 0], "**Sheets** takes the outline.")
    ex.step([4, 1], "**Geometry** takes 47 parts.")
    ex.step([2], "**OpenNestConstructive** places one after another, the large ones first.")
    ex.step([5], "Set **Run** to True.", run=[0], main=2)
    return ex


@example
def opennest3d():
    ex = Example("opennest3d", "opennest3d/opennest3d.ghx", "OpenNest3D")
    cs = [choose(ex, "opennest3d", 0, "Clearance", 2), choose(ex, "opennest3d", 1, "Orientations", 24, help="1 = as drawn")]
    r = first(ex, "opennest3d", key(cs, {"v0": 2, "v1": 24}))
    s = Scene((-1, -1.5, 1))
    seen(ex, 0, s.solids(r.all(0)))
    out = next(k for k, _ in enumerate(ex.nodes[7].outs) if any(isinstance(o, dict) and "mesh" in o for o in r.all(7, k)))

    def fn(v):
        r = first(ex, "opennest3d", key(cs, v))
        frame, parts = r.all(7, 1, "in")[0], [o["mesh"] for o in r.all(7, 0, "in")]
        # solved again with the engine of this repository: the same call as the component, but parts never overlap (from 2.101)
        e = np.array([p for q in frame["edges"] for p in (q["c"] if isinstance(q, dict) else q)], float).reshape(-1, 3)
        low, size = e.min(0), e.max(0) - e.min(0)
        value = [r.all(7, k, "in") for k in range(8)]
        layout = pack3d.solve(examples.LIBS, parts, value[5], low, size, value[2][0], value[3][0], value[4][0], value[7][0])
        solid = [pack3d.triangles(parts[k]) for k, _, _ in layout]
        solid = [(p @ turn.T + move, t) for (p, t), (_, turn, move) in zip(solid, layout)]
        assert pack3d.measure(solid, low, size) >= value[7][0] - 1e-6, "OpenNest3D: parts too close"
        placed = [{"mesh": {"v": p.tolist(), "f": parts[k]["f"]}} for (p, _), (k, _, _) in zip(solid, layout)]
        return {"draw": [s.lines(frame), *s.solids(placed)], "info": f"{len(placed)} parts"}
    picture(ex, 7, fn, cs, uses=(0,))
    ex.solves[-1]["run"] = 5
    ex.step([0], "Four meshes.")
    ex.step([4, 1, 7], "**OpenNest3D** needs a container and how many of each.")
    ex.step([2, 3, 6], "**Resolution**, **Orientations** and **Clearance**.", main=7)
    ex.step([5], "Set **Run** to True.", run=[0], main=7)
    return ex


# ---- tools ---------------------------------------------------------------------------------------------------------
@example
def geometry_rhino():
    ex = Example("geometry_rhino", "geometry_rhino/rhino_objects.ghx", "Geometry from Rhino objects")
    r = first(ex, "geometry_rhino")
    ex.inputs.append({"n": 7, "s": [ex.shape([q]) for o in r.all(2, 4) for q in outlines(o, [(0, 0)])], "role": "line"})
    picture(ex, 2, lambda v: {"draw": [closed(p) for p in geo.nested([xy(o) for o in r.all(2, 2)])], "info": f"{len(r.tree(2, 2))} part"}, uses=(7,))
    ex.step([7], "Objects picked in Rhino.")
    ex.step([2, 3], "**Layer** names the layer of the outlines. Other objects become attributes.", main=2)
    ex.step([4, 5, 8], "**Copies**, **Offset** and **Rotations** as in Geometry.", main=2)
    return ex


@example
def rhino_objects():
    ex = Example("rhino_objects", "rhino_objects/rhino_objects.ghx", "Rhino Objects")
    r = first(ex, "rhino_objects")
    lines = [[*geo.ring(g), geo.ring(g)[0]] if g.IsClosed else geo.ring(g) for _, g, _ in model("rhino_objects/rhino_objects.3dm") if isinstance(g, rhino3dm.Curve)]
    plates = [q for o in r.all(3) for q in [flat(o)]]
    ex.show(2, plates)
    if lines:
        ex.show(2, [[q] for q in lines])
    texts = [(g.PlainText, g.GetBoundingBox(True)) for _, g, _ in model("rhino_objects/rhino_objects.3dm") if isinstance(g, rhino3dm.TextEntity)] if hasattr(rhino3dm, "TextEntity") else []
    draw = [closed(p) for p in plates] + [{"c": "white", "r": [q]} for q in lines] + [{"t": t, "at": (b.Center.X, b.Min.Y), "size": b.Max.Y - b.Min.Y, "c": "tw"} for t, b in texts]
    picture(ex, 3, lambda v: {"draw": draw, "info": f"{len(plates)} plates"}, uses=(2,))
    ex.panels = {n: "\n".join(map(str, r.all(n))) for n in (4, 5)}
    ex.step([2], "Objects picked in Rhino.")
    ex.step([3], "**Rhino Objects** finds the plates and what lies on each.")
    ex.step([4, 5], "One branch per plate.", main=3)
    return ex


@example
def transform_object():
    ex = Example("transform_object", "transform_guid/transform_object.ghx", "Transform Object")
    cs = [choose(ex, "transform_object", 0, "Move up by", 10)]
    r = first(ex, "transform_object", "2")
    wanted = r.all(7)[0]
    b = next(g for i, g, _ in model("transform_guid/transform_object.3dm") if i == wanted).GetBoundingBox(True)
    lo, hi = [b.Min.X, b.Min.Y, b.Min.Z], [b.Max.X, b.Max.Y, b.Max.Z]
    s = Scene((-1, -1.6, 1))

    def plate(dz):
        z = hi[2] + dz
        ring = [[lo[0], lo[1], z], [hi[0], lo[1], z], [hi[0], hi[1], z], [lo[0], hi[1], z], [lo[0], lo[1], z]]
        return {"faces": [{"flat": True, "n": [0, 0, 1], "loops": [ring]}], "edges": [ring], "solid": False}

    def fn(v):
        r = first(ex, "transform_object", key(cs, v))
        dz = r.all(3, 1)[0]["t"][11]
        return {"draw": [s.lines(plate(0)), {"c": "accent", "r": [[s([(lo[0] + hi[0]) / 2, (lo[1] + hi[1]) / 2, hi[2]]), s([(lo[0] + hi[0]) / 2, (lo[1] + hi[1]) / 2, hi[2] + dz])]]}, *[closed(q, "fill") for _, q in s.faces(plate(dz))]], "info": f"moved up by {dz:g}"}
    seen(ex, 7, [closed(q, "fill") for _, q in s.faces(plate(0))])
    picture(ex, 2, fn, cs, uses=(7,))
    ex.solves[-1]["run"] = 6
    ex.step([7], "One object picked in Rhino.")
    ex.step([5, 4, 3], "Any **Transform**, here a move.", main=3)
    ex.step([2], "**Transform Object** changes the object itself.")
    ex.step([6], "Every solution moves it again: use a Button in your own files.", run=[0], main=2)
    return ex


@example
def unroll():
    ex = Example("unroll", "unroll/unroll.ghx", "Unroll")
    r = first(ex, "unroll")
    s = Scene((-.9, -1.5, 1))
    lo, hi = box(r.all(2)[0])
    width = hi[0] - lo[0] + hi[1] - lo[1]
    x0 = s([lo[0], hi[1], lo[2]])
    a = Scene((-.9, -1.5, 1), 1, (-x0[0], 0))
    solid = a.solids(r.all(2))
    seen(ex, 2, solid)
    ex.extra["apart"] = [0, 2, 5]
    picture(ex, 27, lambda v: {"draw": solid + [closed([[(x + 1.6 * width, y) for x, y in q] for q in p]) for o in r.all(27) for p in faces_of(o)], "info": "1 box, 1 pattern"}, name="Box")
    k = 1 / r.all(6)[0]
    plates = r.all(3)
    b = Scene((-1, -.4, .5), 1, (0, 0))
    seen(ex, 3, b.solids(plates))
    picture(ex, 29, lambda v: {"draw": [closed([[(x * k, y * k) for x, y in q] for q in p]) for o in r.all(29) for p in faces_of(o)], "info": f"{len(r.all(29))} plates, flat"}, uses=(3,), name="Plates")
    given(ex, r, 12, "solid")
    texts = [[(p[0], p[1]) for p in o["c"]] for o in r.all(32)]
    picture(ex, 33, lambda v: {"draw": [closed([[(x, y) for x, y in q] for q in p]) for o in r.all(33) for p in faces_of(o)] + [{"c": "white", "r": texts}], "info": "Text goes with its plate"}, uses=(12,), name="Text")
    ex.step([2], "A closed box.")
    ex.step([27], "**Unroll** makes it flat.")
    ex.step([3, 6, 5], "96 folded plates.", main=3)
    ex.step([28, 4], "All of them unrolled.", main=28)
    ex.step([9, 8, 30, 7, 10, 29], "**Pack Objects** lays them in rows.")
    ex.step([12, 15, 14, 13], "Two plates and a point on each.", main=13)
    ex.step([18, 17, 16], "The points get numbers.", main=16)
    ex.step([19, 31], "The numbers become **Text**.", main=31)
    ex.step([33, 21, 20, 32], "Curves, points and text are unrolled as well.", main=33)
    return ex


def faces_of(o):
    """Flat faces of an unrolled thing, each as [outline, hole, ...]."""
    out = []
    for f in o["faces"]:
        rings = [xy({"c": q, "closed": True}) for q in f["loops"]] if f["flat"] else []
        if rings:
            out.append(sorted(rings, key=lambda q: -geo.Polygon(q).area))
    return out


@example
def project_to_plane():
    ex = Example("project_to_plane", "project/project_to_plane.ghx", "Project to Plane")
    r = first(ex, "project_to_plane")
    row = [flat(o) for o in r.all(5)]
    width = max(x for p in row for x, _ in p[0])
    lo, hi = zip(*(box(o) for o in r.all(3)))
    s = Scene((-1, -1.6, .9), .42 * width / (max(h[0] for h in hi) - min(q[0] for q in lo)))
    s.at = (0, 0)
    middle = [s(q)[0] for o in r.all(3) for q in o["c"]]
    middle = width / 2 - (min(middle) + max(middle)) / 2
    base = min(p[1] for o in r.all(3) for p in [s(q) for q in o["c"]])
    s.at = (middle, max(y for p in row for _, y in p[0]) + 60 - base)
    lines = [s.lines(o, "ink") for o in r.all(4)]
    ex.inputs.append({"n": 4, "s": [ex.shape(d["r"]) for d in lines], "role": "line"})
    d = dome(ex, 3, r, 3)[0]
    d.scale, d.at = s.scale, s.at
    things = sorted(r.all(3), key=lambda o: sum(a * b for a, b in zip(d.eye, [sum(p[k] for p in o["c"]) for k in range(3)])))
    solid = [closed([[d(p) for p in o["c"][:-1]]], d.tone(up(d, normal(o["c"])))) for o in things]
    picture(ex, 3, lambda v: {"draw": solid, "info": "61 flat polygons, each with its plane"}, uses=(4,))
    picture(ex, 5, lambda v: {"draw": [closed(p) for p in row]})
    ex.step([4], "61 polygons in space, not quite flat.")
    ex.step([3], "**Project** makes each one flat and gives its plane.")
    ex.step([5], "**Pack Objects** uses the planes to lay them in a row.")
    return ex


def up(s, n):
    return n if sum(a * b for a, b in zip(n, s.eye)) > 0 else [-v for v in n]


@example
def region_slits():
    ex = Example("region_slits", "region_slits/region_slits.ghx", "Region Slits")
    cs = [choose(ex, "region_slits", 0, "Width", 10), choose(ex, "region_slits", 1, "Gap", 5)]
    s = Scene((-1, -1.6, 1))

    def plate(c):
        return {"faces": [{"flat": True, "n": normal(c), "loops": [c]}], "edges": [c], "solid": False}

    def fn(v):
        r = first(ex, "region_slits", key(cs, v))
        flat_ones, off = [], 420
        for o in r.all(2):   # the two plates beside the picture, laid flat
            c = o["faces"][0]["loops"][0]
            keep = [0, 1] if max(p[2] for p in c) - min(p[2] for p in c) < 1 else [2, 1]
            q = [(p[keep[0]], p[keep[1]]) for p in c[:-1]]
            x, y = min(a for a, _ in q), min(b for _, b in q)
            flat_ones.append(closed([[(a - x + off, b - y) for a, b in q]]))
            off += max(a for a, _ in q) - x + 40
        cut = halves([o["faces"][0]["loops"][0] for o in r.all(2)], s)
        return {"draw": cut + flat_ones, "info": "In place, and flat"}
    r = first(ex, "region_slits", key(cs, {"v0": 10, "v1": 5}))
    s.at = (-max(s(p)[0] for o in r.all(2) for p in o["edges"][0]) + 340, -min(s(p)[1] for o in r.all(2) for e in o["edges"] for p in e))
    ex.inputs.append({"n": 3, "s": [ex.shape([[s(p) for p in o["c"][:-1]]]) for o in r.all(3)], "role": "line"})
    picture(ex, 2, fn, cs, uses=(3,))
    ex.step([3], "Two plates that cross.")
    ex.step([4, 5, 2], "**Region Slits** cuts a slit in each, so they slide together.")
    return ex


def halves(loops, s):
    """Two crossing plates seen from the left, front and above: each is cut at the other, and the far pieces come first."""
    flat_one, upright = loops   # z = constant, x = constant
    x, z, big = upright[0][0], flat_one[0][2], 1e6
    a, b = geo.Polygon([(q[0], q[1]) for q in flat_one[:-1]]), geo.Polygon([(q[1], q[2]) for q in upright[:-1]])
    out = []
    for plate, area, c, place in ((b, area_of(-big, -big, big, z), "fill", lambda u, v: (x, u, v)), (a, area_of(x, -big, big, big), "fill3", lambda u, v: (u, v, z)),
                                  (b, area_of(-big, z, big, big), "fill", lambda u, v: (x, u, v)), (a, area_of(-big, -big, x, big), "fill3", lambda u, v: (u, v, z))):
        piece = plate.intersection(area)
        out += [closed([[s(place(u, v)) for u, v in r] for r in geo.rings(g)], c) for g in getattr(piece, "geoms", [piece]) if g.area > 1]
    return out


@example
def text():
    ex = Example("text", "text/text.ghx", "Text")
    cs = [choose(ex, "text", 0, "Size", 1)]
    r = first(ex, "text", "1")
    ex.inputs.append({"n": 2, "s": [ex.shape([q]) for o in r.all(2) for q in outlines(o, [o["p"][:2], (o["p"][0] + 10, o["p"][1])])], "role": "line"})
    picture(ex, 5, lambda v: {"draw": [{"c": "ink", "r": [[(p[0], p[1]) for p in o["c"]] for o in first(ex, "text", key(cs, v)).all(5)]}], "info": "100 numbers as curves"}, cs, uses=(2,))
    ex.panels = {}
    ex.step([2], "100 points.")
    ex.step([4, 3], "Their rounded X values are the text.", main=2)
    ex.step([10, 5, 8], "**Text** makes curves to cut or engrave.", main=5)
    return ex


@example
def inscribed_circle():
    ex = Example("inscribed_circle", "inscribe_circle/inscribed_circle.ghx", "Inscribed Circle")
    cs = [choose(ex, "inscribed_circle", 0, "Text size", 100)]
    r = first(ex, "inscribed_circle", "2")
    parts = geo.nested([xy(o) for o in r.all(3)])
    ex.show(3, parts, "solid")
    picture(ex, 2, lambda v: [{"c": "accent", "r": [[(p[0], p[1]) for p in o["c"]] for o in r.all(2)]}])
    picture(ex, 4, lambda v: [{"c": "white", "r": [[(p[0], p[1]) for p in o["c"]] for o in first(ex, "inscribed_circle", key(cs, v)).all(4)]}], cs)
    ex.extra["keep"] = 1
    ex.step([3], "A part with a hole.")
    ex.step([2], "**Inscribed Circle** finds the largest free circle.")
    ex.step([9, 5, 6, 4], "Its centre is a good place for a label.")
    return ex


@example
def pack_objects():
    ex = Example("pack_objects", "pack/pack_objects.ghx", "Pack Objects")
    cs = [choose(ex, "pack_objects", 0, "Y, row to row", 887, help="From the start of one row to the start of the next."), choose(ex, "pack_objects", 1, "X, gap", 61)]
    r = first(ex, "pack_objects", "1-0")
    given(ex, r, 3)
    low = min(p[1] for o in r.all(3) for p in o["c"])
    top = max(p[1] for k in ("0-0", "1-1") for o in first(ex, "pack_objects", k).all(9) for p in o["c"])
    down = (0, min(low, min(p[1] for o in r.all(2) for p in o["c"])) - top - 800)
    given(ex, r, 10, shift=(0, down[1]))
    ex.extra["apart"] = [0, 2]
    picture(ex, 2, lambda v: {"draw": [closed(flat(o)) for o in r.all(2)], "info": "One row"}, uses=(3,), name="One row")
    picture(ex, 9, lambda v: {"draw": [closed([[(x, y + down[1]) for x, y in q] for q in flat(o)]) for o in first(ex, "pack_objects", key(cs, v)).all(9)], "info": "One row per branch"}, cs, uses=(10,), name="Rows")
    ex.step([3], "Twelve panels.")
    ex.step([4, 5, 6, 2], "**Pack Objects** needs one plane per object.")
    ex.step([10, 11, 12, 13, 16, 17], "**Partition List** splits them into branches.", main=16)
    ex.step([19, 18, 9], "Every branch becomes a row.", main=9)
    return ex


@example
def principal_component_analysis():
    ex = Example("principal_component_analysis", "pca/principal_component_analysis.ghx", "Principal Component Analysis")
    cs = [choose(ex, "principal_component_analysis", 0, "Points", 50)]
    s = Scene((-1, -1.4, .7))
    r = first(ex, "principal_component_analysis", "0")
    seen(ex, 2, [{"c": "line", "r": [q]} for q in s.lines(r.all(2)[0])["r"]])

    def fn(v):
        r = first(ex, "principal_component_analysis", key(cs, v))
        size = max(b - a for a, b in zip(*box(r.all(2)[0])))
        o, x, y = r.all(5)[0]["plane"]
        return {"draw": [{"c": "ink", "o": (*s(p["p"]), size * .004)} for p in r.all(3)] + [s.lines(r.all(5, 1)[0], "accent")], "info": f"{len(r.all(3))} points, smallest box"}
    picture(ex, 5, fn, cs, uses=(2,))
    ex.step([2], "A surface in space.")
    ex.step([4, 3], "Points on it.", main=3)
    ex.step([5], "**PCA** gives the plane and the smallest box around them.")
    return ex


@example
def bounding_box_edges():
    ex = Example("bounding_box_edges", "bbox_edges/bounding_box_edges.ghx", "Bounding Box Edges")
    s = Scene((-1, -1.6, 1))
    r = first(ex, "bounding_box_edges")
    seen(ex, 3, s.solids(r.all(3)))
    edges = [[s(p) for p in r.all(2, k)[0]["c"]] for k in (0, 1)]
    picture(ex, 2, lambda v: {"draw": s.solids(r.all(3)) + [s.lines(r.all(2, 4)[0]), {"c": "accent", "r": edges}], "info": f"L0 {r.all(2, 2)[0]:.2f}, L1 {r.all(2, 3)[0]:.2f}"})
    size = 7

    def words(v):
        return {"draw": [{"t": f"{r.all(2, 2 + k)[0]:.2f}", "at": (sum(p[0] for p in e) / 2 + (-12 if e[0][0] + e[1][0] < sum(p[0] for q in edges for p in q) / 2 else 12), sum(p[1] for p in e) / 2 - 11), "size": size, "c": "ta"} for k, e in enumerate(edges)]}
    ex.solve(4, [], words)
    ex.step([3], "Any object.")
    ex.step([2], "Its box and the two edges at the base. **P** turns the box.")
    ex.step([5, 4], "The edges are lines, ready for a dimension.")
    return ex


@example
def box_packing():
    ex = Example("box_packing", "bin_packing/box_packing.ghx", "Box Packing")
    s = Scene((-1, -1.5, 1.2))
    r = first(ex, "box_packing")
    seen(ex, 4, s.solids(r.all(4)))
    ex.inputs.append({"n": 5, "s": [ex.shape([q]) for q in s.lines(r.all(5)[0])["r"]], "role": "line"})
    picture(ex, 6, lambda v: {"draw": [*s.solids(r.all(6)), s.lines(r.all(5)[0])], "info": f"{len(r.all(6))} boxes"}, uses=(4,))
    ex.step([4], "Eleven boxes.")
    ex.step([5], "The container.")
    ex.step([6], "**PackingBoxes** fills it. Boxes stay upright and turn by 90 degrees only.")
    return ex


@example
def box_packing_2d():
    ex = Example("box_packing_2d", "bin_packing/box_packing_2d.ghx", "Box Packing for flat parts")
    cs = [choose(ex, "box_packing_2d", 0, "Number of parts", 100), choose(ex, "box_packing_2d", 1, "Points per part", 10)]
    r = first(ex, "box_packing_2d", "2-2")
    given(ex, r, 4)
    given(ex, r, 9)

    def fn(v):
        r = first(ex, "box_packing_2d", key(cs, v))
        inside = [flat(o) for o in r.all(4)]
        parts = [flat(o) for o in r.all(3)]
        lo = [min(x for p in inside for x, _ in p[0]), min(y for p in inside for _, y in p[0])]
        hi = [max(x for p in inside for x, _ in p[0]), max(y for p in inside for _, y in p[0])]
        on = [p for p in parts if all(lo[0] - 1 <= x <= hi[0] + 1 and lo[1] - 1 <= y <= hi[1] + 1 for x, y in p[0])]
        return {"draw": [closed(p, "paper") for p in inside] + [closed(p) for p in on], "info": f"{len(on)} of {len(parts)} parts in 3 containers", "box": [lo, hi]}
    picture(ex, 3, fn, cs, uses=(4, 9))
    ex.step([5, 13, 14, 7, 15, 6, 9], "Random parts.", main=9)
    ex.step([4, 12], "Three containers. Each part counts as its bounding box.")
    ex.step([3], "**Transform** moves the real parts.")
    return ex


@example
def simplify():
    ex = Example("simplify", "simplify/simplify.ghx", "Simplify")
    cs = [choose(ex, "simplify", 0, "Simplify", 12.26)]
    r = first(ex, "simplify", "2")
    given(ex, r, 3, "solid")

    def fn(v):
        r = first(ex, "simplify", key(cs, v))
        return {"draw": [{"c": "accent", "r": [[(p[0], p[1]) for p in r.all(2)[0]["c"]]]}], "info": f"{len(xy(r.all(3)[0]))} → {r.all(2, 1)[0]} vertices"}
    picture(ex, 2, fn, cs)
    ex.extra["keep"] = 1
    ex.step([3], "An outline with many vertices.")
    ex.step([4, 2], "**Simplify** draws a simpler one around it. The part always stays inside.")
    return ex
