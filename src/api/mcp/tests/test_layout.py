import math
from dataclasses import replace
from xml.etree import ElementTree

import pytest

from opennest_mcp import drawing
from opennest_mcp import engine
from opennest_mcp import layout
from opennest_mcp import output
from opennest_mcp.job import Job
from opennest_mcp.job import JobError
from opennest_mcp.job import Part
from opennest_mcp.job import Placed
from opennest_mcp.job import Sheet
from opennest_mcp.job import rectangle


def job(**options):
    frame = Part(rectangle(40, 40), [[(10, 10), (30, 10), (30, 30), (10, 30)]], [], 1, 0, "frame")
    sheet = Sheet(rectangle(200, 100), [[(150, 40), (170, 40), (170, 60), (150, 60)]])

    return Job(
        [Part(rectangle(20, 10), [], [[(2, 2), (8, 2)]], 3, 2, "bar"), frame],
        [sheet, sheet],
        units="mm",
        **options,
    )


GOOD = [
    Placed(0, 0, 0, 5, 5, 0),
    Placed(0, 1, 0, 50, 20, 180),
    Placed(1, 0, 0, 60, 5, 0),
    Placed(0, 2, 0, 70, 20, 0),
]  # the last one in the frame


@pytest.mark.parametrize(
    "extra, kinds",
    [
        ([], set()),
        ([Placed(0, 3, 0, 15, 8, 0)], {"overlap", "copies"}),
        ([Placed(0, 2, 1, 190, 50, 0)], {"outside", "copies"}),
        ([Placed(0, 2, 1, 145, 45, 0)], {"outside", "copies"}),  # on the sheet hole
        ([Placed(0, 2, 1, 40, 40, 90)], {"rotation", "copies"}),
    ],
)
def test_check_finds(extra, kinds):
    assert {p.kind for p in layout.check(job(), GOOD + extra).problems} == kinds


def test_check_spacing_and_margin():
    near = [Placed(0, 0, 0, 5, 5, 0), Placed(0, 1, 0, 26.5, 5, 0)]
    assert layout.check(job(spacing=1.5, sheet_margin=5), near).ok
    assert [p.kind for p in layout.check(job(spacing=2), near).problems] == ["spacing"]
    assert {p.kind for p in layout.check(job(sheet_margin=6), near).problems} == {"margin"}
    beside_hole = [Placed(0, 0, 0, 128, 45, 0)]
    assert not layout.check(job(sheet_margin=3), beside_hole).ok


def test_touching_parts_are_fine():
    assert layout.check(job(), [Placed(0, 0, 0, 0, 0, 0), Placed(0, 1, 0, 20, 0, 0)]).ok


def test_reasons():
    j = job(sheet_margin=0)
    j.parts = [
        Part(rectangle(210, 5), copies=2, rotations=1, name="long"),
        Part(rectangle(210, 5), name="free"),
        Part(rectangle(50, 50), name="fits"),
    ]
    reasons = {n.name: n.reason for n in layout.not_placed(j, [])}
    assert (
        "Too large at its allowed angles" in reasons["long"] and "more rotations" in reasons["long"]
    )
    assert "No room" in reasons["free"]  # it fits on the diagonal
    assert "No room" in reasons["fits"]


