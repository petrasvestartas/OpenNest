#!/usr/bin/env python3
"""Generate the figures under docs/_figures/ (HTML/SVG fragments the pages include with --8<--).

    pip install shapely
    python tools/gen_figures.py --libs <folder with the built engine libraries> [name ...]

Layouts are real solver output on made-up parts; every one is checked with shapely (no overlap, inside the
sheet, clearance kept) before it is written. Wiring diagrams are drawn from the example .ghx files; they are
drawings, not screenshots. Colours come from the page (currentColor, --md-accent-fg-color), so one file fits
light and dark mode.
"""
import argparse
import ctypes as C
import html
import math
import os
import sys
import time
import xml.etree.ElementTree as ET

from shapely import affinity
from shapely.geometry import Polygon

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "docs", "_figures")
FILES = os.path.join(ROOT, "docs", "components", "files")
LIBS = {}


# ---- engines -------------------------------------------------------------------------------------
class NpParams(C.Structure):
    _fields_ = [("num_rotations", C.c_int), ("spacing", C.c_double), ("simplify_tolerance", C.c_double), ("seed", C.c_int),
                ("time_budget_secs", C.c_double), ("iter_budget", C.c_longlong), ("iter_mode", C.c_int), ("max_sheets", C.c_int),
                ("n_starts", C.c_int), ("part_holes_mode", C.c_int), ("pole_max", C.c_int), ("final_compact", C.c_int),
                ("fit_mode", C.c_int), ("n_threads", C.c_int)]


class NfpParams(C.Structure):
    _fields_ = [(n, C.c_int) for n in ("placementType", "rotations", "mutationRate", "populationSize", "seed")] + \
               [(n, C.c_double) for n in ("curveTolerance", "clipperScale", "spacing", "sheetSpacing", "rotationLimit")] + \
               [(n, C.c_int) for n in ("useHoles", "exploreConcave", "clipByHull", "clipByRects", "simplify", "mode",
                                       "generations", "numSeeds", "useParallel")] + [("timeBudgetSecs", C.c_double)] + \
               [(n, C.c_int) for n in ("maxSheets", "edgeSamples", "compactionPasses", "tryAllRotations", "exactNfp",
                                       "stagnationGens", "exactVoids", "smartRotations")] + [("rotationTiltDeg", C.c_double)]


class NcParams(C.Structure):
    _fields_ = [(n, C.c_int) for n in ("struct_size", "max_sheets", "beam_width", "branch_parts", "position_limit",
                                       "restarts", "workers", "seed", "rotations", "flags")] + \
               [(n, C.c_double) for n in ("time_limit", "scan_step", "scale")]


class NcPlacement(C.Structure):
    _fields_ = [(n, C.c_int) for n in ("part", "copy", "sheet", "mirrored")] + [(n, C.c_double) for n in ("tx", "ty", "angle")]


class NsParams(C.Structure):
    _fields_ = [("voxel_resolution", C.c_int), ("num_orientations", C.c_int), ("height_penalty", C.c_double),
                ("sort_by_volume", C.c_int), ("threads", C.c_int), ("clearance", C.c_double)]


def ints(v): return (C.c_int * max(1, len(v)))(*v)
def dbls(v): return (C.c_double * max(1, len(v)))(*v)
def flat(rings): return [c for r in rings for p in r for c in p]


def lib(name):
    if name not in LIBS:
        for ext in (".so", ".dylib", ".dll"):
            path = os.path.join(ARGS.libs, name + ext)
            if os.path.exists(path):
                LIBS[name] = C.CDLL(path)
                return LIBS[name]
        sys.exit(f"{name} not found in {ARGS.libs}")
    return LIBS[name]


class Part:
    def __init__(self, outer, copies=1, holes=(), rotations=0, group=0, drawn=None):
        """drawn: the real outline, if the solver gets a simpler one in outer."""
        self.outer, self.copies, self.holes, self.rotations, self.group = outer, copies, list(holes), rotations, group
        self.drawn = drawn


def rect(w, h, x=0, y=0): return [(x, y), (x + w, y), (x + w, y + h), (x, y + h)]


def grow(ring, d):
    """Same as the Offset inputs: d > 0 grows, d < 0 shrinks (nfp_offset_polygon)."""
    if not d:
        return ring
    out = (C.c_double * 4096)()
    n = lib("nfp_nest").nfp_offset_polygon(len(ring), dbls(flat([ring])), C.c_double(d), C.c_double(2.0), 2048, out)
    assert n > 2
    return [(out[2 * i], out[2 * i + 1]) for i in range(n)]


def rounded(ring, d):
    """The Offset input of Geometry today: rounded corners (on_offset_ring). d < 0 shrinks."""
    out = (C.c_double * 8192)()
    n = lib("nfp_nest").on_offset_ring(len(ring), dbls(flat([ring])), C.c_double(abs(d)), int(d < 0),
                                       C.c_double(min(max(0.004 * abs(d), 0.01), 0.05)), 4096, out)
    assert n > 2
    return [(out[2 * i], out[2 * i + 1]) for i in range(n)]


def expand(parts): return [p for p in parts for _ in range(p.copies)]


def placed(items, sid, xf, sheets):
    """[(sheet, part, shapely polygon of the ORIGINAL part)], checked."""
    res = []
    for p, s, (tx, ty, deg, mirror) in zip(items, sid, xf):
        if s < 0:
            continue
        g = Polygon(p.drawn or p.outer, p.holes)
        if mirror:
            g = affinity.scale(g, -1, 1, origin=(0, 0))
        res.append((s, p, affinity.translate(affinity.rotate(g, deg, origin=(0, 0)), tx, ty)))
    return res


