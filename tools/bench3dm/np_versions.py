"""Quality and CPU time of several builds of the collision solver on one fixed public set of jobs.

    python np_versions.py jobs OUT_DIR --sparrow <sparrow>/data/input      write the jobs (public or generated)
    python np_versions.py run LIB JOB.json SEED ROUNDS OUT.jsonl           one np_nest call + independent check
    python np_versions.py matrix OUT.jsonl --libs a.so b.so --jobs DIR --seeds 1 2 3 --rounds 4000
    python np_versions.py report OUT.jsonl [...]                           table, and where the last build is worse

Build each version from `git archive <ref> src/cpp/collision src/cpp/core` into its own folder
(`g++ -std=c++20 -O3 -fPIC -shared -pthread nest_physics_capi.cpp`), never by a checkout. A library whose file
name starts with `bc2ea14` is called with the interface of June 2026 (no rotation limits per part).

Same work for every build: the same nominal rounds, the same seed, and the same number of workers. Old builds
take the number of workers from the number of cores only, so preload a small library that makes
`std::thread::hardware_concurrency()` answer 2 (`matrix --preload`; Linux, GCC), and NP_WORKERS=2 is set as well:

    // hc.cpp:  g++ -O1 -shared -fPIC hc.cpp -o hc.so
    extern "C" unsigned _ZNSt6thread20hardware_concurrencyEv() { return 2; }

CPU time is the measure, not wall time. Every run is its own process.

The check uses shapely on the ORIGINAL outlines and the returned transforms: parts inside their sheet and outside
its holes, no overlap, the distance kept, rotation limits kept. Nothing is taken from the solver's own report.
Distances are applied as every interface does it: the parts are offset by half the distance before the call.
"""

import argparse
import ctypes
import json
import math
import os
import random
import resource
import statistics as st
import subprocess
import sys
import time
from collections import defaultdict
from pathlib import Path


