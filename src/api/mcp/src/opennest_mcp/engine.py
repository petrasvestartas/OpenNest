"""Start the worker process for a job, with hard limits on time and threads, and stop it when the request is cancelled."""

import json
import math
import os
import re
import statistics
import subprocess
import sys
from collections.abc import Awaitable
from collections.abc import Callable
from importlib.metadata import version
from typing import Any

import anyio
import anyio.abc

from . import cutting
from . import labels
from .job import MM_PER_UNIT
from .job import Job
from .job import JobError
from .job import Placed
from .job import Ring
from .job import Sheet
from .job import turned
from .models import CuttingCheck
from .models import Finding

TIDY_KINDS_PER_SECOND = (
    10  # with more kinds than this, the search needs the whole time to place the parts at all
)
STRICT_NEEDS_UPDATE = (
    f"Strict order needs a newer compas_nest than the installed {version('compas_nest')}: update it, "
    "or use input_order loose, where a later part may still fill a gap on an earlier sheet."
)
MAX_FINDINGS = 50
GRACE = 15.0  # seconds after the time limit until the process is ended
Progress = Callable[[float, float], Awaitable[None]]

_one_at_a_time = anyio.Semaphore(1)  # so that the thread limit holds for the whole server


def order_name(input_order: bool | str) -> str:
    """off, loose or strict. It was true or false before there were three choices."""
    return input_order if isinstance(input_order, str) else "loose" if input_order else "off"


def sheets_follow_order(placed: list[Placed]) -> bool:
    """No part is on an earlier sheet than a part before it."""
    sheets = [p.sheet for p in sorted(placed, key=lambda p: (p.part, p.sheet))]

    return sheets == sorted(sheets)


def why_not(solver: str, job: Job, input_order: str = "off") -> str | None:
    """Why a solver cannot take this job, or None."""

    if solver == "collision" and input_order != "off":
        return "the collision solver does not keep the input order"

    return None


async def solve(
    job: Job,
    solver: str,
    seconds: float,
    threads: int,
    input_order: str = "off",
    progress: Progress | None = None,
    seed: int | None = None,
    use_holes: bool = True,
) -> list[Placed]:
    """Nest with one engine. Copies without a place are not in the result."""
    # the spacing holds for the real curves, not only for the polylines the engine sees
    extra = job.curve_tolerance
    data = {
        "solver": solver,
        "spacing": job.spacing + 2 * extra if job.spacing > 0 else 0.0,
        "margin": job.sheet_margin + extra if job.sheet_margin > 0 else 0.0,
        "kerf": job.kerf,
        "seconds": seconds,
        "threads": threads,
        "input_order": input_order,
        "seed": seed,
        "use_holes": use_holes,
        "tidy": solver != "nfp"
        or len(job.parts)
        <= TIDY_KINDS_PER_SECOND * seconds,  # nfp takes time from its search for it
    }

    return await _run(job, data, seconds, threads, progress)


async def pack(job: Job, columns: int, gap: float, max_width: float | None) -> list[Placed]:
    data = {"solver": "pack", "columns": columns, "gap": gap, "max_width": max_width}
    return await _run(job, data, 30.0, 1, None)


async def cut_lines(job: Job, placed: list[Placed], tolerance: float | None) -> cutting.CutLines:
    """The lines to cut for parts that touch, every shared edge once."""
    scale = MM_PER_UNIT.get(job.units, 1.0)
    found = cutting.rings(job, placed)
    data = {
        "solver": "cut_lines",
        "rings": [
            [[(x * scale, y * scale) for x, y in r] for r in here] for here in found.values()
        ],
        "tolerance": tolerance * scale if tolerance else None,
        "kerf": job.kerf * scale,
    }
    async with _one_at_a_time:
        answer = await _process(json.dumps(data), 60.0, 1, None)

    if "error" in answer:
        raise JobError(f"No cutting lines: {answer['error']}. Nest without cut_shared_once.")

    def back(lines: list[Ring]) -> list[Ring]:
        return [[(x / scale, y / scale) for x, y in line] for line in lines]

    cut = cutting.CutLines()

    for sheet, one in zip(found, answer["sheets"], strict=True):
        before, after, starts, used = one["report"]
        cut.lines[sheet], cut.shared[sheet] = back(one["lines"]), back(one["shared"])
        cut.length_before += before / scale
        cut.length_after += after / scale
        cut.starts_before += starts
        cut.tolerance = max(cut.tolerance, used / scale)

    return cut


