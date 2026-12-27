"""The server as a client sees it: a real MCP client over stdio."""

import base64
import json
import math
import os
import subprocess
import sys
import time
from contextlib import asynccontextmanager
from pathlib import Path

import anyio
import pytest
from helpers import L_SHAPE
from helpers import PARTS
from helpers import SHEETS
from helpers import assert_good
from mcp import Client
from mcp import MCPError
from mcp import StdioServerParameters

from opennest_mcp import engine
from opennest_mcp.job import Placed

pytestmark = pytest.mark.anyio
MARK = f"OPENNEST_TEST_RUN={os.getpid()}"  # in the environment of every process started here
JOB = {
    "parts": PARTS,
    "sheets": SHEETS,
    "spacing": 3,
    "sheet_margin": 5,
    "units": "mm",
    "time_limit": 4,
}
# 200 different wavy parts keep every solver busy for longer than the tests wait
HEAVY = {
    "parts": [
        {
            "outline": [
                [0, 0],
                [90 + k % 7, 5],
                [60, 20 + k % 11],
                [95, 60],
                [40, 45 + k % 5],
                [5, 80 + k % 13],
                [20, 30],
            ],
            "copies": 2,
        }
        for k in range(200)
    ],
    "sheets": [{"width": 600, "height": 600, "count": 20}],
    "spacing": 1,
}


@asynccontextmanager
async def connect(cwd=None):
    async with Client(
        StdioServerParameters(
            command=sys.executable,
            args=["-m", "opennest_mcp"],
            cwd=cwd,
            env=dict([MARK.split("=")]),
        )
    ) as client:
        yield client


async def call(client, name, arguments, **options):
    result = await client.call_tool(name, arguments, **options)
    assert not result.is_error, result.content[0].text

    return result


async def error(client, name, arguments) -> str:
    result = await client.call_tool(name, arguments)
    assert result.is_error and result.structured_content is None

    return result.content[0].text


def pictures(result) -> list[bytes]:
    return [
        base64.b64decode(c.data)
        for c in result.content
        if c.type == "image" and c.mime_type == "image/png"
    ]


async def wait_for_workers(running: bool, seconds: float = 20) -> None:
    if sys.platform != "linux":
        return await anyio.sleep(1)

    with anyio.fail_after(seconds):
        while bool(workers()) != running:
            await anyio.sleep(0.05)


def parent(pid: int) -> int:
    return int(Path(f"/proc/{pid}/stat").read_text().rsplit(")", 1)[1].split()[1])


def workers() -> list[int]:
    """Solver processes started by this test run (Linux only). Others on the computer do not count."""
    found = []

    for path in Path("/proc").glob("[0-9]*/cmdline"):
        try:
            if (
                b"opennest_mcp.worker" in path.read_bytes()
                and MARK.encode() in path.with_name("environ").read_bytes()
            ):
                found.append(int(path.parent.name))
        except OSError:
            pass

    return found


async def test_tools_resource_prompt():
    async with connect() as client:
        tools = {t.name: t for t in (await client.list_tools()).tools}
        assert set(tools) == {
            "inspect_parts",
            "nest",
            "compare_solvers",
            "pack_rows",
            "validate_layout",
        }

        for name, tool in tools.items():
            writes = name in ("nest", "pack_rows")
            assert (
                tool.annotations.read_only_hint is not writes
                and tool.annotations.open_world_hint is False
            )
            assert tool.annotations.destructive_hint is writes
            assert tool.title and tool.output_schema
            assert ("output_files" in tool.input_schema["properties"]) is writes
            assert all("description" in p for p in tool.input_schema["properties"].values())

        guide = await client.read_resource("opennest://guide")
        assert "constructive" in guide.contents[0].text
        prompt = await client.get_prompt(
            "nest_this_file", {"file": "/tmp/a.dxf", "sheet": "1000 x 500 mm"}
        )
        assert "/tmp/a.dxf" in prompt.messages[0].content.text


@pytest.mark.parametrize("solver", ["auto", "nfp", "collision", "constructive"])
async def test_nest(solver):
    async with connect() as client:
        result = await call(client, "nest", JOB | {"solver": solver})
        data = result.structured_content
        assert_good(PARTS, data, 1000, 500, 3, 5)
        assert data["placed"] == data["total"] == 18 and data["check"]["ok"]
        assert data["seconds"] < 12
        assert pictures(result)[0].startswith(b"\x89PNG")
        assert "Check passed" in result.content[0].text


