"""Measures how tidy the layouts of the three solvers are. Needs numpy and shapely.

    python tools/bench3dm/tidy_bench.py BUILD_DIR --cases tri,cut:triangles --solvers nfp,coll,cons --seeds 1,2,3,4
                                 [--tidy 0|1] [--gap 0] [--secs 0] [--tag before] [--out rows.tsv] [--svg DIR]

BUILD_DIR holds nfp/nfp_nest.so, physics/nest_physics.so and constructive/nest_constructive.so (build/tests).
Without --secs the solvers get fixed work (generations, rounds, moves), so a run can be repeated.
Columns: sheets, used length on the last sheet, cut length before and after shared edges are cut once, starts,
contact share (part of all outline length that lies on another part or on the sheet edge), area of the largest
empty upright rectangle on the used sheets as a share of one sheet, seconds.
"""
import argparse
import ctypes as C
import importlib.util
import math
import sys
import time
from pathlib import Path

import numpy as np
import shapely
from shapely import affinity
from shapely.geometry import Polygon, box

ROOT = Path(__file__).resolve().parent.parent.parent


def load(path, name):
    spec = importlib.util.spec_from_file_location(name, path)
    m = importlib.util.module_from_spec(spec)
    argv, sys.argv = sys.argv, [str(path)]
    try:
        spec.loader.exec_module(m)
    finally:
        sys.argv = argv
    return m


order = load(ROOT / "src/opennest_cpp/tools/input_order_test.py", "input_order_test")
cut_test = load(ROOT / "src/opennest_core/tests/cut_lines_test.py", "cut_lines_test")
rect = lambda w, h: [[0, 0], [w, 0], [w, h], [0, h]]
ints = lambda v: (C.c_int * max(1, len(v)))(*v)
dbls = lambda v: (C.c_double * max(1, len(v)))(*v)


class Options(C.Structure):
    _fields_ = [(n, C.c_int) for n in "structSize inputOrder simplifiedSearch extendedSearch skipHoles tidy blocks thinOutlines exactFit".split()]


class NpParams(C.Structure):
    _fields_ = cut_test.NpParams._fields_


class NcParams(C.Structure):
    _fields_ = [(n, C.c_int) for n in "struct_size max_sheets beam_width branch_parts position_limit restarts workers seed rotations flags".split()] + \
               [(n, C.c_double) for n in "time_limit scan_step scale".split()]


class NcPlacement(C.Structure):
    _fields_ = [(n, C.c_int) for n in "part copy sheet mirrored".split()] + [(n, C.c_double) for n in "tx ty angle".split()]


class NcStats(C.Structure):
    _fields_ = [(n, C.c_int) for n in "struct_size placed requested sheets iterations cancelled".split()] + \
               [("nfp_hits", C.c_int64), ("nfp_misses", C.c_int64), ("elapsed", C.c_double)]


class Report(C.Structure):
    _fields_ = cut_test.Report._fields_


