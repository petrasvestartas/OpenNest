"""The MCP server: tools, guide and prompt. Runs over stdio, reads and writes only the files named in a call."""

import argparse
import logging
import time
from collections.abc import Awaitable
from collections.abc import Callable
from functools import wraps
from importlib.resources import files
from pathlib import Path
from typing import Annotated
from typing import Any
from typing import Literal

import anyio.to_thread
from mcp.server import MCPServer
from mcp.server.mcpserver import Context
from mcp.server.mcpserver import Image
from mcp.server.mcpserver.exceptions import ToolError
from mcp.types import CallToolResult
from mcp.types import TextContent
from mcp.types import ToolAnnotations
from pydantic import BaseModel
from pydantic import Field

from . import __version__
from . import cutting
from . import drawing
from . import engine
from . import labels as texts
from . import layout
from . import output
from .job import MAX_COPIES
from .job import MAX_SECONDS
from .job import MAX_THREADS
from .job import MM_PER_UNIT
from .job import Job
from .job import JobError
from .job import Placed
from .job import Sheet
from .job import check_size
from .job import parts_from_input
from .job import sheets_from_input
from .models import CompareResult
from .models import CutResult
from .models import CuttingCheck
from .models import FileOptions
from .models import InspectResult
from .models import LabelKind
from .models import Length
from .models import NestResult
from .models import PackResult
from .models import PartIn
from .models import PartInfo
from .models import PlacementIn
from .models import PlacementOut
from .models import Problem
from .models import SheetIn
from .models import SheetInfo
from .models import Size
from .models import Solver
from .models import SolverRow
from .models import Units
from .models import ValidateResult

MAX_LISTED = 200

INSTRUCTIONS = """\
OpenNest places parts on sheets with little waste: laser, plasma and water jet cutting, CNC routing, fabric, leather, paper.
For a DXF, SVG or session file call inspect_parts first and tell the user about broken outlines or a missing unit. Then call nest.
Ask for the sheet size and the spacing if the user did not give them. Lengths are in one unit per job.
Always look at check.ok, not_placed and the picture of a result before you call it done. Paths must be absolute.
The user may not see the picture, for example in a terminal: offer a .png in output_files.
The resource opennest://guide says which solver and settings suit which job."""

mcp = MCPServer(
    "opennest",
    title="OpenNest",
    version=__version__,
    instructions=INSTRUCTIONS,
    website_url="https://petrasvestartas.github.io/OpenNest/mcp/",
    log_level="WARNING",
)

# ---------------------------------------------------------------------------------------------------- parameters

Parts = Annotated[
    list[PartIn] | None,
    Field(description="Parts as shapes. Give either parts or file.", max_length=1000),
]
File = Annotated[
    str | None,
    Field(
        description="Absolute path of a DXF, SVG, session (.pb) or COMPAS JSON file with the parts as closed outlines. An outline inside another one is a hole."
    ),
]
Options = Annotated[
    FileOptions | None,
    Field(description="How to read the file: unit, layers, copies, settings of single parts."),
]
Sheets = Annotated[
    list[SheetIn] | None,
    Field(
        description="Sheets in stock. They are filled in the order given: put a leftover first, with count 1, to use it up. Not needed if they are drawn in the file, on a layer or group named SHEET or SHEETS or on file_options.sheet_layer.",
        max_length=200,
    ),
]
Spacing = Annotated[
    Length | None,
    Field(
        description="Smallest distance between parts, at least the kerf. Default 0, or the value in a session file."
    ),
]
Margin = Annotated[
    Length | None,
    Field(
        description="Smallest distance from parts to the edge and holes of the sheet. Default: same as spacing."
    ),
]
Kerf = Annotated[
    Length | None,
    Field(
        description="Full width of the cut. The spacing is at least the kerf and the margin at least half of it. Default 0 = no room for the cut."
    ),
]
Rotations = Annotated[
    int | None,
    Field(
        ge=0,
        le=3600,
        description="Angles allowed for all parts: 0 = free (default), 1 = never turned, 2 = 0 and 180 degrees, 4 = quarter turns, N = steps of 360/N. Does not count for parts with a grain.",
    ),
]
InputOrder = Annotated[
    bool | Literal["off", "loose", "strict"],
    Field(
        description="Order of the parts. off (default, false): the solver chooses. loose (true): parts are placed in the order given, a later part may still fill a gap on an earlier sheet. strict: a part that does not fit on the current sheet goes to the next sheet, and no later part goes back; usually needs the most sheets. Solvers nfp and constructive."
    ),
]
UseHoles = Annotated[
    bool,
    Field(
        description="Small parts may be placed in the holes of larger ones (default). false = the holes stay empty."
    ),
]
Seed = Annotated[
    int | None,
    Field(
        ge=0,
        le=1_000_000,
        description="Random seed: another number gives another layout. Default: 30 for nfp, 100 for the others.",
    ),
]
JobUnits = Annotated[
    Units | None,
    Field(
        description="Unit of all lengths in this call and in the result. Default: unit of the file. A file in another unit is converted."
    ),
]
Threads = Annotated[int, Field(ge=1, le=MAX_THREADS, description="Processor threads.")]
Overwrite = Annotated[
    bool, Field(description="Replace output files that exist. Only after the user has agreed.")
]
Picture = Annotated[bool, Field(description="Return a picture of the result.")]
CutOnce = Annotated[
    bool,
    Field(
        description="Cut edges that two parts share only once, to save time on a laser. Needs spacing 0, or the kerf. Works best with solver nfp (auto takes only nfp) and rotations 4. "
        "A .dxf or .svg then has all cuts on one layer CUT_LINES, every line once, in cutting order, in place of CUT and HOLES. "
        "With kerf the lines are the tool path, so that parts keep the size they were drawn with: the kerf offset of the machine must be 0. "
        "Tell the user: without kerf both parts lose half of the cut width on a shared edge; and parts can move once they are cut loose, so use tabs or hold them down."
    ),
]
Labels = Annotated[
    LabelKind,
    Field(
        description="Write names or numbers on the nested parts, as single lines for engraving: inside the part, clear of holes and edges, on layer LABELS of a .dxf or .svg. "
        "numbers = part.copy as in the placements (3.2), or the part alone if there is one copy."
    ),
]
CutTolerance = Annotated[
    Size | None,
    Field(
        description="With cut_shared_once: edges closer than this count as one, and may move that far. Default: 1/10000 of the middle part size, enough for nfp. Collision leaves gaps: try 0.5 mm."
    ),
]
Outputs = Annotated[
    list[str] | None,
    Field(
        max_length=10,
        description="Absolute paths of files to write; the ending decides the format: .dxf or .svg (layers SHEET, CUT, HOLES, MARKS for engraving found in the input file, LABELS with labels; see cut_shared_once), .pb (session file; if no .svg is named, one of the same name is written beside it as a picture for everybody without a viewer), "
        ".json (complete layout, for validate_layout), .png (the picture).",
    ),
]

