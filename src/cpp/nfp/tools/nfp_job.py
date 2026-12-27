"""Headless driver + A/B suite for the nfp_nest C ABI (src/cpp/nfp), with independent validation.

    python nfp_job.py run   --lib BUILD/nfp_nest.so --label base --out DIR
                            [--cases concave,holes | --strip swim,shirts --strip-dir DIR | --instance INSTANCE.json]
                            [--seeds 1,2,3] [--set key=value ...] [--threads 1] [--cap 600] [--keep-layouts]
    python nfp_job.py table DIR/base.jsonl DIR/other.jsonl ...
    python nfp_job.py svg   LAYOUT.json OUT.svg          # picture of a kept layout (original outlines)

Three kinds of input, all solved through the same call the Grasshopper component makes (nfp_nest with
spacing 0 on pre-offset rings):

  --cases     seeded synthetic `opennest.job/1` jobs from tools/validation/instances.py (--validation DIR)
  --strip     public strip-packing instances in the sparrow / jagua-rs JSON format (ESICUP sets). The strip is
              given to the engine as one long sheet (height = strip height); the score is the used length.
  --instance  an `opennest.bench3dm.instance/1` file (its pre-offset `solve` rings are used as they are)

Clearance: every part outline grows by spacing/2 (+ allowance), part holes shrink by the same, sheets shrink
and sheet holes grow by margin - spacing/2 (+ allowance), with round joins whose chords lie OUTSIDE the true
arc (never inside), so engine-touching rings keep the full clearance. `allowance` (default 0.02 mm) covers
what the engine itself may move an outline by: its cleanPolygon2 pass (0.01 * curveTolerance = 0.0072) and
the 1/clipperScale integer grid.

Every layout is checked with tools/validation/layout_validator.py on the ORIGINAL outlines; a row whose
layout is not valid counts as failed whatever its density.

Row metrics: placed / required, sheets used, utilisation (validator: part area / area of the used sheets),
`length` = x-extent of the parts on the emptiest used sheet, `equiv` = (sheets - 1) + length / sheet width
(lower is better: the continuous version of "fewest sheets, then shortest remnant"), and for strips
`strip_util` = part area / (strip height * used length).
"""

from __future__ import annotations

import argparse
import ctypes
import importlib.util
import json
import math
import os
import statistics
import sys
import threading
import time
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[3]
MM = {"mm": 1.0, "m": 1000.0, "cm": 10.0}

# ------------------------------------------------------------------------------------------------ C ABI
LEGACY_FIELDS = [
    ("placementType", ctypes.c_int),
    ("rotations", ctypes.c_int),
    ("mutationRate", ctypes.c_int),
    ("populationSize", ctypes.c_int),
    ("seed", ctypes.c_int),
    ("curveTolerance", ctypes.c_double),
    ("clipperScale", ctypes.c_double),
    ("spacing", ctypes.c_double),
    ("sheetSpacing", ctypes.c_double),
    ("rotationLimit", ctypes.c_double),
    ("useHoles", ctypes.c_int),
    ("exploreConcave", ctypes.c_int),
    ("clipByHull", ctypes.c_int),
    ("clipByRects", ctypes.c_int),
    ("simplify", ctypes.c_int),
    ("mode", ctypes.c_int),
    ("generations", ctypes.c_int),
    ("numSeeds", ctypes.c_int),
    ("useParallel", ctypes.c_int),
    ("timeBudgetSecs", ctypes.c_double),
    ("maxSheets", ctypes.c_int),
    ("edgeSamples", ctypes.c_int),
    ("compactionPasses", ctypes.c_int),
    ("tryAllRotations", ctypes.c_int),
    ("exactNfp", ctypes.c_int),
    ("stagnationGens", ctypes.c_int),
    ("exactVoids", ctypes.c_int),
    ("smartRotations", ctypes.c_int),
    ("rotationTiltDeg", ctypes.c_double),
]


class NfpParams(ctypes.Structure):  # the 152-byte block every released library reads
    _fields_ = LEGACY_FIELDS


assert ctypes.sizeof(NfpParams) == 152

