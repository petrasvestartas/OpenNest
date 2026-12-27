"""The nesting job of the core library, called the way the Grasshopper component calls it (src/cpp/core/on_core_capi.h)."""

import ctypes as C
import math
import os

_lib = None


class Settings(C.Structure):
    _fields_ = [
        (n, C.c_int)
        for n in (
            "struct_size",
            "rotations",
            "placement",
            "seed",
            "mutation",
            "population",
            "generations",
            "attempts",
            "all_rotations",
            "exact_nfp",
            "use_holes",
            "simplify",
            "input_order",
            "tidy",
        )
    ] + [(n, C.c_double) for n in ("spacing", "curve_tolerance", "rotation_limit")]


class Placement(C.Structure):
    _fields_ = [(n, C.c_double) for n in ("m00", "m01", "m10", "m11", "tx", "ty", "tz")]


def lib(folder):
    global _lib

    if _lib is None:
        _lib = C.CDLL(os.path.join(folder, "nfp_nest" + (".dll" if os.name == "nt" else ".so")))
        _lib.on_nest_create.restype = C.c_void_p
        _lib.on_nest_error.restype = C.c_char_p

        for name in (
            "on_nest_destroy",
            "on_nest_error",
            "on_nest_add_sheet",
            "on_nest_add_group",
            "on_nest_solve_nfp",
            "on_nest_result",
            "on_nest_result_sheets",
        ):
            getattr(_lib, name).argtypes = None

        _lib.on_round_sagitta.restype = C.c_double

    return _lib


def offset(folder, ring, distance, shrink, round_corners=True):
    if not distance:
        return ring

    f, n = lib(folder), len(ring)
    xy, out = (C.c_double * (2 * n))(*[v for p in ring for v in p]), (C.c_double * 20000)()
    s = f.on_round_sagitta(C.c_double(distance), C.c_double(1)) if round_corners else 0.0
    k = f.on_offset_ring(n, xy, C.c_double(distance), int(shrink), C.c_double(s), 10000, out)
    assert k > 0

    return [(out[2 * i], out[2 * i + 1]) for i in range(k)]


def nest(
    folder,
    parts,
    sheets,
    rotations=4,
    seed=30,
    generations=10,
    input_order=False,
    grow=0.0,
    shrink=0.0,
    placement=1,
    limit=0,
):
    """Returns (part, x, y, angle, sheet) like geo.solve. limit: Rotations of Geometry, 0 = free."""
    f = lib(folder)
    job = C.c_void_p(f.on_nest_create())

    def rings(shape, d, inner):
        out = [offset(folder, r, d, inner ^ (k > 0)) for k, r in enumerate(shape)]
        closed = [[*r, r[0]] for r in out]

        return (
            len(closed),
            (C.c_int * len(closed))(*map(len, closed)),
            (C.c_double * (3 * sum(map(len, closed))))(
                *[v for r in closed for x, y in r for v in (x, y, 0)]
            ),
        )

    for s in sheets:
        f.on_nest_add_sheet(job, 0, *rings(s, shrink, True))

    for i, p in enumerate(parts):
        f.on_nest_add_group(job, 0, *rings(p, grow, False), 1, limit, i)

    s = Settings(
        C.sizeof(Settings),
        rotations,
        placement,
        seed,
        10,
        10,
        generations,
        1,
        1,
        1,
        1,
        0,
        int(input_order),
        0 if input_order else 3,
        0.0,
        1.0,
        360.0,
    )  # tidy and curve tolerance like the component
    assert f.on_nest_solve_nfp(job, C.byref(s)) == 1, f.on_nest_error(job)
    group, sheet, at, used = (
        (C.c_int * 1000)(),
        (C.c_int * 1000)(),
        (Placement * 1000)(),
        (C.c_int * 200)(),
    )
    n = f.on_nest_result(job, 1000, group, sheet, at)
    f.on_nest_result_sheets(job, 200, used)
    out = [
        (
            group[i],
            at[i].tx,
            at[i].ty,
            math.atan2(at[i].m10, at[i].m00),
            used[2 * sheet[i] + 1] if sheet[i] >= 0 else -1,
        )
        for i in range(n)
    ]
    f.on_nest_destroy(job)

    return out