Svg = Annotated[
    output.SvgStyle,
    Field(
        description="What an .svg is. cut = drawing for the machine: outlines on layers, real size. picture = to look at in a browser: solid black parts, all sheets, fits the window, not for cutting. "
        "auto (default) = cut for an .svg named in output_files, picture for the one written beside a .pb."
    ),
]

READS = ToolAnnotations(read_only_hint=True, destructive_hint=False, open_world_hint=False)
WRITES = ToolAnnotations(
    read_only_hint=False, destructive_hint=True, idempotent_hint=False, open_world_hint=False
)


def tool(title: str, annotations: ToolAnnotations) -> Callable[[Any], Any]:
    """Register a tool. Mistakes of the caller reach the model as they are."""

    def register(function: Callable[..., Awaitable[CallToolResult]]) -> Any:
        @wraps(function)
        async def call(*args: Any, **kwargs: Any) -> CallToolResult:
            try:
                return await function(*args, **kwargs)
            except JobError as error:
                raise ToolError(str(error)) from error

        return mcp.tool(title=title, annotations=annotations)(call)

    return register


def answer(result: BaseModel, text: str, png: bytes | None = None) -> CallToolResult:
    content: list[Any] = [TextContent(type="text", text=text)]

    if png:
        content.append(Image(data=png, format="png").to_image_content())

    return CallToolResult(content=content, structured_content=result.model_dump(mode="json"))


# ---------------------------------------------------------------------------------------------------- the job


def _read(
    file: str, options: FileOptions, spare_problems: bool = False
) -> tuple[drawing.Drawing, drawing.Arranged]:
    path = output.absolute(file, "File")
    d = drawing.read(path, options.units, options.curve_tolerance)

    if any(c.layer.upper() == cutting.LAYER for c in d.curves) and (
        not options.layers or cutting.LAYER in map(str.upper, options.layers)
    ):
        raise JobError(
            f"{path.name} holds cutting lines (layer {cutting.LAYER}): edges of two parts are in it once, so single parts cannot be told from the gaps between them. "
            "Use the .json or .pb file written by the same nest call. Without one, give validate_layout the parts, sheets and placements of that call."
        )

    sheet_layer = options.sheet_layer or next(
        (c.layer for c in d.curves if c.layer.lower() in ("sheet", "sheets")), None
    )
    a = drawing.arrange(d, options.layers, sheet_layer, options.join_tolerance)

    if a.problems and not (options.skip_broken or spare_problems):
        first = a.problems[0]
        raise JobError(
            f"{path.name} has {len(a.problems)} broken outlines. The first one, on layer {first.layer!r} near ({first.near[0]:.6g}, {first.near[1]:.6g}): {first.detail} "
            "inspect_parts lists and shows all of them. file_options.skip_broken nests the rest without them."
        )

    return d, a


