from compas.geometry import Polyline
from compas_nest import nest_geo, nest_sheets, opennest

parts = nest_geo()
parts.add_part(Polyline([[0, 0, 0], [20, 0, 0], [0, 10, 0], [0, 0, 0]]), copies=30)
sheets = nest_sheets.from_size(100, 50)  # as many as needed
solver = opennest(spacing=1, verbose=False)  # or opennest_collision, opennest_constructive
result = solver.solve(parts, sheets)
for part in result.placements:
    print(part["sheet_id"], part["tx"], part["ty"], part["angle"])
