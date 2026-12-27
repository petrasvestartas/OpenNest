"""Sheets that are not rectangles, cut completely into parts: the fewest sheets are known. And what the three solvers make of them.

    python tools/bench3dm/cut_sheets.py run BUILD [--solver NAME ...] [--only TEXT] [--set dev|closed] [--out rows.jsonl] [--keep FOLDER]
    python tools/bench3dm/cut_sheets.py table rows.jsonl [other.jsonl]

BUILD is a folder with the libraries, such as build/tests. A job is named shape-cuts-angles-number:

    shape    rect (to compare with), L, U, hole, slant (slanted edges, some with a corner cut out)
    cuts     right: parallel to the edges of the box; slanted: any direction, a few right ones between
    angles   0: no part is turned; 90: quarter turns; free: every part is drawn at any angle

One to three equal sheets, 4 to 30 parts, half of the jobs with spacing and margin, half with only as many sheets as are needed
(the others: as many as the solver wants). `solved`: all parts on the known number of sheets. The sets `closed` and `closed2` have other seeds and
are only for the last check of a change, each for one change. Every layout is checked by tools/validation/layout_validator.py on the outlines as drawn.
"""

import argparse
import collections
import ctypes as C
import hashlib
import json
import math
import os
import random
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from shapely import affinity
from shapely.geometry import LineString
from shapely.geometry import Polygon
from shapely.geometry import box
from shapely.ops import split

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
sys.path[:0] = [str(ROOT / "tools" / "validation"), str(ROOT / "src" / "cpp" / "core" / "tests")]
import layout_validator  # noqa: E402
import solve_test  # noqa: E402

SHAPES, CUTS, ANGLES = (
    ("rect", "L", "U", "hole", "slant"),
    ("right", "slanted"),
    {"0": 1, "90": 4, "free": 0},
)
SEEDS = {"dev": 1000, "closed": 77000, "closed2": 520000}
VARIANTS = 3  # jobs per shape, cuts and angles
SOLVERS = ("opennest2", "collision", "constructive")
LIBRARIES = ("nfp_nest", "nest_physics", "nest_constructive")
NARROW = 40.0  # no part is narrower
WORK = {
    "opennest2": {"restarts": 0},
    "collision": {"restarts": 0},
    "constructive": {"restarts": 40},
}  # defaults, and no clock


def sheet_shape(rng, shape):
    w, h = rng.randrange(800, 1300, 50), rng.randrange(600, 900, 50)

    def part(size, low, high):
        return round(size * rng.uniform(low, high), -1)

    if shape == "rect":
        return box(0, 0, w, h)

    if shape == "L":
        return box(0, 0, w, h) - box(part(w, 0.35, 0.65), part(h, 0.35, 0.65), w, h)

    if shape == "U":
        left = part(w, 0.25, 0.4)
        return box(0, 0, w, h) - box(left, part(h, 0.3, 0.55), left + part(w, 0.2, 0.35), h)

    if shape == "hole":
        x, y = part(w, 0.25, 0.45), part(h, 0.25, 0.4)
        return box(0, 0, w, h) - box(x, y, x + part(w, 0.15, 0.3), y + part(h, 0.2, 0.35))

    slanted = Polygon(
        [(0, 0), (w, part(h, 0, 0.15)), (part(w, 0.75, 1), h), (part(w, 0, 0.2), part(h, 0.8, 1))]
    )

    return (
        slanted - box(part(w, 0.45, 0.65), part(h, 0.45, 0.65), 2 * w, 2 * h)
        if rng.random() < 0.5
        else slanted
    )


def turn(a, b, c):
    return (b[0] - a[0]) * (c[1] - b[1]) - (b[1] - a[1]) * (c[0] - b[0])


def reflex_corners(piece):
    out = []

    for ring, way in [(piece.exterior, 1), *((r, -1) for r in piece.interiors)]:
        p = list(ring.coords)[:-1]
        way *= 1 if ring.is_ccw else -1

        for a, b, c in zip(p[-1:] + p[:-1], p, p[1:] + p[:1]):
            if way * turn(a, b, c) < -1e-6:
                out.append(b)

    return out


