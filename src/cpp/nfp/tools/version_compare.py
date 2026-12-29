"""Did the NFP solver get worse? The same jobs through several builds of nfp_nest, checked independently.

    python version_compare.py list
    python version_compare.py run   --libs v2.97=A/nfp_nest.so,now=B/nfp_nest.so --out DIR
                                    [--group strips,generated,...] [--cases a,b] [--seeds 1,2,3] [--reps 1] [--cap 90]
    python version_compare.py table DIR/*.jsonl [--base now] [--detail]
    python version_compare.py same  OLD NEW DIR/*.jsonl      same layouts, number for number? (for refactoring)

Builds of other versions: `git archive TAG src | tar -x -C SCRATCH`, then cmake there.

Every job is solved with the call the interfaces make today (src/cpp/core/job/nest_job.cpp: nfp_params and the
options exactFit and thinOutlines, 20 generations) through nfp_nest_ex. An older library reads the options it
knows and ignores the rest, so every version does what its release did with these inputs.

One process per library (two libraries in one process would share their inline statics), all alive at once and
called in turn, job by job: load on the machine hits all alike. Reported per run:

  placed / parts, sheets used, `equiv` = (sheets - 1) + used length of the last sheet / its length (lower is
  better), CPU seconds of the call (user + system of the process, one thread), and the verdict of a check with
  shapely on the outlines as given: no two parts deeper into each other than TOL, every part on its sheet and
  out of its holes, the spacing kept, every angle allowed for its part, strict order kept.

Jobs: public strip sets (../sparrow/data/input, ESICUP), the jobs of the browser examples (tools/web/jobs.json),
the examples of opennest_job, and generated cases (seeded, so every run sees the same geometry).
"""

from __future__ import annotations

import argparse
import ctypes
import json
import math
import os
import random
import resource
import statistics
import subprocess
import sys
import threading
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[3]
STRIPS = REPO.parent / "sparrow" / "data" / "input"
TOL = (
    0.05  # mm: deeper than this into another part, or further off the sheet, is a fault. The engine
)
# itself works on a 1e-5 grid and may move a vertex by 0.0072 (1 % of curveTolerance).

# ------------------------------------------------------------------------------------------------ C ABI
PARAM_FIELDS = [
    ("placementType", "i"),
    ("rotations", "i"),
    ("mutationRate", "i"),
    ("populationSize", "i"),
    ("seed", "i"),
    ("curveTolerance", "d"),
    ("clipperScale", "d"),
    ("spacing", "d"),
    ("sheetSpacing", "d"),
    ("rotationLimit", "d"),
    ("useHoles", "i"),
    ("exploreConcave", "i"),
    ("clipByHull", "i"),
    ("clipByRects", "i"),
    ("simplify", "i"),
    ("mode", "i"),
    ("generations", "i"),
    ("numSeeds", "i"),
    ("useParallel", "i"),
    ("timeBudgetSecs", "d"),
    ("maxSheets", "i"),
    ("edgeSamples", "i"),
    ("compactionPasses", "i"),
    ("tryAllRotations", "i"),
    ("exactNfp", "i"),
    ("stagnationGens", "i"),
    ("exactVoids", "i"),
    ("smartRotations", "i"),
    ("rotationTiltDeg", "d"),
]
OPTION_FIELDS = [
    "structSize",
    "inputOrder",
    "simplifiedSearch",
    "extendedSearch",
    "skipHoles",
    "tidy",
    "blocks",
    "thinOutlines",
    "exactFit",
]
CT = {"i": ctypes.c_int, "d": ctypes.c_double}


class NfpParams(ctypes.Structure):
    _fields_ = [(n, CT[t]) for n, t in PARAM_FIELDS]


class NfpOptions(ctypes.Structure):
    _fields_ = [(n, ctypes.c_int) for n in OPTION_FIELDS]


# src/cpp/core/job/nest_job.cpp nfp_params(), and SolverSettings.cs for the numbers the user does not
# set.
INTERFACE_PARAMS = dict(
    placementType=1,
    rotations=4,
    mutationRate=10,
    populationSize=10,
    seed=1,
    curveTolerance=0.72,
    clipperScale=1e5,
    spacing=0.0,
    sheetSpacing=0.0,
    rotationLimit=360.0,
    useHoles=0,
    exploreConcave=1,
    clipByHull=0,
    clipByRects=1,
    simplify=0,
    mode=1,
    generations=20,
    numSeeds=0,
    useParallel=1,
    timeBudgetSecs=0.0,
    maxSheets=0,
    edgeSamples=-1,
    compactionPasses=0,
    tryAllRotations=1,
    exactNfp=1,
    stagnationGens=30,
    exactVoids=0,
    smartRotations=1,
    rotationTiltDeg=0.0,
)
INTERFACE_OPTIONS = dict(
    inputOrder=0,
    simplifiedSearch=0,
    extendedSearch=0,
    skipHoles=0,
    tidy=0,
    blocks=0,
    thinOutlines=1,
    exactFit=1,
)


