"""Solves a fixed set of jobs with the engines of a build and writes every result bit for bit, to compare two builds.

    python cloud/layouts.py write FILE --physics LIB --nfp LIB --constructive LIB [--only NAME] [--jobs 4]
    python cloud/layouts.py compare FILE FILE

All jobs have fixed work: rounds, generations or moves, never seconds. Every job runs in its own process.
The stderr of the collision engine is part of the result, without its times.
"""
import argparse
import ctypes as C
import hashlib
import json
import math
import os
import random
import re
import resource
import shutil
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

I, D = C.c_int, C.c_double


# ---- outlines -------------------------------------------------------------------------------------------------

def rect(w, h, x=0.0, y=0.0):
    return [(x, y), (x + w, y), (x + w, y + h), (x, y + h)]


def turned(ring, degrees, x=0.0, y=0.0):
    c, s = math.cos(math.radians(degrees)), math.sin(math.radians(degrees))
    return [(c * u - s * v + x, s * u + c * v + y) for u, v in ring]


def scaled(ring, f):
    return [(u * f, v * f) for u, v in ring]


def l_shape(w, h, t):
    return [(0, 0), (w, 0), (w, t), (t, t), (t, h), (0, h)]


def star(r, inner, n, phase=0.0):
    return [((r if k % 2 == 0 else inner) * math.cos(phase + math.pi * k / n),
             (r if k % 2 == 0 else inner) * math.sin(phase + math.pi * k / n)) for k in range(2 * n)]


def wave(rnd, r, n=40):
    k, a, p = rnd.randint(2, 5), rnd.uniform(0.05, 0.3), rnd.uniform(0, 6)
    return [(r * (1 + a * math.sin(k * t + p)) * math.cos(t), r * (1 + a * math.sin(k * t + p)) * math.sin(t))
            for t in (2 * math.pi * i / n for i in range(n))]


def frame(w, h, t):
    return rect(w, h), [rect(w - 2 * t, h - 2 * t, t, t)]


def mixed(seed, n, size=100.0, slanted=False):
    """n parts of all shapes: (outline, holes)."""
    rnd, parts = random.Random(seed), []
    for i in range(n):
        s = size * rnd.uniform(0.35, 1.3)
        ring, holes = [
            lambda: (rect(s, s * rnd.uniform(0.2, 0.9)), []),
            lambda: ([(0, 0), (s, 0), (s * rnd.uniform(0, 1), s * 0.8)], []),
            lambda: (l_shape(s, s * 0.8, s * 0.3), []),
            lambda: (star(s * 0.6, s * 0.3, 5), []),
            lambda: (wave(rnd, s * 0.5), []),
            lambda: frame(s * 1.6, s * 1.3, s * 0.2),
        ][i % 6]()
        if slanted:
            a, x, y = rnd.uniform(0, 360), rnd.uniform(-500, 500), rnd.uniform(-500, 500)
            ring, holes = turned(ring, a, x, y), [turned(h, a, x, y) for h in holes]
        parts.append((ring, holes))
    return parts


# ---- plain arrays ---------------------------------------------------------------------------------------------

def ints(v):
    return (I * max(1, len(v)))(*v)


def doubles(v):
    return (D * max(1, len(v)))(*v)


def flat(rings):
    return doubles([c for r in rings for p in r for c in p])


def with_holes(shapes):
    """Arrays of outlines and holes: sizes, xy, hole counts, hole sizes, hole xy."""
    outer, holes = [s[0] for s in shapes], [h for s in shapes for h in s[1]]
    return ints([len(r) for r in outer]), flat(outer), ints([len(s[1]) for s in shapes]), ints([len(h) for h in holes]), flat(holes)


# ---- collision ------------------------------------------------------------------------------------------------

class NpParams(C.Structure):
    _fields_ = [("num_rotations", I), ("spacing", D), ("simplify_tolerance", D), ("seed", I), ("time_budget_secs", D),
                ("iter_budget", C.c_longlong), ("iter_mode", I), ("max_sheets", I), ("n_starts", I), ("part_holes_mode", I),
                ("pole_max", I), ("final_compact", I), ("fit_mode", I), ("n_threads", I)]


def np_params(**changed):
    p = dict(num_rotations=3600, iter_mode=1, iter_budget=500, max_sheets=8, n_starts=1, part_holes_mode=1, final_compact=1, seed=7,
             n_threads=2)
    return NpParams(**(p | changed))


def np_verdict(lib):
    q, p, a = [I() for _ in range(5)], [I() for _ in range(3)], [D(), D()]
    ok = lib.np_last_quality(*map(C.byref, q))
    lib.np_last_prio(C.byref(p[0]), C.byref(p[1]), C.byref(a[0]), C.byref(a[1]), C.byref(p[2]))
    return [ok, *[v.value for v in q + p], *[v.value.hex() for v in a]]


