"""Layouts: independent check with Shapely, use of the sheets, reasons for parts left out, and the layout file (.json)."""

import json
import math
from collections import Counter
from pathlib import Path
from typing import Any

from shapely import affinity
from shapely.geometry import LinearRing
from shapely.geometry import LineString
from shapely.geometry import MultiPoint
from shapely.geometry import Polygon
from shapely.strtree import STRtree

from .cutting import CutLines
from .job import MM_PER_UNIT
from .job import Job
from .job import JobError
from .job import Part
from .job import Placed
from .job import Sheet
from .job import move
from .labels import Labels
from .models import Check
from .models import NotPlaced
from .models import Problem
from .models import SheetUse

FORMAT = "opennest-layout"
MAX_PROBLEMS = 50


def polygon(part: Part, placed: Placed) -> Polygon:
    return Polygon(move(part.outline, placed), [move(h, placed) for h in part.holes])


def tolerance(job: Job) -> float:
    """Engines round to about a ten-thousandth of a millimetre, or a millionth of the sheet."""
    size = max((max(s.size) for s in job.sheets), default=0.0)

    return max(1e-3 / MM_PER_UNIT[job.units] if job.units else 0.0, 2e-6 * size)


def check(job: Job, placed: list[Placed], numbers: bool = True) -> Check:
    """Overlaps, spacing, sheet margin, sheet holes, rotation limits, grain and numbers of copies."""
    tol = tolerance(job)
    problems: list[Problem] = []
    by_sheet: dict[int, list[tuple[Placed, Polygon]]] = {}

    for p in placed:
        by_sheet.setdefault(p.sheet, []).append((p, polygon(job.parts[p.part], p)))

    for index, items in sorted(by_sheet.items()):
        sheet = job.sheets[index].polygon()

        for p, shape in items:
            outside = shape.difference(sheet).area

            if outside > tol * shape.length:
                problems.append(
                    Problem(
                        kind="outside",
                        sheet=index + 1,
                        parts=[p.part + 1],
                        detail=f"Part {p.part + 1} is not fully on the sheet, or lies on a sheet hole.",
                    )
                )
            elif job.sheet_margin > 0:
                distance = shape.distance(sheet.boundary)

                if distance < job.sheet_margin - tol:
                    problems.append(
                        Problem(
                            kind="margin",
                            sheet=index + 1,
                            parts=[p.part + 1],
                            detail=f"{distance:.4g} to the sheet edge, sheet_margin is {job.sheet_margin:.6g}.",
                        )
                    )

        shapes = [s for _, s in items]
        tree = STRtree(shapes)

        for i, shape in enumerate(shapes):
            near = (
                tree.query(shape, predicate="dwithin", distance=job.spacing)
                if job.spacing > 0
                else tree.query(shape, predicate="intersects")
            )

            for j in map(int, near):
                if j <= i:
                    continue

                pair = [items[i][0].part + 1, items[j][0].part + 1]
                area = shape.intersection(shapes[j]).area

                if area > tol * min(shape.length, shapes[j].length):
                    problems.append(
                        Problem(
                            kind="overlap",
                            sheet=index + 1,
                            parts=pair,
                            detail=f"Overlap of {area:.4g} square units.",
                        )
                    )
                elif job.spacing > 0:
                    distance = shape.distance(shapes[j])

                    if distance < job.spacing - tol:
                        problems.append(
                            Problem(
                                kind="spacing",
                                sheet=index + 1,
                                parts=pair,
                                detail=f"{distance:.4g} apart, spacing is {job.spacing:.6g}.",
                            )
                        )

    if numbers:
        for p in placed:
            limit = job.parts[p.part].rotations

            if limit > 0:
                step = 360.0 / limit
                angle = p.angle - job.parts[p.part].turn
                off = abs(angle - step * round(angle / step))

                if off > 1e-3:
                    problems.append(
                        Problem(
                            kind="rotation",
                            sheet=p.sheet + 1,
                            parts=[p.part + 1],
                            detail=f"Turned by {angle:.4f} degrees, allowed are steps of {step:.6g}.",
                        )
                    )

            grain = job.parts[p.part].grain

            if grain is not None:
                turn = 360.0 if job.parts[p.part].not_opposite else 180.0
                away = p.angle + grain - job.sheets[p.sheet].grain
                away -= turn * round(away / turn)

                if abs(away) > 1e-3:
                    problems.append(
                        Problem(
                            kind="grain",
                            sheet=p.sheet + 1,
                            parts=[p.part + 1],
                            detail=f"The grain is {away:.4f} degrees away from that of the sheet.",
                        )
                    )

        for part, count in Counter(p.part for p in placed).items():
            if count > job.parts[part].copies:
                problems.append(
                    Problem(
                        kind="copies",
                        parts=[part + 1],
                        detail=f"Placed {count} times, wanted {job.parts[part].copies}.",
                    )
                )

    return Check(
        ok=not problems,
        problems=problems[:MAX_PROBLEMS],
        problem_count=len(problems),
        tolerance=tol,
    )


