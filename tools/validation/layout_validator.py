"""Independent final-layout validator for OpenNest (written from the requirements, not from solver code).

    python -I tools/validation/layout_validator.py JOB RESULT [--tol 1e-6] [--angle-tol 1e-6]
           [--curve-error 0] [--rings original|nesting] [--out verdict.json] [--quiet]

JOB / RESULT are either `opennest.bench3dm.instance/1` + `opennest.bench3dm.placements/1`, or
`opennest.job/1` + `opennest.result/1`. Needs numpy only; it shares no code and no geometry library with
the solver or with tools/bench3dm (those use shapely/GEOS).

Requirements checked, always on the ORIGINAL outlines (never the clearance-offset ones):
  R1 parts on one sheet do not overlap; a part may lie in another part's hole
  R2 parts keep `clearance` to each other, hole walls included
  R3 parts lie on the sheet, outside its keep-outs, and keep `margin` to the sheet edge and the keep-outs
  R4 every placement is a finite rigid motion (no mirror, no scale) at a permitted rotation
  R5 every placement names an existing part copy and an existing sheet, each copy at most once

Verdict:
  geometry_valid  R1..R3 hold for everything that is placed
  records_valid   R4 and R5 hold (and every copy is mentioned, placed or explicitly unplaced)
  complete        every required copy is placed exactly once
  valid           geometry_valid and records_valid (an incomplete layout can be valid)
Exit code: 0 valid and complete, 3 valid but incomplete, 1 invalid, 2 unusable input.

Arithmetic. A gap g passes when g >= required - tol, equality included. Gaps are computed in double
precision together with a bound on their rounding error; a segment pair closer to the threshold than that
bound is decided again in rational arithmetic, with sin/cos to about 60 digits. When the required gap is not
larger than tol (parts may touch) the test is on penetration instead: a boundary point of one part lying
more than `tol` deep in the material of the other is an overlap. `--curve-error e` states that the true
curves can be up to e away from the given polylines; part gaps are then reduced by 2e and margins by e.
"""

from __future__ import annotations

import argparse
import json
import math
import sys
from fractions import Fraction
from pathlib import Path

import numpy as np

VERDICT_SCHEMA = "opennest.verdict/1"
U = 2.0**-53
GEOMETRY_KINDS = ("overlap", "clearance", "outside_sheet", "margin", "in_keepout", "keepout_margin")


class InputError(ValueError):
    """The job itself cannot be interpreted."""


# ------------------------------------------------------------------------------------------ exact numbers
_FP = 256  # fixed-point fraction bits used for sin / cos


def exact_sincos(angle: float) -> tuple[Fraction, Fraction]:
    """(cos, sin) of a double as rationals, error far below 1e-60."""

    if angle == 0.0:
        return Fraction(1), Fraction(0)

    halvings = max(0, math.frexp(abs(angle))[1]) + 8
    guard = _FP + 4 * halvings
    one = 1 << guard
    a = Fraction(angle)
    x = (a.numerator << guard) // (a.denominator << halvings)
    x2 = (x * x) >> guard
    c = s = 0
    tc, ts, k = one, x, 0

    while tc or ts not in (0, -1):
        c += tc
        s += ts
        tc = -((tc * x2) >> guard) // ((2 * k + 1) * (2 * k + 2))
        ts = -((ts * x2) >> guard) // ((2 * k + 2) * (2 * k + 3))
        k += 1

        if k > 200:
            break

    for _ in range(halvings):
        c, s = (c * c - s * s) >> guard, (2 * c * s) >> guard

    return Fraction(c, one), Fraction(s, one)


def _sq_point_segment(p, a, b) -> Fraction:
    dx, dy = b[0] - a[0], b[1] - a[1]
    n = dx * dx + dy * dy
    t = Fraction(0)

    if n:
        t = min(Fraction(1), max(Fraction(0), ((p[0] - a[0]) * dx + (p[1] - a[1]) * dy) / n))

    ex, ey = p[0] - a[0] - t * dx, p[1] - a[1] - t * dy

    return ex * ex + ey * ey