@pytest.mark.parametrize("kind", [".dxf", ".svg", ".pb", ".json"])
@pytest.mark.parametrize("units", ["mm", "in", "m", ""])
def test_round_trip(tmp_path, kind, units):
    """Write a layout, read it again: same areas, holes, sheets, positions and unit."""
    from opennest_mcp import drawing

    j = job(spacing=1.0)
    j.units = units
    path = tmp_path / f"layout{kind}"
    path.write_bytes(output.render(kind, j, GOOD, "nfp"))

    if kind == ".json":
        again, placed = layout.from_json(path)
        assert (again.parts, again.sheets, again.spacing, placed) == (j.parts, j.sheets, 1.0, GOOD)

        return

    d = drawing.read(path)
    factor = (
        {"in": 25.4, "m": 1000.0}.get(units, 1.0) if kind == ".svg" else 1.0
    )  # an SVG has its real size in mm
    assert d.units == {".svg": "mm" if units else "", ".pb": units or "mm", ".dxf": units}[kind]
    a = drawing.arrange(d, sheet_layer=None if kind == ".pb" else "SHEET")
    assert not a.problems and len(a.sheets) == 1 and len(a.sheets[0].holes) == 1
    assert a.sheets[0].size == pytest.approx((200 * factor, 100 * factor), rel=1e-5)
    assert sorted(p.polygon().area for p in a.parts) == pytest.approx(
        [200 * factor**2] * 3 + [1200 * factor**2], rel=1e-5
    )
    assert sorted(len(p.holes) for p in a.parts) == [0, 0, 0, 1]
    assert sum(len(p.marks) for p in a.parts) == 3
    left = min(x for p in a.parts for x, _ in p.outline) - a.sheet_corners[0][0]
    assert left == pytest.approx(5 * factor, rel=1e-4)


def test_svg_and_picture():
    assert output.to_svg(job(), GOOD).startswith(b"<?xml")
    png = output.picture(job(), GOOD)
    assert png.startswith(b"\x89PNG") and len(png) < 200_000
    assert output.picture(job(), []).startswith(b"\x89PNG")
    many = [Placed(0, i, i, 5, 5, 0) for i in range(30)]
    j = job()
    j.sheets = j.sheets[:1] * 30
    assert output.picture(j, many).startswith(b"\x89PNG")


def test_output_paths(tmp_path):
    old = tmp_path / "old.svg"
    old.write_text("keep")

    with pytest.raises(JobError, match="exists.*overwrite"):
        output.check_outputs([str(old)], False)

    with pytest.raises(JobError, match="exists"):
        output.write(old, b"new", False)

    assert old.read_text() == "keep"
    output.write(old, b"new", True)
    assert old.read_text() == "new" and [p.name for p in tmp_path.iterdir()] == ["old.svg"]

    for bad, text in [
        ("rel.svg", "absolute"),
        (str(tmp_path / "a.exe"), "must end"),
        (str(tmp_path / "no" / "a.svg"), "does not exist"),
        (str(tmp_path), "must end"),
    ]:
        with pytest.raises(JobError, match=text):
            output.check_outputs([bad], False)

    with pytest.raises(JobError, match="input file"):
        output.check_outputs([str(old)], True, [old])

    link = tmp_path / "link.svg"

    try:
        link.symlink_to(old)
    except OSError:
        return

    with pytest.raises(JobError, match="link"):
        output.check_outputs([str(link)], True)


def test_a_session_file_comes_with_an_svg(tmp_path):
    pb, svg, other, named = (
        tmp_path / n for n in ("nest.pb", "nest.svg", "nest_nest.svg", "a.svg")
    )
    beside = {pb: False, svg: True}  # True: a picture to look at
    assert output.check_outputs([str(pb)], False) == beside
    assert output.check_outputs([str(pb), str(named)], False) == {pb: False, named: False}
    assert output.check_outputs([str(pb), str(svg)], False) == {
        pb: False,
        svg: False,
    }  # named by the call: the drawing to cut
    assert output.check_outputs([str(named)], False, svg="picture") == {named: True}
    assert output.check_outputs([str(pb)], False, svg="cut") == {pb: False, svg: False}
    assert output.check_outputs([str(tmp_path / "a.dxf")], False) == {tmp_path / "a.dxf": False}
    svg.write_text("<svg>a drawing of the user</svg>")

    for overwrite in (False, True):
        assert output.check_outputs([str(pb)], overwrite) == {pb: False, other: True}
        assert output.check_outputs([str(pb)], overwrite, [svg]) == {pb: False, other: True}

    j = job()
    svg.write_bytes(output.render(".svg", j, [], "nfp"))
    assert output.check_outputs([str(pb)], True) == {
        pb: False,
        other: True,
    }  # a drawing to cut is not replaced by a picture
    svg.write_bytes(output.render(".svg", j, [], "nfp", look=True))
    assert output.check_outputs([str(pb)], True) == beside  # an earlier picture of ours
    assert output.check_outputs([str(pb)], True, [svg]) == {
        pb: False,
        other: True,
    }  # unless it is the input
    assert output.check_outputs([str(pb)], False) == {pb: False, other: True}


