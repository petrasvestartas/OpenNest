"""The interactive examples: steps, sentences, values the reader can change, and the solver run behind them.

One function per example file. gen_players.py checks that the steps hold every component and every wire of the file.
"""
import math

import geo
from compas_nest import cut_lines as nest_cut_lines
from compas_nest import opennest
from gen_players import Example
from shapely.geometry import Polygon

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
    if not on:
        return f"{len(places)} {noun[:-1] if len(places) == 1 else noun} did not fit"
    left = len(places) - len(on)
    return f"{len(on)} {noun[:-1] if len(on) == 1 else noun} on {used} {'sheet' if used == 1 else 'sheets'}" + (f", {left} did not fit" if left else "")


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
    ex.solves[-1]["live"] = {"solver": "OpenNest2", "parts": [[i, *p] for i, p in enumerate(zip(copies, limits))], "sheets": [(s, *m) for m in grid(sheet, 2)], "count": "$sheets", "seconds": 15,
                             "options": {"spacing": "$offset*2", "placement": "$packing", "generations": 10, "rotations": 4, "seed": 30}}
    ex.step([8, 0, 11], "**Sheets**: the outline and how many copies.")
    ex.step([2, 3, 4, 5, 7, 1], "Five parts. The frame brings its hole along.")
    ex.step([12], "**Geometry** turns the curves into parts.")
    ex.step([6, 14], "One number per part: **Copies**, and **Rotations** (4 = quarter turns).", main=12)
    ex.step([15], "**OpenNest2** takes the sheets and the parts.")
    ex.step([13], "Set **Run** to True.", run=[0])
    ex.step([], "80 parts on one sheet, small ones in the hole of the frame.", main=15)
    return ex


# ---- Cut Lines -----------------------------------------------------------------------------------------------------
def nearest(sheets, at):
    """Outlines cut one by one, sheet after sheet: holes before their border, then the nearest corner of the ones left."""
    out = []
    for rings in sheets:
        polys = [Polygon(r) for r in rings]
        inside = {i: {j for j, q in enumerate(polys) if j != i and polys[i].buffer(1e-6).contains(q)} for i in range(len(rings))}
        left = set(inside)
        while left:
            k, i = min(((k, i) for k in left if not inside[k] & left for i in range(len(rings[k]))), key=lambda t: math.dist(rings[t[0]][t[1]], at))
            left.remove(k)
            out.append(rings[k][i:] + rings[k][:i + 1])
            at = out[-1][-1]
    return out


def travel(lines, at):
    """Length of the moves with the laser off."""
    return sum(math.dist(a, b) for a, b in zip([at] + [r[-1] for r in lines], [r[0] for r in lines]))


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
            on = [[r for p in places if p[4] == k for r in geo.rings(geo.placed(geo.shape(parts[p[0]]), p))] for k in range(used_sheets(places))]
            rings = [r for q in on for r in q]
            from compas_nest import nest_sheets
            areas = nest_sheets()
            for a in sheets:
                areas.add_sheet(geo.line(a[0]))
            r = nest_cut_lines([geo.line(q) for q in rings], sheets=areas)
            saved = r.length_before - r.length_after
            once = [[tuple(p)[:2] for p in q.points] for q in r.polylines]
            by_sheet = [[q for q, i in zip(once, r.sheet_ids) if i == j] for j in range(len(on))]
            homes = [tuple(min(p[a] for q in m for p in q) for a in (0, 1)) for m in by_sheet]
            home, sep = homes[0], nearest(on, homes[0])
            # The solver measures the moves sheet by sheet, each from the lowest corner of its lines. The player adds the way to the next sheet.
            assert abs(sum(map(travel, by_sheet, homes)) - r.travel) < 1, (by_sheet, r.travel)
            assert abs(sum(math.dist(a, b) for q in once for a, b in zip(q, q[1:])) - r.length_after) < 1
            text = f"{saved:.0f} of {r.length_before:.0f} ({100 * saved / r.length_before:.1f} %), starts {len(rings)} -> {len(r.polylines)}"
            n = used_sheets(places)
            return {"sh": [(s, *m) for m in moves[:n]], "p": [(first + p[0], *p[1:]) for p in places], "msg": {nodes["solver"]: f"5 gens  ->  {n} sheet(s)"}, "panels": {nodes["panel"]: text},
                    "info": f"{100 * saved / r.length_before:.1f} % less to cut", "draw": [{"c": "accent", "r": [[tuple(a)[:2], tuple(b)[:2]] for a, b in r.shared]}] if r.shared else [],
                    "laser": {"sep": sep, "once": once, "home": [[home]]}}
        ex.solve(nodes["solver"], [control(f"copies{k}", "Copies per part", values, values[1], node=copies_node, inp=(nodes["geometry"], 3)),
                                   control(f"offset{k}", "Offset of Geometry", [0, 2], 0, inp=(nodes["geometry"], 4), help="With a gap, no line is shared." if not k else None)], run, run=run_node, sheets=nodes["sheets"], uses=[part_node], name=title)
    ex.step([0, 1], "**Sheets**, with **Offset** 0.")
    ex.step([2, 3, 4], "**Geometry**, also with **Offset** 0: only parts that touch share a line.")
    ex.step([5], "**OpenNest2** nests the parts.")
    ex.step([7], "**Cut Lines** takes **Borders** and **Sheets**. Lines on the sheet edge need no cut.")
    ex.step([8], "**Saved** shows how much shorter the cut is.", main=7)
    ex.step([6], "Set **Run** to True, then start the laser.", run=[0], main=5)
    ex.step([10, 11, 12, 13, 14, 15, 17, 18, 16], "Long straight edges share more lines.", run=[1], main=15)
    return ex
