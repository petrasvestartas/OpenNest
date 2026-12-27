"""One job with the part-by-part solver of one built version, as the interfaces call it, then an independent check.

    python drive.py VERSION_DIR JOB.json --seed 1 [--restarts 3 | --seconds 1] [--no-tidy] [--dump FILE]

VERSION_DIR holds nfp_nest.so, nest_constructive.so and src/ of that version. Prints one JSON row.
Fixed work: --restarts N with no time limit and one worker. CPU time is that of this process during the calls.
The check works with shapely on the outlines as drawn: inside the sheet less the margin, distance kept, no overlap,
own rotation numbers kept.
"""

import argparse
import ctypes as C
import hashlib
import json
import math
import sys
import time
from pathlib import Path

from shapely import affinity
from shapely.geometry import Polygon
from shapely.strtree import STRtree

Double, Int, Pointer = C.c_double, C.c_int, C.c_void_p


def fields(kind, names):
    return [(n, kind) for n in names.split()]


class Settings(C.Structure):
    _fields_ = fields(Int, "struct_size rotations mirror use_holes extra_angles input_order")


class Batch(C.Structure):
    _fields_ = (
        fields(Int, "points rings groups angle_count sheet_limit reserved")
        + fields(Double, "width height")
        + fields(Pointer, "xy ring_starts ring_sizes ring_groups ring_holes quantities mirrors angles angle_starts angle_counts")
        + fields(Int, "copies reserved2")
        + fields(Double, "scan_step scale")
    )


class Params(C.Structure):
    _fields_ = fields(Int, "struct_size max_sheets beam branch positions restarts workers seed rotations flags") + fields(Double, "time_limit scan_step scale")


class Copy(C.Structure):
    _fields_ = fields(Int, "part copy sheet mirrored") + fields(Double, "tx ty angle")


class Stats(C.Structure):
    _fields_ = fields(Int, "struct_size placed requested sheets iterations cancelled") + fields(C.c_int64, "hits misses") + fields(Double, "elapsed")


class Placement(C.Structure):
    _fields_ = fields(Double, "m00 m01 m10 m11 tx ty tz")


class Tidy(C.Structure):
    _fields_ = fields(Int, "struct_size passes pairs reserved") + fields(Double, "gap edge_gap tolerance work")


def rings_of(poly):
    return [list(r.coords)[:-1] for r in (poly.exterior, *poly.interiors)]


def c_rings(rings):
    closed = [r + r[:1] for r in rings]
    return len(closed), (Int * len(closed))(*map(len, closed)), (Double * (3 * sum(map(len, closed))))(*[c for r in closed for x, y in r for c in (x, y, 0.0)])