# The call the Grasshopper C++ backend makes (rhino_example_cpp.cs; tools/bench3dm/configs.json
# "gh_nfp").
GH_DEFAULTS = dict(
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
    useHoles=1,
    exploreConcave=0,
    clipByHull=0,
    clipByRects=1,
    simplify=0,
    mode=1,
    generations=10,
    numSeeds=0,
    useParallel=1,
    timeBudgetSecs=0.0,
    maxSheets=0,
    edgeSamples=-1,
    compactionPasses=0,
    tryAllRotations=1,
    exactNfp=1,
    stagnationGens=-1,
    exactVoids=0,
    smartRotations=1,
    rotationTiltDeg=0.0,
)


def load_lib(path):
    lib = ctypes.CDLL(str(Path(path).resolve()))
    lib.nfp_nest.restype = ctypes.c_int
    lib.nfp_progress.restype = ctypes.c_longlong
    lib.nfp_fitness.restype = ctypes.c_double

    return lib


def _arr(values, ctype):
    a = (ctype * max(1, len(values)))()
    a[: len(values)] = values

    return a


def call_engine(lib, parts, sheets, params: dict, cap_s: float, env_options: dict | None = None):
    """parts: [{outer, holes, qty, rotations}], sheets: [{outer, holes}] (plain float lists, engine units).
    Returns per-copy rows (part index, copy, sheet, tx, ty, angle_deg) with (tx, ty) relative to the sheet
    ring's bbox minimum, plus wall seconds and generations. `params` keys that are not NfpParams fields are
    passed as NFP_<KEY> environment switches (research options that have no ABI field)."""
    pvc, pxy, pq, prot, phc, phvc, phxy = [], [], [], [], [], [], []

    for p in parts:
        pvc.append(len(p["outer"]))
        pxy += [c for pt in p["outer"] for c in pt]
        pq.append(p["qty"])
        prot.append(p["rotations"])
        phc.append(len(p["holes"]))

        for h in p["holes"]:
            phvc.append(len(h))
            phxy += [c for pt in h for c in pt]

    svc, sxy, shc, shvc, shxy = [], [], [], [], []

    for s in sheets:
        svc.append(len(s["outer"]))
        sxy += [c for pt in s["outer"] for c in pt]
        shc.append(len(s["holes"]))

        for h in s["holes"]:
            shvc.append(len(h))
            shxy += [c for pt in h for c in pt]

    n = sum(pq)
    values = dict(GH_DEFAULTS)
    values.update(params)
    P = NfpParams()
    known = {f[0] for f in LEGACY_FIELDS}

    for k in [k for k in os.environ if k.startswith("NFP_X_")]:
        del os.environ[k]

    for k, v in values.items():
        if k in known:
            setattr(P, k, type(getattr(P, k))(v))
        else:
            os.environ["NFP_X_" + k.upper()] = str(v)

    tx, ty, ang = ((ctypes.c_double * n)() for _ in range(3))
    sid, pidx = ((ctypes.c_int * n)() for _ in range(2))
    nsh, fit = ctypes.c_int(0), ctypes.c_double(0)
    lib.nfp_cancel_reset()
    timer = threading.Timer(cap_s, lib.nfp_cancel)
    timer.daemon = True
    timer.start()
    t0 = time.perf_counter()
    rc = lib.nfp_nest(
        len(parts),
        _arr(pvc, ctypes.c_int),
        _arr(pxy, ctypes.c_double),
        _arr(pq, ctypes.c_int),
        _arr(prot, ctypes.c_int),
        _arr(phc, ctypes.c_int),
        _arr(phvc, ctypes.c_int),
        _arr(phxy, ctypes.c_double),
        len(sheets),
        _arr(svc, ctypes.c_int),
        _arr(sxy, ctypes.c_double),
        _arr(shc, ctypes.c_int),
        _arr(shvc, ctypes.c_int),
        _arr(shxy, ctypes.c_double),
        ctypes.byref(P),
        tx,
        ty,
        ang,
        sid,
        pidx,
        ctypes.byref(nsh),
        ctypes.byref(fit),
    )
    wall = time.perf_counter() - t0
    capped = not timer.is_alive()
    timer.cancel()
    gens = int(lib.nfp_progress())
    lib.nfp_cancel_reset()
    rows, counter = [], {}

    for k in range(n):
        c = counter.get(pidx[k], 0)
        counter[pidx[k]] = c + 1
        rows.append((int(pidx[k]), c, int(sid[k]), float(tx[k]), float(ty[k]), float(ang[k])))

    return {
        "rc": rc,
        "rows": rows,
        "wall": wall,
        "gens": gens,
        "capped": capped,
        "fitness": fit.value,
    }