def _arr(values, ctype):
    a = (ctype * max(1, len(values)))()
    a[: len(values)] = values

    return a


def solve(lib, case, seed, cap):
    """One call of nfp_nest_ex. Returns rows (part, sheet, tx, ty, degrees) in the units of the case."""
    k = case.get("enlarge", 1.0)  # nest_job.cpp enlarges models in metres or inches
    pvc, pxy, pq, prot, phc, phvc, phxy = [], [], [], [], [], [], []

    for p in case["parts"]:
        pvc.append(len(p["outer"]))
        pxy += [c * k for pt in p["outer"] for c in pt]
        pq.append(p["qty"])
        prot.append(p.get("rotations", 0))
        phc.append(len(p.get("holes", [])))

        for h in p.get("holes", []):
            phvc.append(len(h))
            phxy += [c * k for pt in h for c in pt]

    svc, sxy, shc, shvc, shxy = [], [], [], [], []

    for s in case["sheets"]:
        svc.append(len(s["outer"]))
        sxy += [c * k for pt in s["outer"] for c in pt]
        shc.append(len(s.get("holes", [])))

        for h in s.get("holes", []):
            shvc.append(len(h))
            shxy += [c * k for pt in h for c in pt]

    n = sum(pq)
    params = NfpParams()

    for name, value in {**INTERFACE_PARAMS, **case.get("params", {}), "seed": seed}.items():
        setattr(params, name, value)

    params.spacing = case.get("spacing", 0.0) * k
    params.curveTolerance *= k / case.get(
        "mm", 1.0
    )  # 0.72 mm in the units of the case, enlarged with it
    nfp_options = NfpOptions()

    for name, value in {**INTERFACE_OPTIONS, **case.get("options", {})}.items():
        setattr(nfp_options, name, value)

    nfp_options.structSize = ctypes.sizeof(NfpOptions)
    tx, ty, ang = ((ctypes.c_double * n)() for _ in range(3))
    sid, pidx = ((ctypes.c_int * n)() for _ in range(2))
    nsh, fit = ctypes.c_int(0), ctypes.c_double(0)
    lib.nfp_cancel_reset()
    timer = threading.Timer(cap, lib.nfp_cancel)
    timer.daemon = True
    timer.start()
    r0, w0 = resource.getrusage(resource.RUSAGE_SELF), time.perf_counter()
    rc = lib.nfp_nest_ex(
        len(pvc),
        _arr(pvc, ctypes.c_int),
        _arr(pxy, ctypes.c_double),
        _arr(pq, ctypes.c_int),
        _arr(prot, ctypes.c_int),
        _arr(phc, ctypes.c_int),
        _arr(phvc, ctypes.c_int),
        _arr(phxy, ctypes.c_double),
        len(svc),
        _arr(svc, ctypes.c_int),
        _arr(sxy, ctypes.c_double),
        _arr(shc, ctypes.c_int),
        _arr(shvc, ctypes.c_int),
        _arr(shxy, ctypes.c_double),
        ctypes.byref(params),
        ctypes.byref(nfp_options),
        tx,
        ty,
        ang,
        sid,
        pidx,
        ctypes.byref(nsh),
        ctypes.byref(fit),
    )
    r1, wall = resource.getrusage(resource.RUSAGE_SELF), time.perf_counter() - w0
    capped = not timer.is_alive()
    timer.cancel()
    lib.nfp_cancel_reset()
    rows = [(int(pidx[i]), int(sid[i]), tx[i] / k, ty[i] / k, float(ang[i])) for i in range(n)]

    return {
        "rc": rc,
        "rows": rows,
        "cpu": r1.ru_utime + r1.ru_stime - r0.ru_utime - r0.ru_stime,
        "wall": wall,
        "capped": capped,
        "fitness": fit.value,
        "peak_mb": r1.ru_maxrss / 1024,
    }


