"""Read DXF, SVG, session (.pb) and COMPAS JSON files, and turn their curves into parts and sheets.

Knows nothing about MCP. Curves come out in the unit of the file with y up; SVG files are flipped for that.
"""

import itertools
import json
import logging
import math
import os
from collections import Counter
from collections.abc import Iterable
from collections.abc import Iterator
from dataclasses import dataclass
from dataclasses import field
from pathlib import Path
from typing import Any

from shapely.geometry import LineString
from shapely.geometry import Polygon
from shapely.strtree import STRtree
from shapely.validation import explain_validity

from . import labels
from .job import MAX_FILE_MB
from .job import MAX_PART_KINDS
from .job import MAX_POINTS
from .job import JobError
from .job import Part
from .job import Ring
from .job import Sheet
from .job import sheet_at_origin
from .models import DrawingProblem

MAX_ENTITIES = 100_000
READABLE = (".dxf", ".svg", ".pb", ".json")


@dataclass
class Curve:
    points: Ring
    closed: bool
    layer: str = ""
    name: str = ""
    is_sheet: bool = False
    copies: int = 1
    rotations: int = 0
    curved: bool = False  # flattened from an arc or spline
    turn: float = 0.0  # degrees, see Part.turn
    is_text: bool = (
        False  # strokes of a label: they move with the part, also when they are closed as in O
    )


@dataclass
class Drawing:
    curves: list[Curve]
    units: str = ""  # "" = the file does not say
    ignored: Counter[str] = field(default_factory=Counter)
    notes: list[str] = field(default_factory=list)
    settings: dict[str, float] = field(
        default_factory=dict
    )  # spacing, sheet_margin and rotations stored in the file
    curve_tolerance: float = 0.0
    open_is_problem: bool = (
        True  # False: open curves outside the parts are left out, not reported as broken
    )

    @property
    def size(self) -> float:
        xs = [p[0] for c in self.curves for p in c.points]
        ys = [p[1] for c in self.curves for p in c.points]

        return math.hypot(max(xs) - min(xs), max(ys) - min(ys)) if xs else 0.0


def read(path: Path, units: str | None = None, curve_tolerance: float | None = None) -> Drawing:
    """Read a file. `units` is the real unit of the file, for files that give none or a wrong one."""
    suffix = path.suffix.lower()

    if suffix == ".dwg":
        raise JobError(
            f"Cannot read {path.name}: DWG is a closed format. Save the drawing as DXF in the CAD program and use that file."
        )

    if suffix not in READABLE:
        raise JobError(
            f"Cannot read {path.name}: use a .dxf, .svg, .pb (session) or .json (COMPAS) file."
        )

    if not path.is_file():
        raise JobError(f"There is no file {path}.")

    if path.stat().st_size > MAX_FILE_MB * 1024 * 1024:
        raise JobError(
            f"{path.name} is larger than {MAX_FILE_MB} MB. Export only the outlines to cut."
        )

    if suffix == ".dxf":
        drawing = _read_dxf(path, units, curve_tolerance)
    elif suffix == ".svg":
        drawing = _read_svg(path, units, curve_tolerance)
    elif suffix == ".pb":
        from .session_file import read_session

        drawing = read_session(path)
    else:
        drawing = _read_compas(path)

    drawing.units = units or drawing.units
    points = sum(len(c.points) for c in drawing.curves)

    if points > MAX_POINTS:
        raise JobError(
            f"{path.name} has {points} points, the limit is {MAX_POINTS}. Raise file_options.curve_tolerance or simplify the drawing."
        )

    if not all(math.isfinite(v) for c in drawing.curves for p in c.points for v in p):
        raise JobError(f"{path.name} has coordinates that are not numbers.")

    return drawing


# ---------------------------------------------------------------------------------------------------- DXF and SVG