# ------------------------------------------------------------------------------------------- geometry
def _bbox_min(ring):
    return min(p[0] for p in ring), min(p[1] for p in ring)


def _area(ring):
    return (
        abs(
            sum(
                ring[i][0] * ring[(i + 1) % len(ring)][1]
                - ring[(i + 1) % len(ring)][0] * ring[i][1]
                for i in range(len(ring))
            )
        )
        / 2
    )


def _buffer(poly, d, round_joins=True, segs=6):
    """Offset by d. Round joins use chords that never cut inside the exact offset curve (the radius is
    stretched by 1/cos of the half step: 0.9 % of d at 6 segments per quarter turn). Mitre joins are a
    superset of the round offset; they are used when d is only the allowance, to keep the vertex count."""

    if d == 0:
        return poly

    if not round_joins:
        return poly.buffer(d, join_style="mitre", mitre_limit=2.0)

    return poly.buffer(d / math.cos(math.pi / (4 * segs)), quad_segs=segs, join_style="round")


def _rings(geom):
    """Largest polygon of a (multi)polygon as (outer, holes) float lists without the closing point."""
    from shapely.geometry import MultiPolygon

    if geom.is_empty:
        return None

    if isinstance(geom, MultiPolygon):
        geom = max(geom.geoms, key=lambda g: g.area)

    return (
        [list(map(float, p)) for p in geom.exterior.coords[:-1]],
        [[list(map(float, p)) for p in r.coords[:-1]] for r in geom.interiors],
    )


def prepare_job(job: dict, allowance_mm: float):
    """opennest.job/1 -> engine parts / sheets (mm, local frames) and what is needed to map results back."""
    from shapely.geometry import Polygon

    u = MM[job.get("units", "mm")]
    spacing, margin = job.get("spacing", 0) * u, job.get("margin", 0) * u
    grow = spacing / 2 + allowance_mm
    inset = max(0.0, margin - spacing / 2) + allowance_mm
    parts, frames = [], []

    for p in job["parts"]:
        outer = [(x * u, y * u) for x, y in p["outer"]]
        mx, my = _bbox_min(outer)
        outer = [(x - mx, y - my) for x, y in outer]
        holes = [[(x * u - mx, y * u - my) for x, y in h] for h in p.get("holes") or []]
        rj = spacing > 0
        shell = _rings(_buffer(Polygon(outer), grow, rj))

        if shell is None:
            raise SystemExit("part vanished in the clearance offset")

        kept = []

        for h in holes:  # holes shrink; one that vanishes is dropped
            r = _rings(_buffer(Polygon(h), -grow, rj))

            if r is not None and len(r[0]) >= 3:
                kept.append(r[0])

        parts.append(
            {
                "outer": shell[0],
                "holes": kept,
                "qty": int(p.get("qty", 1)),
                "rotations": int(p.get("rotations") or 0),
            }
        )
        frames.append((mx, my))

    sheets, origins = [], []

    for s in job["sheets"]:
        outer = [(x * u, y * u) for x, y in s["outer"]]
        rs = inset > 2 * allowance_mm
        usable = _buffer(Polygon(outer), -inset, rs)

        for h in s.get("holes") or []:
            usable = usable.difference(_buffer(Polygon([(x * u, y * u) for x, y in h]), inset, rs))

        r = _rings(usable)

        if r is None:
            raise SystemExit("sheet vanished in the margin inset")

        for _ in range(int(s.get("count", 1))):
            sheets.append({"outer": r[0], "holes": r[1]})
            origins.append(_bbox_min(r[0]))

    return parts, sheets, frames, origins, u