# ---------------------------------------------------------------------------------------- independent check
def check(case, rows):
    """Measures a layout on the outlines as given. Units of the case; lengths are compared in mm (case['mm'])."""
    from shapely import affinity
    from shapely.geometry import Polygon
    from shapely.strtree import STRtree

    mm = case.get("mm", 1.0)  # mm per unit
    tol, gap = TOL / mm, case.get("spacing", 0.0)
    sheets = []

    for s in case["sheets"]:
        xs, ys = [p[0] for p in s["outer"]], [p[1] for p in s["outer"]]
        sheets.append(
            (Polygon(s["outer"], s.get("holes", [])), min(xs), min(ys), max(xs) - min(xs))
        )

    shapes = [Polygon(p["outer"], p.get("holes", [])) for p in case["parts"]]
    faults = {"overlap": 0, "outside": 0, "gap": 0, "angle": 0, "order": 0, "count": 0}
    worst_gap = math.inf

    if len(rows) != sum(p["qty"] for p in case["parts"]):
        faults["count"] += 1

    on = {}

    for i, (part, sheet, tx, ty, deg) in enumerate(rows):
        if sheet < 0:
            continue

        if not 0 <= part < len(shapes) or sheet >= len(sheets):
            faults["count"] += 1
            continue

        own = case["parts"][part].get("rotations", 0)

        if own > 0:
            turns = deg / (360.0 / own)

            if abs(turns - round(turns)) > 1e-6:
                faults["angle"] += 1

        sp, x0, y0, _ = sheets[sheet]
        g = affinity.translate(affinity.rotate(shapes[part], deg, origin=(0, 0)), tx + x0, ty + y0)

        if not sp.buffer(tol).contains(g):
            faults["outside"] += 1

        on.setdefault(sheet, []).append(g)

    for geoms in on.values():
        tree = STRtree(geoms)
        shrunk = [g.buffer(-tol) for g in geoms]

        for i, g in enumerate(geoms):
            for j in tree.query(g.buffer(gap + tol)):
                if j <= i:
                    continue

                if shrunk[i].intersects(geoms[j]) or shrunk[j].intersects(g):
                    faults["overlap"] += 1
                elif gap > 0:
                    d = g.distance(geoms[j])
                    worst_gap = min(worst_gap, d)

                    if d < gap - 2 * tol:
                        faults["gap"] += 1

    order = case.get("options", {}).get("inputOrder", 0)

    if order == 2:  # strict: the sheet never falls along the given order
        last = -1

        for part, sheet, *_ in rows:
            if sheet < 0:
                continue

            if sheet < last:
                faults["order"] += 1

            last = max(last, sheet)

    placed = sum(1 for r in rows if r[1] >= 0)
    used = sorted(on)
    equiv = 0.0

    if used:
        # length used on the sheet with the least on it, as a share of that sheet
        shares = []

        for s in used:
            _, x0, _, width = sheets[s]
            shares.append((max(g.bounds[2] for g in on[s]) - x0) / width)

        equiv = len(used) - 1 + min(shares)

    area = sum(g.area for geoms in on.values() for g in geoms)

    return {
        "placed": placed,
        "parts": len(rows),
        "sheets": len(used),
        "equiv": round(equiv, 4),
        "used_share": round(area / sum(sheets[s][0].area for s in used), 4) if used else 0.0,
        "faults": {k: v for k, v in faults.items() if v},
        "worst_gap": None if worst_gap == math.inf else round(worst_gap * mm, 4),
    }


# --------------------------------------------------------------------------------------------------- jobs
def rect(w, h, x=0.0, y=0.0):
    return [[x, y], [x + w, y], [x + w, y + h], [x, y + h]]


def part(outer, qty=1, holes=(), rotations=0):
    return {
        "outer": [list(map(float, p)) for p in outer],
        "holes": [[list(map(float, p)) for p in h] for h in holes],
        "qty": qty,
        "rotations": rotations,
    }


def sheets_of(w, h, n, holes=()):
    return [{"outer": rect(w, h), "holes": [list(map(list, h)) for h in holes]} for _ in range(n)]


def ellipse(a, b, n):
    return [
        [a * math.cos(2 * math.pi * i / n), b * math.sin(2 * math.pi * i / n)] for i in range(n)
    ]


def slot(length, r, n):
    """Rounded slot (stadium), n points per half circle."""
    pts = [
        [
            length / 2 + r * math.cos(-math.pi / 2 + math.pi * i / n),
            r * math.sin(-math.pi / 2 + math.pi * i / n),
        ]
        for i in range(n + 1)
    ]

    return pts + [[-x, -y] for x, y in pts]


def comb(w, h, teeth, notch_w, notch_d):
    """Bar with `teeth - 1` narrow notches cut into its upper side."""
    pts, pitch = [[0, 0], [w, 0], [w, h]], w / teeth

    for i in range(teeth - 1, 0, -1):
        x = i * pitch
        pts += [
            [x + notch_w / 2, h],
            [x + notch_w / 2, h - notch_d],
            [x - notch_w / 2, h - notch_d],
            [x - notch_w / 2, h],
        ]

    return pts + [[0, h]]


def blob(rng, r, n, wobble):
    """Star-shaped polygon with n points: concave when wobble is large."""
    return [
        [
            r * (1 + wobble * (rng.random() - 0.5)) * math.cos(2 * math.pi * i / n),
            r * (1 + wobble * (rng.random() - 0.5)) * math.sin(2 * math.pi * i / n) * 0.7,
        ]
        for i in range(n)
    ]