# ------------------------------------------------------------------------------------------------- cases
def cases():
    out = {"tri": dict(parts=[dict(outer=rect(400, 300), qty=6), dict(outer=rect(300, 200), qty=8),
                              dict(outer=[[0, 0], [200, 0], [0, 200]], qty=12), dict(outer=rect(300, 100), qty=6)],
                       sheets=[dict(outer=rect(1500, 1250), count=1)], rotations=4)}
    for name in ("rectangles", "triangles", "trapezoids", "mixed", "curved"):
        parts = [dict(outer=[list(p) for p in rings[0]], holes=[[list(p) for p in h][::-1] for h in rings[1:]], qty=copies)
                 for rings, copies in cut_test.job_parts(name)]
        out["cut:" + name] = dict(parts=parts, sheets=[dict(outer=rect(1200, 800), count=6)], rotations=4)
    for name, case in order.cases().items():
        if name in ("mixed", "holes", "limited_angles", "rects"):
            out["syn:" + name] = dict(case, rotations=4)
    # L with L, parallelograms, and an odd number of triangles: pairs that are no rectangles of one part alone
    ell = [[0, 0], [300, 0], [300, 100], [100, 100], [100, 250], [0, 250]]
    out["pairs"] = dict(parts=[dict(outer=ell, qty=8), dict(outer=[[0, 0], [250, 0], [330, 120], [80, 120]], qty=7),
                               dict(outer=[[0, 0], [260, 0], [0, 150]], qty=9), dict(outer=rect(180, 120), qty=6)],
                        sheets=[dict(outer=rect(1600, 1000), count=3)], rotations=4)
    # the two nests of docs/components/files/cut_lines/cut_lines.ghx, which users see first
    disc = [[60 + 60 * math.cos(math.pi * k / 30), 60 + 60 * math.sin(math.pi * k / 30)] for k in range(60)]
    out["ghx:mixed"] = dict(parts=[dict(outer=q, qty=4, **h) for q, h in (
        ([[0, 0], [300, 0], [300, 100], [100, 100], [100, 260], [0, 260]], {}), (rect(200, 160), {}), ([[0, 0], [200, 0], [100, 170]], {}),
        (rect(260, 220), dict(holes=[[[50, 50], [50, 170], [210, 170], [210, 50]]])), (rect(80, 60), {}), (disc, {}))],
        sheets=[dict(outer=rect(1200, 800), count=3)], rotations=4)
    out["ghx:straight"] = dict(parts=[dict(outer=q, qty=6) for q in (
        rect(300, 200), rect(200, 100), [[0, 0], [240, 0], [0, 160]], [[0, 0], [300, 0], [240, 120], [60, 120]])],
        sheets=[dict(outer=rect(1200, 800), count=3)], rotations=4)
    return out


def strip_case(name, data):
    import json
    j = json.loads((Path(data) / f"{name}.json").read_text())
    parts = []
    for it in j["items"]:
        shape = it["shape"]["data"]
        ring = [list(p) for p in (shape if isinstance(shape[0][0], (int, float)) else shape["outer"])]
        if ring[0] == ring[-1]:
            ring = ring[:-1]
        allowed = it.get("allowed_orientations") or [0]
        parts.append(dict(outer=ring, qty=it["demand"], rotations={1: 1, 2: 2, 4: 4}.get(len(allowed), 4)))
    h = j["strip_height"]
    area = sum(abs(Polygon(p["outer"]).area) * p["qty"] for p in parts)
    return dict(parts=parts, sheets=[dict(outer=rect(round(1.6 * area / h), h), count=1)], rotations=4)


def grown(case, gap):
    """Parts grown and sheets shrunk by half the gap, corners sharp: the input of the engines without their own spacing."""
    if gap <= 0:
        return case
    ring = lambda poly: [list(p) for p in poly.exterior.coords[:-1]]
    parts = []
    for p in case["parts"]:
        g = shapely.buffer(Polygon(p["outer"], p.get("holes", [])), gap / 2, join_style="mitre", mitre_limit=4)
        parts.append(dict(p, outer=ring(shapely.geometry.polygon.orient(g)), holes=[[list(q) for q in i.coords[:-1]] for i in g.interiors]))
    sheets = []
    for s in case["sheets"]:
        g = shapely.buffer(Polygon(s["outer"], s.get("holes", [])), -gap / 2, join_style="mitre", mitre_limit=4)
        sheets.append(dict(s, outer=ring(g), holes=[[list(q) for q in i.coords[:-1]] for i in g.interiors]))
    return dict(case, parts=parts, sheets=sheets)


# ----------------------------------------------------------------------------------------------- solvers
# every solver returns [(part, sheet, angle in radians, tx, ty, mirrored)] for the placed copies, sheet coordinates
def flat_parts(P):
    f = lambda rings: [c for r in rings for p in r for c in p]
    ph = [h for p in P for h in p.get("holes", [])]
    return [ints([len(p["outer"]) for p in P]), dbls(f(p["outer"] for p in P))], \
           [ints([len(p.get("holes", [])) for p in P]), ints([len(h) for h in ph]), dbls(f(ph))]