def np_job(lib, parts, sheets, rotations=None, priority=None, warm=None, multi=None, then=None, nan=False, **params):
    """`then`: parameters of the second call; `nan`: a start that is no number."""
    n, params = len(parts), np_params(**params)
    sizes, xy, hole_counts, hole_sizes, hole_xy = with_holes(parts)
    s_sizes, s_xy, sh_counts, sh_sizes, sh_xy = with_holes(sheets)
    if not any(s[1] for s in sheets):
        sh_counts = sh_sizes = sh_xy = None
    if not any(p[1] for p in parts):
        hole_counts = hole_sizes = hole_xy = None
    turns = ints(rotations) if rotations else None
    tx, ty, angle, sheet, used = (D * n)(), (D * n)(), (D * n)(), (I * n)(), I()
    out = (tx, ty, angle, sheet, C.byref(used))
    stock = (len(sheets), s_sizes, s_xy, sh_counts, sh_sizes, sh_xy, hole_counts, hole_sizes, hole_xy, C.byref(params))
    result = []

    def plain():
        return lib.np_nest(n, sizes, xy, turns, *stock, *out)

    def note(rc):
        result.extend([rc, used.value, list(sheet), [v.hex() for a in (tx, ty, angle) for v in a], np_verdict(lib)])

    if priority:
        note(lib.np_nest_prio(n, sizes, xy, turns, ints(priority), *stock, *out))
    elif warm is not None:              # a plain nest on one sheet, then insertion of what is missing
        params.fit_mode = 1
        note(plain())
        present = [int(s == 0) for s in sheet]
        for k in warm:
            present[k] = 0
        seed = [doubles(list(a)) for a in (tx, ty, angle)]
        if nan:
            seed[0][0] = math.nan
        for k, v in (then or {}).items():
            setattr(params, k, v)
        note(lib.np_nest_warm_one(n, sizes, xy, turns, ints(present), *seed, *stock, *out))
    elif multi is not None:             # flags, legs, start from a plain nest, checkpoint file
        flags, legs, seeded, file = multi
        seed = [None] * 4
        if seeded:
            note(plain())
            seed = [ints([s if s < len(sheets) else -1 for s in sheet]), *[doubles(list(a)) for a in (tx, ty, angle)]]
            if nan:
                seed[1][0] = math.nan
        for k, v in (then or {}).items():
            setattr(params, k, v)
        state = [(D * n)(), (D * n)(), (D * n)(), (I * n)()]
        for more in range(2 if file else 1):
            note(lib.np_nest_multi(n, sizes, xy, turns, *seed, *stock, flags, legs + more, file.encode() if file else None, *out, *state))
            result.append([*[v.hex() for a in state[:3] for v in a], *state[3]])
        if file:
            result.append(Path(file).read_text())
    else:
        note(plain())
        n_live = lib.np_poll_layout(n, *out)
        result.append([n_live, lib.np_progress()])
    return result