async def label(job: Job, placed: list[Placed], kind: str) -> labels.Labels:
    """A place for the name or number of every placed copy."""
    scale = MM_PER_UNIT.get(job.units, 1.0)

    def ring(points: Ring) -> Ring:
        return [(x * scale, y * scale) for x, y in points]

    texts = labels.texts(job, placed, kind)
    middle = math.sqrt(statistics.median(job.parts[p.part].polygon().area for p in placed)) * scale
    data = {
        "solver": "labels",
        "shown_height": 0.2
        * middle,  # to be read on a picture of the whole sheet; parts with less room get a smaller text
        "parts": [
            {
                "outline": ring(p.outline),
                "holes": [ring(h) for h in p.holes],
                "marks": [ring(m) for m in p.marks],
            }
            for p in job.parts
        ],
        "placements": [
            (p.part, p.sheet, p.x * scale, p.y * scale, math.radians(p.angle), text)
            for p, text in zip(placed, texts, strict=True)
        ],
    }
    async with _one_at_a_time:
        answer = await _process(json.dumps(data), 60.0, 1, None)

    if "error" in answer:
        raise JobError(f"No labels: {answer['error']}. Nest with labels none.")

    out = labels.Labels(unknown=answer["unknown"])

    for found, wanted in ((answer["labels"], out.placed), (answer["shown"], out.shown)):
        for i, x, y, angle, height, strokes in found:
            p = placed[i]
            lines = [[(u / scale, v / scale) for u, v in line] for line in strokes]
            wanted.append(
                labels.Label(
                    p.part,
                    p.copy,
                    p.sheet,
                    texts[i],
                    x / scale,
                    y / scale,
                    math.degrees(angle) % 360.0,
                    height / scale,
                    lines,
                )
            )

    done = {i for i, *_ in answer["labels"]}
    out.no_room = [text for i, text in enumerate(texts) if i not in done and text.strip()]

    return out


async def check_cuts(
    job: Job, placed: list[Placed], cut: cutting.CutLines | None = None
) -> CuttingCheck | None:
    """What would go wrong when the layout is cut, from the core. None with a compas_nest that does not have it."""
    counts = [sum(p.part == i for p in placed) for i in range(len(job.parts))]
    # the unit of the job, so that the sentences have it too
    data = {
        "solver": "check_cuts",
        "kerf": job.kerf,
        "names": [
            str(i) if p.name in ("", f"part {i}") else p.name for i, p in enumerate(job.parts, 1)
        ],
        "parts": [
            {
                "outline": p.outline,
                "holes": p.holes,
                "marks": p.marks,
                "copies": max(p.copies, n),
                "grain": p.grain,
                "not_opposite": p.not_opposite,
            }
            for p, n in zip(job.parts, counts, strict=True)
        ],
        "sheets": [{"outline": s.outline, "holes": s.holes, "grain": s.grain} for s in job.sheets],
        "placements": [(p.part, p.sheet, p.x, p.y, math.radians(p.angle)) for p in placed],
        "lines": [(sheet, line) for sheet, lines in cut.lines.items() for line in lines]
        if cut
        else [],
    }
    async with _one_at_a_time:
        answer = await _process(json.dumps(data), 60.0, 1, None)

    if "error" in answer:
        raise JobError(f"The check before cutting failed: {answer['error']}.")

    if answer["findings"] is None:
        return None

    numbers: dict[int, list[int]] = {}

    for p in placed:
        numbers.setdefault(p.part, []).append(p.copy + 1)

    def copy(part: int, k: int) -> int | None:
        return numbers[part][k] if part in numbers and 0 <= k < len(numbers[part]) else None

    def one(number: int) -> int | None:
        return number + 1 if number >= 0 else None

    out = [
        Finding(
            kind=f["kind"],
            must_change=f["level"] == 1,
            text=f["text"],
            part=one(f["part_index"]),
            copy_number=copy(f["part_index"], f["copy_index"]),
            other_part=one(f["other_part"]),
            other_copy=copy(f["other_part"], f["other_copy"]),
            sheet=one(f["sheet_id"]),
            x=f["x"],
            y=f["y"],
            in_drawing=not f["placed"],
            amount=f["amount"],
        )
        for f in answer["findings"]
    ]

    return CuttingCheck(
        findings=out[:MAX_FINDINGS],
        finding_count=len(out),
        must_change=sum(f.must_change for f in out),
        summary=answer["summary"],
    )


def _from_one(text: str) -> str:
    """A message of the solver, which counts parts from 0, with the part numbers of the answers here, which start at 1."""
    return re.sub(r"(?<=\b[Pp]art )\d+", lambda m: str(int(m[0]) + 1), text)


