"""The interactive examples: steps, sentences, values the reader can change, and the solver run behind them.

One function per example file. gen_players.py checks that the steps hold every component and every wire of the file.
"""

import math

import core
import cut
import geo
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
    c = {
        "id": id,
        "l": label,
        "v": values,
        "d": values.index(default),
        "node": node,
        "in": inp,
        "opt": opt,
        "names": names,
        "h": help,
    }

    return {k: v for k, v in c.items() if v is not None}


def grid(sheet, copies, gap=0.1, rows=None):
    """Copies of one sheet [outline, hole, ...] as the Sheets component lays them out: moves (dx, dy)."""
    xs, ys = [p[0] for p in sheet[0]], [p[1] for p in sheet[0]]
    w, h, n = max(xs) - min(xs) + gap, max(ys) - min(ys) + gap, rows or copies

    return [(i % n * w, -(i // n) * h) for i in range(copies)]


def moved(rings, dx, dy):
    return [[(x + dx, y + dy) for x, y in r] for r in rings]


def nfp(
    iterations=10,
    rotations=4,
    packing=1,
    seed=30,
    offset=0.0,
    sheet_offset=0.0,
    input_order=False,
    holes=True,
    threads=True,
):
    """OpenNest2 with the settings of the component. Offset grows every part, so two parts are twice as far apart."""
    return opennest(
        generations=iterations,
        rotations=rotations,
        placement_type=packing,
        seed=seed,
        spacing=2 * offset,
        sheet_spacing=offset + sheet_offset,
        smart_rotations=True,
        input_order=input_order,
        use_holes=holes,
        use_parallel=threads,
    )


def count(places, sheets=None, noun="parts"):
    on = [p for p in places if p[4] >= 0]
    used = len({p[4] for p in on})

    if not on:
        return f"{len(places)} {noun[:-1] if len(places) == 1 else noun} did not fit"

    left = len(places) - len(on)

    return (
        f"{len(on)} {noun[:-1] if len(on) == 1 else noun} on {used} {'sheet' if used == 1 else 'sheets'}"
        + (f", {left} did not fit" if left else "")
    )


def used_sheets(places):
    return 1 + max((p[4] for p in places), default=0)


# ---- OpenNest2 -----------------------------------------------------------------------------------
@example
def opennest2():
    ex = Example(
        "opennest2", "opennest2/small_opennest2.ghx", "OpenNest2", whole="opennest2/opennest2.ghx"
    )
    sheet = geo.nested(ex.curves(3))[0]
    drawn = [
        tuple((round(x, 6), round(y, 6)) for x, y in r) for r in ex.curves(4)
    ]  # equal parts lie on each other: one part and how many
    parts = geo.nested([list(r) for r in dict.fromkeys(drawn)])
    copies = [drawn.count(tuple(p[0])) for p in parts]
    every = geo.nested([list(r) for r in drawn])
    kind = [next(k for k, p in enumerate(parts) if p[0] == e[0]) for e in every]
    assert sum(copies) == len(every) == 80
    ex.show(4, parts)
    s = ex.show(3, [sheet])[0]

    def run(v):
        places = core.nest(
            LIBS, every, [sheet], grow=v["offset"], placement=v["packing"]
        )  # one part per curve, as the file gives them
        places = [(kind[p[0]], *p[1:]) for p in places]
        geo.check(parts, [sheet], places, 2 * v["offset"], v["offset"], f"opennest2 {v}")

        return {"sh": [(s, 0, 0)], "p": [(p[0], *p[1:]) for p in places], "info": count(places)}

    ex.solve(
        2,
        [
            control(
                "offset",
                "Offset of Geometry",
                [0, 5, 10],
                0,
                inp=(1, 4),
                help="The gap between two parts is twice this value.",
            ),
            control(
                "packing",
                "Packing",
                [0, 1, 2, 3],
                1,
                names=["Box", "Gravity", "Squeeze", "Bottom Left"],
                help="Option of OpenNest2: how parts are pulled together.",
            ),
        ],
        run,
        run=5,
        sheets=0,
        uses=(4,),
    )
    ex.solves[-1]["live"] = {
        "solver": "OpenNest2",
        "parts": [[i, c, 4] for i, c in enumerate(copies)],
        "sheets": [(s, 0, 0)],
        "count": 1,
        "seconds": 15,
        "options": {
            "spacing": "$offset*2",
            "placement": "$packing",
            "generations": 10,
            "rotations": 4,
            "seed": 30,
        },
    }
    ex.step([3, 0], "**Sheets** takes the outline.")
    ex.step([4, 1], "**Geometry** takes the parts: 80 curves and one hole.")
    ex.step([2], "**OpenNest2** gets both.")
    ex.step([5], "Set **Run** to True. Small parts also fill the frame.", run=[0], main=2)

    return ex


# ---- Cut Lines -----------------------------------------------------------------------------------
def nearest(sheets, at):
    """Outlines cut one by one, sheet after sheet: holes before their border, then the nearest corner of the ones left."""
    out = []

    for rings in sheets:
        polys = [Polygon(r) for r in rings]
        inside = {
            i: {j for j, q in enumerate(polys) if j != i and polys[i].buffer(1e-6).contains(q)}
            for i in range(len(rings))
        }
        left = set(inside)

        while left:
            k, i = min(
                ((k, i) for k in left if not inside[k] & left for i in range(len(rings[k]))),
                key=lambda t: math.dist(rings[t[0]][t[1]], at),
            )
            left.remove(k)
            out.append(rings[k][i:] + rings[k][: i + 1])
            at = out[-1][-1]

    return out


def travel(lines, at):
    """Length of the moves with the laser off."""
    return sum(
        math.dist(a, b) for a, b in zip([at] + [r[-1] for r in lines], [r[0] for r in lines])
    )


def laser(places, parts, sheets, libs):
    """Cut Lines with the engine of this repository: (layout entries, share saved, text of the panel, name under the component)."""
    on = [
        [r for p in places if p[4] == k for r in geo.rings(geo.placed(geo.shape(parts[p[0]]), p))]
        for k in range(used_sheets(places))
    ]
    rings = [r for q in on for r in q]
    once, sheet_ids, shared, r = cut.cut_lines(libs, rings, [a[0] for a in sheets])
    by_sheet = [[q for q, i in zip(once, sheet_ids) if i == j] for j in range(len(on))]
    homes = [tuple(min(p[a] for q in m for p in q) for a in (0, 1)) for m in by_sheet]
    sep = nearest(on, homes[0])
    # The solver measures the moves sheet by sheet, each from the lowest corner of its lines. The
    # player adds the way to the next sheet.
    assert abs(sum(map(travel, by_sheet, homes)) - r.travel) < 1, (by_sheet, r.travel)
    assert abs(sum(math.dist(a, b) for q in once for a, b in zip(q, q[1:])) - r.length_after) < 1

    return {
        "draw": [{"c": "accent", "r": [[a, b] for a, b in shared]}] if shared else [],
        "laser": {"sep": sep, "once": once, "home": [[homes[0]]]},
    }, 100 * (r.length_before - r.length_after) / r.length_before
