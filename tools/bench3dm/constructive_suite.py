"""A/B harness for the native constructive solver: seeded runs at fixed restart budgets, every layout validated.

    python -I tools/bench3dm/constructive_suite.py gen  --instances-py PATH/instances.py --case multi_sheet --rng 3 --out job.json
    python -I tools/bench3dm/constructive_suite.py run  --job job.json --bin build/constructive_bench --out DIR --seed 100 --restarts 6
    python -I tools/bench3dm/constructive_suite.py sweep --plan plan.json --bin build/constructive_bench --out DIR --jobs 2

`--job` is an `opennest.job/1` file (uniform rectangular sheets only) or an `opennest.bench3dm.instance/1` file.
The solver gets pre-offset geometry (parts grown by half the spacing, chords outside the true round offset, sheet
inset by margin minus half the spacing) and a restart budget with no time limit and one worker, so a run is
reproducible. The result is written in the job's own result format and checked by the independent
`layout_validator.py` (`--validator`), which works on the original outlines. An invalid layout is reported as
`valid: false`; callers must count it as a failure whatever it placed.
"""

import argparse
import json
import math
import os
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

HERE = Path(__file__).resolve().parent


def _ring(points):
    pts = [(float(p[0]), float(p[1])) for p in points]

    if len(pts) > 1 and pts[0] == pts[-1]:
        pts.pop()

    return pts


def _area(ring):
    return 0.5 * sum(a[0] * b[1] - b[0] * a[1] for a, b in zip(ring, ring[1:] + ring[:1]))


def _cover(part, outer, holes, need):
    """Prepared offset rings of one bench3dm part, grown until no evaluation outline of the part is nearer than `need`.

    An instance's own offset may have its round joins made of chords that end on the true offset arc, so the chords
    cut inside it. That only shows when parts touch exactly on these rings (exact outlines, one-sided proxies).
    """
    from shapely.geometry import Polygon

    refs = [Polygon(_ring(part["outer"]), [_ring(q) for q in part.get("holes") or []]).boundary]

    for copy in part.get("copies") or []:
        ring = copy.get("eval")

        if ring:
            refs.append(
                Polygon(_ring(ring["outer"]), [_ring(q) for q in ring.get("holes") or []]).boundary
            )

    poly = Polygon(outer, holes)

    for _ in range(20):
        short = need - min(poly.boundary.distance(ref) for ref in refs)

        if short <= 0:
            return _ring(poly.exterior.coords), [_ring(r.coords) for r in poly.interiors]

        poly = poly.buffer(short * 1.01 + 1e-9, join_style=2)  # mitred joins: no new chords

        if poly.geom_type != "Polygon":
            break

    raise ValueError(
        f"part {part.get('id')}: prepared offset cannot be made to cover the required distance"
    )