def exact_sq_distance(a, b, c, d) -> Fraction:
    """Squared distance of the closed segments ab and cd (points are pairs of Fractions)."""

    def orient(p, q, r):
        v = (q[0] - p[0]) * (r[1] - p[1]) - (q[1] - p[1]) * (r[0] - p[0])
        return (v > 0) - (v < 0)

    if orient(a, b, c) * orient(a, b, d) < 0 and orient(c, d, a) * orient(c, d, b) < 0:
        return Fraction(0)

    return min(
        _sq_point_segment(a, c, d),
        _sq_point_segment(b, c, d),
        _sq_point_segment(c, a, b),
        _sq_point_segment(d, a, b),
    )


# ------------------------------------------------------------------------------------------------ regions
def clean_ring(points, what: str) -> np.ndarray:
    try:
        a = np.array([[float(p[0]), float(p[1])] for p in points], dtype=float).reshape(-1, 2)
    except (TypeError, ValueError, IndexError) as e:
        raise InputError(f"{what}: not a list of points ({e})") from None

    if not np.isfinite(a).all():
        raise InputError(f"{what}: non-finite coordinate")

    if len(a):
        a = a[np.any(a != np.roll(a, 1, axis=0), axis=1)]  # repeated and closing points

    return a


def ring_area(r: np.ndarray) -> float:
    if len(r) < 3:
        return 0.0

    q = r - r[0]
    n = np.roll(q, -1, axis=0)

    return abs(float(np.sum(q[:, 0] * n[:, 1] - n[:, 0] * q[:, 1]))) / 2


class Region:
    """Material bounded by an outer ring and holes, or (complement=True) everything outside one ring.

    `source` keeps what is needed to rebuild any vertex exactly: (rings, angle, tx, ty)."""

    def __init__(self, rings, complement=False, source=None, err=0.0):
        self.rings = rings
        self.complement = complement
        self.a = np.vstack(rings)
        self.b = np.vstack([np.roll(r, -1, axis=0) for r in rings])
        self.lo, self.hi = self.a.min(axis=0), self.a.max(axis=0)
        self.err = err
        self._source = source or (rings, 0.0, 0.0, 0.0)
        self._exact_t = None
        self._inner = None

    def exact_segment(self, i: int):
        rings, angle, tx, ty = self._source

        if self._exact_t is None:
            self._exact_t = (*exact_sincos(angle), Fraction(tx), Fraction(ty))

        c, s, fx, fy = self._exact_t

        for r in rings:
            if i < len(r):
                break

            i -= len(r)

        def at(k):
            x, y = Fraction(float(r[k][0])), Fraction(float(r[k][1]))
            return c * x - s * y + fx, s * x + c * y + fy

        return at(i), at((i + 1) % len(r))

    def _in_ring(self, r, p):
        a, b = r, np.roll(r, -1, axis=0)
        ay, by, py = a[None, :, 1], b[None, :, 1], p[:, None, 1]
        cross = (ay > py) != (by > py)

        with np.errstate(divide="ignore", invalid="ignore"):
            x = a[None, :, 0] + (py - ay) * (b[None, :, 0] - a[None, :, 0]) / (by - ay)

        return np.count_nonzero(cross & (p[:, None, 0] < x), axis=1) % 2 == 1

    def contains(self, p: np.ndarray) -> np.ndarray:
        inside = self._in_ring(self.rings[0], p)

        for h in self.rings[1:]:
            if len(h) >= 3:
                inside &= ~self._in_ring(h, p)

        return ~inside if self.complement else inside

    def depth(self, p: np.ndarray) -> np.ndarray:
        """Distance to the boundary for points in the material, 0 elsewhere."""
        d = point_segment(p, self.a, self.b).min(axis=1)

        return np.where(self.contains(p), d, 0.0)

    def interior_points(self) -> np.ndarray:
        """Middle of every span of a horizontal line through every slab between vertex heights."""

        if self._inner is None:
            pts = []
            ys = np.unique(self.a[:, 1])

            for y in (ys[:-1] + ys[1:]) / 2:
                m = (self.a[:, 1] > y) != (self.b[:, 1] > y)
                a, b = self.a[m], self.b[m]
                x = np.sort(a[:, 0] + (y - a[:, 1]) * (b[:, 0] - a[:, 0]) / (b[:, 1] - a[:, 1]))
                pts += [(u, y) for u in (x[:-1] + x[1:]) / 2]

            p = np.array(pts, dtype=float).reshape(-1, 2)
            self._inner = p[self.contains(p)] if len(p) else p

        return self._inner