def sheet_use(job: Job, placed: list[Placed], cut: CutLines | None = None) -> list[SheetUse]:
    """How full every sheet in use is, and what there is to cut: outlines and holes, or the cutting lines."""
    out = []

    for index in sorted({p.sheet for p in placed}):
        here = [p for p in placed if p.sheet == index]
        area = sum(job.parts[p.part].polygon().area for p in here)
        sheet = job.sheets[index]
        width, height = sheet.size

        if cut:
            lines = [LineString(line) for line in cut.lines.get(index, [])]
        else:
            lines = [
                LinearRing(r)
                for p in here
                for r in (job.parts[p.part].outline, *job.parts[p.part].holes)
            ]

        used = round(100 * area / sheet.polygon().area, 1)
        length = round(sum(line.length for line in lines), 4)
        out.append(
            SheetUse(
                sheet=index + 1,
                parts=len(here),
                width=width,
                height=height,
                used_percent=used,
                cut_length=length,
                starts=len(lines),
            )
        )

    return out


def score(job: Job, placed: list[Placed]) -> tuple[float, int, float]:
    """Higher is better: part area placed, then fewer sheets, then a smaller box of parts on the last sheet."""
    area = sum(job.parts[p.part].polygon().area for p in placed)

    return round(area, 6), -len({p.sheet for p in placed}), -last_sheet_percent(job, placed)


def last_sheet_percent(job: Job, placed: list[Placed]) -> float:
    if not placed:
        return 0.0

    shares = []

    for index in {p.sheet for p in placed}:
        points = [q for p in placed if p.sheet == index for q in move(job.parts[p.part].outline, p)]
        width, height = job.sheets[index].size
        box = (max(x for x, _ in points) - min(x for x, _ in points)) * (
            max(y for _, y in points) - min(y for _, y in points)
        )
        shares.append(100 * box / (width * height))

    return round(min(shares), 1)


def not_placed(job: Job, placed: list[Placed]) -> list[NotPlaced]:
    """Parts left out, and why: too large for every sheet, or no room left."""
    counts = Counter(p.part for p in placed)
    out = []

    for i, part in enumerate(job.parts):
        missing = part.copies - counts[i]

        if missing > 0:
            out.append(
                NotPlaced(part=i + 1, name=part.name, copies=missing, reason=_reason(job, part))
            )

    return out


def _reason(job: Job, part: Part) -> str:
    hull = MultiPoint(part.outline).convex_hull
    limit = part.rotations
    angles = (
        [part.turn + 360.0 * k / limit for k in range(limit)]
        if limit
        else [float(a) for a in range(180)]
    )

    if part.grain is not None:
        limit, angles = 2, [s.grain - part.grain for s in job.sheets]

    boxes = []

    for angle in angles:
        x0, y0, x1, y1 = affinity.rotate(hull, angle, origin=(0, 0)).bounds
        boxes.append((x1 - x0, y1 - y0))

    room = {
        (w - 2 * job.sheet_margin, h - 2 * job.sheet_margin)
        for w, h in (s.size for s in job.sheets)
    }
    slack = 1e-6

    if any(
        w <= rw + slack * abs(rw) and h <= rh + slack * abs(rh) for w, h in boxes for rw, rh in room
    ):
        if any(s.as_needed for s in job.sheets):
            return "The solver found no place in time. Give it more time, or try another solver."

        return f"No room left on the {len(job.sheets)} sheet(s). Leave out count for as many as needed, or lower the spacing or the sheet margin."

    w, h = min(boxes, key=lambda b: b[0] * b[1])
    largest = max(room, key=lambda r: r[0] * r[1])
    turned = "at its allowed angles" if limit else "at any angle"
    advice = (
        "Use a larger sheet or a smaller margin"
        + (", or allow more rotations" if limit and part.grain is None else "")
        + "."
    )

    return f"Too large {turned}: its box is {w:.6g} x {h:.6g}, the sheet has {largest[0]:.6g} x {largest[1]:.6g} inside the margin. {advice}"


