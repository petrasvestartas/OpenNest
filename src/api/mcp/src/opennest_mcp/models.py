"""Inputs and results of the tools. The descriptions are what a model reads, so they carry units and defaults."""

from typing import Annotated
from typing import Literal

from pydantic import BaseModel
from pydantic import ConfigDict
from pydantic import Field

Units = Literal["mm", "cm", "m", "in", "ft"]
LabelKind = Literal["none", "names", "numbers"]
Solver = Literal["auto", "nfp", "collision", "constructive"]
Number = Annotated[float, Field(allow_inf_nan=False)]
Length = Annotated[float, Field(ge=0, allow_inf_nan=False)]
Size = Annotated[float, Field(gt=0, allow_inf_nan=False)]
Outline = Annotated[
    list[Annotated[list[Number], Field(min_length=2, max_length=3)]],
    Field(min_length=3, max_length=20_000),
]


class Input(BaseModel):
    model_config = ConfigDict(extra="forbid")


class PartIn(Input):
    """One kind of part. Give exactly one shape: outline, or width and height, or diameter."""

    outline: Outline | None = Field(
        None,
        description="Points [x, y] in order around the part. The last point need not repeat the first.",
    )
    width: Size | None = Field(None, description="Rectangle: width.")
    height: Size | None = Field(None, description="Rectangle: height.")
    diameter: Size | None = Field(None, description="Circle: diameter. The centre is at (0, 0).")
    holes: list[Outline] = Field(
        default_factory=list,
        description="Outlines of holes, in the same coordinates as the part. A rectangle starts at (0, 0). Small parts may be placed inside holes.",
    )
    copies: int = Field(1, ge=1, le=3000, description="How many of this part.")
    rotations: int | None = Field(
        None,
        ge=0,
        le=3600,
        description="Limit for this part, in place of the rotations of the job: 1 = never turned, 2 = 0 and 180 degrees, 4 = quarter turns, 0 = free.",
    )
    turn: Number = Field(
        0,
        ge=-360,
        le=360,
        description="Turn the part by this many degrees first; its rotation limit counts from there.",
    )
    grain: Number | None = Field(
        None,
        ge=-360,
        le=360,
        description="Direction of the grain of the part in the drawing, in degrees from X, counter-clockwise. The part lies with it along the grain of the sheet. Default: no grain, the part turns as rotations allows.",
    )
    not_opposite: bool = Field(
        False,
        description="true = the grain points the same way on every part, for patterns with a top and a bottom. Default: parts may also be turned by 180 degrees.",
    )
    name: str | None = Field(
        None,
        max_length=80,
        description="Name shown in the result. Up to 4 letters or digits, as 7 or A3, are also written on the part in the picture.",
    )


class SheetIn(Input):
    """Sheets of one kind. Give width and height, or an outline."""

    width: Size | None = None
    height: Size | None = None
    outline: Outline | None = Field(
        None,
        description="Points [x, y] around a sheet that is not a rectangle, for example a leftover.",
    )
    holes: list[Outline] = Field(
        default_factory=list,
        description="Areas of the sheet that stay empty, such as defects or clamps.",
    )
    count: int | None = Field(
        None,
        ge=0,
        le=200,
        description="How many of these sheets are available. Default: as many as the parts need. Always give the number for a leftover: 1 if there is one.",
    )
    grain: Number = Field(
        0,
        ge=-360,
        le=360,
        description="Direction of the grain of the sheet in the drawing, in degrees from X, counter-clockwise. Sheets of one nest may differ by 90 degrees only. Default 0 = along X. Only counts for parts with a grain.",
    )


class PartSetting(Input):
    part: int = Field(ge=1, description="Number of the part as listed by inspect_parts.")
    copies: int | None = Field(
        None, ge=0, le=3000, description="Copies of this part, 0 = leave it out."
    )
    rotations: int | None = Field(
        None, ge=0, le=3600, description="Rotation limit of this part, as in the job."
    )
    turn: Number | None = Field(
        None,
        ge=-360,
        le=360,
        description="Turn the part by this many degrees first; its rotation limit counts from there.",
    )
    grain: Number | None = Field(
        None,
        ge=-360,
        le=360,
        description="Direction of the grain of the part in the drawing, in degrees from X, counter-clockwise. The part lies with it along the grain of the sheet. Default: no grain, the part turns as rotations allows.",
    )
    not_opposite: bool | None = Field(
        None,
        description="true = the grain points the same way on every part, for patterns with a top and a bottom. Default: parts may also be turned by 180 degrees.",
    )


