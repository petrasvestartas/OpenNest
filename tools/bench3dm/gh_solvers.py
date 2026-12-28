"""The three solvers called the way the Grasshopper components call them, on an `opennest.job/1`.

OpenNest2, OpenNestCollision and OpenNestConstructive all run through the nesting job of the core (on_nest_*):
the same preparation, the same settings, the exact-fit search after Collision and Constructive, the tidy finish.
The settings are the defaults of src/api/grasshopper1/components/nest_options_catalog.cs; `settings` overrides them.
One exception: on a strip Constructive gets its value 2048 (shortest length). Grasshopper has no switch for it, and without
it the solver keeps the rest across the strip small, so that the length says nothing. `strip=0` gives the plain settings.
"""

import ctypes as C
import math
import os
import time
from pathlib import Path

I, D, P = C.c_int, C.c_double, C.c_void_p  # noqa: E741
OPENNEST2, COLLISION, CONSTRUCTIVE = SOLVERS = ("opennest2", "collision", "constructive")
LIBRARIES = {"nfp": "nfp_nest", "physics": "nest_physics", "constructive": "nest_constructive"}
NEEDS = {OPENNEST2: ("nfp",), COLLISION: ("nfp", "physics"), CONSTRUCTIVE: ("nfp", "constructive")}
WORK = {
    OPENNEST2: "generations",
    COLLISION: "iter_budget",
    CONSTRUCTIVE: "restarts",
}  # the unit of fixed work
# Fields of NfpOptions that the nesting job does not offer, by position (nfp_nest_capi.h); set by
# bench_preload.c.
NFP_OPTIONS = {"simplifiedSearch": 2, "extendedSearch": 3, "thinOutlines": 7, "exactFit": 8}


def fields(kind, names):
    return [(n, kind) for n in names.split()]


class Placement(C.Structure):
    _fields_ = fields(D, "m00 m01 m10 m11 tx ty tz")


class NfpSettings(C.Structure):
    _fields_ = fields(
        I,
        "struct_size rotations placement seed mutation population generations attempts all_rotations exact_nfp "
        "use_holes simplify input_order tidy",
    ) + fields(D, "spacing curve_tolerance rotation_limit")


class Flat(C.Structure):
    _fields_ = fields(I, "part_count sheet_count") + fields(
        P,
        "part_sizes part_xy part_rotations sheet_sizes sheet_xy "
        "sheet_hole_counts sheet_hole_sizes sheet_hole_xy part_hole_counts part_hole_sizes part_hole_xy",
    )


class NpParams(C.Structure):
    _fields_ = (
        fields(I, "num_rotations")
        + fields(D, "spacing simplify_tolerance")
        + fields(I, "seed")
        + fields(D, "time_budget_secs")
        + fields(C.c_longlong, "iter_budget")
        + fields(
            I,
            "iter_mode max_sheets n_starts part_holes_mode pole_max final_compact fit_mode n_threads",
        )
    )


class NcSettings(C.Structure):
    _fields_ = fields(I, "struct_size rotations mirror use_holes extra_angles input_order")


class NcRun(C.Structure):
    _fields_ = (
        fields(I, "point_count ring_count group_count angle_count sheet_limit reserved")
        + fields(D, "width height")
        + fields(
            P,
            "xy ring_starts ring_sizes ring_groups ring_holes quantities mirrors angles angle_starts angle_counts",
        )
        + fields(I, "copy_count reserved2")
        + fields(D, "scan_step scale")
    )


class NcParams(C.Structure):
    _fields_ = fields(
        I,
        "struct_size max_sheets beam_width branch_parts position_limit restarts workers seed rotations flags",
    ) + fields(D, "time_limit scan_step scale")


class NcPlacement(C.Structure):
    _fields_ = fields(I, "part copy sheet mirrored") + fields(D, "tx ty angle")


class NcStats(C.Structure):
    _fields_ = (
        fields(I, "struct_size placed requested sheets iterations cancelled")
        + fields(C.c_int64, "nfp_hits nfp_misses")
        + fields(D, "elapsed")
    )


class Tidy(C.Structure):
    _fields_ = fields(I, "struct_size passes pairs reserved") + fields(
        D, "gap edge_gap tolerance work"
    )


