from compas import json_load

from compas_nest import opennest

sheets = json_load("sheet.json")
parts = json_load("parts.json")

solver = opennest(spacing=4, verbose=False)
result = solver.solve(parts, sheets)

for part in result.placements:
    print(
        part["sheet_id"],
        part["tx"],
        part["ty"],
        part["angle"],
    )
