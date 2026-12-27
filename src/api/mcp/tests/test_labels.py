"""Names and numbers on nested parts, through a real client and in every file format."""

import json
import math

import pytest
from helpers import L_SHAPE
from helpers import SHEETS
from helpers import polygon
from shapely import affinity
from shapely.geometry import LineString
from shapely.geometry import MultiLineString
from test_cutting import dxf_lines
from test_cutting import svg_lengths
from test_server import call
from test_server import connect
from test_server import error
from test_server import pictures

from opennest_mcp import drawing

pytestmark = pytest.mark.anyio
PARTS = [
    {
        "name": "DOOR 80",
        "width": 300,
        "height": 200,
        "copies": 3,
    },  # letters and digits with closed strokes
    {"name": "ANGLE", "outline": [[x + 5000, y] for x, y in L_SHAPE], "copies": 2},
    {
        "name": "FRAME",
        "width": 200,
        "height": 200,
        "holes": [[[40, 40], [160, 40], [160, 160], [40, 160]]],
    },
    {"name": "PIN", "width": 120, "height": 2},
]
JOB = {"parts": PARTS, "sheets": SHEETS, "spacing": 3, "units": "mm", "time_limit": 2}


def texts(path) -> dict[tuple[int, int], dict]:
    return {(t["part"], t["copy_number"]): t for t in json.loads(path.read_text())["labels"]}


@pytest.mark.parametrize("solver", ["nfp", "collision", "constructive"])
@pytest.mark.parametrize("kind", ["names", "numbers"])
async def test_labels_in_every_file(tmp_path, solver, kind):
    files = [str(tmp_path / f"a.{e}") for e in ("dxf", "svg", "pb", "json", "png")]
    async with connect() as client:
        result = await call(
            client, "nest", JOB | {"solver": solver, "labels": kind, "output_files": files}
        )
        data = result.structured_content
        assert data["placed"] == 7 and data["check"]["ok"] and len(pictures(result)) == 1
        thin = "PIN" if kind == "names" else "4"
        assert (
            data["no_label"] == [thin]
            and f"No room for a label on: {thin}." in result.content[0].text
        )
        found = texts(tmp_path / "a.json")
        wanted = {
            (1, 1): "1.1",
            (1, 2): "1.2",
            (1, 3): "1.3",
            (2, 1): "2.1",
            (2, 2): "2.2",
            (3, 1): "3",
        }
        assert {k: t["text"] for k, t in found.items()} == (
            {k: PARTS[k[0] - 1]["name"] for k in wanted} if kind == "names" else wanted
        )

        # every stroke lies inside its part, clear of the hole
        lines = MultiLineString(dxf_lines(files[0])["LABELS"])
        assert set(dxf_lines(files[0])) == {"SHEET", "CUT", "HOLES", "LABELS"}
        inside, used = 0.0, sorted(s["sheet"] for s in data["sheets"])

        for p in data["placements"]:
            shape = affinity.translate(
                affinity.rotate(polygon(PARTS[p["part"] - 1]), p["angle"], origin=(0, 0)),
                p["x"] + 1100 * used.index(p["sheet"]),
                p["y"],
            )
            here = lines.intersection(shape)
            assert (here.length > 0) is (p["part"] != 4)
            assert here.is_empty or here.distance(shape.boundary) > 1
            inside += here.length

        assert inside == pytest.approx(lines.length, rel=1e-6)
        assert svg_lengths(files[1])["LABELS"] == pytest.approx(lines.length, rel=1e-6)

        # closed strokes, as in O and 8, are not holes when a file is read again
        for path in files[:4]:
            checked = (
                await call(client, "validate_layout", {"file": path, "spacing": 3})
            ).structured_content
            assert checked["check"]["ok"] and checked["parts"] == 7, path

        for path in files[:3]:
            seen = (await call(client, "inspect_parts", {"file": path})).structured_content
            assert seen["ready"] and sorted(p["holes"] for p in seen["parts"]) == [0] * 6 + [1], (
                path
            )
            assert sum(p["marks"] > 0 for p in seen["parts"]) == 6, path


async def test_session_has_no_closed_labels(tmp_path):
    """For other programs a closed polyline inside a part is a hole."""
    from opennest_mcp.proto import opennest_session_pb2 as pb

    path = tmp_path / "a.pb"
    async with connect() as client:
        await call(client, "nest", JOB | {"labels": "names", "output_files": [str(path)]})
    session = pb.Session()
    session.ParseFromString(path.read_bytes())
    strokes = [p.coords for p in session.objects.polylines if p.name.endswith(" label")]
    assert strokes and all(math.dist(c[:3], c[-3:]) > 0.1 for c in strokes)