@pytest.mark.parametrize("units", ["mm", "m", ""])
def test_svg_picture(tmp_path, units):
    j = job()
    j.units = units
    j.sheets = j.sheets[:1] * 3
    j.parts[0].name = "a<b"
    placed = [Placed(0, i, i, 5, 5, 0) for i in range(3)]
    path = tmp_path / "a.svg"
    path.write_bytes(output.svg_picture(j, placed))
    root = ElementTree.parse(path).getroot()
    assert (root.get("width"), root.get("height"), root.get("data-unit")) == (
        "100%",
        "100%",
        units or "unit",
    )
    groups = {g.get("id"): g for g in root.iter("{http://www.w3.org/2000/svg}g")}
    assert len(groups["SHEETS"]) == len(groups["PARTS"]) == len(groups["TITLES"]) == 3
    assert (
        groups["PARTS"].get("fill") == "#010101" and groups["PARTS"].get("fill-rule") == "evenodd"
    )
    x0, y0, w, h = map(float, root.get("viewBox").split())

    for group in ("SHEETS", "PARTS"):
        for shape in groups[group]:
            numbers = [
                [float(v) for v in p.split(",")]
                for ring in shape.get("d").replace("Z", "").split("M")[1:]
                for p in ring.split()
            ]
            assert all(x0 <= x <= x0 + w and y0 <= y <= y0 + h for x, y in numbers)

    outline = [
        [float(v) for v in p.split(",")]
        for p in groups["SHEETS"][0].get("d").split("Z")[0][1:].split()
    ]
    assert max(x for x, _ in outline) - min(x for x, _ in outline) == pytest.approx(
        j.sheets[0].size[0]
    )  # lengths in the unit of the job

    with pytest.raises(JobError, match="only to look at"):
        drawing.read(path)

    assert b"<svg" in output.svg_picture(j, [])


def test_angles_are_counter_clockwise():
    from opennest_mcp.job import move

    assert move([(1, 0)], Placed(0, 0, 0, 10, 0, 90))[0] == pytest.approx((10, 1))
    assert math.isclose(layout.polygon(job().parts[0], GOOD[1]).bounds[0], 30)


def test_short_names_are_written_on_the_parts():
    j = job()
    assert output.short_names(j) == ["1", "2"]  # "frame" is too long
    j.parts[0].name, j.parts[1].name = "7", "A8"
    assert output.short_names(j) == ["7", "A8"]
    j.parts[1].name = "7"  # one name for two kinds says nothing
    assert output.short_names(j) == ["1", "2"]


@pytest.mark.anyio
@pytest.mark.parametrize(
    ("solver", "kinds", "seconds", "tidy"),
    [
        ("nfp", 200, 4, False),
        ("nfp", 200, 20, True),
        ("nfp", 5, 1, True),
        ("collision", 200, 4, True),
    ],
)
async def test_no_time_for_tidy_when_the_search_needs_it(monkeypatch, solver, kinds, seconds, tidy):
    seen = []

    async def run(_job, data, *_):
        seen.append(data["tidy"])
        return []

    monkeypatch.setattr(engine, "_run", run)
    parts = [Part(rectangle(10 + k, 10)) for k in range(kinds)]
    await engine.solve(replace(job(), parts=parts), solver, seconds, 1)
    assert seen == [tidy]
