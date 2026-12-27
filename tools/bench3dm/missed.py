"""Places that a finished layout leaves unused: which part still fits somewhere, and what that would save.

    python tools/bench3dm/missed.py LAYOUT.json [more.json ...] [--out rows.jsonl] [--save FOLDER]

LAYOUT.json is what `bench.py --keep` writes: {"job": opennest.job/1, "placements": [...]}. Every part that was left out
or lies on a later sheet is tried on every earlier sheet: all positions, in the free space and in the holes of placed
parts, with spacing and margin, at the allowed angles. A part that may turn freely is tried at its present angle, with
its edges along the edges of the free space, and every 5 degrees. missed_fit.cpp does the geometry, on its own (Clipper2 from this
repository, built once with g++). The numbers per layout:

    fits        copies that fit on an earlier sheet as the layout stands (each alone); left_out: copies without a sheet that fit
    sheets      used sheets, and after all such copies were moved, one after the other
    filled      points of filled material (bench.py), and after the moves. The front parts of the last sheet, or of the strip, are
                then also moved back as long as the used length gets shorter
    gap, edge   smallest distances found, of parts and to the sheet edge; loose: copies whose nearest neighbour or edge is
                further away than wanted, by more than a hundredth of the middle part size
A layout after the moves is checked by tools/validation/layout_validator.py like every other one.
"""

import argparse
import ctypes as C
import hashlib
import json
import math
import statistics
import subprocess
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
sys.path[:0] = [str(HERE), str(ROOT / "tools" / "validation")]
import bench  # noqa: E402
import bench_jobs  # noqa: E402

TOL = 1e-6  # of the sheet size, as in bench.py
ANGLES = 240  # most angles of a freely turning part


def library():
    source, clipper = HERE / "missed_fit.cpp", ROOT / "src" / "cpp" / "third_party"
    target = (
        ROOT
        / "build"
        / "bench"
        / f"missed_{hashlib.sha256(source.read_bytes()).hexdigest()[:10]}.so"
    )

    if not target.exists():
        target.parent.mkdir(parents=True, exist_ok=True)
        files = [
            str(clipper / "clipper2" / f"clipper.{n}.cpp") for n in ("engine", "offset", "rectclip")
        ]
        subprocess.run(
            [
                "g++",
                "-std=c++17",
                "-O2",
                "-shared",
                "-fPIC",
                f"-I{clipper}",
                "-o",
                str(target),
                str(source),
                *files,
            ],
            check=True,
        )

    lib = C.CDLL(str(target))
    lib.mf_space.restype, lib.mf_area.restype = C.c_void_p, C.c_double

    return lib


LIB = None


def ints(v):
    return (C.c_int * max(1, len(v)))(*v)


def dbls(v):
    return (C.c_double * max(1, len(v)))(*v)


def flat(rings):
    return ints([len(r) for r in rings]), dbls([v for r in rings for p in r for v in p])


def moved(p, r):
    c, s = math.cos(r["angle"]), math.sin(r["angle"])
    return [
        [(c * x - s * y + r["tx"], s * x + c * y + r["ty"]) for x, y in ring]
        for ring in [p["outer"], *(p.get("holes") or [])]
    ]


