# Nest in a given order

Choose **Input Order** when the first sheets must hold the first parts.

![The same nine numbered parts with Off, Loose and Strict](img/fixed_order/off_loose_strict.svg)

| Input Order | What it does |
| --- | --- |
| **Off** (default) | The solver chooses the order. |
| **Loose** | Parts are placed in your order. A later part may still fill a gap on an earlier sheet. |
| **Strict** | A part that does not fit on the current sheet goes to the next sheet, and no later part goes back. |

Ten test jobs needed 5 % more sheets with Loose and 14 % more with Strict than with Off.

??? note "Details"

    - Copies of one part follow each other.
    - Inside one sheet the parts may lie anywhere.
    - Sheets of different sizes: a part goes to the next sheet that can take it. The sheets it skips stay empty.
    - A part that fits on none of the remaining sheets, even an empty one, is left out. The parts after it are still placed.
    - With **Batch** on, the order holds within each batch.

## Loose, step by step

--8<-- "order_page.html"

A later part may fill a gap on an earlier sheet (pink outline).

## Where to choose it

| Interface | Setting |
| --- | --- |
| [OpenNest2](opennest2.md), [OpenNestConstructive](opennest_constructive.md) | Option **Input Order**: Off, Loose or Strict |
| [NestOptions](nest_options.md), [OpenNest1](opennest1.md) | **Input Order**: 0, 1 or 2 |
| [Rhino command](../rhino/index.md) | Engine NFP or Constructive, **InputOrder**; the order in which you pick the parts |
| [compas_nest](https://github.com/petrasvestartas/compas_nest) | `input_order=True` is Loose |
| [MCP server](../mcp.md) | `input_order`: `"off"`, `"loose"` or `"strict"` |

False and True of older files mean Off and Loose. OpenNestCollision has no Input Order. **Keep Order** on Geometry only sorts the output.

??? note "Code for compas_nest and the MCP server"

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
          "input_order": "loose"
        }
        ```

## Example file

- [⬇ fixed_order.ghx](files/fixed_order/fixed_order.ghx) (Grasshopper 1)
- [⬇ fixed_order.ghz](files/examples_gh2/fixed_order/fixed_order.ghz) (Grasshopper 2)

??? note "Pictures from Rhino"

    === "Grasshopper 1"

        <figure class="shot" markdown>
        [![Grasshopper 1 definition with one OpenNest2 component](img/fixed_order/fixed_order_canvas.webp)](img/fixed_order/fixed_order_canvas.webp){ target=_blank }
        <figcaption markdown>**Input Order** is the last row of the options.</figcaption>
        </figure>

        <figure class="shot" markdown>
        [![Numbered parts on sheets, in their order](img/fixed_order/fixed_order_on_rhino.webp)](img/fixed_order/fixed_order_on_rhino.webp){ target=_blank }
        <figcaption markdown>Loose: in the given order.</figcaption>
        </figure>

    === "Grasshopper 2"

        <figure class="shot" markdown>
        [![Grasshopper 2 definition with one OpenNest2 component and Input Order on](img/fixed_order/gh2_fixed_order_canvas.webp)](img/fixed_order/gh2_fixed_order_canvas.webp){ target=_blank }
        <figcaption markdown>The same file in Grasshopper 2.</figcaption>
        </figure>

        <figure class="shot" markdown>
        [![Numbered parts on three sheets, in their order](img/fixed_order/gh2_fixed_order_rhino.webp)](img/fixed_order/gh2_fixed_order_rhino.webp){ target=_blank }
        <figcaption markdown>Loose: the same result.</figcaption>
        </figure>