def job_result(job, res, frames, origins, u):
    placements = []

    for pi, copy, sheet, tx, ty, deg in res["rows"]:
        if sheet < 0:
            placements.append(
                {
                    "part": job["parts"][pi].get("id", pi),
                    "copy": copy,
                    "sheet": -1,
                    "tx": 0.0,
                    "ty": 0.0,
                    "angle": 0.0,
                }
            )
            continue

        a = math.radians(deg)
        c, s = math.cos(a), math.sin(a)
        mx, my = frames[pi]
        ox, oy = origins[sheet]
        placements.append(
            {
                "part": job["parts"][pi].get("id", pi),
                "copy": copy,
                "sheet": sheet,
                "tx": (tx + ox - (c * mx - s * my)) / u,
                "ty": (ty + oy - (s * mx + c * my)) / u,
                "angle": a,
            }
        )

    return {"schema": "opennest.result/1", "status": "ok", "placements": placements}


def prepare_instance(inst: dict, sheets_n: int):
    parts = []

    for p in inst["parts"]:
        s = p.get("solve") or p
        parts.append(
            {
                "outer": s["outer"],
                "holes": s.get("holes") or [],
                "qty": int(p.get("qty", 1)),
                "rotations": int(p.get("rotations") or 0),
            }
        )

    w, h = inst["solve_sheet"]["w"], inst["solve_sheet"]["h"]
    n = sheets_n or int(inst["sheet"]["count"])

    return parts, [{"outer": [[0, 0], [w, 0], [w, h], [0, h]], "holes": []} for _ in range(n)]


def instance_result(inst, res):
    rows = [
        {
            "part": inst["parts"][pi]["id"],
            "copy": copy,
            "sheet": sheet,
            "tx": tx if sheet >= 0 else 0.0,
            "ty": ty if sheet >= 0 else 0.0,
            "angle_rad": math.radians(deg) if sheet >= 0 else 0.0,
        }
        for pi, copy, sheet, tx, ty, deg in res["rows"]
    ]
    return {"schema": "opennest.bench3dm.placements/1", "instances": rows}


def strip_job(path: Path, length_factor: float = 3.0):
    """sparrow / jagua-rs strip instance -> opennest.job/1 with one long sheet. Coordinates are scaled by a
    power of ten so the strip height is of the order of a metre in mm (the engine's tolerances are absolute)."""
    d = json.loads(path.read_text())
    h = float(d["strip_height"])
    k = 10.0 ** round(math.log10(2000.0 / h))
    parts, area = [], 0.0

    for it in d["items"]:
        if it["shape"]["type"] != "simple_polygon":
            raise SystemExit(f"{path.name}: unsupported shape type {it['shape']['type']}")

        ring = [[round(x * k, 6), round(y * k, 6)] for x, y in it["shape"]["data"]]

        if ring[0] == ring[-1]:
            ring.pop()

        rot = (it.get("orientation") or {}).get("rotation") or {}
        n = 0 if rot.get("mode") == "continuous" else max(1, len(rot.get("angles") or [0]))

        if n > 1 and sorted(rot["angles"]) != [i * 360 / n for i in range(n)]:
            raise SystemExit(f"{path.name}: angles {rot['angles']} are not a 360/N grid")

        parts.append(
            {"id": it["id"], "qty": int(it["demand"]), "rotations": n, "outer": ring, "holes": []}
        )
        area += _area(ring) * int(it["demand"])

    length = round(length_factor * area / (h * k), 3)

    return {
        "schema": "opennest.job/1",
        "name": d.get("name", path.stem),
        "units": "mm",
        "spacing": 0,
        "margin": 0,
        "parts": parts,
        "sheets": [
            {
                "id": "strip",
                "count": 1,
                "outer": [[0, 0], [length, 0], [length, h * k], [0, h * k]],
                "holes": [],
            }
        ],
    }


# --------------------------------------------------------------------------------------------- metrics
def extents(truth, layout):
    """Per used sheet: (min x, max x of the placed ORIGINAL outlines from the sheet's left edge, sheet width)."""
    job = truth["schema"].startswith("opennest.job/")
    out = {}

    if job:
        sheets = [s for s in truth["sheets"] for _ in range(int(s.get("count", 1)))]
        rows, akey, shift = layout["placements"], "angle", 0.0
        rings = {json.dumps(p.get("id", i)): p["outer"] for i, p in enumerate(truth["parts"])}
    else:
        rows, akey, shift = layout["instances"], "angle_rad", truth["solve_sheet"]["inset"]
        rings = {json.dumps(p["id"]): p["outer"] for p in truth["parts"]}

    for r in rows:
        if r["sheet"] < 0:
            continue

        ring = np.asarray(rings[json.dumps(r["part"])], dtype=float)
        c, s = math.cos(r[akey]), math.sin(r[akey])
        x = c * ring[:, 0] - s * ring[:, 1] + r["tx"] + shift

        if job:
            xs = [p[0] for p in sheets[r["sheet"]]["outer"]]
            x0, w = min(xs), max(xs) - min(xs)
        else:
            x0, w = 0.0, truth["sheet"]["w"]

        lo, hi, _ = out.get(r["sheet"], (math.inf, -math.inf, w))
        out[r["sheet"]] = (min(lo, float(x.min()) - x0), max(hi, float(x.max()) - x0), w)

    return out


