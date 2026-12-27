"""The nesting job every tool works with: parts, sheets, limits, and how tool arguments become a job."""

import math
from collections.abc import Sequence
from dataclasses import dataclass
from dataclasses import field

from shapely.geometry import Polygon
from shapely.validation import explain_validity

from .models import PartIn
from .models import SheetIn

Point = tuple[float, float]
Ring = list[Point]  # not closed: the first point is not repeated

MAX_FILE_MB = 20
MAX_PART_KINDS = 1000
MAX_COPIES = 3000
MAX_SHEETS = 200
MAX_POINTS = 200_000
MAX_SECONDS = 600
MAX_THREADS = 16

MM_PER_UNIT = {"mm": 1.0, "cm": 10.0, "m": 1000.0, "in": 25.4, "ft": 304.8}


class JobError(ValueError):
    """Something the caller can fix. The message says what to change."""


@dataclass
class Part:
    outline: Ring
    holes: list[Ring] = field(default_factory=list)
    marks: list[Ring] = field(
        default_factory=list
    )  # open curves that move with the part, such as engraving
    copies: int = 1
    rotations: int = 0  # 0 = free, N = only steps of 360 / N degrees
    name: str = ""
    layer: str = ""
    turn: float = 0.0  # degrees; the rotation limit counts from this position
    grain: float | None = (
        None  # degrees in the drawing, before turn; then `rotations` is only the part's own number
    )
    not_opposite: bool = False

    def polygon(self) -> Polygon:
        return Polygon(self.outline, self.holes)


@dataclass
class Sheet:
    """A sheet with the lower left corner of its bounding box at (0, 0)."""

    # nothing is left inside the margin: the engines do not get it, and it keeps its number
    outline: Ring
    holes: list[Ring] = field(default_factory=list)
    as_needed: bool = False  # no number was given: as many as the parts need
    grain: float = 0.0  # degrees in the drawing; matters only for parts with a grain
    added: bool = False  # a copy of such a sheet, see Job.add_sheets
    too_small: bool = False

    @property
    def size(self) -> tuple[float, float]:
        return max(p[0] for p in self.outline), max(p[1] for p in self.outline)

    def polygon(self) -> Polygon:
        return Polygon(self.outline, self.holes)


@dataclass
class Job:
    parts: list[Part]
    sheets: list[Sheet]
    spacing: float = 0.0
    sheet_margin: float = 0.0
    units: str = ""
    curve_tolerance: float = (
        0.0  # how far flattened curves may be from the real ones, 0 = no curves
    )
    notes: list[str] = field(default_factory=list)
    kerf: float = 0.0  # full width of the cut; spacing and sheet_margin already leave room for it

    @property
    def copies(self) -> int:
        return sum(p.copies for p in self.parts)

    def add_sheets(self, count: int) -> None:
        """Copies of the sheets without a number, in turn, until there are so many. They stand after the given ones, as in compas_nest."""
        again = [s for s in self.sheets if s.as_needed]
        given = sum(not s.added for s in self.sheets)

        while again and len(self.sheets) < count:
            s = again[(len(self.sheets) - given) % len(again)]
            self.sheets.append(Sheet(s.outline, s.holes, added=True, grain=s.grain))


@dataclass
class Placed:
    """One copy on a sheet: turn the part as drawn about (0, 0), then move it. Numbers count from 0."""

    part: int
    copy: int
    sheet: int
    x: float
    y: float
    angle: float  # degrees, counter-clockwise


def move(ring: Ring, placed: Placed, dx: float = 0.0, dy: float = 0.0) -> Ring:
    a = math.radians(placed.angle)
    c, s = math.cos(a), math.sin(a)
    x, y = placed.x + dx, placed.y + dy

    return [(c * px - s * py + x, s * px + c * py + y) for px, py in ring]


def turned(ring: Ring, angle: float) -> Ring:
    return move(ring, Placed(0, 0, 0, 0.0, 0.0, angle)) if angle else ring


def rectangle(width: float, height: float) -> Ring:
    return [(0.0, 0.0), (width, 0.0), (width, height), (0.0, height)]


def circle(diameter: float) -> Ring:
    """A polygon around the circle, so that the real circle never comes closer than the spacing."""
    n = 72
    r = diameter / 2 / math.cos(math.pi / n)

    return [
        (r * math.cos(2 * math.pi * i / n), r * math.sin(2 * math.pi * i / n)) for i in range(n)
    ]