def _ezdxf() -> Any:
    """Import ezdxf without its font cache: by default the first import writes to the home folder of the user."""
    before = os.environ.get("XDG_CACHE_HOME")
    os.environ["XDG_CACHE_HOME"] = str(Path(__file__).parent / "ezdxf_cache")

    try:
        import ezdxf
        import ezdxf.disassemble
        import ezdxf.path
        import ezdxf.recover
    finally:
        if before is None:
            del os.environ["XDG_CACHE_HOME"]
        else:
            os.environ["XDG_CACHE_HOME"] = before

    logging.getLogger("ezdxf").setLevel(logging.ERROR)

    return ezdxf


def _flatten(
    found: list[tuple[Any, str, str]], drawing: Drawing, units: str, tolerance: float | None
) -> None:
    """Curves from ezdxf paths with their layer and name."""
    from .job import MM_PER_UNIT

    boxes = [p for path, _, _ in found for p in path.control_vertices()]
    size = (
        math.hypot(
            max(p.x for p in boxes) - min(p.x for p in boxes),
            max(p.y for p in boxes) - min(p.y for p in boxes),
        )
        if boxes
        else 0.0
    )

    if tolerance is None:
        tolerance = 0.05 / MM_PER_UNIT[units] if units else 2e-5 * size

    tolerance = max(tolerance, 1e-7 * size, 1e-12)
    left = MAX_POINTS + 1

    for path, layer, name in found:
        points = [
            (p.x, p.y) for p in itertools.islice(path.flattening(tolerance, segments=8), left)
        ]
        left -= len(points)

        if left <= 0:
            raise JobError(
                f"The drawing has more than {MAX_POINTS} points. Raise file_options.curve_tolerance or simplify the drawing."
            )

        if len(points) < 2:
            continue

        curved = bool(path.has_curves)

        if curved:
            drawing.curve_tolerance = tolerance

        drawing.curves.append(Curve(points, bool(path.is_closed), layer, name, curved=curved))


def _read_dxf(path: Path, units: str | None, tolerance: float | None) -> Drawing:
    ezdxf = _ezdxf()

    try:
        try:
            doc = ezdxf.readfile(path)
        except ezdxf.DXFStructureError:
            doc, _ = ezdxf.recover.readfile(path)
    except (OSError, ezdxf.DXFError, ValueError) as error:
        raise JobError(
            f"{path.name} is not a readable DXF file ({error}). Save it again as an ASCII DXF, for example R2010."
        ) from error

    drawing = Drawing([], {1: "in", 2: "ft", 4: "mm", 5: "cm", 6: "m"}.get(doc.units, ""))
    hidden = {layer.dxf.name.lower() for layer in doc.layers if layer.is_off() or layer.is_frozen()}
    kinds = {"LINE", "ARC", "CIRCLE", "ELLIPSE", "SPLINE", "LWPOLYLINE", "POLYLINE"}
    found = []

    for count, entity in enumerate(ezdxf.disassemble.recursive_decompose(doc.modelspace())):
        if count >= MAX_ENTITIES:
            raise JobError(
                f"{path.name} has more than {MAX_ENTITIES} entities. Export only the outlines to cut."
            )

        kind, layer = entity.dxftype(), entity.dxf.get("layer", "0")

        if layer.lower() in hidden or entity.dxf.get("invisible", 0):
            drawing.ignored["objects on hidden layers"] += 1
        elif kind not in kinds or (
            kind == "POLYLINE" and not (entity.is_2d_polyline or entity.is_3d_polyline)
        ):
            drawing.ignored[kind] += 1
        else:
            try:
                curve = ezdxf.path.make_path(entity)
            except (TypeError, ValueError, ezdxf.DXFError):
                drawing.ignored[f"unreadable {kind}"] += 1
                continue

            if len(curve):
                found.append((curve, layer, ""))

    _flatten(found, drawing, units or drawing.units, tolerance)

    return drawing