def flat_sheets(S):
    f = lambda rings: [c for r in rings for p in r for c in p]
    sh = [h for s in S for h in s.get("holes", [])]
    return [len(S), ints([len(s["outer"]) for s in S]), dbls(f(s["outer"] for s in S)), ints([len(s.get("holes", [])) for s in S]),
            ints([len(h) for h in sh]), dbls(f(sh))]


def solve_nfp(libs, case, seed, gap, a):
    lib = libs["nfp"]
    P, S = case["parts"], [s for s in case["sheets"] for _ in range(s["count"])]
    n = sum(p["qty"] for p in P)
    par = order.Params(placementType=a.placement, rotations=case["rotations"], mutationRate=10, populationSize=10, seed=seed,
                       curveTolerance=min([0.3] + [1e-3 * max(max(x for x, y in p["outer"]) - min(x for x, y in p["outer"]),
                                                               max(y for x, y in p["outer"]) - min(y for x, y in p["outer"])) for p in P]),
                       clipperScale=1e5, spacing=gap, sheetSpacing=gap / 2, rotationLimit=360, useHoles=1, mode=1,
                       generations=100000 if a.secs > 0 else a.generations, numSeeds=4, useParallel=1, timeBudgetSecs=a.secs,
                       edgeSamples=-1, compactionPasses=0, tryAllRotations=1, exactNfp=1, stagnationGens=-1)
    if a.plugin:       # as nest_job.cpp hands a job of the plug-ins to the engine
        par.curveTolerance, par.sheetSpacing, par.clipByRects, par.exploreConcave = 0.1, 0, 1, 1
        par.numSeeds, par.stagnationGens, par.smartRotations = 0, 30, 1
    engine_blocks = int(a.blocks == 3)
    opt = Options(28 if a.tidy or engine_blocks else 16, 0, 0, a.extended, 0, a.tidy, engine_blocks)
    if a.plugin:       # as nest_job.cpp: curved outlines with fewer points, exact fits; a library from before a field ignores it
        opt = Options(C.sizeof(Options), 0, 0, a.extended, 0, a.tidy, engine_blocks, 1, a.exact)
    tx, ty, an = ((C.c_double * n)() for _ in range(3))
    sid, idx, ns, fit = (C.c_int * n)(), (C.c_int * n)(), C.c_int(), C.c_double()
    outer, holes = flat_parts(P)
    rot = ints([p.get("rotations", 0) or case["rotations"] for p in P])
    rc = lib.nfp_nest_ex(len(P), *outer, ints([p["qty"] for p in P]), rot, *holes, *flat_sheets(S), C.byref(par), C.byref(opt),
                         tx, ty, an, sid, idx, C.byref(ns), C.byref(fit))
    assert rc >= 0, rc
    return [(idx[k], sid[k], math.radians(an[k]), tx[k], ty[k], 0) for k in range(n) if sid[k] >= 0], n


def solve_coll(libs, case, seed, gap, a):
    lib = libs["physics"]
    case = grown(case, gap)
    P, S = case["parts"], [s for s in case["sheets"] for _ in range(s["count"])]
    items = [k for k, p in enumerate(P) for _ in range(p["qty"])]
    n = len(items)
    rotations = a.coll_rotations
    p = NpParams(num_rotations=rotations or 3600, seed=seed, iter_mode=0 if a.secs > 0 else 1, time_budget_secs=a.secs,
                 iter_budget=0 if a.secs > 0 else a.rounds, max_sheets=len(S), n_starts=1, part_holes_mode=1, pole_max=16, final_compact=2,
                 fit_mode=0, n_threads=1)
    Q = [P[k] for k in items]
    outer, holes = flat_parts(Q)
    limits = ints([P[k].get("rotations", 0) or rotations for k in items])
    tx, ty, an, sid, used = dbls([0] * n), dbls([0] * n), dbls([0] * n), ints([0] * n), C.c_int()
    sh = flat_sheets(S)
    rc = lib.np_nest(n, *outer, limits, *sh, *holes, C.byref(p), tx, ty, an, sid, C.byref(used))
    assert rc == 0, rc
    return [(items[k], sid[k], an[k], tx[k], ty[k], 0) for k in range(n) if sid[k] >= 0], n


