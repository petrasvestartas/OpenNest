"""Cut Lines by the C interface of this repository: on_cut_lines in the library nfp_nest."""

import ctypes as C
import os


class Report(C.Structure):
    _fields_ = [
        (n, C.c_double)
        for n in ("length_before", "length_after", "sheet_edge", "travel", "tolerance")
    ] + [(n, C.c_int) for n in ("starts_before", "lines", "points", "shared")]


def cut_lines(folder, rings, sheets):
    """(lines, sheet of every line, shared pieces, report). rings: placed outlines and holes; sheets: outlines of the sheets."""
    lib = C.CDLL(os.path.join(folder, "nfp_nest.so"))
    given = [list(r) for r in [*rings, *sheets]]
    at = [p for r in given for p in r]

    def ints(v):
        return (C.c_int * max(1, len(v)))(*v)

    xy = (C.c_double * (2 * len(at)))(*[c for p in at for c in p])
    sizes, kinds, report = (
        ints([len(r) for r in given]),
        ints([0] * len(rings) + [3] * len(sheets)),
        Report(),
    )

    def call(n, m, s, size=None, sheet=None, source=None, points=None, shared=None):
        return lib.on_cut_lines(
            len(given),
            sizes,
            xy,
            kinds,
            None,
            C.c_double(0),
            1,
            n,
            size,
            sheet,
            source,
            m,
            points,
            s,
            shared,
            C.byref(report),
        )

    call(0, 0, 0)
    n, m, s = report.lines, report.points, report.shared
    size, sheet, source, points, shared = (ints([0] * k) for k in (n, n, n, m, 2 * s))
    assert call(n, m, s, size, sheet, source, points, shared) == n
    lines, i = [], 0

    for k in size:
        lines.append([at[j] for j in points[i : i + k]])
        i += k

    return (
        lines,
        list(sheet)[:n],
        [(at[a], at[b]) for a, b in zip(shared[: 2 * s : 2], shared[1 : 2 * s : 2])],
        report,
    )
