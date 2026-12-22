# 09 · Multi-sheet

Nest more parts than one sheet holds. `opennest_collision` fills a single sheet unless you ask for more: `fit_mode=0`
places all parts on as few sheets as it can, and `max_sheets` sets the limit. The page
[Sheets, clearance and holes](../../components/sheets_and_clearance.md) explains the other modes.

Project: [Download `09_multi_sheet.zip`](downloads/09_multi_sheet.zip) — standalone (`run.bat` / `run.command` `pip install` compas_nest and run it). Or paste into the Rhino 8 **Script Editor** (Python 3) — `# r: compas_nest` installs it on first **Run**.

```python
#! python3
# r: compas_nest

from compas.colors import Color
from compas.geometry import Polyline
from compas.scene import Scene
from compas_nest import nest_geo, nest_sheets, opennest_collision

BLACK = Color.from_hex("#000000")
BLUE = Color.from_hex("#0072B2")

def ring(*xy):
    return Polyline([[x, y, 0] for x, y in xy + (xy[0],)])

# 1) PARTS — more than one sheet can hold; rotations limits the angles of one part (0 = free, 2 = 0/180 deg)
geo = nest_geo()
geo.add_part(ring((0, 0), (420, 0), (420, 300), (0, 300)),
             holes=[ring((60, 60), (360, 60), (360, 240), (60, 240))], copies=3, rotations=4)       # frame
geo.add_part(ring((0, 0), (360, 0), (360, 110), (110, 110), (110, 320), (0, 320)), copies=5)       # L
geo.add_part(ring((0, 0), (500, 0), (500, 90), (0, 90)), copies=6, rotations=2)                    # long strip
geo.add_part(ring((0, 0), (240, 0), (0, 200)), copies=8)                                           # triangle
geo.add_part(ring((0, 0), (110, 0), (110, 70), (0, 70)), copies=12)                                # small rectangle

# 2) SHEETS — five equal ones side by side
sheets = nest_sheets.from_size(1000, 700, count=5, gap=100)

# 3) NEST — fit_mode=0 places all parts on as few sheets as it can; the default 1 fills ONE sheet only
result = opennest_collision(iterations=1000, num_rotations=360, seed=1, pole_max=48, final_compact=1,
                            fit_mode=0, max_sheets=5, verbose=False).solve(geo, sheets)
print("sheets used:", result.n_sheets, " placed:", len(result.placed), " not placed:", len(result.unplaced))

# 4) DRAW the sheets (black) + placed parts (blue) into the Rhino document
scene = Scene()
scene.clear()
for sheet in sheets.sheets:
    scene.add(sheet["outline"], color=BLACK)
for group in result.placed_polylines():
    for part in group["parts"]:
        scene.add(part["outline"], color=BLUE)
        for hole in part["holes"]:
            scene.add(hole, color=BLUE)
scene.draw()
```