def cut(piece, rng, cuts):
    """The pieces on both sides of a straight line through the piece, or None when one is too small. Half of the lines begin at an
    inner corner, and a piece with a hole is always cut through it: a part with a hole would say nothing about the sheet."""
    x0, y0, x1, y1 = piece.bounds
    corners = reflex_corners(piece)

    if corners and (piece.interiors or rng.random() < 0.5):
        x, y = rng.choice(corners)
    else:
        x, y = (
            round(rng.uniform(0.75 * x0 + 0.25 * x1, 0.25 * x0 + 0.75 * x1)),
            round(rng.uniform(0.75 * y0 + 0.25 * y1, 0.25 * y0 + 0.75 * y1)),
        )

    angle = (
        rng.uniform(0, math.pi)
        if cuts == "slanted" and rng.random() < 0.75
        else math.pi / 2 * (rng.random() < (x1 - x0) / (x1 - x0 + y1 - y0))
    )
    far = 5000.0
    dx, dy = (
        (far, 0.0)
        if angle == 0
        else (0.0, far)
        if angle == math.pi / 2
        else (far * math.cos(angle), far * math.sin(angle))
    )
    pieces = list(split(piece, LineString([(x - dx, y - dy), (x + dx, y + dy)])).geoms)

    return pieces if len(pieces) > 1 and all(is_whole(p) for p in pieces) else None


def is_whole(piece):
    """Wide enough everywhere. A cut through an inner corner can leave a part that hangs together in one point: shrunk, it falls apart."""
    in_one = piece.buffer(-NARROW / 4).geom_type == grown(piece, -3.0).geom_type == "Polygon"

    return in_one and not piece.buffer(-NARROW / 2).is_empty and piece.area > 2 * NARROW**2


def straight(piece):
    """Without the points that a cut left in the middle of an edge."""
    p = list(piece.exterior.coords)[:-1]

    return [
        b
        for a, b, c in zip(p[-1:] + p[:-1], p, p[1:] + p[:1])
        if abs(turn(a, b, c)) > 1e-7 * math.dist(a, b) * math.dist(b, c)
    ]


def cut_sheet(rng, sheet, cuts, count):
    while True:
        pieces = [sheet]

        for _ in range(60 * count):
            if len(pieces) >= count and not any(p.interiors for p in pieces):
                return [Polygon(straight(p)) for p in pieces]

            k = rng.choices(range(len(pieces)), [p.area for p in pieces])[0]
            pieces[k : k + 1] = cut(pieces[k], rng, cuts) or [pieces[k]]


def grown(shape, d):
    return shape.buffer(d, join_style="mitre", mitre_limit=1000) if d else shape


def points(ring):
    return [[x, y] for x, y in list(ring.coords)[:-1]]