def _load(path: Path, name: str):
    spec = importlib.util.spec_from_file_location(name, path)
    mod = importlib.util.module_from_spec(spec)
    sys.modules[name] = mod
    spec.loader.exec_module(mod)

    return mod


# ------------------------------------------------------------------------------------------------- run
def cmd_run(a):
    if a.threads:
        os.environ["NFP_THREADS"] = str(a.threads)

    lib = load_lib(a.lib)
    validator = _load(a.validation / "layout_validator.py", "layout_validator")
    a.out.mkdir(parents=True, exist_ok=True)
    rows_path = a.out / f"{a.label}.jsonl"
    done = set()

    if rows_path.exists():
        for line in rows_path.read_text().splitlines():
            try:
                r = json.loads(line)
            except json.JSONDecodeError:
                continue

            done.add((r["case"], r["seed"]))

    params = {}

    for s in a.set:
        k, v = s.split("=", 1)
        params[k] = json.loads(v)

    todo = []

    if a.cases:
        inst = _load(a.validation / "instances.py", "instances")

        for name in a.cases.split(","):
            todo.append((name, "job", inst.build(name), inst.CASES[name][1]))

    if a.strip:
        for name in a.strip.split(","):
            todo.append((name, "strip", strip_job(a.strip_dir / f"{name}.json"), True))

    if a.instance:
        todo.append(
            (
                a.instance.parent.name + (f"_{a.sheets}sh" if a.sheets else ""),
                "instance",
                json.loads(a.instance.read_text(encoding="utf-8")),
                True,
            )
        )

    failed = 0

    for case, kind, truth, must_fit in todo:
        if kind == "instance":
            parts, sheets = prepare_instance(truth, a.sheets)

            if a.sheets:
                truth = dict(truth, sheet=dict(truth["sheet"], count=a.sheets))
        else:
            parts, sheets, frames, origins, u = prepare_job(truth, a.allowance)

        for seed in map(int, a.seeds.split(",")):
            if (case, seed) in done:
                continue

            res = call_engine(lib, parts, sheets, {**params, "seed": seed}, a.cap)
            layout = (
                instance_result(truth, res)
                if kind == "instance"
                else job_result(truth, res, frames, origins, u)
            )
            tol = a.tol_mm / MM[truth.get("units", "mm")]
            v = validator.validate(truth, layout, tol=tol)
            ext = extents(truth, layout)
            failures = sorted(v["violation_counts"])

            if must_fit and not v["complete"]:
                failures.append("incomplete")

            if res["rc"] < 0:
                failures.append("solver_error")

            length = equiv = strip_util = None

            if ext:
                last = min(ext, key=lambda s: ext[s][1] / ext[s][2])
                length = ext[last][1]
                equiv = len(ext) - 1 + length / ext[last][2]

                if kind == "strip" and v["complete"]:
                    hgt = max(p[1] for p in truth["sheets"][0]["outer"])
                    strip_util = sum(_area(p["outer"]) * p["qty"] for p in truth["parts"]) / (
                        hgt * length
                    )

            row = {
                "label": a.label,
                "case": case,
                "kind": kind,
                "seed": seed,
                "failures": failures,
                "valid": v["valid"],
                "complete": v["complete"],
                "placed": v["placed"],
                "required": v["required"],
                "sheets": v["sheets_used"],
                "utilisation": v["utilisation"],
                "length": length,
                "equiv": equiv,
                "strip_util": strip_util,
                "seconds": round(res["wall"], 2),
                "gens": res["gens"],
                "capped": res["capped"],
                "fitness": res["fitness"],
                "min_gap": v["min_gap"],
                "shortfall": v["worst_shortfall"],
                "violations": v["violation_counts"],
                "params": params,
            }

            with open(rows_path, "a") as f:
                f.write(json.dumps(row) + "\n")

            if a.keep_layouts:
                (a.out / f"{a.label}_{case}_s{seed}.layout.json").write_text(
                    json.dumps(
                        {
                            "truth": truth if kind != "instance" else str(a.instance),
                            "sheets": a.sheets,
                            "layout": layout,
                        }
                    )
                )

            failed += bool(failures)
            score = (
                f"strip {100 * strip_util:5.2f}%"
                if strip_util
                else f"equiv {equiv:.3f}"
                if equiv is not None
                else ""
            )
            print(
                f"{'FAIL' if failures else 'ok  '} {case:18s} seed {seed:<3d} {row['placed']}/{row['required']} sheets {row['sheets']} "
                f"util {100 * (row['utilisation'] or 0):5.1f}% {score} {res['wall']:6.1f}s gens {res['gens']} {' '.join(failures)}",
                flush=True,
            )

    print(f"{failed} failed run(s); rows in {rows_path}")

    return 1 if failed else 0