def _read_svg(path: Path, units: str | None, tolerance: float | None) -> Drawing:
    import xml.etree.ElementTree as ElementTree

    import svgelements as svg

    ezdxf = _ezdxf()

    try:
        # 25.4 dots per inch: lengths with a unit come out in millimetres
        with open(path, "rb") as f:
            root = svg.SVG.parse(f, ppi=25.4, reify=True)
    except (ElementTree.ParseError, ValueError, OSError, RecursionError) as error:
        raise JobError(f"{path.name} is not a readable SVG file ({error}).") from error

    width = str((root.values.get("attributes") or {}).get("width", ""))
    physical = width.strip().lower().endswith(("mm", "cm", "in", "pt", "pc", "q"))

    if (root.values.get("attributes") or {}).get("data-unit"):
        raise JobError(
            f"{path.name} is a picture of a layout, only to look at. Use the .pb, .json or .dxf file of this layout."
        )

    drawing = Drawing([], "mm" if physical else "")

    if not physical:
        drawing.notes.append("The SVG gives no real size, so its numbers are taken as they are.")

    found: list[tuple[Any, str, str]] = []
    count = 0

    def walk(element: Any, layer: str) -> None:
        nonlocal count
        count += 1

        if count > MAX_ENTITIES:
            raise JobError(
                f"{path.name} has more than {MAX_ENTITIES} elements. Export only the outlines to cut."
            )

        own = (element.values or {}).get("attributes", {}) if hasattr(element, "values") else {}
        style = own.get("style", "").replace(" ", "")

        if (
            own.get("display") == "none"
            or "display:none" in style
            or own.get("visibility") == "hidden"
        ):
            drawing.ignored["hidden elements"] += 1
        elif isinstance(element, svg.Group):
            label = (
                own.get("{http://www.inkscape.org/namespaces/inkscape}label")
                or own.get("id")
                or layer
            )

            for child in element:
                walk(child, label if not isinstance(element, svg.SVG) else layer)
        elif isinstance(element, svg.Shape):
            for sub in svg.Path(element).as_subpaths():
                curve = _svg_path(ezdxf, sub)

                if curve is not None:
                    found.append((curve, layer, own.get("id", "")))
        else:
            drawing.ignored[type(element).__name__.lower()] += 1

    walk(root, "")
    _flatten(found, drawing, units or drawing.units, tolerance)

    if (
        physical and units and units != "mm"
    ):  # the caller says the numbers mean something else than the file says
        drawing.notes.append(
            f"The size in the SVG file is ignored, one of its millimetres is taken as one {units}."
        )

    return drawing


def _svg_path(ezdxf: Any, segments: Iterable[Any]) -> Any:
    import svgelements as svg

    def xy(p: Any) -> tuple[float, float]:
        return p.x, -p.y

    curve = None

    for s in segments:
        if isinstance(s, svg.Move):
            curve = ezdxf.path.Path(xy(s.end))
        elif curve is None:
            continue
        elif isinstance(s, svg.Close):
            curve.close()
        elif isinstance(s, svg.Line):
            curve.line_to(xy(s.end))
        elif isinstance(s, svg.QuadraticBezier):
            curve.curve3_to(xy(s.end), xy(s.control))
        elif isinstance(s, svg.CubicBezier):
            curve.curve4_to(xy(s.end), xy(s.control1), xy(s.control2))
        elif isinstance(s, svg.Arc):
            for c in s.as_cubic_curves():
                curve.curve4_to(xy(c.end), xy(c.control1), xy(c.control2))

    return curve if curve is not None and len(curve) else None


# ---------------------------------------------------------------------------------------------------- COMPAS JSON