class Layout:
    def __init__(self, job, placements):
        global LIB
        LIB = LIB or library()
        self.job = dict(job, measure=job.get("measure", "sheets"))
        self.parts = {p["id"]: p for p in job["parts"]}
        self.sheets = [s for s in job["sheets"] for _ in range(s.get("count", 1))]
        self.at = [dict(r) for r in placements]
        self.size = max(max(v) - min(v) for s in self.sheets for v in zip(*s["outer"]))
        self.tol = TOL * (bench_jobs.HEIGHT if self.job["measure"] == "length" else self.size)
        self.area = {
            k: abs(bench_jobs.part_area(dict(p, holes=p.get("holes") or [])))
            for k, p in self.parts.items()
        }
        thin = [
            2
            * self.area[k]
            / sum(math.dist(a, b) for a, b in zip(p["outer"], p["outer"][1:] + p["outer"][:1]))
            for k, p in self.parts.items()
        ]
        self.step = min(max(min(thin) / 8, self.size / 1000), self.size / 250)
        self.spaces = {}

    def on(self, sheet):
        return [r for r in self.at if r["sheet"] == sheet]

    def used(self):
        return sorted({r["sheet"] for r in self.at if r["sheet"] >= 0})

    def space(self, sheet, without=None):
        """The free space of a sheet, kept until something on it moves."""

        if without is None and sheet in self.spaces:
            return self.spaces[sheet]

        s, rings, kind, keep = self.sheets[sheet], [], [], []

        for k, r in enumerate([s["outer"], *(s.get("holes") or [])]):
            rings.append(r), kind.append(min(k, 1)), keep.append(self.job.get("margin", 0))

        for r in self.on(sheet):
            if r is not without:
                for k, ring in enumerate(moved(self.parts[r["part"]], r)):
                    (
                        rings.append(ring),
                        kind.append(3 if k else 2),
                        keep.append(self.job.get("spacing", 0)),
                    )

        sizes, xy = flat(rings)
        h = C.c_void_p(
            LIB.mf_space(
                len(rings),
                sizes,
                ints(kind),
                dbls(keep),
                xy,
                C.c_double(self.tol),
                C.c_double(self.step),
            )
        )

        if without is None:
            self.spaces[sheet] = h

        return h

    def changed(self, *sheets):
        for s in sheets:
            if s in self.spaces:
                LIB.mf_free(self.spaces.pop(s))

    def fit(self, space, part, angle=None, goal=0, box=None, only=False):
        """(angle, tx, ty, play) of a place, or None. only: just this angle."""
        p, out = self.parts[part], dbls([0.0] * 4)
        sizes, xy = flat([p["outer"], *(p.get("holes") or [])])
        steps = p.get("rotations") or 0
        first = [] if angle is None or (steps and not only) else [angle]
        far = 1e9 * self.size
        n = LIB.mf_fit(
            space,
            1 + len(p.get("holes") or []),
            sizes,
            xy,
            -1 if only else steps,
            len(first),
            dbls(first),
            ANGLES,
            dbls(box or [-far, -far, far, far]),
            goal,
            out,
        )

        return tuple(out) if n else None

    def place(self, r, sheet, found):
        self.changed(sheet, r["sheet"])
        r.update(sheet=sheet, angle=found[0], tx=found[1], ty=found[2])

    def measure(self):
        return bench.measure(self.job, self.at)

    # ---- what is missed
    def fits(self):
        """Every copy that fits on an earlier sheet (a copy without a sheet: on any), with the first such sheet."""
        out, known, used = [], {}, self.used()

        for r in sorted(self.at, key=lambda r: -self.area[r["part"]]):
            for sheet in used + (
                [s for s in range(len(self.sheets)) if s not in used] if r["sheet"] < 0 else []
            ):
                if 0 <= r["sheet"] <= sheet:
                    break

                key = (r["part"], sheet)

                if key not in known:
                    known[key] = self.fit(
                        self.space(sheet), r["part"], r["angle"] if r["sheet"] >= 0 else None
                    )

                if known[key]:
                    out.append(
                        {
                            "part": r["part"],
                            "copy": r["copy"],
                            "from": r["sheet"],
                            "to": sheet,
                            "area": self.area[r["part"]],
                            "angle": round(math.degrees(known[key][0]) % 360, 3),
                            "tx": known[key][1],
                            "ty": known[key][2],
                            "play": known[key][3],
                        }
                    )
                    break

        return out

    def move_to_earlier(self, donors, targets):
        """Copies of the donor sheets go to the first target sheet with a place, large ones first, to its lower left."""
        count, never = 0, set()

        for r in sorted(
            (r for r in self.at if r["sheet"] in donors), key=lambda r: -self.area[r["part"]]
        ):
            for sheet in targets(r["sheet"]):
                if (r["part"], sheet) in never:
                    continue

                found = self.fit(
                    self.space(sheet), r["part"], r["angle"] if r["sheet"] >= 0 else None
                )

                if not found:
                    never.add((r["part"], sheet))
                    continue

                self.place(
                    r,
                    sheet,
                    self.fit(self.space(sheet), r["part"], found[0], 1, only=True) or found,
                )
                count += 1
                break

        return count

    def empty_sheets(self):
        """Tries to empty whole sheets, the one with the least on it first, for a minute at most. Returns how many."""
        saved, end = 0, time.process_time() + 60
        room = {
            s: abs(bench_jobs.area(self.sheets[s]["outer"]))
            - sum(abs(bench_jobs.area(h)) for h in self.sheets[s].get("holes") or [])
            for s in self.used()
        }

        for sheet in sorted(
            self.used(), key=lambda s: sum(self.area[r["part"]] for r in self.on(s))
        ):
            others = [s for s in self.used() if s != sheet]

            if not others:
                break

            if sum(room[s] for s in others) < sum(
                self.area[r["part"]] for r in self.at if r["sheet"] >= 0
            ):
                continue

            before = [dict(r) for r in self.at]

            for r in sorted(
                self.on(sheet), key=lambda r: -self.area[r["part"]]
            ):  # the first that finds no place ends it
                for s in others if time.process_time() < end else []:
                    found = self.fit(self.space(s), r["part"], r["angle"])

                    if found:
                        self.place(
                            r,
                            s,
                            self.fit(self.space(s), r["part"], found[0], 1, only=True) or found,
                        )
                        break
                else:
                    break

            if self.on(sheet):
                for r, old in zip(self.at, before):
                    if r != old:
                        self.changed(r["sheet"], old["sheet"])
                        r.update(old)
            else:
                saved += 1

        return saved

    def shorten(self, most=40):
        """Moves the front parts of the last sheet (or of the strip) back while its used length gets shorter."""
        used = self.used()

        if not used:
            return 0

        def box(rs):
            return [
                f(v)
                for f, k in ((min, 0), (min, 1), (max, 0), (max, 1))
                for v in [[q[k] for r in rs for q in moved(self.parts[r["part"]], r)[0]]]
            ]

        rest = {}

        for s in used:
            b, (xs, ys) = box(self.on(s)), zip(*self.sheets[s]["outer"])
            w, h = max(xs) - min(xs), max(ys) - min(ys)
            ways = {
                1: (b[2] - min(xs)) / w,
                2: (b[3] - min(ys)) / h,
                3: (max(xs) - b[0]) / w,
                4: (max(ys) - b[1]) / h,
            }
            way = 1 if self.job["measure"] == "length" else min(ways, key=ways.get)
            rest[s] = ((1 - ways[way]) * w * h, way)

        sheet = max(rest, key=lambda s: rest[s][0])
        way, count, side = rest[sheet][1], 0, {1: 2, 2: 3, 3: 0, 4: 1}[rest[sheet][1]]
        sign = 1 if way < 3 else -1

        while count < most:
            r = max(self.on(sheet), key=lambda r: sign * box([r])[side])
            limit, far = box([r])[side], 1e9 * self.size
            window = [-far, -far, far, far]
            window[side] = limit - sign * max(20 * self.tol, 1e-5 * self.size)
            space = self.space(sheet, without=r)
            found = self.fit(space, r["part"], r["angle"], way, window)
            LIB.mf_free(space)

            if not found:
                break

            self.place(r, sheet, found)
            count += 1

        return count

    def gaps(self):
        """Smallest distances, and copies with room on all sides."""
        import shapely

        between, edge, loose, spare = math.inf, math.inf, 0, []
        spacing, margin = self.job.get("spacing", 0), self.job.get("margin", 0)
        middle = math.sqrt(statistics.median(self.area.values()))

        for s in self.used():
            shapes = [
                shapely.Polygon(q[0], q[1:])
                for q in (moved(self.parts[r["part"]], r) for r in self.on(s))
            ]
            border = shapely.union_all(
                [
                    shapely.LinearRing(q)
                    for q in [self.sheets[s]["outer"], *(self.sheets[s].get("holes") or [])]
                ]
            )
            tree = shapely.STRtree(shapes)

            for k, a in enumerate(shapes):
                near = [j for j in tree.query(a.buffer(spacing + 0.1 * middle)) if j != k]
                d, e = (
                    min((a.distance(shapes[j]) for j in near), default=math.inf),
                    a.distance(border),
                )
                between, edge = min(between, d), min(edge, e)
                extra = min(d - spacing, e - margin)
                loose += extra > 0.01 * middle
                spare.append(min(extra, 0.1 * middle) / middle)

        return {
            "gap": between if between < math.inf else None,
            "edge": edge,
            "loose": loose,
            "extra": round(100 * statistics.fmean(spare), 3),
        }