def build_job(
    parts: list[PartIn] | None,
    file: str | None,
    options: FileOptions | None,
    sheets: list[SheetIn] | None,
    spacing: float | None,
    margin: float | None,
    rotations: int | None,
    units: str | None,
    need_sheets: bool = True,
    kerf: float | None = None,
) -> Job:
    if (parts is None) == (file is None):
        raise JobError(
            "Give either parts or file." if parts is None else "Give parts or file, not both."
        )

    settings: dict[str, float] = {}

    if file is None:
        job = Job(parts_from_input(parts or [], rotations or 0), [], units=units or "")
    else:
        options = options or FileOptions()
        d, a = _read(file, options)
        settings = d.settings
        limit = rotations if rotations is not None else int(settings.get("rotations", 0))
        factor = MM_PER_UNIT[d.units] / MM_PER_UNIT[units] if units and d.units else 1.0

        if units and not d.units:
            a.notes.append(
                f"The file names no unit, so its numbers are taken as {units}. Set file_options.units if that is wrong."
            )
        elif not units and not d.units:
            a.notes.append(
                "The file names no unit. The sheet size and spacing must be in the same unit as the drawing."
            )

        for part in a.parts:
            part.outline = drawing.scaled(part.outline, factor)
            part.holes = [drawing.scaled(h, factor) for h in part.holes]
            part.marks = [drawing.scaled(m, factor) for m in part.marks]
            part.copies *= options.copies

            if options.grain is not None:
                part.grain, part.not_opposite = options.grain, options.not_opposite

        if a.problems:
            a.notes.append(f"{len(a.problems)} broken outlines were left out.")

        for s in options.part_settings:
            if s.part > len(a.parts):
                raise JobError(
                    f"part_settings names part {s.part}, but the file has {len(a.parts)} parts. inspect_parts lists them."
                )

            if s.copies is not None:
                a.parts[s.part - 1].copies = s.copies

            if s.rotations is not None:
                a.parts[s.part - 1].rotations = s.rotations

            if s.turn is not None:
                a.parts[s.part - 1].turn = s.turn

            if s.grain is not None:
                a.parts[s.part - 1].grain = s.grain

            if s.not_opposite is not None:
                a.parts[s.part - 1].not_opposite = s.not_opposite

        for i, part in enumerate(a.parts, 1):
            # the limit of the job holds for parts without a grain and without a number of their own
            if (
                part.grain is None
                and part.rotations == 0
                and not any(s.part == i and s.rotations is not None for s in options.part_settings)
            ):
                part.rotations = limit

        drawn = [
            Sheet(drawing.scaled(s.outline, factor), [drawing.scaled(h, factor) for h in s.holes])
            for s in a.sheets
        ]

        if drawn and sheets:
            a.notes.append(
                f"{len(drawn)} sheets drawn in the file are not used, because sheets are given."
            )

        job = Job(
            a.parts,
            drawn,
            units=units or d.units,
            curve_tolerance=d.curve_tolerance * factor,
            notes=a.notes,
        )

    if sheets:
        job.sheets = sheets_from_input(sheets)

    job.spacing = spacing if spacing is not None else settings.get("spacing", 0.0)
    job.sheet_margin = margin if margin is not None else settings.get("sheet_margin", job.spacing)
    job.kerf = kerf or 0.0

    if job.spacing < job.kerf:
        job.spacing = job.kerf

        if spacing is not None:
            job.notes.append(
                f"The spacing is {job.kerf:g}, the kerf: parts need the width of the cut between them."
            )

    if job.sheet_margin < job.kerf / 2:
        job.sheet_margin = job.kerf / 2

        if margin is not None:
            job.notes.append(
                f"The sheet_margin is {job.kerf / 2:g}, half the kerf: the cut needs it beside a part."
            )

    check_size(job)

    if need_sheets:
        if not job.sheets:
            raise JobError(
                "There are no sheets. Give sheets, for example [{width: 1000, height: 500}], or name file_options.sheet_layer."
            )

        small = [
            i for i, s in enumerate(job.sheets) if s.polygon().buffer(-job.sheet_margin).is_empty
        ]

        if len(small) == len(job.sheets):
            raise JobError(
                f"A sheet_margin of {job.sheet_margin:g} leaves no room on the sheets. Lower it, or check the unit."
            )

        for i in small:
            job.sheets[i].too_small, job.sheets[i].as_needed = True, False

        if small:
            job.notes.append(
                f"Too small for a sheet_margin of {job.sheet_margin:g} and not used: sheet {', '.join(str(i + 1) for i in small)}."
            )

    if job.copies == 0:
        raise JobError("All parts have 0 copies.")

    return job


def _placements(placed: list[Placed]) -> tuple[list[PlacementOut], int]:
    listed = [
        PlacementOut(
            part=p.part + 1,
            copy_number=p.copy + 1,
            sheet=p.sheet + 1,
            x=round(p.x, 4),
            y=round(p.y, 4),
            angle=round(p.angle, 4),
        )
        for p in placed[:MAX_LISTED]
    ]
    return listed, len(placed) - len(listed)


def _placement_lines(listed: list[PlacementOut], left_out: int) -> list[str]:
    lines = ["Placements (part copy sheet x y angle):"] + [
        f"{p.part} {p.copy_number} {p.sheet} {p.x:g} {p.y:g} {p.angle:g}" for p in listed
    ]

    if left_out:
        lines.append(f"... and {left_out} more. A .json output file has all of them.")

    return lines


def _before_cutting_lines(found: CuttingCheck | None, left_out: bool = True) -> list[str]:
    if not found:
        return []

    told = [f for f in found.findings if left_out or f.kind != "left_out"]
    more = (
        [f"{found.finding_count - 20} more, see before_cutting."]
        if found.finding_count > 20
        else []
    )

    return [
        "Before cutting:",
        *(f"- {'Change' if f.must_change else 'Look'}: {f.text}" for f in told[:20]),
        *more,
        found.summary,
    ]


def cut_result(cut: cutting.CutLines) -> CutResult:
    return CutResult(
        length_before=round(cut.length_before, 4),
        length_after=round(cut.length_after, 4),
        saved_percent=round(cut.saved_percent, 1),
        starts_before=cut.starts_before,
        starts_after=cut.starts_after,
        tolerance=float(f"{cut.tolerance:.3g}"),
    )


def _write(
    paths: dict[Path, bool],
    overwrite: bool,
    job: Job,
    placed: list[Placed],
    solver: str,
    cut: cutting.CutLines | None = None,
    labels: texts.Labels | None = None,
) -> list[str]:
    data = [
        (path, output.render(path.suffix.lower(), job, placed, solver, cut, labels, look))
        for path, look in paths.items()
    ]

    for path, content in data:
        output.write(path, content, overwrite)

    return [str(path) for path in paths]


def _which_svg(paths: dict[Path, bool]) -> list[str]:
    """Notes that say what the written .svg files are."""
    return [
        f"{path.name} is a picture to look at in a browser, not for cutting. For the machine name a .dxf or .svg in output_files."
        if look
        else f"{path.name} is the drawing to cut: outlines on layers. For a picture set svg_style to picture."
        for path, look in paths.items()
        if path.suffix.lower() == ".svg"
    ]


