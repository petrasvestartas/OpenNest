"""Nests from C# with the class Nesting and all three solvers, without Rhino, and checks the layouts with shapely.

python tools/api_test/nesting_test.py NFP_NEST NEST_PHYSICS NEST_CONSTRUCTIVE     the three built libraries
"""

import json
import shutil
import sys
from itertools import combinations

from api_test import build
from api_test import dotnet
from api_test import output
from shapely.geometry import LineString
from shapely.geometry import Polygon
from shapely.ops import unary_union

OFFCUT = Polygon([(100, 50), (500, 50), (500, 250), (250, 250), (250, 450), (100, 450)])
SHEET = Polygon(
    [(1000, 0), (1600, 0), (1600, 400), (1000, 400)],
    [[(1500, 300), (1560, 300), (1560, 360), (1500, 360)]],
)
COPIES, LIMITS = [3, 9, 6, 4], [2, 0, 0, 1]  # as in NestingRuns.cs
TOL = 2e-2  # the solvers work on a grid


def ring(xy):
    return list(zip(xy[::2], xy[1::2]))


def check(layout):
    faults = []

    def expect(ok, text):
        return ok or faults.append(text)

    sheets = [Polygon(ring(s[0]), [ring(h) for h in s[1:]]) for s in layout["sheets"]]

    if layout["counted"]:
        expect(sheets == [OFFCUT] + [SHEET] * 5, "sheets")
    else:
        expect(
            sheets[:2] == [OFFCUT, SHEET]
            and all(a.intersection(b).area == 0 for a, b in combinations(sheets, 2)),
            "a sheet lies on another one",
        )
        expect(
            all(s.bounds[0] >= 1600 for s in sheets[2:])
            and len(sheets) == max(3, 1 + max(p["sheet"] for p in layout["parts"])),
            "copies of the sheets",
        )

    on = {}
    count = [0] * len(COPIES)

    for p in layout["parts"]:
        expect(p["copy"] == count[p["part"]], "copies are not numbered in order")
        count[p["part"]] += 1
        grain = {1: (30, 360), 2: (90, 180)}.get(p["part"]) if layout["name"] == "grain" else None

        if grain and p["sheet"] >= 0:
            off = (p["angle"] + grain[0] - 90) / grain[1]
            expect(
                abs(off - round(off)) < 1e-6,
                f"part {p['part']} on sheet {p['sheet']} does not lie along the grain: {p['angle']:.4f} degrees",
            )

        limit = (
            0
            if grain
            else LIMITS[p["part"]]
            or (
                layout["rotations"]
                if layout["rotations"] >= 0
                else 0
                if layout["solver"] == "Collision"
                else 4
            )
        )
        turns = p["angle"] * limit / 360
        expect(
            not limit or abs(turns - round(turns)) < 1e-6,
            f"part {p['part']} is turned by {p['angle']:.4f} degrees, limit {limit}",
        )
        expect(not p["mirrored"] or layout["name"] == "mirror", "a part is mirrored")
        shape = Polygon(ring(p["outline"]), [ring(p["hole"])] if p["hole"] else [])
        expect(shape.exterior.is_ccw != p["mirrored"], "Mirrored is wrong")

        if p["sheet"] >= 0:
            on.setdefault(p["sheet"], []).append((p, shape))

    expect(count == COPIES, f"copies {count}")
    expect(
        layout["placed"] == sum(map(len, on.values())) == sum(COPIES),
        f"{layout['placed']} of {sum(COPIES)} placed",
    )
    expect(layout["used"] == len(on) and layout["overlaps"] == 0, "sheets used or overlaps")
    asked, kerf = layout["spacing"], layout["kerf"]
    layout["spacing"] = max(asked, kerf)
    expect(
        any("spacing is" in m for m in layout["messages"]) == (asked < kerf),
        f"messages {layout['messages']}",
    )
    margin = (
        max(asked, kerf / 2)
        if kerf
        else max(layout["margin"], layout["spacing"] / 2)
        if layout["margin"] >= 0
        else layout["spacing"]
    )

    for s, placed in on.items():
        room = sheets[s]

        for p, shape in placed:
            expect(
                shape.difference(room.buffer(TOL)).area == 0, f"part {p['part']} leaves sheet {s}"
            )
            expect(
                shape.distance(room.boundary) > margin - TOL,
                f"part {p['part']} is {shape.distance(room.boundary):.4f} from the edge, margin {margin}",
            )

        for (p, a), (q, b) in combinations(placed, 2):
            expect(
                a.intersection(b).area < TOL * min(a.length, b.length),
                f"parts {p['part']} and {q['part']} overlap on sheet {s}",
            )
            expect(
                a.distance(b) > layout["spacing"] - TOL,
                f"parts {p['part']} and {q['part']} are {a.distance(b):.4f} apart, spacing {layout['spacing']}",
            )

            if not layout["holes"]:
                expect(
                    not Polygon(a.exterior).buffer(-1).intersects(b)
                    and not Polygon(b.exterior).buffer(-1).intersects(a),
                    "a part lies in a hole",
                )

        # what is left behind one cut
        rest = layout["rests"][s] and Polygon(ring(layout["rests"][s]))

        if rest:
            expect(
                rest.area > 0 and rest.difference(Polygon(room.exterior).buffer(1e-6)).area < 1e-3,
                f"the rest leaves sheet {s}",
            )
            expect(
                all(rest.distance(shape) > 5 - 1e-6 for _, shape in placed),
                f"a part is in the rest of sheet {s}",
            )

        # the cut lines: every outline is cut, apart from what lies on the sheet edge, and nothing
        # twice
        lines = [LineString(ring(line)) for line in layout["cut"][s]]
        cut = unary_union(lines)

        for p, shape in placed:
            if kerf:
                expect(
                    abs(shape.distance(cut) - kerf / 2) < 1e-2 * kerf,
                    f"the tool is {shape.distance(cut):.4f} from part {p['part']}, not half of {kerf}",
                )
                continue

            open_part = shape.boundary.difference(cut.buffer(0.1)).difference(
                room.boundary.buffer(0.1)
            )
            expect(open_part.length < 0.5, f"{open_part.length:.2f} of part {p['part']} is not cut")

        expect(sum(x.length for x in lines) < cut.length + 0.5, f"lines of sheet {s} are cut twice")

    if (
        kerf and layout["spacing"] > kerf
    ):  # no shared lines: the report has the length of the tool path
        whole = sum(LineString(ring(line)).length for lines in layout["cut"] for line in lines)
        expect(
            abs(whole - layout["cut_length"]) < 1e-3 * whole,
            f"cut length {layout['cut_length']} in the report, the lines have {whole}",
        )

    expect(
        all(not rest for s, rest in enumerate(layout["rests"]) if s not in on),
        "a rest of an unused sheet",
    )
    expect(
        layout["on_sheet"] == [len(on.get(s, [])) for s in range(len(sheets))],
        "parts per sheet in the report",
    )
    expect(
        abs(layout["part_area"] - sum(x.area for v in on.values() for _, x in v)) < 1,
        "area in the report",
    )
    expect("Plätte" in layout["csv"], "names in the report")
    wrong = [f["text"] for f in layout["check"] if f["kind"] != "Corner"]
    expect(not wrong, f"Check finds {wrong[:3]}")
    expect(
        "Nothing found in: parts that overlap" in layout["checked_text"]
        and "machine" in layout["checked_text"],
        f"Check says {layout['checked_text']}",
    )

    if layout["order"] == 2:
        numbers = [p["sheet"] for p in layout["parts"]]
        expect(numbers == sorted(numbers), f"strict order goes back: {numbers}")

    return sorted(set(faults))