def load(path, scale, quad_segs=12, cover=False):
    """Common form: parts [{id, qty, angles|None, outer, holes, area}], native stock w/h, native origin per sheet."""
    from shapely.geometry import Polygon

    doc = json.loads(Path(path).read_text(encoding="utf-8"))
    schema = doc.get("schema", "")
    guard = 2.0 / scale
    out = {"schema": schema, "parts": [], "defects": [], "doc": doc}

    if schema.startswith("opennest.job/"):
        spacing, margin = float(doc.get("spacing", 0)), float(doc.get("margin", 0))
        sheets = doc["sheets"]
        first = _ring(sheets[0]["outer"])
        xs, ys = [p[0] for p in first], [p[1] for p in first]
        x0, y0, w, h = min(xs), min(ys), max(xs) - min(xs), max(ys) - min(ys)

        for s in sheets:
            r = _ring(s["outer"])

            if (
                len(r) != 4
                or abs(abs(_area(r)) - w * h) > 1e-9 * w * h
                or s.get("holes")
                or (min(p[0] for p in r), min(p[1] for p in r)) != (x0, y0)
            ):
                raise ValueError(
                    "only identical rectangular sheets without keep-outs are supported"
                )

        inset = margin - spacing / 2
        # Chords of the round join must lie outside the true offset arc, and two grid units cover
        # quantisation. GEOS does not promise an even arc subdivision, so the offset is measured and
        # enlarged until it holds.
        need = spacing / 2 + guard

        for i, p in enumerate(doc["parts"]):
            poly = Polygon(_ring(p["outer"]), [_ring(q) for q in p.get("holes") or []])
            radius = need / math.cos(math.pi / (4 * quad_segs))

            for _ in range(20):
                grown = poly.buffer(radius, quad_segs=quad_segs)

                if grown.geom_type != "Polygon":
                    raise ValueError(f"part {i}: offset is not one polygon")

                short = need - grown.boundary.distance(poly.boundary)

                if short <= 0:
                    break

                radius += short * 1.01 + 1e-12
            else:
                raise ValueError(f"part {i}: offset does not reach the required distance")

            n = int(p.get("rotations") or 0)
            out["parts"].append(
                {
                    "id": p.get("id", i),
                    "qty": int(p.get("qty", 1)),
                    "angles": [2 * math.pi * k / n for k in range(n)] if n else None,
                    "outer": _ring(grown.exterior.coords),
                    "holes": [_ring(r.coords) for r in grown.interiors],
                    "area": poly.area,
                }
            )

        out.update(
            count=sum(int(s.get("count", 1)) for s in sheets),
            sheet_area=w * h,
            width=w - 2 * inset - 2 * guard,
            height=h - 2 * inset - 2 * guard,
            origin=(x0 + inset + guard, y0 + inset + guard),
        )
    elif schema.startswith("opennest.bench3dm.instance/"):
        solve = doc["solve_sheet"]
        guard = max(guard, 0.01)

        for p in doc["parts"]:
            n = int(p.get("rotations") or 0)
            angles = p.get("allowed_angles")

            if angles is None and n:
                angles = [2 * math.pi * k / n for k in range(n)]

            outer, holes = (
                _ring(p["solve"]["outer"]),
                [_ring(r) for r in p["solve"].get("holes") or []],
            )

            if cover:
                outer, holes = _cover(
                    p, outer, holes, float(doc.get("clearance", 0)) / 2 + 2.0 / scale
                )

            out["parts"].append(
                {
                    "id": p["id"],
                    "qty": int(p.get("qty", 1)),
                    "angles": angles,
                    "outer": outer,
                    "holes": holes,
                    "area": float(p.get("area_net") or abs(_area(_ring(p["outer"])))),
                }
            )

        out.update(
            count=int(doc["sheet"].get("count", 1)),
            sheet_area=float(doc["sheet"]["w"]) * float(doc["sheet"]["h"]),
            width=float(solve["w"]) - 2 * guard,
            height=float(solve["h"]) - 2 * guard,
            origin=(guard, guard),
        )
    else:
        raise ValueError(f"unknown job schema {schema!r}")

    return out


def write_ncb(job, path, a):
    angles, rows, rings, xy = [], [], [], []

    for i, p in enumerate(job["parts"]):
        values = p["angles"] or []
        rows.append(f"{p['qty']} 0 {len(angles)} {len(values)}")
        angles += values

        for hole, ring in [(0, p["outer"])] + [(1, r) for r in p["holes"]]:
            rings.append(f"{len(xy)} {len(ring)} {i} {hole}")
            xy += ring

    flags = (1 if a.smart else 0) | (2 if a.proxies else 0) | (int(a.flags) if a.flags else 0)
    sheets = min(a.sheets or job["count"], job["count"])
    lines = [
        "NCB1",
        f"{job['width']:.17g} {job['height']:.17g}",
        f"{sheets} {a.beam} {a.branch} {a.positions} {a.restarts} 1 {a.seed} {a.rotations} {flags}",
        f"{getattr(a, 'time_limit', 0) or 0:.17g} {a.scan_step:.17g} {a.scale:.17g}",
        f"{len(job['parts'])} {len(rings)} {len(xy)} {len(angles)}",
    ]
    lines += rows + rings + [f"{x:.17g} {y:.17g}" for x, y in xy] + [f"{v:.17g}" for v in angles]
    Path(path).write_text("\n".join(lines) + "\n", encoding="ascii")

    return sheets