def _outlines_only(written: list[str], job: Job, placed: list[Placed]) -> list[str]:
    """A note if a session file has become too large for filled parts."""
    from .session_file import has_faces

    return (
        ["Many points: the .pb file has outlines only, no filled parts."]
        if any(f.lower().endswith(".pb") for f in written) and not has_faces(job, placed)
        else []
    )


# ---------------------------------------------------------------------------------------------------- tools


@tool("Inspect a drawing", READS)
async def inspect_parts(
    file: Annotated[
        str, Field(description="Absolute path of a DXF, SVG, session (.pb) or COMPAS JSON file.")
    ],
    file_options: Options = None,
    picture: Picture = True,
) -> Annotated[CallToolResult, InspectResult]:
    """Read a drawing and list its parts with sizes, holes, layers and unit, and open or crossing outlines, before nesting.

    Changes nothing. The part numbers are the ones used by nest and file_options.part_settings."""
    options = file_options or FileOptions()

    def work() -> tuple[InspectResult, bytes | None]:
        d, a = _read(file, options, spare_problems=True)
        rings = [r for p in a.parts for r in [p.outline]] + [
            [(x + c[0], y + c[1]) for x, y in s.outline]
            for s, c in zip(a.sheets, a.sheet_corners, strict=True)
        ]
        xs, ys = (
            [x for r in rings for x, _ in r] or [0.0],
            [y for r in rings for _, y in r] or [0.0],
        )
        infos = []

        for i, p in enumerate(a.parts, 1):
            px, py = [x for x, _ in p.outline], [y for _, y in p.outline]
            infos.append(
                PartInfo(
                    part=i,
                    name=p.name,
                    layer=p.layer,
                    width=round(max(px) - min(px), 4),
                    height=round(max(py) - min(py), 4),
                    area=round(p.polygon().area, 4),
                    holes=len(p.holes),
                    points=len(p.outline) + sum(map(len, p.holes)),
                    marks=len(p.marks),
                    copies=p.copies,
                )
            )

        notes = list(a.notes)

        if not d.units:
            notes.append("The file names no unit. Ask the user, and give it as file_options.units.")

        for p in infos:
            others = [
                q for q in infos if q is not p and q.width <= p.width and q.height <= p.height
            ]

            if (
                not a.sheets
                and p.holes >= 3
                and len(others) == 0
                and len(infos) <= 3
                and p.area < 0.5 * p.width * p.height
            ):
                notes.append(
                    f"Part {p.part} encloses {p.holes} other outlines. If it is the sheet, name its layer in file_options.sheet_layer."
                )

        result = InspectResult(
            file=file,
            units=d.units,
            width=round(max(xs) - min(xs), 4),
            height=round(max(ys) - min(ys), 4),
            layers=a.layers,
            parts=infos[:MAX_LISTED],
            part_count=len(infos),
            sheets=[
                SheetInfo(
                    sheet=i,
                    width=round(s.size[0], 4),
                    height=round(s.size[1], 4),
                    holes=len(s.holes),
                )
                for i, s in enumerate(a.sheets, 1)
            ],
            problems=a.problems[: layout.MAX_PROBLEMS],
            problem_count=len(a.problems),
            ready=bool(a.parts) and not a.problems,
            notes=notes,
        )

        return result, output.picture_of_drawing(a) if picture else None

    result, png = await anyio.to_thread.run_sync(work)
    unit = result.units or "units"
    lines = [
        f"{result.part_count} parts, {len(result.sheets)} sheets, drawing {result.width:g} x {result.height:g} {unit}."
    ]
    lines += [
        f"Part {p.part} ({p.name}, layer {p.layer or '-'}): {p.width:g} x {p.height:g}, {p.holes} holes, {p.copies} x"
        for p in result.parts
    ]
    lines += [f"Sheet {s.sheet}: {s.width:g} x {s.height:g}" for s in result.sheets]
    lines += [
        f"Problem, {p.kind}, layer {p.layer or '-'}, near ({p.near[0]:.6g}, {p.near[1]:.6g}): {p.detail}"
        for p in result.problems
    ]
    lines += result.notes
    lines.append(
        "Ready to nest."
        if result.ready
        else "Not ready: fix the problems, or leave the broken outlines out with file_options.skip_broken."
    )

    return answer(result, "\n".join(lines), png)


