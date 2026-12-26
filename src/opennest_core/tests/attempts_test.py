"""Which of two layouts the nesting job keeps: python attempts_test.py nfp_nest.so

The layouts are measured here, not by the core: parts placed, area of the sheets in use, largest rest behind one straight cut.
"""
import ctypes as C
import sys

D, I, P = C.c_double, C.c_int, C.c_void_p
lib = C.CDLL(sys.argv[1])
lib.on_nest_create.restype = P
failed = 0


class At(C.Structure):
    _fields_ = [(n, D) for n in "m00 m01 m10 m11 tx ty tz".split()]


class Settings(C.Structure):
    _fields_ = [(n, I) for n in "struct_size rotations placement seed mutation population generations attempts all_rotations "
                "exact_nfp use_holes simplify input_order tidy".split()] + \
               [(n, D) for n in "spacing curve_tolerance rotation_limit".split()]


def settings(**changes):
    s = Settings(C.sizeof(Settings), 4, 1, 1, 10, 6, 3, 1, 1, 1, 1, 0, 0, 0, 0.0, 0.3, 360.0)
    for k, v in changes.items():
        setattr(s, k, v)
    return s


def check(ok, text):
    global failed
    failed += not ok
    print("ok  " if ok else "FAIL", text)


def rect(w, h, x=0.0, y=0.0):
    return [(x, y), (x + w, y), (x + w, y + h), (x, y + h)]


class Job:
    def __init__(self, sheets, parts):
        """sheets: (w, h); parts: (outline, copies)"""
        self.p, self.boxes, self.outlines, x = P(lib.on_nest_create()), [], [], 0.0
        for w, h in sheets:
            self.add(lib.on_nest_add_sheet, (0,), rect(w, h, x, 7.0), ())
            self.boxes.append((x, 7.0, w, h))
            x += w + 10
        for rank, (outline, copies) in enumerate(parts):
            self.add(lib.on_nest_add_group, (0,), outline, (copies, 0, rank))
            self.outlines.append(outline)
        self.copies = sum(c for _, c in parts)

    def add(self, f, before, ring, after):
        ring = ring + ring[:1]
        assert f(self.p, *before, 1, (I * 1)(len(ring)), (D * (3 * len(ring)))(*[v for x, y in ring for v in (x, y, 0.0)]), *after) >= 0

    def __del__(self):
        lib.on_nest_destroy(self.p)

    def solve(self, **changes):
        assert lib.on_nest_solve_nfp(self.p, C.byref(settings(**changes))) == 1
        return self.result()

    def result(self):
        """(sheet as given, x0, y0, x1, y1) of every copy"""
        n = self.copies
        group, sheet, at, pairs = (I * n)(), (I * n)(), (At * n)(), (I * (2 * len(self.boxes)))()
        lib.on_nest_result(self.p, n, group, sheet, at)
        lib.on_nest_result_sheets(self.p, len(self.boxes), pairs)
        out = []
        for g, s, m in zip(group, sheet, at):
            xs = [m.m00 * x + m.m01 * y + m.tx for x, y in self.outlines[g]]
            ys = [m.m10 * x + m.m11 * y + m.ty for x, y in self.outlines[g]]
            out.append((pairs[2 * s + 1] if s >= 0 else -1, min(xs), min(ys), max(xs), max(ys)))
        return out

    def value(self, layout):
        """(parts left out, sheet area, -rest): less is better. Every part must lie on its sheet."""
        area = rest = 0.0
        for s in {b[0] for b in layout if b[0] >= 0}:
            x, y, w, h = self.boxes[s]
            on = [b[1:] for b in layout if b[0] == s]
            x0, y0, x1, y1 = (f(b[k] for b in on) for f, k in ((min, 0), (min, 1), (max, 2), (max, 3)))
            check(x0 > x - 1e-5 and y0 > y - 1e-5 and x1 < x + w + 1e-5 and y1 < y + h + 1e-5, f"parts lie on sheet {s}")
            area += w * h
            rest = max(rest, w * h * max((x0 - x) / w, (x + w - x1) / w, (y0 - y) / h, (y + h - y1) / h))
        return sum(b[0] < 0 for b in layout), round(area, 6), -round(rest, 1)



# Collision left three squares in the middle of three sheets. The short search needs three sheets too, but leaves a larger rest.
for corner, taken in ((20, 1), (0, 0)):
    job = Job([(100, 100)] * 3, [(rect(60, 60), 3)])
    lib.on_nest_flatten(job.p, 0, (C.c_char * 256)())
    where = (D * 3)(*[corner] * 3)
    lib.on_nest_set_result(job.p, 0, where, where, (D * 3)(), (I * 3)(0, 1, 2), 3)
    got = lib.on_nest_exact_fit(job.p, 0, C.byref(settings()), D(0.0))
    lib.on_nest_assemble(job.p)
    check(got == taken, f"squares {corner} from the corner: the short search is {'' if taken else 'not '}taken")
    check(job.value(job.result()) == (0, 30000, -4000), "the rest is as large as it can be")

sys.exit(failed > 0)
