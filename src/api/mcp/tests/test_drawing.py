import json
import math

import ezdxf
import pytest
from shapely.geometry import Polygon

from opennest_mcp import drawing
from opennest_mcp.job import JobError
from opennest_mcp.job import circle


def arranged(path, **options):
    return drawing.arrange(drawing.read(path), **options)


def test_dxf_lines_arcs_blocks_holes(bracket_dxf):
    d = drawing.read(bracket_dxf)
    a = drawing.arrange(d)
    assert d.units == "mm" and not a.problems
    assert len(a.parts) == 4
    slot = next(p for p in a.parts if len(p.holes) == 2)
    assert slot.polygon().area == pytest.approx(
        100 * 40 + math.pi * 400 - 2 * math.pi * 64, rel=2e-3
    )
    assert len(slot.marks) == 1
    corner = max((p for p in a.parts if p is not slot), key=lambda p: p.polygon().area)
    assert corner.polygon().area == pytest.approx(100 * 60 - (400 - math.pi * 100), rel=1e-3)
    assert sorted(round(p.polygon().area) for p in a.parts)[:2] == [1250, 1250]
    assert any("TEXT" in n and "hidden" in n for n in a.notes)
    assert 0 < d.curve_tolerance <= 0.05


def test_flattened_curves_stay_within_the_tolerance(tmp_path):
    doc = ezdxf.new()
    doc.units = 4
    doc.modelspace().add_circle((0, 0), 500)
    doc.saveas(tmp_path / "c.dxf")
    ring = Polygon(drawing.read(tmp_path / "c.dxf").curves[0].points)
    assert (
        500 - 0.0501 <= ring.exterior.distance(Polygon([(-1e-9, 0), (1e-9, 0), (0, 1e-9)])) <= 500
    )


@pytest.mark.parametrize("code, unit", [(1, "in"), (4, "mm"), (5, "cm"), (6, "m"), (0, "")])
def test_dxf_units(tmp_path, code, unit):
    doc = ezdxf.new()
    doc.units = code
    doc.modelspace().add_lwpolyline([(0, 0), (4, 0), (4, 2), (0, 2)], close=True)
    doc.saveas(tmp_path / "u.dxf")
    assert drawing.read(tmp_path / "u.dxf").units == unit


def test_open_and_crossing_outlines_are_reported(tmp_path):
    doc = ezdxf.new()
    doc.units = 4
    m = doc.modelspace()
    m.add_lwpolyline(
        [(0, 0), (100, 0), (100, 50), (0, 50), (0, 0.5)], dxfattribs={"layer": "gap"}
    )  # 0.5 mm open
    m.add_lwpolyline(
        [(200, 0), (300, 50), (300, 0), (200, 50)], close=True, dxfattribs={"layer": "bow"}
    )
    m.add_lwpolyline([(400, 0), (500, 0), (500, 50), (400, 50)], close=True)
    path = tmp_path / "bad.dxf"
    doc.saveas(path)
    a = arranged(path)
    assert len(a.parts) == 1
    assert {p.kind: p.layer for p in a.problems} == {"open": "gap", "crossing": "bow"}
    assert next(p for p in a.problems if p.kind == "crossing").near == pytest.approx([250, 25])
    assert len(arranged(path, join_tolerance=1.0).parts) == 2


def test_same_outline_twice_counts_once(tmp_path):
    doc = ezdxf.new()
    m = doc.modelspace()
    m.add_lwpolyline([(0, 0), (100, 0), (100, 50), (0, 50)], close=True)
    m.add_lwpolyline([(100, 50), (100, 0), (0, 0), (0, 50)], close=True)
    m.add_circle((50, 25), 10)
    doc.saveas(tmp_path / "two.dxf")
    a = arranged(tmp_path / "two.dxf")
    assert len(a.parts) == 1 and len(a.parts[0].holes) == 1
    assert any("twice" in n for n in a.notes)


def test_part_inside_a_hole_is_a_part(tmp_path):
    doc = ezdxf.new()
    m = doc.modelspace()

    for r in (100, 80, 30, 10):
        m.add_circle((0, 0), r)

    doc.saveas(tmp_path / "rings.dxf")
    parts = arranged(tmp_path / "rings.dxf").parts
    assert [len(p.holes) for p in parts] == [1, 1]


def test_part_that_touches_a_hole_is_a_part(tmp_path):
    """A nested part sticks out of the hole around it by the rounding of the engine."""
    doc = ezdxf.new()
    m = doc.modelspace()

    for x0, y0, x1, y1 in [(0, 0, 300, 300), (50, 50, 250, 250), (50 - 1e-5, 60, 150, 160)]:
        m.add_lwpolyline([(x0, y0), (x1, y0), (x1, y1), (x0, y1)], close=True)

    doc.saveas(tmp_path / "frame.dxf")
    parts = arranged(tmp_path / "frame.dxf").parts
    assert [len(p.holes) for p in parts] == [1, 0]


def test_sheet_layer(tmp_path):
    doc = ezdxf.new()
    m = doc.modelspace()
    m.add_lwpolyline(
        [(-10, -10), (500, -10), (500, 300), (-10, 300)], close=True, dxfattribs={"layer": "Stock"}
    )
    m.add_circle((400, 200), 20, dxfattribs={"layer": "Stock"})
    m.add_lwpolyline([(0, 0), (100, 0), (100, 50), (0, 50)], close=True)
    doc.saveas(tmp_path / "s.dxf")
    a = arranged(tmp_path / "s.dxf", sheet_layer="stock")
    assert len(a.parts) == 1 and len(a.sheets) == 1
    assert a.sheets[0].size == pytest.approx((510, 310)) and len(a.sheets[0].holes) == 1

    with pytest.raises(JobError, match="no layer 'x'.*Stock"):
        arranged(tmp_path / "s.dxf", sheet_layer="x")


