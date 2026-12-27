from compas.files import read_obj
from compas.geometry import Polyline
from compas_nest import nest_geo, nest_sheets, opennest


def polygons(path):
    file = read_obj(path)
    for item in file.objects.values():
        rings = []
        for element in item.elements:
            line = file.lines[element.index].vertices
            points = [file.vertices[v.vertex] for v in line]
            rings.append(Polyline(points))
        yield rings


sheets, parts = nest_sheets(), nest_geo()
for outline, *holes in polygons("sheet.obj"):
    sheets.add_sheet(outline, holes)
for outline, *holes in polygons("parts.obj"):
    parts.add_part(outline, holes)

solver = opennest(spacing=4, verbose=False)
result = solver.solve(parts, sheets)
for p in result.placements:
    print(p["sheet_id"], p["tx"], p["ty"], p["angle"])
