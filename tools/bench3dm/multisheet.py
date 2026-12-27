"""Thin caller of the global multi-sheet search (np_nest_multi, src/cpp/collision/solver/multi_sheet.hpp).

  python multisheet.py --instance I.json --sheets 5 --warm incumbent/placements.json --iters 3000 \
      --legs 10 --seed 1 --out out/ms_run1 [--holes-mode 2] [--flags 1] [--env NP_MS_STRATEGY=0]

The search itself, its legs, the checkpoint (<out>/checkpoint.txt, written after every leg; re-running the
same command resumes from it), the warm start and the choice of the best valid layout are all native. This
script only loads the instance, makes ONE native call, validates the returned layout strictly on the source
outlines (validate_strict) and draws it. placements.json is written only for a strictly valid layout.
Outputs show customer geometry: keep them under tools/bench3dm/out (git-ignored).
"""

import argparse
import ctypes
import json
import os
import re
import sys
import time
from ctypes import POINTER
from ctypes import c_double
from ctypes import c_int
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import engines as E  # noqa: E402
from validate_strict import validate_strict  # noqa: E402

DEFAULT_DLL = HERE.parents[1] / "src" / "cpp" / "collision" / "build_ms" / "nest_physics.so"


def bind(lib):
    fn = lib.np_nest_multi
    a = list(lib.np_nest.argtypes)
    fn.argtypes = (
        a[:4]
        + [POINTER(c_int), POINTER(c_double), POINTER(c_double), POINTER(c_double)]
        + a[4:14]
        + [c_int, c_int, ctypes.c_char_p]
        + a[14:]
        + [POINTER(c_double), POINTER(c_double), POINTER(c_double), POINTER(c_int)]
    )
    fn.restype = c_int

    return fn


def solve_multi(lib, inputs, params, warm, flags, legs, checkpoint, cap_s):
    """warm: {(part, copy): (sheet, tx, ty, angle)}. Returns (result, state): the best valid layout and
    the state to continue from, both in the engines.solve_np result form."""
    fn = bind(lib)
    n = inputs.part_count
    ws = np.full(n, -1, dtype=np.int32)
    wx, wy, wa = np.zeros(n), np.zeros(n), np.zeros(n)

    for i, key in enumerate(inputs.copies):
        if key in warm:
            ws[i], wx[i], wy[i], wa[i] = warm[key]

    tx, ty, ang = np.zeros(n), np.zeros(n), np.zeros(n)
    sid, nsh = np.full(n, -1, dtype=np.int32), np.zeros(1, dtype=np.int32)
    stx, sty, sang, ssid = np.zeros(n), np.zeros(n), np.zeros(n), np.full(n, -1, dtype=np.int32)
    lib.np_cancel_reset()

    with E._CapTimer(cap_s, lib.np_cancel) as timer:
        t0 = time.perf_counter()
        rc = fn(
            n,
            E._pi(inputs.pvc),
            E._pd(inputs.pxy),
            E._pi(inputs.prot),
            E._pi(ws) if warm else None,
            E._pd(wx),
            E._pd(wy),
            E._pd(wa),
            inputs.sheet_count,
            E._pi(inputs.sovc),
            E._pd(inputs.soxy),
            E._pi(inputs.shc),
            E._pi(inputs.hvc),
            E._pd(inputs.hxy),
            E._pi(inputs.phc),
            E._pi(inputs.phvc),
            E._pd(inputs.phxy),
            ctypes.byref(params),
            int(flags),
            int(legs),
            str(checkpoint).encode() if checkpoint else None,
            E._pd(tx),
            E._pd(ty),
            E._pd(ang),
            E._pi(sid),
            E._pi(nsh),
            E._pd(stx),
            E._pd(sty),
            E._pd(sang),
            E._pi(ssid),
        )
        wall = time.perf_counter() - t0

    q = [c_int(-1) for _ in range(5)]
    clean = lib.np_last_quality(*[ctypes.byref(x) for x in q])
    rounds = int(lib.np_progress())
    lib.np_cancel_reset()
    quality = dict(
        zip(["overlap_pairs", "oob", "unplaced", "cancelled", "demoted"], [x.value for x in q])
    )
    quality["clean"] = int(clean)
    res = {
        "rc": int(rc),
        "ok": rc == 0,
        "wall_s": wall,
        "tx": tx,
        "ty": ty,
        "angle_rad": ang,
        "sheet": sid,
        "n_sheets": int(nsh[0]),
        "quality": quality,
        "rounds": rounds,
        "cancelled": bool(timer.fired or quality["cancelled"] == 1),
    }
    state = dict(res, tx=stx, ty=sty, angle_rad=sang, sheet=ssid)

    return res, state