# ---------------------------------------------------------------------------------------------------- layout file


def to_json(
    job: Job,
    placed: list[Placed],
    solver: str,
    cut: CutLines | None = None,
    labels: Labels | None = None,
) -> bytes:
    data = {
        "format": FORMAT,
        "version": 1,
        "about": "Numbers count from 1. Turn a part as drawn about (0, 0) by angle (degrees, counter-clockwise), then move it by (x, y). "
        "Positions count from the lower left corner of the sheet.",
        "solver": solver,
        "units": job.units,
        "spacing": job.spacing,
        "sheet_margin": job.sheet_margin,
        **({"kerf": job.kerf} if job.kerf else {}),
        "sheets": [
            {"outline": s.outline, "holes": s.holes, **({"grain": s.grain} if s.grain else {})}
            for s in job.sheets
        ],
        "parts": [
            {
                "name": p.name,
                "copies": p.copies,
                "rotations": p.rotations,
                "turn": p.turn,
                "outline": p.outline,
                "holes": p.holes,
                "marks": p.marks,
            }
            | ({"grain": p.grain, "not_opposite": p.not_opposite} if p.grain is not None else {})
            for p in job.parts
        ],
        "placements": [
            {
                "part": p.part + 1,
                "copy_number": p.copy + 1,
                "sheet": p.sheet + 1,
                "x": p.x,
                "y": p.y,
                "angle": p.angle,
            }
            for p in placed
        ],
    }

    if cut:  # in cutting order, positions as for the placements
        data["cut_lines"] = [
            {"sheet": s + 1, "points": line} for s, lines in cut.lines.items() for line in lines
        ]

    if labels:  # x, y = middle of the text, angle = its reading direction
        data["labels"] = [
            {
                "part": t.part + 1,
                "copy_number": t.copy + 1,
                "sheet": t.sheet + 1,
                "text": t.text,
                "x": t.x,
                "y": t.y,
                "angle": t.angle,
                "height": t.height,
            }
            for t in labels.placed
        ]

    return json.dumps(data, separators=(",", ":")).encode()


def from_json(path: Path) -> tuple[Job, list[Placed]] | None:
    """A layout written by `to_json`, or None if the file is something else."""

    try:
        data: Any = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError, RecursionError) as error:
        raise JobError(f"{path.name} is not a readable JSON file ({error}).") from error

    if not isinstance(data, dict) or data.get("format") != FORMAT:
        return None

    def ring(points: Any) -> list[tuple[float, float]]:
        out = [(float(p[0]), float(p[1])) for p in points]

        if len(out) < 2 or not all(math.isfinite(v) for p in out for v in p):
            raise ValueError("bad outline")

        return out

    try:
        job = Job(
            [
                Part(
                    ring(p["outline"]),
                    [ring(h) for h in p["holes"]],
                    [ring(m) for m in p["marks"]],
                    int(p["copies"]),
                    int(p["rotations"]),
                    str(p["name"]),
                    turn=float(p.get("turn", 0)),
                    grain=float(p["grain"]) if p.get("grain") is not None else None,
                    not_opposite=bool(p.get("not_opposite", False)),
                )
                for p in data["parts"]
            ],
            [
                Sheet(
                    ring(s["outline"]),
                    [ring(h) for h in s["holes"]],
                    grain=float(s.get("grain", 0)),
                )
                for s in data["sheets"]
            ],
            float(data["spacing"]),
            float(data["sheet_margin"]),
            data["units"] if data["units"] in MM_PER_UNIT else "",
            kerf=float(data.get("kerf", 0)),
        )
        placed = [
            Placed(
                int(p["part"]) - 1,
                int(p["copy_number"]) - 1,
                int(p["sheet"]) - 1,
                float(p["x"]),
                float(p["y"]),
                float(p["angle"]),
            )
            for p in data["placements"]
        ]

        if any(
            not (0 <= p.part < len(job.parts) and 0 <= p.sheet < len(job.sheets)) for p in placed
        ):
            raise ValueError("a placement names a part or sheet that does not exist")
    except (KeyError, TypeError, ValueError, IndexError) as error:
        raise JobError(f"{path.name} is a damaged layout file ({error}).") from error

    return job, placed