def point_segment(p, a, b) -> np.ndarray:
    """Distances [len(p), len(a)] of points to segments."""
    d = b - a
    n = np.einsum("ij,ij->i", d, d)
    n = np.where(n > 0, n, 1.0)
    vx, vy = p[:, None, 0] - a[None, :, 0], p[:, None, 1] - a[None, :, 1]
    t = np.clip((vx * d[None, :, 0] + vy * d[None, :, 1]) / n, 0.0, 1.0)

    return np.hypot(vx - t * d[None, :, 0], vy - t * d[None, :, 1])


def _side(a, b, p):
    """Orientation of p against each segment: matrix [len(p), len(a)]."""
    d = b - a

    return np.sign(
        d[None, :, 0] * (p[:, None, 1] - a[None, :, 1])
        - d[None, :, 1] * (p[:, None, 0] - a[None, :, 0])
    )


def segment_distances(A: Region, B: Region, ia, ib) -> np.ndarray:
    a, b, c, d = A.a[ia], A.b[ia], B.a[ib], B.b[ib]
    dist = np.minimum(
        np.minimum(point_segment(a, c, d), point_segment(b, c, d)),
        np.minimum(point_segment(c, a, b), point_segment(d, a, b)).T,
    )
    # Of two edges on one line, one behind the other, rounding alone decides the sides: they cross
    # only where their boxes meet.
    boxes_meet = np.all(
        (np.minimum(a, b)[:, None] <= np.maximum(c, d)[None])
        & (np.minimum(c, d)[None] <= np.maximum(a, b)[:, None]),
        axis=2,
    )
    crossing = (
        boxes_meet
        & (_side(c, d, a) * _side(c, d, b) < 0)
        & ((_side(a, b, c) * _side(a, b, d)).T < 0)
    )

    return np.where(crossing, 0.0, dist)


def crosses_itself(rings) -> bool:
    """Any proper crossing between two edges of the given rings."""
    a, b = np.vstack(rings), np.vstack([np.roll(r, -1, axis=0) for r in rings])
    apart = _side(a, b, a) * _side(a, b, b)  # [edge i, edge j]: i on both sides of line j

    return bool(((apart < 0) & (apart.T < 0)).any())


def rounding_error(A: Region, B: Region) -> float:
    span = float(
        max(np.abs(A.lo).max(), np.abs(A.hi).max(), np.abs(B.lo).max(), np.abs(B.hi).max())
    )
    return A.err + B.err + 64 * U * span


def box_gap(A: Region, B: Region) -> float:
    d = np.maximum(0.0, np.maximum(A.lo - B.hi, B.lo - A.hi))
    return float(math.hypot(d[0], d[1]))


def _near(A: Region, B: Region, reach: float):
    lo, hi = np.minimum(A.a, A.b), np.maximum(A.a, A.b)
    return np.nonzero(np.all((lo <= B.hi + reach) & (hi >= B.lo - reach), axis=1))[0]


