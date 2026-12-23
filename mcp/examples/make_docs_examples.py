"""Makes the drawings, pictures and tables of docs/mcp.md by asking the server through an MCP client.

python mcp/examples/make_docs_examples.py
"""

import asyncio
import base64
import json
import math
import sys
import tempfile
from pathlib import Path

import ezdxf
from mcp import Client
from mcp import StdioServerParameters

OUT = Path(__file__).parents[2] / "docs/assets/mcp"


def shelf_dxf(path: Path) -> None:
    """Parts of a small wall shelf in plywood, millimetres: sides with slots, boards with tabs, hooks and round knobs."""
    doc = ezdxf.new("R2010")
    doc.units = 4
    doc.layers.add("cut", color=7)
    doc.layers.add("holes", color=1)
    doc.layers.add("engrave", color=5)
    m = doc.modelspace()

    def at(points, dx, dy):
        return [(p[0] + dx, p[1] + dy, *p[2:]) for p in points]

    # side: rounded front corners, two slots, two screw holes
    side = [(0, 0, 0), (140, 0, math.tan(math.pi / 8)), (180, 40, 0), (180, 460, math.tan(math.pi / 8)), (140, 500, 0), (0, 500, 0)]
    m.add_lwpolyline(at(side, 0, 0), format="xyb", close=True, dxfattribs={"layer": "cut"})
    for y in (120, 360):
        m.add_lwpolyline(at([(40, 0), (120, 0), (120, 12), (40, 12)], 0, y), close=True, dxfattribs={"layer": "holes"})
    for y in (30, 470):
        m.add_circle((20, y), 3, dxfattribs={"layer": "holes"})
    m.add_line((50, 90), (110, 90), dxfattribs={"layer": "engrave"})
    # board with a tab at both ends
    board = [(0, 0), (600, 0), (600, 40), (612, 40), (612, 120), (600, 120), (600, 160), (0, 160), (0, 120), (-12, 120), (-12, 40), (0, 40)]
    m.add_lwpolyline(at(board, 230, 0), close=True, dxfattribs={"layer": "cut"})
    # hook made of lines and arcs
    x, y = 250, 220
    m.add_line((x, y), (x, y + 150), dxfattribs={"layer": "cut"})
    m.add_line((x, y + 150), (x + 40, y + 150), dxfattribs={"layer": "cut"})
    m.add_line((x + 40, y + 150), (x + 40, y + 50), dxfattribs={"layer": "cut"})
    m.add_arc((x + 60, y + 50), 20, 180, 360, dxfattribs={"layer": "cut"})
    m.add_line((x + 80, y + 50), (x + 80, y + 80), dxfattribs={"layer": "cut"})
    m.add_line((x + 80, y + 80), (x + 110, y + 80), dxfattribs={"layer": "cut"})
    m.add_line((x + 110, y + 80), (x + 110, y + 50), dxfattribs={"layer": "cut"})
    m.add_arc((x + 60, y + 50), 50, 270, 360, dxfattribs={"layer": "cut"})
    m.add_line((x + 60, y), (x, y), dxfattribs={"layer": "cut"})
    m.add_circle((x + 20, y + 130), 4, dxfattribs={"layer": "holes"})
    # knob
    m.add_circle((470, 290), 45, dxfattribs={"layer": "cut"})
    m.add_circle((470, 290), 5, dxfattribs={"layer": "holes"})
    doc.saveas(path)


def petal(size: float, bumps: int, depth: float, stretch: float) -> list[list[float]]:
    points = []
    for i in range(72):
        t = math.tau * i / 72
        r = size * (1 + depth * math.sin(bumps * t))
        points.append([round(stretch * r * math.cos(t), 2), round(r * math.sin(t), 2)])
    return points


async def main() -> None:
    OUT.mkdir(parents=True, exist_ok=True)
    shelf_dxf(OUT / "shelf.dxf")
    shapes = {
        "parts": [
            {"name": "shelf", "width": 800, "height": 250, "copies": 6},
            {"name": "gusset", "outline": [[0, 0], [250, 0], [0, 250]], "copies": 12},
            {"name": "disc", "diameter": 180, "copies": 8},
            {"name": "frame", "width": 400, "height": 400, "holes": [[[60, 60], [340, 60], [340, 340], [60, 340]]], "copies": 4},
        ],
        "sheets": [{"width": 2500, "height": 1250, "count": 3}],
        "spacing": 8,
        "sheet_margin": 15,
        "units": "mm",
        "time_limit": 30,
    }
    curved = {
        "parts": [
            {"name": "leaf", "outline": petal(60, 2, 0.35, 1.5), "copies": 10},
            {"name": "clover", "outline": petal(55, 3, 0.3, 1.0), "copies": 12},
            {"name": "star", "outline": petal(45, 5, 0.25, 1.0), "copies": 12},
        ],
        "sheets": [{"outline": [[0, 0], [900, 0], [900, 380], [620, 600], [0, 600]], "count": 3}],
        "spacing": 2,
        "units": "mm",
        "time_limit": 60,
    }
    touching = {
        "parts": [
            {"name": "door", "width": 400, "height": 300, "copies": 6},
            {"name": "drawer", "width": 300, "height": 200, "copies": 8},
            {"name": "gusset", "outline": [[0, 0], [200, 0], [0, 200]], "copies": 12},
            {"name": "strip", "width": 300, "height": 100, "copies": 6},
        ],
        "sheets": [{"width": 1500, "height": 1250, "count": 2}],
        "spacing": 0,
        "sheet_margin": 10,
        "units": "mm",
        "rotations": 4,
        "solver": "nfp",
        "cut_shared_once": True,
        "time_limit": 30,
    }
    async with Client(StdioServerParameters(command=sys.executable, args=["-m", "opennest_mcp"])) as client:

        async def show(name: str, tool: str, arguments: dict) -> dict:
            result = await client.call_tool(tool, arguments)
            text = result.content[0].text
            assert not result.is_error, text
            for c in result.content[1:]:
                (OUT / f"{name}.png").write_bytes(base64.b64decode(c.data))
            print(f"== {name}\n{json.dumps(arguments)[:1500]}\n{text.split('Placements (')[0]}")
            return result.structured_content

        await show("shapes", "nest", shapes)
        file = str(OUT / "shelf.dxf")
        await show("shelf_drawing", "inspect_parts", {"file": file})
        with tempfile.TemporaryDirectory() as folder:
            target = str(Path(folder) / "shelf_nested.dxf")
            job = {
                "file": file,
                "file_options": {
                    "part_settings": [
                        {"part": 1, "copies": 4, "turn": 90, "rotations": 2},
                        {"part": 2, "copies": 4, "rotations": 2},
                        {"part": 3, "copies": 12},
                        {"part": 4, "copies": 10},
                    ]
                },
                "sheets": [{"width": 1200, "height": 800, "count": 4}],
                "spacing": 4,
                "sheet_margin": 10,
                "time_limit": 60,
                "output_files": [target],
            }
            await show("shelf_nested", "nest", job)
            await show("check", "validate_layout", {"file": target, "spacing": 4, "sheet_margin": 10, "picture": False})
        await show("cut_once", "nest", touching)
        await show("curved", "compare_solvers", curved)


asyncio.run(main())