def solve_cons(libs, case, seed, gap, a):
    lib = libs["constructive"]
    case = grown(case, gap)
    P, S = case["parts"], [s for s in case["sheets"] for _ in range(s["count"])]
    xs = [x for x, y in S[0]["outer"]]
    ys = [y for x, y in S[0]["outer"]]
    ox, oy, w, h = min(xs), min(ys), max(xs) - min(xs), max(ys) - min(ys)
    xy, starts, sizes, owner, hole = [], [], [], [], []

    def add(ring, part, is_hole, dx=0.0, dy=0.0):
        starts.append(len(xy) // 2); sizes.append(len(ring)); owner.append(part); hole.append(is_hole)
        xy.extend(c for x, y in ring for c in (x - dx, y - dy))
    for k, p in enumerate(P):
        add(p["outer"], k, 0)
        for r in p.get("holes", []):
            add(r, k, 1)
    for r in S[0].get("holes", []):
        add(r, -1, 0, ox, oy)
    allowed, astart, acount = [], [], []
    for p in P:
        m = p.get("rotations", 0) or case["rotations"]
        astart.append(len(allowed)); allowed += [2 * math.pi * k / m for k in range(m)]; acount.append(m)
    n = sum(p["qty"] for p in P)
    reach = max([w, h] + [abs(v) for v in xy])
    par = NcParams(C.sizeof(NcParams), len(S), 8, 4, 32, 4, 1, seed, case["rotations"], 32768 | (8192 if a.layout_search else 0) | a.cons_flags,
                   a.secs, max(w, h) / 30.0, min(max(1e8 / reach, 100.0), 1e7))
    at, stats = (NcPlacement * n)(), NcStats(struct_size=C.sizeof(NcStats))
    lib.nc_last_error.restype = C.c_char_p
    rc = lib.nc_solve(dbls(xy), len(xy) // 2, ints(starts), ints(sizes), ints(owner), ints(hole), len(sizes), ints([p["qty"] for p in P]),
                      ints([0] * len(P)), len(P), dbls(allowed), ints(astart), ints(acount), len(allowed), C.c_double(w), C.c_double(h),
                      C.byref(par), at, n, C.byref(stats))
    assert rc >= 0, lib.nc_last_error()
    return [(q.part, q.sheet, q.angle, q.tx + ox, q.ty + oy, q.mirrored) for q in at if q.sheet >= 0], n


class TidySettings(C.Structure):
    _fields_ = [(n, C.c_int) for n in "struct_size passes pairs reserved".split()] + [(n, C.c_double) for n in "gap edge_gap tolerance work".split()]


class TidyReport(C.Structure):
    _fields_ = [("contact_before", C.c_double), ("contact_after", C.c_double), ("moved", C.c_int), ("paired", C.c_int)]


def finish(libs, case, layout, gap, a):
    """The layout after on_tidy_layout, and its report."""
    lib = libs["nfp"]
    P, S = case["parts"], [s for s in case["sheets"] for _ in range(s["count"])]
    rings = [[p["outer"], *p.get("holes", [])] for p in P]
    srings = [[s["outer"], *s.get("holes", [])] for s in S]
    f = lambda groups: (ints([len(g) for g in groups]), ints([len(r) for g in groups for r in g]), dbls([c for g in groups for r in g for q in r for c in q]))
    n = len(layout)
    an, tx, ty = dbls([q[2] for q in layout]), dbls([q[3] for q in layout]), dbls([q[4] for q in layout])
    st = TidySettings(C.sizeof(TidySettings), 0, a.pairs, 0, gap, gap / 2, 0, 0)
    rep = TidyReport()
    rot = ints([p.get("rotations", 0) or (0 if a.free else case["rotations"]) for p in P])
    rc = lib.on_tidy_layout(len(P), *f(rings), rot, len(S), *f(srings), n, ints([q[0] for q in layout]), ints([q[1] for q in layout]),
                            ints([q[5] for q in layout]), an, tx, ty, C.byref(st), C.byref(rep))
    assert rc >= 0, rc
    return [(q[0], q[1], an[k], tx[k], ty[k], q[5]) for k, q in enumerate(layout)], rep


SOLVERS = dict(nfp=solve_nfp, coll=solve_coll, cons=solve_cons)


# ----------------------------------------------------------------------------------------------- measure
def placed_polygons(case, layout):
    """[(sheet, Polygon)] of the outlines as drawn, in sheet coordinates."""
    out = []
    for part, sheet, angle, tx, ty, mirrored in layout:
        p = case["parts"][part]
        g = Polygon(p["outer"], p.get("holes", []))
        if mirrored:
            g = affinity.scale(g, -1, 1, origin=(0, 0))
        g = affinity.rotate(g, angle, origin=(0, 0), use_radians=True)
        out.append((sheet, affinity.translate(g, tx, ty)))
    return out


def free_rectangle(sheet, polys, cells=500):
    """Area of the largest empty upright rectangle of the sheet, on a grid."""
    x0, y0, x1, y1 = sheet.bounds
    step = max(x1 - x0, y1 - y0) / cells
    nx, ny = int(math.ceil((x1 - x0) / step)), int(math.ceil((y1 - y0) / step))
    gx, gy = np.meshgrid(x0 + (np.arange(nx) + 0.5) * step, y0 + (np.arange(ny) + 0.5) * step)
    used = ~shapely.contains_xy(sheet, gx, gy)
    for p in polys:
        bx0, by0, bx1, by1 = p.bounds
        i0, i1 = max(0, int((bx0 - x0) / step) - 1), min(nx, int((bx1 - x0) / step) + 2)
        j0, j1 = max(0, int((by0 - y0) / step) - 1), min(ny, int((by1 - y0) / step) + 2)
        used[j0:j1, i0:i1] |= shapely.contains_xy(p, gx[j0:j1, i0:i1], gy[j0:j1, i0:i1])
    best, height = 0, np.zeros(nx, dtype=int)
    for j in range(ny):
        height = np.where(used[j], 0, height + 1)
        stack = []
        for i in range(nx + 1):
            hgt = height[i] if i < nx else 0
            start = i
            while stack and stack[-1][1] >= hgt:
                start, top = stack.pop()
                best = max(best, top * (i - start))
            stack.append((start, hgt))
    return best * step * step


def blocked(libs, case, gap):
    """The job with two copies of a part as one block where that fills its box much better (on_pair_block), and for
    every part of that job what it stands for: (part, None) or (part, block values)."""
    parts, stands = [], []
    for k, p in enumerate(case["parts"]):
        n = p.get("rotations", 0) or case["rotations"]
        ring = p["outer"]
        out, o8 = (C.c_double * 4000)(), (C.c_double * 8)()
        rings = [ring, *p.get("holes", [])]
        got = libs["nfp"].on_pair_block(len(rings), ints([len(r) for r in rings]), dbls([c for r in rings for q in r for c in q]),
                                        n, C.c_double(gap), 2000, out, o8) if p["qty"] >= 2 else 0
        if got >= 3 and o8[4] >= o8[5] + 0.1:
            parts.append(dict(outer=[[out[2 * i], out[2 * i + 1]] for i in range(got)], qty=p["qty"] // 2, rotations=p.get("rotations", 0)))
            stands.append((k, list(o8)))
            if p["qty"] % 2:
                parts.append(dict(p, qty=1)); stands.append((k, None))
        else:
            parts.append(p); stands.append((k, None))
    return dict(case, parts=parts), stands


def unblocked(layout, stands):
    out = []
    for part, sheet, angle, tx, ty, mirrored in layout:
        k, b = stands[part]
        if b is None:
            out.append((k, sheet, angle, tx, ty, mirrored)); continue
        assert not mirrored
        c, s_ = math.cos(angle), math.sin(angle)
        out.append((k, sheet, angle + b[0], tx, ty, 0))
        out.append((k, sheet, angle + b[0] + b[1], tx + c * b[2] - s_ * b[3], ty + s_ * b[2] + c * b[3], 0))
    return out


def solve(libs, case, solver, seed, a):
    """--blocks 0: the solver. 1: the job with blocks. 2: both with half of the work each, the better layout."""
    import copy
    if not a.blocks or a.blocks == 3:      # 3: NfpOptions.blocks, the engine does it
        return SOLVERS[solver](libs, case, seed, a.gap, a)
    job, stands = blocked(libs, case, a.gap)
    total = sum(p["qty"] for p in case["parts"])
    if a.blocks == 1:
        return unblocked(SOLVERS[solver](libs, job, seed, a.gap, a)[0], stands), total
    half = copy.copy(a)
    half.secs, half.generations, half.rounds = a.secs / 2, max(1, a.generations // 2), max(1, a.rounds // 2)
    extra = copy.copy(a)
    extra.secs, extra.generations, extra.rounds = a.secs / 6, max(1, a.generations // 3), max(1, a.rounds // 6)
    first, second = (a, extra) if a.blocks == 4 else (half, half)      # 4: the block job on top of the whole usual work
    if all(b is None for _, b in stands):
        return SOLVERS[solver](libs, case, seed, a.gap, a)[0], total     # nothing to pair: the whole work
    plain = SOLVERS[solver](libs, case, seed, a.gap, first)[0]
    both = unblocked(SOLVERS[solver](libs, job, seed, a.gap, second)[0], stands)
    def rank(layout):
        if not layout:
            return (total, 0, 0.0)
        m = quick_measure(case, layout)
        return (total - len(layout), m[0], round(m[1], 6))
    print(f"# plain {rank(plain)}, blocks {rank(both)}", flush=True)
    return (both if rank(both) < rank(plain) else plain), total


def quick_measure(case, layout):
    S = [s for s in case["sheets"] for _ in range(s["count"])]
    polys = placed_polygons(case, layout)
    used = sorted({s for s, _ in polys})
    last = used[-1]
    return len(used), max(p.bounds[2] for s, p in polys if s == last) - min(x for x, y in S[last]["outer"])


def measure(libs, case, layout, gap):
    lib = libs["nfp"]
    S = [s for s in case["sheets"] for _ in range(s["count"])]
    polys = placed_polygons(case, layout)
    sheets_used = sorted({s for s, _ in polys})
    if not polys:
        return dict(sheets=0, length=0, cut_before=0, cut_after=0, starts=0, contact=0, free=0)
    last = sheets_used[-1]
    sx0 = min(x for x, y in S[last]["outer"])
    length = max(p.bounds[2] for s, p in polys if s == last) - sx0
    # contact is measured on the outlines grown by half the gap, where parts at the gap touch
    half = lambda g, sign: shapely.buffer(g, sign * gap / 2, join_style="mitre", mitre_limit=4) if gap > 0 else g
    rings, kinds, where = [], [], []
    for s, p in polys:
        g = half(p, 1)
        for r in [g.exterior, *g.interiors]:
            rings.append(list(r.coords)); kinds.append(0); where.append(s)
    sheet_polys = {s: Polygon(S[s]["outer"], S[s].get("holes", [])) for s in sheets_used}
    for s in sheets_used:
        g = half(sheet_polys[s], -1)
        for r in [g.exterior, *g.interiors]:
            rings.append(list(r.coords)); kinds.append(2); where.append(s)
    r = Report()
    xy = dbls([c for ring in rings for p in ring for c in p])
    sizes = ints([len(ring) for ring in rings])
    lines = lib.on_cut_lines(len(rings), sizes, xy, ints(kinds), ints(where), C.c_double(0.0), 1, 0, None, None, None, 0, None, 0, None, C.byref(r))
    shared = r.length_before - r.length_after - r.sheet_edge
    contact = (2 * shared + r.sheet_edge) / r.length_before
    free = max(free_rectangle(sheet_polys[s], [p for q, p in polys if q == s]) for s in sheets_used) / sheet_polys[sheets_used[0]].area
    return dict(sheets=len(sheets_used), length=length, cut_before=r.length_before, cut_after=r.length_after, starts=abs(lines),
                contact=contact, free=free)


def shared_pieces(libs, rings, kinds, where):
    lib = libs["nfp"]
    r = Report()
    flat = [p for ring in rings for p in ring]
    xy, sizes = dbls([c for p in flat for c in p]), ints([len(ring) for ring in rings])
    args = (len(rings), sizes, xy, ints(kinds), ints(where), C.c_double(0.0), 1)
    lib.on_cut_lines(*args, 0, None, None, None, 0, None, 0, None, C.byref(r))
    a, b, c, d, e = ints([0] * r.lines), ints([0] * r.lines), ints([0] * r.lines), ints([0] * r.points), ints([0] * 2 * r.shared)
    lib.on_cut_lines(*args, r.lines, a, b, c, r.points, d, r.shared, e, C.byref(r))
    return [(flat[e[2 * k]], flat[e[2 * k + 1]]) for k in range(r.shared)]


def svg(libs, case, layout, path, title=""):
    """Black parts on white sheets, shared edges pink."""
    S = [s for s in case["sheets"] for _ in range(s["count"])]
    polys = placed_polygons(case, layout)
    used = sorted({s for s, _ in polys})
    w = max(x for x, y in S[0]["outer"]); h = max(y for x, y in S[0]["outer"])
    pad, gapx = 0.03 * w, 0.06 * w
    out = [f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="{-pad} {-pad - (0.06 * h if title else 0)} {len(used) * (w + gapx) - gapx + 2 * pad} '
           f'{h + 2 * pad + (0.06 * h if title else 0)}" width="{int(900 * max(1, len(used)) * min(1, w / h))}">',
           '<rect x="-1e6" y="-1e6" width="2e6" height="2e6" fill="#f4f4f2"/>']
    if title:
        out.append(f'<text x="0" y="{-pad - 0.01 * h}" font-family="Helvetica, Arial, sans-serif" font-size="{0.04 * h}" fill="#010101">{title}</text>')
    rings, where = [], []
    for k, s in enumerate(used):
        dx = k * (w + gapx)
        f = lambda ring: " ".join(f"{x + dx:.3f},{h - y:.3f}" for x, y in ring)
        out.append(f'<polygon points="{f(S[s]["outer"])}" fill="#ffffff" stroke="#010101" stroke-width="{0.0015 * w}"/>')
        for r in S[s].get("holes", []):
            out.append(f'<polygon points="{f(r)}" fill="#f4f4f2" stroke="#010101" stroke-width="{0.0015 * w}"/>')
        for q, p in polys:
            if q != s:
                continue
            d = "M" + " L".join(f"{x + dx:.3f} {h - y:.3f}" for x, y in p.exterior.coords[:-1]) + " Z"
            for i in p.interiors:
                d += " M" + " L".join(f"{x + dx:.3f} {h - y:.3f}" for x, y in i.coords[:-1]) + " Z"
            out.append(f'<path d="{d}" fill="#010101" fill-rule="evenodd" stroke="#ffffff" stroke-width="{0.002 * w}"/>')
            for r in [p.exterior, *p.interiors]:
                rings.append([(x + dx, y) for x, y in r.coords]); where.append(k)
    for (x0, y0), (x1, y1) in shared_pieces(libs, rings, [0] * len(rings), where):
        out.append(f'<line x1="{x0:.3f}" y1="{h - y0:.3f}" x2="{x1:.3f}" y2="{h - y1:.3f}" stroke="#D81B60" stroke-width="{0.005 * w}" stroke-linecap="round"/>')
    out.append("</svg>")
    Path(path).write_text("\n".join(out))


def valid(case, layout, gap, tol=1e-3):
    """Largest overlap of two parts and largest part area outside its sheet, in area units."""
    S = [s for s in case["sheets"] for _ in range(s["count"])]
    polys = placed_polygons(case, layout)
    worst = 0.0
    tree = shapely.STRtree([p for _, p in polys])
    for i, (s, p) in enumerate(polys):
        worst = max(worst, p.difference(Polygon(S[s]["outer"], S[s].get("holes", []))).area)
        for j in tree.query(p):
            if j > i and polys[j][0] == s:
                worst = max(worst, p.intersection(polys[j][1]).area)
    return worst


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("build")
    ap.add_argument("--cases", default="tri")
    ap.add_argument("--solvers", default="nfp,coll,cons")
    ap.add_argument("--seeds", default="1,2,3,4")
    ap.add_argument("--tidy", type=int, default=0)
    ap.add_argument("--gap", type=float, default=0.0)
    ap.add_argument("--secs", type=float, default=0.0)
    ap.add_argument("--generations", type=int, default=40)
    ap.add_argument("--rounds", type=int, default=4000)
    ap.add_argument("--placement", type=int, default=1)
    ap.add_argument("--extended", type=int, default=0)
    ap.add_argument("--coll-rotations", type=int, default=0)
    ap.add_argument("--layout-search", type=int, default=1)
    ap.add_argument("--cons-flags", type=int, default=0)
    ap.add_argument("--strip-data", default=str(ROOT.parent / "sparrow/data/input"))
    ap.add_argument("--finish", type=int, default=0, help="1: also measure the layout after on_tidy_layout")
    ap.add_argument("--pairs", type=int, default=1)
    ap.add_argument("--free", type=int, default=0, help="1: the finish may turn parts to any angle (collision solver without limits)")
    ap.add_argument("--blocks", type=int, default=0, help="1: pairs of equal parts as one block; 2: half the work plain, half with blocks, the better one")
    ap.add_argument("--exact", type=int, default=1, help="with --plugin: NfpOptions.exactFit")
    ap.add_argument("--plugin", type=int, default=0, help="1: OpenNest2 with the engine settings of the plug-ins")
    ap.add_argument("--tag", default="")
    ap.add_argument("--out")
    ap.add_argument("--svg")
    a = ap.parse_args()
    libs = {n: C.CDLL(str(Path(a.build) / n / f)) for n, f in (("nfp", "nfp_nest.so"), ("physics", "nest_physics.so"),
                                                              ("constructive", "nest_constructive.so")) if (Path(a.build) / n / f).exists()}
    all_cases = cases()
    cols = "tag case solver gap seed placed of sheets length cut_before cut_after starts contact free overlap secs".split()
    out = open(a.out, "a") if a.out else None
    print("\t".join(cols), flush=True)
    for name in a.cases.split(","):
        case = strip_case(name[6:], a.strip_data) if name.startswith("strip:") else all_cases[name]
        for solver in a.solvers.split(","):
            for seed in map(int, a.seeds.split(",")):
                t = time.time()
                layout, n = solve(libs, case, solver, seed, a)
                secs = time.time() - t
                for tag in ([a.tag, a.tag + "+finish"] if a.finish else [a.tag]):
                  if tag != a.tag:
                    t = time.time()
                    layout, rep = finish(libs, case, layout, a.gap, a)
                    secs = time.time() - t
                    print(f"# finish: shared {rep.contact_before:.0f} -> {rep.contact_after:.0f}, moved {rep.moved}, in blocks {rep.paired}", flush=True)
                  m = measure(libs, case, layout, a.gap)
                  row = [tag, name, solver, f"{a.gap:g}", seed, len(layout), n, m["sheets"], f"{m['length']:.1f}", f"{m['cut_before']:.0f}",
                       f"{m['cut_after']:.0f}", m["starts"], f"{m['contact']:.3f}", f"{m['free']:.3f}", f"{valid(case, layout, a.gap):.2g}", f"{secs:.3f}"]
                  line = "\t".join(map(str, row))
                  print(line, flush=True)
                  if out:
                    out.write(line + "\n"); out.flush()
                  if a.svg:
                    Path(a.svg).mkdir(parents=True, exist_ok=True)
                    svg(libs, case, layout, Path(a.svg) / f"{name.replace(':', '_')}_{solver}_{tag}_{seed}.svg")


if __name__ == "__main__":
    main()