def clean_ring(points: Sequence[Sequence[float]], what: str) -> Ring:
    ring: Ring = []

    for p in points:
        q = (float(p[0]), float(p[1]))

        if not ring or q != ring[-1]:
            ring.append(q)

    if len(ring) > 1 and ring[0] == ring[-1]:
        ring.pop()

    if len(ring) < 3:
        raise JobError(f"{what} needs at least 3 different points.")

    polygon = Polygon(ring)

    if not polygon.is_valid:
        raise JobError(
            f"{what} is not a simple closed outline ({explain_validity(polygon)}). Give the points in order around the shape, without crossings."
        )

    if polygon.area <= 0:
        raise JobError(f"{what} has no area.")

    return ring


def _check_holes(outline: Ring, holes: list[Ring], what: str) -> None:
    polygon = Polygon(outline, holes)

    if not polygon.is_valid:
        raise JobError(
            f"The holes of {what} do not lie inside its outline, or touch each other ({explain_validity(polygon)})."
        )


def parts_from_input(parts: Sequence[PartIn], rotations: int = 0) -> list[Part]:
    """Parts as given in a tool call. `rotations` is the limit of parts without their own."""
    out: list[Part] = []

    for i, p in enumerate(parts, 1):
        what = f"Part {i}" + (f" ({p.name})" if p.name else "")
        shapes = [
            p.outline is not None,
            p.width is not None or p.height is not None,
            p.diameter is not None,
        ]

        if sum(shapes) != 1:
            raise JobError(f"{what} needs one shape: outline, or width and height, or diameter.")

        if p.outline is not None:
            outline = clean_ring(p.outline, what)
        elif p.diameter is not None:
            outline = circle(p.diameter)
        elif p.width is not None and p.height is not None:
            outline = rectangle(p.width, p.height)
        else:
            raise JobError(f"{what} needs both width and height.")

        holes = [clean_ring(h, f"Hole {k} of part {i}") for k, h in enumerate(p.holes, 1)]
        _check_holes(outline, holes, f"part {i}")
        limit = 0 if p.grain is not None else rotations  # a grain goes before the limit of the job
        name = p.name or f"part {i}"
        out.append(
            Part(
                outline,
                holes,
                [],
                p.copies,
                limit if p.rotations is None else p.rotations,
                name,
                turn=p.turn,
                grain=p.grain,
                not_opposite=p.not_opposite,
            )
        )

    return out


def sheets_from_input(sheets: Sequence[SheetIn]) -> list[Sheet]:
    out: list[Sheet] = []

    for i, s in enumerate(sheets, 1):
        if s.outline is not None and s.width is None and s.height is None:
            outline = clean_ring(s.outline, f"Sheet {i}")
        elif s.outline is None and s.width is not None and s.height is not None:
            outline = rectangle(s.width, s.height)
        else:
            raise JobError(f"Sheet {i} needs either an outline, or width and height.")

        count = s.count or 1

        if len(out) + count > MAX_SHEETS:
            raise JobError(f"Too many sheets: the limit is {MAX_SHEETS}. Lower count.")

        sheet = sheet_at_origin(
            outline, [clean_ring(h, f"Hole {k} of sheet {i}") for k, h in enumerate(s.holes, 1)]
        )
        _check_holes(sheet.outline, sheet.holes, f"sheet {i}")
        sheet.as_needed = not s.count
        sheet.grain = s.grain
        out += [sheet] * count

    return out


def sheet_at_origin(outline: Ring, holes: list[Ring]) -> Sheet:
    x, y = min(p[0] for p in outline), min(p[1] for p in outline)
    return Sheet(
        *(
            [(px - x, py - y) for px, py in outline],
            [[(px - x, py - y) for px, py in h] for h in holes],
        )
    )


def check_size(job: Job) -> None:
    """Hard limits on the size of a job."""

    if not job.parts:
        raise JobError("There are no parts. Give parts, or a file that has closed outlines.")

    if len(job.parts) > MAX_PART_KINDS:
        raise JobError(
            f"{len(job.parts)} different parts, the limit is {MAX_PART_KINDS}. Split the job, or draw equal parts once and use copies."
        )

    if job.copies > MAX_COPIES:
        raise JobError(f"{job.copies} parts in total, the limit is {MAX_COPIES}. Split the job.")

    points = sum(len(r) for p in job.parts for r in [p.outline, *p.holes, *p.marks])

    if points > MAX_POINTS:
        raise JobError(
            f"The outlines have {points} points, the limit is {MAX_POINTS}. Raise file_options.curve_tolerance or simplify the drawing."
        )