def _spread(values, digits=2, best=max):
    values = [v for v in values if v is not None]

    if not values:
        return "-"

    worst = min if best is max else max

    return " / ".join(
        f"{x:.{digits}f}" for x in (best(values), statistics.median(values), worst(values))
    )


def cmd_table(a):
    rows = [json.loads(x) for p in a.files for x in p.read_text().splitlines() if x.strip()]
    groups, labels = {}, []

    for r in rows:
        groups.setdefault((r["case"], r["label"]), []).append(r)

        if r["label"] not in labels:
            labels.append(r["label"])

    print(
        "best / median / worst over the seeds; `score` is strip utilisation % (higher is better) for strips, else `equiv` sheets (lower is better)\n"
    )
    print("| case | build | runs | failed | placed | sheets | score | util % | time s |")
    print("|---|---|---|---|---|---|---|---|---|")
    summary = {}

    for (case, label), g in sorted(
        groups.items(), key=lambda kv: (kv[0][0], labels.index(kv[0][1]))
    ):
        strip = g[0]["kind"] == "strip"
        vals = [
            (100 * r["strip_util"] if r["strip_util"] else None) if strip else r["equiv"] for r in g
        ]
        score = _spread(vals) if strip else _spread(vals, 3, min)
        ok = [x for x in vals if x is not None]
        summary.setdefault(case, {})[label] = (
            statistics.median(ok) if ok else None,
            strip,
            sum(r["required"] - r["placed"] for r in g),
            sum(bool(r["failures"]) for r in g),
        )
        print(
            f"| {case} | {label} | {len(g)} | {sum(bool(r['failures']) for r in g)} | {_spread([r['placed'] for r in g], 0)} of {g[0]['required']} "
            f"| {_spread([r['sheets'] for r in g], 0, min)} | {score} | {_spread([100 * (r['utilisation'] or 0) for r in g], 1)} "
            f"| {_spread([r['seconds'] for r in g], 1, min)} |"
        )

    if len(labels) > 1:
        print(f"\nmedian score change against `{labels[0]}` (positive = better):")

        for label in labels[1:]:
            deltas = []

            for case, by in summary.items():
                if labels[0] in by and label in by:
                    (m0, strip, u0, f0), (m1, _, u1, f1) = by[labels[0]], by[label]
                    d = (
                        "n/a"
                        if m0 is None or m1 is None
                        else f"{(m1 - m0) if strip else (m0 - m1):+.3f}{'pp' if strip else ''}"
                    )
                    deltas.append(
                        f"{case} {d}"
                        + (f" (unplaced {u0}->{u1})" if u0 != u1 else "")
                        + (f" (failed {f0}->{f1})" if f0 != f1 else "")
                    )

            print(f"  {label}: " + ", ".join(deltas))

    return 0


