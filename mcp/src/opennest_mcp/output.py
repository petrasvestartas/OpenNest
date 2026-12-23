"""Pictures (PNG) and drawings (SVG, DXF, session .pb, layout .json) of a layout, and safe writing of files."""

import io
import math
import os
import tempfile
from collections.abc import Sequence
from pathlib import Path
from xml.sax.saxutils import quoteattr

from PIL import Image
from PIL import ImageDraw
from PIL import ImageFont

from . import layout
from .cutting import LAYER
from .cutting import CutLines
from .drawing import Arranged
from .job import MM_PER_UNIT
from .job import Job
from .job import JobError
from .job import Placed
from .job import Ring
from .job import move
from .labels import LAYER as LABELS
from .labels import Labels

WRITABLE = (".svg", ".dxf", ".pb", ".json", ".png")
PART, SHEET, LINE, LIGHT = "#010101", "#F4F4F4", "#333333", "#FFFFFF"  # parts are black shapes with a light edge
SVG_TITLE = "<title>OpenNest layout</title>"
SHARED = "#D81B60"  # edges of two parts that are cut once
MAX_PICTURED = 12

# ---------------------------------------------------------------------------------------------------- picture


class _Canvas:
    """Draws at three times the size and scales down, for smooth edges."""

    OVER = 3

    def __init__(self, box: tuple[float, float, float, float], width: int, height: int, top: int = 0) -> None:
        x0, y0, x1, y1 = box
        w, h = max(x1 - x0, 1e-12), max(y1 - y0, 1e-12)
        pad = 14
        self.scale = min((width - 2 * pad) / w, (height - 2 * pad - top) / h)
        self.x0, self.y1, self.pad, self.top = x0, y1, pad, top
        self.size = (max(260, round(w * self.scale) + 2 * pad), max(60, round(h * self.scale) + 2 * pad + top))
        self.image = Image.new("RGB", (self.size[0] * self.OVER, self.size[1] * self.OVER), "white")
        self.draw = ImageDraw.Draw(self.image)

    def at(self, p: tuple[float, float]) -> tuple[float, float]:
        return ((p[0] - self.x0) * self.scale + self.pad) * self.OVER, ((self.y1 - p[1]) * self.scale + self.pad + self.top) * self.OVER

    def ring(self, ring: Ring, fill: str | None, line: str = LINE, width: float = 1.0) -> None:
        points = [self.at(p) for p in ring]
        if fill:
            self.draw.polygon(points, fill=fill)
        self.draw.line([*points, points[0], points[1]], fill=line, width=max(1, round(width * self.OVER)), joint="curve")

    def curve(self, curve: Ring, line: str, width: float = 1.0) -> None:
        self.draw.line([self.at(p) for p in curve], fill=line, width=max(1, round(width * self.OVER)))

    def text(self, p: tuple[float, float], text: str, size: float, fill: str = "#111111", anchor: str = "mm") -> None:
        self.draw.text(self.at(p), text, fill=fill, font=ImageFont.load_default(size * self.OVER), anchor=anchor)

    def png(self) -> bytes:
        out = io.BytesIO()
        small = self.image.resize(self.size, Image.Resampling.LANCZOS)
        small.quantize(128, dither=Image.Dither.NONE).save(out, "PNG", optimize=True)
        return out.getvalue()


def _box_area(ring: Ring) -> float:
    return (max(x for x, _ in ring) - min(x for x, _ in ring)) * (max(y for _, y in ring) - min(y for _, y in ring))


def _label_spot(outline: Ring, holes: list[Ring]) -> tuple[tuple[float, float], float]:
    """A place for a number inside a part, and the room around it."""
    from shapely.geometry import Polygon

    shape = Polygon(outline, holes)
    point = shape.centroid
    if not shape.contains(point) or shape.boundary.distance(point) < 0.15 * math.sqrt(shape.area):
        point = shape.representative_point()
    return (point.x, point.y), shape.boundary.distance(point)


def short_names(job: Job) -> list[str]:
    """What the picture writes on the parts: their names if those are short, as "7" or "A3", else their numbers."""
    names = [p.name for p in job.parts]
    if all(0 < len(n) <= 4 for n in names) and len(set(names)) == len(names):
        return names
    return [str(i) for i in range(1, len(names) + 1)]


