"""Tests the order of parts (NfpOptions.inputOrder: 0 off, 1 loose, 2 strict) on random jobs. Needs shapely.

    python strict_order_test.py NFP_LIB [--quick] [--part 1/4] [--base OLD_LIB] [--table]

Strict, on the final result of nfp_nest_ex with every mix of the other options:
  - the sheet number never falls from one part (or copy) to the next
  - a part goes to the next sheet that can take it: the sheets in between cannot
  - a part is left out only when no sheet from there on can take it, and the parts after it are still placed
  - no overlap, distances kept, nothing off the sheet, rotation limits kept, same seed gives the same layout
--base: off and loose give the layouts of another build bit for bit.
--table: sheets and length that loose and strict need, compared with off, on ten jobs.
"""

import argparse
import ctypes as C
import math
import random
import sys
from pathlib import Path

from shapely.geometry import Polygon

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "tools"))
sys.path.append(str(Path(__file__).resolve().parents[2] / "core" / "tests"))
from input_order_test import DEFAULTS  # noqa: E402
from input_order_test import Params  # noqa: E402
from input_order_test import ell  # noqa: E402
from input_order_test import ngon  # noqa: E402
from input_order_test import rect  # noqa: E402
from shares import mine  # noqa: E402

FIELDS = "structSize inputOrder simplifiedSearch extendedSearch skipHoles tidy blocks thinOutlines exactFit".split()
FAILS = []


class Options(C.Structure):
    _fields_ = [(n, C.c_int) for n in FIELDS]


def solve(lib, parts, sheets, order, options=None, **over):
    def ints(v):
        return (C.c_int * max(1, len(v)))(*v)

    def dbls(v):
        return (C.c_double * max(1, len(v)))(*v)

    def flat(rings):
        return [c for r in rings for p in r for c in p]

    ph, sh = (
        [h for p in parts for h in p.get("holes", [])],
        [h for s in sheets for h in s.get("holes", [])],
    )
    n = sum(p["qty"] for p in parts)
    tx, ty, an = ((C.c_double * n)() for _ in range(3))
    sid, idx = (C.c_int * n)(), (C.c_int * n)()
    ns, fit = C.c_int(), C.c_double()
    opt = Options(**{**dict(structSize=C.sizeof(Options), inputOrder=order), **(options or {})})
    rc = lib.nfp_nest_ex(
        len(parts),
        ints([len(p["outer"]) for p in parts]),
        dbls(flat(p["outer"] for p in parts)),
        ints([p["qty"] for p in parts]),
        ints([p.get("rotations", 0) for p in parts]),
        ints([len(p.get("holes", [])) for p in parts]),
        ints([len(h) for h in ph]),
        dbls(flat(ph)),
        len(sheets),
        ints([len(s["outer"]) for s in sheets]),
        dbls(flat(s["outer"] for s in sheets)),
        ints([len(s.get("holes", [])) for s in sheets]),
        ints([len(h) for h in sh]),
        dbls(flat(sh)),
        C.byref(Params(**{**DEFAULTS, **over})),
        C.byref(opt),
        tx,
        ty,
        an,
        sid,
        idx,
        C.byref(ns),
        C.byref(fit),
    )
    assert rc >= 0

    return dict(
        sheet=list(sid),
        idx=list(idx),
        at=[(tx[k], ty[k], an[k]) for k in range(n)],
        rc=rc,
        sheets=ns.value,
        fit=fit.value,
    )


def placed(part, at):
    c, s = math.cos(math.radians(at[2])), math.sin(math.radians(at[2]))

    def move(ring):
        return [(c * x - s * y + at[0], s * x + c * y + at[1]) for x, y in ring]

    return Polygon(move(part["outer"]), [move(h) for h in part.get("holes", [])])