async def test_input_order_and_reasons():
    parts = [
        {"width": 300, "height": 200, "copies": 2, "name": "first"},
        {"width": 100, "height": 100, "copies": 20, "name": "second"},
        {"width": 2000, "height": 10},
    ]
    async with connect() as client:
        job = {
            "parts": parts,
            "sheets": [{"width": 500, "height": 400, "count": 1}],
            "time_limit": 3,
            "input_order": True,
            "picture": False,
        }
        result = await call(client, "nest", job)
        data = result.structured_content
        assert data["solver"] == "nfp" and not pictures(result) and data["placed"] > 2
        reasons = {n["part"]: n["reason"] for n in data["not_placed"]}
        assert "Too large" in reasons[3] and "2000" in reasons[3] and "No room left" in reasons[2]
        assert "input order" in await error(client, "nest", job | {"solver": "collision"})

        for order in ("off", "loose"):
            assert (await call(client, "nest", job | {"input_order": order})).structured_content[
                "placed"
            ] > 2


@pytest.mark.parametrize("solver", ["nfp", "collision", "constructive"])
async def test_empty_holes_and_seed(solver):
    """The frame fills the sheet, so the small part fits only into its hole."""
    frame = {"width": 200, "height": 200, "holes": [[[20, 20], [180, 20], [180, 180], [20, 180]]]}
    job = {
        "parts": [frame, {"width": 90, "height": 60}],
        "sheets": [{"width": 210, "height": 210, "count": 1}],
        "time_limit": 2,
        "solver": solver,
        "seed": 7,
        "picture": False,
    }
    async with connect() as client:
        for holes, placed in ((True, 2), (False, 1)):
            data = (await call(client, "nest", job | {"use_holes": holes})).structured_content
            assert data["placed"] == placed and data["check"]["ok"]

        assert "greater than or equal to 0" in await error(client, "nest", job | {"seed": -1})


@pytest.mark.parametrize("solver", ["nfp", "constructive"])
async def test_three_orders(solver):
    sizes = [
        (560, 130),
        (340, 340),
        (480, 300),
        (560, 400),
        (300, 240),
        (100, 100),
        (420, 170),
        (480, 300),
        (230, 160),
    ]
    job = {
        "parts": [{"width": w, "height": h} for w, h in sizes],
        "sheets": [{"width": 1000, "height": 570, "count": 6}],
        "spacing": 5,
        "time_limit": 3,
        "solver": solver,
    }
    async with connect() as client:
        for order in ("loose", "strict"):
            data = (
                await call(client, "nest", job | {"input_order": order, "picture": False})
            ).structured_content
            assert data["placed"] == 9 and data["check"]["ok"]
            sheets = [p["sheet"] for p in sorted(data["placements"], key=lambda p: p["part"])]
            assert (sheets == sorted(sheets)) is (order == "strict")


def test_strict_order_is_checked():
    """An older compas_nest takes strict for loose. Sheets that fall along the order must not pass as strict."""

    def layout_of(*places):
        return [Placed(part=part, copy=0, sheet=sheet, x=0, y=0, angle=0) for part, sheet in places]

    assert (
        engine.order_name(True) == "loose"
        and engine.order_name(False) == "off"
        and engine.order_name("strict") == "strict"
    )
    assert engine.sheets_follow_order(layout_of((0, 0), (0, 1), (1, 1), (2, 2)))
    assert engine.sheets_follow_order(
        layout_of((0, 1), (0, 0), (1, 1))
    )  # copies of one part are equal
    assert not engine.sheets_follow_order(layout_of((0, 0), (1, 1), (2, 0)))


@pytest.mark.parametrize("solver", ["nfp", "collision", "constructive"])
async def test_sheets_fill_in_the_order_given(solver):
    """A leftover given first is used up, given last it is only used if needed. The description of `sheets` says so."""
    small, large = {"width": 300, "height": 220}, {"width": 1000, "height": 500}
    job = {
        "parts": [{"width": 200, "height": 100, "copies": 6}],
        "spacing": 2,
        "solver": solver,
        "time_limit": 3,
        "picture": False,
    }
    async with connect() as client:
        first = (await call(client, "nest", job | {"sheets": [small, large]})).structured_content
        assert [(s["sheet"], s["width"]) for s in first["sheets"]] == [
            (1, 300),
            (2, 1000),
        ] and first["placed"] == 6
        last = (await call(client, "nest", job | {"sheets": [large, small]})).structured_content
        assert [s["width"] for s in last["sheets"]] == [1000] and last["placed"] == 6
        tools = {t.name: t for t in (await client.list_tools()).tools}
        assert (
            "in the order given"
            in tools["nest"].input_schema["properties"]["sheets"]["description"]
        )