async def _run(
    job: Job, data: dict[str, Any], seconds: float, threads: int, progress: Progress | None
) -> list[Placed]:
    # Engines get millimetres, and parts with their corner at (0, 0), whatever the drawing uses
    scale = MM_PER_UNIT.get(job.units, 1.0)
    outlines = [turned(p.outline, p.turn) for p in job.parts]
    corners = [(min(x for x, _ in o), min(y for _, y in o)) for o in outlines]

    def ring(points: Ring, corner: tuple[float, float] = (0.0, 0.0)) -> Ring:
        return [((x - corner[0]) * scale, (y - corner[1]) * scale) for x, y in points]

    def sheet(s: Sheet) -> dict[str, Any]:
        return {"outline": ring(s.outline), "holes": [ring(h) for h in s.holes], "grain": s.grain}

    data["parts"] = [
        {
            "outline": ring(o, c),
            "holes": [ring(turned(h, p.turn), c) for h in p.holes],
            "copies": p.copies,
            "rotations": p.rotations,
            "grain": None if p.grain is None else p.grain + p.turn,
            "not_opposite": p.not_opposite,
        }
        for p, o, c in zip(job.parts, outlines, corners, strict=True)
    ]
    given = sum(not s.added for s in job.sheets)
    used = [i for i, s in enumerate(job.sheets[:given]) if not s.too_small]
    data["sheets"] = [
        sheet(job.sheets[i]) | {"count": 0 if job.sheets[i].as_needed else 1} for i in used
    ]

    for key in ("spacing", "margin", "gap", "max_width", "kerf"):
        if data.get(key) is not None:
            data[key] *= scale

    async with _one_at_a_time:
        answer = await _process(json.dumps(data), seconds, threads, progress)

    if "error" in answer:
        text = _from_one(answer["error"]).rstrip(".")

        if answer.get("expected"):
            raise JobError(f"The solver cannot use this input: {text}.")

        raise JobError(f"The solver failed: {text}. Try another solver.")

    job.notes.extend(
        note for note in map(_from_one, answer.get("notes", [])) if note not in job.notes
    )
    placed: list[Placed] = []
    copies: dict[int, int] = {}

    for part, sheet_index, tx, ty, angle in answer["placements"]:
        copy = copies.get(part, 0)
        copies[part] = copy + 1

        if sheet_index < 0:
            continue

        sheet_index = (
            used[sheet_index] if sheet_index < len(used) else given + sheet_index - len(used)
        )
        c, s = math.cos(angle), math.sin(angle)
        cx, cy = corners[part]
        x, y = tx / scale - (c * cx - s * cy), ty / scale - (s * cx + c * cy)
        placed.append(
            Placed(
                part, copy, sheet_index, x, y, (math.degrees(angle) + job.parts[part].turn) % 360.0
            )
        )

    job.add_sheets(max((p.sheet for p in placed), default=-1) + 1)

    return placed


async def _process(
    line: str, seconds: float, threads: int, progress: Progress | None
) -> dict[str, Any]:
    env = os.environ | {
        "NFP_THREADS": str(threads),
        "NP_WORKERS": str(threads),
        "NP_STARTS_WORKERS": str(threads),
        "NP_FM3_THREADS": str(threads),
        "OMP_NUM_THREADS": str(threads),
        "OPENBLAS_NUM_THREADS": "1",
        "PYTHONIOENCODING": "utf-8",
    }
    # -P: do not import from the current folder, which may be anybody's
    command = [sys.executable, "-P", "-m", "opennest_mcp.worker"]
    flags = {"creationflags": subprocess.CREATE_NO_WINDOW} if sys.platform == "win32" else {}
    process = await anyio.open_process(
        command,
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        env=env,
        **flags,
    )
    assert process.stdin and process.stdout and process.stderr
    out, tail = bytearray(), bytearray()

    async def read_errors(stream: anyio.abc.ByteReceiveStream) -> None:
        async for chunk in stream:
            tail.extend(chunk)
            del tail[:-2000]

    async def watch() -> None:
        started = anyio.current_time()

        while True:
            await anyio.sleep(1.0)
            passed = anyio.current_time() - started

            if progress:
                await progress(min(passed, seconds), seconds)

            if passed > seconds + 5.0:
                break

        await process.stdin.send(b"cancel\n")  # the engine is late: ask for the best layout so far

    timed_out = False

    try:
        with anyio.move_on_after(seconds + GRACE) as scope:
            async with anyio.create_task_group() as tasks:
                tasks.start_soon(read_errors, process.stderr)
                tasks.start_soon(watch)

                try:
                    await process.stdin.send(line.encode() + b"\n")
                    async for chunk in process.stdout:
                        out.extend(chunk)
                except (anyio.BrokenResourceError, anyio.ClosedResourceError):
                    pass  # it has ended early, see below

                tasks.cancel_scope.cancel()

        timed_out = scope.cancelled_caught
    finally:
        with anyio.CancelScope(shield=True):
            if process.returncode is None:
                process.kill()

            code = await process.wait()
            await process.aclose()

    if timed_out:
        raise JobError(
            f"The solver did not stop within {seconds + GRACE:.0f} seconds and was ended. Use fewer or simpler parts, or another solver."
        )

    try:
        return json.loads(out)
    except ValueError:
        text = tail.decode("utf-8", "replace").strip().splitlines()
        return {"error": f"the process ended with code {code}" + (f" ({text[-1]})" if text else "")}