def check(layout, w, h, gap=0.0, margin=0.0, keepouts=(), tol=0.6):
    box = Polygon(rect(w - 2 * margin, h - 2 * margin, margin, margin)).buffer(tol)
    for i, (s, _, g) in enumerate(layout):
        assert box.contains(g), "outside the sheet"
        for k in keepouts:
            assert g.intersection(Polygon(k)).area < 1, "on a keep-out"
        for t, _, o in layout[:i]:
            if s == t:
                assert g.intersection(o).area < 1 and g.distance(o) > gap - tol, f"overlap or gap {g.distance(o):.2f}"
    return layout


def physics(parts, w, h, sheets, offset=0.0, margin=0.0, **opts):
    items = expand(parts)
    np = NpParams(num_rotations=360, seed=1, iter_mode=1, iter_budget=1500, max_sheets=sheets, n_starts=1,
                  part_holes_mode=1, pole_max=48, final_compact=1, n_threads=2)
    for k, v in opts.items():
        setattr(np, k, v)
    n = len(items)
    outer = [grow(p.outer, offset) for p in items]
    holes = [[grow(r, -offset) for r in p.holes] for p in items]
    sheet = rect(w - 2 * margin, h - 2 * margin)
    tx, ty, an, sid, used = (C.c_double * n)(), (C.c_double * n)(), (C.c_double * n)(), (C.c_int * n)(), C.c_int()
    rc = lib("nest_physics").np_nest(
        n, ints([len(r) for r in outer]), dbls(flat(outer)), ints([p.rotations for p in items]),
        sheets, ints([4] * sheets), dbls(flat([sheet] * sheets)), ints([0] * sheets), None, None,
        ints([len(x) for x in holes]), ints([len(r) for x in holes for r in x]), dbls(flat([r for x in holes for r in x])),
        C.byref(np), tx, ty, an, sid, C.byref(used))
    assert rc == 0
    xf = [(tx[i] + margin, ty[i] + margin, math.degrees(an[i]), 0) for i in range(n)]
    return check(placed(items, sid, xf, sheets), w, h, 2 * offset, margin), used.value, n


def nfp(parts, w, h, sheets, inputOrder=0, **opts):
    p = NfpParams(placementType=1, rotations=4, mutationRate=10, populationSize=10, seed=30, curveTolerance=0.3,
                  clipperScale=1e7, rotationLimit=360, useHoles=1, mode=1, generations=15, numSeeds=4, useParallel=1,
                  tryAllRotations=1)
    for k, v in opts.items():
        setattr(p, k, v)
    items, n = expand(parts), sum(q.copies for q in parts)
    tx, ty, an, sid, idx = (C.c_double * n)(), (C.c_double * n)(), (C.c_double * n)(), (C.c_int * n)(), (C.c_int * n)()
    used, fit = C.c_int(), C.c_double()
    hs = [r for q in parts for r in q.holes]
    order = (C.c_int * 2)(8, inputOrder)          # NfpOptions: structSize, inputOrder
    rc = lib("nfp_nest").nfp_nest_ex(
        len(parts), ints([len(q.outer) for q in parts]), dbls(flat([q.outer for q in parts])), ints([q.copies for q in parts]),
        ints([q.rotations for q in parts]), ints([len(q.holes) for q in parts]), ints([len(r) for r in hs]), dbls(flat(hs)),
        sheets, ints([4] * sheets), dbls(flat([rect(w, h)] * sheets)), ints([0] * sheets), None, None,
        C.byref(p), order, tx, ty, an, sid, idx, C.byref(used), C.byref(fit))
    assert rc >= 0
    return check(placed(items, sid, [(tx[i], ty[i], an[i], 0) for i in range(n)], sheets), w, h), used.value, n


# ---- drawing -------------------------------------------------------------------------------------
def path(g, sx, sy, k):
    d = ""
    for ring in [g.exterior, *g.interiors]:
        d += "M" + "L".join(f"{sx + x * k:.1f} {sy - y * k:.1f}" for x, y in list(ring.coords)[:-1]) + "Z"
    return d