def cmd_svg(a):
    doc = json.loads(a.layout.read_text())
    truth = (
        doc["truth"]
        if isinstance(doc["truth"], dict)
        else json.loads(Path(doc["truth"]).read_text(encoding="utf-8"))
    )
    layout = doc["layout"]
    job = truth["schema"].startswith("opennest.job/")

    if job:
        sheets = [s["outer"] for s in truth["sheets"] for _ in range(int(s.get("count", 1)))]
        rows, akey, shift = layout["placements"], "angle", 0.0
        parts = {json.dumps(p.get("id", i)): p for i, p in enumerate(truth["parts"])}
    else:
        w, h = truth["sheet"]["w"], truth["sheet"]["h"]
        sheets = [[[0, 0], [w, 0], [w, h], [0, h]]] * max(
            int(truth["sheet"]["count"]), doc.get("sheets") or 0
        )
        rows, akey, shift = layout["instances"], "angle_rad", truth["solve_sheet"]["inset"]
        parts = {json.dumps(p["id"]): p for p in truth["parts"]}

    used = sorted({r["sheet"] for r in rows if r["sheet"] >= 0})
    body, y0, wmax = [], 0.0, 0.0

    for sid in used:
        xs, ys = [p[0] for p in sheets[sid]], [p[1] for p in sheets[sid]]
        ox, oy, w, h = min(xs), min(ys), max(xs) - min(xs), max(ys) - min(ys)

        if a.crop:
            w = min(w, a.crop * h)

        wmax = max(wmax, w)
        body.append(
            '<path d="M'
            + " L".join(f"{min(x - ox, w):.2f},{y0 + h - (y - oy):.2f}" for x, y in sheets[sid])
            + f' Z" fill="#f4f4f4" stroke="#000" stroke-width="{h / 500}"/>'
        )

        for n, r in enumerate(rows):
            if r["sheet"] != sid:
                continue

            p = parts[json.dumps(r["part"])]
            c, s = math.cos(r[akey]), math.sin(r[akey])
            d = ""

            for ring in [p["outer"]] + list(p.get("holes") or []):
                d += (
                    "M"
                    + " L".join(
                        f"{c * x - s * y + r['tx'] + shift - ox:.2f},{y0 + h - (s * x + c * y + r['ty'] + shift - oy):.2f}"
                        for x, y in ring
                    )
                    + " Z "
                )

            body.append(
                f'<path d="{d}" fill="hsl({(n * 47) % 360},55%,70%)" fill-rule="evenodd" stroke="#222" stroke-width="{h / 800}"/>'
            )

        y0 += h * 1.05

    a.out.write_text(
        f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {wmax:.1f} {y0:.1f}">'
        + "\n".join(body)
        + "</svg>"
    )

    return 0


def main():
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    sub = ap.add_subparsers(dest="cmd", required=True)
    r = sub.add_parser("run")
    r.add_argument("--lib", type=Path, required=True)
    r.add_argument("--label", required=True)
    r.add_argument("--out", type=Path, required=True)
    r.add_argument("--cases")
    r.add_argument("--strip")
    r.add_argument("--strip-dir", type=Path, default=REPO.parent / "sparrow" / "data" / "input")
    r.add_argument("--instance", type=Path)
    r.add_argument("--sheets", type=int, default=0)
    r.add_argument(
        "--validation", type=Path, default=REPO.parent / "wt_validation" / "tools" / "validation"
    )
    r.add_argument("--seeds", default="1,2,3,4,5")
    r.add_argument(
        "--set",
        action="append",
        default=[],
        metavar="KEY=VALUE",
        help="NfpParams field, or any other key: passed to the engine as the NFP_X_<KEY> research switch",
    )
    r.add_argument(
        "--allowance",
        type=float,
        default=0.02,
        help="mm added to every clearance offset (see module text)",
    )
    r.add_argument("--tol-mm", type=float, default=1e-3)
    r.add_argument(
        "--threads", type=int, default=1, help="NFP_THREADS for the engine (0 = leave unset)"
    )
    r.add_argument("--cap", type=float, default=900)
    r.add_argument("--keep-layouts", action="store_true")
    t = sub.add_parser("table")
    t.add_argument("files", type=Path, nargs="+")
    s = sub.add_parser("svg")
    s.add_argument("layout", type=Path)
    s.add_argument("out", type=Path)
    s.add_argument(
        "--crop",
        type=float,
        default=0,
        help="show only the first CROP sheet-heights of each sheet's width",
    )
    a = ap.parse_args()

    return {"run": cmd_run, "table": cmd_table, "svg": cmd_svg}[a.cmd](a)


if __name__ == "__main__":
    sys.exit(main())