class FileOptions(Input):
    """How to read a DXF or SVG file. Everything is optional."""

    units: Units | None = Field(
        None, description="Real unit of the drawing, when the file gives none or a wrong one."
    )
    layers: list[str] | None = Field(
        None,
        description="Read parts from these layers only (SVG: id or label of the group). Default: all visible layers.",
    )
    sheet_layer: str | None = Field(
        None,
        description="Layer with the outlines of the sheets, if the sheets are drawn in the file.",
    )
    copies: int = Field(1, ge=1, le=3000, description="Copies of every part in the file.")
    grain: Number | None = Field(
        None,
        ge=-360,
        le=360,
        description="Grain of every part in the file: direction of the grain of the part in the drawing, in degrees from X, counter-clockwise. The part lies with it along the grain of the sheet. Default: no grain, the part turns as rotations allows.",
    )
    not_opposite: bool = Field(
        False,
        description="true = the grain points the same way on every part, for patterns with a top and a bottom. Default: parts may also be turned by 180 degrees.",
    )
    part_settings: list[PartSetting] = Field(
        default_factory=list, description="Other copies, rotations or grain for single parts."
    )
    join_tolerance: Length | None = Field(
        None,
        description="Ends of lines closer than this are joined, in the unit of the file. Default 0.1 mm, or 1/20000 of the drawing size without a unit.",
    )
    curve_tolerance: Size | None = Field(
        None,
        description="Arcs and splines become polylines no further than this from the curve, in the unit of the file. Default 0.05 mm.",
    )
    skip_broken: bool = Field(
        False,
        description="Leave out open or crossing outlines. By default they stop the job, so that no part is lost unnoticed.",
    )


class PlacementOut(BaseModel):
    """Turn the part as drawn about (0, 0) by angle, then move it by (x, y). Positions count from the lower left corner of the sheet."""

    part: int = Field(description="Number of the part, from 1.")
    copy_number: int = Field(description="Number of the copy, from 1.")
    sheet: int = Field(description="Number of the sheet, from 1.")
    x: float
    y: float
    angle: float = Field(description="Degrees, counter-clockwise, from the part as drawn.")


class PlacementIn(Input):
    part: int = Field(ge=1)
    sheet: int = Field(ge=1)
    x: Number
    y: Number
    angle: Number = 0.0
    copy_number: int | None = None


class SheetUse(BaseModel):
    sheet: int
    parts: int
    width: float
    height: float
    used_percent: float = Field(
        description="Area of the parts, without their holes, in percent of the sheet."
    )
    cut_length: float = Field(
        description="Length to cut on this sheet: outlines and holes, or the cutting lines with cut_shared_once. Without engraving and moves."
    )
    starts: int = Field(description="How often the machine starts on this sheet.")


class NotPlaced(BaseModel):
    part: int
    name: str
    copies: int
    reason: str


class Problem(BaseModel):
    kind: str = Field(
        description="overlap, spacing, margin, outside, rotation, grain, copies or cut_lines"
    )
    sheet: int | None = None
    parts: list[int] = Field(default_factory=list)
    detail: str


class Check(BaseModel):
    """Independent check of a layout with Shapely, not with the solver."""

    ok: bool
    problems: list[Problem] = Field(default_factory=list, description="At most 50.")
    problem_count: int = 0
    tolerance: float = Field(description="Smaller deviations are ignored, in the unit of the job.")


class Finding(BaseModel):
    kind: str = Field(
        description="near (overlap, or closer than the kerf), slant, reach (an edge the tool cannot reach), corner (material stays in sharp corners), sheet (over the edge or a hole), "
        "grain, twice (kerf set twice or not at all), mark (engraving outside the part) or left_out"
    )
    must_change: bool = Field(description="false = only to be looked at.")
    text: str
    part: int | None = None
    copy_number: int | None = Field(None, description="Empty = every copy.")
    other_part: int | None = None
    other_copy: int | None = None
    sheet: int | None = None
    x: float = Field(description="Where, on the sheet; for every copy, on the first one.")
    y: float
    in_drawing: bool = Field(
        False,
        description="true = x and y are in the drawing of the part, of which no copy is on a sheet.",
    )
    amount: float = Field(
        description="Gap, depth or length in the unit of the job, degrees (grain) or copies (left_out)."
    )