def faults(lib, parts, sheets, r, over, limited):
    """What is wrong with a strict layout; limited: a time limit may have ended the search early."""
    out = []
    which = [i for i, p in enumerate(parts) for _ in range(p["qty"])]

    if r["idx"] != which:
        return ["index mapping"]

    alone = {}

    def takes(i, s):  # can sheet s take part i while it is empty?
        if (i, s) not in alone:
            alone[i, s] = (
                solve(lib, [dict(parts[i], qty=1)], [sheets[s]], 0, **dict(over, timeBudgetSecs=0))[
                    "rc"
                ]
                > 0
            )

        return alone[i, s]

    now = -1  # no sheet has a part yet

    for k, (i, s) in enumerate(zip(which, r["sheet"])):
        if s < 0:
            if not limited and any(takes(i, t) for t in range(now + 1, len(sheets))):
                out.append(f"copy {k} is left out though a later sheet can take it")

            continue

        if s < now:
            out.append(f"copy {k} on sheet {s} after sheet {now}")

        for t in range(now + 1, s):
            if takes(i, t):
                out.append(f"copy {k} on sheet {s} though sheet {t} can take it")

        now = max(now, s)

    return out + unsound(parts, sheets, r, over)


def unsound(parts, sheets, r, over):
    """Overlaps, distances, parts off the sheet and wrong angles, whatever the order."""
    out, which = [], [i for i, p in enumerate(parts) for _ in range(p["qty"])]
    small = min(math.sqrt(Polygon(p["outer"]).area) for p in parts)
    on = {}

    for k, (i, s) in enumerate(zip(which, r["sheet"])):
        if s < 0:
            continue

        n = parts[i].get("rotations", 0)

        if n and abs(r["at"][k][2] * n / 360 - round(r["at"][k][2] * n / 360)) > 1e-4:
            out.append(f"copy {k} turned by {r['at'][k][2]}")

        on.setdefault(s, []).append((k, placed(parts[i], r["at"][k])))

    gap = over.get("spacing", 0)

    for s, group in on.items():
        stock = Polygon(sheets[s]["outer"], sheets[s].get("holes", []))

        for a, (k, p) in enumerate(group):
            if p.difference(stock).area > 1e-4 * small * small:
                out.append(
                    f"copy {k} is not on its sheet: {p.difference(stock).area / small**2:.2g}"
                )

            for j, q in group[a + 1 :]:
                if p.intersection(q).area > 1e-4 * small * small:
                    out.append(
                        f"copies {k} and {j} overlap: {p.intersection(q).area / small**2:.2g}"
                    )
                elif gap and p.distance(q) < gap - 1e-3 * small:
                    out.append(f"copies {k} and {j} are {p.distance(q)} apart instead of {gap}")

    return out


def job(rng, kind):
    """Random parts and sheets in millimetres."""

    def curve(r, n=40):
        return [
            [r * math.cos(2 * math.pi * k / n), 0.6 * r * math.sin(2 * math.pi * k / n)]
            for k in range(n)
        ]

    parts = []
    plain = (
        kind == "unequal sheets" and rng.random() < 0.4
    )  # all rectangles: the rectangle packer, if the holes are too

    for _ in range(rng.randint(4, 11)):
        t = rng.random()

        if kind == "rectangles" or plain:
            p = dict(outer=rect(rng.randint(40, 420), rng.randint(40, 300)))
        elif kind in ("holes", "unequal sheets") and t < 0.3:
            w, h = rng.uniform(180, 380), rng.uniform(180, 340)
            p = dict(
                outer=rect(w, h), holes=[[[30, 30], [30, h - 30], [w - 30, h - 30], [w - 30, 30]]]
            )
        elif t < 0.4:
            p = dict(outer=ngon(rng, rng.randint(5, 9), rng.uniform(40, 170)))
        elif t < 0.65:
            p = dict(outer=ell(rng.uniform(90, 300), rng.uniform(90, 300), rng.uniform(25, 60)))
        elif t < 0.8:
            p = dict(outer=curve(rng.uniform(40, 160)))
        else:
            p = dict(outer=rect(rng.uniform(40, 350), rng.uniform(30, 160)))

        parts.append(dict(p, qty=rng.choice((1, 1, 1, 2, 3))))

        if rng.random() < 0.2:
            parts[-1]["rotations"] = rng.choice((1, 2, 4, 12))

    if rng.random() < 0.3:  # a part for no sheet
        parts.insert(
            rng.randint(0, len(parts)),
            dict(outer=rect(rng.uniform(1500, 1800), 40), qty=rng.randint(1, 2)),
        )

    sheets = []

    for _ in range(rng.choice((3, 12, 12))):
        s = dict(outer=rect(700, 500))

        if kind == "mixed sheets":
            s = rng.choice(
                (
                    dict(outer=rect(700, 500)),
                    dict(outer=rect(260, 200)),
                    dict(outer=rect(100, 60)),
                    dict(outer=rect(900, 400)),
                    dict(outer=[[0, 0], [600, 0], [600, 300], [300, 500], [0, 500]]),
                )
            )
        elif kind == "holes" and rng.random() < 0.5:
            s = dict(s, holes=[[[300, 200], [300, 300], [420, 320], [420, 200]]])
        elif kind == "unequal sheets":
            w, h = rng.choice(
                ((700, 500), (700, 500), (460, 330), (330, 460), (900, 300), (260, 200))
            )
            s, x, y = dict(outer=rect(w, h)), 0.4 * w, 0.4 * h

            if rng.random() < 0.6:
                s["holes"] = [
                    [[x, y], [x, y + 60], [x + 90, y + (60 if plain else 80)], [x + 90, y]]
                ]

        sheets.append(s)

    return parts, sheets