def examine(job, placements, save=None):
    start = time.process_time()
    x = Layout(job, placements)
    before, row = x.measure(), {}
    row["gaps"] = x.gaps()
    fits = x.fits()
    row["fits"], row["left_out"] = (
        [f for f in fits if f["from"] >= 0],
        [f for f in fits if f["from"] < 0],
    )
    row["moved"] = 0

    if row["left_out"]:
        row["moved"] += x.move_to_earlier(
            {-1}, lambda s: x.used() + [k for k in range(len(x.sheets)) if k not in x.used()]
        )

    row["emptied"] = x.empty_sheets()
    more = len(row["fits"])

    while more:  # a sheet that gave parts away has room for parts of later ones
        more = x.move_to_earlier(set(x.used()[1:]), lambda s: [k for k in x.used() if k < s])
        row["moved"] += more

    middle = x.measure()
    row["shortened"] = x.shorten()
    after = x.measure()
    row.update(
        valid=[before["valid"], after["valid"]],
        sheets=[before["sheets"], after["sheets"]],
        placed=[before["placed"], after["placed"]],
        parts=before["parts"],
        filled=[before["filled"], middle["filled"], after["filled"]],
        seconds=round(time.process_time() - start, 1),
    )

    if not after["valid"]:
        row["violations"] = after["violations"]

    if save:
        Path(save).write_text(json.dumps({"job": job, "placements": x.at}))

    return row