def grown(poly, d):
    if d == 0:
        return poly
    out = poly.buffer(d, join_style=2, mitre_limit=2.0)
    if out.geom_type != "Polygon":
        out = max(out.geoms, key=lambda g: g.area)
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("version")
    ap.add_argument("job")
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--restarts", type=int, default=3)
    ap.add_argument("--seconds", type=float, default=0.0)
    ap.add_argument("--workers", type=int, default=1)
    ap.add_argument("--flags", type=int, default=32768 | 8192 | 16384, help="search options of the interfaces")
    ap.add_argument("--no-tidy", action="store_true")
    ap.add_argument("--dump")
    ap.add_argument("--ncb", help="write the input of the first run for constructive_bench and stop")
    a = ap.parse_args()
    version = Path(a.version)
    job = json.loads(Path(a.job).read_text())
    row = {"version": version.name, "job": job["name"], "seed": a.seed, "seconds": a.seconds, "restarts": a.restarts if not a.seconds else 0}
    header = next(p for p in (version / "src/cpp/core/on_core_capi.h", version / "src" / "opennest_core" / "on_core_capi.h") if p.exists()).read_text()
    nc_header = next(
        p for p in (version / "src/cpp/constructive/include/nest_constructive.h", version / "src" / "nest_constructive_cpp" / "include" / "nest_constructive.h") if p.exists()
    ).read_text()
    core, engine = C.CDLL(str(version / "nfp_nest.so")), C.CDLL(str(version / "nest_constructive.so"))
    core.on_nest_create.restype = Pointer
    core.on_nest_error.restype = C.c_char_p
    core.on_nest_batch_shift.restype = Double
    engine.nc_last_error.restype = C.c_char_p
    order = job["order"]
    settings_text = header[header.find("typedef struct on_constructive_settings") : header.find("} on_constructive_settings")]
    if order and ("input_order" not in settings_text or (order == 2 and "262144" not in nc_header)):
        print(json.dumps(dict(row, status="n/a", note="no order of parts in this version")))
        return 0

    spacing, margin = job["spacing"], job["margin"]
    sheets, sheet_polys = [], []  # as handed over, and as drawn less the margin
    x = 0.0
    for s in job["sheets"]:
        drawn = Polygon(s["outer"], s["holes"])
        for _ in range(s["count"]):
            moved = affinity.translate(drawn, x - drawn.bounds[0], 0)
            sheets.append(rings_of(grown(moved, spacing / 2 - margin)))
            # what the handed outlines promise: half the spacing inside the handed sheet (round, as a distance is)
            sheet_polys.append(grown(moved, spacing / 2 - margin).buffer(-spacing / 2, join_style=1, quad_segs=32) if spacing else grown(moved, -margin))
            x += (drawn.bounds[2] - drawn.bounds[0]) * 1.25
    parts = [Polygon(p["outer"], p["holes"]) for p in job["parts"]]
    handed = [rings_of(grown(p, spacing / 2)) for p in parts]
    total = sum(p["qty"] for p in job["parts"])

    clock = time.process_time
    cpu_prep = cpu_solve = cpu_tidy = wall_solve = 0.0
    t0 = clock()
    j = Pointer(core.on_nest_create())
    for s in sheets:
        assert core.on_nest_add_sheet(j, 0, *c_rings(s)) >= 0
    for i, (p, rings) in enumerate(zip(job["parts"], handed)):
        assert core.on_nest_add_group(j, 0, *c_rings(rings), p["qty"], p["rotations"], i) >= 0
    cpu_prep += clock() - t0
    rotations = job["rotations"]
    settings = Settings(24 if order else 20, rotations, job["mirror"], job["holes"], 1 if rotations > 1 else 0, order)
    f = Batch()
    by_runs = hasattr(core, "on_nest_constructive_run")
    left, runs, iterations, scale, _placed_stats, misses = max(1.0, a.seconds) if a.seconds else 0.0, 0, 0, 0.0, 0, 0
    while True:
        t0 = clock()
        n = (core.on_nest_constructive_run if by_runs else core.on_nest_constructive_batch)(j, 0, C.byref(settings), C.byref(f))
        cpu_prep += clock() - t0
        if n < 0:
            print(json.dumps(dict(row, status="n/a", note=core.on_nest_error(j).decode()[:80])))
            return 0
        if by_runs and n == 0:
            break
        n = f.copies
        runs += 1
        share = max(1, f.reserved2) if by_runs else 1
        flags = a.flags | (0, 131072, 262144)[order]
        if share > 1 and not order:
            flags |= 512
        limit = max(min(1.0, left), left / share) if a.seconds else 0.0
        p = Params(64, f.sheet_limit, 8, 4, 32, 1000000 if a.seconds else a.restarts, a.workers, a.seed, rotations, flags, limit, f.scan_step, f.scale)
        if a.ncb:

            def ints(ptr, count):
                return list(C.cast(ptr, C.POINTER(Int))[:count])

            def dbls(ptr, count):
                return list(C.cast(ptr, C.POINTER(Double))[:count])

            q, m, s0, s1 = ints(f.quantities, f.groups), ints(f.mirrors, f.groups), ints(f.angle_starts, f.groups), ints(f.angle_counts, f.groups)
            r0, r1, r2, r3 = (ints(getattr(f, k), f.rings) for k in ("ring_starts", "ring_sizes", "ring_groups", "ring_holes"))
            xy, angles = dbls(f.xy, 2 * f.points), dbls(f.angles, f.angle_count)
            lines = [
                "NCB1",
                f"{f.width:.17g} {f.height:.17g}",
                f"{p.max_sheets} 8 4 32 {p.restarts} 1 {p.seed} {p.rotations} {p.flags}",
                f"{p.time_limit:.17g} {p.scan_step:.17g} {p.scale:.17g}",
                f"{f.groups} {f.rings} {f.points} {f.angle_count}",
            ]
            lines += [f"{a_} {b_} {c_} {d_}" for a_, b_, c_, d_ in zip(q, m, s0, s1)] + [f"{a_} {b_} {c_} {d_}" for a_, b_, c_, d_ in zip(r0, r1, r2, r3)]
            lines += [f"{v:.17g}" for v in xy] + [f"{v:.17g}" for v in angles]
            Path(a.ncb).write_text("\n".join(lines) + "\n")
            return 0
        out, stats = (Copy * n)(), Stats(48)
        for c in out:
            c.sheet = -1
        t0, w0 = clock(), time.monotonic()
        code = engine.nc_solve(
            Pointer(f.xy),
            f.points,
            Pointer(f.ring_starts),
            Pointer(f.ring_sizes),
            Pointer(f.ring_groups),
            Pointer(f.ring_holes),
            f.rings,
            Pointer(f.quantities),
            Pointer(f.mirrors),
            f.groups,
            Pointer(f.angles),
            Pointer(f.angle_starts),
            Pointer(f.angle_counts),
            f.angle_count,
            Double(f.width),
            Double(f.height),
            C.byref(p),
            out,
            n,
            C.byref(stats),
        )
        cpu_solve += clock() - t0
        wall_solve += time.monotonic() - w0
        if code < 0:
            print(json.dumps(dict(row, status="error", note=engine.nc_last_error().decode()[:80])))
            return 0
        iterations += stats.iterations
        misses += stats.misses
        scale = f.scale
        columns = [(Double * n)(*[getattr(c, k) for c in out]) for k in ("tx", "ty", "angle")]
        where, flipped = (Int * n)(*[c.sheet for c in out]), (Int * n)(*[c.mirrored for c in out])
        t0 = clock()
        if by_runs:
            assert core.on_nest_set_run(j, 0, *columns, where, flipped) >= 0, core.on_nest_error(j)
            left = max(0.1, left - stats.elapsed) if a.seconds else 0.0
        else:
            core.on_nest_place_mirrored(j, 0, *columns, where, flipped, n, (Int * n)(), (Placement * n)())
            assert core.on_nest_set_mirrored(j, 0, *columns, where, flipped, stats.sheets) >= 0
        cpu_prep += clock() - t0
        if not by_runs:
            break
    t0 = clock()
    left_out = core.on_nest_assemble(j)
    cpu_prep += clock() - t0
    moved = 0
    group, sheet, at = (Int * total)(), (Int * total)(), (Placement * total)()
    core.on_nest_result(j, total, group, sheet, at)
    raw = hashlib.sha1("".join(f"{g} {s} {t.m00:.7f} {t.m01:.7f} {t.tx:.5f} {t.ty:.5f};" for g, s, t in zip(group, sheet, at)).encode()).hexdigest()[:12]
    if not a.no_tidy and hasattr(core, "on_nest_tidy") and (job["holes"] or all(not p["holes"] for p in job["parts"])):
        t0 = clock()
        moved = core.on_nest_tidy(j, C.byref(Tidy(C.sizeof(Tidy), 0, 1, 0, 0, 0, 0, 0)), rotations, None)
        cpu_tidy = clock() - t0
    group, sheet, at = (Int * total)(), (Int * total)(), (Placement * total)()
    assert core.on_nest_result(j, total, group, sheet, at) == total
    refs = (Int * (2 * len(sheets) + 2))()
    count = core.on_nest_result_sheets(j, len(sheets) + 1, refs)
    used = [sheet_polys[refs[2 * k + 1]] for k in range(count)]
    core.on_nest_destroy(j)

    # the independent check
    tol = 3.0 / scale + 1e-9 * max(sheet_polys[0].bounds[2:]) if scale else 1e-6
    faults, shapes, on_sheet = [], [], {}
    digest = hashlib.sha1()
    for k, (g, s, t) in enumerate(zip(group, sheet, at)):
        digest.update(f"{g} {s} {t.m00:.7f} {t.m01:.7f} {t.tx:.5f} {t.ty:.5f};".encode())
        if s < 0:
            shapes.append(None)
            continue
        shape = affinity.affine_transform(parts[g], [t.m00, t.m01, t.m10, t.m11, t.tx, t.ty])
        shapes.append(shape)
        on_sheet.setdefault(s, []).append(k)
        own = job["parts"][g]["rotations"]
        turn = math.degrees(math.atan2(t.m10, t.m00)) % 360
        if t.m00 * t.m11 - t.m01 * t.m10 < 0 and not job["mirror"]:
            faults.append(f"copy {k} mirrored")
        if own and min(abs(turn - 360.0 * q / own) for q in range(own + 1)) > 1e-6:
            faults.append(f"copy {k} of part {g} turned {turn:.4f}, limit {own}")
        if s >= len(used):
            faults.append(f"copy {k} on sheet {s} of {len(used)}")
        elif shape.difference(used[s].buffer(tol)).area > 1e-9 * shape.area:
            faults.append(f"copy {k} leaves its sheet by {shape.difference(used[s]).area:.3g}")
    worst = 0.0
    for s, members in on_sheet.items():
        tree = STRtree([shapes[k] for k in members])
        for a_i, k in enumerate(members):
            for b_i in tree.query(shapes[k].buffer(spacing)):
                if b_i <= a_i:
                    continue
                other = shapes[members[b_i]]
                if job["holes"] == 0 and (Polygon(shapes[k].exterior).intersects(Polygon(other.exterior))):
                    inside = Polygon(shapes[k].exterior).intersection(Polygon(other.exterior)).area
                    if inside > 1e-6 * min(shapes[k].area, other.area):
                        faults.append(f"copies {k} and {members[b_i]}: one in a hole although holes are off")
                gap = shapes[k].distance(other)
                short = spacing - gap
                if gap == 0:  # depth of the overlap: its area over half its outline
                    common = shapes[k].intersection(other)
                    short = spacing + (2 * common.area / common.length if common.area > 0 and common.length > 0 else 0.0)
                if short > tol:
                    worst = max(worst, short)
                    faults.append(f"copies {k} and {members[b_i]} too near by {short:.4g}")
    placed = sum(1 for s in sheet if s >= 0)
    # sheets as the solver counts them: full sheets, and of the emptiest the smaller of used width and used height
    tails = []
    for s, members in on_sheet.items():
        if s < len(used):
            b, u = used[s].bounds, [shapes[k].bounds for k in members]
            tails.append(min((max(q[2] for q in u) - b[0]) / (b[2] - b[0]), (max(q[3] for q in u) - b[1]) / (b[3] - b[1])))
    area = sum(shapes[k].area for k in range(total) if shapes[k] is not None)
    row.update(
        status="ok",
        placed=placed,
        parts=total,
        sheets=count,
        used=round(count - 1 + min(tails), 4) if tails else 0.0,
        density=round(area / sum(u.area for u in used), 4) if used else 0.0,
        cpu=round(cpu_solve, 3),
        cpu_prep=round(cpu_prep, 3),
        cpu_tidy=round(cpu_tidy, 3),
        wall=round(wall_solve, 3),
        runs=runs,
        iterations=iterations,
        nfp=misses,
        tidy_moved=moved,
        valid=not faults,
        faults=faults[:4],
        left_out=left_out,
        hash=digest.hexdigest()[:12],
        hash_solve=raw,
    )
    if a.dump:
        Path(a.dump).write_text(json.dumps({"row": row, "copies": [[g, s, t.m00, t.m01, t.m10, t.m11, t.tx, t.ty] for g, s, t in zip(group, sheet, at)]}))
    print(json.dumps(row))
    return 0


if __name__ == "__main__":
    sys.exit(main())