def in_metres(shapes):
    def small(ring):
        return [[x / 1000, y / 1000] for x, y in ring]

    return [
        dict(s, outer=small(s["outer"]), holes=[small(h) for h in s.get("holes", [])])
        for s in shapes
    ]


def setting(rng, k):
    over = dict(
        seed=k,
        spacing=rng.choice((0, 0, 4)),
        placementType=rng.choice((1, 1, 0, 2, 3)),
        rotations=rng.choice((1, 2, 4, 8)),
        generations=rng.choice((1, 4)),
        mode=rng.choice((1, 1, 1, 2, 0)),
        numSeeds=2,
        exactNfp=rng.choice((1, 1, 0)),
        compactionPasses=rng.choice((0, -1)),
        tryAllRotations=rng.choice((1, 1, 0)),
    )

    if over["mode"] == 0:  # as the first engine: angles come from the genes alone and need not fit
        over.update(tryAllRotations=1, spacing=0)

    # as the plug-in calls the engine, or a random mix
    options = (
        dict(tidy=1, blocks=1, thinOutlines=1, exactFit=1)
        if rng.random() < 0.5
        else {n: rng.randint(0, 1) for n in FIELDS[2:]}
    )

    return over, options


KINDS = ("rectangles", "concave", "holes", "mixed sheets", "unequal sheets")


def check(ok, what):
    print(("ok    " if ok else "FAIL  ") + what, flush=True)

    if not ok:
        FAILS.append(what)


def test_strict(lib, count):
    for kind in KINDS:
        for metres in (False, True):
            if not mine():
                continue

            bad, limited_runs, left = [], 0, 0

            for k in range(count):
                rng = random.Random(f"{kind} {k}")
                parts, sheets = job(rng, kind)
                over, options = setting(rng, k)
                limited = rng.random() < 0.25

                if limited:
                    over.update(timeBudgetSecs=rng.choice((0.02, 0.2, 0.5)), generations=1000)

                if metres:  # as the core hands a job in metres to the engine: see nfp_enlargement
                    parts, sheets = in_metres(parts), in_metres(sheets)
                    over.update(
                        spacing=over["spacing"] / 1000, curveTolerance=0.72e-3, clipperScale=1e8
                    )

                r = solve(lib, parts, sheets, 2, options, **over)
                found = faults(lib, parts, sheets, r, over, limited)

                if not limited and solve(lib, parts, sheets, 2, options, **over) != r:
                    found.append("another layout for the same seed")

                bad += [f"job {k} {over} {options}: {f}" for f in found]
                limited_runs += limited
                left += r["sheet"].count(-1)

            check(
                not bad,
                f"strict, {kind}, {'m' if metres else 'mm'}: {count} jobs, {limited_runs} with a time limit, "
                f"{left} parts left out" + "".join("\n        " + b for b in bad[:6]),
            )