def mixed_parts(rng, kinds, copies, size=60.0):
    """A workshop mix: rectangles, L, T, U, triangles, trapezia, a hexagon and a concave blob."""
    out = []

    for i in range(kinds):
        a, b = size * rng.uniform(0.5, 1.6), size * rng.uniform(0.4, 1.1)
        t = min(a, b) * rng.uniform(0.25, 0.4)
        shape = [
            rect(a, b),
            [[0, 0], [a, 0], [a, t], [t, t], [t, b], [0, b]],
            [
                [0, 0],
                [a, 0],
                [a, t],
                [(a + t) / 2, t],
                [(a + t) / 2, b],
                [(a - t) / 2, b],
                [(a - t) / 2, t],
                [0, t],
            ],
            [[0, 0], [a, 0], [a, b], [a - t, b], [a - t, t], [t, t], [t, b], [0, b]],
            [[0, 0], [a, 0], [0, b]],
            [[0, 0], [a, 0], [a - t, b], [t, b]],
            ellipse(a / 2, a / 2, 6),
            blob(rng, a / 2, 9, 0.5),
        ][i % 8]
        out.append(part(shape, copies if isinstance(copies, int) else copies[i % len(copies)]))

    return out


def strip_case(name, length_factor=3.0, sheets=1, max_parts=0):
    d = json.loads((STRIPS / f"{name}.json").read_text())
    h = float(d["strip_height"])
    k = 10.0 ** round(math.log10(2000.0 / h))
    parts, area = [], 0.0

    for it in d["items"]:
        ring = [[round(x * k, 6), round(y * k, 6)] for x, y in it["shape"]["data"]]

        if ring[0] == ring[-1]:
            ring.pop()

        rot = (it.get("orientation") or {}).get("rotation") or {}
        n = 0 if rot.get("mode") == "continuous" else max(1, len(rot.get("angles") or [0]))
        parts.append(part(ring, int(it["demand"]), rotations=n))
        a = (
            abs(
                sum(
                    ring[i][0] * ring[(i + 1) % len(ring)][1]
                    - ring[(i + 1) % len(ring)][0] * ring[i][1]
                    for i in range(len(ring))
                )
            )
            / 2
        )
        area += a * int(it["demand"])

    length = round(length_factor * area / (h * k), 3)

    return {"parts": parts, "sheets": sheets_of(length, h * k, sheets)}


def web_case(name, sheet=(400.0, 300.0), count=4, **more):
    jobs = json.loads((REPO / "tools" / "web" / "jobs.json").read_text())
    return {
        "parts": [part(p["outline"], p["copies"], p["holes"]) for p in jobs[name]],
        "sheets": sheets_of(*sheet, count),
        **more,
    }


def job_case(name):
    """opennest.job/1 of src/cpp/command_line/examples. A margin is taken off the sheet here (mitred, as the interfaces do)."""
    from shapely.geometry import Polygon

    job = json.loads((REPO / "src" / "cpp" / "command_line" / "examples" / name).read_text())
    spacing, margin = job.get("spacing", 0), job.get("margin", 0)
    sheets = []

    for s in job["sheets"]:
        usable = Polygon(s["outer"]).buffer(-max(0.0, margin - spacing / 2), join_style="mitre")

        for h in s.get("holes") or []:
            usable = usable.difference(
                Polygon(h).buffer(max(0.0, margin - spacing / 2), join_style="mitre")
            )

        def ring(r):
            return [list(map(float, p)) for p in r.coords[:-1]]

        sheets += [
            {"outer": ring(usable.exterior), "holes": [ring(r) for r in usable.interiors]}
            for _ in range(int(s.get("count", 1)))
        ]

    return {
        "parts": [
            part(
                p["outer"], int(p.get("qty", 1)), p.get("holes") or [], int(p.get("rotations") or 0)
            )
            for p in job["parts"]
        ],
        "sheets": sheets,
        "spacing": float(spacing),
    }


def scaled(case, factor, mm):
    """The same job drawn in another unit (metres: factor 0.001, mm 1000)."""

    def f(ring):
        return [[x * factor, y * factor] for x, y in ring]

    out = dict(case, mm=mm, spacing=case.get("spacing", 0.0) * factor)
    out["parts"] = [
        dict(p, outer=f(p["outer"]), holes=[f(h) for h in p["holes"]]) for p in case["parts"]
    ]
    out["sheets"] = [
        dict(s, outer=f(s["outer"]), holes=[f(h) for h in s["holes"]]) for s in case["sheets"]
    ]
    side = max(abs(c) for s in out["sheets"] for p in s["outer"] for c in p)
    times = 1.0  # src/cpp/core/geometry/unit_scale.h

    if 0 < side < 100:
        while times < 1e9 and times * side < 1000:
            times *= 10

    out["enlarge"] = times

    return out


