"""Calls on_unroll_create of the OpenNest core from Python: for the tests, pictures and examples.

A face is a dictionary as in the JSON files:
    {"degree": [pu, pv], "count": [nu, nv], "knots_u": [...], "knots_v": [...], "points": [[x, y, z, w], ...],
     "loops": [[[u, v], ...], ...]}
    {"degree": [0, 0], "loops": [[[x, y, z], ...], ...]}    a planar face
A file holds {"faces": [...], "joints": [[face, loop, first, count, face, loop, first, count], ...]}.
"""

import ctypes as C
import json

import numpy as np


class Settings(C.Structure):
    _fields_ = [
        ("struct_size", C.c_int),
        ("separate", C.c_int),
        ("rulings", C.c_int),
        ("reserved", C.c_int),
        ("tolerance", C.c_double),
        ("join_tolerance", C.c_double),
        ("curvature_limit", C.c_double),
        ("gap", C.c_double),
    ]


class Face(C.Structure):
    _fields_ = [("state", C.c_int), ("part", C.c_int)] + [
        (name, C.c_double)
        for name in (
            "size",
            "area",
            "total_curvature",
            "ruling_bend",
            "closure",
            "length_error",
            "area_error",
        )
    ]


def load(path):
    lib = C.CDLL(path)
    lib.on_unroll_create.restype = C.c_void_p
    lib.on_unroll_create.argtypes = (
        [C.c_int] + [C.c_void_p] * 7 + [C.c_int, C.c_void_p, C.c_int] + [C.c_void_p] * 4
    )

    for name, count in (
        ("destroy", 1),
        ("counts", 2),
        ("faces", 2),
        ("parts", 6),
        ("carried", 3),
        ("carried_all", 3),
    ):
        getattr(lib, "on_unroll_" + name).argtypes = [C.c_void_p] * count

    lib.on_unroll_destroy.restype = None

    return lib


def read(path):
    """Faces and joints of a file."""

    with open(path, encoding="utf-8") as f:
        data = json.load(f)

    return data["faces"], data.get("joints", [])


def _ints(values):
    return np.append(np.asarray(values, dtype=np.int32).reshape(-1), np.int32(0))


def _doubles(values):
    return np.append(
        np.concatenate([np.asarray(v, float).reshape(-1) for v in values] + [np.zeros(0)]), 0.0
    )


def create_raw(lib, faces, joints=(), carried=(), settings="default", struct_size=None, **options):
    """The handle of on_unroll_create, None when the core refuses the input."""
    curved = [f for f in faces if f["degree"][0] != 0]
    loops = [loop for f in faces for loop in f["loops"]]
    points = [
        np.column_stack([np.asarray(loop, float), np.zeros(len(loop))])[:, :3] for loop in loops
    ]
    arrays = [
        _ints([f["degree"] for f in faces]),
        _ints([f.get("count", [0, 0]) for f in faces]),
        _doubles([k for f in curved for k in (f["knots_u"], f["knots_v"])]),
        _doubles([f["points"] for f in curved]),
        _ints([len(f["loops"]) for f in faces]),
        _ints([len(loop) for loop in loops]),
        _doubles(points),
    ]
    joint_array, carried_faces = _ints(list(joints)), _ints([c[0] for c in carried])
    carried_sizes, carried_points = (
        _ints([len(c[1]) for c in carried]),
        _doubles([c[1] for c in carried]),
    )
    record = Settings(
        struct_size=C.sizeof(Settings) if struct_size is None else struct_size, gap=-1.0
    )

    for key, value in options.items():
        setattr(record, key, value)

    return lib.on_unroll_create(
        len(faces),
        *[a.ctypes.data for a in arrays],
        len(joints),
        joint_array.ctypes.data,
        len(carried),
        carried_faces.ctypes.data,
        carried_sizes.ctypes.data,
        carried_points.ctypes.data,
        C.byref(record) if settings is not None else None,
    )


def unroll(lib, faces, joints=(), carried=(), **options):
    """{"parts": [{"lines": [{"kind", "face", "points"}]}], "faces": [{...}], "carried": [[(x, y), ...]], "carried_all": the same, one per point}

    carried: (face, points in space) each. options: the fields of on_unroll_settings.
    """
    handle = create_raw(lib, faces, joints, carried, **options)

    if not handle:
        raise ValueError("on_unroll_create refused the input")

    counts = np.zeros(5, dtype=np.int32)
    lib.on_unroll_counts(handle, counts.ctypes.data)
    n_parts, n_lines, n_points, n_faces, n_carried = (int(c) for c in counts)
    records = (Face * max(n_faces, 1))()
    lib.on_unroll_faces(handle, C.byref(records))
    line_counts = np.zeros(n_parts + 1, dtype=np.int32)
    kinds, line_faces, sizes = (np.zeros(n_lines + 1, dtype=np.int32) for _ in range(3))
    xy = np.zeros((n_points + 1, 2))
    lib.on_unroll_parts(
        handle, *[a.ctypes.data for a in (line_counts, kinds, line_faces, sizes, xy)]
    )
    carried_sizes, carried_xy = (
        np.zeros(len(carried) + 1, dtype=np.int32),
        np.zeros((n_carried + 1, 2)),
    )
    lib.on_unroll_carried(handle, carried_sizes.ctypes.data, carried_xy.ctypes.data)
    all_sizes, all_xy = (
        np.zeros(len(carried) + 1, dtype=np.int32),
        np.zeros((sum(len(c[1]) for c in carried) + 1, 2)),
    )
    lib.on_unroll_carried_all(handle, all_sizes.ctypes.data, all_xy.ctypes.data)
    lib.on_unroll_destroy(handle)

    parts, line, at = [], 0, 0

    for p in range(n_parts):
        part = {"lines": []}

        for _ in range(line_counts[p]):
            part["lines"].append(
                {
                    "kind": int(kinds[line]),
                    "face": int(line_faces[line]),
                    "points": xy[at : at + sizes[line]].tolist(),
                }
            )
            at += sizes[line]
            line += 1

        parts.append(part)

    def items(sizes, xy):
        ends = np.cumsum(sizes[: len(carried)])
        return [[tuple(p) for p in xy[end - size : end]] for size, end in zip(sizes, ends)]

    return {
        "parts": parts,
        "faces": [
            {name: getattr(records[k], name) for name, _ in Face._fields_} for k in range(n_faces)
        ],
        "carried": items(carried_sizes, carried_xy),
        "carried_all": items(all_sizes, all_xy),
    }