@tool("Nest parts on sheets", WRITES)
async def nest(
    ctx: Context,
    parts: Parts = None,
    file: File = None,
    sheets: Sheets = None,
    solver: Annotated[
        Solver,
        Field(
            description="auto = nfp, then collision if that may save material. nfp = most jobs. collision = any angle, curved parts. constructive = OpenNestConstructive, part by part, a few fixed angles."
        ),
    ] = "auto",
    spacing: Spacing = None,
    sheet_margin: Margin = None,
    kerf: Kerf = None,
    rotations: Rotations = None,
    input_order: InputOrder = "off",
    use_holes: UseHoles = True,
    cut_shared_once: CutOnce = False,
    cut_tolerance: CutTolerance = None,
    labels: Labels = "none",
    time_limit: Annotated[
        float,
        Field(
            ge=1,
            le=MAX_SECONDS,
            description="Seconds to search. The solver may end earlier. Use 60 or more for a tight final layout.",
        ),
    ] = 20,
    seed: Seed = None,
    units: JobUnits = None,
    file_options: Options = None,
    output_files: Outputs = None,
    svg_style: Svg = "auto",
    overwrite: Overwrite = False,
    threads: Threads = 2,
    picture: Picture = True,
) -> Annotated[CallToolResult, NestResult]:
    """Place parts on sheets with little waste. Returns where every part goes, parts that did not fit and why, the use and cut length of every sheet, an independent check and a picture.

    Example: parts=[{"width": 200, "height": 100, "copies": 10}, {"diameter": 60, "copies": 8}], sheets=[{"width": 1000, "height": 500}], spacing=2, units="mm"."""
    started = time.monotonic()
    paths = output.check_outputs(
        output_files or [], overwrite, [Path(file).expanduser()] if file else [], svg_style
    )
    job = await anyio.to_thread.run_sync(
        lambda: build_job(
            parts, file, file_options, sheets, spacing, sheet_margin, rotations, units, kerf=kerf
        )
    )

    if cut_shared_once:
        cutting.refuse(job, cut_tolerance)
    elif cut_tolerance is not None:
        raise JobError("cut_tolerance works only together with cut_shared_once.")

    order = engine.order_name(input_order)
    refusal = engine.why_not(solver, job, order) if solver != "auto" else None

    if refusal:
        raise JobError(f"Not possible: {refusal}. Use solver nfp or auto.")

    done = 0.0

    async def progress(passed: float, _: float) -> None:
        await ctx.report_progress(
            min(done + passed, time_limit), time_limit, f"{done + passed:.0f} of {time_limit:g} s"
        )

    notes = list(job.notes)

    if solver == "auto":
        first = time_limit if order != "off" or cut_shared_once else max(1.0, 0.6 * time_limit)
        used, placed = (
            "nfp",
            await engine.solve(job, "nfp", first, threads, order, progress, seed, use_holes),
        )
        rest = time_limit - (time.monotonic() - started)
        tight = len(placed) < job.copies or len({p.sheet for p in placed}) > 1

        if tight and rest >= 1 and order == "off" and not cut_shared_once:
            done = time_limit - rest
            other = await engine.solve(
                job, "collision", rest, threads, progress=progress, seed=seed, use_holes=use_holes
            )

            if layout.check(job, other).ok and layout.score(job, other) > layout.score(job, placed):
                used, placed = "collision", other

            notes.append(f"auto tried nfp and collision, {used} was better.")
    else:
        used, placed = (
            solver,
            await engine.solve(job, solver, time_limit, threads, order, progress, seed, use_holes),
        )

    if order == "strict" and not engine.sheets_follow_order(placed):
        raise JobError(engine.STRICT_NEEDS_UPDATE)

    notes[:0] = [note for note in job.notes if note not in notes]  # those of the solver
    check = await anyio.to_thread.run_sync(layout.check, job, placed)
    cut = (
        await engine.cut_lines(job, placed, cut_tolerance)
        if cut_shared_once and placed and check.ok
        else None
    )
    written_on = (
        await engine.label(job, placed, labels)
        if labels != "none" and placed and check.ok
        else None
    )

    before_cutting = await engine.check_cuts(job, placed, cut) if placed and check.ok else None

    def finish() -> tuple[NestResult, bytes | None]:
        if cut:
            wrong = (
                cutting.missing_path(job, placed, cut, check.tolerance)
                if job.kerf
                else cutting.missing(cutting.rings(job, placed), cut, check.tolerance)
            )

            if wrong > 1e-6 * cut.length_before + check.tolerance:
                check.ok = False
                check.problem_count += 1
                check.problems.append(
                    Problem(
                        kind="cut_lines",
                        detail=f"The cutting lines differ from the outlines on a length of {wrong:.4g}. Nest without cut_shared_once.",
                    )
                )

            notes.append(
                "The lines are the path of the tool, parts keep their size: set the kerf offset of the machine to 0."
                if job.kerf
                else "Shared edges: the cut width (kerf) cannot be compensated there, each of the two parts loses half of it."
            )
            notes.append("Parts can move once they are cut loose: use tabs, or hold them down.")

            if used == "collision":
                notes.append(
                    "The collision solver leaves small gaps between parts. With nfp they touch and share more edges."
                )

            if any(p.rotations == 0 for p in job.parts):
                notes.append(
                    "With rotations 4 parts with right angles usually share more edges than with free rotation."
                )

            if any(p.suffix.lower() in (".dxf", ".svg") and not look for p, look in paths.items()):
                notes.append(
                    f"The drawing has the lines to cut on layer {cutting.LAYER}, not the single parts, so validate_layout cannot check it. It reads the .json and .pb of this call."
                )
        elif job.kerf and any(
            p.suffix.lower() in (".dxf", ".svg") and not look for p, look in paths.items()
        ):
            notes.append(
                "The drawing has the outlines, with room for the kerf between them: let the machine compensate the cut width, or use cut_shared_once."
            )

        if written_on and written_on.no_room:
            few = written_on.no_room[:20]
            more = (
                f" and {len(written_on.no_room) - len(few)} more"
                if len(written_on.no_room) > len(few)
                else ""
            )
            notes.append(f"No room for a label on: {', '.join(few)}{more}.")

        if written_on and written_on.unknown:
            notes.append(
                f"The engraving font does not have {' '.join(written_on.unknown)}: a box is drawn instead. Use other names, or numbers."
            )

        written: list[str] = []

        if check.ok:
            written = _write(paths, overwrite, job, placed, used, cut, written_on)
            notes.extend([*_which_svg(paths), *_outlines_only(written, job, placed)])
        elif paths:
            notes.append(
                "The layout did not pass the check, so no files were written. Try solver nfp, or more time."
            )

        listed, left_out = _placements(placed)
        result = NestResult(
            solver=used,
            units=job.units,
            placed=len(placed),
            total=job.copies,
            sheets_used=len({p.sheet for p in placed}),
            sheets=layout.sheet_use(job, placed, cut),
            not_placed=layout.not_placed(job, placed),
            check=check,
            placements=listed,
            placements_left_out=left_out,
            cut=cut_result(cut) if cut else None,
            before_cutting=before_cutting,
            no_label=written_on.no_room[:MAX_LISTED] if written_on else [],
            files=written,
            seconds=round(time.monotonic() - started, 1),
            notes=notes,
        )

        return result, output.picture(job, placed, cut=cut, labels=written_on) if picture else None

    result, png = await anyio.to_thread.run_sync(finish)
    lines = [
        f"{result.placed} of {result.total} parts placed on {result.sheets_used} sheet(s) with {used} in {result.seconds:g} s."
    ]
    unit = result.units or "units"
    lines += [
        f"Sheet {s.sheet}: {s.parts} parts, {s.used_percent:g} % used, {s.cut_length:.6g} {unit} to cut, {s.starts} starts"
        for s in result.sheets
    ]
    lines += [
        f"Not placed: {n.copies} x part {n.part} ({n.name}). {n.reason}" for n in result.not_placed
    ]
    lines.append(
        "Check passed: no overlaps, spacing, margin and rotation limits hold."
        if result.check.ok
        else f"CHECK FAILED, do not cut: {result.check.problem_count} problems."
    )
    lines += [
        f"- {p.kind}, sheet {p.sheet}, parts {p.parts}: {p.detail}"
        for p in result.check.problems[:10]
    ]
    lines += _before_cutting_lines(result.before_cutting, left_out=False)

    if result.cut:
        c = result.cut
        lines.append(
            f"To cut: {c.length_after:g} instead of {c.length_before:g} {result.units}, {c.saved_percent:g} % saved. Starts: {c.starts_after} instead of {c.starts_before}. Shared edges are pink."
        )

    lines += [f"Written: {f}" for f in result.files] + result.notes
    lines += _placement_lines(result.placements, result.placements_left_out)

    return answer(result, "\n".join(lines), png)


