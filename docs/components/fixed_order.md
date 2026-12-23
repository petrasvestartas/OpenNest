# Nest in a given order

Parts are often cut, delivered and put together in a fixed order: 1, 2, 3 and so on. Then the first sheet must hold the
first parts, not a mix of all numbers. Switch on **Input Order**, and the solver places the parts one after another in
the order in which you supply them.

--8<-- "order_page.html"

## What the solver does

- **Input Order on:** part 1 is placed first, then part 2, then part 3. All copies of one part are placed directly
  after each other. Only the rotation and the position are optimised.
- **Input Order off:** the solver chooses the order that packs best. This is the default.
- **A later part may still fill a gap on an earlier sheet.** In the example, these parts have a pink outline. They take no
  space from the parts before them.
- **A part that fits nowhere is left out**, and the solver goes on with the next one.
- **It usually needs more material.** In the order 1, 2, 3 the example takes four sheets instead
  of three. In the order **Largest first** three are enough.

Only the no-fit polygon solver can do this: OpenNest2 and OpenNest1. OpenNestCollision and OpenNestConstructive have no
such option.

## If later parts must not go back

No option forbids the gaps. Nest in groups instead, for example one group per delivery. Each group gets its own
sheets, and the order holds inside the group.

| Interface | How |
| --- | --- |
| Grasshopper 1 | Give the parts as a data tree with one branch per group, and leave **Batch** on (the default). See [Batches](sheets_and_clearance.md#batches). |
| Grasshopper 2 | Groups are not used yet. Use one OpenNest2 component per group. |
| Rhino command, compas_nest, MCP server | Nest each group on its own. |

Groups need more sheets, because the last sheet of each group stays partly empty.

## Where to switch it on

| Interface | Setting |
| --- | --- |
| [OpenNest2](opennest2.md), Grasshopper 1 | **Input Order**, the last option on the component: On |
| [OpenNest2](opennest2.md), Grasshopper 2 | Option **Input Order** in the input panel: On |
| [NestOptions](nest_options.md) | Input **Input Order**: 1 |
| [OpenNest1](opennest1.md) | Input **Input Order**: True |
| [Rhino command](../rhino/index.md) `OpenNest` | Engine NFP, option **InputOrder**: Yes. The order is the order in which you pick the parts. |
| [compas_nest](https://github.com/petrasvestartas/compas_nest) | `input_order=True` in `opennest(...)` |
| [MCP server](../mcp.md) | `input_order: true` in the tool `nest` |

=== "compas_nest"

    ```python
    from compas.geometry import Polyline
    from compas_nest import nest_geo, nest_sheets, opennest

    sizes = [(420, 170), (560, 130), (300, 240), (230, 160),
             (340, 260), (100, 90), (380, 230), (480, 300), (90, 60)]

    parts = nest_geo()
    for w, h in sizes:  # the first part added is placed first
        parts.add_part(Polyline([[0, 0, 0], [w, 0, 0], [w, h, 0], [0, h, 0], [0, 0, 0]]))

    sheets = nest_sheets.from_size(1000, 570, count=5)

    solver = opennest(rotations=4, spacing=4, input_order=True, verbose=False)
    result = solver.solve(parts, sheets)

    for p in result.placements:
        print("part", p["part_index"] + 1, "on sheet", p["sheet_id"] + 1)
    ```

=== "MCP server"

    Ask in your own words:

    ```text
    Nest the parts of /path/to/pavilion.dxf on 5 sheets of 1000 x 570 mm, 4 mm apart.
    Place them in the order of the file, the first parts first.
    ```

    The assistant then calls the tool `nest` with:

    ```json
    {
      "file": "/path/to/pavilion.dxf",
      "sheets": [{"width": 1000, "height": 570, "count": 5}],
      "spacing": 4,
      "input_order": true
    }
    ```

## Input Order is not Keep Order

| Setting | Where | What it does |
| --- | --- | --- |
| **Input Order** | OpenNest2, OpenNest1 | Decides which part is **placed** first. |
| **Keep Order** | [Geometry](geometry.md) | Decides only how the **outputs** are sorted when the parts are a flat list. On: result 0 is your first part. Off: the largest part comes first. |

Input Order follows your order with Keep Order on or off. Switch both on if you also want to read the results in your
order.

## Example file

- [⬇ fixed_order.ghx](files/fixed_order/fixed_order.ghx) (Grasshopper 1)

The file holds the same 26 parts and the same settings. It nests them twice: with **Input Order** on and off. Set one
**Run** toggle to true at a time. The parts are a data tree with one branch per part, part 1 first, and each number is an
attribute of its part.

A smaller example with twelve parts and pictures from Rhino is in
[Sheets, clearance and holes](sheets_and_clearance.md#example-twelve-numbered-parts).