def build_cases():
    """name -> (group, builder). Builders are lazy: a worker builds only what it is asked for."""

    def R(seed):
        return random.Random(seed)

    def frames():
        return [
            part(
                rect(220, 220),
                4,
                [
                    rect(100, 100, 5, 5),
                    rect(100, 100, 115, 5),
                    rect(100, 100, 5, 115),
                    rect(100, 100, 115, 115),
                ],
            ),
            part(rect(90, 90), 16),
        ]

    c = {}

    # public strip sets: one long sheet, the length used counts. Parts carry their own rotation
    # limits.
    for name in (
        "fu",
        "jakobs1",
        "jakobs2",
        "dagli",
        "mao",
        "marques",
        "albano",
        "shirts",
        "trousers",
        "blaz1",
        "shapes0",
    ):
        c["strip_" + name] = ("strips", lambda name=name: strip_case(name))

    c["strip_swim"] = ("curved", lambda: strip_case("swim"))  # free curves with many points
    c["sheets_jakobs1"] = ("sheets", lambda: strip_case("jakobs1", 0.45, 6))
    c["sheets_shirts"] = ("sheets", lambda: strip_case("shirts", 0.3, 8))
    c["sheets_trousers"] = ("sheets", lambda: strip_case("trousers", 0.3, 8))
    c["full_shirts"] = (
        "sheets",
        lambda: strip_case("shirts", 0.3, 2),
    )  # more parts than the sheets hold
    c["full_trousers"] = ("full", lambda: strip_case("trousers", 0.3, 2))
    c["full_jakobs2"] = ("full", lambda: strip_case("jakobs2", 0.3, 2))
    c["full_marques"] = ("full", lambda: strip_case("marques", 0.3, 2))
    c["full_dagli"] = ("full", lambda: strip_case("dagli", 0.3, 2))
    c["full_swim"] = ("full", lambda: strip_case("swim", 0.3, 2))
    c["full_rects"] = (
        "full",
        lambda: {"parts": [part(rect(300, 200), 11)], "sheets": sheets_of(600, 400, 2)},
    )  # 8 fit exactly
    c["full_rounded"] = (
        "full",
        lambda: {
            "parts": [part(ellipse(150, 100, 48), 6), part(rect(300, 200), 6)],
            "sheets": sheets_of(600, 400, 2),
        },
    )

    # the jobs of the browser examples, and of opennest_job
    for name in ("Mixed", "Rectangles", "Curved", "Notched", "Triangles", "Frames"):
        c["web_" + name.lower()] = ("examples", lambda name=name: web_case(name))

    c["web_triangles_tidy"] = (
        "examples",
        lambda: web_case("Triangles", options={"tidy": 1, "blocks": 1}),
    )
    c["web_mixed_tidy"] = ("examples", lambda: web_case("Mixed", options={"tidy": 1, "blocks": 1}))
    c["job_small"] = ("examples", lambda: job_case("small.json"))
    c["job_clearance"] = ("examples", lambda: job_case("clearance.json"))
    # parts that fill their sheet exactly
    c["exact_rects"] = (
        "generated",
        lambda: {
            "parts": [part(rect(600, 100), 2), part(rect(300, 200), 2), part(rect(200, 400), 3)],
            "sheets": sheets_of(600, 400, 2),
        },
    )
    c["exact_triangles"] = (
        "generated",
        lambda: {
            "parts": [part([[0, 0], [500, 0], [0, 300]], 4)],
            "sheets": sheets_of(500, 300, 2),
        },
    )
    c["exact_l_and_rect"] = (
        "generated",
        lambda: {
            "parts": [
                part([[0, 0], [400, 0], [400, 100], [150, 100], [150, 300], [0, 300]], 2),
                part(rect(250, 200), 2),
            ],
            "sheets": sheets_of(400, 300, 2),
        },
    )
    c["exact_full_width"] = (
        "generated",
        lambda: {
            "parts": [part(rect(500, 120), 3), part(rect(500, 140), 1), part(rect(100, 100), 4)],
            "sheets": sheets_of(500, 500, 2),
        },
    )
    # holes of parts that smaller parts fit into; plates with holes nothing fits into
    c["holes_frames"] = ("holes", lambda: {"parts": frames(), "sheets": sheets_of(460, 460, 3)})
    c["holes_frames_off"] = (
        "holes",
        lambda: {"parts": frames(), "sheets": sheets_of(460, 460, 3), "options": {"skipHoles": 1}},
    )
    c["holes_rings"] = (
        "holes",
        lambda: {
            "parts": [
                part(ellipse(120, 120, 40), 5, [ellipse(90, 90, 32)[::-1]]),
                part(ellipse(40, 40, 24), 12),
                part(rect(60, 40), 12),
            ],
            "sheets": sheets_of(800, 520, 3),
        },
    )
    c["holes_perforated"] = (
        "holes",
        lambda: {
            "parts": [
                part(
                    rect(200, 120),
                    6,
                    [rect(12, 12, 20 + 30 * i, 20 + 40 * j) for i in range(6) for j in range(3)],
                ),
                part(rect(70, 50), 10),
                part([[0, 0], [90, 0], [0, 60]], 10),
            ],
            "sheets": sheets_of(700, 500, 3),
        },
    )
    c["holes_sheet"] = (
        "holes",
        lambda: {
            "parts": mixed_parts(R(5), 8, 4),
            "sheets": sheets_of(600, 400, 4, [rect(120, 80, 100, 60), rect(80, 80, 400, 250)]),
        },
    )
    # narrow notches and the bars that go into them
    c["notches"] = (
        "generated",
        lambda: {
            "parts": [
                part(comb(300, 80, 6, 12, 50), 6),
                part(rect(11, 48), 20),
                part(comb(200, 60, 4, 6, 40), 4),
                part(rect(90, 40), 6),
            ],
            "sheets": sheets_of(640, 420, 3),
        },
    )
    # order of the parts as given: loose and strict
    c["order_loose"] = (
        "generated",
        lambda: {
            "parts": mixed_parts(R(7), 10, 3),
            "sheets": sheets_of(420, 300, 6),
            "options": {"inputOrder": 1},
        },
    )
    c["order_strict"] = (
        "generated",
        lambda: {
            "parts": mixed_parts(R(7), 10, 3),
            "sheets": sheets_of(420, 300, 6),
            "options": {"inputOrder": 2},
        },
    )
    c["order_off"] = (
        "generated",
        lambda: {"parts": mixed_parts(R(7), 10, 3), "sheets": sheets_of(420, 300, 6)},
    )

    def limits():  # every part with its own number of orientations
        parts = mixed_parts(R(11), 12, 3)

        for i, p in enumerate(parts):
            p["rotations"] = (1, 2, 4, 0, 3, 8)[i % 6]

        return {"parts": parts, "sheets": sheets_of(480, 320, 6)}

    c["rotation_limits"] = ("generated", limits)
    c["rotation_long"] = (
        "generated",
        lambda: {
            "parts": [
                part(rect(560, 30), 3, rotations=0),
                part(rect(120, 80), 6, rotations=1),
                part([[0, 0], [150, 0], [0, 90]], 6, rotations=2),
            ],
            "sheets": sheets_of(500, 400, 3),
        },
    )
    # distance between the parts
    c["spacing_0"] = (
        "generated",
        lambda: {"parts": mixed_parts(R(13), 10, 4), "sheets": sheets_of(500, 360, 6)},
    )
    c["spacing_5"] = (
        "generated",
        lambda: {
            "parts": mixed_parts(R(13), 10, 4),
            "sheets": sheets_of(500, 360, 6),
            "spacing": 5.0,
        },
    )
    c["spacing_5_curved"] = (
        "curved",
        lambda: {
            "parts": [
                part(ellipse(45, 45, 48), 8),
                part(slot(120, 25, 16), 8),
                part(ellipse(70, 35, 40), 6),
            ],
            "sheets": sheets_of(600, 400, 3),
            "spacing": 5.0,
        },
    )
    # the same job in metres and in inches
    c["units_m"] = (
        "generated",
        lambda: scaled(
            {"parts": mixed_parts(R(13), 10, 4), "sheets": sheets_of(500, 360, 6), "spacing": 5.0},
            0.001,
            1000.0,
        ),
    )
    c["units_inch"] = (
        "generated",
        lambda: scaled(
            {"parts": mixed_parts(R(13), 10, 4), "sheets": sheets_of(500, 360, 6), "spacing": 5.0},
            1 / 25.4,
            25.4,
        ),
    )
    c["units_m_curved"] = (
        "curved",
        lambda: scaled(
            {
                "parts": [part(ellipse(45, 45, 48), 8), part(slot(120, 25, 16), 8)],
                "sheets": sheets_of(600, 400, 3),
            },
            0.001,
            1000.0,
        ),
    )
    # many sheets, sheets of several sizes
    c["many_sheets"] = (
        "sheets",
        lambda: {"parts": mixed_parts(R(17), 12, 5), "sheets": sheets_of(260, 200, 16)},
    )
    c["mixed_sheet_sizes"] = (
        "sheets",
        lambda: {
            "parts": mixed_parts(R(19), 10, 4),
            "sheets": sheets_of(200, 150, 3) + sheets_of(500, 350, 3) + sheets_of(300, 300, 3),
        },
    )
    # curves with many points
    c["curved_round"] = (
        "curved",
        lambda: {
            "parts": [
                part(ellipse(40, 40, 64), 12),
                part(ellipse(25, 25, 48), 12),
                part(slot(100, 20, 24), 8),
            ],
            "sheets": sheets_of(520, 380, 3),
        },
    )
    c["curved_free"] = (
        "curved",
        lambda: {
            "parts": [part(blob(R(23 + i), 60, 40, 0.25), 5) for i in range(4)],
            "sheets": sheets_of(600, 420, 3),
        },
    )
    # many parts
    c["large_320"] = (
        "large",
        lambda: {"parts": mixed_parts(R(29), 16, 20, 45.0), "sheets": sheets_of(900, 600, 5)},
    )
    c["large_480_copies"] = (
        "large",
        lambda: {"parts": mixed_parts(R(31), 6, 80, 40.0), "sheets": sheets_of(900, 600, 6)},
    )

    return c