def picture(job: Job, placed: list[Placed], width: int = 1100, height: int = 850, cut: CutLines | None = None, labels: Labels | None = None) -> bytes:
    """All sheets in use, parts numbered by kind or with their short names, or with their labels. With cutting lines, the shared ones are pink."""
    use = layout.sheet_use(job, placed)
    label = short_names(job)
    shown = use[:MAX_PICTURED]
    if not shown:
        canvas = _Canvas((0, 0, 1, 0.2), 500, 120)
        canvas.text((0.5, 0.1), "No part was placed", 16)
        return canvas.png()
    cell_w, cell_h = max(u.width for u in shown), max(u.height for u in shown)
    gap = 0.06 * max(cell_w, cell_h)
    columns = min(range(1, len(shown) + 1), key=lambda n: _waste(n, len(shown), cell_w + gap, cell_h + gap, width / height))
    rows = math.ceil(len(shown) / columns)
    full_w, full_h = columns * cell_w + (columns - 1) * gap, rows * (cell_h + gap)
    canvas = _Canvas((0, -full_h, full_w, 0), width, height)
    text = max(10.0, min(18.0, gap * canvas.scale * 0.6))
    for k, u in enumerate(shown):
        dx, dy = (k % columns) * (cell_w + gap), -(k // columns + 1) * (cell_h + gap)
        sheet = job.sheets[u.sheet - 1]
        canvas.ring([(x + dx, y + dy) for x, y in sheet.outline], SHEET, LINE, 1.0)
        for hole in sheet.holes:
            canvas.ring([(x + dx, y + dy) for x, y in hole], LIGHT, LINE, 1.0)
        here = [p for p in placed if p.sheet == u.sheet - 1]
        for p in sorted(here, key=lambda p: -_box_area(job.parts[p.part].outline)):  # parts in holes come last
            part = job.parts[p.part]
            canvas.ring(move(part.outline, p, dx, dy), PART, LIGHT, 0.8)
            for hole in part.holes:
                canvas.ring(move(hole, p, dx, dy), SHEET, SHEET, 0.8)
        for ring in [sheet.outline, *sheet.holes]:  # again, parts on the edge have covered it
            canvas.ring([(x + dx, y + dy) for x, y in ring], None)
        for line in cut.shared.get(u.sheet - 1, []) if cut else []:
            canvas.curve([(x + dx, y + dy) for x, y in line], SHARED, 2.4)
        for p in here:
            part = job.parts[p.part]
            for mark in part.marks:
                canvas.curve(move(mark, p, dx, dy), LIGHT, 1.3)
            if labels:
                continue
            spot, room = _label_spot(part.outline, part.holes)
            if room * canvas.scale > 7:
                canvas.text(move([spot], p, dx, dy)[0], label[p.part], min(canvas.size[0] / 45, room * canvas.scale * (0.9 if len(label[p.part]) < 3 else 0.7)), LIGHT)
        for written in labels.shown if labels else []:
            for stroke in written.strokes if written.sheet == u.sheet - 1 else []:
                canvas.curve([(x + dx, y + dy) for x, y in stroke], LIGHT, 1.3)
        title = f"Sheet {u.sheet}: {u.parts} parts, {u.used_percent:g} % used"
        if k == len(shown) - 1 and len(use) > len(shown):
            title += f"  (+ {len(use) - len(shown)} more sheets)"
        canvas.text((dx, dy + u.height + 0.25 * gap), title, text, anchor="ls")
    return canvas.png()


def _waste(columns: int, count: int, w: float, h: float, ratio: float) -> float:
    rows = math.ceil(count / columns)
    return max(columns * w, rows * h * ratio)


def picture_of_drawing(arranged: Arranged, width: int = 1100, height: int = 850) -> bytes:
    """Parts as drawn with their numbers, sheets, and red marks where something is broken."""
    sheets = [[(x + cx, y + cy) for x, y in s.outline] for s, (cx, cy) in zip(arranged.sheets, arranged.sheet_corners, strict=True)]
    points = [q for r in [*sheets, *(p.outline for p in arranged.parts)] for q in r] + [(p.near[0], p.near[1]) for p in arranged.problems]
    if not points:
        points = [(0.0, 0.0), (1.0, 0.2)]
    box = min(x for x, _ in points), min(y for _, y in points), max(x for x, _ in points), max(y for _, y in points)
    canvas = _Canvas(box, width, height)
    for ring in sheets:
        canvas.ring(ring, SHEET, LINE, 1.0)
    boxes = [(min(x for x, _ in r), min(y for _, y in r), max(x for x, _ in r), max(y for _, y in r)) for r in sheets]
    for part in sorted(arranged.parts, key=lambda p: -_box_area(p.outline)):  # parts in holes come last
        x, y = part.outline[0]
        on_sheet = any(b[0] <= x <= b[2] and b[1] <= y <= b[3] for b in boxes)
        canvas.ring(part.outline, PART, LIGHT, 0.8)
        for hole in part.holes:
            canvas.ring(hole, *[SHEET if on_sheet else LIGHT] * 2, 0.8)
        for mark in part.marks:
            canvas.curve(mark, LIGHT, 1.3)
    for i, part in enumerate(arranged.parts):
        spot, room = _label_spot(part.outline, part.holes)
        if room * canvas.scale > 6:
            canvas.text(spot, str(i + 1), min(canvas.size[0] / 45, room * canvas.scale * 0.9), LIGHT)
    for problem in arranged.problems[: layout.MAX_PROBLEMS]:
        x, y = canvas.at((problem.near[0], problem.near[1]))
        r = 9 * canvas.OVER
        canvas.draw.ellipse((x - r, y - r, x + r, y + r), outline="#D00000", width=2 * canvas.OVER)
    return canvas.png()


# ---------------------------------------------------------------------------------------------------- drawings


def offsets(job: Job, placed: list[Placed]) -> dict[int, tuple[float, float]]:
    """Sheets in use side by side along x."""
    used = sorted({p.sheet for p in placed})
    gap = 0.1 * max((job.sheets[s].size[0] for s in used), default=0.0)
    out, x = {}, 0.0
    for s in used:
        out[s] = (x, 0.0)
        x += job.sheets[s].size[0] + gap
    return out


def _curves(job: Job, placed: list[Placed], cut: CutLines | None = None, labels: Labels | None = None) -> list[tuple[str, Ring, bool]]:
    """(layer, points, closed). Holes before outlines, so that a machine that keeps the order cuts them first.

    With cutting lines, those take the place of all holes and outlines: nothing is in the drawing twice."""
    where = offsets(job, placed)
    out: list[tuple[str, Ring, bool]] = []
    for s, (dx, dy) in where.items():
        for ring in [job.sheets[s].outline, *job.sheets[s].holes]:
            out.append(("SHEET", [(x + dx, y + dy) for x, y in ring], True))
    for text in labels.placed if labels else []:
        dx, dy = where[text.sheet]
        out += [(LABELS, [(x + dx, y + dy) for x, y in stroke], False) for stroke in text.strokes]
    for p in placed:
        part = job.parts[p.part]
        dx, dy = where[p.sheet]
        out += [("MARKS", move(m, p, dx, dy), False) for m in part.marks]
        if cut:
            continue
        out += [("HOLES", move(h, p, dx, dy), True) for h in part.holes]
        out.append(("CUT", move(part.outline, p, dx, dy), True))
    for s, lines in cut.lines.items() if cut else []:
        dx, dy = where[s]
        for line in lines:
            closed = len(line) > 3 and line[0] == line[-1]
            out.append((LAYER, [(x + dx, y + dy) for x, y in (line[:-1] if closed else line)], closed))
    return out


def to_svg(job: Job, placed: list[Placed], cut: CutLines | None = None, labels: Labels | None = None) -> bytes:
    curves = _curves(job, placed, cut, labels)
    xs, ys = [x for _, r, _ in curves for x, _ in r] or [0.0, 1.0], [y for _, r, _ in curves for _, y in r] or [0.0, 1.0]
    x0, y0, w, h = min(xs), min(ys), max(xs) - min(xs), max(ys) - min(ys)
    mm = MM_PER_UNIT.get(job.units)
    size = f'width="{w * mm:.6f}mm" height="{h * mm:.6f}mm" ' if mm else ""
    lines = [
        '<?xml version="1.0" encoding="UTF-8"?>',
        f'<svg xmlns="http://www.w3.org/2000/svg" xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape" {size}viewBox="0 0 {w:.9g} {h:.9g}">',
        SVG_TITLE,
    ]
    for layer, color in (("SHEET", "#888888"), ("MARKS", "#0000FF"), (LABELS, "#00A000"), ("HOLES", "#FF0000"), ("CUT", "#000000"), (LAYER, "#000000")):
        here = [(r, closed) for name, r, closed in curves if name == layer]
        if not here:
            continue
        lines.append(f'<g id={quoteattr(layer)} inkscape:groupmode="layer" inkscape:label={quoteattr(layer)} fill="none" stroke="{color}" stroke-width="{max(w, h) / 2000:.6g}">')
        for ring, closed in here:
            data = " ".join(f"{x - x0:.9g},{y0 + h - y:.9g}" for x, y in ring)
            lines.append(f'<path d="M {data}{" Z" if closed else ""}"/>')
        lines.append("</g>")
    lines.append("</svg>\n")
    return "\n".join(lines).encode()


def to_dxf(job: Job, placed: list[Placed], cut: CutLines | None = None, labels: Labels | None = None) -> bytes:
    from .drawing import _ezdxf

    ezdxf = _ezdxf()
    doc = ezdxf.new("R2010")
    doc.units = {"in": 1, "ft": 2, "mm": 4, "cm": 5, "m": 6}.get(job.units, 0)
    for layer, color in (("SHEET", 8), ("MARKS", 5), (LABELS, 3), ("HOLES", 1), ("CUT", 7), (LAYER, 7)):
        if (layer == LAYER) != (cut is not None) and layer in (LAYER, "CUT", "HOLES"):
            continue
        if layer == LABELS and not labels:
            continue
        doc.layers.add(layer, color=color)
    space = doc.modelspace()
    for layer, ring, closed in _curves(job, placed, cut, labels):
        space.add_lwpolyline(ring, close=closed, dxfattribs={"layer": layer})
    out = io.StringIO()
    doc.write(out)
    return out.getvalue().encode("utf-8", "surrogateescape")


def render(kind: str, job: Job, placed: list[Placed], solver: str, cut: CutLines | None = None, labels: Labels | None = None) -> bytes:
    if kind == ".svg":
        return to_svg(job, placed, cut, labels)
    if kind == ".dxf":
        return to_dxf(job, placed, cut, labels)
    if kind == ".png":
        return picture(job, placed, 1800, 1400, cut, labels)
    if kind == ".json":
        return layout.to_json(job, placed, solver, cut, labels)
    from .session_file import layout_bytes

    return layout_bytes(job, placed, offsets(job, placed), "opennest layout", cut, labels)


# ---------------------------------------------------------------------------------------------------- files


def absolute(path: str, what: str) -> Path:
    p = Path(path).expanduser()
    if not p.is_absolute():
        raise JobError(f"{what} {path!r} is not an absolute path. Give the full path, for example {Path.home() / path}.")
    return p


def check_outputs(paths: Sequence[str], overwrite: bool, inputs: Sequence[Path] = ()) -> list[Path]:
    """Look at the output paths before any work is done."""
    out = []
    for text in paths:
        path = absolute(text, "Output file")
        if path.suffix.lower() not in WRITABLE:
            raise JobError(f"Cannot write {path.name}: the name must end in {', '.join(WRITABLE)}.")
        if not path.parent.is_dir():
            raise JobError(f"The folder {path.parent} does not exist. Create it first, or choose another one.")
        if any(source.exists() and path.exists() and path.samefile(source) for source in inputs):
            raise JobError(f"{path} is the input file. Write the result to another file.")
        if path.is_dir() or path.is_symlink():
            raise JobError(f"{path} is a folder or a link. Choose another name.")
        if path.exists() and not overwrite:
            raise JobError(f"{path} exists. Choose another name, or set overwrite to true if the user agrees to replace it.")
        if path in out:
            raise JobError(f"{path} is listed twice.")
        out.append(path)
    return out + _drawings_beside(out, overwrite, inputs)


def _drawings_beside(paths: Sequence[Path], overwrite: bool, inputs: Sequence[Path]) -> list[Path]:
    """An .svg for every session file, which not everybody can open. None if the call asks for an .svg itself.

    Nobody named this file, so it never replaces another one, except an earlier layout of ours when overwrite is set."""
    if any(p.suffix.lower() == ".svg" for p in paths):
        return []

    def free(path: Path) -> bool:
        if path.is_symlink() or path.is_dir():
            return False
        if not path.exists():
            return True
        return overwrite and not any(s.exists() and path.samefile(s) for s in inputs) and SVG_TITLE.encode() in path.read_bytes()[:1000]

    out: list[Path] = []
    for path in paths:
        if path.suffix.lower() == ".pb":
            names = [path.stem, f"{path.stem}_nest", *(f"{path.stem}_nest_{i}" for i in range(2, 100))]
            beside = next((p for p in (path.with_name(f"{n}.svg") for n in names) if free(p) and p not in out), None)
            out += [beside] if beside else []
    return out


def write(path: Path, data: bytes, overwrite: bool) -> None:
    """Write a file in one step. Without `overwrite`, an existing file is never touched, even if it has just appeared."""
    try:
        if not overwrite:
            with open(path, "xb") as f:
                f.write(data)
            return
        handle, temporary = tempfile.mkstemp(dir=path.parent, prefix=".opennest-")
        try:
            with os.fdopen(handle, "wb") as f:
                f.write(data)
            os.chmod(temporary, path.stat().st_mode & 0o777 if path.exists() else 0o644)
            os.replace(temporary, path)
        except BaseException:
            os.unlink(temporary)
            raise
    except FileExistsError as error:
        raise JobError(f"{path} exists. Choose another name, or set overwrite to true if the user agrees to replace it.") from error
    except OSError as error:
        raise JobError(f"Cannot write {path}: {error.strerror or error}.") from error