def _read_compas(path: Path) -> Drawing:
    """nest_geo, nest_sheets, nest_result and polylines written with compas.json_dump, read without loading any class."""

    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except (ValueError, OSError, RecursionError) as error:
        raise JobError(f"{path.name} is not a readable JSON file ({error}).") from error

    drawing = Drawing([])

    def points(value: Any) -> Ring:
        value = value.get("data", value) if isinstance(value, dict) else value
        value = value.get("points", value) if isinstance(value, dict) else value
        out = []

        for p in value:
            p = p.get("data", p) if isinstance(p, dict) else p
            p = p.get("point", p) if isinstance(p, dict) else p
            out.append((float(p[0]), float(p[1])))

        return out

    def add(item: dict[str, Any], is_sheet: bool) -> None:
        for i, ring in enumerate([item["outline"], *item.get("holes", [])]):
            copies, rotations = (
                (int(item.get("copies", 1)), int(item.get("rotations", 0))) if i == 0 else (1, 0)
            )
            drawing.curves.append(
                Curve(
                    points(ring),
                    True,
                    "sheets" if is_sheet else "parts",
                    is_sheet=is_sheet,
                    copies=copies,
                    rotations=rotations,
                )
            )

        if item.get("attributes"):
            drawing.ignored["attributes"] += len(item["attributes"])

    def walk(value: Any, depth: int = 0) -> None:
        if depth > 50:
            raise JobError(f"{path.name} is nested too deeply.")

        if isinstance(value, dict):
            kind = str(value.get("dtype", "")).rsplit("/", 1)[-1]
            body = value.get("data", {})

            if kind == "nest_geo":
                for item in body["parts"]:
                    add(item, False)
            elif kind == "nest_sheets":
                for item in body["sheets"]:
                    add(item, True)
            elif kind in ("Polyline", "Polygon"):
                ring = points(value)
                drawing.curves.append(
                    Curve(ring, kind == "Polygon" or ring[0] == ring[-1], "parts")
                )
            elif kind and "geo" not in body:
                drawing.ignored[kind] += 1
            else:
                for child in value.values():
                    walk(child, depth + 1)
        elif isinstance(value, list):
            for child in value:
                walk(child, depth + 1)

    try:
        walk(data)
    except (KeyError, TypeError, IndexError, AttributeError) as error:
        raise JobError(
            f"{path.name} is not a COMPAS file with parts: expected nest_geo, nest_sheets or polylines from compas.json_dump."
        ) from error

    if not drawing.curves:
        raise JobError(
            f"{path.name} has no nest_geo, nest_sheets or polylines. Layouts written by nest are read by validate_layout only."
        )

    return drawing


# ---------------------------------------------------------------------------------------------------- parts and sheets


@dataclass
class Arranged:
    parts: list[Part]
    sheets: list[Sheet]
    sheet_corners: list[tuple[float, float]]  # lower left corner of every sheet in the drawing
    problems: list[DrawingProblem]
    notes: list[str]
    layers: dict[str, int] = field(
        default_factory=dict
    )  # closed outlines of parts and holes, by the layer they are drawn on


def arrange(
    drawing: Drawing,
    layers: list[str] | None = None,
    sheet_layer: str | None = None,
    join_tolerance: float | None = None,
) -> Arranged:
    """Join open curves, find holes by containment, and tell sheets from parts."""
    from .job import MM_PER_UNIT

    names = {c.layer.lower(): c.layer for c in drawing.curves}

    for asked in [*(layers or []), *([sheet_layer] if sheet_layer else [])]:
        if asked.lower() not in names:
            raise JobError(
                f"There is no layer {asked!r} with curves. Layers in the file: {', '.join(sorted(names.values())) or 'none'}."
            )

    if join_tolerance is None:
        join_tolerance = 0.1 / MM_PER_UNIT[drawing.units] if drawing.units else 5e-5 * drawing.size

    wanted = {name.lower() for name in layers} if layers else None
    sheet_curves, part_curves, texts = [], [], []

    for c in drawing.curves:
        if c.is_sheet or (sheet_layer and c.layer.lower() == sheet_layer.lower()):
            sheet_curves.append(c)
        elif wanted is None or c.layer.lower() in wanted:
            (
                texts
                if c.is_text or (c.layer.upper() == labels.LAYER and wanted != {c.layer.lower()})
                else part_curves
            ).append(c)

    problems: list[DrawingProblem] = []
    notes = list(drawing.notes)

    if drawing.ignored:
        notes.append(
            "Ignored: "
            + ", ".join(f"{n} x {kind}" for kind, n in sorted(drawing.ignored.items()))
            + "."
        )

    sheets, corners = [], []
    rings, loose = _close(sheet_curves, join_tolerance)

    for outline, holes in _nest(rings, problems, notes):
        sheets.append(sheet_at_origin(outline.points, [h.points for h in holes]))
        corners.append((min(p[0] for p in outline.points), min(p[1] for p in outline.points)))

    _report_open(loose, join_tolerance, problems)

    rings, loose = _close(part_curves, join_tolerance)
    nested = _nest(rings, problems, notes)

    if len(nested) > MAX_PART_KINDS:
        raise JobError(
            f"The file has {len(nested)} parts, the limit is {MAX_PART_KINDS}. Split the drawing, or draw equal parts once and use copies."
        )

    parts = [
        Part(
            [*o.points],
            [h.points for h in holes],
            [],
            o.copies,
            o.rotations,
            o.name or f"part {i}",
            o.layer,
            o.turn,
        )
        for i, (o, holes) in enumerate(nested, 1)
    ]
    layers = dict(Counter(c.layer for outline, holes in nested for c in [outline, *holes]))
    loose += [
        Curve([*c.points, c.points[0]] if c.closed else c.points, False, c.layer) for c in texts
    ]
    open_curves = loose
    loose = _marks(parts, loose, join_tolerance)

    if drawing.open_is_problem:
        _report_open(loose, join_tolerance, problems)
    elif loose:
        notes.append(f"Ignored: {len(loose)} x open curve outside the parts.")

    left = {id(c) for c in loose}
    marks = Counter(c.layer for c in open_curves if id(c) not in left)

    if marks:
        where = ", ".join(f"{n} on layer {layer or '-'}" for layer, n in sorted(marks.items()))
        notes.append(
            f"Open curves inside parts, such as engraving: {where}. They move with their part and are written to layer MARKS."
        )

    return Arranged(parts, sheets, corners, problems, notes, layers)