def find_libraries(folder, solver):
    """The libraries of a build folder (build/tests, or any folder below which they lie)."""
    found = {}

    for key in NEEDS[solver]:
        hits = sorted(
            (p for s in (".so", ".dll", ".dylib") for p in Path(folder).rglob(LIBRARIES[key] + s)),
            key=lambda p: (len(p.parts), "_base" in str(p)),
        )

        if not hits:
            raise SystemExit(f"{LIBRARIES[key]} not found below {folder}")

        found[key] = str(hits[0].resolve())

    return found


def ints(v):
    return (I * max(1, len(v)))(*v)


def dbls(v):
    return (D * max(1, len(v)))(*v)


class Job:
    """The nesting job of the core. Sheets stand side by side, as the Sheets component draws them."""

    def __init__(self, core, job, order=0):
        self.core, self.job = core, job
        core.on_nest_create.restype = P
        core.on_nest_error.restype = C.c_char_p
        self.h = P(core.on_nest_create())
        spacing, margin = job.get("spacing", 0), job.get("margin", 0)
        self.offsets, x = [], 0.0

        for sheet in (s for s in job["sheets"] for _ in range(s.get("count", 1))):
            rings = [self.offset(sheet["outer"], margin - spacing / 2, True, False)]
            rings += [
                self.offset(h, margin - spacing / 2, False, False) for h in sheet.get("holes") or []
            ]
            lo, hi = (f(p[0] for p in sheet["outer"]) for f in (min, max))
            self.offsets.append(x - lo)
            self.need(core.on_nest_add_sheet(self.h, 0, *self.rings(rings, x - lo)))
            x += 1.1 * (hi - lo)

        for rank, p in enumerate(job["parts"]):
            rings = [self.offset(p["outer"], spacing / 2, False, True)]
            rings += [
                r
                for r in (self.offset(h, spacing / 2, True, True) for h in p.get("holes") or [])
                if r
            ]
            self.need(
                core.on_nest_add_group(
                    self.h, 0, *self.rings(rings), p["qty"], p.get("rotations") or 0, rank
                )
            )

        self.copies = sum(p["qty"] for p in job["parts"])

    def need(self, code):
        if code <= -2000000000:  # ON_ERR_INPUT, ON_ERR_SOLVE
            raise RuntimeError(self.core.on_nest_error(self.h).decode())

        return code

    def offset(self, ring, distance, shrink, part):
        """Parts get round corners, sheets sharp ones. A negative distance, for sheets only, turns the direction round."""

        if abs(distance) < 1e-12:
            return ring

        most = 8 * len(ring) + 256
        out, xy = dbls([0.0] * (2 * most)), dbls([v for q in ring for v in q])

        if distance < 0:
            n = self.core.on_sheet_ring(len(ring), xy, D(distance), int(not shrink), most, out)
        else:
            f = self.core.on_clearance_ring if part else self.core.on_offset_ring
            n = f(len(ring), xy, D(distance), int(shrink), D(0.0), most, out)

        if n < 0:
            raise RuntimeError(f"offset failed: {n}")

        return [[out[2 * k], out[2 * k + 1]] for k in range(n)]

    @staticmethod
    def rings(rings, dx=0.0):
        closed = [r + [r[0]] for r in rings]
        return (
            len(rings),
            ints([len(r) for r in closed]),
            dbls([v for r in closed for q in r for v in (q[0] + dx, q[1], 0.0)]),
        )

    def result(self):
        n = self.copies
        group, sheet, at, pairs = (
            ints([0] * n),
            ints([0] * n),
            (Placement * n)(),
            ints([0] * (2 * len(self.offsets) + 2)),
        )
        self.need(self.core.on_nest_result(self.h, n, group, sheet, at))
        self.need(self.core.on_nest_result_sheets(self.h, len(self.offsets) + 1, pairs))
        seen, out = {}, []

        for g, s, m in zip(group, sheet, at):
            copy = seen[g] = seen.get(g, -1) + 1
            s = pairs[2 * s + 1] if s >= 0 else -1
            mirrored = m.m00 * m.m11 - m.m01 * m.m10 < 0
            out.append(
                {
                    "part": self.job["parts"][g]["id"],
                    "copy": copy,
                    "sheet": s,
                    "angle": math.atan2(
                        -m.m10 if mirrored else m.m10, -m.m00 if mirrored else m.m00
                    ),
                    "tx": m.tx - (self.offsets[s] if s >= 0 else 0.0),
                    "ty": m.ty,
                    **({"mirrored": True} if mirrored else {}),
                }
            )

        return out