SVG = """<svg xmlns="http://www.w3.org/2000/svg" xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape" {size} viewBox="0 0 200 100">
<g id="a" inkscape:label="cut" transform="translate(10,0)">
  <rect width="40" height="20"/><circle cx="20" cy="10" r="5"/>
  <path d="M 60 0 h 40 v 20 h -20 v 20 h -20 Z M 65 5 a 3 3 0 1 0 6 0 a 3 3 0 1 0 -6 0 Z"/>
</g>
<g transform="rotate(30) scale(2)"><polygon points="30,0 50,0 30,20"/></g>
<g display="none"><rect width="9" height="9"/></g><defs><rect width="3" height="3"/></defs><text x="1" y="1">hi</text></svg>"""


def test_svg_units_transforms_holes(tmp_path):
    path = tmp_path / "d.svg"
    path.write_text(SVG.format(size='width="100mm" height="50mm"'))
    d = drawing.read(path)
    a = drawing.arrange(d)
    assert d.units == "mm" and not a.problems
    areas = sorted(p.polygon().area for p in a.parts)
    # the view box is twice the size on paper, so areas count a quarter
    assert areas == pytest.approx(
        sorted([(800 - math.pi * 25) / 4, (1200 - math.pi * 9) / 4, 800 / 4]), rel=3e-3
    )
    assert {p.layer for p in a.parts} == {"cut", ""}
    path.write_text(SVG.format(size=""))
    d = drawing.read(path)
    assert d.units == "" and max(
        p.polygon().area for p in drawing.arrange(d).parts
    ) == pytest.approx(1200 - math.pi * 9, rel=3e-3)


def test_svg_is_not_mirrored(tmp_path):
    """An L that is upright on the screen is upright in the job, where y points up."""
    (tmp_path / "l.svg").write_text(
        '<svg xmlns="http://www.w3.org/2000/svg" width="30mm" height="40mm" viewBox="0 0 30 40"><path d="M0 0 H10 V30 H30 V40 H0 Z"/></svg>'
    )
    part = arranged(tmp_path / "l.svg").parts[0]
    assert max(p[1] for p in part.outline if p[0] > 20) == pytest.approx(
        min(p[1] for p in part.outline) + 10, abs=1e-4
    )


def test_compas_json(tmp_path):
    import compas
    from compas.geometry import Point
    from compas.geometry import Polyline
    from compas_nest import nest_geo
    from compas_nest import nest_sheets

    ring = Polyline([[0, 0, 0], [40, 0, 0], [40, 20, 0], [0, 20, 0], [0, 0, 0]])
    hole = Polyline([[5, 5, 0], [15, 5, 0], [15, 15, 0], [5, 15, 0], [5, 5, 0]])
    geo = nest_geo()
    geo.add_part(ring, holes=[hole], copies=3, rotations=2, attributes=[Point(1, 1, 0)])
    compas.json_dump(
        {"parts": geo, "sheets": nest_sheets.from_size(100, 50, 2)}, tmp_path / "job.json"
    )
    a = arranged(tmp_path / "job.json")
    assert [(p.copies, p.rotations, len(p.holes)) for p in a.parts] == [(3, 2, 1)]
    assert [s.size for s in a.sheets] == [(100, 50), (100, 50)]
    compas.json_dump([ring, hole], tmp_path / "lines.json")
    assert len(arranged(tmp_path / "lines.json").parts[0].holes) == 1


@pytest.mark.parametrize(
    "name, content",
    [
        ("a.dxf", b"no dxf"),
        ("a.svg", b"<svg"),
        ("a.pb", b"\xff\xff\xff"),
        ("a.pb", b""),
        ("a.json", b"{"),
        ("a.json", b"[1]"),
        ("a.step", b""),
    ],
)
def test_bad_files_give_a_clear_error(tmp_path, name, content):
    (tmp_path / name).write_bytes(content)

    with pytest.raises(JobError):
        arranged(tmp_path / name)


def test_dwg_is_told_to_become_dxf(tmp_path):
    (tmp_path / "a.DWG").write_bytes(b"AC1032")

    with pytest.raises(JobError, match="Save the drawing as DXF"):
        drawing.read(tmp_path / "a.DWG")


def test_reading_writes_nothing(tmp_path, bracket_dxf):
    """ezdxf would write a font cache into the home folder."""
    import os
    import subprocess
    import sys

    home = tmp_path / "home"
    home.mkdir()
    env = {k: v for k, v in os.environ.items() if not k.startswith("XDG")} | {
        "HOME": str(home),
        "USERPROFILE": str(home),
        "PYTHONDONTWRITEBYTECODE": "1",
    }
    code = f"from opennest_mcp import drawing, server; from pathlib import Path; print(len(drawing.read(Path({json.dumps(str(bracket_dxf))})).curves))"
    out = subprocess.run(
        [sys.executable, "-c", code], env=env, capture_output=True, text=True, check=True
    )
    assert int(out.stdout) > 5
    assert list(home.rglob("*")) == []


def test_circle_encloses_the_real_circle():
    assert (
        Polygon(circle(10)).exterior.distance(Polygon([(-1e-9, 0), (1e-9, 0), (0, 1e-9)]))
        >= 5 - 1e-6
    )
