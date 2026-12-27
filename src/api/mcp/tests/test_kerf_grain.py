"""Room for the cut, the path of the tool, and the direction of the grain, through a real client."""

import inspect
import json

import pytest
from compas_nest import nest_geo
from helpers import L_SHAPE
from helpers import placed_polygons
from shapely.ops import unary_union
from test_cutting import dxf_lines
from test_server import call
from test_server import connect
from test_server import error

from opennest_mcp import cutting
from opennest_mcp import layout

pytestmark = pytest.mark.anyio
HAS_KERF = "grain" in inspect.signature(nest_geo.add_part).parameters
needs_kerf = pytest.mark.skipif(not HAS_KERF, reason="compas_nest without kerf and grain")
PARTS = [
    {"name": "panel", "width": 300, "height": 200, "copies": 6},
    {
        "name": "frame",
        "width": 200,
        "height": 200,
        "copies": 2,
        "holes": [[[50, 50], [150, 50], [150, 150], [50, 150]]],
    },
]


@needs_kerf
@pytest.mark.parametrize("solver", ["nfp", "collision", "constructive"])
async def test_kerf(tmp_path, solver):
    files = [str(tmp_path / "a.dxf"), str(tmp_path / "a.json")]
    job = {
        "parts": PARTS,
        "sheets": [{"width": 1200, "height": 800}],
        "units": "mm",
        "rotations": 4,
        "time_limit": 5,
        "kerf": 2,
        "cut_shared_once": True,
    }
    async with connect() as client:
        data = (
            await call(
                client, "nest", job | {"solver": solver, "spacing": 0, "output_files": files}
            )
        ).structured_content
    assert data["check"]["ok"] and data["placed"] == data["total"]
    assert any("The spacing is 2" in n for n in data["notes"]) and any(
        "kerf offset" in n for n in data["notes"]
    )
    parts, lines = (
        placed_polygons(PARTS, data)[1],
        unary_union(dxf_lines(tmp_path / "a.dxf")["CUT_LINES"]),
    )
    assert all(abs(p.distance(lines) - 1) < 0.02 for p in parts)
    found = layout.from_json(tmp_path / "a.json")
    assert (
        found and found[0].kerf == 2 and json.loads((tmp_path / "a.json").read_text())["kerf"] == 2
    )


async def test_path_check_finds_damage():
    from opennest_mcp.job import Job
    from opennest_mcp.job import Part
    from opennest_mcp.job import Placed
    from opennest_mcp.job import Sheet
    from opennest_mcp.job import rectangle

    job = Job([Part(rectangle(100, 50))], [Sheet(rectangle(300, 200))], spacing=2, kerf=2)
    placed = [Placed(0, 0, 0, 10, 10, 0)]
    path = [(9, 9), (111, 9), (111, 61), (9, 61), (9, 9)]
    assert cutting.missing_path(job, placed, cutting.CutLines(lines={0: [path]}), 0.001) == 0
    assert cutting.missing_path(job, placed, cutting.CutLines(lines={0: [path[:-1]]}), 0.001) > 40
    outline = [(10, 10), (110, 10), (110, 60), (10, 60), (10, 10)]
    assert cutting.missing_path(job, placed, cutting.CutLines(lines={0: [outline]}), 0.001) > 200


@pytest.mark.skipif(HAS_KERF, reason="compas_nest with kerf and grain")
@pytest.mark.parametrize(
    "more", [{"kerf": 2}, {"parts": [{"width": 90, "height": 60, "grain": 0}]}]
)
async def test_an_older_compas_nest_is_said(more):
    async with connect() as client:
        job = {"parts": PARTS, "sheets": [{"width": 1200, "height": 800}], "units": "mm"}
        assert "need a newer compas_nest" in await error(client, "nest", job | more)


@needs_kerf
async def test_holes_too_narrow():
    parts = [
        {"width": 90, "height": 60},
        {"width": 100, "height": 50, "holes": [[[10, 10], [11, 10], [11, 40], [10, 40]]]},
    ]
    async with connect() as client:
        data = (
            await call(
                client,
                "nest",
                {
                    "parts": parts,
                    "sheets": [{"width": 400, "height": 300}],
                    "units": "mm",
                    "time_limit": 2,
                    "kerf": 2,
                },
            )
        ).structured_content
    assert any(n.startswith("Part 2: 1 hole") for n in data["notes"]), data["notes"]


async def test_spacing_and_shared_lines():
    async with connect() as client:
        job = {
            "parts": PARTS,
            "sheets": [{"width": 1200, "height": 800}],
            "units": "mm",
            "cut_shared_once": True,
        }
        assert "kerf" in await error(client, "nest", job | {"spacing": 5, "kerf": 2})


@needs_kerf
@pytest.mark.parametrize("solver", ["nfp", "collision", "constructive"])
async def test_grain(tmp_path, solver):
    parts = [
        {"outline": L_SHAPE, "copies": 6, "grain": 90, "turn": 20},
        {"outline": L_SHAPE, "copies": 4, "grain": 0, "not_opposite": True},
        {"width": 90, "height": 60, "copies": 6},
    ]
    sheets = [
        {"width": 1000, "height": 500, "count": 1},
        {"width": 500, "height": 1000, "grain": 90},
    ]
    async with connect() as client:
        job = {
            "parts": parts,
            "sheets": sheets,
            "units": "mm",
            "rotations": 4,
            "time_limit": 4,
            "solver": solver,
            "spacing": 2,
            "output_files": [str(tmp_path / "a.json")],
        }
        data = (await call(client, "nest", job)).structured_content
        assert data["check"]["ok"], data["check"]
        assert data["placed"] == data["total"], data["notes"]

        for p in data["placements"]:
            along = 0 if p["sheet"] == 1 else 90

            if p["part"] == 1:
                assert abs((p["angle"] + 90 - along + 1) % 180 - 1) < 1e-3

            if p["part"] == 2:
                assert abs((p["angle"] - along + 1) % 360 - 1) < 1e-3

        # a part without a grain has only the turns of Rotations, too few for sheets of both
        # directions; parts count from 1
        assert "Part 3: its rotation limit" in await error(
            client, "nest", job | {"rotations": 1, "output_files": []}
        )
        # the check sees a part that lies across the grain
        saved = json.loads((tmp_path / "a.json").read_text())
        saved["parts"][0]["grain"] = 45
        (tmp_path / "b.json").write_text(json.dumps(saved))
        wrong = (
            await call(client, "validate_layout", {"file": str(tmp_path / "b.json")})
        ).structured_content
        assert not wrong["check"]["ok"] and {p["kind"] for p in wrong["check"]["problems"]} == {
            "grain"
        }


@needs_kerf
async def test_grain_of_a_file(bracket_dxf):
    async with connect() as client:
        job = {
            "file": str(bracket_dxf),
            "sheets": [{"width": 1000, "height": 500}],
            "time_limit": 3,
            "file_options": {"grain": 90, "part_settings": [{"part": 1, "grain": 0}]},
        }
        data = (await call(client, "nest", job)).structured_content
        assert data["check"]["ok"]

        for p in data["placements"]:
            assert abs((p["angle"] + (0 if p["part"] == 1 else 90) + 1) % 180 - 1) < 1e-3
