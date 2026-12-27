"""The check before cutting, through a real client."""

import pytest
from test_server import call
from test_server import connect

pytest.importorskip("compas_nest.checking", reason="compas_nest without check_cuts")
pytestmark = pytest.mark.anyio
SLOT = [[0, 0], [200, 0], [200, 100], [103, 100], [103, 50], [97, 50], [97, 100], [0, 100]]
SHEET = [{"width": 1000, "height": 500, "count": 1}]


def places(*xy: tuple, part: int = 1) -> list[dict]:
    return [{"part": part, "sheet": 1, "x": x, "y": y, "angle": 0} for x, y in xy]


async def test_a_good_nest_and_a_tool_that_is_too_thick(tmp_path):
    file = str(tmp_path / "a.json")
    job = {
        "parts": [{"name": "slot", "outline": SLOT, "copies": 3}],
        "sheets": SHEET,
        "units": "mm",
        "time_limit": 2,
        "kerf": 3,
        "cut_shared_once": True,
        "output_files": [file],
    }
    async with connect() as client:
        good = (await call(client, "nest", job)).structured_content
        assert good["check"]["ok"]
        assert (
            good["before_cutting"]["findings"] == []
            and "Nothing found in: parts that overlap" in good["before_cutting"]["summary"]
        )
        thick = await call(client, "nest", job | {"kerf": 8, "output_files": []})
        found = thick.structured_content["before_cutting"]
        assert [
            (f["kind"], f["part"], f["copy_number"], f["must_change"]) for f in found["findings"]
        ] == [("reach", 1, None, True)]
        assert "Part slot" in thick.content[0].text and "Change:" in thick.content[0].text
        later = (
            await call(client, "validate_layout", {"file": file, "kerf": 8})
        ).structured_content["before_cutting"]
        assert "reach" in {f["kind"] for f in later["findings"]}


async def test_places_on_the_second_sheet_and_the_unit():
    placements = [
        {"part": 1, "sheet": 1, "x": 10, "y": 10, "angle": 0},
        {"part": 1, "sheet": 2, "x": 30, "y": 5, "angle": 0},
        {"part": 1, "sheet": 2, "x": 40.05, "y": 5, "angle": 0},
    ]
    job = {
        "parts": [{"width": 10, "height": 5, "copies": 3}],
        "sheets": [{"width": 48, "height": 24, "count": 2}],
        "placements": placements,
        "units": "in",
        "kerf": 0.125,
    }
    async with connect() as client:
        found = (await call(client, "validate_layout", job)).structured_content["before_cutting"][
            "findings"
        ]
    kinds = {f["kind"]: f for f in found}
    assert set(kinds) == {"near", "sheet"}
    assert (kinds["near"]["copy_number"], kinds["near"]["other_copy"], kinds["near"]["sheet"]) == (
        2,
        3,
        2,
    )
    assert kinds["near"]["amount"] == pytest.approx(0.05, abs=1e-3) and 39 < kinds["near"]["x"] < 41
    assert kinds["sheet"]["amount"] == pytest.approx(2.05, abs=1e-3) and kinds["sheet"][
        "x"
    ] == pytest.approx(50.05, abs=0.1)


async def test_grain_left_out_and_nothing_to_say():
    async with connect() as client:
        job = {
            "parts": [{"width": 100, "height": 50, "copies": 2, "grain": 90}],
            "sheets": SHEET,
            "units": "mm",
            "placements": places((10, 10)),
        }
        found = (await call(client, "validate_layout", job)).structured_content["before_cutting"]
        assert [f["kind"] for f in found["findings"]] == ["grain", "left_out"]
        job = {
            "parts": [{"width": 100, "height": 50, "copies": 2}],
            "sheets": SHEET,
            "units": "mm",
            "placements": places((10, 10), (10, 100)),
        }
        assert (await call(client, "validate_layout", job)).structured_content["before_cutting"][
            "finding_count"
        ] == 0