# ---------------------------------------------------------------------------------------------- processes
def worker(path):
    """Serves solve requests for one library: a JSON line in, a JSON line out."""
    lib = ctypes.CDLL(str(Path(path).resolve()))
    lib.nfp_nest_ex.restype = ctypes.c_int
    cases, built = build_cases(), {}

    for line in sys.stdin:
        q = json.loads(line)
        name = q["case"]

        if name not in built:
            built = {name: cases[name][1]()}

        res = solve(lib, built[name], q["seed"], q["cap"])
        res.update(
            check(built[name], res["rows"])
            if res["rc"] >= 0
            else {"placed": 0, "parts": 0, "sheets": 0, "equiv": 0, "faults": {"error": 1}}
        )

        if not q.get("rows"):
            res["layout"] = hash_rows(res["rows"])
            del res["rows"]

        print(json.dumps(res), flush=True)


def hash_rows(rows):
    import hashlib

    return hashlib.sha1(json.dumps(rows).encode()).hexdigest()[:12]


def cmd_run(a):
    cases = build_cases()
    groups = a.group.split(",") if a.group else None
    names = (
        a.cases.split(",")
        if a.cases
        else [n for n, (g, _) in cases.items() if groups is None or g in groups]
    )
    libs = [s.split("=", 1) for s in a.libs.split(",")]
    env = dict(os.environ, NFP_THREADS=str(a.threads), PYTHONDONTWRITEBYTECODE="1")
    procs = {
        label: subprocess.Popen(
            [sys.executable, "-B", __file__, "worker", path],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            text=True,
            env=env,
        )
        for label, path in libs
    }
    a.out.mkdir(parents=True, exist_ok=True)
    out = a.out / (a.name + ".jsonl")
    done = set()

    if out.exists():  # resume: complete lines only
        for line in out.read_text().splitlines():
            try:
                r = json.loads(line)
                done.add((r["lib"], r["case"], r["seed"], r["rep"]))
            except ValueError:
                pass

    with open(out, "a") as f:
        for name in names:
            for seed in [int(s) for s in a.seeds.split(",")]:
                for rep in range(a.reps):
                    for label, p in procs.items():
                        if (label, name, seed, rep) in done:
                            continue

                        p.stdin.write(json.dumps({"case": name, "seed": seed, "cap": a.cap}) + "\n")
                        p.stdin.flush()
                        line = p.stdout.readline()

                        if not line:
                            res = {
                                "crashed": p.wait(),
                                "placed": 0,
                                "parts": 0,
                                "sheets": 0,
                                "equiv": 0,
                                "cpu": 0,
                                "faults": {"crash": 1},
                            }
                            procs[label] = p = subprocess.Popen(
                                [sys.executable, "-B", __file__, "worker", dict(libs)[label]],
                                stdin=subprocess.PIPE,
                                stdout=subprocess.PIPE,
                                text=True,
                                env=env,
                            )
                        else:
                            res = json.loads(line)

                        res.update(lib=label, case=name, group=cases[name][0], seed=seed, rep=rep)
                        f.write(json.dumps(res) + "\n")
                        f.flush()
                        print(
                            f"{name:22s} seed {seed} {label:8s} {res['placed']:4d}/{res['parts']:<4d} sheets {res['sheets']:2d} "
                            f"equiv {res['equiv']:7.3f} cpu {res['cpu']:7.2f}  {res.get('faults') or ''}{' CAPPED' if res.get('capped') else ''}",
                            flush=True,
                        )

    for p in procs.values():
        p.stdin.close()
        p.wait()


