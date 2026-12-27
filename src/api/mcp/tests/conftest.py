import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).parent))


@pytest.fixture
def anyio_backend():
    return "asyncio"


@pytest.fixture
def bracket_dxf(tmp_path):
    """Two plates with holes made of lines and arcs, a block placed twice, an engraving, and things to ignore. Millimetres."""
    import ezdxf

    doc = ezdxf.new("R2010")
    doc.units = 4
    doc.layers.add("OFF").off()
    m = doc.modelspace()
    # slot-shaped plate from two lines and two arcs, drawn in mixed directions
    m.add_line((0, 0), (100, 0), dxfattribs={"layer": "cut"})
    m.add_line((0, 40), (100, 40), dxfattribs={"layer": "cut"})
    m.add_arc((100, 20), 20, -90, 90, dxfattribs={"layer": "cut"})
    m.add_arc((0, 20), 20, 90, 270, dxfattribs={"layer": "cut"})
    m.add_circle((0, 20), 8, dxfattribs={"layer": "holes"})
    m.add_circle((100, 20), 8, dxfattribs={"layer": "holes"})
    m.add_line((30, 20), (70, 20), dxfattribs={"layer": "engrave"})
    # rectangle with a round corner as a polyline with a bulge
    m.add_lwpolyline(
        [(200, 0, 0), (280, 0, 0.41421356237), (300, 20, 0), (300, 60, 0), (200, 60, 0)],
        format="xyb",
        close=True,
        dxfattribs={"layer": "cut"},
    )
    block = doc.blocks.new("TRI")
    block.add_lwpolyline([(0, 0), (50, 0), (0, 50)], close=True)
    m.add_blockref("TRI", (0, 100), dxfattribs={"layer": "cut"})
    m.add_blockref("TRI", (200, 100), dxfattribs={"rotation": 90, "layer": "cut"})
    m.add_text("made by hand", dxfattribs={"layer": "notes"})
    m.add_lwpolyline([(500, 0), (600, 0), (600, 50)], close=True, dxfattribs={"layer": "OFF"})
    path = tmp_path / "bracket.dxf"
    doc.saveas(path)

    return path