def write_jobs(OUT, SP):
    OUT.mkdir(parents=True, exist_ok=True)

    def rect(w, h, x=0.0, y=0.0):
        return [[x, y], [x + w, y], [x + w, y + h], [x, y + h]]

    def scale(ring, s):
        return [[x * s, y * s] for x, y in ring]

    def ngon(r, n, ph=0.0):
        return [
            [r * math.cos(ph + 2 * math.pi * k / n), r * math.sin(ph + 2 * math.pi * k / n)]
            for k in range(n)
        ]

    def lshape(a, b, t):
        return [[0, 0], [a, 0], [a, t], [t, t], [t, b], [0, b]]

    def tshape(a, b, t):
        return [
            [0, 0],
            [a, 0],
            [a, t],
            [(a + t) / 2, t],
            [(a + t) / 2, b],
            [(a - t) / 2, b],
            [(a - t) / 2, t],
            [0, t],
        ]

    def arc_strip(r, w, deg, n=14):
        a = math.radians(deg)
        o = [[(r + w) * math.cos(a * k / n), (r + w) * math.sin(a * k / n)] for k in range(n + 1)]
        i = [[r * math.cos(a * k / n), r * math.sin(a * k / n)] for k in range(n, -1, -1)]

        return o + i

    def save(name, parts, sheets, **kw):
        job = dict(
            name=name,
            parts=parts,
            sheets=sheets,
            fit_mode=0,
            spacing=0.0,
            part_holes_mode=0,
            num_rotations=32,
            group=kw.pop("group", "gen"),
        )
        job.update(kw)
        (OUT / f"{name}.json").write_text(json.dumps(job))

    def P(outer, rot=0, holes=None):
        return dict(outer=outer, rot=rot, holes=holes or [])

    def S(outer, holes=None):
        return dict(outer=outer, holes=holes or [])

    def sparrow(inst):
        d = json.loads((SP / f"{inst}.json").read_text())
        parts = []

        for it in d["items"]:
            pts = it["shape"]["data"]

            if pts[0] == pts[-1]:
                pts = pts[:-1]

            rot = (it.get("orientation") or {}).get("rotation") or {"mode": "continuous"}
            n = {"continuous": 0, "fixed": 1, "none": 1}.get(rot["mode"])

            if n is None:
                n = len(rot["angles"])

            parts += [P(pts, n) for _ in range(it["demand"])]

        return parts, d["strip_height"]

    def area(r):
        return (
            abs(
                sum(
                    r[i][0] * r[(i + 1) % len(r)][1] - r[(i + 1) % len(r)][0] * r[i][1]
                    for i in range(len(r))
                )
            )
            / 2
        )

    # 1. public strip packing, as tools/bench3dm/bench.py builds it: one wide sheet, fit mode 1
    for inst in [
        "fu",
        "jakobs1",
        "albano",
        "dagli",
        "mao",
        "marques",
        "trousers",
        "swim",
        "shirts",
    ]:
        parts, h = sparrow(inst)
        a = sum(area(p["outer"]) for p in parts)
        w = 3.0 * a / h + 2.0 * max(math.dist(p["outer"][0], q) for p in parts for q in p["outer"])
        nrot = max(p["rot"] for p in parts) or 32
        save(
            f"strip_{inst}",
            parts,
            [S(rect(w, h))],
            fit_mode=1,
            num_rotations=nrot,
            group="strip",
            strip=True,
        )

    # the same strips with free rotation: the only fair comparison with June 2026, which had no
    # rotation limits
    for inst in ["albano", "trousers", "swim", "shirts"]:
        parts, h = sparrow(inst)
        parts = [dict(p, rot=0) for p in parts]
        a = sum(area(p["outer"]) for p in parts)
        w = 3.0 * a / h + 2.0 * max(math.dist(p["outer"][0], q) for p in parts for q in p["outer"])
        save(f"stripfree_{inst}", parts, [S(rect(w, h))], fit_mode=1, group="strip", strip=True)

    # the same public parts on real sheets (fewest sheets): sheet = strip height x 0.45 of the
    # strip-area length
    for inst, frac in [("shirts", 0.45), ("trousers", 0.40), ("dagli", 0.45)]:
        parts, h = sparrow(inst)
        a = sum(area(p["outer"]) for p in parts)
        nrot = max(p["rot"] for p in parts) or 32
        save(
            f"sheets_{inst}",
            parts,
            [S(rect(frac * a / h * 1.2, h)) for _ in range(5)],
            num_rotations=nrot,
            group="sheets",
        )

    rnd = random.Random(20261223)

    def mixed(n, s=1.0):
        out = []

        for k in range(n):
            t = k % 6
            a = rnd.uniform(60, 220) * s
            b = rnd.uniform(40, 160) * s

            if t == 0:
                out.append(P(rect(a, b)))
            elif t == 1:
                out.append(P(lshape(a, b, min(a, b) * 0.35)))
            elif t == 2:
                out.append(P(tshape(a, b, min(a, b) * 0.3)))
            elif t == 3:
                out.append(P(ngon(a / 2, rnd.choice([3, 5, 6, 8]))))
            elif t == 4:
                out.append(P(arc_strip(a, b * 0.25, rnd.uniform(60, 150))))
            else:
                out.append(P([[0, 0], [a, 0], [a * 0.8, b], [a * 0.2, b * 0.7]]))

        return out

    m24 = mixed(24)
    SH = rect(1000, 600)

    # 2. every Fit mode on the same job, several sheets
    for fm in (0, 1, 2, 3):
        save(f"fit{fm}_mixed24", m24, [S(SH) for _ in range(4)], fit_mode=fm, group="fit")

    # 3. distance 0 and 6 (parts are offset by half before the call, as every interface does)
    save("dist6_mixed24", m24, [S(SH) for _ in range(5)], spacing=6.0, group="dist")
    # 4. rotation limits: fixed, 2, 4 per part mixed with free
    lim = [dict(p, rot=[1, 2, 4, 0][i % 4]) for i, p in enumerate(mixed(24))]
    save("rotlimits_mixed24", lim, [S(SH) for _ in range(4)], group="rot")
    save(
        "rot1_all_mixed24",
        [dict(p, rot=1) for p in m24],
        [S(SH) for _ in range(4)],
        num_rotations=1,
        group="rot",
    )
    # 5. sheet holes, part holes (holes of parts get filled)
    save(
        "sheetholes_mixed24",
        m24,
        [
            S(
                SH,
                [
                    rect(180, 140, 300, 220),
                    ngon(70, 12) and [[x + 760, y + 300] for x, y in ngon(70, 12)],
                ],
            )
            for _ in range(5)
        ],
        group="holes",
    )
    frames = [P(rect(300, 240), 0, [rect(230, 170, 35, 35)]) for _ in range(4)] + [
        P(rect(rnd.uniform(40, 100), rnd.uniform(30, 70))) for _ in range(20)
    ]
    save(
        "partholes_fill",
        frames,
        [S(rect(700, 560)) for _ in range(4)],
        part_holes_mode=1,
        group="holes",
    )
    # 6. exact fit: 12 rectangles 250 x 200 fill a 1000 x 600 sheet with nothing left over
    save(
        "exact_rect12",
        [P(rect(250, 200)) for _ in range(12)],
        [S(SH) for _ in range(2)],
        num_rotations=4,
        group="exact",
    )
    save(
        "exact_rect12_fixed",
        [P(rect(250, 200), 1) for _ in range(12)],
        [S(SH) for _ in range(2)],
        num_rotations=1,
        group="exact",
    )
    # 7. metres and inches: the same job in other units
    save(
        "metres_mixed24",
        [dict(p, outer=scale(p["outer"], 0.001)) for p in m24],
        [S(scale(SH, 0.001)) for _ in range(4)],
        group="units",
        unit=0.001,
    )
    save(
        "inches_mixed24",
        [dict(p, outer=scale(p["outer"], 1 / 25.4)) for p in m24],
        [S(scale(SH, 1 / 25.4)) for _ in range(4)],
        group="units",
        unit=1 / 25.4,
    )
    # 8. irregular sheets (L shaped) and sheets of two sizes
    # The engine reads only the bounding box of a sheet outline; what is missing from the box is
    # sent as a keep-out, as the interfaces do. So the L is the rectangle with its upper right
    # corner (450 x 250) closed.
    LS = S(SH, [rect(450, 250, 550, 350)])
    save("irregular_L_mixed24", m24, [LS for _ in range(5)], group="irregular")
    save(
        "twosizes_mixed24",
        m24,
        [
            S(rect(1000, 600)),
            S(rect(700, 500)),
            S(rect(1000, 600)),
            S(rect(700, 500)),
            S(rect(1000, 600)),
        ],
        group="irregular",
    )
    # 9. group and fill: large plates with small parts
    plates = [P(rect(rnd.uniform(380, 520), rnd.uniform(250, 330))) for _ in range(6)] + mixed(
        18, 0.6
    )

    for fm in (0, 3):
        save(f"plates_fit{fm}", plates, [S(SH) for _ in range(5)], fit_mode=fm, group="group")

    # 10. many parts: 240 small parts of 12 kinds on sheets
    kinds = mixed(12, 0.45)
    save(
        "many240",
        [kinds[i % 12] for i in range(240)],
        [S(SH) for _ in range(6)],
        group="many",
        rounds_scale=0.25,
    )
    # 11. the data of examples/downloads 01_collision
    save(
        "example01",
        [P(rect(30, 12)), P(rect(20, 20)), P(rect(40, 8)), P([[0, 0], [24, 0], [0, 24]])],
        [S(rect(150, 150))],
        num_rotations=16,
        group="example",
    )
    # 12. the same kinds of job with more parts than one sheet holds (an own random stream: the jobs
    #     above stay as they are)
    rnd.seed(20261224)
    m80 = mixed(80)

    for fm in (0, 2, 3):
        save(f"fit{fm}_mixed80", m80, [S(SH) for _ in range(5)], fit_mode=fm, group="hard")

    m50 = mixed(50)
    save("dist6_mixed50", m50, [S(SH) for _ in range(5)], spacing=6.0, group="hard")
    save(
        "rotlimits_mixed50",
        [dict(p, rot=[1, 2, 4, 0][i % 4]) for i, p in enumerate(m50)],
        [S(SH) for _ in range(5)],
        group="hard",
    )
    save(
        "sheetholes_mixed50",
        m50,
        [
            S(SH, [rect(180, 140, 300, 220), [[x + 760, y + 300] for x, y in ngon(70, 12)]])
            for _ in range(5)
        ],
        group="hard",
    )
    save("irregular_L_mixed50", m50, [LS for _ in range(6)], group="hard")
    save(
        "twosizes_mixed50",
        m50,
        [
            S(rect(1000, 600)),
            S(rect(700, 500)),
            S(rect(1000, 600)),
            S(rect(700, 500)),
            S(rect(1000, 600)),
        ],
        group="hard",
    )
    print(len(list(OUT.glob("*.json"))), "jobs")