def warm_from_doc(doc):
    return {
        (int(i["part"]), int(i.get("copy", 0))): (
            int(i["sheet"]),
            float(i["tx"]),
            float(i["ty"]),
            float(i["angle_rad"]),
        )
        for i in doc.get("instances", [])
        if int(i.get("sheet", -1)) >= 0
    }


def placed_only(doc):
    d = dict(doc)
    d["instances"] = [i for i in doc["instances"] if i["sheet"] >= 0]

    return d


def strict_ok(m):
    return (
        not (m["clearance_violations"] or m["margin_violations"] or m["overlap_pairs"])
        and m["sheet_limit_passed"]
    )


def part_areas(instance):
    from shapely.geometry import Polygon

    return {
        int(p["id"]): Polygon(p["solve"]["outer"], p["solve"].get("holes") or []).area
        for p in instance["parts"]
    }


def parse_trace(log_text):
    out = []

    for m in re.finditer(
        r"\[ms\] chain (\d+) round=(\d+) t=([\d.]+) relax=(\d+) loss=([\d.eE+-]+) best=([\d.eE+-]+) partial=(-?\d+) move=(\S+)",
        log_text,
    ):
        out.append(
            {
                "chain": int(m[1]),
                "round": int(m[2]),
                "t": float(m[3]),
                "loss": float(m[5]),
                "best": float(m[6]),
                "partial": int(m[7]),
                "move": m[8],
            }
        )

    return out


def utilisation(instance, doc):
    from shapely.geometry import Polygon

    ss = instance["solve_sheet"]
    area = {
        int(p["id"]): Polygon(p["solve"]["outer"], p["solve"].get("holes") or []).area
        for p in instance["parts"]
    }
    u = {}

    for i in doc["instances"]:
        if i["sheet"] >= 0:
            u[i["sheet"]] = u.get(i["sheet"], 0.0) + area[i["part"]] / (ss["w"] * ss["h"])

    return [round(u[s], 4) for s in sorted(u)]


