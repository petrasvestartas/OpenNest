"""Shared edges cut once, through a real client and in every file format."""

import json
import xml.etree.ElementTree as ElementTree
from collections import Counter

import ezdxf
import pytest
from helpers import placed_polygons
from shapely import affinity
from shapely.geometry import LineString
from shapely.ops import unary_union
from test_server import call
from test_server import connect
from test_server import error
from test_server import pictures

from opennest_mcp import cutting
from opennest_mcp.job import Job
from opennest_mcp.job import JobError
from opennest_mcp.job import Part
from opennest_mcp.job import Placed
from opennest_mcp.job import Sheet
from opennest_mcp.job import rectangle

pytestmark = pytest.mark.anyio
FRAME = {
    "name": "frame",
    "width": 300,
    "height": 300,
    "copies": 2,
    "holes": [[[50, 50], [250, 50], [250, 250], [50, 250]]],
}
PARTS = [
    {"name": "panel", "width": 300, "height": 200, "copies": 8},
    {"name": "strip", "width": 200, "height": 100, "copies": 10},
    {"name": "gusset", "outline": [[0, 0], [200, 0], [0, 200]], "copies": 8},
    FRAME,
]
JOB = {
    "parts": PARTS,
    "sheets": [{"width": 1200, "height": 800, "count": 3}],
    "units": "mm",
    "rotations": 4,
    "time_limit": 5,
    "cut_shared_once": True,
}


def dxf_lines(path) -> dict[str, list[LineString]]:
    out: dict[str, list[LineString]] = {}

    for e in ezdxf.readfile(path).modelspace():
        points = [(x, y) for x, y, *_ in e.get_points()]
        out.setdefault(e.dxf.layer, []).append(
            LineString(points + points[:1] if e.closed else points)
        )

    return out


def svg_lengths(path) -> dict[str, float]:
    out: dict[str, float] = {}

    for group in ElementTree.parse(path).getroot().iter("{http://www.w3.org/2000/svg}g"):
        for item in group:
            words = item.get("d").replace("M", "").split()
            points = [tuple(map(float, w.split(","))) for w in words if w != "Z"]
            out[group.get("id")] = (
                out.get(group.get("id"), 0)
                + LineString(points + points[:1] if "Z" in words else points).length
            )

    return out


@pytest.mark.parametrize("solver", ["auto", "nfp", "collision", "constructive"])
async def test_every_line_once(tmp_path, solver):
    files = [str(tmp_path / f"a.{kind}") for kind in ("dxf", "svg", "pb", "json", "png")]
    async with connect() as client:
        result = await call(client, "nest", JOB | {"solver": solver, "output_files": files})
        data = result.structured_content
        cut = data["cut"]
        assert (
            data["placed"] == 28
            and data["check"]["ok"]
            and data["files"] == files
            and len(pictures(result)) == 1
        )
        assert solver != "auto" or data["solver"] == "nfp"
        assert cut["length_before"] == pytest.approx(
            8 * 1000 + 10 * 600 + 8 * (400 + 200 * 2**0.5) + 2 * (1200 + 800), abs=0.01
        )
        assert cut["starts_before"] == 30 and cut["tolerance"] > 0
        assert cut["saved_percent"] == pytest.approx(
            100 * (1 - cut["length_after"] / cut["length_before"]), abs=0.06
        )

        if solver in ("auto", "nfp"):
            assert cut["saved_percent"] > 20 and cut["starts_after"] < 30

        text = result.content[0].text
        assert "kerf" in text and "loose" in text and "saved" in text

        lines = dxf_lines(files[0])
        assert (
            set(lines) == {"SHEET", "CUT_LINES"} and len(lines["CUT_LINES"]) == cut["starts_after"]
        )
        total = sum(line.length for line in lines["CUT_LINES"])
        assert total == pytest.approx(cut["length_after"], abs=0.01)
        assert unary_union(lines["CUT_LINES"]).length == pytest.approx(
            total, rel=1e-6
        )  # nothing lies on top of something else
        # all outlines and holes are cut, and nothing else
        offset, outlines = 0.0, []

        for _, shapes in sorted(placed_polygons(PARTS, data).items()):
            outlines += [affinity.translate(s, offset, 0).boundary for s in shapes]
            offset += 1200 * 1.1

        near = unary_union(lines["CUT_LINES"]).buffer(0.1)
        assert unary_union(outlines).difference(near).length < 0.01
        assert (
            unary_union(lines["CUT_LINES"]).difference(unary_union(outlines).buffer(0.1)).length
            < 0.01
        )

        svg = svg_lengths(files[1])
        assert set(svg) == {"SHEET", "CUT_LINES"} and svg["CUT_LINES"] == pytest.approx(
            total, rel=1e-6
        )
        stored = json.loads((tmp_path / "a.json").read_text())["cut_lines"]
        assert len(stored) == cut["starts_after"] and sum(
            LineString(c["points"]).length for c in stored
        ) == pytest.approx(total, rel=1e-6)

        for file in files[2:4]:  # these have the single parts
            checked = (await call(client, "validate_layout", {"file": file})).structured_content
            assert (
                checked["check"]["ok"]
                and checked["parts"] == 28
                and checked["sheets"] == data["sheets_used"]
            )

        for file in files[:2]:
            for tool in ("validate_layout", "inspect_parts"):
                message = await error(client, tool, {"file": file})
                assert "CUT_LINES" in message and ".json" in message