def check_mesh_unroll(u):
    """MeshUnrollRuns.cs: a cube of side 2, one edge cut, two faces per piece at most, flattened."""
    faults = []
    net = Polygon(ring(u["outline"]))

    if u["pieces"] != 1 or abs(net.area - 24) > 1e-9 or abs(net.length - 28) > 1e-9:
        faults.append(f"cube: {u['pieces']} pieces, area {net.area}, outline {net.length}")

    if u["folds"] != 5 or u["cut"] != 2 or u["kinds"] != ["Outline", "Mountain", "Carried"]:
        faults.append(f"cube: {u['folds']} folds, edge to cut {u['cut']}, lines {u['kinds']}")

    around = sum(LineString(ring(line)).length for line in u["around"])

    if abs(around - 8) > 1e-3 or [len(mark) for mark in u["mark"]] != [2]:
        faults.append(f"cube: line round it {around}, mark {u['mark']}")

    if u["stripes"] < 2 or u["stripe_faces"] != 0 or u["flaps"] < u["stripes"]:
        faults.append(f"cube: {u['stripes']} stripes, {u['flaps']} flaps")

    if u["rivet_holes"] < 2 or u["rivet_holes"] % 2:
        faults.append(f"cube: {u['rivet_holes']} holes for rivets")

    if len(u["tries"]) != 16 or sum(u["tries"]) != 1:
        faults.append(f"cube: shapes tried {u['tries']}")

    if u["corners"] != 24 or u["small"] > 2 or not 0 < u["stretched"] < 1 or not u["fault"]:
        faults.append(f"cube: {u}")

    return faults