def run(a):
    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    job = load(a.job, a.scale, cover=getattr(a, "cover_offsets", False))
    sheets = write_ncb(job, out / "input.ncb", a)
    env = dict(os.environ)

    for item in a.env or []:
        key, _, value = item.partition("=")
        env[key] = value

    started = time.perf_counter()
    proc = subprocess.run(
        [a.bin, str(out / "input.ncb"), str(out / "placements.csv")],
        capture_output=True,
        text=True,
        env=env,
    )
    wall = time.perf_counter() - started
    (out / "stdout.txt").write_text(proc.stdout + proc.stderr)
    row = {
        "job": Path(a.job).stem,
        "seed": a.seed,
        "restarts": a.restarts,
        "sheets_given": sheets,
        "wall_s": round(wall, 2),
    }

    if proc.returncode not in (0, 2):
        row.update(error=(proc.stderr.strip().splitlines() or ["?"])[-1], valid=False, placed=0)
        return row

    ids = [p["id"] for p in job["parts"]]
    placements, placed_area, used = [], 0.0, {}
    lines = (out / "placements.csv").read_text().splitlines()[1:]

    for line in lines:
        part, copy, sheet, mirrored, tx, ty, angle = line.split(",")
        part, copy, sheet = int(part), int(copy), int(sheet)
        rec = {
            "part": ids[part],
            "copy": copy,
            "sheet": sheet,
            "tx": float(tx) + job["origin"][0],
            "ty": float(ty) + job["origin"][1],
        }

        if job["schema"].startswith("opennest.job/"):
            rec["angle"] = float(angle)
        else:
            rec["angle_rad"] = float(angle)

        placements.append(rec)

        if sheet >= 0:
            placed_area += job["parts"][part]["area"]
            used[sheet] = used.get(sheet, 0.0) + job["parts"][part]["area"]

    if job["schema"].startswith("opennest.job/"):
        doc = {"schema": "opennest.result/1", "placements": placements}
    else:
        doc = {
            "schema": "opennest.bench3dm.placements/1",
            "engine": "nest_constructive_native",
            "instances": placements,
            "sheets_given": sheets,
            "n_sheets": len(used),
        }

    (out / "result.json").write_text(json.dumps(doc))
    verdict = subprocess.run(
        [
            sys.executable,
            "-I",
            a.validator,
            a.job,
            str(out / "result.json"),
            "--out",
            str(out / "verdict.json"),
            "--quiet",
        ],
        capture_output=True,
        text=True,
    )
    valid = verdict.returncode in (0, 3)
    total = sum(p["qty"] for p in job["parts"])
    placed = sum(1 for p in placements if p["sheet"] >= 0)
    fills = sorted(used.values())
    row.update(
        placed=placed,
        requested=total,
        sheets=len(used),
        valid=valid,
        util=round(placed_area / (len(used) * job["sheet_area"]), 4) if used else 0.0,
        placed_area_sheets=round(placed_area / job["sheet_area"], 4),
        min_sheet_fill=round(fills[0] / job["sheet_area"], 4) if fills else 0.0,
    )

    if not valid:
        row["validator"] = (verdict.stdout + verdict.stderr).strip()[-300:]

    if a.strict and not job["schema"].startswith("opennest.job/"):
        sys.path.insert(0, str(HERE))
        from validate_strict import validate_strict

        strict = validate_strict(job["doc"], doc, max_sheets=sheets)
        row["strict_geometry_ok"] = not (
            strict["clearance_violations"] or strict["margin_violations"] or strict["overlap_pairs"]
        )
        row["strict_min_gap"] = strict["min_pair_distance_mm_including_holes"]
        row["strict_min_margin"] = strict["min_margin_mm"]
        row["valid"] = row["valid"] and row["strict_geometry_ok"]

    for token in proc.stdout.split():
        key, _, value = token.partition("=")

        if key in ("iterations", "elapsed", "nfp_misses", "cpu"):
            row[key] = round(float(value), 2)

    (out / "row.json").write_text(json.dumps(row))

    return row