def run_one(lib_path, job_path, seed, rounds, out):
    from shapely import affinity
    from shapely.geometry import Point
    from shapely.geometry import Polygon
    from shapely.strtree import STRtree

    job = json.loads(Path(job_path).read_text())
    ver = Path(lib_path).stem
    old_sig = ver.startswith(
        "bc2ea14"
    )  # June: np_nest has no part_rotations argument, NpParams has no n_threads
    rounds = max(1, int(rounds * job.get("rounds_scale", 1.0)))

    class NpParams(ctypes.Structure):
        _fields_ = [
            ("num_rotations", ctypes.c_int),
            ("spacing", ctypes.c_double),
            ("simplify_tolerance", ctypes.c_double),
            ("seed", ctypes.c_int),
            ("time_budget_secs", ctypes.c_double),
            ("iter_budget", ctypes.c_longlong),
            ("iter_mode", ctypes.c_int),
            ("max_sheets", ctypes.c_int),
            ("n_starts", ctypes.c_int),
            ("part_holes_mode", ctypes.c_int),
            ("pole_max", ctypes.c_int),
            ("final_compact", ctypes.c_int),
            ("fit_mode", ctypes.c_int),
            ("n_threads", ctypes.c_int),
        ]

    d = job["spacing"]

    def solve_poly(p):
        q = Polygon(p["outer"], p["holes"])

        if d > 0:
            q = q.buffer(d / 2, quad_segs=6)  # round joins: the exact clearance region

        return q

    orig = [Polygon(p["outer"], p["holes"]) for p in job["parts"]]
    solve = [solve_poly(p) for p in job["parts"]]

    def ring(r):
        return [list(c) for c in list(r.coords)[:-1]]

    n = len(orig)
    ns_in = len(job["sheets"])

    def ints(v):
        return (ctypes.c_int * max(1, len(v)))(*v)

    def dbls(v):
        return (ctypes.c_double * max(1, len(v)))(*v)

    def flat(rings):
        return [c for r in rings for q in r for c in q]

    outers = [ring(q.exterior) for q in solve]
    pholes = [[ring(h) for h in q.interiors] for q in solve]
    souter = [s["outer"] for s in job["sheets"]]
    sholes = [s["holes"] for s in job["sheets"]]
    rots = [p["rot"] for p in job["parts"]]
    pr = NpParams(
        num_rotations=job["num_rotations"],
        seed=seed,
        iter_budget=rounds,
        iter_mode=1,
        max_sheets=ns_in,
        n_starts=1,
        part_holes_mode=job["part_holes_mode"],
        pole_max=0,
        final_compact=1,
        fit_mode=job["fit_mode"],
        n_threads=0,
    )
    tx, ty, ang = (dbls([0.0] * n) for _ in range(3))
    sid, nsh = ints([-1] * n), ints([0])
    lib = ctypes.CDLL(lib_path)
    lib.np_progress.restype = ctypes.c_longlong
    any_ph = any(pholes)
    args = [n, ints([len(o) for o in outers]), dbls(flat(outers))]

    if not old_sig:
        args.append(ints(rots))

    args += [
        ns_in,
        ints([len(o) for o in souter]),
        dbls(flat(souter)),
        ints([len(h) for h in sholes]),
        ints([len(r) for h in sholes for r in h]) if any(sholes) else None,
        dbls([c for h in sholes for r in h for q in r for c in q]) if any(sholes) else None,
        ints([len(h) for h in pholes]),
        ints([len(r) for h in pholes for r in h]) if any_ph else None,
        dbls([c for h in pholes for r in h for q in r for c in q]) if any_ph else None,
        ctypes.byref(pr),
        tx,
        ty,
        ang,
        sid,
        nsh,
    ]
    t0, c0 = time.perf_counter(), resource.getrusage(resource.RUSAGE_SELF)
    rc = lib.np_nest(*args)
    wall, c1 = time.perf_counter() - t0, resource.getrusage(resource.RUSAGE_SELF)
    cpu = c1.ru_utime + c1.ru_stime - c0.ru_utime - c0.ru_stime
    done_rounds = lib.np_progress()

    # ---- independent check on the ORIGINAL outlines ----
    sheets = []

    for s in job["sheets"]:
        q = Polygon(s["outer"], s["holes"])
        x0, y0 = q.bounds[0], q.bounds[1]
        sheets.append(affinity.translate(q, -x0, -y0))

    diag = math.hypot(sheets[0].bounds[2], sheets[0].bounds[3])
    placed = {}
    bad_sid = 0

    for i in range(n):
        if sid[i] < 0:
            continue

        if sid[i] >= ns_in:
            bad_sid += 1
            continue

        q = affinity.translate(
            affinity.rotate(orig[i], ang[i], origin=(0, 0), use_radians=True), tx[i], ty[i]
        )
        placed.setdefault(sid[i], []).append((i, q))

    max_out = 0.0
    max_ov = 0.0
    min_gap = float("inf")
    rot_bad = 0

    for k, lst in placed.items():
        polys = [q for _, q in lst]
        tree = STRtree(polys)

        for a, (i, q) in enumerate(lst):
            diff = q.difference(sheets[k])

            if not diff.is_empty:
                geoms = getattr(diff, "geoms", [diff])

                for g in geoms:
                    if g.geom_type != "Polygon":
                        continue

                    max_out = max(
                        max_out, max(sheets[k].distance(Point(c)) for c in g.exterior.coords)
                    )

            for b in tree.query(q.buffer(d + 1e-9) if d > 0 else q):
                if b <= a:
                    continue

                ov = q.intersection(polys[b]).area / min(q.area, polys[b].area)
                max_ov = max(max_ov, ov)

                if d > 0:
                    min_gap = min(min_gap, q.distance(polys[b]))

            if rots[i] > 0 and not old_sig:
                step = 2 * math.pi / rots[i]
                r = ang[i] % step

                if min(r, step - r) > 1e-6:
                    rot_bad += 1

            if old_sig and job["num_rotations"] in (1, 2, 4) and max(rots) > 0:
                step = 2 * math.pi / job["num_rotations"]
                r = ang[i] % step

                if min(r, step - r) > 1e-6:
                    rot_bad += 1

    nplaced = sum(len(v) for v in placed.values())
    used = sorted(placed)
    W = sheets[0].bounds[2]
    last_x = max((q.bounds[2] for _, q in placed[used[-1]]), default=0.0) if used else 0.0
    width = (
        last_x if job.get("strip") else (len(used) - 1) * W + last_x
    )  # strip: used width; sheets: full sheets + extent on the last
    gap_def = max(0.0, d - min_gap) if d > 0 and min_gap < float("inf") else 0.0
    valid = (
        max_ov <= 1e-4
        and max_out <= 1e-4 * diag
        and gap_def <= 0.02 * d + 1e-4 * diag
        and rot_bad == 0
        and bad_sid == 0
    )
    row = dict(
        ver=ver,
        job=job["name"],
        group=job["group"],
        seed=seed,
        rounds=rounds,
        done_rounds=done_rounds,
        n=n,
        placed=nplaced,
        sheets=len(used),
        width=round(width / (job.get("unit") or 1.0), 3),
        cpu=round(cpu, 3),
        wall=round(wall, 2),
        rc=rc,
        max_ov=float(f"{max_ov:.3g}"),
        max_out_rel=float(f"{max_out / diag:.3g}"),
        gap_def=float(f"{gap_def:.3g}"),
        rot_bad=rot_bad,
        bad_sid=bad_sid,
        valid=bool(valid),
        workers_env=os.environ.get("NP_WORKERS", ""),
        ncpu=len(os.sched_getaffinity(0)),
        layout=[(sid[i], tx[i], ty[i], ang[i]) for i in range(n)]
        if os.environ.get("KEEP_LAYOUT")
        else None,
    )

    with open(out, "a") as f:
        f.write(json.dumps(row) + "\n")

    print({k: v for k, v in row.items() if k != "layout"})