def np_cases():
    """name: (environment, arguments of np_job)"""
    big, small = rect(420, 300), rect(260, 200)
    one, two = [(big, [])], [(big, [])] * 2
    holed = [(big, [rect(80, 60, 150, 100)]), (big, [turned(rect(70, 40), 30, 200, 120)]), (big, [])]
    sizes = [(small, []), (big, []), (rect(300, 420), [])]
    cases = {}

    def add(name, env=None, **job):
        if job.get("fit_mode") == 3 and "preview" not in name:     # a portfolio of searches: fewer parts, to stay quick
            job["parts"] = job["parts"][:11]
        cases["collision " + name] = (env or {}, job)

    for seed, slanted in ((1, False), (2, True)):
        parts = mixed(seed, 24, 125, slanted)
        kind = "slanted" if slanted else "straight"
        for fit in (0, 1, 2, 3):
            for holes in (0, 1, 2):
                add(f"{kind} fit {fit} holes {holes}", parts=parts, sheets=two, fit_mode=fit, part_holes_mode=holes)
        add(f"{kind} holed sheets", parts=parts, sheets=holed)
        add(f"{kind} holed sheets fit 2", parts=parts, sheets=holed, fit_mode=2)
        add(f"{kind} holed sheets fit 3", parts=parts, sheets=holed, fit_mode=3)
        add(f"{kind} sizes", parts=parts, sheets=sizes)
        add(f"{kind} sizes fit 2", parts=parts, sheets=sizes, fit_mode=2)
        add(f"{kind} sizes fit 3", parts=parts, sheets=sizes, fit_mode=3)
        add(f"{kind} quarter turns", parts=parts, sheets=two, num_rotations=4, rotations=[4] * 24)
        add(f"{kind} not turned", parts=parts, sheets=two, num_rotations=1)
        add(f"{kind} own turns", parts=parts, sheets=two, rotations=[0, 1, 2, 4, 8, 3] * 4)
        add(f"{kind} preview", parts=parts, sheets=two, iter_budget=120)
        add(f"{kind} preview fit 3", parts=parts, sheets=two, iter_budget=120, fit_mode=3)
        add(f"{kind} compact 0", parts=parts, sheets=two, final_compact=0)
        add(f"{kind} compact 2", parts=parts, sheets=two, final_compact=2)
        add(f"{kind} poles and tolerance", parts=parts, sheets=two, pole_max=16, simplify_tolerance=0.002)
        add(f"{kind} starts", parts=parts, sheets=two, n_starts=3, iter_budget=500)
        add(f"{kind} starts fit 1", parts=parts, sheets=one, n_starts=3, iter_budget=500, fit_mode=1)
        add(f"{kind} starts at once", {"NP_PARALLEL_STARTS": "1", "NP_STARTS_WORKERS": "1"}, parts=parts, sheets=two, n_starts=3, iter_budget=500)
        add(f"{kind} starts at once fit 1", {"NP_PARALLEL_STARTS": "1"}, parts=parts, sheets=one, n_starts=2, iter_budget=500, fit_mode=1)
        add(f"{kind} priority", parts=parts, sheets=one, priority=[1, 0, 0, 1] * 6, fit_mode=1)
        add(f"{kind} priority starts", parts=parts, sheets=one, priority=[0, 1, 0] * 8, fit_mode=1, n_starts=2, iter_budget=500)
        add(f"{kind} priority fit 0", parts=parts, sheets=two, priority=[1, 0, 0, 1] * 6)
        add(f"{kind} one sheet of many", parts=parts, sheets=two, max_sheets=1)
        add(f"{kind} metres", parts=[(scaled(r, 1e-3), [scaled(h, 1e-3) for h in hs]) for r, hs in parts],
            sheets=[(scaled(r, 1e-3), [scaled(h, 1e-3) for h in hs]) for r, hs in holed], simplify_tolerance=0.001)
        few = parts[:8]
        add(f"{kind} warm", parts=few, sheets=one, warm=[1, 5])
        add(f"{kind} warm holed", parts=few, sheets=holed[:1], warm=[2])
        add(f"{kind} warm too many", parts=parts, sheets=one, warm=[2], rotations=[4] * 24)
        add(f"{kind} multi cold", parts=parts[:14], sheets=two, multi=(0, 2, False, None))
        add(f"{kind} multi seeded", parts=parts[:18], sheets=two, multi=(1, 2, True, None))
        add(f"{kind} multi holes first", {"NP_MS_VERBOSE": "1"}, parts=parts, sheets=holed, multi=(0, 1, True, None), part_holes_mode=2)
        add(f"{kind} multi checkpoint", parts=parts[:14], sheets=two, multi=(1, 1, False, "checkpoint.txt"))
        refused = {"holes first": dict(then=dict(part_holes_mode=2)), "no rounds": dict(then=dict(iter_budget=0)), "no number": dict(nan=True),
                   "angle not allowed": dict(rotations=[0] * 8, then=dict(num_rotations=1))}
        for what, changed in refused.items():
            add(f"{kind} warm, {what}", parts=few, sheets=one, warm=[1], **changed)
            if what != "holes first":
                add(f"{kind} multi, {what}", parts=few, sheets=two, multi=(0, 1, True, None), **changed)
        add(f"{kind} warm, two sheets", parts=few, sheets=two, warm=[1])
        add(f"{kind} multi, other sizes", parts=few, sheets=sizes, multi=(0, 1, False, None))
        add(f"{kind} multi, fewer sheets than before", parts=parts[:14], sheets=one, max_sheets=3, multi=(0, 2, True, None))
        add(f"{kind} multi, metres", parts=[(scaled(r, 1e-3), []) for r, _ in few], sheets=[(scaled(big, 1e-3), [])] * 2, multi=(1, 2, True, None))
        add(f"{kind} warm, metres", parts=[(scaled(r, 1e-3), []) for r, _ in few], sheets=[(scaled(big, 1e-3), [])], warm=[3])
    parts = mixed(3, 24, 125, True)
    for env in ("NP_LEGACY=1", "NP_POST_FIXES=0", "NP_FILL_GAPS=0", "NP_DROP_INVALID=0", "NP_GAP_ROT=8 NP_GAP_GRID=16", "NP_HOLES_FIRST=1", "NP_SMART_ROT_BIG=1 NP_BIN_VERBOSE=1",
                "NP_SMART_ROT_BIG=1 NP_SMART_ROT_BIG_FRAC=0.02 NP_SMART_ROT_TILT=1", "NP_SIMPL_REPORT=1", "NP_SIMPL_MAXDEV=0.5", "NP_CD_THRESHOLD=64",
                "NP_EXPL_STRIKES=3 NP_EXPL_NOIMPR=80", "NP_FIT_MODE=2", "NP_LOSS_TRACE=1", "NP_POLES=20", "NP_PAIR_LOSS=depth", "NP_EXPL_STEP0=0.05",
                "NP_MIN_WIDTH_STOP=2 NP_BISECT=1", "NP_LOSS_GUARD=0", "NP_SMART_ROT=0 NP_GEOM_FIXES=0 NP_ROBUST_CONTAIN=0"):
        add(env, dict(e.split("=") for e in env.split()), parts=parts, sheets=two)
    add("NP_PRIO_AREA=1", {"NP_PRIO_AREA": "1", "NP_PRIO_MAX_RETRIES": "2", "NP_PRIO_RETRY_BUDGET": "0.5"}, parts=parts, sheets=one, fit_mode=1)
    add("NP_FM3_THREADS=1", {"NP_FM3_THREADS": "1"}, parts=parts, sheets=two, fit_mode=3)
    # sheets of the same size with other holes, crowded: parts are demoted, leftovers placed
    add("crowded", parts=mixed(4, 40, 110), sheets=holed, max_sheets=3)
    add("crowded, equal holes", parts=mixed(4, 40, 110), sheets=[holed[0]] * 3, max_sheets=3)
    add("too large and degenerate", parts=[(rect(900, 500), []), ([(0, 0), (5, 0), (10, 0)], []), (rect(100, 50) + [(0, 0)], []), (rect(400, 280), []),
                                           ([(0, 0), (0, 0), (90, 0), (90, 0), (0, 70)], [])] + mixed(5, 6, 60), sheets=two)
    add("only too large", parts=[(rect(900, 500), [])], sheets=one)
    add("nothing", parts=[([(0, 0), (1, 0), (2, 0)], [])], sheets=one)
    add("copies", parts=mixed(6, 6, 70) * 6, sheets=two)
    # rings in rings: the holes of a part that moves go with it
    rings = [frame(230, 180, 15), frame(170, 125, 12), frame(120, 80, 10)]
    for holes in (0, 1, 2):
        for sheets, kind in ((two, "two sheets"), (one, "one sheet")):
            add(f"rings in rings, holes {holes}, {kind}", parts=rings + [(rect(40, 25), [])] * 5 + [(star(12, 5, 6), [])] * 3, sheets=sheets, part_holes_mode=holes)
            add(f"rings in rings, small first, holes {holes}, {kind}", parts=[(rect(40, 25), [])] * 4 + rings[::-1], sheets=sheets, part_holes_mode=holes,
                num_rotations=4)
    # only a library built with NEST_PHYSICS_BUILD_BENCH answers to these
    frames = [frame(200, 150, 25)] * 3 + [(rect(60, 45), [])] * 8
    for holes in (1, 2):
        add(f"poke holes {holes}", {"NP_TEST_POKE": "0.5"}, parts=frames, sheets=two, part_holes_mode=holes)
    add("shift", {"NP_TEST_SHIFT": "0.2"}, parts=frames, sheets=two)
    return cases