def passed_sheets(lib, kind, numbers):
    """Settings of the plug-in on sheets that are not alike. The searches that try every part as its box or at one
    angle, and parts of which only 8 of their 12 angles were tried, passed sheets that take the part."""
    bad, numbers = [], [k for k in numbers if mine()]

    for k in numbers:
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
        options = dict(thinOutlines=1, exactFit=1, tidy=pairs, blocks=pairs)
        r = solve(lib, parts, sheets, 2, options, **over)
        bad += [f"job {k}: {f}" for f in faults(lib, parts, sheets, r, over, False)]

        if solve(lib, parts, sheets, 2, dict(options, extendedSearch=1), **over) != r:
            bad.append(f"job {k}: the extended search is not for a strict order")

    check(
        not bad,
        f"no sheet passed that takes the part, {kind}: {len(numbers)} jobs"
        + "".join("\n        " + b for b in bad[:6]),
    )


def rare_steps(lib):
    # beside the hole of the sheet the long part fits only as drawn or upside down; the others give
    # many different angles
    sheet = dict(outer=rect(400, 300), holes=[[[100, 60], [100, 280], [380, 280], [380, 60]]])
    bad = []

    for steps in (12, 24, 36):
        for own in (0, steps):
            for seed in range(3):
                part = dict(
                    outer=rect(380, 40),
                    qty=1,
                    rotations=own,
                    holes=[[[5, 5], [5, 10], [10, 10], [10, 5]]],
                )
                r = solve(
                    lib,
                    [part] * 3,
                    [sheet, dict(outer=rect(700, 700))],
                    2,
                    dict(exactFit=1),
                    seed=seed,
                    rotations=steps,
                    generations=1,
                )

                if r["sheet"][0] != 0:
                    bad.append(f"{steps} steps, own {own}, seed {seed}: {r['sheet']}")

    check(
        not bad,
        "a step that fits beside a sheet hole is found among 12 to 36"
        + "".join("\n        " + b for b in bad[:6]),
    )


def test_rules(lib):
    big, small = dict(outer=rect(100, 100)), dict(outer=rect(30, 30))

    def part(w, h, qty=1):
        return dict(outer=rect(w, h), qty=qty)

    def cut(w, h, qty=1):
        return dict(
            outer=[[0, 0], [w, 0], [w, h - 2], [w - 2, h], [0, h]], qty=qty
        )  # not for the rectangle packer

    for name, p in (("rectangles", part), ("other parts", cut)):

        def run(parts, sheets, order=2):
            return solve(lib, parts, sheets, order)["sheet"]

        check(
            run([p(90, 90), p(80, 80), p(8, 8)], [big] * 3) == [0, 1, 1],
            f"{name}: no later part goes back",
        )
        check(
            run([p(90, 90), p(80, 80), p(8, 8)], [big] * 3, 1) == [0, 1, 0],
            f"{name}: loose fills the gap",
        )
        check(
            run([p(90, 90), p(150, 20), p(8, 8)], [big] * 3) == [0, -1, 0],
            f"{name}: a part for no sheet closes none",
        )
        check(
            run([p(90, 90), p(50, 50), p(20, 20)], [big, small, big, small]) == [0, 2, 2],
            f"{name}: the next sheet that can take the part",
        )
        check(
            run([p(60, 60), p(20, 20, 3), p(70, 70), p(20, 20)], [big] * 4) == [0, 0, 0, 0, 1, 1],
            f"{name}: copies follow each other",
        )
        check(
            run([p(30, 30, 2), p(95, 60), p(90, 90)], [big] * 2) == [0, 0, 0, 1],
            f"{name}: placed anew before the sheet is closed",
        )