@pytest.mark.parametrize("units, factor", [("mm", 1.0), ("in", 1 / 25.4), ("m", 0.001)])
async def test_files_in_and_out(tmp_path, bracket_dxf, units, factor):
    """A millimetre drawing nested in another unit, written to every format, and checked again from each file."""
    async with connect() as client:
        seen = (await call(client, "inspect_parts", {"file": str(bracket_dxf)})).structured_content
        assert seen["units"] == "mm" and seen["part_count"] == 4 and seen["ready"]
        assert (
            seen["layers"]["holes"] == 2
            and sum(seen["layers"].values()) == 6
            and any("1 on layer engrave" in n for n in seen["notes"])
        )
        files = [str(tmp_path / f"out.{e}") for e in ("dxf", "svg", "pb", "json", "png")]
        job = {
            "file": str(bracket_dxf),
            "file_options": {
                "copies": 2,
                "part_settings": [{"part": 1, "copies": 3, "rotations": 2}],
            },
            "sheets": [{"width": 400 * factor, "height": 300 * factor, "count": 4}],
            "spacing": 2 * factor,
            "units": units,
            "time_limit": 3,
            "output_files": files,
        }
        data = (await call(client, "nest", job)).structured_content
        assert (
            data["placed"] == data["total"] == 9 and data["check"]["ok"] and data["files"] == files
        )

        for path in files[:4]:
            checked = (
                await call(
                    client,
                    "validate_layout",
                    {
                        "file": path,
                        "units": units,
                        "spacing": 2 * factor,
                        "sheet_margin": 2 * factor,
                    },
                )
            ).structured_content
            assert checked["check"]["ok"], (path, checked)
            assert checked["parts"] == 9 and checked["sheets"] == data["sheets_used"]
            wide = (
                await call(
                    client,
                    "validate_layout",
                    {"file": path, "units": units, "spacing": 40 * factor},
                )
            ).structured_content
            assert not wide["check"]["ok"]

        assert Path(files[4]).read_bytes().startswith(b"\x89PNG")
        assert "exists" in await error(client, "nest", job)
        await call(client, "nest", job | {"overwrite": True})


async def test_answer_says_what_the_svg_is(tmp_path):
    async with connect() as client:
        for name, extra, kind in (
            ("a", {}, "picture to look at"),
            ("b", {"svg_style": "cut"}, "drawing to cut"),
            ("c", {"output_files": ["c.pb", "c.svg"]}, "drawing to cut"),
        ):
            files = [str(tmp_path / f) for f in extra.pop("output_files", [f"{name}.pb"])]
            data = (
                await call(client, "nest", JOB | {"time_limit": 1, "output_files": files} | extra)
            ).structured_content
            svg = tmp_path / f"{name}.svg"
            assert data["files"] == [str(tmp_path / f"{name}.pb"), str(svg)]
            assert any(n.startswith(svg.name) and kind in n for n in data["notes"])
            assert (b'width="100%"' in svg.read_bytes()) == (kind != "drawing to cut")

        path = str(tmp_path / "d.svg")
        await call(
            client,
            "nest",
            JOB
            | {
                "time_limit": 1,
                "output_files": [path],
                "svg_style": "picture",
                "labels": "numbers",
            },
        )
        assert b'id="MARKS"' in Path(path).read_bytes()
        assert "only to look at" in await error(client, "validate_layout", {"file": path})


@pytest.mark.parametrize("solver", ["auto", "nfp", "collision", "constructive"])
async def test_as_many_sheets_as_needed(solver, tmp_path):
    """Without count no part is left over; a number is a limit; an offcut with count 1 is used once."""
    parts = [{"width": 90, "height": 60, "copies": 7}, {"width": 50, "height": 50, "copies": 6}]
    job = {
        "parts": parts,
        "solver": solver,
        "spacing": 2,
        "units": "mm",
        "time_limit": 3,
        "picture": False,
    }
    async with connect() as client:
        path = str(tmp_path / "a.dxf")
        result = await call(
            client,
            "nest",
            job
            | {
                "sheets": [{"width": 100, "height": 70, "count": 1}, {"width": 110, "height": 140}],
                "output_files": [path],
            },
        )
        data = result.structured_content
        assert (
            data["placed"] == 13
            and not data["not_placed"]
            and data["check"]["ok"]
            and data["sheets_used"] > 3
        )
        assert f"on {data['sheets_used']} sheet(s)" in result.content[0].text
        checked = (
            await call(client, "validate_layout", {"file": path, "spacing": 2})
        ).structured_content
        assert (
            checked["check"]["ok"]
            and checked["parts"] == 13
            and checked["sheets"] == data["sheets_used"]
        )
        few = (
            await call(
                client, "nest", job | {"sheets": [{"width": 110, "height": 140, "count": 2}]}
            )
        ).structured_content
        assert few["sheets_used"] == 2 and "count" in few["not_placed"][0]["reason"]