@tool("Compare the solvers", READS)
async def compare_solvers(
    ctx: Context,
    parts: Parts = None,
    file: File = None,
    sheets: Sheets = None,
    spacing: Spacing = None,
    sheet_margin: Margin = None,
    kerf: Kerf = None,
    rotations: Rotations = None,
    time_limit: Annotated[
        float,
        Field(ge=3, le=MAX_SECONDS, description="Seconds for all solvers together, split evenly."),
    ] = 30,
    units: JobUnits = None,
    file_options: Options = None,
    threads: Threads = 2,
    picture: Picture = True,
) -> Annotated[CallToolResult, CompareResult]:
    """Run the same job with each solver and compare them in a short table. Writes nothing: call nest with the best solver and the same time to get files."""
    job = await anyio.to_thread.run_sync(
        lambda: build_job(
            parts, file, file_options, sheets, spacing, sheet_margin, rotations, units, kerf=kerf
        )
    )
    names = ("nfp", "collision", "constructive")
    possible = [n for n in names if engine.why_not(n, job) is None]
    share = time_limit / len(possible)
    table: list[SolverRow] = []
    best: tuple[tuple[float, int, float], str, list[Placed]] | None = None

    for name in names:
        row = SolverRow(solver=name, total=job.copies)
        table.append(row)

        if name not in possible:
            row.note = f"Not run: {engine.why_not(name, job)}."
            continue

        before = possible.index(name) * share

        async def progress(
            passed: float, _: float, before: float = before, name: str = name
        ) -> None:
            await ctx.report_progress(before + passed, time_limit, name)

        started = time.monotonic()

        try:
            placed = await engine.solve(job, name, share, threads, progress=progress)
        except JobError as error:
            row.note = str(error)
            continue

        row.seconds = round(time.monotonic() - started, 1)
        row.placed, row.sheets_used = len(placed), len({p.sheet for p in placed})
        check = await anyio.to_thread.run_sync(layout.check, job, placed)
        row.valid = check.ok

        if not check.ok:
            row.note = f"{check.problem_count} problems, first: {check.problems[0].detail}"

        if placed:
            area = sum(job.parts[p.part].polygon().area for p in placed)
            row.used_percent = round(
                100 * area / sum(job.sheets[s].polygon().area for s in {p.sheet for p in placed}), 1
            )
            row.last_sheet_percent = layout.last_sheet_percent(job, placed)

        score = layout.score(job, placed)

        if check.ok and placed and (best is None or score > best[0]):
            best = score, name, placed

    result = CompareResult(
        best=best[1] if best else None, units=job.units, table=table, notes=job.notes
    )
    lines = ["solver | placed | sheets | used % | last sheet % | valid | seconds"]
    lines += [
        f"{r.solver} | {r.placed}/{r.total} | {r.sheets_used} | {r.used_percent:g} | {r.last_sheet_percent:g} | {'yes' if r.valid else 'no'} | {r.seconds:g} {r.note}"
        for r in table
    ]
    lines.append(
        f"Best: {result.best}. The picture shows its layout."
        if best
        else "No solver placed a part."
    )
    lines += result.notes

    return answer(
        result, "\n".join(lines), output.picture(job, best[2]) if picture and best else None
    )