def main():
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    ap.add_argument("layouts", nargs="+")
    ap.add_argument(
        "--out", help="rows are added here; a layout that is there already is not examined again"
    )
    ap.add_argument("--save", help="folder for the layouts after the moves")
    a = ap.parse_args()
    out = Path(a.out) if a.out else None
    done = (
        {json.loads(line)["layout"] for line in out.read_text().splitlines()}
        if out and out.exists()
        else set()
    )

    if a.save:
        Path(a.save).mkdir(parents=True, exist_ok=True)

    for name in map(Path, a.layouts):
        if name.stem in done:
            continue

        doc = json.loads(name.read_text())
        row = {
            "layout": name.stem,
            **examine(doc["job"], doc["placements"], Path(a.save) / name.name if a.save else None),
        }

        if out:
            with out.open("a") as f:
                f.write(json.dumps(row) + "\n")

        g = row["gaps"]
        print(
            f"{name.stem:42} fits {len(row['fits']):2} left out that fit {len(row['left_out'])}  sheets {row['sheets'][0]} -> {row['sheets'][1]}  "
            f"filled {row['filled'][0]:.2f} -> {row['filled'][1]:.2f} -> {row['filled'][2]:.2f}  gap {g['gap'] if g['gap'] is None else round(g['gap'], 4)} "
            f"edge {g['edge']:.4f} loose {g['loose']}  valid {row['valid'][1]}  {row['seconds']} s",
            flush=True,
        )


if __name__ == "__main__":
    main()