def _close(curves: list[Curve], tolerance: float) -> tuple[list[Curve], list[Curve]]:
    """Closed curves, and the open ones left after joining ends that meet."""
    closed, loose = [], []

    for c in curves:
        points = [c.points[0]]
        points += [p for p in c.points[1:] if math.dist(p, points[-1]) > 0]
        c.points = points

        if len(points) > 3 and math.dist(points[0], points[-1]) <= tolerance:
            points.pop()
            closed.append(c)
        elif c.closed and len(points) >= 3:
            closed.append(c)
        elif len(points) >= 2:
            loose.append(c)

    # join open curves of one layer end to end
    cell = max(tolerance, 1e-12) * 2
    ends: dict[tuple[str, int, int], list[tuple[int, int]]] = {}

    def key(layer: str, p: tuple[float, float]) -> tuple[str, int, int]:
        return layer, math.floor(p[0] / cell), math.floor(p[1] / cell)

    for i, c in enumerate(loose):
        for end in (0, -1):
            ends.setdefault(key(c.layer, c.points[end]), []).append((i, end))

    free = [True] * len(loose)

    def neighbour(layer: str, p: tuple[float, float]) -> tuple[int, int] | None:
        _, kx, ky = key(layer, p)
        best, best_distance = None, tolerance

        for dx, dy in itertools.product((-1, 0, 1), repeat=2):
            for i, end in ends.get((layer, kx + dx, ky + dy), ()):
                distance = math.dist(p, loose[i].points[end])

                if free[i] and distance <= best_distance:
                    best, best_distance = (i, end), distance

        return best

    still_open = []

    for i, c in enumerate(loose):
        if not free[i]:
            continue

        free[i] = False
        points, curved = list(c.points), c.curved

        for _ in range(2):  # extend at the end, then turn around and extend at the other end
            while len(points) < 4 or math.dist(points[0], points[-1]) > tolerance:
                found = neighbour(c.layer, points[-1])

                if found is None:
                    break

                j, end = found
                free[j] = False
                points += loose[j].points[1:] if end == 0 else loose[j].points[-2::-1]
                curved |= loose[j].curved

            points.reverse()

        joined = Curve(points, False, c.layer, c.name, c.is_sheet, c.copies, c.rotations, curved)

        if len(points) > 3 and math.dist(points[0], points[-1]) <= tolerance:
            joined.closed = True
            points.pop()
            closed.append(joined)
        else:
            still_open.append(joined)

    return closed, still_open