@tool("Lay parts out in rows", WRITES)
async def pack_rows(
    parts: Parts = None,
    file: File = None,
    columns: Annotated[int, Field(ge=1, le=MAX_COPIES, description="Parts per row.")] = 10,
    max_width: Annotated[
        Size | None, Field(description="Start a new row beyond this width, in place of columns.")
    ] = None,
    gap: Annotated[
        Length | None,
        Field(
            description="Distance between the boxes of the parts. Default: 5 percent of the largest part."
        ),
    ] = None,
    units: JobUnits = None,
    file_options: Options = None,
    output_files: Outputs = None,
    svg_style: Svg = "auto",
    overwrite: Overwrite = False,
    picture: Picture = True,
) -> Annotated[CallToolResult, PackResult]:
    """Lay parts out in rows without nesting and without turning them: an overview, a label sheet or a clean drawing. To save material use nest, also for plain rectangles."""
    paths = output.check_outputs(
        output_files or [], overwrite, [Path(file).expanduser()] if file else [], svg_style
    )
    job = await anyio.to_thread.run_sync(
        lambda: build_job(parts, file, file_options, None, 0.0, 0.0, None, units, need_sheets=False)
    )
    job.parts = [p for p in job.parts if p.copies]

    if gap is None:
        gap = 0.05 * max(
            max(x for x, _ in p.outline) - min(x for x, _ in p.outline) for p in job.parts
        )

    placed = await engine.pack(job, columns, gap, max_width)

    def finish() -> tuple[PackResult, bytes | None]:
        from .job import move
        from .job import rectangle

        points = [q for p in placed for q in move(job.parts[p.part].outline, p)]
        x0, y0 = min(x for x, _ in points), min(y for _, y in points)

        for p in placed:
            p.x, p.y = p.x - x0, p.y - y0

        width, height = max(x for x, _ in points) - x0, max(y for _, y in points) - y0
        job.sheets = [Sheet(rectangle(width, height))]
        listed, left_out = _placements(placed)
        written = _write(paths, overwrite, job, placed, "pack_rows")
        job.notes.extend([*_which_svg(paths), *_outlines_only(written, job, placed)])
        result = PackResult(
            units=job.units,
            placed=len(placed),
            width=round(width, 4),
            height=round(height, 4),
            placements=listed,
            placements_left_out=left_out,
            files=written,
            notes=job.notes,
        )

        return result, output.picture(job, placed) if picture else None

    result, png = await anyio.to_thread.run_sync(finish)
    lines = [f"{result.placed} parts in rows, {result.width:g} x {result.height:g} {result.units}."]
    lines += (
        [f"Written: {f}" for f in result.files]
        + result.notes
        + _placement_lines(result.placements, result.placements_left_out)
    )

    return answer(result, "\n".join(lines), png)


@tool("Check a layout", READS)
async def validate_layout(
    file: Annotated[
        str | None,
        Field(
            description="Absolute path of a layout: .json written by nest, or a .dxf, .svg or .pb drawing with the placed parts and the sheets."
        ),
    ] = None,
    parts: Parts = None,
    sheets: Sheets = None,
    placements: Annotated[
        list[PlacementIn] | None,
        Field(
            description="With parts and sheets: placements as returned by nest.",
            max_length=MAX_COPIES,
        ),
    ] = None,
    spacing: Annotated[
        Length | None,
        Field(
            description="Distance between parts to check. Default: the value in the file, else 0."
        ),
    ] = None,
    sheet_margin: Annotated[
        Length | None,
        Field(
            description="Distance to the sheet edge to check. Default: the value in the file, else 0."
        ),
    ] = None,
    kerf: Annotated[
        Length | None,
        Field(
            description="Full width of the cut, or the tool diameter, for the check before cutting. Default: the value in the file, else 0."
        ),
    ] = None,
    units: JobUnits = None,
    file_options: Options = None,
    picture: Picture = True,
) -> Annotated[CallToolResult, ValidateResult]:
    """Check a layout without the solver: overlaps, spacing, sheet margin, sheet holes, and for .json files and placements also rotation limits and copies.
    before_cutting says what would go wrong when it is cut, with kerf also where the tool does not fit.

    In a drawing the sheets must be on a layer named SHEET (or file_options.sheet_layer). A part that lies completely inside another one counts as its hole there; the .json file has no such gap. For a layout with cut_shared_once give the .json or .pb file: its .dxf and .svg do not have the single parts."""

    def work() -> tuple[Job, list[Placed], ValidateResult, bytes | None]:
        notes: list[str] = []
        lost = 0

        if file is not None:
            if parts or placements:
                raise JobError("Give a file, or parts, sheets and placements, not both.")

            path = output.absolute(file, "File")

            if not path.is_file():
                raise JobError(f"There is no file {path}.")

            found = (
                layout.from_json(path)
                if path.suffix.lower() == ".json" and path.stat().st_size < 50 * 1024 * 1024
                else None
            )

            if found:
                job, placed = found
                numbers = True
            else:
                job, placed, lost, notes = _drawn_layout(
                    file, file_options or FileOptions(), units, sheets
                )
                numbers = False
        else:
            if not (parts and sheets and placements is not None):
                raise JobError("Give a file, or parts, sheets and placements.")

            job = Job(parts_from_input(parts), sheets_from_input(sheets), units=units or "")
            check_size(job)
            most = len(job.sheets) * (1 + len(placements))
            job.add_sheets(min(most, max((p.sheet for p in placements), default=0)))

            for p in placements:
                if p.part > len(job.parts) or p.sheet > len(job.sheets):
                    raise JobError(
                        f"A placement names part {p.part} on sheet {p.sheet}, but there are {len(job.parts)} parts and {len(job.sheets)} sheets."
                    )

            placed = [
                Placed(p.part - 1, i, p.sheet - 1, p.x, p.y, p.angle)
                for i, p in enumerate(placements)
            ]
            numbers = True

        if spacing is not None:
            job.spacing = spacing

        if sheet_margin is not None:
            job.sheet_margin = sheet_margin

        if kerf is not None:
            job.kerf = kerf

        check = layout.check(job, placed, numbers)

        if lost:
            check.ok = False
            check.problem_count += 1
            check.problems.insert(
                0, Problem(kind="outside", detail=f"{lost} parts lie on no sheet.")
            )

        result = ValidateResult(
            units=job.units,
            parts=len(placed),
            sheets=len({p.sheet for p in placed}),
            spacing=job.spacing,
            sheet_margin=job.sheet_margin,
            check=check,
            notes=notes,
        )

        return job, placed, result, output.picture(job, placed) if picture and placed else None

    job, placed, result, png = await anyio.to_thread.run_sync(work)
    result.before_cutting = await engine.check_cuts(job, placed) if placed else None
    held = f"spacing {result.spacing:g}, sheet margin {result.sheet_margin:g}, tolerance {result.check.tolerance:.3g}"
    lines = [
        f"{result.parts} parts on {result.sheets} sheets, {held}: "
        + ("no problems." if result.check.ok else f"{result.check.problem_count} problems.")
    ]
    lines += [
        f"- {p.kind}, sheet {p.sheet}, parts {p.parts}: {p.detail}" for p in result.check.problems
    ]
    lines += _before_cutting_lines(result.before_cutting) + result.notes

    return answer(result, "\n".join(lines), png)