async def test_known_saving_in_inches(tmp_path):
    """Four squares that fill a sheet: 16 sides become 12."""
    file = str(tmp_path / "a.dxf")
    async with connect() as client:
        job = {
            "parts": [{"width": 4, "height": 4, "copies": 4}],
            "sheets": [{"width": 8, "height": 8}],
            "units": "in",
            "rotations": 4,
            "solver": "nfp",
            "time_limit": 2,
        }
        data = (
            await call(client, "nest", job | {"cut_shared_once": True, "output_files": [file]})
        ).structured_content
        assert data["placed"] == 4
        assert (
            data["cut"]["length_before"],
            data["cut"]["length_after"],
            data["cut"]["saved_percent"],
        ) == (64, 48, 25)
        assert sum(line.length for line in dxf_lines(file)["CUT_LINES"]) == pytest.approx(48)
        plain = str(tmp_path / "b.dxf")  # without the option all stays as it was
        data = (await call(client, "nest", job | {"output_files": [plain]})).structured_content
        assert data["cut"] is None and sum(
            line.length for line in dxf_lines(plain)["CUT"]
        ) == pytest.approx(64)


async def test_drawing_with_holes_and_engraving(tmp_path, bracket_dxf):
    """Holes come before the outline around them, engraving stays on its own layer."""
    file = tmp_path / "a.dxf"
    async with connect() as client:
        job = {
            "file": str(bracket_dxf),
            "file_options": {"copies": 3},
            "sheets": [{"width": 1000, "height": 1000, "count": 3}],
            "rotations": 4,
            "time_limit": 3,
        }
        result = await call(
            client, "nest", job | {"cut_shared_once": True, "output_files": [str(file)]}
        )
        plain = tmp_path / "b.dxf"
        await call(client, "nest", job | {"output_files": [str(plain)]})
    counts = Counter({layer: len(lines) for layer, lines in dxf_lines(file).items()})
    before = {layer: len(lines) for layer, lines in dxf_lines(plain).items()}
    assert (
        "CUT" not in counts and "HOLES" not in counts and counts["MARKS"] == before.get("MARKS", 0)
    )
    assert result.structured_content["cut"]["starts_before"] == before["CUT"] + before["HOLES"]


async def test_mistakes(tmp_path):
    async with connect() as client:
        message = await error(client, "nest", JOB | {"spacing": 2})
        assert (
            "spacing is 2" in message and "Set spacing to 0" in message and "compensate" in message
        )
        assert "only together with cut_shared_once" in await error(
            client, "nest", {**JOB, "cut_shared_once": False, "cut_tolerance": 0.5}
        )
        assert "at most 2" in await error(client, "nest", JOB | {"cut_tolerance": 5})
        await error(client, "nest", JOB | {"cut_tolerance": 0})


def test_spacing_is_the_reason():
    job = Job([Part(rectangle(10, 10))], [Sheet(rectangle(50, 50))], spacing=1.5)

    with pytest.raises(JobError, match="spacing is 1.5"):
        cutting.refuse(job, None)


def test_the_check_finds_damaged_lines():
    job = Job([Part(rectangle(100, 100), copies=2)], [Sheet(rectangle(200, 100))])
    placed = [Placed(0, 0, 0, 0, 0, 0), Placed(0, 1, 0, 100, 0, 0)]
    around = [(100.0, 0.0), (0.0, 0.0), (0.0, 100.0), (200.0, 100.0), (200.0, 0.0), (100.0, 0.0)]
    outlines = cutting.rings(job, placed)

    def missing(*lines):
        return cutting.missing(outlines, cutting.CutLines(lines={0: list(lines)}), 0.001)

    assert missing(around, [(100.0, 0.0), (100.0, 100.0)]) == pytest.approx(0, abs=0.01)
    assert missing(around) == pytest.approx(100, abs=0.1)  # the side in the middle
    assert (
        missing(around, [(101.0, 0.0), (101.0, 100.0)]) > 190
    )  # the lost side, and a line where nothing is