# ---- NFP ------------------------------------------------------------------------------------------------------

class NfpParams(C.Structure):
    _fields_ = [(n, I) for n in "placementType rotations mutationRate populationSize seed".split()] + \
        [(n, D) for n in "curveTolerance clipperScale spacing sheetSpacing rotationLimit".split()] + \
        [(n, I) for n in "useHoles exploreConcave clipByHull clipByRects simplify mode generations numSeeds useParallel".split()] + \
        [("timeBudgetSecs", D)] + [(n, I) for n in "maxSheets edgeSamples compactionPasses tryAllRotations exactNfp stagnationGens exactVoids "
                                   "smartRotations".split()] + [("rotationTiltDeg", D)]


class NfpOptions(C.Structure):
    _fields_ = [(n, I) for n in "structSize inputOrder simplifiedSearch extendedSearch skipHoles tidy blocks thinOutlines exactFit workLimit "
                "startOrder".split()]


def nfp_job(lib, parts, sheets, quantities=None, rotations=None, options=None, **params):
    quantities = quantities or [1] * len(parts)
    p = NfpParams(**(dict(placementType=1, rotations=4, mutationRate=10, populationSize=6, seed=5, curveTolerance=0.1, clipperScale=1e7,
                          rotationLimit=360.0, mode=1, generations=2, numSeeds=1, useParallel=1, edgeSamples=4, compactionPasses=2,
                          tryAllRotations=1, stagnationGens=-1, smartRotations=1) | params))
    o = NfpOptions(structSize=C.sizeof(NfpOptions), **(options or {}))
    n = sum(quantities)
    sizes, xy, hole_counts, hole_sizes, hole_xy = with_holes(parts)
    tx, ty, angle, sheet, index, used, fitness = (D * n)(), (D * n)(), (D * n)(), (I * n)(), (I * n)(), I(), D()
    rc = lib.nfp_nest_ex(len(parts), sizes, xy, ints(quantities), ints(rotations) if rotations else None, hole_counts, hole_sizes, hole_xy,
                         len(sheets), *with_holes(sheets), C.byref(p), C.byref(o) if options is not None else None,
                         tx, ty, angle, sheet, index, C.byref(used), C.byref(fitness))
    return [rc, used.value, fitness.value.hex(), list(sheet), list(index), [v.hex() for a in (tx, ty, angle) for v in a]]