def main(argv=None):
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    ap.add_argument("--instance", required=True)
    ap.add_argument("--sheets", type=int, required=True)
    ap.add_argument("--warm", help="placements.json of an incumbent (optional; cold start without)")
    ap.add_argument("--out", required=True)
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--iters", type=int, default=0, help="rounds per leg and chain (deterministic)")
    ap.add_argument("--secs", type=float, default=0.0, help="seconds per leg (wall clock mode)")
    ap.add_argument("--legs", type=int, default=1)
    ap.add_argument("--cap", type=float, default=0.0, help="outer wall cap per leg (0 = none)")
    ap.add_argument(
        "--holes-mode",
        type=int,
        default=2,
        help="2 = small parts ride in part cut-outs; 0 = cut-outs unused",
    )
    ap.add_argument("--rotations", type=int, default=3600)
    ap.add_argument("--poles", type=int, default=48)
    ap.add_argument("--dll", default=str(DEFAULT_DLL))
    ap.add_argument("--env", action="append", default=[], help="NAME=VALUE for the native solver")
    ap.add_argument(
        "--flags",
        type=int,
        default=0,
        help="state a leg hands on: 0 = least-loss layout (squeeze: narrowest overlap-free one), 1 = the layout with the largest valid subset",
    )
    ap.add_argument("--no-viz", action="store_true")
    a = ap.parse_args(argv)

    if (a.iters > 0) == (a.secs > 0):
        ap.error("give exactly one of --iters / --secs")

    for kv in a.env:
        k, v = kv.split("=", 1)
        os.environ[k] = v

    os.environ.setdefault("NP_MS_VERBOSE", "1")
    os.environ.setdefault("NP_MS_THREADS", "1")  # threads are opt-in: the machine is shared
    os.environ.setdefault("NP_WORKERS", "1")
    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    instance = json.loads(Path(a.instance).read_text(encoding="utf-8"))
    cfg = {"name": "np_multi", "engine": E.ENGINE_NP, "sheets": a.sheets}
    inputs = E.flatten_np(instance, cfg)
    areas = part_areas(instance)
    sheet_area = instance["solve_sheet"]["w"] * instance["solve_sheet"]["h"]
    params = E.params_struct(
        E.ENGINE_NP,
        {
            "num_rotations": a.rotations,
            "spacing": 0.0,
            "simplify_tolerance": 0.0,
            "seed": a.seed,
            "time_budget_secs": a.secs,
            "iter_budget": a.iters,
            "iter_mode": 1 if a.iters > 0 else 0,
            "max_sheets": a.sheets,
            "n_starts": 1,
            "part_holes_mode": a.holes_mode,
            "pole_max": a.poles,
            "final_compact": 0,
            "fit_mode": 0,
        },
    )
    dll = {"path": str(Path(a.dll).resolve()), "sha256": E.sha256_file(a.dll)}
    lib = E.load_np(dll["path"])

    warm = warm_from_doc(json.loads(Path(a.warm).read_text(encoding="utf-8"))) if a.warm else {}
    log_path = out / "native.log"
    sys.stdout.flush()
    sys.stderr.flush()
    fd_save = os.dup(2)

    with open(log_path, "ab") as lf:
        lf.write(f"=== call seed {a.seed} legs {a.legs} ===\n".encode())
        lf.flush()
        os.dup2(lf.fileno(), 2)

        try:
            res, st = solve_multi(
                lib, inputs, params, warm, a.flags, a.legs, out / "checkpoint.txt", a.cap
            )
        finally:
            os.dup2(fd_save, 2)
            os.close(fd_save)

    full = E.to_placements(E.ENGINE_NP, a.instance, cfg, a.seed, dll, inputs, res, params)
    doc = placed_only(full)
    sdoc = E.to_placements(E.ENGINE_NP, a.instance, cfg, a.seed, dll, inputs, st, params)
    (out / "resume_state.json").write_text(json.dumps(sdoc, indent=1))
    m = validate_strict(instance, doc, max_sheets=a.sheets)
    ok = strict_ok(m)
    solved = ok and res["rc"] == 0 and m["placed"] == m["total"]
    (out / "strict_metrics.json").write_text(json.dumps(m, indent=1))

    if ok:
        # every copy is recorded, the missing ones with sheet -1, so an independent validator can
        # tell "valid but incomplete" from "a part was forgotten"
        (out / "placements.json").write_text(json.dumps(full, indent=1))
    else:
        (out / "rejected_by_strict.json").write_text(json.dumps(doc, indent=1))

    log_text = log_path.read_text(errors="replace")
    (out / "trace.json").write_text(json.dumps(parse_trace(log_text)))
    summary = {
        "rc": res["rc"],
        "solved": solved,
        "strict_valid": ok,
        "placed": m["placed"],
        "total": m["total"],
        "n_sheets": m["n_sheets"],
        "placed_area_sheets": round(
            sum(areas[int(i["part"])] for i in doc["instances"]) / sheet_area, 4
        ),
        "util": utilisation(instance, doc),
        "min_gap": m["min_pair_distance_mm_including_holes"],
        "min_margin": m["min_margin_mm"],
        "wall_s": round(res["wall_s"], 1),
        "rounds_last_leg": res["rounds"],
        "quality": res["quality"],
        "seed": a.seed,
        "legs": a.legs,
        "argv": sys.argv[1:] if argv is None else list(argv),
    }
    (out / "summary.json").write_text(json.dumps(summary, indent=1))
    print(
        f"[multisheet] RESULT placed={m['placed']}/{m['total']} sheets={m['n_sheets']} strict_valid={ok} solved={solved} "
        f"area={summary['placed_area_sheets']} min_gap={summary['min_gap']} min_margin={summary['min_margin']} "
        f"util={summary['util']} wall={res['wall_s']:.1f}s",
        flush=True,
    )

    if not a.no_viz:
        import multisheet_viz as V

        V.png(instance, sdoc, out / "resume_state.png", f"{out.name} state to continue from")
        V.png(instance, doc, out / "best_valid.png", f"{out.name} best valid")

    return 0 if solved else 1


if __name__ == "__main__":
    raise SystemExit(main())