def report(files):
    rows = [json.loads(record) for f in files for record in open(f)]
    vers = []
    jobs = []

    for r in rows:
        if r["ver"] not in vers:
            vers.append(r["ver"])

        if r["job"] not in jobs:
            jobs.append(r["job"])

    by = defaultdict(list)

    for r in rows:
        by[(r["job"], r["ver"])].append(r)

    def cell(rs):
        ok = [r for r in rs if "failed" not in r]

        if not ok:
            return None

        n = ok[0]["n"]

        return dict(
            unpl=st.mean(n - r["placed"] for r in ok),
            sheets=st.mean(r["sheets"] for r in ok),
            width=st.mean(r["width"] for r in ok),
            cpu=st.mean(r["cpu"] for r in ok),
            invalid=sum(not r["valid"] for r in ok),
            fail=len(rs) - len(ok),
            k=len(ok),
            rounds=st.mean(r["done_rounds"] for r in ok),
            wsd=st.pstdev([r["width"] for r in ok]) if len(ok) > 1 else 0.0,
        )

    def short(v):
        return v.replace("_0_0", "").replace("_", ".")

    print("job".ljust(22) + "".join(short(v).rjust(27) for v in vers))
    print(" " * 22 + "".join("unpl sheets width cpu inv".rjust(27) for v in vers))
    tot = defaultdict(lambda: [0.0, 0])
    flags = []

    for j in jobs:
        line = j.ljust(22)
        cells = {v: cell(by[(j, v)]) for v in vers}

        for v in vers:
            c = cells[v]

            if not c:
                line += "-".rjust(27)
                continue

            line += f"{c['unpl']:.1f} {c['sheets']:.2f} {c['width']:8.1f} {c['cpu']:6.1f} {c['invalid']}{'F' + str(c['fail']) if c['fail'] else ''}".rjust(
                27
            )
            tot[v][0] += c["cpu"]
            tot[v][1] += 1

        print(line)
        last = cells[vers[-1]]

        if last:
            for v in vers[:-1]:
                c = cells[v]

                if not c or c["invalid"] or c["fail"]:
                    continue

                why = []

                if last["invalid"] > c["invalid"]:
                    why.append(f"invalid {last['invalid']} vs {c['invalid']}")

                if last["unpl"] > c["unpl"] + 1e-9:
                    why.append(f"unplaced {last['unpl']:.2f} vs {c['unpl']:.2f}")
                elif last["unpl"] == c["unpl"]:
                    if last["sheets"] > c["sheets"] + 1e-9:
                        why.append(f"sheets {last['sheets']:.2f} vs {c['sheets']:.2f}")
                    elif last["sheets"] == c["sheets"] and last["width"] > c["width"] * 1.01 + 1e-9:
                        why.append(
                            f"width {last['width']:.1f} vs {c['width']:.1f} (+{100 * (last['width'] / c['width'] - 1):.1f} %, sd {c['wsd']:.1f}/{last['wsd']:.1f})"
                        )

                if last["cpu"] > 1.3 * c["cpu"] + 0.3:
                    why.append(f"cpu {last['cpu']:.1f} vs {c['cpu']:.1f}")

                if why:
                    flags.append(f"{j}: {short(vers[-1])} worse than {short(v)}: " + "; ".join(why))

    print(
        "\nsum of mean CPU s:",
        {short(v): round(t[0], 1) for v, t in tot.items()},
        "jobs",
        {short(v): t[1] for v, t in tot.items()},
    )
    print("\n".join(flags))