async def test_check_of_placements_adds_sheets():
    job = {
        "parts": [{"width": 90, "height": 60}],
        "placements": [{"part": 1, "sheet": 5, "x": 0, "y": 0, "angle": 0}],
        "units": "mm",
    }
    async with connect() as client:
        assert (
            await call(
                client, "validate_layout", job | {"sheets": [{"width": 100, "height": 70}] * 3}
            )
        ).structured_content["check"]["ok"]
        assert "there are" in await error(
            client, "validate_layout", job | {"sheets": [{"width": 100, "height": 70, "count": 2}]}
        )
        job["placements"][0]["sheet"] = 10**9
        assert "there are" in await error(
            client, "validate_layout", job | {"sheets": [{"width": 100, "height": 70}]}
        )


async def test_result_can_be_nested_again(tmp_path):
    async with connect() as client:
        for ending in ("dxf", "pb"):
            path = str(tmp_path / f"a.{ending}")
            await call(client, "nest", JOB | {"output_files": [path], "time_limit": 2})
            again = (
                await call(client, "nest", {"file": path, "spacing": 3, "time_limit": 2})
            ).structured_content
            assert again["total"] == 18 and again["placed"] > 10


async def test_compare_and_pack(tmp_path):
    async with connect() as client:
        result = await call(client, "compare_solvers", JOB | {"time_limit": 9})
        table = {r["solver"]: r for r in result.structured_content["table"]}
        assert result.structured_content["best"] in table and all(
            r["valid"] and r["placed"] == 18 for r in table.values()
        )
        assert len(pictures(result)) == 1
        other = JOB | {
            "time_limit": 6,
            "sheets": [
                {"outline": [[0, 0], [900, 0], [900, 400], [450, 600], [0, 400]], "count": 2}
            ],
        }
        table = {
            r["solver"]: r
            for r in (await call(client, "compare_solvers", other)).structured_content["table"]
        }
        assert set(table) == {"nfp", "collision", "constructive"} and all(
            r["valid"] and r["placed"] == 18 for r in table.values()
        )

        path = str(tmp_path / "rows.svg")
        rows = (
            await call(
                client,
                "pack_rows",
                {"parts": PARTS, "columns": 6, "gap": 10, "output_files": [path]},
            )
        ).structured_content
        assert (
            rows["placed"] == 18
            and rows["files"] == [path]
            and all(p["angle"] == 0 for p in rows["placements"])
        )
        assert (
            await call(client, "validate_layout", {"file": path, "spacing": 9.9})
        ).structured_content["check"]["ok"]


async def test_turn_for_grain(bracket_dxf):
    """A part drawn upright must lie along x: turned by 90 degrees, then only half turns."""
    async with connect() as client:
        parts = [
            {"width": 100, "height": 300, "copies": 4, "turn": 90, "rotations": 2},
            {"outline": L_SHAPE, "copies": 2, "turn": 90, "rotations": 1},
        ]

        for solver in ("nfp", "collision", "constructive"):
            result = await call(
                client,
                "nest",
                {
                    "parts": parts,
                    "sheets": SHEETS,
                    "solver": solver,
                    "spacing": 2,
                    "time_limit": 2,
                    "picture": False,
                },
            )
            data = result.structured_content
            assert data["placed"] == 6 and data["check"]["ok"]
            assert {round(p["angle"]) for p in data["placements"] if p["part"] == 1} <= {90, 270}
            assert {round(p["angle"]) for p in data["placements"] if p["part"] == 2} == {90}
            assert_good([{**p, "rotations": 4} for p in parts], data, 1000, 500, 2, 2)

        turned = {
            "file": str(bracket_dxf),
            "file_options": {"part_settings": [{"part": 1, "turn": 90, "rotations": 1}]},
            "sheets": SHEETS,
            "time_limit": 1,
        }
        placed = (await call(client, "nest", turned)).structured_content["placements"]
        assert next(p for p in placed if p["part"] == 1)["angle"] == pytest.approx(90)