def cmd_table(a):
    rows = []

    for path in a.files:
        rows += [json.loads(line) for line in Path(path).read_text().splitlines() if line.strip()]

    libs = list(dict.fromkeys(r["lib"] for r in rows))
    base = a.base or libs[-1]
    cases = list(dict.fromkeys(r["case"] for r in rows))
    cell = {}

    for r in rows:
        cell.setdefault((r["case"], r["lib"]), {}).setdefault(r["seed"], []).append(r)

    print(f"{'case':22s} " + " ".join(f"{lib:>26s}" for lib in libs))
    print(f"{'':22s} " + " ".join(f"{'left sheets equiv  cpu s':>26s}" for _ in libs))
    worse, total = [], {lib: [0, 0, 0.0, 0.0, 0] for lib in libs}

    for case in cases:
        line, summary = f"{case:22s} ", {}

        for lib in libs:
            seeds = cell.get((case, lib), {})

            if not seeds:
                line += f"{'-':>26s} "
                continue

            first = [v[0] for v in seeds.values()]
            left = statistics.mean(r["parts"] - r["placed"] for r in first)
            sheets = statistics.mean(r["sheets"] for r in first)
            equiv = statistics.mean(r["equiv"] for r in first)
            cpu = statistics.mean(min(x["cpu"] for x in v) for v in seeds.values())
            faults = sum(1 for r in first if r.get("faults"))
            capped = any(r.get("capped") for r in first)
            summary[lib] = (left, sheets, equiv, cpu, faults, {s: v[0] for s, v in seeds.items()})
            t = total[lib]
            t[0] += left
            t[1] += sheets
            t[2] += equiv
            t[3] += cpu
            t[4] += faults
            line += f"{left:5.1f} {sheets:5.1f} {equiv:6.3f} {cpu:7.2f}{'!' if faults else ' '}{'c' if capped else ' '} "

        print(line)

        if base in summary:
            for lib in libs:
                if lib == base or lib not in summary:
                    continue

                b, o = summary[base], summary[lib]
                why = []

                if b[0] > o[0] + 1e-9:
                    why.append(f"left out {b[0]:.1f} against {o[0]:.1f}")
                elif b[0] == o[0] and b[1] > o[1] + 1e-9:
                    why.append(f"sheets {b[1]:.1f} against {o[1]:.1f}")
                elif b[0] == o[0] and b[1] == o[1] and b[2] > o[2] * 1.02 + 0.005:
                    why.append(f"equiv {b[2]:.3f} against {o[2]:.3f}")

                if b[3] > o[3] * 1.25 + 0.05:
                    why.append(f"cpu {b[3]:.2f} against {o[3]:.2f}")

                if b[4] > o[4]:
                    why.append(f"faults {b[4]} against {o[4]}")

                if why:
                    worse.append(f"  {case:22s} worse than {lib}: " + ", ".join(why))

    print(
        f"{'SUM':22s} "
        + " ".join(
            f"{t[0]:5.1f} {t[1]:5.1f} {t[2]:6.2f} {t[3]:7.1f}{'!' if t[4] else ' '}  "
            for t in total.values()
        )
    )
    print(
        "! = a layout failed the check, c = stopped by the time cap. left, sheets, equiv, cpu: mean over the seeds."
    )
    print(
        f"\n{base} worse than an older version (left out, then sheets, then equiv by more than 2 %; cpu by more than 25 %):"
    )
    print("\n".join(worse) or "  nowhere")

    if a.detail:
        for r in rows:
            if r.get("faults"):
                print(f"  fault {r['case']} seed {r['seed']} {r['lib']}: {r['faults']}")


