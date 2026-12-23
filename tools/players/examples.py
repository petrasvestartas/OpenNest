"""The interactive examples: steps, sentences, values the reader can change, and the solver run behind them.

One function per example file. gen_players.py checks that the steps hold every component and every wire of the file.
"""
import math

import geo
from compas_nest import cut_lines as nest_cut_lines
from compas_nest import opennest
from gen_players import Example

ALL = {}
LIBS = None


def example(f):
    ALL[f.__name__] = f
    return f


def control(id, label, values, default, node=None, inp=None, opt=None, names=None, help=None):
    """node: slider, panel or toggle of the file that shows the value. inp: (component, input). opt: (component, option row)."""
    c = {"id": id, "l": label, "v": values, "d": values.index(default), "node": node, "in": inp, "opt": opt, "names": names, "h": help}
    return {k: v for k, v in c.items() if v is not None}


def grid(sheet, copies, gap=0.1, rows=None):
    """Copies of one sheet [outline, hole, ...] as the Sheets component lays them out: moves (dx, dy)."""
    xs, ys = [p[0] for p in sheet[0]], [p[1] for p in sheet[0]]
    w, h, n = max(xs) - min(xs) + gap, max(ys) - min(ys) + gap, rows or copies
    return [(i % n * w, -(i // n) * h) for i in range(copies)]


def moved(rings, dx, dy):
    return [[(x + dx, y + dy) for x, y in r] for r in rings]


def nfp(iterations=10, rotations=4, packing=1, seed=30, offset=0.0, sheet_offset=0.0, input_order=False, holes=True, threads=True):
    """OpenNest2 with the settings of the component. Offset grows every part, so two parts are twice as far apart."""
    return opennest(generations=iterations, rotations=rotations, placement_type=packing, seed=seed, spacing=2 * offset, sheet_spacing=offset + sheet_offset, smart_rotations=True,
                    input_order=input_order, use_holes=holes, use_parallel=threads)


def count(places, sheets=None, noun="parts"):
    on = [p for p in places if p[4] >= 0]
    used = len({p[4] for p in on})
    left = len(places) - len(on)
    return f"{len(on)} {noun} on {used} {'sheet' if used == 1 else 'sheets'}" + (f", {left} did not fit" if left else "")


def used_sheets(places):
    return 1 + max((p[4] for p in places), default=0)


# ---- OpenNest2 -----------------------------------------------------------------------------------------------------
@example
def opennest2():
    ex = Example("opennest2", "opennest2/opennest2.ghx", "OpenNest2 with Sheets and Geometry")
    sheet = geo.nested(ex.curves(8))[0]
    parts, copies, limits = [], [1, 25, 25, 25, 4], [360, 4, 4, 4, 360]
    for node in (2, 3, 4, 5, 7):
        p = geo.nested(ex.curves(node))
        assert len(p) == 1
        ex.show(node, p)
        parts += p
    s = ex.show(8, [sheet])[0]
    ex.messages[1] = "Flatten"

    def run(v):
        moves = grid(sheet, v["sheets"])
        sheets = [moved(sheet, *m) for m in moves]
        places = geo.solve(nfp(offset=v["offset"], packing=v["packing"]), parts, sheets, copies, limits)
        geo.check(parts, sheets, places, 2 * v["offset"], v["offset"], f"opennest2 {v}")
        return {"sh": [(s, *m) for m in moves], "p": [(p[0], *p[1:]) for p in places], "info": count(places), "msg": {15: f"10 gens  ->  {used_sheets(places)} sheet(s)"}}
    ex.solve(15, [control("sheets", "Copies of the sheet", [1, 2], 1, node=0, inp=(11, 3)),
                  control("offset", "Offset of Geometry", [0, 5, 10], 0, inp=(12, 4), help="The gap between two parts is twice this value."),
                  control("packing", "Packing", [0, 1, 2, 3], 1, names=["Box", "Gravity", "Squeeze", "Bottom Left"], help="Option of OpenNest2: how parts are pulled together.")],
             run, run=13, sheets=11, uses=(2, 3, 4, 5, 7))
    ex.step([8, 0, 11], "**Sheets** makes the material. Connect the outline to **Polylines**, so it knows the shape, and the slider to **Copies**, so it knows how many sheets there are.")
    ex.step([2, 3, 4, 5, 7, 1], "Five parts, each in its own Curve component. **Entwine** collects them in one list. The frame has two curves, because its hole belongs to it.")
    ex.step([12], "**Geometry** turns the curves into parts for nesting. Without the wire to **Outlines** it has nothing to nest.")
    ex.step([6, 14], "Two panels with one number per part: **Copies** says how many of each, **Rotations** in how many directions each may lie. 4 means quarter turns, 360 almost any angle.", main=12)
    ex.step([15], "**OpenNest2** is the solver. It needs both: the sheets and the parts.")
    ex.step([13], "The toggle starts the solver. Connect it to **Run**, then set it to True.", run=[0])
    ex.step([], "That is the whole definition. 80 parts lie on one sheet, and small ones fill the hole of the frame. Change a value below, or point at any component, input or wire to read what it does.", main=15)
    return ex


# ---- Cut Lines -----------------------------------------------------------------------------------------------------
def nearest(rings):
    """Outlines cut one by one: the next one is the one that starts closest to the end of the last."""
    left, out, at = [list(r) for r in rings], [], (0, 0)
    while left:
        k, i = min(((k, i) for k, r in enumerate(left) for i in range(len(r))), key=lambda t: math.dist(left[t[0]][t[1]], at))
        r = left.pop(k)
        out.append(r[i:] + r[:i + 1])
        at = out[-1][-1]
    return out


@example
def cut_lines():
    ex = Example("cut_lines", "cut_lines/cut_lines.ghx", "Cut Lines after OpenNest2")
    ex.skip = {20}
    ex.extra["apart"] = [0, 6]   # the second nest starts at step 7
    for k, (sheet_node, part_node, copies_node, run_node, nodes, values, title) in enumerate([
            (0, 2, 3, 6, dict(sheets=1, geometry=4, solver=5, cut=7, panel=8), [2, 4, 6], "1. Mixed parts"), (10, 12, 13, 16, dict(sheets=11, geometry=14, solver=15, cut=17, panel=18), [3, 6, 8], "2. Parts with long straight edges")]):
        sheet, parts = geo.nested(ex.curves(sheet_node))[0], geo.nested(ex.curves(part_node))
        s, first = ex.show(sheet_node, [sheet])[0], ex.show(part_node, parts)[0]

        def run(v, sheet=sheet, parts=parts, s=s, first=first, nodes=nodes):
            moves = grid(sheet, 3, 100)
            sheets = [moved(sheet, *m) for m in moves]
            places = geo.solve(nfp(5, offset=v[f"offset{k}"]), parts, sheets, v[f"copies{k}"])
            geo.check(parts, sheets, places, 2 * v[f"offset{k}"], v[f"offset{k}"], f"cut_lines {v}")
            rings = [r for p in places if p[4] >= 0 for r in geo.rings(geo.placed(geo.shape(parts[p[0]]), p))]
            from compas_nest import nest_sheets
            areas = nest_sheets()
            for a in sheets:
                areas.add_sheet(geo.line(a[0]))
            r = nest_cut_lines([geo.line(q) for q in rings], sheets=areas)
            saved = r.length_before - r.length_after
            text = f"{saved:.0f} of {r.length_before:.0f} ({100 * saved / r.length_before:.1f} %), starts {len(rings)} -> {len(r.polylines)}"
            n = used_sheets(places)
            return {"sh": [(s, *m) for m in moves[:n]], "p": [(first + p[0], *p[1:]) for p in places], "msg": {nodes["solver"]: f"5 gens  ->  {n} sheet(s)"}, "panels": {nodes["panel"]: text},
                    "info": f"{100 * saved / r.length_before:.1f} % less to cut", "draw": [{"c": "accent", "r": [[tuple(a)[:2], tuple(b)[:2]] for a, b in r.shared]}] if r.shared else [],
                    "laser": {"sep": nearest(rings), "once": [[tuple(p)[:2] for p in q.points] for q in r.polylines]}}
        ex.solve(nodes["solver"], [control(f"copies{k}", "Copies per part", values, values[1], node=copies_node, inp=(nodes["geometry"], 3)),
                                   control(f"offset{k}", "Offset of Geometry", [0, 2], 0, inp=(nodes["geometry"], 4), help="With a gap, no line is shared." if not k else None)], run, run=run_node, sheets=nodes["sheets"], uses=[part_node], name=title)
    ex.step([0, 1], "**Sheets** turns the outline 1200 x 800 into three sheets. Its **Offset** is 0, so parts may touch the edge.")
    ex.step([2, 3, 4], "**Geometry** gets the seven parts, and the slider sets four **Copies** of each. **Offset** stays 0: only parts that touch can share a cut.")
    ex.step([5], "**OpenNest2** nests the parts. It takes the sheets and the parts.")
    ex.step([7], "**Cut Lines** takes the placed outlines from **Borders**. With **Sheets** connected as well, lines on the edge of a sheet are left out, because they need no cut.")
    ex.step([8], "The panel shows the output **Saved**: how much shorter the cut is, and how often the laser starts.", main=7)
    ex.step([6], "Connect the toggle to **Run** and set it to True. Then use the laser below the picture: cut every outline on its own, or shared lines only once.", run=[0], main=5)
    ex.step([10, 11, 12, 13, 14, 15, 17, 18, 16], "The file holds a second nest, wired the same way, with parts that have long straight edges. They share more lines, so more is saved.", run=[1], main=15)
    return ex


# ---- Geometry (Surfaces): rotation per part ------------------------------------------------------------------------
@example
def rotation_per_part():
    ex = Example("rotation_per_part", "geometry_srf/rotation_per_part.ghx", "Three groups with their own rotation limit")
    ex.skip = {23}
    sheet = geo.nested(ex.curves(15))[0]
    groups = [geo.nested(ex.curves(n)) for n in (1, 6, 11)]
    for n, g in zip((1, 6, 11), groups):
        ex.show(n, g)
    s = ex.show(15, [sheet])[0]
    parts = [p for g in groups for p in g]
    copies = [8, 14, 2, 1] + [1] * 12
    first = [0, 1, 4, 16]

    def turns(places, k):
        return {round(math.degrees(p[3]) % 360, 1) % 360 for p in places if first[k] <= p[0] < first[k + 1] and p[4] >= 0}

    def run(v):
        moves = grid(sheet, 3, 100)
        sheets = [moved(sheet, *m) for m in moves]
        limits = [v["fixed"]] + [v["limited"]] * 3 + [0] * 12
        places = geo.solve(nfp(5, 12, 1, 2, v["offset"], 10), parts, sheets, copies, limits)
        geo.check(parts, sheets, places, 2 * v["offset"], v["offset"] + 10, f"rotation_per_part {v}")
        for k, limit in ((0, v["fixed"]), (1, v["limited"])):
            assert all(min(a % (360 / limit), 360 / limit - a % (360 / limit)) < .05 for a in turns(places, k)), (v, turns(places, k))
        n = used_sheets(places)
        angles = [len(turns(places, k)) for k in range(3)]
        return {"sh": [(s, *m) for m in moves[:n]], "p": places, "info": f"{count(places)}<br>Angles used: fixed {angles[0]}, limited {angles[1]}, free {angles[2]}", "msg": {17: f"5 gens  ->  {n} sheet(s)"}}
    ex.solve(17, [control("fixed", "Rotations, fixed parts", [1, 2, 4], 1, node=5, inp=(3, 5), help="1 = as drawn, 2 = half turns, 4 = quarter turns"), control("limited", "Rotations, limited parts", [1, 2, 4], 4, node=10, inp=(8, 5)),
                  control("offset", "Offset", [0, 8, 16], 8, node=0, inp=(3, 4), help="The gap between two parts is twice this value.")], run, run=18, sheets=16, uses=(1, 6, 11))
    ex.step([1, 2, 3], "The first group: plates that must stay as drawn, for example because of the grain. **Boundary** makes surfaces from the curves, and **Geometry (Surfaces)** makes parts from the surfaces.")
    ex.step([4, 5], "The panel sets 8 **Copies**. The slider sets **Rotations** to 1: these parts are never turned.", main=3)
    ex.step([6, 7, 8, 9, 10], "The second group: corner pieces. They get their own component, because **Rotations** is 4 here: quarter turns only.", main=8)
    ex.step([11, 12, 13], "The third group: curved strips. Nothing is connected to **Rotations**, so the solver chooses the angle.")
    ex.step([0], "One slider for the **Offset** of all three groups. Every part grows by 8, so two parts are at least 16 apart.", main=13)
    ex.step([14], "**Merge** joins the three groups, so that they are nested together on the same sheets.")
    ex.step([15, 16], "**Sheets** makes sheets from the outline 2500 x 1250. Its own **Offset** is 10.")
    ex.step([17], "**OpenNest2** takes the sheets and the merged parts. Its option **Rotations** is 12, but the limit of a group is stronger.")
    ex.step([18], "Connect the toggle to **Run** and set it to True.", run=[0], main=17)
    ex.step([], "The plates all lie as drawn, the corner pieces turned by right angles, the strips at any angle. Change the **Rotations** of a group and see which parts turn.", main=3)
    return ex