def nfp_cases():
    big = rect(420, 300)
    two = [(big, [])] * 2
    holed = [(big, [rect(80, 60, 150, 100)]), (big, [turned(rect(70, 40), 30, 200, 120)]), (rect(260, 200), []), (big, [])]
    cases = {}

    def add(name, **job):
        cases["nfp " + name] = ({"NFP_THREADS": "2"}, job)

    for seed, slanted in ((1, False), (2, True)):
        kind, parts = "slanted" if slanted else "straight", mixed(seed, 18, 120, slanted)
        base = dict(parts=parts, sheets=two)
        add(kind, **base)
        for place in (0, 2, 3):
            add(f"{kind} placement {place}", **base, placementType=place)
        for mode in (0, 2):
            add(f"{kind} mode {mode}", **base, mode=mode, numSeeds=2)
        for name in "exploreConcave clipByHull clipByRects exactNfp exactVoids".split():
            add(f"{kind} {name}", **base, **{name: 1})
        add(f"{kind} plain", **base, tryAllRotations=0, smartRotations=0, edgeSamples=0, compactionPasses=0)
        add(f"{kind} tilt", **base, rotationTiltDeg=3.0)
        add(f"{kind} spacing", **base, spacing=4.0, sheetSpacing=7.0)
        add(f"{kind} holed sheets", parts=parts, sheets=holed)
        add(f"{kind} holed sheets spacing", parts=parts, sheets=holed, spacing=3.0, sheetSpacing=5.0, exactVoids=1)
        add(f"{kind} one sheet", **base, maxSheets=1)
        add(f"{kind} own turns", **base, rotations=[0, 1, 2, 4, 8, 3] * 3)
        for name, values in dict(inputOrder=(1, 2), simplifiedSearch=(1,), extendedSearch=(1,), skipHoles=(1,), tidy=(1,), blocks=(1, 2), thinOutlines=(1,),
                                 exactFit=(1,), startOrder=(1, 2)).items():
            for v in values:
                add(f"{kind} {name} {v}", **base, options={name: v})
        add(f"{kind} all options", **base, options=dict(simplifiedSearch=1, extendedSearch=1, tidy=1, blocks=1, thinOutlines=1, exactFit=1), spacing=2.0)
        add(f"{kind} work limit", **base, options=dict(workLimit=300), generations=1000)
    triangle, ell = ([(0, 0), (120, 0), (0, 80)], []), (l_shape(110, 90, 35), [])
    add("blocks of copies", parts=[triangle, ell], quantities=[12, 8], sheets=two, options=dict(blocks=1, tidy=1))
    add("rows", parts=[(star(35, 22, 6), [])], quantities=[40], sheets=[(big, [])] * 3, options=dict(blocks=1))
    add("exact rectangles", parts=[(rect(210, 100), []), (rect(140, 150), [])], quantities=[8, 5], sheets=[(big, [])] * 3, options=dict(exactFit=1))
    ell_sheet, holed_sheet = (l_shape(420, 300, 170), []), (big, [turned(rect(70, 40), 30, 200, 120)])
    shapes = [(star(35, 22, 6), []), triangle, ell, frame(120, 90, 20)]
    for what, stock in (("L", ell_sheet), ("holed", holed_sheet), ("plain", (big, []))):
        for v in (1, 2):
            add(f"rows and others, {what} sheets, blocks {v}", parts=shapes, quantities=[24, 9, 2, 2], sheets=[stock] * 3, options=dict(blocks=v), spacing=2.0,
                sheetSpacing=3.0)
        add(f"rows alone, {what} sheets", parts=shapes[:1], quantities=[40], sheets=[stock] * 3, options=dict(blocks=1), rotations=[1])
        add(f"rows, holes and tidy, {what} sheets", parts=shapes, quantities=[14, 8, 3, 3], sheets=[stock] * 3, options=dict(blocks=1, tidy=1, exactFit=1))
    trapeze = ([(0, 0), (100, 0), (70, 50), (0, 50)], [])
    sharp = ([(0, 0), (90, 0), (35, 80)], [])
    add("rows of four", parts=[trapeze, triangle, sharp], quantities=[13, 7, 15], sheets=two, options=dict(blocks=1), spacing=1.0)
    rnd = random.Random(11)
    round_parts = [(wave(rnd, rnd.uniform(30, 75), 240), []) for _ in range(9)]
    round_parts.append((wave(rnd, 80, 300), [star(25, 15, 5)]))
    for order in (0, 1, 2):
        add(f"round parts, simplified, order {order}", parts=round_parts, quantities=[2] * 10, sheets=[holed_sheet] * 2, options=dict(simplifiedSearch=1, inputOrder=order))
    add("round parts, thin outlines", parts=round_parts, quantities=[2] * 10, sheets=[holed_sheet] * 2, options=dict(thinOutlines=1, exactFit=1))
    add("exact fit, strict, holes everywhere", parts=[frame(260, 210, 30), (rect(150, 140), []), frame(260, 210, 30)], quantities=[2, 4, 1],
        sheets=[holed_sheet, (rect(200, 160), [rect(20, 20, 10, 10)]), holed_sheet, (rect(200, 160), [rect(25, 20, 10, 10)])], options=dict(exactFit=1, inputOrder=2))
    small = [(rect(38, 22), []), (star(14, 9, 5), []), ([(0, 0), (30, 0), (0, 25)], [])]
    frames = [frame(150, 120, 18), ([(0, 0), (160, 0), (160, 140), (0, 140)], [rect(50, 40, 20, 20), rect(60, 90, 85, 25)[::-1]])]
    for rotations in (None, [4, 4, 4, 2, 0]):
        add(f"holes filled, own turns {rotations}", parts=frames + small, quantities=[4, 3, 20, 25, 12], rotations=rotations, sheets=two, spacing=1.0, sheetSpacing=2.0)
        add(f"holes filled, blocks and tidy, own turns {rotations}", parts=frames + small, quantities=[4, 3, 30, 25, 12], rotations=rotations, sheets=[holed_sheet] * 2,
            options=dict(blocks=1, tidy=1))
    add("holes filled, metres", parts=[(scaled(r, 1e-3), [scaled(h, 1e-3) for h in hs]) for r, hs in frames + small], quantities=[4, 3, 20, 25, 12],
        sheets=[(scaled(big, 1e-3), [])] * 2, curveTolerance=0.0001)
    lens = ([(100 * t / 8, 40 * math.sin(math.pi * t / 8)) for t in range(9)] + [(100 - 100 * t / 8, -40 * math.sin(math.pi * t / 8)) for t in range(1, 8)], [])
    for order in (0, 1, 2):
        add(f"exact fit, more parts than room, order {order}", parts=[lens, (rect(210, 150), []), frame(140, 100, 20), (rect(900, 20), [])], quantities=[12, 5, 3, 1],
            sheets=[(big, []), (rect(200, 160), []), ell_sheet], options=dict(exactFit=1, inputOrder=order))
        add(f"exact fit and simplified, order {order}", parts=mixed(7, 10, 150), sheets=[(big, [])] * 2, options=dict(exactFit=1, simplifiedSearch=1, inputOrder=order))
        add(f"simplified, holes, order {order}", parts=mixed(8, 14, 110, True), sheets=[holed_sheet] * 2, options=dict(simplifiedSearch=1, inputOrder=order, extendedSearch=1))
    add("lenses in a grid", parts=[lens], quantities=[14], sheets=[(rect(400, 240), [])], options=dict(exactFit=1))
    add("rectangles", parts=[(rect(90, 60), []), (rect(50, 40), [])], quantities=[14, 20], sheets=two)
    return cases