def apply(struct, settings):
    kinds = dict(struct._fields_)

    for k in [k for k in settings if k in kinds]:
        setattr(
            struct,
            k,
            kinds[k](kinds[k] is D and float(settings[k]) or int(float(settings[k]))).value,
        )
        settings.pop(k)

    return struct


def exact_fit(core, job, rotations, seed, spent, timed, rows=0):
    """The search of OpenNest2 when parts are left out or sheets could be saved, with the limit the engine itself gives it:
    seconds of the clock up to core version 18, a fixed amount of work since 19. With fixed work the old one gets three
    generations instead, so that a run can be repeated."""
    turns = 4 if rotations % 4 == 0 else 2 if rotations % 2 == 0 else 1
    by_work = core.on_core_version() >= 19
    s = NfpSettings(
        C.sizeof(NfpSettings),
        turns,
        1,
        seed,
        10,
        10,
        20 if timed or by_work else 3,
        1,
        1,
        1,
        1,
        0,
        0,
        2 | 4 * rows,
        0.0,
        0.0,
        360.0,
    )
    core.on_exact_fit_seconds.restype = D

    return job.need(
        core.on_nest_exact_fit(
            job.h,
            0,
            C.byref(s),
            D(core.on_exact_fit_seconds(D(spent)) if timed or by_work else 0.0),
        )
    )


