"""Cutting lines of a layout with parts that touch: shared edges once. The lines come from the engine, the check does not."""

from dataclasses import dataclass
from dataclasses import field

from shapely.geometry import LineString
from shapely.geometry import MultiLineString
from shapely.geometry import Polygon
from shapely.ops import unary_union

from .job import Job
from .job import JobError
from .job import Placed
from .job import Ring
from .job import move

LAYER = "CUT_LINES"


@dataclass
class CutLines:
    """All lengths in the unit of the job, positions from the lower left corner of the sheet."""

    lines: dict[int, list[Ring]] = field(
        default_factory=dict
    )  # by sheet, in cutting order; closed = first point again at the end
    shared: dict[int, list[Ring]] = field(
        default_factory=dict
    )  # pieces that two parts have in common, for display
    length_before: float = 0.0
    length_after: float = 0.0
    starts_before: int = 0
    tolerance: float = 0.0

    @property
    def starts_after(self) -> int:
        return sum(map(len, self.lines.values()))

    @property
    def saved_percent(self) -> float:
        return 100 * (1 - self.length_after / self.length_before) if self.length_before else 0.0


def refuse(job: Job, tolerance: float | None) -> None:
    """Say before the nesting why shared edges cannot be cut once."""

    if job.spacing > job.kerf * (1 + 1e-9):
        raise JobError(
            f"cut_shared_once needs parts that touch, but the spacing is {job.spacing:g}. Set spacing to 0, or to the kerf and give kerf. Or leave cut_shared_once off: "
            "with a distance between the parts there are no shared edges, and the machine can compensate the cut width."
        )

    if tolerance is not None:
        sides = [
            max(p[k] for p in part.outline) - min(p[k] for p in part.outline)
            for part in job.parts
            for k in (0, 1)
        ]
        limit = 0.02 * min(sides)

        if tolerance > limit:
            raise JobError(
                f"cut_tolerance {tolerance:g} is too much for the smallest part, lines may move that far. Use at most {limit:.3g}, or leave it out."
            )


def rings(job: Job, placed: list[Placed]) -> dict[int, list[Ring]]:
    """Outlines and holes of the placed parts, by sheet."""
    out: dict[int, list[Ring]] = {}

    for p in placed:
        part = job.parts[p.part]
        out.setdefault(p.sheet, []).extend(move(r, p) for r in [part.outline, *part.holes])

    return dict(sorted(out.items()))


def missing(outlines: dict[int, list[Ring]], cut: CutLines, tolerance: float) -> float:
    """Length of outlines that no cutting line follows, plus length of cutting lines that follow no outline."""
    reach = max(tolerance, cut.tolerance) * 1.5
    total = 0.0

    for sheet, here in outlines.items():
        wanted = MultiLineString([LineString([*r, r[0]]) for r in here])
        lines = MultiLineString([LineString(r) for r in cut.lines.get(sheet, [])])

        for a, b in ((wanted, lines), (lines, wanted)):
            near = unary_union([g.buffer(reach, quad_segs=2) for g in b.geoms])
            total += a.difference(near).length

    return total


def missing_path(job: Job, placed: list[Placed], cut: CutLines, tolerance: float) -> float:
    """The same for a job with a kerf, plus length on which the tool damages a part. The path is half the kerf away from the parts. Its corners may be sharp where the one here is round."""
    half, slack = 0.5 * job.kerf, max(tolerance, cut.tolerance) * 1.5
    total = 0.0

    for sheet in {p.sheet for p in placed}:
        shapes = [
            Polygon(
                move(job.parts[p.part].outline, p), [move(h, p) for h in job.parts[p.part].holes]
            )
            for p in placed
            if p.sheet == sheet
        ]
        wanted = unary_union([s.buffer(half).boundary for s in shapes])
        lines = MultiLineString([LineString(r) for r in cut.lines.get(sheet, [])])
        total += wanted.difference(
            unary_union([g.buffer(slack + half, quad_segs=2) for g in lines.geoms])
        ).length
        total += lines.difference(wanted.buffer(slack + 2 * half, quad_segs=2)).length
        total += lines.intersection(
            unary_union([s.buffer(max(half - slack, 0.0)) for s in shapes])
        ).length

    return total