def _nest(
    rings: list[Curve], problems: list[DrawingProblem], notes: list[str]
) -> list[tuple[Curve, list[Curve]]]:
    """Outlines in drawing order with their holes. A ring inside a hole is a part of its own."""
    good: list[tuple[Curve, Polygon]] = []

    for c in rings:
        polygon = Polygon(c.points)

        if not polygon.is_valid:
            text = explain_validity(polygon)
            near = (
                [float(v) for v in text[text.index("[") + 1 : -1].split()]
                if "[" in text
                else list(c.points[0])
            )
            problems.append(
                DrawingProblem(
                    kind="crossing",
                    layer=c.layer,
                    near=near,
                    detail="This outline crosses or touches itself. Redraw it there.",
                )
            )
        elif polygon.area > 0:
            good.append((c, polygon))

    if not good:
        return []

    tree = STRtree([p for _, p in good])
    order = sorted(range(len(good)), key=lambda i: good[i][1].area)
    rank = {i: k for k, i in enumerate(order)}
    parents: list[list[int]] = [[] for _ in good]
    double, crossing = set(), 0
    # a nested part that touches the edge of a hole may stick out of it by the rounding of the
    # engine
    slack = 2e-6 * max(
        max(p.bounds[2] for _, p in good) - min(p.bounds[0] for _, p in good),
        max(p.bounds[3] for _, p in good) - min(p.bounds[1] for _, p in good),
    )

    for i, (c, polygon) in enumerate(good):
        for j in map(int, tree.query(polygon)):
            if j == i or rank[j] < rank[i]:
                continue

            other = good[j][1]

            if (
                math.isclose(polygon.area, other.area, rel_tol=1e-6)
                and polygon.symmetric_difference(other).area < 1e-6 * polygon.area
            ):
                double.add(i)
            elif other.buffer(slack).contains(polygon):
                parents[i].append(j)
            elif polygon.intersection(other).area > 1e-6 * polygon.area:
                crossing += 1
                p = polygon.intersection(other).representative_point()

                if crossing <= 50:
                    problems.append(
                        DrawingProblem(
                            kind="overlapping",
                            layer=c.layer,
                            near=[p.x, p.y],
                            detail="Two outlines overlap here. Move the parts apart in the drawing.",
                        )
                    )

    if double:
        notes.append(f"{len(double)} outlines are drawn twice in the same place. They count once.")

    parents = [[j for j in p if j not in double] for p in parents]
    out: dict[int, tuple[Curve, list[Curve]]] = {}

    for i, (c, _) in enumerate(good):
        if i not in double and len(parents[i]) % 2 == 0:
            out[i] = (c, [])

    for i, (c, _) in enumerate(good):
        if i not in double and len(parents[i]) % 2 == 1:
            nearest = min((j for j in parents[i] if j in out), key=lambda j: rank[j], default=None)

            if nearest is not None:
                out[nearest][1].append(c)

    return list(out.values())


def _marks(parts: list[Part], loose: list[Curve], tolerance: float) -> list[Curve]:
    """Give open curves inside a part to that part. Returns the others."""

    if not parts or not loose:
        return loose

    polygons = [Polygon(p.outline).buffer(tolerance) for p in parts]
    tree = STRtree(polygons)
    left = []

    for c in loose:
        line = LineString(c.points)
        inside = [int(i) for i in tree.query(line) if polygons[int(i)].contains(line)]

        if inside:
            parts[min(inside, key=lambda i: polygons[i].area)].marks.append(c.points)
        else:
            left.append(c)

    return left


def _report_open(loose: list[Curve], tolerance: float, problems: list[DrawingProblem]) -> None:
    for c in loose:
        gap = math.dist(c.points[0], c.points[-1])
        problems.append(
            DrawingProblem(
                kind="open",
                layer=c.layer,
                near=list(c.points[-1]),
                detail=f"Open outline, its ends are {gap:.6g} apart (join_tolerance is {tolerance:.3g}). Close it, or raise join_tolerance if the gap is only a drawing error.",
            )
        )


def scaled(ring: Ring, factor: float) -> Ring:
    return ring if factor == 1.0 else [(x * factor, y * factor) for x, y in ring]


def rings_of(parts: Iterable[Part]) -> Iterator[Ring]:
    for p in parts:
        yield p.outline
        yield from p.holes
        yield from p.marks