# ---- constructive ---------------------------------------------------------------------------------------------

class NcParams(C.Structure):
    _fields_ = [(n, I) for n in "struct_size max_sheets beam_width branch_parts position_limit restarts workers seed rotations flags".split()] + \
        [(n, D) for n in "time_limit scan_step scale".split()]


class NcPlacement(C.Structure):
    _fields_ = [(n, I) for n in "part copy sheet mirrored".split()] + [(n, D) for n in "tx ty angle".split()]


class NcStats(C.Structure):
    _fields_ = [(n, I) for n in "struct_size placed requested sheets iterations cancelled".split()] + \
        [("nfp_hits", C.c_int64), ("nfp_misses", C.c_int64), ("elapsed", D)]


def nc_job(lib, parts, sheet, stock_holes=(), quantities=None, mirror=0, angles=None, **params):
    quantities = quantities or [1] * len(parts)
    rings = [(r, i, h) for i, (outer, holes) in enumerate(parts) for r, h in [(outer, 0), *[(x, 1) for x in holes]]] + \
        [(r, -1, 0) for r in stock_holes]
    starts, at = [], 0
    for r, _, _ in rings:
        starts.append(at)
        at += len(r)
    p = NcParams(**(dict(struct_size=C.sizeof(NcParams), max_sheets=4, beam_width=4, branch_parts=3, position_limit=16, restarts=3, workers=1,
                         seed=3, rotations=4, flags=1, time_limit=100000.0, scan_step=5.0, scale=1000.0) | params))
    given = [math.radians(a) for a in angles or []] * len(parts)
    k, n, stats = len(angles or []), sum(quantities), NcStats(struct_size=C.sizeof(NcStats))
    out = (NcPlacement * n)()

    def solve():
        rc = lib.nc_solve(flat([r for r, _, _ in rings]), at, ints(starts), ints([len(r) for r, _, _ in rings]), ints([i for _, i, _ in rings]),
                          ints([h for _, _, h in rings]), len(rings), ints(quantities), ints([mirror] * len(parts)), len(parts),
                          doubles(given), ints([k * i for i in range(len(parts))]), ints([k] * len(parts)), len(given),
                          D(sheet[0]), D(sheet[1]), C.byref(p), out, n, C.byref(stats))
        return [rc, stats.placed, stats.sheets, stats.iterations,
                [(o.part, o.copy, o.sheet, o.mirrored, o.tx.hex(), o.ty.hex(), o.angle.hex()) for o in out]]

    result = solve()
    if p.flags & 8192 and result[0] >= 0:      # go on from the layout just found
        p.flags |= 524288
        result += solve()
    return result