def make(name, which="dev"):
    """The job (opennest.job/1) with `known`, its number of sheets, and `solution`, the layout it was made from."""
    shape, cuts, angles, number = name.split("-")
    place = (
        SHAPES.index(shape) * 6 + CUTS.index(cuts) * 3 + list(ANGLES).index(angles)
    ) * VARIANTS + int(number)
    rng = random.Random(SEEDS[which] + place)
    sheets = (1, 2, 3)[int(number) % 3] if rng.random() < 0.7 else 1
    spacing, margin = (
        rng.choice(((4.0, 10.0), (6.0, 3.0), (5.0, 5.0))) if rng.random() < 0.5 else (0.0, 0.0)
    )
    total = rng.randint(max(4, 3 * sheets), 30 if cuts == "right" else 20)
    region, parts = sheet_shape(rng, shape), []

    for k in range(sheets):
        for piece in cut_sheet(rng, region, cuts, max(3, total // sheets + (k < total % sheets))):
            degrees = {"0": 0.0, "90": 90.0 * rng.randrange(4), "free": rng.uniform(0, 360)}[angles]
            c, s = {0: (1, 0), 90: (0, 1), 180: (-1, 0), 270: (0, -1)}.get(
                degrees, (math.cos(math.radians(degrees)), math.sin(math.radians(degrees)))
            )
            part = affinity.affine_transform(grown(piece, -spacing / 2), [c, -s, s, c, 0, 0])
            x, y = part.bounds[:2]
            parts.append(
                (
                    k,
                    points(affinity.translate(part, -x, -y).exterior),
                    -math.radians(degrees),
                    x * c + y * s,
                    y * c - x * s,
                )
            )

    rng.shuffle(parts)
    drawn = grown(region, margin - spacing / 2)
    turns = ANGLES[angles]

    return {
        "schema": "opennest.job/1",
        "name": name,
        "units": "mm",
        "spacing": spacing,
        "margin": margin,
        "turns": turns,
        "known": sheets,
        "exact_stock": rng.random() < 0.5,
        "parts": [
            {"id": i, "qty": 1, "rotations": turns, "outer": p[1], "holes": []}
            for i, p in enumerate(parts)
        ],
        "sheets": [
            {
                "id": "S",
                "count": sheets,
                "outer": points(drawn.exterior),
                "holes": [points(r) for r in drawn.interiors],
            }
        ],
        "solution": [
            {"part": i, "copy": 0, "sheet": k, "angle": a, "tx": tx, "ty": ty}
            for i, (k, _, a, tx, ty) in enumerate(parts)
        ],
    }


def names():
    return [
        f"{s}-{c}-{a}-{n}" for s in SHAPES for c in CUTS for a in ANGLES for n in range(VARIANTS)
    ]


def judge(job, placements):
    """All that the validator says, on as many sheets as were used."""
    used = 1 + max((p["sheet"] for p in placements), default=-1)
    offered = dict(job, sheets=[dict(job["sheets"][0], count=max(1, used))])
    size = max(max(v) - min(v) for v in zip(*job["sheets"][0]["outer"]))
    verdict = layout_validator.validate(
        offered,
        {"schema": "opennest.result/1", "status": "ok", "placements": placements},
        tol=1e-6 * size,
    )
    sheets = len({p["sheet"] for p in placements if p["sheet"] >= 0})

    return {
        "valid": bool(verdict["valid"]),
        "left": verdict["required"] - verdict["placed"],
        "sheets": sheets,
        "known": job["known"],
        "parts": verdict["required"],
        "violations": verdict["violation_counts"],
        "short": verdict["worst_shortfall"],
        "solved": bool(verdict["valid"] and verdict["complete"] and sheets == job["known"]),
    }


def solve(libraries, job, solver, seed=1, **settings):
    """Placements as in opennest.result/1, each in the coordinates of its sheet."""
    lib = solve_test.load(libraries[0])
    engines = [C.CDLL(p) for p in libraries[1:]]
    names = [
        (0, "np_nest"),
        (0, "np_cancel"),
        (0, "np_last_quality"),
        (1, "nc_solve"),
        (1, "nc_cancel"),
        (1, "nc_last_error"),
    ]
    names += [
        (0, "np_poll_layout"),
        (0, "np_progress"),
        (1, "nc_poll"),
        (0, "np_nest_multi"),
    ]  # the fields of on_engines
    addresses = [C.cast(getattr(engines[e], name), C.c_void_p).value for e, name in names]
    assert (
        lib.on_set_engines(bytes((C.c_int * 2)(88, 0)) + bytes((C.c_void_p * 10)(*addresses))) == 0
    )
    nest = solve_test.Job(lib)
    sheet = job["sheets"][0]
    nest.drawn_sheet(
        sheet["outer"], *sheet["holes"], copies=job["known"] if job["exact_stock"] else 0
    )

    for p in job["parts"]:
        nest.drawn_part(p["outer"], copies=p["qty"])

    usual = dict(
        rounds=4000,
        generations=10,
        exact_fit=1,
        rotations=job["turns"],
        edge_angles=int(job["turns"] == 0),
        seed=seed,
        spacing=job["spacing"],
        margin=job["margin"],
    )
    options = solve_test.options(
        lib, SOLVERS.index(solver), **{**usual, **WORK[solver], **settings}
    )

    if nest.solve(options) < 0:
        raise RuntimeError(nest.error())

    n = nest.copies
    part, copy, on, at = (
        (C.c_int * n)(),
        (C.c_int * n)(),
        (C.c_int * n)(),
        (solve_test.Placement * n)(),
    )
    assert lib.on_nest_result_drawn(nest.job, n, part, copy, on, at) == n
    corner = [min(p[k] for p in sheet["outer"]) for k in (0, 1)]
    shift = [
        [min(p[k] for p in rings[0]) - corner[k] for k in (0, 1)]
        for rings, _ in nest.drawn_result()[1]
    ]

    return [
        {
            "part": part[i],
            "copy": copy[i],
            "sheet": on[i],
            "angle": math.atan2(at[i].m10, at[i].m00),
            "tx": at[i].tx - (shift[on[i]][0] if on[i] >= 0 else 0),
            "ty": at[i].ty - (shift[on[i]][1] if on[i] >= 0 else 0),
        }
        for i in range(n)
    ]


def one(spec):
    job = make(spec["name"], spec["set"])
    wall, cpu = time.monotonic(), time.process_time()
    placements = solve(spec["libraries"], job, spec["solver"], spec["seed"], **spec["settings"])
    spent = {"cpu": round(time.process_time() - cpu, 2), "wall": round(time.monotonic() - wall, 2)}
    layout = hashlib.sha256(json.dumps(placements).encode()).hexdigest()[:16]
    row = {
        "name": spec["name"],
        "solver": spec["solver"],
        "seed": spec["seed"],
        **judge(job, placements),
        **spent,
        "layout": layout,
    }

    if spec["keep"]:
        folder = Path(spec["keep"])
        folder.mkdir(parents=True, exist_ok=True)
        (folder / f"{spec['name']}_{spec['solver']}.json").write_text(
            json.dumps({"job": job, "placements": placements})
        )

    print("ROW " + json.dumps(row))


def run(a):
    libraries = [
        str(
            next(
                p
                for s in (".so", ".dylib", ".dll")
                for p in sorted(Path(a.build).rglob(n + s))
                if "_base" not in str(p)
            ).resolve()
        )
        for n in LIBRARIES
    ]
    settings = {k: float(v) if "." in v else int(v) for k, v in (x.split("=") for x in a.settings)}
    env = dict(
        os.environ, NFP_THREADS="1", NP_THREADS="1", NP_WORKERS="1", OPENBLAS_NUM_THREADS="1"
    )
    specs = [
        dict(
            name=n,
            set=a.set,
            solver=s,
            seed=a.seed,
            libraries=libraries,
            settings=settings,
            keep=a.keep,
        )
        for n in names()
        for s in a.solver
        if a.only in n
    ]

    def start(spec):
        p = subprocess.run(
            [sys.executable, "-B", __file__, "_one", json.dumps(spec)],
            env=env,
            capture_output=True,
            text=True,
        )
        found = [x[4:] for x in p.stdout.splitlines() if x.startswith("ROW ")]
        failed = {
            "name": spec["name"],
            "solver": spec["solver"],
            "seed": spec["seed"],
            "solved": False,
            "valid": False,
            "cpu": 0,
        }

        return json.loads(found[0]) if found else {**failed, "error": p.stderr[-300:]}

    rows = []

    with ThreadPoolExecutor(a.jobs) as pool:
        for row in pool.map(start, specs):
            rows.append(row)
            print(
                f"{row['name']:<20}{row['solver']:<14}{row.get('error') or in_words(row)}",
                flush=True,
            )

            if a.out:
                with open(a.out, "a") as f:
                    f.write(json.dumps(row) + "\n")

    table(rows)


def in_words(row):
    end = (
        "solved"
        if row["solved"]
        else ""
        if row["valid"]
        else f"NOT VALID {row['violations']} short by {row['short']:.2g}"
    )
    return f"{row['parts']:3} parts, {row['sheets']} sheets, known {row['known']}, left out {row['left']}, {row['cpu']:6.1f} s  {end}"


def table(rows, other=None):
    """Solved jobs by shape, cuts and angles."""
    groups = [("all", lambda n: True), ("not rect", lambda n: n[0] != "rect")]
    groups += [
        (v, lambda n, v=v, k=k: n[k] == v)
        for k, values in enumerate((SHAPES, CUTS, ANGLES))
        for v in values
    ]
    solvers = [s for s in SOLVERS if any(r["solver"] == s for r in rows)]
    print("| jobs | " + " | ".join(solvers) + " |\n|---|" + "---|" * len(solvers))

    def count(rs):
        return f"{sum(r['solved'] for r in rs)}/{len(rs)}"

    for title, test in groups:
        cells = [
            " -> ".join(
                count([r for r in rs if r["solver"] == s and test(r["name"].split("-"))])
                for rs in (rows, other)
                if rs
            )
            for s in solvers
        ]
        print(f"| {title} | " + " | ".join(cells) + " |")

    for title, rs in (("", rows), ("other: ", other or [])):
        bad = collections.Counter(r["solver"] for r in rs if not r["valid"])

        if rs:
            print(
                f"\n{title}not valid: {dict(bad) or 0}; processor seconds: "
                + ", ".join(
                    f"{s} {sum(r['cpu'] for r in rs if r['solver'] == s):.0f}" for s in solvers
                )
            )


def main():
    if sys.argv[1:2] == ["_one"]:
        return one(json.loads(sys.argv[2]))

    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    sub = ap.add_subparsers(dest="what", required=True)
    r = sub.add_parser("run")
    r.add_argument("build")
    r.add_argument("--solver", nargs="+", choices=SOLVERS, default=SOLVERS)
    r.add_argument("--only", default="")
    r.add_argument("--set", choices=SEEDS, default="dev")
    r.add_argument(
        "--settings", nargs="*", default=[], metavar="FIELD=VALUE", help="fields of on_nest_options"
    )
    r.add_argument("--seed", type=int, default=1)
    r.add_argument("--jobs", type=int, default=os.cpu_count())
    r.add_argument("--out")
    r.add_argument("--keep")
    t = sub.add_parser("table")
    t.add_argument("rows", nargs="+")
    a = ap.parse_args()

    if a.what == "run":
        return run(a)

    table(*([json.loads(x) for x in Path(p).read_text().splitlines()] for p in a.rows))


if __name__ == "__main__":
    main()
