"""Calls on_mesh_unroll_create of the OpenNest core from Python: for the tests and pictures."""

import ctypes as C

import numpy as np

OUTLINE, HOLE, MOUNTAIN, VALLEY, FLAT, SLIT, CARRIED = range(7)
BORDER, FOLD, CUT = range(3)


class Settings(C.Structure):
    _fields_ = [
        ("struct_size", C.c_int),
        ("method", C.c_int),
        ("weight", C.c_int),
        ("max_faces", C.c_int),
        ("shape", C.c_int),
        ("reserved", C.c_int),
        ("regular", C.c_double),
        ("straightness", C.c_double),
        ("max_angle", C.c_double),
        ("max_stretch", C.c_double),
        ("sheet_width", C.c_double),
        ("sheet_height", C.c_double),
        ("tolerance", C.c_double),
        ("gap", C.c_double),
    ]


class Piece(C.Structure):
    _fields_ = [
        ("faces", C.c_int),
        ("lines", C.c_int),
        ("fits", C.c_int),
        ("reserved", C.c_int),
        ("length_error", C.c_double),
        ("area_error", C.c_double),
    ]


class Try(C.Structure):
    _fields_ = [(name, C.c_int) for name in ("shape", "pieces", "taken", "reserved")] + [
        (name, C.c_double) for name in ("regular", "sheets", "fill")
    ]


class Edge(C.Structure):
    _fields_ = [(name, C.c_int) for name in ("face_a", "side_a", "face_b", "side_b", "state")] + [
        ("angle", C.c_double)
    ]


def load(path):
    lib = C.CDLL(path)
    lib.on_mesh_unroll_create.restype = C.c_void_p
    lib.on_mesh_unroll_create.argtypes = [
        C.c_int,
        C.c_void_p,
        C.c_int,
        C.c_void_p,
        C.c_void_p,
        C.c_int,
        C.c_void_p,
        C.c_void_p,
        C.c_int,
        C.c_void_p,
        C.c_void_p,
        C.c_void_p,
    ]

    for name, count in (
        ("destroy", 1),
        ("counts", 2),
        ("pieces", 3),
        ("lines", 5),
        ("edges", 2),
        ("mesh", 3),
        ("tries", 2),
    ):
        getattr(lib, "on_mesh_unroll_" + name).argtypes = [C.c_void_p] * count

    lib.on_mesh_unroll_destroy.restype = None

    return lib


def create_raw(lib, points, faces, wishes=(), carried=(), struct_size=None, **options):
    """The handle of on_mesh_unroll_create, None when the core refuses the input."""
    xyz = np.append(np.asarray(points, float).reshape(-1), 0.0)
    sizes = np.array([len(f) for f in faces] + [0], dtype=np.int32)
    corners = np.array([c for f in faces for c in f] + [0], dtype=np.int32)
    wish_points = np.array([p for w in wishes for p in w[:2]] + [0], dtype=np.int32)
    weights = np.array([w[2] for w in wishes] + [0], dtype=float)
    carried_sizes = np.array([len(c) for c in carried] + [0], dtype=np.int32)
    carried_xyz = np.array([v for c in carried for p in c for v in p] + [0], dtype=float)
    record = Settings(
        struct_size=C.sizeof(Settings) if struct_size is None else struct_size, gap=-1.0
    )

    for key, value in options.items():
        setattr(record, key, value)

    return lib.on_mesh_unroll_create(
        len(points),
        xyz.ctypes.data,
        len(faces),
        sizes.ctypes.data,
        corners.ctypes.data,
        len(wishes),
        wish_points.ctypes.data,
        weights.ctypes.data,
        len(carried),
        carried_sizes.ctypes.data,
        carried_xyz.ctypes.data,
        C.byref(record),
    )


def mesh_unroll(lib, points, faces, wishes=(), carried=(), **options):
    """{"pieces": [{"faces", "lines": [{"kind", "points", "carried"}], "fits", "length_error", "area_error"}],
    "edges": [{...}], "points": flat points, "faces": per face the flat points of its corners}

    wishes: (point, point, weight) each. options: the fields of on_mesh_unroll_settings.
    """
    handle = create_raw(lib, points, faces, wishes, carried, **options)

    if not handle:
        raise ValueError("on_mesh_unroll_create refused the input")

    counts = np.zeros(6, dtype=np.int32)
    lib.on_mesh_unroll_counts(handle, counts.ctypes.data)
    n_pieces, n_lines, n_points, n_edges, n_flat, n_faces = (int(c) for c in counts)
    records = (Piece * (n_pieces + 1))()
    piece_faces = np.zeros(n_faces + 1, dtype=np.int32)
    lib.on_mesh_unroll_pieces(handle, C.byref(records), piece_faces.ctypes.data)
    kinds, sources, sizes = (np.zeros(n_lines + 1, dtype=np.int32) for _ in range(3))
    xy = np.zeros((n_points + 1, 2))
    lib.on_mesh_unroll_lines(handle, *[a.ctypes.data for a in (kinds, sources, sizes, xy)])
    edges = (Edge * (n_edges + 1))()
    lib.on_mesh_unroll_edges(handle, C.byref(edges))
    flat = np.zeros((n_flat + 1, 2))
    corners = np.zeros(sum(len(f) for f in faces) + 1, dtype=np.int32)
    lib.on_mesh_unroll_mesh(handle, flat.ctypes.data, corners.ctypes.data)
    tries = (Try * (lib.on_mesh_unroll_tries(handle, None) + 1))()
    count = lib.on_mesh_unroll_tries(handle, C.byref(tries))
    lib.on_mesh_unroll_destroy(handle)

    pieces, line, at, face = [], 0, 0, 0

    for p in range(n_pieces):
        record = records[p]
        piece = {"faces": piece_faces[face : face + record.faces].tolist(), "lines": []}
        face += record.faces

        for _ in range(record.lines):
            piece["lines"].append(
                {
                    "kind": int(kinds[line]),
                    "points": xy[at : at + sizes[line]],
                    "carried": int(sources[line]),
                }
            )
            at += sizes[line]
            line += 1

        for name in ("fits", "length_error", "area_error"):
            piece[name] = getattr(record, name)

        pieces.append(piece)

    ends = np.cumsum([0] + [len(f) for f in faces])

    return {
        "pieces": pieces,
        "edges": [{name: getattr(e, name) for name, _ in Edge._fields_} for e in edges[:n_edges]],
        "points": flat[:n_flat],
        "tries": [{name: getattr(t, name) for name, _ in Try._fields_} for t in tries[:count]],
        "faces": [corners[a:b].tolist() for a, b in zip(ends, ends[1:])],
    }
