"""Tests NfpOptions.extendedSearch as the interfaces use it. Needs shapely.

  python extended_search_test.py NFP_LIB [--quick]

- random jobs with every order of parts, with and without pairs, limits per part, holes and unequal sheets:
  no overlap, distances and rotation limits kept, nothing off the sheet, same seed gives the same layout;
  a strict order never goes back to an earlier sheet
- fixed parts of the job: an exact fit is found, a small part goes into a hole
- the fitness: every used sheet costs its area, then the last one counts by the share a straight cut has to leave to its
  parts, so a layout with one sheet less is always ahead; parts left out cost more than all of that
- an options block from before the field, and the value 0, give the classic search
- a stop ends the call soon with a sound layout, and the live preview shows layouts on the way
"""

import ctypes as C
import random
import sys
import threading
import time

from strict_order_test import KINDS
from strict_order_test import faults
from strict_order_test import job
from strict_order_test import placed
from strict_order_test import rect
from strict_order_test import solve
from strict_order_test import unsound

LIB = C.CDLL(sys.argv[1])
QUICK = "--quick" in sys.argv
FAILS = []


def check(ok, what):
    print(("ok    " if ok else "FAIL  ") + what, flush=True)

    if not ok:
        FAILS.append(what)


def run(parts, sheets, order=0, options=None, **over):
    return solve(
        LIB,
        parts,
        sheets,
        order,
        {**dict(thinOutlines=1, exactFit=1, extendedSearch=1), **(options or {})},
        **over,
    )


def random_jobs():
    for order, word in enumerate(("off", "loose", "strict")):
        for kind in KINDS:
            bad = []

            for k in range(3 if QUICK else 25):
                rng = random.Random(f"extended {kind} {k}")
                parts, sheets = job(rng, kind)
                pairs = rng.randint(0, 1)
                over = dict(
                    seed=k,
                    spacing=rng.choice((0, 4)),
                    rotations=rng.choice((1, 4, 8)),
                    generations=4,
                    compactionPasses=0,
                )
                r = run(parts, sheets, order, dict(tidy=pairs, blocks=pairs), **over)
                found = (
                    faults(LIB, parts, sheets, r, over, False)
                    if order == 2
                    else unsound(parts, sheets, r, over)
                )

                if run(parts, sheets, order, dict(tidy=pairs, blocks=pairs), **over) != r:
                    found.append("another layout for the same seed")

                bad += [f"job {k}: {f}" for f in found]

            check(not bad, f"order {word}, {kind}" + "".join("\n        " + b for b in bad[:5]))


def small_jobs():
    ell = dict(outer=[[0, 0], [100, 0], [100, 30], [30, 30], [30, 60], [0, 60]], qty=2)
    r = run([ell, dict(outer=rect(70, 30), qty=2)], [dict(outer=rect(200, 60))], generations=10)
    check(r["rc"] == 4, f"exact fit: {r['rc']} of 4 parts on a sheet without play")
    frame = dict(outer=rect(100, 100), holes=[[[20, 20], [20, 80], [80, 80], [80, 20]]], qty=1)
    r = run([frame, dict(outer=rect(50, 50), qty=1)], [dict(outer=rect(100, 100))])
    check(r["rc"] == 2, "a part goes into the hole of another")
    r = run(
        [frame, dict(outer=rect(50, 50), qty=1)],
        [dict(outer=rect(100, 100))],
        options=dict(skipHoles=1),
    )
    check(r["rc"] == 1, "skipHoles leaves the hole empty")


def fitness():
    wide, high = 900, 600
    area, bad = wide * high, []

    for k in range(3 if QUICK else 12):
        parts, _ = job(random.Random(f"fitness {k}"), "concave")
        parts = [p for p in parts if max(x for x, _ in p["outer"]) < 700]
        sheets = [dict(outer=rect(wide, high))] * 40
        r = run(parts, sheets, seed=k, generations=2, compactionPasses=0)
        boxes = {}

        for i, s, at in zip(r["idx"], r["sheet"], r["at"]):
            b = placed(parts[i], at).bounds
            o = boxes.get(s, b)
            boxes[s] = (min(o[0], b[0]), min(o[1], b[1]), max(o[2], b[2]), max(o[3], b[3]))

        size = {s: (b[2] - b[0], b[3] - b[1]) for s, b in boxes.items()}
        last = size[max(size)]
        want = (
            len(size) * area
            + min(2 * wide, area) * min(last[0] / wide, last[1] / high)
            + sum(w for w, _ in size.values()) / area
        )

        if -1 in size or abs(r["fit"] - want) > 1:
            bad.append(f"job {k}: {r['fit']:.2f} instead of {want:.2f}, {len(size)} sheets")

        fewer = (
            run(parts, sheets[: len(size) - 1], seed=k, generations=2, compactionPasses=0)
            if len(size) > 1
            else None
        )

        if fewer and fewer["rc"] < len(r["idx"]) and fewer["fit"] <= r["fit"]:
            bad.append(f"job {k}: parts left out are ahead")

    check(not bad, "fitness of the last sheet" + "".join("\n        " + b for b in bad[:5]))


def big_job():
    rng = random.Random(5)
    parts = [
        p for _ in range(8) for p in job(rng, "concave")[0] if max(x for x, _ in p["outer"]) < 700
    ]

    return parts, [dict(outer=rect(900, 600))] * 40


def old_callers():
    parts, sheets = big_job()
    over = dict(seed=3, generations=2)
    classic = solve(LIB, parts, sheets, 0, {}, **over)
    check(
        solve(LIB, parts, sheets, 0, dict(structSize=8, extendedSearch=1), **over) == classic,
        "an options block that ends before the field: classic search",
    )
    check(
        solve(LIB, parts, sheets, 0, dict(extendedSearch=1), **over) != classic,
        "the field switches the search",
    )


def stop_and_preview():
    parts, sheets = big_job()
    n = sum(p["qty"] for p in parts)
    result = {}
    worker = threading.Thread(
        target=lambda: result.update(run(parts, sheets, generations=100000, stagnationGens=-1))
    )
    worker.start()
    tx, ty, angle = ((C.c_double * n)() for _ in range(3))
    sheet, index, used = (C.c_int * n)(), (C.c_int * n)(), C.c_int()
    seen, end = 0, time.time() + 120

    while seen == 0 and time.time() < end:
        time.sleep(0.05)
        seen = LIB.nfp_poll_layout(n, tx, ty, angle, sheet, index, C.byref(used))

    check(seen > 0, f"live preview: {seen} of {n} parts")
    LIB.nfp_cancel()
    since = time.time()
    worker.join(60)
    check(
        not worker.is_alive() and result.get("rc", 0) > 0,
        f"stopped after {time.time() - since:.1f} s",
    )
    bad = unsound(parts, sheets, result, {}) if result else ["no result"]
    check(not bad, "the layout after a stop is sound" + "".join("\n        " + b for b in bad[:5]))


random_jobs()
small_jobs()
fitness()
old_callers()
stop_and_preview()
print(f"\n{len(FAILS)} failure(s)")
sys.exit(1 if FAILS else 0)