def not_worse(parts, sheets, old, new, over):
    """A job whose parts have holes, order off: parts are put into the holes as blocks since, so a layout may differ
    from a base from before. Then it is sound, places no part fewer and needs no sheet more."""

    def used(r):
        return len({s for s in r["sheet"] if s >= 0})

    if (
        new["idx"] != old["idx"]
        or new["rc"] < old["rc"]
        or (new["rc"] == old["rc"] and used(new) > used(old))
    ):
        return False

    which = [i for i, p in enumerate(parts) for _ in range(p["qty"])]
    on, gap = {}, over.get("spacing", 0)

    for k, (i, s) in enumerate(zip(which, new["sheet"])):
        if s >= 0:
            on.setdefault(s, []).append(placed(parts[i], new["at"][k]))

    for s, group in on.items():
        stock = Polygon(sheets[s]["outer"], sheets[s].get("holes", []))

        for a, p in enumerate(group):
            if p.difference(stock).area > 1e-4 * p.area:
                return False

            for q in group[a + 1 :]:
                if p.intersection(q).area > 1e-4 * min(p.area, q.area) or (
                    gap and p.distance(q) < gap - 1e-3 * gap - 1e-6
                ):
                    return False

    return True


def value(parts, sheets, r):
    """What on_core::better compares, lower is better: parts left out, area of the sheets in use, the largest rest behind a straight cut."""
    which, box, area, rest = [i for i, p in enumerate(parts) for _ in range(p["qty"])], {}, 0, 0

    for k, s in enumerate(r["sheet"]):
        if s >= 0:
            b, c = placed(parts[which[k]], r["at"][k]).bounds, box.get(s, (1e9, 1e9, -1e9, -1e9))
            box[s] = (min(b[0], c[0]), min(b[1], c[1]), max(b[2], c[2]), max(b[3], c[3]))

    for s, (x0, y0, x1, y1) in box.items():
        outer = Polygon(sheets[s]["outer"])
        u0, v0, u1, v1 = outer.bounds
        net = outer.area - sum(Polygon(h).area for h in sheets[s].get("holes", []))
        area += net
        rest = max(
            rest,
            net
            * max(
                0,
                (x0 - u0) / (u1 - u0),
                (u1 - x1) / (u1 - u0),
                (y0 - v0) / (v1 - v0),
                (v1 - y1) / (v1 - v0),
            ),
        )

    return len(r["sheet"]) - r["rc"], round(area, 1), -round(rest, 1)


def test_base(lib, base, count):
    for order, word in ((0, "off"), (1, "loose")):
        bad, other, better = [], 0, 0

        def chosen_better(parts, sheets, options, over):
            """Pairs or not: the largest rest on any sheet decides since 2.111, before the tidy finish, and without pairs all is as before."""
            new, old = (
                [
                    solve(engine, parts, sheets, 0, {**options, **o}, **over)
                    for o in (dict(tidy=0), dict(blocks=0))
                ]
                for engine in (lib, base)
            )

            return new[1] == old[1] and value(parts, sheets, new[0]) < value(parts, sheets, old[0])

        for kind in KINDS:
            for k in range(count):
                rng = random.Random(f"{kind} {k}")
                parts, sheets = job(rng, kind)
                over, options = setting(rng, k)
                options["extendedSearch"] = 0  # that search may change, the classic one may not

                if over["mode"] == 0:  # its no-fit polygons are built in another way since 2.110
                    continue

                over["useParallel"] = 0
                over["sheetSpacing"] = (
                    over["spacing"] / 2
                )  # with less, parts could lie over the corners of a sheet hole up to 2.110
                new, old = (
                    solve(lib, parts, sheets, order, options, **over),
                    solve(base, parts, sheets, order, options, **over),
                )

                if new == old:
                    continue

                if (
                    order == 0
                    and any(p.get("holes") for p in parts)
                    and not_worse(parts, sheets, old, new, over)
                ):
                    other += 1
                elif (
                    order == 0
                    and options.get("blocks")
                    and chosen_better(parts, sheets, options, over)
                ):
                    better += 1
                else:
                    bad.append(f"{kind} {k}")

        check(
            not bad,
            f"{word}: up to {count * len(KINDS)} layouts as in the base"
            + (f" ({other} with parts in holes differ and are not worse)" if other else "")
            + (f" ({better} where the choice of pairs is better)" if better else "")
            + (f"; not {bad}" if bad else ""),
        )