def main():
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    sub = ap.add_subparsers(dest="cmd", required=True)
    a = sub.add_parser("jobs")
    a.add_argument("out")
    a.add_argument("--sparrow", required=True)
    a = sub.add_parser("run")
    a.add_argument("lib")
    a.add_argument("job")
    a.add_argument("seed", type=int)
    a.add_argument("rounds", type=int)
    a.add_argument("out")
    a = sub.add_parser("matrix")
    a.add_argument("out")
    a.add_argument("--libs", nargs="+", required=True)
    a.add_argument("--jobs", required=True)
    a.add_argument("--only", default="")
    a.add_argument("--seeds", nargs="+", type=int, default=[1, 2, 3])
    a.add_argument("--rounds", type=int, default=4000)
    a.add_argument("--timeout", type=float, default=900)
    a.add_argument(
        "--preload", help="library that fixes hardware_concurrency, for builds without NP_WORKERS"
    )
    a = sub.add_parser("report")
    a.add_argument("files", nargs="+")
    a = ap.parse_args()

    if a.cmd == "jobs":
        write_jobs(Path(a.out), Path(a.sparrow))
    elif a.cmd == "run":
        run_one(a.lib, a.job, a.seed, a.rounds, a.out)
    elif a.cmd == "report":
        report(a.files)
    else:
        env = dict(os.environ, NP_WORKERS=os.environ.get("NP_WORKERS", "2"))

        if a.preload:
            env["LD_PRELOAD"] = a.preload

        for job in sorted(Path(a.jobs).glob("*.json")):
            if a.only and a.only not in job.stem:
                continue

            for seed in a.seeds:
                for lib in a.libs:  # builds interleaved, so drifting load hits all of them alike
                    try:
                        code = subprocess.run(
                            [
                                sys.executable,
                                "-I",
                                __file__,
                                "run",
                                lib,
                                str(job),
                                str(seed),
                                str(a.rounds),
                                a.out,
                            ],
                            env=env,
                            timeout=a.timeout,
                            stdout=subprocess.DEVNULL,
                            stderr=subprocess.DEVNULL,
                        ).returncode
                    except subprocess.TimeoutExpired:
                        code = -1

                    if code:
                        with open(a.out, "a") as f:
                            f.write(
                                json.dumps(
                                    dict(
                                        ver=Path(lib).stem,
                                        job=job.stem,
                                        seed=seed,
                                        rounds=a.rounds,
                                        failed=code,
                                    )
                                )
                                + "\n"
                            )


if __name__ == "__main__":
    main()