async def test_validate_placements():
    async with connect() as client:
        parts, sheets = [{"outline": L_SHAPE, "copies": 2}], [{"width": 400, "height": 400}]
        good = [
            {"part": 1, "sheet": 1, "x": 0, "y": 0},
            {"part": 1, "sheet": 1, "x": 390, "y": 310, "angle": 180},
        ]
        job = {"parts": parts, "sheets": sheets, "placements": good}
        assert (await call(client, "validate_layout", job)).structured_content["check"]["ok"]
        bad = [good[0], good[1] | {"x": 370, "y": 290}]
        checked = (
            await call(client, "validate_layout", job | {"placements": bad})
        ).structured_content["check"]
        assert [p["kind"] for p in checked["problems"]] == ["overlap"]


async def test_errors_say_what_to_change(tmp_path):
    broken = tmp_path / "open.svg"
    broken.write_text(
        '<svg xmlns="http://www.w3.org/2000/svg" width="90mm" height="90mm" viewBox="0 0 90 90"><path d="M0 0H50V50"/><rect x="60" width="20" height="20"/></svg>'
    )
    sheets = [{"width": 100, "height": 100}]
    async with connect(cwd=str(tmp_path)) as client:
        cases = [
            ({"sheets": sheets}, "Give either parts or file"),
            ({"parts": PARTS}, "There are no sheets"),
            ({"parts": [{"width": 5}], "sheets": sheets}, "both width and height"),
            ({"parts": [{"width": 5, "height": 5, "diameter": 3}], "sheets": sheets}, "one shape"),
            (
                {"parts": [{"outline": [[0, 0], [5, 5], [5, 0], [0, 5]]}], "sheets": sheets},
                "crossings",
            ),
            (
                {
                    "parts": [{"width": 9, "height": 9, "holes": [[[5, 5], [20, 5], [20, 8]]]}],
                    "sheets": sheets,
                },
                "holes of part 1",
            ),
            (
                {"parts": [{"width": 9, "height": 9, "copies": 2000}] * 2, "sheets": sheets},
                "limit is 3000",
            ),
            ({"parts": PARTS, "sheets": sheets, "sheet_margin": 60}, "leaves no room"),
            ({"file": "open.svg", "sheets": sheets}, "not an absolute path"),
            ({"file": str(tmp_path / "none.dxf"), "sheets": sheets}, "There is no file"),
            ({"file": str(broken), "sheets": sheets}, "Open outline"),
            ({"parts": PARTS, "sheets": sheets, "time_limit": 10_000}, "less than or equal to 600"),
            ({"parts": PARTS, "sheets": sheets, "threads": 99}, "less than or equal to 16"),
            ({"parts": PARTS, "sheets": sheets, "spacing": -1}, "greater than or equal to 0"),
            ({"parts": [{"width": 5, "heigth": 5}], "sheets": sheets}, "Extra inputs"),
            (
                {"parts": PARTS, "sheets": sheets, "output_files": [str(tmp_path / "a.txt")]},
                "must end in",
            ),
        ]

        for arguments, text in cases:
            assert text in await error(client, "nest", arguments), arguments

        seen = (await call(client, "inspect_parts", {"file": str(broken)})).structured_content
        assert not seen["ready"] and seen["problems"][0]["kind"] == "open"
        done = await call(
            client,
            "nest",
            {
                "file": str(broken),
                "sheets": sheets,
                "file_options": {"skip_broken": True},
                "time_limit": 1,
            },
        )
        assert done.structured_content["total"] == 1


async def test_too_small_sheet_is_not_used():
    sheets = [
        {"width": 30, "height": 30},
        {"width": 100, "height": 100, "count": 1},
        {"width": 300, "height": 39},
        {"width": 100, "height": 100},
    ]
    async with connect() as client:
        for solver in ("nfp", "collision", "constructive"):
            arguments = {
                "parts": [{"width": 50, "height": 50, "copies": 4}],
                "sheets": sheets,
                "sheet_margin": 20,
                "solver": solver,
                "time_limit": 2,
            }
            done = (await call(client, "nest", arguments)).structured_content
            assert done["placed"] == 4 and done["check"]["ok"]
            assert [s["sheet"] for s in done["sheets"]] == [2, 4, 5, 6]
            assert any("not used: sheet 1, 3." in note for note in done["notes"])


