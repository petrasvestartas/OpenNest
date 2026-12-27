from compas.geometry import Polyline
from compas_nest import nest_geo, nest_sheets, opennest


def ring(text):
    n = [float(number) for number in text.split()]
    points = [[x, y, 0] for x, y in zip(n[::2], n[1::2])]
    return Polyline(points + points[:1])


parts, sheets = nest_geo(), nest_sheets()
for line in open("steel_parts.txt"):
    kind, *rings = line.split(";")
    outline, *holes = [ring(text) for text in rings]
    if kind == "sheet":
        sheets.add_sheet(outline, holes)
    else:
        parts.add_part(outline, holes)

solver = opennest(spacing=4, verbose=False)
result = solver.solve(parts, sheets)
for p in result.placements:
    print(p["sheet_id"], p["tx"], p["ty"], p["angle"])