def gen(a):
    import importlib.util
    import random

    spec = importlib.util.spec_from_file_location("instances", a.instances_py)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    builder = module.CASES[a.case][0]
    job = builder(random.Random(f"opennest-{a.case}-{a.rng}"))
    Path(a.out).parent.mkdir(parents=True, exist_ok=True)
    Path(a.out).write_text(json.dumps(job))
    print(a.out, sum(p["qty"] for p in job["parts"]), "parts")


def sweep(a):
    plan = json.loads(Path(a.plan).read_text())
    base = vars(a).copy()

    def one(item):
        args = argparse.Namespace(**{**base, **plan.get("defaults", {}), **item})
        args.out = str(Path(a.out) / f"{Path(args.job).stem}_k{args.sheets or 0}_s{args.seed}")

        try:
            return run(args)
        except Exception as error:  # a crashed run is a failed run, not a missing row
            return {
                "job": Path(args.job).stem,
                "seed": args.seed,
                "valid": False,
                "placed": 0,
                "error": repr(error),
            }

    with ThreadPoolExecutor(max_workers=a.jobs) as pool:
        rows = list(pool.map(one, plan["runs"]))

    Path(a.out).mkdir(parents=True, exist_ok=True)

    with open(Path(a.out) / "rows.jsonl", "w") as stream:
        for row in rows:
            stream.write(json.dumps(row) + "\n")
            print(json.dumps(row))


def main():
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    sub = ap.add_subparsers(dest="cmd", required=True)
    g = sub.add_parser("gen")
    g.add_argument("--instances-py", required=True)
    g.add_argument("--case", required=True)
    g.add_argument("--rng", default="1")
    g.add_argument("--out", required=True)

    for name in ("run", "sweep"):
        r = sub.add_parser(name)
        r.add_argument("--bin", required=True)
        r.add_argument("--out", required=True)
        r.add_argument(
            "--validator", default=str(HERE.parent / "validation" / "layout_validator.py")
        )
        r.add_argument("--job")
        r.add_argument("--plan")
        r.add_argument("--jobs", type=int, default=2)

        for key, default in (
            ("seed", 100),
            ("restarts", 6),
            ("sheets", 0),
            ("beam", 3),
            ("branch", 4),
            ("positions", 6),
            ("rotations", 4),
            ("flags", 0),
        ):
            r.add_argument("--" + key, type=int, default=default)

        r.add_argument(
            "--time-limit",
            type=float,
            default=0,
            help="seconds for the solver; 0 (default) is the deterministic restart budget alone",
        )
        r.add_argument("--scan-step", type=float, default=20)
        r.add_argument("--scale", type=float, default=100000)
        r.add_argument("--smart", action="store_true")
        r.add_argument("--proxies", action="store_true")
        r.add_argument(
            "--strict", action="store_true", help="also run validate_strict.py (bench3dm instances)"
        )
        r.add_argument(
            "--cover-offsets",
            action="store_true",
            help="bench3dm instances: grow each prepared offset ring until it is half the clearance plus "
            "2/scale away from the part's evaluation outlines (needed when parts may touch exactly)",
        )
        r.add_argument("--env", action="append", help="KEY=VALUE for the solver process")

    a = ap.parse_args()

    if a.cmd == "gen":
        gen(a)
    elif a.cmd == "run":
        print(json.dumps(run(a)))
    else:
        sweep(a)


if __name__ == "__main__":
    main()