def nc_cases():
    cases = {}

    def add(name, env=None, **job):
        cases["constructive " + name] = (env or {}, job)

    search = {"NC_LS_MOVES": "800"}
    for seed, slanted in ((1, False), (2, True)):
        kind, parts = "slanted" if slanted else "straight", mixed(seed, 16, 110, slanted)
        base = dict(parts=parts, sheet=(420, 300))
        add(kind, **base)
        for flag in (0, 2, 16, 64, 256, 512, 1024, 16384, 32768, 65536, 131072, 262144):
            add(f"{kind} flag {flag}", **base, flags=flag, restarts=5 if flag == 64 else 3)
        add(f"{kind} two workers", **base, workers=2)
        add(f"{kind} mirror", **base, mirror=1)
        add(f"{kind} angles", **base, angles=[0, 30, 90, 180])
        add(f"{kind} strip x", parts=parts, sheet=(2000, 300), max_sheets=1, flags=2049)
        add(f"{kind} strip y", parts=parts, sheet=(300, 2000), max_sheets=1, flags=4097)
        add(f"{kind} stock holes", **base, stock_holes=[rect(80, 60, 150, 100), turned(rect(50, 30), 30, 300, 200)])
        add(f"{kind} layout search", search, **base, flags=8193)
        add(f"{kind} layout search stock holes", search, **base, flags=8193, stock_holes=[rect(80, 60, 150, 100)])
        add(f"{kind} large parts first", search, **base, flags=8192 + 65536 + 257)
        add(f"{kind} all", search, **base, flags=8192 + 65536 + 32768 + 16384 + 1024 + 512 + 256 + 64 + 16 + 1, mirror=1, max_sheets=2)
    add("copies in rows", search, parts=[(star(35, 22, 6), []), ([(0, 0), (120, 0), (0, 80)], [])], quantities=[30, 10], sheet=(420, 300), flags=8193)
    add("trace", {"NC_TRACE": "1", **search}, parts=mixed(1, 12, 80), sheet=(420, 300), flags=8193)
    return cases


# ---- whole jobs of the core -----------------------------------------------------------------------------------