def sheets_svg(layout, w, h, count, title, note="", accent=lambda p, i: p.group, keepouts=(), margin=0.0, per_row=2, unit=None, grain=None, fill_holes=False):
    """One panel: a caption and `count` sheets, per_row in a row."""
    k = (unit or 340 / (per_row * w + (per_row - 1) * w * 0.05))
    gap = w * k * 0.05
    rows = math.ceil(count / per_row)
    W, H = per_row * w * k + (per_row - 1) * gap + 2, rows * (h * k + gap) - gap + 2
    out = [f'<svg viewBox="0 0 {W:.0f} {H:.0f}" role="img" aria-label="{html.escape(title)}">']
    for s in range(count):
        x, y = 1 + (s % per_row) * (w * k + gap), 1 + (s // per_row) * (h * k + gap) + h * k
        out.append(f'<rect class="f-sheet" x="{x:.1f}" y="{y - h * k:.1f}" width="{w * k:.1f}" height="{h * k:.1f}"/>')
        if margin:
            out.append(f'<rect class="f-margin" x="{x + margin * k:.1f}" y="{y - (h - margin) * k:.1f}" '
                       f'width="{(w - 2 * margin) * k:.1f}" height="{(h - 2 * margin) * k:.1f}"/>')
        for r in keepouts:
            out.append(f'<path class="f-keepout" d="{path(Polygon(r), x, y, k)}"/>')
        for i, (t, p, g) in enumerate(layout):
            if t == s:
                out.append(f'<path class="{"f-part f-accent" if accent(p, i) else "f-part"}" d="{path(g, x, y, k)}"/>')
                if fill_holes:                          # numbers cut out of the part: dark, so they can be read
                    out.append(f'<path fill="currentColor" d="{"".join(path(Polygon(r), x, y, k) for r in g.interiors)}"/>')
                if grain and grain(p) is not None:      # a line along the direction the part was drawn in
                    c, a = g.representative_point(), grain(p)(g)
                    dx, dy = 14 * math.cos(a), 14 * math.sin(a)
                    px, py = x + c.x * k, y - c.y * k
                    out.append(f'<path class="f-grain" d="M{px - dx:.1f} {py + dy:.1f}L{px + dx:.1f} {py - dy:.1f}"/>')
    out.append("</svg>")
    note = f" <span>{html.escape(note)}</span>" if note else ""
    return f'<div class="fig-panel"><p><strong>{html.escape(title)}</strong>{note}</p>{"".join(out)}</div>'


def write(name, panels, caption, wide=False, three=False):
    os.makedirs(OUT, exist_ok=True)
    cls = "fig fig-wide" if wide else "fig fig-three" if three else "fig"
    text = f'<figure class="{cls}">\n<div class="fig-panels">\n' + "\n".join(panels) + \
           f'\n</div>\n<figcaption>{caption}</figcaption>\n</figure>\n'
    with open(os.path.join(OUT, name + ".html"), "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
    print(f"{name:28s}{len(text) // 1024:4d} KB")


# ---- made-up parts -------------------------------------------------------------------------------
def mixed():      # the parts of code example 09
    return [Part(rect(420, 300), 3, [rect(300, 180, 60, 60)], 4),
            Part([(0, 0), (360, 0), (360, 110), (110, 110), (110, 320), (0, 320)], 5),
            Part(rect(500, 90), 6, (), 2), Part([(0, 0), (240, 0), (0, 200)], 8), Part(rect(110, 70), 12, group=1)]


def fig_fit():
    names = {1: ("One sheet (max fill)", 1), 0: ("All parts (fewest sheets)", 0), 2: ("All parts (global bin pack)", 0),
             3: ("All parts (group & fill)", 0)}
    panels = []
    for mode, (name, _) in names.items():
        layout, used, n = physics(mixed(), 1000, 700, 5, fit_mode=mode)
        used = max(s for s, _, _ in layout) + 1
        panels.append(sheets_svg(layout, 1000, 700, used, name, f"{len(layout)} of {n} parts, {used} sheet{'s' * (used > 1)}",
                                 accent=lambda p, i: False))
    write("fit_modes", panels, "The four <strong>Fit</strong> choices of OpenNestCollision on the same 34 made-up parts "
          "(code example 09). Real solver output.")


def fig_batch():
    a = [Part(rect(150, 60), 9), Part([(0, 0), (120, 0), (120, 40), (40, 40), (40, 120), (0, 120)], 6)]
    b = [Part([(0, 0), (130, 0), (0, 110)], 10, group=1), Part(rect(90, 90), 5, group=1)]
    off, used, n = nfp(a + b, 600, 420, 2)
    one, _, na = nfp(a, 600, 420, 1)
    two, _, nb = nfp(b, 600, 420, 1)
    assert len(off) == n and len(one) == na and len(two) == nb
    write("batch", [sheets_svg(off, 600, 420, used, "Batch off", "one nest, fewest sheets"),
                    sheets_svg(one + [(1, p, g) for _, p, g in two], 600, 420, 2, "Batch on", "one nest per branch")],
          "Two data-tree branches, black and pink. <strong>Off</strong> mixes them; <strong>On</strong> keeps each branch on "
          "its own sheet. Real OpenNest2 solver output.")


def fig_clearance():
    parts = [Part(rect(150, 90), 5), Part([(0, 0), (160, 0), (160, 50), (50, 50), (50, 140), (0, 140)], 4), Part([(0, 0), (120, 0), (0, 100)], 4)]
    a, _, n = physics(parts, 600, 420, 1, fit_mode=0)
    b, _, _ = physics(parts, 600, 420, 1, fit_mode=0, offset=5, margin=15)
    assert len(a) == n and len(b) == n
    gap = min(g.distance(o) for i, (_, _, g) in enumerate(b) for _, _, o in b[:i])
    write("clearance", [sheets_svg(a, 600, 420, 1, "Offset 0", "parts touch", per_row=1),
                        sheets_svg(b, 600, 420, 1, "Geometry Offset 5, Sheets Offset 15", f"smallest gap {gap:.1f}", per_row=1, margin=15)],
          "Two parts with <strong>Offset</strong> 5 end up at least 10 apart. The dashed line is the 15 margin. Real solver output.")


def fig_holes():
    parts = [Part(rect(260, 260), 2, [rect(200, 200, 30, 30)]), Part(rect(90, 40), 8, group=1), Part([(0, 0), (80, 0), (0, 80)], 6, group=1)]
    panels = []
    for mode, name in ((0, "Element Holes: Off"), (1, "Element Holes: Fill")):
        layout, _, n = physics(parts, 700, 320, 1, fit_mode=0, part_holes_mode=mode)
        panels.append(sheets_svg(layout, 700, 320, 1, name, f"{len(layout)} of {n} parts placed", per_row=1))
    write("element_holes", panels, "<strong>Fill</strong> lets small parts (pink) use the holes of larger parts. Real solver output.")


def saved_curves(rel):
    """{nickname: [closed polyline]} of the curve parameters in an example file."""
    import derive_ghx as ex
    d, out = ex.Definition(rel), {}
    for o in d.list:
        if d.value(o, "Name") == "Curve":
            body = next(c for c in o.iter("chunk") if c.get("name") == "Container")
            branch = next(c for c in o.iter("chunk") if c.get("name") == "Branch")
            out[d.value(body, "NickName")] = [ex.read_curve(c) for c in branch.find("chunks")]
    return out


def as_component(parts, w, h, sheets, offset, margin, **opts):
    """Solve as OpenNest2 does: parts grown by Offset on a sheet shrunk by the Sheets Offset; returns the drawn parts."""
    grown = []
    for p in parts:
        rings = [rounded(p.outer, offset), p.outer, *(rounded(r, -offset) for r in p.holes)]
        x0, y0 = rings[0][0]                        # the plug-in passes every part relative to its first point
        outer, drawn, *holes = [[(x - x0, y - y0) for x, y in r] for r in rings]
        grown.append(Part(outer, p.copies, holes, p.rotations, p.group, drawn))
        grown[-1].source = p
    layout, used, n = nfp(grown, w - 2 * margin, h - 2 * margin, sheets, curveTolerance=1.0, clipperScale=1e5, clipByRects=1,
                          exploreConcave=1, numSeeds=0, edgeSamples=-1, exactNfp=1, stagnationGens=30, smartRotations=1, **opts)
    real = []
    for s, g, shape in layout:
        a, p = angle_of(g, shape), g.source
        x, y = p.outer[0]
        c, d = math.cos(math.radians(a)), math.sin(math.radians(a))
        px, py = shape.exterior.coords[0]
        move = [c, -d, d, c, px - (c * x - d * y) + margin, py - (d * x + c * y) + margin]
        real.append((s, p, affinity.affine_transform(Polygon(p.outer, p.holes), move)))
    return check(real, w, h, 2 * offset, margin + offset, tol=0.1), used, n


def angle_of(p, g):
    """How far a placed outline is turned from the drawn one, in degrees."""
    (a, b), (c, d) = (p.drawn or p.outer)[:2], list(g.exterior.coords)[:2]
    return math.degrees(math.atan2(d[1] - c[1], d[0] - c[0]) - math.atan2(b[1] - a[1], b[0] - a[0])) % 360


def fig_rotation_per_part():
    """The parts and settings of rotation_per_part.ghx, without and with the limits."""
    c = saved_curves("geometry_srf/rotation_per_part.ghx")
    groups = [("Fixed parts", 1, [8]), ("Limited parts", 4, [14, 2, 1]), ("Free parts", 0, [1])]
    panels = []
    for on, title in ((0, "Rotations empty in all groups"), (1, "Rotations 1, 4 and empty")):
        parts = [Part(r, copies[i % len(copies)], rotations=limit * on, group=k)
                 for k, (name, limit, copies) in enumerate(groups) for i, r in enumerate(c[name])]
        layout, _, n = as_component(parts, 2500, 1250, 1, 8, 10, rotations=12, seed=2, generations=5)
        turned = [sorted({round(angle_of(p, g), 2) % 360 for _, p, g in layout if p.group == k}) for k in range(3)]
        print("  limits", bool(on), f"{len(layout)} of {n}", turned)
        assert len(layout) == n
        if on:
            assert turned[0] == [0] and all(a % 90 == 0 for a in turned[1]) and any(a % 90 for a in turned[2])
        note = "plates at 0, corner pieces at " + ", ".join(f"{a:g}" for a in turned[1]) + " degrees" if on else \
            f"plates at {len(turned[0])} and corner pieces at {len(turned[1])} different angles"
        panels.append(sheets_svg(layout, 2500, 1250, 1, title, note, per_row=1, accent=lambda p, i: p.group == 2, unit=0.2,
                                 grain=lambda p: None if p.group == 2 else lambda g: math.radians(angle_of(p, g))))
    write("rotation_per_part", panels, "The 37 parts of the example file on one sheet, nested with OpenNest2, <strong>Rotations</strong> 12. "
          "Grey: rectangular plates (limit 1) and corner pieces (limit 4). Pink: the free group. The line in each grey part shows the "
          "direction it was drawn in. Real solver output.", wide=True)


def fig_order_of_parts():
    """The parts and settings of order_of_parts.ghx, Input Order off and on."""
    import derive_ghx as ex
    parts, (w, h) = [], ex.ORDER_SHEET
    for ring in saved_curves("opennest2/order_of_parts.ghx")["Parts 1-12"]:
        owner = next((p for p in parts if Polygon(p.outer).contains(Polygon(ring))), None)
        owner.holes.append(ring) if owner else parts.append(Part(ring))
    assert len(parts) == len(ex.ORDER_PARTS)
    panels = []
    for on in (0, 1):
        layout, used, n = as_component(parts, w, h, 4, 2, 2, rotations=4, seed=30, generations=5, inputOrder=on)
        on_sheet = [[parts.index(p) + 1 for s, p, _ in layout if s == k] for k in range(used)]
        print("  input order", on, f"{len(layout)} of {n}", on_sheet)
        assert len(layout) == n
        panels.append(sheets_svg(layout, w, h, used, f"Input Order {'on' if on else 'off'}: {used} sheets", per_row=3, unit=0.4,
                                 note="; ".join(f"sheet {k + 1}: " + ", ".join(map(str, q)) for k, q in enumerate(on_sheet)),
                                 accent=lambda p, i: False, fill_holes=True))
    write("order_of_parts", panels, "The same twelve numbered parts, nested with OpenNest2. With <strong>Input Order</strong> on, the parts are placed "
          "in the order 1 to 12; part 4 needs a second sheet, and 5, 7, 9 and 11 still go into gaps on the first. The numbers are cut out of the parts. Real solver output.", wide=True)


def simplified(ring, amount):
    """The Simplify component (on_simplify_outline): fewer vertices, never inside the original."""
    out, off = (C.c_double * (4 * len(ring) + 64))(), C.c_double()
    n = lib("nfp_nest").on_simplify_outline(len(ring), dbls(flat([ring])), C.c_double(amount), 2 * len(ring) + 32, out, C.byref(off))
    assert n > 2
    return [(out[2 * i], out[2 * i + 1]) for i in range(n)]


def hull(ring):
    """The Hull input (on_convex_hull)."""
    order = (C.c_int * (len(ring) + 1))()
    n = lib("nfp_nest").on_convex_hull(len(ring), dbls([c for x, y in ring for c in (x, y, 0.0)]), len(ring) + 1, order)
    pts = [ring[order[i]] for i in range(n)]
    return pts[:-1] if pts[0] == pts[-1] else pts


def fig_outline_detail():
    """One notched part: drawn, simplified and convex hull, and what each choice does to the nest."""
    w, h = 430, 390
    corner = lambda cx, cy, r, a: [(cx + r * math.cos(math.radians(a + t)), cy + r * math.sin(math.radians(a + t))) for t in range(0, 91, 9)]
    bracket = corner(40, 40, 40, 180) + corner(160, 40, 40, 270) + [(200, 50)] + corner(85, 75, 25, 180)[::-1] + \
        corner(85, 105, 25, 90)[::-1] + [(200, 130)] + corner(160, 140, 40, 0) + corner(40, 140, 40, 90)
    slug = corner(30, 30, 30, 180) + corner(100, 30, 30, 270) + corner(100, 40, 30, 0) + corner(30, 40, 30, 90)
    choices = [("As drawn", lambda r: r), ("Simplified by 2", lambda r: simplified(r, 2.0)), ("Hull", hull)]
    panels = []
    for name, use in choices:
        new = use(bracket)
        assert Polygon(new).buffer(1e-6).contains(Polygon(bracket)), name
        panels.append(outline_svg(bracket, new, name, f"{len(new)} vertices"))
    for name, use in choices:
        parts = [Part(use(bracket), 4, drawn=bracket), Part(use(slug), 4, group=1, drawn=slug)]
        t = time.perf_counter()
        layout, _, n = nfp(parts, w, h, 1, rotations=4, curveTolerance=0.72, clipperScale=1e5, clipByRects=1, exploreConcave=1,
                           generations=10, numSeeds=0, edgeSamples=-1, exactNfp=1, stagnationGens=30, smartRotations=1)
        print(f"  {name}: {len(layout)} of {n}, {time.perf_counter() - t:.2f} s", flush=True)
        panels.append(sheets_svg(layout, w, h, 1, name, f"{len(layout)} of {n} parts", per_row=1))
    write("outline_detail", panels, "Top: the outline the solver works with (pink) over the real part (grey). Bottom: the same eight "
          "made-up parts nested by OpenNest2 with each outline. The simplified outline still has the notch, so the small parts go "
          "in; the hull has closed it. Real solver output.", three=True)


def outline_svg(real, used, title, note):
    x0, y0, x1, y1 = Polygon(used).union(Polygon(real)).bounds
    k = 340 / (x1 - x0 + 8)
    at = lambda r: path(Polygon(r), (4 - x0) * k, (y1 + 4) * k, k)
    dots = "".join(f'<circle class="f-dot" cx="{(x + 4 - x0) * k:.1f}" cy="{(y1 + 4 - y) * k:.1f}" r="2.6"/>' for x, y in used)
    return f'<div class="fig-panel"><p><strong>{html.escape(title)}</strong> <span>{html.escape(note)}</span></p>' \
           f'<svg viewBox="0 0 340 {(y1 - y0 + 8) * k:.0f}" role="img" aria-label="{html.escape(title)}, {html.escape(note)}">' \
           f'<path class="f-part" d="{at(real)}"/><path class="f-outline" d="{at(used)}"/>{dots}</svg></div>'


def fig_constructive():
    parts = [Part(rect(420, 300), 3, [rect(300, 180, 60, 60)]),
             Part([(0, 0), (360, 0), (360, 110), (110, 110), (110, 320), (0, 320)], 5),
             Part([(0, 0), (240, 0), (0, 200)], 8, group=1), Part(rect(110, 70), 12)]
    keep = rect(80, 80)
    rings, owner, hole = [], [], []
    for i, p in enumerate(parts):
        for j, r in enumerate([p.outer] + p.holes):
            rings.append(r); owner.append(i); hole.append(int(j > 0))
    rings.append(keep); owner.append(-1); hole.append(0)
    starts = [sum(len(r) for r in rings[:i]) for i in range(len(rings))]
    q = NcParams(C.sizeof(NcParams), 4, 8, 4, 32, 4, 2, 100, 8, 0, 10, 1000 / 30, 100000)
    n = sum(p.copies for p in parts)
    out = (NcPlacement * n)()
    fn = lib("nest_constructive").nc_solve
    fn.argtypes = [C.c_void_p, C.c_int] + [C.c_void_p] * 4 + [C.c_int, C.c_void_p, C.c_void_p, C.c_int, C.c_void_p, C.c_void_p,
                   C.c_void_p, C.c_int, C.c_double, C.c_double, C.c_void_p, C.c_void_p, C.c_int, C.c_void_p]
    rc = fn(dbls(flat(rings)), sum(map(len, rings)), ints(starts), ints([len(r) for r in rings]), ints(owner), ints(hole), len(rings),
            ints([p.copies for p in parts]), ints([0, 0, 1, 0]), len(parts), dbls([0, math.pi / 2, math.pi, 1.5 * math.pi]),
            ints([0] * 4), ints([4] * 4), 4, 1000, 700, C.byref(q), out, n, None)
    assert rc in (0, 1)
    layout = placed([parts[o.part] for o in out], [o.sheet for o in out], [(o.tx, o.ty, math.degrees(o.angle), o.mirrored) for o in out], 4)
    check(layout, 1000, 700, keepouts=[keep])
    used = max(s for s, _, _ in layout) + 1
    write("constructive", [sheets_svg(layout, 1000, 700, used, f"{len(layout)} of {n} parts, {used} sheets", "only 0, 90, 180 and 270 degrees", keepouts=[keep])],
          "Code example 10: a keep-out in the sheet corner, triangles (pink) may be mirrored. Real solver output on made-up parts.", wide=True)


def fig_nest3d():
    shapes = [([(0, 0), (40, 0), (40, 15), (15, 15), (15, 40), (0, 40)], 20, 6), ([(0, 0), (30, 0), (0, 30)], 30, 6), (rect(20, 20), 20, 8)]
    vc, xyz, tc, tris, faces = [], [], [], [], []
    for xy, h, _ in shapes:
        m = len(xy)
        xyz += [c for z in (0, h) for x, y in xy for c in (x, y, z)]
        t = [i for a in range(1, m - 1) for i in (0, a + 1, a, m, m + a, m + a + 1)] + \
            [i for a in range(m) for i in (a, (a + 1) % m, m + (a + 1) % m, a, m + (a + 1) % m, m + a)]
        vc.append(2 * m); tc.append(len(t) // 3); tris += t
        faces.append([list(range(m))[::-1], list(range(m, 2 * m))] + [[a, (a + 1) % m, m + (a + 1) % m, m + a] for a in range(m)])
    n = sum(s[2] for s in shapes)
    q = NsParams(40, 24, 0.0, 1, 2, 2.0)
    tx, ty, tz, rot = (C.c_double * n)(), (C.c_double * n)(), (C.c_double * n)(), (C.c_double * (9 * n))()
    box, idx, used, gpu = (C.c_int * n)(), (C.c_int * n)(), C.c_int(), C.c_int()
    fn = lib("nest_spectral").nest_spectral
    fn.argtypes = [C.c_int] + [C.c_void_p] * 5 + [C.c_double] * 3 + [C.c_void_p] * 9
    got = fn(3, ints(vc), dbls(xyz), ints(tc), ints(tris), ints([s[2] for s in shapes]), 100, 100, 100, C.byref(q),
             tx, ty, tz, rot, box, idx, C.byref(used), C.byref(gpu))
    base = [0]
    for v in vc:
        base.append(base[-1] + v)
    solids = []
    for i in range(n):
        if box[i] < 0:
            continue
        pi, R, T = idx[i], rot[9 * i:9 * i + 9], (tx[i], ty[i], tz[i])
        P = []
        for v in range(vc[pi]):
            x, y, z = xyz[3 * (base[pi] + v):3 * (base[pi] + v) + 3]
            P.append(tuple(R[3 * r] * x + R[3 * r + 1] * y + R[3 * r + 2] * z + T[r] for r in range(3)))
            assert all(-0.01 <= c <= 100.01 for c in P[-1]), "outside the box"
        solids.append((pi, P))
    # view from +x, -y, +z; depth-buffer per pixel is overkill, so split nothing and sort faces by distance
    c, s = math.cos(math.radians(30)), math.sin(math.radians(30))
    proj = lambda p: ((p[0] + p[1]) * c, -p[2] + (p[0] - p[1]) * s)
    view = (0.612, -0.612, 0.5)
    quads = []
    for pi, P in solids:
        for f in faces[pi]:
            v = [P[j] for j in f]
            u, w = [v[1][k] - v[0][k] for k in range(3)], [v[2][k] - v[1][k] for k in range(3)]
            nrm = (u[1] * w[2] - u[2] * w[1], u[2] * w[0] - u[0] * w[2], u[0] * w[1] - u[1] * w[0])
            if sum(a * b for a, b in zip(nrm, view)) <= 1e-9:
                continue
            quads.append((v, pi, nrm))
    order = painter(quads, view, proj)
    xs = [proj(p) for p in [(x, y, z) for x in (0, 100) for y in (0, 100) for z in (0, 100)]]
    x0, y0 = min(p[0] for p in xs) - 2, min(p[1] for p in xs) - 2
    W, H = max(p[0] for p in xs) - x0 + 2, max(p[1] for p in xs) - y0 + 2
    line = lambda pts, cls: f'<path class="{cls}" d="M' + "L".join("%.1f %.1f" % proj(p) for p in pts) + '"/>'
    svg = [f'<svg viewBox="{x0:.1f} {y0:.1f} {W:.1f} {H:.1f}" role="img" aria-label="3D nesting result">']
    svg += [line(e, "f-box") for e in ([(100, 100, 0), (0, 100, 0), (0, 0, 0)], [(0, 100, 0), (0, 100, 100)])]
    for v, pi, nrm in order:
        side = "f-top" if nrm[2] > 0 else ("f-left" if abs(nrm[1]) > abs(nrm[0]) else "f-right")
        d = "M" + "L".join("%.1f %.1f" % proj(p) for p in v) + "Z"
        svg.append(f'<path class="f-solid" d="{d}"/><path class="f-face {side}{" f-accent" if pi == 2 else ""}" d="{d}"/>')
    svg += [line(e, "f-box") for e in ([(0, 0, 100), (100, 0, 100), (100, 100, 100), (0, 100, 100), (0, 0, 100)],
                                       [(0, 0, 0), (100, 0, 0), (100, 100, 0)], [(0, 0, 0), (0, 0, 100)], [(100, 0, 0), (100, 0, 100)], [(100, 100, 0), (100, 100, 100)])]
    svg.append("</svg>")
    write("nest_3d", [f'<div class="fig-panel fig-3d"><p><strong>{got} of {n} meshes</strong> <span>100 x 100 x 100 box, clearance 2</span></p>{"".join(svg)}</div>'],
          "Code example 11: L blocks, wedges and cubes (pink) packed by the 3D engine. Real solver output on made-up parts.", wide=True)


def painter(quads, view, proj):
    """Back-to-front order of flat faces: a face goes after every overlapping face it lies in front of."""
    polys = [Polygon([proj(p) for p in q[0]]).buffer(-0.05) for q in quads]
    plane = [(q[2], sum(a * b for a, b in zip(q[2], q[0][0]))) for q in quads]
    side = lambda q, pl: [sum(a * b for a, b in zip(pl[0], p)) - pl[1] for p in q[0]]
    n, after = len(quads), [set() for _ in quads]
    for i in range(n):
        for j in range(i):
            if not polys[i].intersects(polys[j]) or polys[i].intersection(polys[j]).area < 0.05:
                continue
            e = 1e-6 * max(1, abs(plane[j][1]))
            if all(d >= -e for d in side(quads[i], plane[j])) or all(d <= 1e-6 * max(1, abs(plane[i][1])) for d in side(quads[j], plane[i])):
                after[i].add(j)
            else:
                after[j].add(i)
    out, done = [], set()
    while len(out) < n:
        ready = [i for i in range(n) if i not in done and after[i] <= done] or [min((i for i in range(n) if i not in done), key=lambda i: len(after[i] - done))]
        for i in ready:
            out.append(quads[i]); done.add(i)
    return out


# ---- wiring diagrams -----------------------------------------------------------------------------
def fig_wiring(name, rel, focus):
    root = ET.parse(os.path.join(FILES, rel)).getroot()
    val = lambda c, n: next((i for i in c.findall("./items/item") if i.get("name") == n), None)
    txt = lambda c, n: (lambda i: (i.text or "") if i is not None else "")(val(c, n))

    def bounds(c):
        a = next((k for k in c.findall("./chunks/chunk") if k.get("name") == "Attributes"), None)
        b = val(a, "Bounds") if a is not None else None
        return tuple(float(b.find(t).text) for t in "XYWH") if b is not None else None
    out_at, boxes, wires = {}, [], []
    for o in root.iter("chunk"):
        if o.get("name") != "Object":
            continue
        kind, body = txt(o, "Name"), next(c for c in o.iter("chunk") if c.get("name") == "Container")
        if kind in ("Group", "Scribble", "Sketch") or bounds(body) is None:
            continue
        x, y, w, h = bounds(body)
        ports = [c for c in body.iter("chunk") if c.get("name") in ("param_input", "param_output", "InputParam", "OutputParam")]
        label = txt(body, "NickName") or kind
        value = ""
        if kind == "Panel":
            label, value = "", txt(body, "UserText")
        elif kind == "Boolean Toggle":
            value = txt(body, "ToggleValue").capitalize()
        elif kind == "Number Slider":
            s = next((c for c in body.iter("chunk") if c.get("name") == "Slider"), None)
            value = f"{float(txt(s, 'Value')):g}" if s is not None else ""
            label = txt(body, "NickName") or "Slider"
        rows = []
        for p in ports:
            b = bounds(p)
            if b is None:
                continue
            inp = p.get("name").lower().startswith(("param_in", "in"))
            rows.append((inp, txt(p, "NickName") or txt(p, "Name"), b[1] + b[3] / 2))
            if inp:
                wires += [(i.text, (x, b[1] + b[3] / 2)) for i in p.findall("./items/item") if i.get("name") == "Source"]
            else:
                out_at[txt(p, "InstanceGuid")] = (x + w, b[1] + b[3] / 2)
        if not ports:
            out_at[txt(body, "InstanceGuid")] = (x + w, y + h / 2)
            wires += [(i.text, (x, y + h / 2)) for i in body.findall("./items/item") if i.get("name") == "Source"]
        boxes.append((kind, label, value, x, y, w, h, rows))
    # keep only what is connected to the component: loose objects elsewhere on the canvas would blow up the figure
    at = lambda p: next((i for i, b in enumerate(boxes) if b[3] - 1 <= p[0] <= b[3] + b[5] + 1 and b[4] <= p[1] <= b[4] + b[6]), None)
    links = [(at(out_at[s]), at(p)) for s, p in wires if s in out_at]
    keep = {i for i, b in enumerate(boxes) if b[0] in focus and b[7]} or set(range(len(boxes)))
    while more := {j for l in links if set(l) & keep for j in l} - keep - {None}:
        keep |= more
    wires = [(s, p) for s, p in wires if at(p) in keep]
    boxes = [b for i, b in enumerate(boxes) if i in keep]
    x0, y0 = min(b[3] for b in boxes) - 12, min(b[4] for b in boxes) - 12
    W, H = max(b[3] + b[5] for b in boxes) - x0 + 12, max(b[4] + b[6] for b in boxes) - y0 + 12
    svg = [f'<svg viewBox="{x0:.0f} {y0:.0f} {W:.0f} {H:.0f}" style="min-width:{min(W, 620):.0f}px;max-width:{W * 1.15:.0f}px" role="img" aria-label="Wiring of {html.escape(rel)}">']
    for src, (bx, by) in wires:
        if src in out_at:
            ax, ay = out_at[src]
            d = max(20, abs(bx - ax) / 2)
            svg.append(f'<path class="w-wire" d="M{ax:.1f} {ay:.1f}C{ax + d:.1f} {ay:.1f} {bx - d:.1f} {by:.1f} {bx:.1f} {by:.1f}"/>')
    T = lambda x, y, s, a="start", c="": f'<text x="{x:.1f}" y="{y:.1f}" text-anchor="{a}"{c and f" class={chr(34)}{c}{chr(34)}"}>{html.escape(s)}</text>'
    for kind, label, value, x, y, w, h, rows in boxes:
        hit = kind in focus
        svg.append(f'<rect class="w-box{" w-focus" if hit else ""}" x="{x:.1f}" y="{y:.1f}" width="{w:.1f}" height="{h:.1f}" rx="3"/>')
        if rows:
            svg += [T(x + 5, cy + 3, n) if inp else T(x + w - 5, cy + 3, n, "end") for inp, n, cy in rows]
            li, lo = max([len(n) for i, n, _ in rows if i] + [0]), max([len(n) for i, n, _ in rows if not i] + [0])
            cx = x + 5 + li * 4.6 + (w - 10 - (li + lo) * 4.6) / 2
            svg.append(f'<text class="w-name" transform="translate({cx + 3:.1f} {y + h / 2:.1f}) rotate(-90)" text-anchor="middle">{html.escape(label if len(label) * 5.5 < h else label[:int(h / 5.5)])}</text>')
        else:
            lines = [l for l in value.splitlines()[:max(1, int(h // 12))]] if kind == "Panel" else [f"{label}  {value}".strip()]
            for i, l in enumerate(lines):
                svg.append(T(x + w / 2, y + h / 2 + 3 + (i - (len(lines) - 1) / 2) * 12, l[:int(w / 4.6)], "middle"))
    svg.append("</svg>")
    write("wiring_" + name, [f'<div class="fig-panel fig-wiring">{"".join(svg)}</div>'],
          f"Wiring in <code>{os.path.basename(rel)}</code>, drawn from the file. This is a diagram, not a screenshot.", wide=True)


FIGS = {"fit": fig_fit, "batch": fig_batch, "clearance": fig_clearance, "holes": fig_holes, "rotation_per_part": fig_rotation_per_part, "order_of_parts": fig_order_of_parts, "outline_detail": fig_outline_detail,
        "constructive": fig_constructive, "nest3d": fig_nest3d}
WIRING = {
    "opennest1": ("opennest1/opennest1.ghx", ["OpenNest1"]), "opennest2": ("opennest2/opennest2.ghx", ["OpenNest2"]),
    "opennest_collision": ("opennest_collision/opennestcollision.ghx", ["OpenNestCollision"]),
    "geometry": ("geometry/geometry.ghx", ["Geometry"]), "geometry_srf": ("geometry_srf/geometry_surface.ghx", ["Geometry (Surfaces)"]),
    "rotation_per_part": ("geometry_srf/rotation_per_part.ghx", ["Geometry (Surfaces)", "Merge"]),
    "order_of_parts": ("opennest2/order_of_parts.ghx", ["Geometry", "OpenNest2", "OpenNest1"]),
    "sheets": ("sheets/sheets.ghx", ["Sheets"]), "sheets_surfaces": ("sheets_surfaces/sheet_surface.ghx", ["Sheets (Surfaces)"]),
    "merge": ("merge/merge.ghx", ["Merge"]), "nest_options": ("nest_options/nest_options_untested.ghx", ["NestOptions"]),
    "opennest_constructive": ("opennest_constructive/opennest_constructive_untested.ghx", ["OpenNest Constructive"]),
}

if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--libs", default=".")
    ap.add_argument("names", nargs="*")
    ARGS = ap.parse_args()
    for key, fn in FIGS.items():
        if not ARGS.names or key in ARGS.names:
            fn()
    for key, (rel, focus) in WIRING.items():
        if not ARGS.names or "wiring" in ARGS.names or key in ARGS.names:
            fig_wiring(key, rel, focus)
