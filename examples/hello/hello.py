from compas.geometry import Polyline
from compas_nest import nest_geo, nest_sheets, opennest

triangle = [[0, 0, 0], [20, 0, 0], [0, 10, 0], [0, 0, 0]]
parts = nest_geo()
parts.add_part(Polyline(triangle), copies=30)
sheets = nest_sheets.from_size(100, 50)

solver = opennest(spacing=1, verbose=False)
result = solver.solve(parts, sheets)
for p in result.placements:
    print(p["sheet_id"], p["tx"], p["ty"], p["angle"])