def core_job(lib, folder, parts, sheets, solver, batches=1, copies=1, sheet_copies=0, **changed):
    sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "src" / "cpp" / "core" / "tests"))
    import solve_test as t
    lib = t.load(lib)
    job, closed = t.Job(lib), lambda shape: [[*r, r[0]] for r in (shape[0], *shape[1])]
    for s in sheets:
        job.drawn_sheet(*closed(s), copies=sheet_copies)
    for i, p in enumerate(parts):
        job.drawn_part(*closed(p), copies=copies, batch=i * batches // len(parts), rank=len(parts) - i)
    left = job.solve(t.options(lib, solver, **changed))
    return [left, job.error(), [[f.hex() if isinstance(f, float) else f for f in r] for r in job.result()] if left > -1000 else [],
            [m[:3] for m in job.drawn_result()[2]] if left > -1000 else []]


def core_cases():
    cases = {}
    big = rect(420, 300)
    two = [(big, [])]
    holed = [(big, [rect(80, 60, 150, 100)]), (l_shape(420, 300, 170), [])]

    for solver, name in enumerate(("nfp", "collision", "constructive")):
        env = {"NFP_THREADS": "2", "NC_LS_MOVES": "2000"}

        def add(what, **job):
            cases[f"job {name} {what}"] = (env, dict(solver=solver) | job)

        for seed, slanted in ((1, False), (2, True)):
            kind = "slanted" if slanted else "straight"
            base = dict(parts=mixed(seed, 14, 130, slanted), sheets=two, fewer_sheets=0)
            add(kind, **base)
            add(f"{kind} spacing", **base, spacing=4.0, margin=9.0)
            add(f"{kind} holed sheets", **(base | dict(sheets=holed, sheet_copies=2)), spacing=2.0)
            if solver != 1:
                add(f"{kind} order 1", **base, order=1)
                add(f"{kind} order 2", **base, order=2)
            add(f"{kind} three batches", **base, batches=3)
            add(f"{kind} exact fit, attempts", **(base | dict(exact_fit=1)), attempts=2)
            add(f"{kind} no holes, not tidy", **base, use_holes=0, tidy=0)
        add("few parts a sheet", parts=[(r, []) for r in few_to_a_sheet(1, 3)], sheets=[(rect(600, 400), [])], sheet_copies=8, rotations=0, attempts=1)
    return cases


def few_to_a_sheet(seed, sheets):
    r, parts = random.Random(seed), []
    for _ in range(sheets):
        a, b, c, d = [r.uniform(0.3, 0.7) for _ in range(4)]
        x, y = 600 * (a + c) / 2, 400 * (b + d) / 2
        for p in ([(0, 0), (600 * a, 0), (x, y), (0, 400 * d)], [(600 * a, 0), (600, 0), (600, 400 * b), (x, y)],
                  [(x, y), (600, 400 * b), (600, 400), (600 * c, 400)], [(0, 400 * d), (x, y), (600 * c, 400), (0, 400)]):
            m = [sum(v) / 4 for v in zip(*p)]
            parts.append(turned([((u - m[0]) * 0.995, (v - m[1]) * 0.995) for u, v in p], r.uniform(0, 360)))
    return parts


# ---- run ------------------------------------------------------------------------------------------------------

def all_cases():
    return {**np_cases(), **nfp_cases(), **nc_cases(), **core_cases()}


def child(name, folder):
    env, job = all_cases()[name]
    kind = name.split()[0]
    file = {"collision": "nest_physics.so", "nfp": "nfp_nest.so", "constructive": "nest_constructive.so", "job": "nfp_nest.so"}[kind]
    if kind == "job":
        result = core_job(str(Path(folder, file)), folder, **job)
    else:
        lib = C.CDLL(str(Path(folder, file)))
        if kind == "collision":
            lib.np_progress.restype = C.c_longlong
        result = {"collision": np_job, "nfp": nfp_job, "constructive": nc_job}[kind](lib, **job)
    cpu = resource.getrusage(resource.RUSAGE_SELF)
    print(json.dumps([result, cpu.ru_utime + cpu.ru_stime]))


def run(name, folder):
    env = {k: v for k, v in os.environ.items() if not k.startswith(("NP_", "NC_", "NFP_"))}
    env |= {"NP_WORKERS": "2", "NP_WARM_WORKERS": "2", "NP_STARTS_WORKERS": "2"} | all_cases()[name][0]
    with tempfile.TemporaryDirectory() as work:
        p = subprocess.run([sys.executable, "-B", str(Path(__file__).resolve()), "child", name, "--folder", str(folder)], cwd=work, env=env,
                           capture_output=True, text=True)
        if p.returncode:
            return {"failed": p.returncode, "stderr": p.stderr[-2000:]}
    out, cpu = json.loads(p.stdout)
    said = re.sub(r"[0-9.]+ ?m?s\b", "TIME", p.stderr)
    return {"result": hashlib.sha256(json.dumps(out).encode()).hexdigest()[:20], "said": hashlib.sha256(said.encode()).hexdigest()[:20], "text": said[-3000:],
            "brief": str(out[:2]), "cpu": round(cpu, 2)}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("what", choices=["write", "compare", "child"])
    ap.add_argument("files", nargs="+")
    ap.add_argument("--physics")
    ap.add_argument("--nfp")
    ap.add_argument("--constructive")
    ap.add_argument("--folder")
    ap.add_argument("--only", default="")
    ap.add_argument("--jobs", type=int, default=os.cpu_count())
    a = ap.parse_args()
    if a.what == "child":
        return child(a.files[0], a.folder)
    if a.what == "compare":
        x, y = [json.loads(Path(f).read_text()) for f in a.files]
        other = [n for n in x if n in y and (x[n].get("result"), x[n].get("failed")) != (y[n].get("result"), y[n].get("failed"))]
        said = [n for n in x if n in y and n not in other and x[n].get("said") != y[n].get("said")]
        both = [n for n in x if n in y]
        print(f"{len(both) - len(other)} of {len(both)} results identical, {sum('failed' in x[n] for n in both)} failed in the first; other stderr: {len(said)}")
        print("CPU seconds: %.1f and %.1f" % tuple(sum(d[n].get("cpu", 0) for n in both) for d in (x, y)))
        for n in other:
            print("  differs:", n, x[n].get("brief"), y[n].get("brief"), y[n].get("stderr", "")[-300:])
        for n in said:
            print("  other stderr:", n)
        return 1 if other or len(both) < min(len(x), len(y)) else 0
    with tempfile.TemporaryDirectory() as folder:
        for lib, name in ((a.physics, "nest_physics.so"), (a.nfp, "nfp_nest.so"), (a.constructive, "nest_constructive.so")):
            if lib:
                shutil.copy(lib, Path(folder, name))
        names = [n for n in all_cases() if re.search(a.only, n)]
        with ThreadPoolExecutor(a.jobs) as pool:
            found = dict(zip(names, pool.map(lambda n: run(n, folder), names)))
    Path(a.files[0]).write_text(json.dumps(found, indent=1))
    print(f"{len(found)} jobs, {sum('failed' in f for f in found.values())} failed")
    for n, f in [f for f in found.items() if "failed" in f[1]][:5]:
        print("  failed:", n, f["stderr"][-300:])


if __name__ == "__main__":
    sys.exit(main())