async def test_names_are_larger_on_the_screen_only(tmp_path):
    """A machine needs longer for larger letters, so DXF, SVG and JSON keep the size of compas_nest."""
    from opennest_mcp.proto import opennest_session_pb2 as pb

    files = [str(tmp_path / f"a.{e}") for e in ("dxf", "svg", "pb", "json")]
    job = {
        "parts": [{"name": "I", "width": 300, "height": 300}],
        "sheets": SHEETS,
        "units": "mm",
        "time_limit": 1,
        "labels": "names",
        "output_files": files,
    }
    async with connect() as client:
        await call(client, "nest", job)
    (label,) = json.loads((tmp_path / "a.json").read_text())["labels"]
    assert label["height"] == pytest.approx(0.12 * 300, rel=1e-3)
    engraved = sum(line.length for line in dxf_lines(files[0])["LABELS"])
    assert svg_lengths(files[1])["LABELS"] == pytest.approx(engraved, rel=1e-6)
    session = pb.Session.FromString((tmp_path / "a.pb").read_bytes())
    shown = sum(
        math.dist(p.coords[i : i + 3], p.coords[i + 3 : i + 6])
        for p in session.objects.polylines
        if p.name.endswith(" label")
        for i in range(0, len(p.coords) - 3, 3)
    )
    assert shown == pytest.approx(engraved * 0.2 / 0.12, rel=1e-3)


async def test_answer_says_when_the_session_has_outlines_only(tmp_path):
    disc = {"diameter": 10, "copies": 1400}  # 72 points each
    async with connect() as client:
        for count in (1400, 10):
            files = [str(tmp_path / f"{count}.pb"), str(tmp_path / f"{count}.dxf")]
            result = await call(
                client,
                "pack_rows",
                {"parts": [disc | {"copies": count}], "output_files": files, "picture": False},
            )
            assert ("outlines only" in result.content[0].text) is (count == 1400)


async def test_with_shared_edges_in_inches(tmp_path):
    path = tmp_path / "a.dxf"
    job = {
        "parts": [{"width": 4, "height": 4, "copies": 4}],
        "sheets": [{"width": 8, "height": 8}],
        "units": "in",
        "rotations": 4,
        "solver": "nfp",
        "time_limit": 2,
    }
    async with connect() as client:
        data = (
            await call(
                client,
                "nest",
                job | {"cut_shared_once": True, "labels": "numbers", "output_files": [str(path)]},
            )
        ).structured_content
    assert (
        data["cut"]["length_after"] == 48
        and data["sheets"][0]["cut_length"] == 48
        and data["sheets"][0]["starts"] == data["cut"]["starts_after"]
    )
    lines = dxf_lines(path)
    assert set(lines) == {"SHEET", "CUT_LINES", "LABELS"}
    assert all(
        line.distance(LineString([(4, 0), (4, 8)])) > 0.05
        and line.distance(LineString([(0, 4), (8, 4)])) > 0.05
        for line in lines["LABELS"]
    )


async def test_no_labels_unless_asked(tmp_path):
    files = [str(tmp_path / "a.dxf"), str(tmp_path / "a.json")]
    async with connect() as client:
        result = await call(client, "nest", JOB | {"output_files": files})
        assert "LABELS" not in dxf_lines(files[0]) and "labels" not in json.loads(
            (tmp_path / "a.json").read_text()
        )
        assert result.structured_content["no_label"] == []
        assert "names" in await error(client, "nest", JOB | {"labels": "all"})


async def test_unknown_characters_are_named():
    async with connect() as client:
        result = await call(
            client,
            "nest",
            JOB | {"parts": [{"width": 200, "height": 100, "name": "Tür ł"}], "labels": "names"},
        )
        assert "font does not have ł:" in result.content[0].text


async def test_marks_stay_and_labels_keep_clear(tmp_path, bracket_dxf):
    path = tmp_path / "a.dxf"
    async with connect() as client:
        job = {
            "file": str(bracket_dxf),
            "sheets": [{"width": 600, "height": 400}],
            "spacing": 2,
            "time_limit": 2,
            "labels": "numbers",
            "output_files": [str(path)],
        }
        await call(client, "nest", job)
    lines = dxf_lines(path)
    assert len(lines["MARKS"]) == 1 and all(
        lines["MARKS"][0].distance(line) > 0 for line in lines["LABELS"]
    )


async def test_report_per_sheet():
    parts = [
        {"width": 40, "height": 40, "copies": 8},
        {
            "width": 60,
            "height": 60,
            "copies": 2,
            "holes": [[[20, 20], [40, 20], [40, 40], [20, 40]]],
        },
    ]
    async with connect() as client:
        result = await call(
            client,
            "nest",
            {
                "parts": parts,
                "sheets": [{"width": 130, "height": 100, "count": 4}],
                "time_limit": 2,
                "units": "mm",
            },
        )
    sheets = result.structured_content["sheets"]
    assert (
        len(sheets) >= 2
        and sum(s["cut_length"] for s in sheets) == pytest.approx(8 * 160 + 2 * (240 + 80))
        and sum(s["starts"] for s in sheets) == 12
    )
    assert "mm to cut" in result.content[0].text and "starts" in result.content[0].text


def test_a_drawing_with_parts_on_layer_labels_only(tmp_path):
    """Asked for by name, the layer is read like any other."""
    path = tmp_path / "a.svg"
    path.write_text(
        '<svg xmlns="http://www.w3.org/2000/svg" width="90mm" height="90mm" viewBox="0 0 90 90"><g id="LABELS"><rect width="20" height="10"/></g></svg>'
    )
    assert len(drawing.arrange(drawing.read(path), ["labels"]).parts) == 1