def _drawn_layout(
    file: str, options: FileOptions, units: str | None, sheets: list[SheetIn] | None
) -> tuple[Job, list[Placed], int, list[str]]:
    """A layout from a drawing. Every part gets the sheet that holds most of it."""
    from shapely.geometry import Polygon

    if sheets:
        raise JobError(
            "With a drawing, the sheets must be in the file, on a layer named SHEET or on file_options.sheet_layer."
        )

    d, a = _read(file, options, spare_problems=True)
    broken = [
        p for p in a.problems if p.kind != "overlapping"
    ]  # the check finds overlaps by itself

    if broken and not options.skip_broken:
        raise JobError(
            f"The drawing has {len(broken)} open or crossing outlines, so it cannot be checked. inspect_parts lists them."
        )

    if not a.sheets:
        raise JobError(
            "No sheets found. Put the sheet outlines on a layer named SHEET, or give file_options.sheet_layer."
        )

    factor = MM_PER_UNIT[d.units] / MM_PER_UNIT[units] if units and d.units else 1.0
    corners = [(x * factor, y * factor) for x, y in a.sheet_corners]
    job = Job(
        [],
        [
            Sheet(drawing.scaled(s.outline, factor), [drawing.scaled(h, factor) for h in s.holes])
            for s in a.sheets
        ],
        units=units or d.units,
    )
    job.spacing, job.sheet_margin = (
        d.settings.get("spacing", 0.0),
        d.settings.get("sheet_margin", 0.0),
    )
    shapes = [
        Polygon([(x + cx, y + cy) for x, y in s.outline])
        for s, (cx, cy) in zip(job.sheets, corners, strict=True)
    ]
    placed, lost = [], 0

    for part in a.parts:
        part.outline = drawing.scaled(part.outline, factor)
        part.holes = [drawing.scaled(h, factor) for h in part.holes]
        outline = Polygon(part.outline)
        areas = [outline.intersection(s).area for s in shapes]
        best = max(range(len(shapes)), key=areas.__getitem__)

        if areas[best] <= 0:
            lost += 1
            continue

        job.parts.append(part)
        placed.append(
            Placed(len(job.parts) - 1, 0, best, -corners[best][0], -corners[best][1], 0.0)
        )

    return job, placed, lost, a.notes


# ---------------------------------------------------------------------------------------------------- guide and prompt


@mcp.resource(
    "opennest://guide",
    name="guide",
    title="Which solver and settings",
    description="Which solver and which settings suit which job.",
    mime_type="text/markdown",
)
def guide() -> str:
    return files("opennest_mcp").joinpath("guide.md").read_text(encoding="utf-8")


@mcp.prompt(title="Nest this file")
def nest_this_file(
    file: Annotated[str, Field(description="Path of the DXF, SVG or .pb file")],
    sheet: Annotated[str, Field(description="Sheet size, for example 2500 x 1250 mm")] = "",
    spacing: Annotated[str, Field(description="Distance between parts, for example 2 mm")] = "",
) -> str:
    """Inspect a file, nest it, check the result and write a DXF next to it."""
    return f"""Nest the parts of this file with the opennest tools: {file}
Sheet: {sheet or "ask me for the size, unless they are drawn in the file"}.
Distance between parts: {spacing or "ask me, and suggest a value for my machine"}.

1. Call inspect_parts. Tell me the number of parts, the unit and any broken outline. Ask before you leave something out.
2. Read opennest://guide if you are not sure about the solver or the settings.
3. Call nest. Write a .dxf and a .json next to the input file, with new names. Do not overwrite files without asking me.
4. Tell me in a few sentences: sheets used, use of every sheet, parts that did not fit and why, and whether the check passed. Suggest one change if it can save material."""


def main() -> None:
    parser = argparse.ArgumentParser(
        prog="opennest-mcp",
        description="MCP server for OpenNest. An MCP client starts it and talks to it over stdin and stdout.",
    )
    parser.add_argument("--version", action="version", version=f"opennest-mcp {__version__}")
    parser.parse_args()
    logging.captureWarnings(True)
    mcp.run(transport="stdio")


if __name__ == "__main__":
    main()
