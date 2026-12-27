# Nest in a given order

Choose **Input Order** when the first sheets must hold the first parts.

![The same nine numbered parts with Off, Loose and Strict](img/fixed_order/off_loose_strict.svg)

| Input Order | What it does |
| --- | --- |
| **Off** (default) | The solver chooses the order. |
| **Loose** | Parts are placed in your order. A later part may still fill a gap on an earlier sheet. |
| **Strict** | A part that does not fit on the current sheet goes to the next sheet, and no later part goes back. |

Ten test jobs needed 5 % more sheets with Loose and 14 % more with Strict than with Off.

## Try another order

--8<-- "order_page.html"

## Where to choose it

| Interface | Setting |
| --- | --- |
| [OpenNest2](opennest2.md), [OpenNestConstructive](opennest_constructive.md) | Option **Input Order**: Off, Loose or Strict |
| [NestOptions](nest_options.md), [OpenNest1](opennest1.md) | **Input Order**: 0, 1 or 2 |
| [Rhino command](../rhino/index.md) | Engine OpenNest or Constructive, **InputOrder**; the order in which you pick the parts |
| [compas_nest](https://github.com/petrasvestartas/compas_nest) | `input_order`: `"off"`, `"loose"` or `"strict"` |
| [MCP server](../mcp.md) | `input_order`: `"off"`, `"loose"` or `"strict"` |

OpenNestCollision has no Input Order. False and True of older files mean Off and Loose.

## Good to know

- Copies of one part follow each other.
- Inside one sheet the parts may lie anywhere.
- Sheets of different sizes: a part goes to the next sheet that can take it. The sheets it skips stay empty.
- A part that fits on none of the remaining sheets, even an empty one, is left out. The parts after it are still placed.
- With **Batch** on, the order holds within each batch.

## Keep Order and Input Order

| Setting | What it fixes |
| --- | --- |
| **Keep Order** on [Geometry](geometry.md) | The order in which parts **come out**: branch 0 is your first part |
| **Input Order** on the solver | The order in which parts are **placed** |

--8<-- "player_order_of_parts.html"

=== "Grasshopper 1"

    <figure class="shot pair" markdown>
    [![Screenshot of Grasshopper 1: definition with OpenNest1 with Input Order 1](img/fixed_order/capture_gh1_canvas.webp)](img/fixed_order/capture_gh1_canvas.webp){ target=_blank }
    [![Screenshot of Rhino: the result, baked as black hatches](img/fixed_order/capture_gh1_rhino.webp)](img/fixed_order/capture_gh1_rhino.webp){ target=_blank }
    </figure>

=== "Grasshopper 2"

    <figure class="shot pair" markdown>
    [![Screenshot of Grasshopper 2: definition with OpenNest1 with Input Order 1](img/fixed_order/capture_gh2_canvas.webp)](img/fixed_order/capture_gh2_canvas.webp){ target=_blank }
    [![Screenshot of Rhino: the result, baked as black hatches](img/fixed_order/capture_gh2_rhino.webp)](img/fixed_order/capture_gh2_rhino.webp){ target=_blank }
    </figure>

## Code for compas_nest and the MCP server

=== "compas_nest"

    ```python
    from compas.geometry import Polyline
    from compas_nest import nest_geo, nest_sheets, opennest

    sizes = [
        (420, 170),
        (560, 130),
        (300, 240),
        (230, 160),
        (340, 260),
        (100, 90),
        (380, 230),
        (480, 300),
        (90, 60),
    ]

    parts = nest_geo()
    for w, h in sizes:  # the first part added is placed first
        parts.add_part(Polyline([[0, 0, 0], [w, 0, 0], [w, h, 0], [0, h, 0], [0, 0, 0]]))

    sheets = nest_sheets.from_size(1000, 570, count=5)

    solver = opennest(rotations=4, spacing=4, input_order="loose", verbose=False)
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
      "input_order": "loose"
    }
    ```

<div class="files" markdown>

<b>Example</b> [Grasshopper 1](files/fixed_order/fixed_order.ghx){ title="fixed_order.ghx" } [Grasshopper 2](files/examples_gh2/fixed_order/fixed_order.ghz){ title="fixed_order.ghz" }

<b>Keep Order</b> [Grasshopper 1](files/opennest2/order_of_parts.ghx){ title="order_of_parts.ghx" } [Grasshopper 2](files/examples_gh2/opennest2/order_of_parts.ghz){ title="order_of_parts.ghz" }

</div>