class CuttingCheck(BaseModel):
    """What would go wrong when the layout is cut. Geometry only, not the machine."""

    findings: list[Finding] = Field(default_factory=list, description="At most 50.")
    finding_count: int = 0
    must_change: int = Field(0, description="Findings that have to be changed before cutting.")
    summary: str = Field(
        description="Where nothing was found, and what was not looked at. No findings do not mean that all is fine."
    )


class CutResult(BaseModel):
    """What it saves to cut shared edges once. Lengths of outlines and holes, without engraving and moves."""

    length_before: float
    length_after: float
    saved_percent: float
    starts_before: int = Field(
        description="How often the machine starts, one start per outline and hole."
    )
    starts_after: int
    tolerance: float = Field(description="Lines closer than this count as one.")


class NestResult(BaseModel):
    solver: str
    units: str = Field(description="Unit of all lengths, empty if unknown.")
    placed: int
    total: int
    sheets_used: int
    sheets: list[SheetUse]
    not_placed: list[NotPlaced]
    check: Check
    placements: list[PlacementOut] = Field(
        description="At most 200. A .json output file has all of them."
    )
    placements_left_out: int = 0
    cut: CutResult | None = Field(None, description="With cut_shared_once.")
    before_cutting: CuttingCheck | None = Field(
        None, description="What would go wrong when it is cut."
    )
    no_label: list[str] = Field(
        default_factory=list,
        description="With labels: names or numbers of parts that have no room for one. At most 200.",
    )
    files: list[str] = Field(default_factory=list, description="Files written.")
    seconds: float
    notes: list[str] = Field(default_factory=list)


class SolverRow(BaseModel):
    solver: str
    placed: int = 0
    total: int
    sheets_used: int = 0
    used_percent: float = Field(
        0.0, description="Area of the parts in percent of the sheets in use."
    )
    last_sheet_percent: float = Field(
        0.0,
        description="Part of the last sheet covered by the bounding box of its parts. Less means a larger rest.",
    )
    valid: bool = False
    seconds: float = 0.0
    note: str = ""


class CompareResult(BaseModel):
    best: str | None = Field(
        description="Solver of the best layout: most part area placed, then fewest sheets, then the largest rest on the last sheet."
    )
    units: str
    table: list[SolverRow]
    notes: list[str] = Field(default_factory=list)


class PartInfo(BaseModel):
    part: int
    name: str
    layer: str = Field(
        description="Layer of the outline. Holes and marks may be on others, see layers and notes."
    )
    width: float
    height: float
    area: float
    holes: int
    points: int
    marks: int = Field(
        0, description="Open curves inside the part, such as engraving. They move with it."
    )
    copies: int = 1


class SheetInfo(BaseModel):
    sheet: int
    width: float
    height: float
    holes: int


class DrawingProblem(BaseModel):
    kind: str = Field(description="open, crossing or overlapping")
    layer: str
    near: list[float] = Field(description="A point [x, y] of the drawing.")
    detail: str


class InspectResult(BaseModel):
    file: str
    units: str = Field(description="Unit of the lengths in this result, empty if unknown.")
    width: float
    height: float
    layers: dict[str, int] = Field(
        description="Closed outlines of parts and holes on each layer of the drawing."
    )
    parts: list[PartInfo] = Field(description="At most 200.")
    part_count: int
    sheets: list[SheetInfo]
    problems: list[DrawingProblem] = Field(description="At most 50.")
    problem_count: int
    ready: bool = Field(description="True when the file can be nested as it is.")
    notes: list[str]


class PackResult(BaseModel):
    units: str
    placed: int
    width: float
    height: float
    placements: list[PlacementOut]
    placements_left_out: int = 0
    files: list[str] = Field(default_factory=list)
    notes: list[str] = Field(default_factory=list)


class ValidateResult(BaseModel):
    units: str
    parts: int
    sheets: int
    spacing: float
    sheet_margin: float
    check: Check
    before_cutting: CuttingCheck | None = Field(
        None, description="What would go wrong when it is cut."
    )
    notes: list[str] = Field(default_factory=list)