def table(lib):
    print(
        "\nTen jobs, three seeds each, settings of the plug-in. Sheets 700 x 500, mean of the seeds; length = used length over all sheets"
    )
    print(
        f"{'job':<34}{'copies':>7}{'off':>7}{'loose':>7}{'strict':>7}{'length off':>12}{'loose':>8}{'strict':>8}"
    )
    total = [[0, 0], [0, 0], [0, 0]]

    for j in range(10):
        rng = random.Random(100 + j)
        kind = ("rectangles", "concave")[j % 2]
        parts = [
            p for _ in range(5) for p in job(rng, kind)[0] if max(x for x, _ in p["outer"]) < 1000
        ]

        for p in parts:
            p.pop("rotations", None)

        def area(p):
            return -Polygon(p["outer"]).area

        label = "as given"

        if j >= 6:
            parts.sort(key=area, reverse=j >= 8)
            label = "smallest first" if j >= 8 else "largest first"

        row = []

        for order in (0, 1, 2):
            runs = [
                solve(
                    lib,
                    parts,
                    [dict(outer=rect(700, 500))] * 90,
                    order,
                    dict(tidy=1, blocks=1, thinOutlines=1, exactFit=1),
                    seed=s,
                    spacing=4,
                    compactionPasses=0,
                )
                for s in (1, 30, 77)
            ]
            length = 0

            for r in runs:
                assert min(r["sheet"]) >= 0
                right = {}

                for i, s, at in zip(r["idx"], r["sheet"], r["at"]):
                    right[s] = max(right.get(s, 0), placed(parts[i], at).bounds[2])

                length += sum(right.values()) / 3

            row.append((sum(r["sheets"] for r in runs) / 3, length))
            total[order][0] += row[-1][0]
            total[order][1] += length

        print(
            f"{kind + ', ' + label:<34}{sum(p['qty'] for p in parts):>7}"
            + "".join(f"{s:>7.1f}" for s, _ in row)
            + f"{row[0][1]:>12.0f}{row[1][1]:>8.0f}{row[2][1]:>8.0f}",
            flush=True,
        )

    print(
        f"{'all':<41}"
        + "".join(f"{s:>7.1f}" for s, _ in total)
        + "".join(f"{v:>{12 if i == 0 else 8}.0f}" for i, (_, v) in enumerate(total))
    )
    print(
        "against off: "
        + ", ".join(
            f"{w} {100 * (total[i][0] / total[0][0] - 1):+.0f} % sheets, {100 * (total[i][1] / total[0][1] - 1):+.0f} % length"
            for i, w in ((1, "loose"), (2, "strict"))
        )
    )


def main():
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    ap.add_argument("lib")
    ap.add_argument("--quick", action="store_true")
    ap.add_argument("--base")
    ap.add_argument(
        "--only-base", action="store_true", help="with --base: leave out the tests of strict"
    )
    ap.add_argument("--table", action="store_true")
    a = ap.parse_args()

    def load(path):
        return C.CDLL(str(Path(path).resolve()))

    lib = load(a.lib)

    if not a.only_base:
        for test in (test_rules, rare_steps):
            if mine():
                test(lib)

        few = 10 if a.quick else 150
        passed_sheets(lib, "holes", [80, 124, 192, 211, 341, 344, 876, 1063, *range(few)])
        passed_sheets(lib, "unequal sheets", [54, 141, 207, 320, 719, 1169, *range(few)])
        test_strict(lib, 8 if a.quick else 50)

    if a.base:
        test_base(lib, load(a.base), 6 if a.quick else 25)

    if a.table:
        table(lib)

    print(f"\n{len(FAILS)} failure(s)")

    return 1 if FAILS else 0


if __name__ == "__main__":
    sys.exit(main())