async def test_time_limit_holds():
    async with connect() as client:
        for solver in ("nfp", "collision", "constructive"):
            started = time.monotonic()
            seen = []

            async def progress(value, total, message, seen=seen):
                seen.append((value, total))

            data = (
                await call(
                    client,
                    "nest",
                    HEAVY | {"solver": solver, "time_limit": 4, "picture": False},
                    progress_callback=progress,
                )
            ).structured_content
            assert time.monotonic() - started < 4 + 12, solver
            assert data["check"]["ok"], (solver, data["check"])
            assert seen and all(value <= total == 4 for value, total in seen)
            assert len(data["placements"]) == min(200, data["placed"]) and data[
                "placements_left_out"
            ] == data["placed"] - len(data["placements"])


async def test_cancel_stops_the_solver():
    async with connect() as client:
        async with anyio.create_task_group() as tasks:
            tasks.start_soon(
                client.call_tool, "nest", HEAVY | {"solver": "collision", "time_limit": 120}
            )
            await wait_for_workers(True)
            await anyio.sleep(2)
            assert workers() or sys.platform != "linux", "it should still be running"
            tasks.cancel_scope.cancel()
        await wait_for_workers(False)
        started = time.monotonic()  # the next call does not wait for the old one
        await call(client, "nest", JOB | {"time_limit": 1, "solver": "nfp"})
        assert time.monotonic() - started < 10


@pytest.mark.skipif(sys.platform != "linux", reason="looks into /proc")
async def test_solver_ends_with_the_server():
    async def lost_call(client):
        with pytest.raises(MCPError):
            await client.call_tool("nest", HEAVY | {"solver": "nfp", "time_limit": 120})

    async with connect() as client:
        async with anyio.create_task_group() as tasks:
            tasks.start_soon(lost_call, client)
            await wait_for_workers(True)
            await anyio.sleep(2)
            os.kill(parent(workers()[0]), 9)
            await wait_for_workers(False)


async def test_threads():
    """The solver process does not use more threads than asked for."""

    if sys.platform != "linux":
        pytest.skip("looks into /proc")

    async with connect() as client:
        for solver in ("nfp", "collision", "constructive"):
            most, answers = 0.0, []

            async def nest(solver=solver, answers=answers):
                answers.append(
                    await client.call_tool(
                        "nest",
                        HEAVY | {"solver": solver, "time_limit": 5, "threads": 2, "picture": False},
                    )
                )

            async with anyio.create_task_group() as tasks:
                tasks.start_soon(nest)
                await wait_for_workers(True)
                await anyio.sleep(1)
                worker = workers()[0]

                def cpu(worker=worker):
                    fields = Path(f"/proc/{worker}/stat").read_text().rsplit(")", 1)[1].split()
                    return (int(fields[11]) + int(fields[12])) / os.sysconf("SC_CLK_TCK")

                try:
                    first = cpu()
                    await anyio.sleep(2)
                    most = (cpu() - first) / 2
                except FileNotFoundError:
                    most = math.inf  # the solver has ended too early, its answer below says why
            assert not answers[0].is_error and most < 2.3, (
                solver,
                most,
                answers[0].content[0].text,
            )


def test_nothing_but_the_protocol_on_stdout():
    """Raw run: every line on stdout is a JSON-RPC message, also while engines print."""
    messages = [
        {
            "jsonrpc": "2.0",
            "id": 1,
            "method": "initialize",
            "params": {
                "protocolVersion": "2025-06-18",
                "capabilities": {},
                "clientInfo": {"name": "t", "version": "1"},
            },
        },
        {"jsonrpc": "2.0", "method": "notifications/initialized"},
        {
            "jsonrpc": "2.0",
            "id": 2,
            "method": "tools/call",
            "params": {"name": "compare_solvers", "arguments": JOB | {"time_limit": 4}},
        },
    ]
    process = subprocess.Popen(
        [sys.executable, "-m", "opennest_mcp"],
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.DEVNULL,
        text=True,
    )

    for message in messages:
        process.stdin.write(json.dumps(message) + "\n")

    process.stdin.flush()
    lines = []

    while not lines or json.loads(lines[-1]).get("id") != 2:
        lines.append(process.stdout.readline())

    process.stdin.close()
    lines += process.stdout.readlines()
    process.wait(10)
    assert all(json.loads(line)["jsonrpc"] == "2.0" for line in lines)
    assert (
        json.loads(next(line for line in lines if '"id":2' in line.replace(" ", "")))["result"][
            "isError"
        ]
        is False
    )