def solve(libraries, job_doc, solver, seed, work=0, seconds=0.0, settings=None):
    """(placements, info). work: generations, rounds or restarts. seconds: the time limit of Constructive, and the sign that
    the exact-fit search is limited by time as well."""
    settings = dict(settings or {})
    preset = {k: settings.pop(k) for k in list(settings) if k in NFP_OPTIONS}

    if preset:
        os.environ["BENCH_NFP_OPTIONS"] = ",".join(
            f"{NFP_OPTIONS[k]}={v}" for k, v in preset.items()
        )

    libs = {k: C.CDLL(p) for k, p in libraries.items()}
    core, info, start = libs["nfp"], {}, time.process_time()
    job = Job(core, job_doc)
    timed = seconds > 0

    if solver == OPENNEST2:
        s = apply(
            NfpSettings(
                C.sizeof(NfpSettings),
                4,
                1,
                seed,
                10,
                10,
                max(1, int(work)),
                1,
                1,
                1,
                1,
                0,
                0,
                3,
                0.0,
                1.0,
                0.0,
            ),
            settings,
        )
        check(settings)
        job.need(core.on_nest_solve_nfp(job.h, C.byref(s)))

        return job.result(), info

    if solver == COLLISION:
        tidy, rows, f = int(settings.pop("tidy", 1)), int(settings.pop("rows", 1)), Flat()
        job.need(core.on_nest_flatten(job.h, 0, C.byref(f)))
        s = apply(
            NpParams(
                num_rotations=3600,
                seed=seed,
                iter_mode=1,
                iter_budget=max(1, int(work)),
                n_starts=1,
                part_holes_mode=1,
                pole_max=48,
                final_compact=1,
                fit_mode=0,
                max_sheets=f.sheet_count,
            ),
            settings,
        )
        check(settings)
        n = f.part_count
        tx, ty, angle, sheet, used = (
            dbls([0.0] * n),
            dbls([0.0] * n),
            dbls([0.0] * n),
            ints([-1] * n),
            I(),
        )
        physics = libs["physics"]
        code = physics.np_nest(
            n,
            P(f.part_sizes),
            P(f.part_xy),
            P(f.part_rotations),
            f.sheet_count,
            P(f.sheet_sizes),
            P(f.sheet_xy),
            P(f.sheet_hole_counts),
            P(f.sheet_hole_sizes),
            P(f.sheet_hole_xy),
            P(f.part_hole_counts),
            P(f.part_hole_sizes),
            P(f.part_hole_xy),
            C.byref(s),
            tx,
            ty,
            angle,
            sheet,
            C.byref(used),
        )

        if code:
            raise RuntimeError(f"np_nest: {code}")

        physics.np_progress.restype = C.c_longlong
        info["rounds"] = physics.np_progress()
        job.need(core.on_nest_set_result(job.h, 0, tx, ty, angle, sheet, used))
        turns = 0

        if s.fit_mode != 1:
            before = time.process_time()
            info["exact_fit"] = exact_fit(
                core, job, s.num_rotations, seed, before - start, timed, rows
            )
            info["exact_fit_cpu"] = round(time.process_time() - before, 3)
    else:
        tidy, engine = int(settings.pop("tidy", 1)), libs["constructive"]
        more_flags = int(settings.pop("flags_add", 0))
        rotations, extra = int(settings.pop("rotations", 8)), int(settings.pop("extra_angles", 1))
        layout_search, loops = int(settings.pop("layout_search", 1)), 0

        if int(settings.pop("strip", job_doc.get("measure") == "length")):
            more_flags |= 2048

        own = NcSettings(
            C.sizeof(NcSettings),
            rotations,
            0,
            int(settings.pop("use_holes", 1)),
            int(extra and rotations > 1),
            0,
        )
        check({k: v for k, v in settings.items() if k not in dict(NcParams._fields_)})
        left = max(1.0, seconds) if timed else 0.0
        run = NcRun()
        engine.nc_last_error.restype = C.c_char_p

        while job.need(core.on_nest_constructive_run(job.h, 0, C.byref(own), C.byref(run))) > 0:
            share = max(1, run.reserved)
            limit = max(min(1.0, left), left / share) if timed else 0.0
            flags = (
                32768
                | (8192 if layout_search else 0)
                | (16384 if own.extra_angles else 0)
                | (512 if run.reserved > 1 else 0)
                | more_flags
            )
            s = apply(
                NcParams(
                    C.sizeof(NcParams),
                    run.sheet_limit,
                    8,
                    4,
                    32,
                    1000000 if timed else max(1, int(work)),
                    2,
                    seed,
                    rotations,
                    flags,
                    limit,
                    run.scan_step,
                    run.scale,
                ),
                dict(settings),
            )
            n = run.copy_count
            out, stats = (NcPlacement * n)(), NcStats(struct_size=C.sizeof(NcStats))
            code = engine.nc_solve(
                P(run.xy),
                run.point_count,
                P(run.ring_starts),
                P(run.ring_sizes),
                P(run.ring_groups),
                P(run.ring_holes),
                run.ring_count,
                P(run.quantities),
                P(run.mirrors),
                run.group_count,
                P(run.angles),
                P(run.angle_starts),
                P(run.angle_counts),
                run.angle_count,
                D(run.width),
                D(run.height),
                C.byref(s),
                out,
                n,
                C.byref(stats),
            )

            if code < 0:
                raise RuntimeError(engine.nc_last_error().decode())

            left, loops = max(0.1, left - stats.elapsed), loops + 1
            info["restarts"] = info.get("restarts", 0) + stats.iterations
            job.need(
                core.on_nest_set_run(
                    job.h,
                    0,
                    dbls([o.tx for o in out]),
                    dbls([o.ty for o in out]),
                    dbls([o.angle for o in out]),
                    ints([o.sheet for o in out]),
                    ints([o.mirrored for o in out]),
                )
            )

        info["runs"], turns = loops, rotations
        before = time.process_time()
        info["exact_fit"] = exact_fit(core, job, rotations, seed, before - start, timed)
        info["exact_fit_cpu"] = round(time.process_time() - before, 3)

    job.need(core.on_nest_assemble(job.h))

    if tidy:
        t = Tidy(C.sizeof(Tidy), 0, 1, 14, 0.0, 0.0, 0.0, 0.0)
        job.need(core.on_nest_tidy(job.h, C.byref(t), turns, None))

    return job.result(), info


def check(settings):
    if settings:
        raise SystemExit("unknown setting: " + ", ".join(settings))