def check_unroll(u):
    """UnrollRuns.cs: a cone of radius 30 and height 40, a box 30 x 50 x 20, a sphere."""
    faults = []
    cone = Polygon(ring(u["cone"]["outlines"][0]))

    if u["cone"]["states"] != [0] or abs(cone.area - u["cone_exact"]) > 1e-4 * u["cone_exact"]:
        faults.append(f"cone: area {cone.area} for {u['cone_exact']}")

    line = ring(u["cone_line"])

    if len(line) != 2 or abs(LineString(line).length - 50) > 1e-3:
        faults.append(f"line from the rim to the tip of the cone: {line}")

    around = ring(u["cone_ring"])
    steps = [LineString(two).length for two in zip(around[:-1], around[1:])]

    if (
        len(around) != 65
        or max(steps) - min(steps) > 1e-6
        or abs(LineString([line[-1], around[0]]).length - 25) > 1e-6
    ):
        faults.append(
            f"once around the cone: {len(around)} places, steps {min(steps)} to {max(steps)}"
        )

    box = Polygon(ring(u["box"]["outlines"][0]))

    if u["box_parts"] != 1 or u["box"]["creases"] != 5 or abs(box.area - 6200) > 1e-6:
        faults.append(
            f"box: {u['box_parts']} parts, {u['box']['creases']} creases, area {box.area}"
        )

    if (
        u["ball_parts"] != 0
        or "bends in two directions" not in u["ball_problem"]
        or "mm off over" not in u["ball_problem"]
    ):
        faults.append(f"sphere: {u['ball_parts']} parts, {u['ball_problem']!r}")

    if "more control points than the degree" not in u["fault"]:
        faults.append(f"wrong surface: {u['fault']!r}")

    return faults


def main():
    net = dotnet()
    out = build(net)

    for library in sys.argv[1:]:
        shutil.copy(library, out)

    data = json.loads(output([net, out / "api_test.dll", "nest"]))
    failed = 0

    for layout in data["layouts"]:
        faults = check(layout)
        failed += bool(faults)
        print(
            f"{'FAIL' if faults else 'ok  '}  {layout['solver']:<13}{layout['name']:<9} sheets {layout['used']}, placed {layout['placed']}",
            *faults,
            sep="\n      " if faults else "",
        )

    for s in data["too_small"]:
        rooms = [Polygon(ring(x)).buffer(TOL - 20) for x in s["sheets"]]
        wanted = {1, 3} if s["counted"] else {1, 3, 4, 5}
        ok = (
            s["not_used"] == [0, 2]
            and set(s["on"]) == wanted
            and all(rooms[on].contains(Polygon(ring(o))) for on, o in zip(s["on"], s["outlines"]))
        )
        failed += not ok
        print(
            f"{'ok  ' if ok else 'FAIL'}  {s['solver']:<13}sheets too small for the margin are not used, the others keep their numbers"
            + ("" if ok else f" {s['not_used']} {s['on']}")
        )

    for s in data["stopped"]:
        ok = s["ended"] and s["seconds"] < 10 and s["placed"] > 0 and "busy" in s["busy"]
        failed += not ok
        print(
            f"{'ok  ' if ok else 'FAIL'}  {s['solver']:<13}stop      after {s['seconds']:.1f} s, placed {s['placed']}"
        )

    wanted = [
        "Add sheets and parts first",
        "at least three points",
        "cannot keep an order",
        "no room left inside the margin",
    ]
    ok = all(w in f for w, f in zip(wanted, data["faults"]))
    failed += not ok
    print(
        f"{'ok  ' if ok else 'FAIL'}  wrong input is refused" + ("" if ok else f" {data['faults']}")
    )
    faults = check_unroll(data["unroll"])
    failed += bool(faults)
    print(
        f"{'FAIL' if faults else 'ok  '}  class Unroll: cone, box, sphere",
        *faults,
        sep="\n      " if faults else "",
    )
    faults = check_mesh_unroll(data["mesh_unroll"])
    failed += bool(faults)
    print(
        f"{'FAIL' if faults else 'ok  '}  class MeshUnroll: cube",
        *faults,
        sep="\n      " if faults else "",
    )

    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
