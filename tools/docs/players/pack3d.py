"""OpenNest3D by the C interface of nest_spectral, with the same values as the component, and a check on the meshes."""

import ctypes
import os

import numpy as np

Doubles, Ints = ctypes.POINTER(ctypes.c_double), ctypes.POINTER(ctypes.c_int)


class Params(ctypes.Structure):
    _fields_ = [
        ("resolution", ctypes.c_int),
        ("orientations", ctypes.c_int),
        ("height", ctypes.c_double),
        ("by_volume", ctypes.c_int),
        ("threads", ctypes.c_int),
        ("clearance", ctypes.c_double),
    ]


def triangles(mesh):
    v = np.array(mesh["v"], float)
    t = [x for f in mesh["f"] for x in ([f[:3]] if len(f) == 3 else [f[:3], [f[2], f[3], f[0]]])]

    return v, np.array(t, np.int32)


def solve(folder, meshes, copies, corner, size, resolution, orientations, height, clearance):
    """[(part, 3x3 rotation, move)] of the parts that found room."""
    lib = ctypes.CDLL(os.path.join(folder, "nest_spectral.so"))
    parts = [triangles(m) for m in meshes]
    n = sum(copies)

    def ints(a):
        return np.ascontiguousarray(a, np.int32).ctypes.data_as(Ints)

    def dbl(a):
        return a.ctypes.data_as(Doubles)

    xyz, tris = (
        np.ascontiguousarray(np.concatenate([p[0] for p in parts])),
        np.concatenate([p[1] for p in parts]),
    )
    x, y, z, rot = (np.zeros(k * n) for k in (1, 1, 1, 9))
    box, part, used, gpu = (
        np.zeros(n, np.int32),
        np.zeros(n, np.int32),
        np.zeros(1, np.int32),
        np.zeros(1, np.int32),
    )
    a, b, c = (
        np.array(v, np.int32)
        for v in ([len(p[0]) for p in parts], [len(p[1]) for p in parts], copies)
    )
    code = lib.nest_spectral(
        len(parts),
        ints(a),
        dbl(xyz),
        ints(b),
        ints(tris),
        ints(c),
        *map(ctypes.c_double, size),
        ctypes.byref(Params(resolution, orientations, height, 1, 2, clearance)),
        dbl(x),
        dbl(y),
        dbl(z),
        dbl(rot),
        ints(box),
        ints(part),
        ints(used),
        ints(gpu),
    )
    assert code >= 0, code

    return [
        (int(part[i]), rot[9 * i : 9 * i + 9].reshape(3, 3), np.array([x[i], y[i], z[i]]) + corner)
        for i in range(n)
        if box[i] == 0
    ]


def surface(v, t, step):
    """Points on every triangle, not further apart than about step."""
    out = [v]

    for a, b, c in v[t]:
        k = int(
            np.ceil(max(np.linalg.norm(b - a), np.linalg.norm(c - a), np.linalg.norm(c - b)) / step)
        )
        i, j = (g.ravel() for g in np.meshgrid(np.arange(k + 1), np.arange(k + 1)))
        i, j = i[i + j <= k], j[i + j <= k]
        out.append(a + np.outer(i / k, b - a) + np.outer(j / k, c - a))

    return np.concatenate(out)


def distance(p, v, t):
    """Smallest distance of the points p to the triangles."""
    best = np.inf

    for a, b, c in v[t]:
        n = np.cross(b - a, c - a)
        n = n / np.linalg.norm(n)
        q = p - np.outer((p - a) @ n, n)
        inside = np.all(
            [np.cross(e - s, q - s) @ n >= 0 for s, e in ((a, b), (b, c), (c, a))], axis=0
        )
        d = np.abs((p - a) @ n)[inside].min() if inside.any() else np.inf

        for s, e in ((a, b), (b, c), (c, a)):
            u = np.clip((p - s) @ (e - s) / ((e - s) @ (e - s)), 0, 1)
            d = min(d, np.linalg.norm(p - s - np.outer(u, e - s), axis=1).min())

        best = min(best, d)

    return best


def within(p, v, t):
    """Which points lie inside the closed mesh (solid angle)."""
    a, b, c = (v[t[:, k]][None] - p[:, None] for k in range(3))
    la, lb, lc = (np.linalg.norm(q, axis=2) for q in (a, b, c))
    w = 2 * np.arctan2(
        np.einsum("ijk,ijk->ij", a, np.cross(b, c)),
        la * lb * lc
        + np.einsum("ijk,ijk->ij", a, b) * lc
        + np.einsum("ijk,ijk->ij", b, c) * la
        + np.einsum("ijk,ijk->ij", c, a) * lb,
    )

    return np.abs(w.sum(1)) > 2 * np.pi


def measure(placed, corner, size, step=3.0):
    """Smallest distance between two parts and to the walls; below 0 when parts overlap."""
    solid = [(v, t, surface(v, t, step)) for v, t in placed]
    gap = min(min((v - corner).min(), (corner + size - v).min()) for v, _, _ in solid)

    for i, (v, t, p) in enumerate(solid):
        for w, u, q in solid[:i]:
            if np.maximum(v.min(0) - w.max(0), w.min(0) - v.max(0)).max() > max(gap, 0):
                continue

            for a, m, f in (
                (p, w, u),
                (q, v, t),
            ):  # a point inside the other part counts only when it is not on its surface
                a = a[np.all((a >= m.min(0)) & (a <= m.max(0)), axis=1)]
                deep = a[within(a, m, f)] if len(a) else a

                if (
                    len(deep)
                    and max(distance(d[None], m, f) for d in deep[:: max(1, len(deep) // 40)])
                    > 0.01
                ):
                    return -1.0

            gap = min(gap, distance(p, w, u), distance(q, v, t))

    return gap
