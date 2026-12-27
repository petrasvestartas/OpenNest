"""Seeded synthetic instances with a KNOWN k-sheet solution, and a generalisation benchmark on them for the
global multi-sheet search (np_nest_multi) against the existing global bin pack (fit_mode 2).

    python multisheet_synth.py --out out/ms_synth --sheets 3 --parts 24 --fill 0.94 \
        --inst-seeds 1,2 --seeds 1,2,3 --iters 1500

Generator: every solve sheet is cut by random guillotine cuts into cells; a cell becomes a rectangle, an
L shape, a clipped rectangle or two right triangles, scaled by `fill` about the cell centre. Those are the
SOLVE outlines (clearance/2 already included), so the cells themselves are a valid layout on `sheets`
sheets and `fill` sets how much slack the instance has. Rotation is free.

For each instance and solver seed, at an equal iteration budget: multi-sheet cold start with both
strategies at exactly `sheets` sheets (solved = all parts, strictly valid), and fit_mode 2 with up to
`sheets + 2` sheets (sheets it needed). Results: <out>/results.tsv and summary.txt (best / median / worst).
Everything here is generated; it holds no customer geometry.
"""

import argparse
import json
import os
import random
import statistics
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import engines as E  # noqa: E402
import multisheet as M  # noqa: E402
from shapely import affinity  # noqa: E402
from shapely.geometry import Polygon  # noqa: E402
from shapely.geometry.polygon import orient  # noqa: E402
from validate_strict import validate_strict  # noqa: E402


def _ring(coords):
    pts = [[float(x), float(y)] for x, y in coords]
    return pts[:-1] if pts and pts[0] == pts[-1] else pts


def _cells(rng, w, h, n):
    cells = [(0.0, 0.0, w, h)]

    while len(cells) < n:
        cells.sort(key=lambda c: (c[2] - c[0]) * (c[3] - c[1]))
        x0, y0, x1, y1 = cells.pop()  # split the largest cell across its longer side
        t = rng.uniform(0.3, 0.7)

        if x1 - x0 >= y1 - y0:
            xm = x0 + t * (x1 - x0)
            cells += [(x0, y0, xm, y1), (xm, y0, x1, y1)]
        else:
            ym = y0 + t * (y1 - y0)
            cells += [(x0, y0, x1, ym), (x0, ym, x1, y1)]

    return cells


def _shapes(rng, cell):
    x0, y0, x1, y1 = cell
    w, h = x1 - x0, y1 - y0
    kind = rng.choice(["rect", "L", "clip", "tri"])

    if kind == "rect":
        return [[(x0, y0), (x1, y0), (x1, y1), (x0, y1)]]

    if kind == "L":
        a, b = rng.uniform(0.3, 0.6) * w, rng.uniform(0.3, 0.6) * h
        return [[(x0, y0), (x1, y0), (x1, y1 - b), (x1 - a, y1 - b), (x1 - a, y1), (x0, y1)]]

    if kind == "clip":
        a, b = rng.uniform(0.2, 0.6) * w, rng.uniform(0.2, 0.6) * h
        return [[(x0, y0), (x1, y0), (x1, y1 - b), (x1 - a, y1), (x0, y1)]]

    return [[(x0, y0), (x1, y0), (x0, y1)], [(x1, y0), (x1, y1), (x0, y1)]]