def cmd_same(a):
    """Exit code 1 unless every run of the two libraries gave the same layout, number for number."""
    seen, differ = {}, []

    for path in a.files:
        for line in Path(path).read_text().splitlines():
            r = json.loads(line)

            if r["lib"] in (a.old, a.new):
                seen.setdefault((r["case"], r["seed"]), {})[r["lib"]] = (
                    r.get("layout"),
                    r.get("fitness"),
                    r["placed"],
                )

    for key, both in sorted(seen.items()):
        if len(both) == 2 and both[a.old] != both[a.new]:
            differ.append(f"  {key[0]} seed {key[1]}: {both[a.old]} against {both[a.new]}")

    pairs = sum(1 for both in seen.values() if len(both) == 2)
    print(
        f"{pairs} runs of {a.old} and {a.new}: {pairs - len(differ)} with the same layout, {len(differ)} different"
    )
    print("\n".join(differ))

    return 1 if differ or not pairs else 0


def main():
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("list")
    w = sub.add_parser("worker")
    w.add_argument("lib")
    r = sub.add_parser("run")
    r.add_argument("--libs", required=True, help="label=path,label=path,...")
    r.add_argument("--out", type=Path, required=True)
    r.add_argument("--name", default="run")
    r.add_argument("--group")
    r.add_argument("--cases")
    r.add_argument("--seeds", default="1,2,3")
    r.add_argument("--reps", type=int, default=1)
    r.add_argument("--threads", type=int, default=1)
    r.add_argument("--cap", type=float, default=90.0)
    t = sub.add_parser("table")
    t.add_argument("files", nargs="+")
    t.add_argument("--base")
    t.add_argument("--detail", action="store_true")
    e = sub.add_parser("same")
    e.add_argument("old")
    e.add_argument("new")
    e.add_argument("files", nargs="+")
    a = ap.parse_args()

    if a.cmd == "same":
        return cmd_same(a)

    if a.cmd == "list":
        for name, (group, _) in build_cases().items():
            print(f"{group:10s} {name}")
    elif a.cmd == "worker":
        worker(a.lib)
    elif a.cmd == "run":
        cmd_run(a)
    else:
        cmd_table(a)


if __name__ == "__main__":
    raise SystemExit(main())
