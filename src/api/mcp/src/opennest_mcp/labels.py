"""Names or numbers on nested parts, as single lines for engraving. compas_nest finds the places."""

from dataclasses import dataclass
from dataclasses import field

from .job import Job
from .job import Placed
from .job import Ring

LAYER = "LABELS"


@dataclass
class Label:
    """Lengths in the unit of the job, positions from the lower left corner of the sheet, numbers from 0."""

    part: int
    copy: int
    sheet: int
    text: str
    x: float  # middle of the text
    y: float
    angle: float  # reading direction, degrees counter-clockwise
    height: float
    strokes: list[Ring]


@dataclass
class Labels:
    placed: list[Label] = field(default_factory=list)  # for a machine: DXF, SVG and JSON
    shown: list[Label] = field(
        default_factory=list
    )  # larger, to be read on a screen: picture and session file
    no_room: list[str] = field(default_factory=list)  # their texts
    unknown: str = ""  # characters the engraving font does not have


def texts(job: Job, placed: list[Placed], kind: str) -> list[str]:
    """What to write on every placed copy. Numbers are those of the placements: part, or part.copy where there are several."""

    if kind == "names":
        return [job.parts[p.part].name for p in placed]

    return [
        f"{p.part + 1}.{p.copy + 1}" if job.parts[p.part].copies > 1 else str(p.part + 1)
        for p in placed
    ]