def make_instance(
    seed, sheets, n_parts, fill, sheet_w=3000.0, sheet_h=1500.0, margin=15.0, clearance=10.0
):
    rng = random.Random(seed)
    inset = margin - clearance / 2.0
    sw, sh = sheet_w - 2 * inset, sheet_h - 2 * inset
    parts, known = [], []
    per = max(2, n_parts // sheets)

    for s in range(sheets):
        for cell in _cells(rng, sw, sh, per):
            for ring in _shapes(rng, cell):
                solve0 = Polygon(ring)
                c = solve0.centroid
                solve0 = affinity.scale(solve0, fill, fill, origin=(c.x, c.y))
                true = solve0.buffer(-clearance / 2.0, join_style="mitre")

                if true.is_empty or true.geom_type != "Polygon" or true.area < 400.0:
                    continue

                true = orient(true, sign=1.0)
                ox, oy = true.exterior.coords[0]
                true = affinity.translate(true, -ox, -oy)
                grown = orient(true.buffer(clearance / 2.0, join_style="mitre"), sign=1.0)
                pid = len(parts)
                parts.append(
                    {
                        "id": pid,
                        "name": f"S{pid:03d}",
                        "guids": [],
                        "layer": "synthetic",
                        "qty": 1,
                        "rotations": 0,
                        "local_origin": [0.0, 0.0],
                        "outer": _ring(true.exterior.coords),
                        "holes": [],
                        "area_net": true.area,
                        "area_nesting": grown.area,
                        "solve": {
                            "outer": _ring(grown.exterior.coords),
                            "holes": [],
                            "dropped_holes": 0,
                        },
                    }
                )
                known.append(
                    {"part": pid, "copy": 0, "sheet": s, "tx": ox, "ty": oy, "angle_rad": 0.0}
                )

    inst = {
        "schema": E.INSTANCE_SCHEMA,
        "units": "mm",
        "source": {
            "generator": f"multisheet_synth.py seed={seed} sheets={sheets} parts={n_parts} fill={fill}"
        },
        "sampling": {},
        "sheet": {
            "w": sheet_w,
            "h": sheet_h,
            "count": sheets + 2,
            "world_origin": [0.0, 0.0],
            "pitch_y": sheet_h + 100.0,
        },
        "margin": margin,
        "clearance": clearance,
        "solve_sheet": {"w": sw, "h": sh, "inset": inset},
        "parts": parts,
    }
    util = sum(p["area_nesting"] for p in parts) / (sheets * sw * sh)

    return inst, known, util


def run_fit2(lib, instance, inst_path, sheets, seed, iters, dll):
    cfg = {"name": "np_fit2", "engine": E.ENGINE_NP, "sheets": sheets + 2}
    inputs = E.flatten_np(instance, cfg)
    params = E.params_struct(
        E.ENGINE_NP,
        {
            "num_rotations": 3600,
            "spacing": 0.0,
            "simplify_tolerance": 0.0,
            "seed": seed,
            "time_budget_secs": 0.0,
            "iter_budget": iters,
            "iter_mode": 1,
            "max_sheets": sheets + 2,
            "n_starts": 1,
            "part_holes_mode": 0,
            "pole_max": 48,
            "final_compact": 0,
            "fit_mode": 2,
        },
    )
    res = E.solve_np(lib, inputs, params, 0.0)
    doc = E.to_placements(E.ENGINE_NP, str(inst_path), cfg, seed, dll, inputs, res, params)
    doc = M.placed_only(doc)
    m = validate_strict(instance, doc, max_sheets=sheets + 2)

    return {
        "placed": m["placed"],
        "total": m["total"],
        "n_sheets": m["n_sheets"],
        "strict": M.strict_ok(m),
        "wall_s": res["wall_s"],
    }


METHODS = ("squeeze", "squeeze_kick", "insert", "fit2")  # squeeze_kick: NP_MS_SCHED=1


def main(argv=None):
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    ap.add_argument("--out", required=True)
    ap.add_argument("--sheets", type=int, default=3)
    ap.add_argument("--parts", type=int, default=24)
    ap.add_argument("--fill", type=float, default=0.94)
    ap.add_argument("--inst-seeds", default="1,2")
    ap.add_argument("--seeds", default="1,2,3")
    ap.add_argument("--iters", type=int, default=1500)
    ap.add_argument("--dll", default=str(M.DEFAULT_DLL))
    ap.add_argument(
        "--skip", default="", help="comma list of methods to skip: squeeze,squeeze_kick,insert,fit2"
    )
    a = ap.parse_args(argv)
    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    skip = set(x for x in a.skip.split(",") if x)
    dll = {"path": str(Path(a.dll).resolve()), "sha256": E.sha256_file(a.dll)}

    for name in (
        "NP_WORKERS",
        "NP_WARM_WORKERS",
        "NP_MS_THREADS",
    ):  # one thread per run, all methods alike
        os.environ.setdefault(name, "1")

    lib = E.load_np(dll["path"])
    tsv = out / "results.tsv"
    done = set()

    if tsv.exists():  # resume: keep complete rows
        rows = [line.rstrip("\n").split("\t") for line in tsv.read_text().splitlines()[1:]]
        rows = [r for r in rows if len(r) == 10]
        done = {(r[0], r[2], r[3]) for r in rows}
        tsv.write_text("\t".join(HEAD) + "\n" + "".join("\t".join(r) + "\n" for r in rows))
    else:
        tsv.write_text("\t".join(HEAD) + "\n")

    for iseed in [int(x) for x in a.inst_seeds.split(",")]:
        inst, known, util = make_instance(iseed, a.sheets, a.parts, a.fill)
        idir = out / f"inst_{iseed}"
        idir.mkdir(exist_ok=True)
        ipath = idir / "instance.json"
        ipath.write_text(json.dumps(inst))
        kdoc = {"schema": "opennest.bench3dm.placements/1", "instances": known}
        km = validate_strict(inst, kdoc, max_sheets=a.sheets)
        print(
            f"[synth] instance {iseed}: {len(inst['parts'])} parts, known layout on {a.sheets} sheets strict-valid={M.strict_ok(km)}, mean utilisation {util:.3f}",
            flush=True,
        )

        for seed in [int(x) for x in a.seeds.split(",")]:
            for method in METHODS:
                if method in skip or (str(iseed), method, str(seed)) in done:
                    continue

                t0 = time.perf_counter()

                if method == "fit2":
                    r = run_fit2(lib, inst, ipath, a.sheets, seed, a.iters, dll)
                    row = [
                        r["placed"],
                        r["n_sheets"],
                        int(
                            r["strict"] and r["placed"] == r["total"] and r["n_sheets"] <= a.sheets
                        ),
                    ]
                else:
                    rdir = idir / f"{method}_s{seed}"
                    os.environ["NP_MS_STRATEGY"] = "0" if method == "insert" else "1"
                    os.environ["NP_MS_SCHED"] = "1" if method == "squeeze_kick" else "0"
                    os.environ["NP_MS_VERBOSE"] = "0"
                    rc = M.main(
                        [
                            "--instance",
                            str(ipath),
                            "--sheets",
                            str(a.sheets),
                            "--iters",
                            str(a.iters),
                            "--seed",
                            str(seed),
                            "--holes-mode",
                            "0",
                            "--out",
                            str(rdir),
                            "--no-viz",
                            "--dll",
                            a.dll,
                        ]
                    )
                    placed = json.loads((rdir / "summary.json").read_text())["placed"]
                    row = [placed, a.sheets, int(rc == 0)]

                wall = time.perf_counter() - t0

                with tsv.open("a") as f:
                    f.write(
                        "\t".join(
                            str(x)
                            for x in [
                                iseed,
                                len(inst["parts"]),
                                method,
                                seed,
                                a.iters,
                                f"{util:.4f}",
                            ]
                            + row
                            + [f"{wall:.1f}"]
                        )
                        + "\n"
                    )

                print(
                    f"[synth] inst {iseed} {method} seed {seed}: placed {row[0]}/{len(inst['parts'])} sheets {row[1]} solved_on_k={row[2]} {wall:.1f}s",
                    flush=True,
                )

    rows = [line.split("\t") for line in tsv.read_text().splitlines()[1:]]
    lines = []

    for method in METHODS:
        rs = [r for r in rows if r[2] == method]

        if not rs:
            continue

        unplaced = sorted(int(r[1]) - int(r[6]) for r in rs)
        sheets = sorted(int(r[7]) for r in rs)
        lines.append(
            f"{method}: runs {len(rs)}, solved on k sheets {sum(int(r[8]) for r in rs)}/{len(rs)}, unplaced best/median/worst "
            f"{unplaced[0]}/{statistics.median(unplaced)}/{unplaced[-1]}, sheets used best/median/worst "
            f"{sheets[0]}/{statistics.median(sheets)}/{sheets[-1]}, mean wall {statistics.mean(float(r[9]) for r in rs):.1f}s"
        )

    (out / "summary.txt").write_text("\n".join(lines) + "\n")
    print("\n".join(lines))

    return 0


HEAD = [
    "inst_seed",
    "n_parts",
    "method",
    "seed",
    "iters",
    "known_util",
    "placed",
    "sheets",
    "solved_on_k",
    "wall_s",
]

if __name__ == "__main__":
    raise SystemExit(main())