def boundary_gap(A: Region, B: Region, threshold):
    """(distance of the two boundaries, True when it is >= threshold, number of exact re-checks)."""
    # An upper bound from the vertices limits the segments that have to be compared.
    stride = max(1, len(A.a) // 64)
    bound = float(point_segment(A.a[::stride], B.a, B.b).min())
    ia, ib = _near(A, B, bound), _near(B, A, bound)
    best, close = bound, []
    err = rounding_error(A, B)
    t = float(threshold)
    clear = True

    for k in range(0, len(ia), 256):
        sub = ia[k : k + 256]

        if not len(ib):
            break

        d = segment_distances(A, B, sub, ib)
        best = min(best, float(d.min()))

        if (d < t - err).any():
            clear = False
        elif clear:
            i, j = np.nonzero(d <= t + err)
            close += list(zip(sub[i], ib[j]))

    if not clear or not close:
        return best, clear, 0

    limit = Fraction(threshold) ** 2

    for n, (i, j) in enumerate(close, 1):
        if exact_sq_distance(*A.exact_segment(int(i)), *B.exact_segment(int(j))) < limit:
            return best, False, n

    return best, True, len(close)


def penetration(A: Region, B: Region, tol: float) -> float:
    """How deep A's boundary reaches into B's material; values <= tol only mean "not deeper than tol".

    Along a segment of A the distance to ONE segment of B is convex, so an interval whose two ends are both
    within tol of the same B segment is within tol everywhere. Intervals without such a witness are halved."""
    worst = 0.0

    for i in range(len(A.a)) if B.complement else _near(A, B, 0.0):
        p, q = A.a[i], A.b[i]
        length = math.hypot(*(q - p))
        d, e = q - p, B.b - B.a
        den = d[0] * e[:, 1] - d[1] * e[:, 0]
        w = B.a - p

        with np.errstate(divide="ignore", invalid="ignore"):
            t = (w[:, 0] * e[:, 1] - w[:, 1] * e[:, 0]) / den
            s = (w[:, 0] * d[1] - w[:, 1] * d[0]) / den

        hit = np.isfinite(t) & (t > 0) & (t < 1) & (s >= -1e-9) & (s <= 1 + 1e-9)
        cuts = np.unique(np.concatenate(([0.0], t[hit], [1.0])))
        stack = list(zip(cuts[:-1], cuts[1:]))

        while stack:
            lo, hi = stack.pop()
            m = (lo + hi) / 2
            pts = p + np.array([[lo], [m], [hi]]) * d

            if not B.contains(pts[1:2])[0]:
                continue  # no crossing inside, so all of it is outside

            dist = point_segment(pts, B.a, B.b)
            depth = float(dist[1].min())
            worst = max(worst, depth)

            if (
                depth > tol
                or np.any((dist[0] <= tol) & (dist[2] <= tol))
                or (hi - lo) * length < tol / 16
            ):
                continue

            stack += [(lo, m), (m, hi)]

    return worst


def overlap_depth(A: Region, B: Region, tol: float) -> float:
    """Penetration of two regions. The interior points catch parts lying exactly on top of each other,
    where neither boundary enters the other's material."""
    worst = max(penetration(A, B, tol), penetration(B, A, tol))

    if worst > tol:
        return worst

    for X, Y in ((A, B), (B, A)):
        if X.complement:
            continue

        p = X.interior_points()
        p = p[np.all((p >= Y.lo) & (p <= Y.hi), axis=1)] if not Y.complement else p

        for k in range(0, len(p), 512):
            both = np.minimum(X.depth(p[k : k + 512]), Y.depth(p[k : k + 512]))
            worst = max(worst, float(both.max()))

    return worst


# -------------------------------------------------------------------------------------------------- input
def _key(x) -> str:
    return json.dumps(x, sort_keys=True)


def _num(x, what, lo=None) -> float:
    if isinstance(x, bool) or not isinstance(x, (int, float)) or not math.isfinite(x):
        raise InputError(f"{what} is not a finite number: {x!r}")

    if lo is not None and x < lo:
        raise InputError(f"{what} must be >= {lo}: {x!r}")

    return float(x)


def _count(x, what) -> int:
    if isinstance(x, bool) or not isinstance(x, (int, float)) or x != int(x) or x < 0:
        raise InputError(f"{what} is not a count: {x!r}")

    return int(x)


def load_job(doc: dict, rings: str = "original") -> dict:
    """Common form: parts {key: {id, qty, rotations, rings(copy)}}, sheets [{outer, holes}], shift."""
    schema = doc.get("schema", "")
    parts, sheets = {}, []

    if schema.startswith("opennest.bench3dm.instance/"):
        w, h = _num(doc["sheet"]["w"], "sheet.w", 0), _num(doc["sheet"]["h"], "sheet.h", 0)
        sheets = [{"outer": [[0, 0], [w, 0], [w, h], [0, h]], "holes": []}] * _count(
            doc["sheet"].get("count", 1), "sheet.count"
        )
        clearance, margin = doc.get("clearance", 0), doc.get("margin", 0)
        shift = _num(doc.get("solve_sheet", {}).get("inset", 0), "solve_sheet.inset")

        def rings_of(p):
            copies = p.get("copies") or []

            def get(copy):
                e = copies[copy].get("eval") if rings == "original" and copy < len(copies) else None
                e = e or p

                return e["outer"], e.get("holes") or []

            return get
    elif schema.startswith("opennest.job/"):
        for s in doc["sheets"]:
            sheets += [{"outer": s["outer"], "holes": s.get("holes") or []}] * _count(
                s.get("count", 1), "sheet count"
            )

        clearance, margin, shift = doc.get("spacing", 0), doc.get("margin", 0), 0.0

        def rings_of(p):
            return lambda copy: (p["outer"], p.get("holes") or [])
    else:
        raise InputError(f"unknown job schema {schema!r}")

    for i, p in enumerate(doc["parts"]):
        k = _key(p.get("id", i))

        if k in parts:
            raise InputError(f"part id {k} is used twice")

        parts[k] = {
            "id": p.get("id", i),
            "qty": _count(p.get("qty", 1), f"part {k} qty"),
            "rotations": max(0, int(p.get("rotations") or 0)),
            "rings": rings_of(p),
        }

    return {
        "parts": parts,
        "sheets": sheets,
        "shift": shift,
        "clearance": _num(clearance, "clearance", 0),
        "margin": _num(margin, "margin", 0),
    }


def load_placements(doc: dict) -> list[dict]:
    schema = doc.get("schema", "")

    if schema.startswith("opennest.bench3dm.placements/"):
        rows, angle = doc.get("instances"), "angle_rad"
    elif schema.startswith("opennest.result/"):
        rows, angle = doc.get("placements"), "angle"
    else:
        raise InputError(f"unknown result schema {schema!r}")

    if not isinstance(rows, list):
        rows = []

    return [dict(r, angle=r.get(angle)) for r in rows]


# --------------------------------------------------------------------------------------------- validation
def _int(x):
    return (
        int(x)
        if isinstance(x, (int, float))
        and not isinstance(x, bool)
        and math.isfinite(x)
        and x == int(x)
        else None
    )


def _rigid_problem(r: dict):
    for k in ("tx", "ty", "angle"):
        v = r.get(k)

        if isinstance(v, bool) or not isinstance(v, (int, float)) or not math.isfinite(v):
            return f"{k} is not a finite number"

    if r.get("mirrored") or r.get("mirror"):
        return "mirrored placement"

    for k in ("scale", "scale_x", "scale_y"):
        if k in r and r[k] != 1:
            return f"{k} = {r[k]}"

    if "matrix" in r or "transform" in r:
        return "explicit matrices are not part of either format"

    return None


def validate(
    job: dict,
    result: dict,
    tol: float = 1e-6,
    angle_tol: float = 1e-6,
    curve_error: float = 0.0,
    rings: str = "original",
) -> dict:
    if not all(math.isfinite(v) and v >= 0 for v in (tol, angle_tol, curve_error)):
        raise InputError("tolerances must be finite and >= 0")

    J = load_job(job, rings)
    rows = load_placements(result)
    violations, warnings = [], []

    def bad(kind, **info):
        violations.append({"kind": kind, **info})

    # --- records: ids, quantities, transforms, rotations
    seen, placed = {}, []

    for n, r in enumerate(rows):
        k, copy, sheet = _key(r.get("part")), _int(r.get("copy", 0)), _int(r.get("sheet"))
        name = f"{r.get('part')}#{r.get('copy', 0)}"
        part = J["parts"].get(k)

        if part is None or copy is None or not 0 <= copy < part["qty"]:
            bad("unknown_part", row=n, a=name)

            if part is None or copy is None:
                continue

        if (k, copy) in seen:
            bad("duplicate_part", row=n, a=name)

        seen.setdefault((k, copy), False)

        if sheet is not None and sheet < 0:
            continue

        if sheet is None or sheet >= len(J["sheets"]):
            bad("unknown_sheet", row=n, a=name, sheet=r.get("sheet"))
            continue

        problem = _rigid_problem(r)

        if problem:
            bad("not_rigid", row=n, a=name, sheet=sheet, detail=problem)

            if not all(
                isinstance(r.get(q), (int, float)) and math.isfinite(r[q])
                for q in ("tx", "ty", "angle")
            ):
                continue

        if part["rotations"]:
            step = 2 * math.pi / part["rotations"]
            off = abs(math.remainder(r["angle"], step))

            if off > angle_tol:
                bad(
                    "rotation",
                    row=n,
                    a=name,
                    sheet=sheet,
                    detail=f"{off:.3e} rad from a multiple of 360/{part['rotations']} deg",
                )

        seen[(k, copy)] = True
        placed.append((name, k, copy, sheet, r))

    required = [(k, c) for k, p in J["parts"].items() for c in range(p["qty"])]
    missing = [f"{J['parts'][k]['id']}#{c}" for k, c in required if (k, c) not in seen]
    unplaced = [f"{J['parts'][k]['id']}#{c}" for k, c in required if seen.get((k, c)) is False]

    for name in missing:
        bad("missing_part", a=name)

    # --- regions in sheet coordinates
    by_sheet: dict[int, list] = {}
    local = {}

    for name, k, copy, sheet, r in placed:
        if (k, copy) not in local:
            outer, holes = J["parts"][k]["rings"](
                min(copy, J["parts"][k]["qty"] - 1) if J["parts"][k]["qty"] else 0
            )
            rs = [clean_ring(outer, f"part {name} outer")] + [
                clean_ring(h, f"part {name} hole") for h in holes
            ]

            if len(rs[0]) < 3:
                raise InputError(f"part {name}: outer ring has fewer than 3 points")

            rs = [rs[0]] + [h for h in rs[1:] if len(h) >= 3]

            if crosses_itself(rs):
                warnings.append(
                    f"part {name}: input outline crosses itself (inside = even-odd rule)"
                )

            local[(k, copy)] = (rs, ring_area(rs[0]) - sum(map(ring_area, rs[1:])))

        rs, area = local[(k, copy)]
        ang, tx, ty = float(r["angle"]), float(r["tx"]) + J["shift"], float(r["ty"]) + J["shift"]
        c, s = math.cos(ang), math.sin(ang)

        if r.get("mirrored"):
            rs = [h * np.array([1.0, -1.0]) for h in rs]

        world = [
            np.column_stack((c * h[:, 0] - s * h[:, 1] + tx, s * h[:, 0] + c * h[:, 1] + ty))
            for h in rs
        ]
        reach = max(float(np.abs(h).sum(axis=1).max()) for h in rs)
        reg = Region(world, source=(rs, ang, tx, ty), err=8 * U * (reach + abs(tx) + abs(ty)))
        by_sheet.setdefault(sheet, []).append((name, reg, area))

    # --- geometry
    e2, tol_f = 2 * curve_error, Fraction(tol)
    gaps = {"part": math.inf, "edge": math.inf, "keepout": math.inf}
    stats = {"pairs_measured": 0, "exact_checks": 0}
    shortfall = 0.0

    def check(A, B, need, slot, kinds, **who):
        """need: required gap. kinds: (kind when intersecting, kind when merely too close)."""
        nonlocal shortfall

        if slot != "edge" and box_gap(A, B) > max(need, min(gaps[slot], 1e300)):
            return

        stats["pairs_measured"] += 1
        threshold = Fraction(need) - tol_f
        gap, ok, exact = boundary_gap(A, B, threshold if threshold > 0 else Fraction(0))
        stats["exact_checks"] += exact
        # Boundaries that stay apart leave three cases: apart, nested in a hole, or one in the
        # other's material.
        inside = bool(B.contains(A.rings[0][:1])[0]) or (
            not B.complement and bool(A.contains(B.rings[0][:1])[0])
        )

        if threshold > 0 and ok and not inside:
            gaps[slot] = min(gaps[slot], gap)
            shortfall = max(shortfall, need - gap)

            return

        depth = overlap_depth(A, B, tol)
        gaps[slot] = min(gaps[slot], -depth if depth > tol else gap)
        shortfall = max(shortfall, need + depth if depth > tol else need - gap)

        if depth > tol:
            bad(kinds[0], depth=depth, required=need, **who)
        elif threshold > 0:
            bad(kinds[1], gap=gap, required=need, **who)

    sheet_rows = []

    for sheet in sorted(by_sheet):
        spec, items = J["sheets"][sheet], by_sheet[sheet]
        outer = clean_ring(spec["outer"], f"sheet {sheet} outer")
        keepouts = [
            h
            for h in (clean_ring(h, f"sheet {sheet} hole") for h in spec["holes"])
            if len(h) >= 3 and ring_area(h) > 0
        ]

        if len(outer) < 3:
            raise InputError(f"sheet {sheet}: outer ring has fewer than 3 points")

        outside, zones = Region([outer], complement=True), [Region([h]) for h in keepouts]

        for i, (name, reg, _) in enumerate(items):
            check(
                reg,
                outside,
                J["margin"] + curve_error,
                "edge",
                ("outside_sheet", "margin"),
                a=name,
                sheet=sheet,
            )

            for z, zone in enumerate(zones):
                check(
                    reg,
                    zone,
                    J["margin"] + curve_error,
                    "keepout",
                    ("in_keepout", "keepout_margin"),
                    a=name,
                    keepout=z,
                    sheet=sheet,
                )

        pairs = sorted(
            (box_gap(items[i][1], items[j][1]), i, j) for i in range(len(items)) for j in range(i)
        )

        for _, i, j in pairs:
            check(
                items[j][1],
                items[i][1],
                J["clearance"] + e2,
                "part",
                ("overlap", "clearance"),
                a=items[j][0],
                b=items[i][0],
                sheet=sheet,
            )

        used, usable = sum(x[2] for x in items), ring_area(outer) - sum(map(ring_area, keepouts))
        sheet_rows.append(
            {
                "sheet": sheet,
                "parts": len(items),
                "utilisation": used / usable if usable else None,
                "part_area": used,
                "sheet_area": usable,
            }
        )

    counts: dict[str, int] = {}

    for v in violations:
        counts[v["kind"]] = counts.get(v["kind"], 0) + 1

    geometry_valid = not any(k in counts for k in GEOMETRY_KINDS)
    records_valid = not any(k not in GEOMETRY_KINDS for k in counts)
    n_placed = sum(1 for q in required if seen.get(q))
    complete = n_placed == len(required) and not (
        counts.keys() & {"duplicate_part", "unknown_part"}
    )

    if result.get("status") == "error":
        records_valid = False
        warnings.append(f"the solver reported an error: {result.get('error')}")

    claimed = result.get("n_sheets")

    if claimed is not None and claimed != len(by_sheet):
        warnings.append(f"result claims {claimed} sheets, {len(by_sheet)} are used")

    area, total = sum(s["part_area"] for s in sheet_rows), sum(s["sheet_area"] for s in sheet_rows)
    finite = {
        k: (v - (e2 if k == "part" else curve_error) if math.isfinite(v) else None)
        for k, v in gaps.items()
    }

    return {
        "schema": VERDICT_SCHEMA,
        "valid": geometry_valid and records_valid,
        "geometry_valid": geometry_valid,
        "records_valid": records_valid,
        "complete": complete,
        "required": len(required),
        "placed": n_placed,
        "unplaced": unplaced,
        "missing": missing,
        "sheets_used": len(by_sheet),
        "utilisation": area / total if total else None,
        "sheets": sheet_rows,
        "min_gap": finite["part"],
        "min_margin": finite["edge"],
        "min_keepout_margin": finite["keepout"],
        "worst_shortfall": shortfall,
        "required_clearance": J["clearance"],
        "required_margin": J["margin"],
        "tolerance": tol,
        "angle_tolerance": angle_tol,
        "curve_error": curve_error,
        "rings": rings,
        "violation_counts": counts,
        "violations": violations,
        "warnings": warnings,
        **stats,
    }


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    ap.add_argument("job")
    ap.add_argument("result")
    ap.add_argument("--tol", type=float, default=1e-6, help="length tolerance in model units")
    ap.add_argument(
        "--angle-tol", type=float, default=1e-6, help="radians, for parts with limited rotations"
    )
    ap.add_argument("--curve-error", type=float, default=0.0)
    ap.add_argument(
        "--rings",
        choices=("original", "nesting"),
        default="original",
        help="bench3dm only: near-exact curve rings (default) or the slightly larger nesting rings",
    )
    ap.add_argument("--out")
    ap.add_argument("--quiet", action="store_true")
    a = ap.parse_args(argv)

    try:
        docs = [json.loads(Path(p).read_text(encoding="utf-8-sig")) for p in (a.job, a.result)]
        v = validate(
            *docs, tol=a.tol, angle_tol=a.angle_tol, curve_error=a.curve_error, rings=a.rings
        )
    except (OSError, json.JSONDecodeError, InputError, KeyError, TypeError, AttributeError) as e:
        print(f"unusable input: {type(e).__name__}: {e}", file=sys.stderr)
        return 2

    if a.out:
        Path(a.out).write_text(json.dumps(v, indent=1), encoding="utf-8")

    if not a.quiet:
        print(
            f"valid={v['valid']} geometry_valid={v['geometry_valid']} records_valid={v['records_valid']} "
            f"complete={v['complete']} placed={v['placed']}/{v['required']} sheets={v['sheets_used']}"
        )
        print(
            f"min_gap={v['min_gap']} min_margin={v['min_margin']} min_keepout_margin={v['min_keepout_margin']} "
            f"tol={v['tolerance']} violations={v['violation_counts']}"
        )

        for x in v["violations"][:20]:
            print("  ", json.dumps(x))

        for w in v["warnings"]:
            print("   warning:", w)

    return (0 if v["complete"] else 3) if v["valid"] else 1


if __name__ == "__main__":
    sys.exit(main())
