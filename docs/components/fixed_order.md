# Nest in a given order

Switch on **Input Order** when the first sheet must hold the first parts.

--8<-- "order_page.html"

A later part may fill a gap on an earlier sheet (pink outline). A part that fits nowhere is left out.

## Where to switch it on

| Interface | Setting |
| --- | --- |
| [OpenNest2](opennest2.md) | Option **Input Order**: On |
| [NestOptions](nest_options.md) | **Input Order**: 1 |
| [OpenNest1](opennest1.md) | **Input Order**: True |
| [Rhino command](../rhino/index.md) | Engine NFP, **InputOrder**: Yes; the order in which you pick the parts |
| [compas_nest](https://github.com/petrasvestartas/compas_nest) | `input_order=True` |
| [MCP server](../mcp.md) | `input_order: true` |

OpenNestCollision and OpenNestConstructive do not have it. **Keep Order** on Geometry only sorts the output.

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
          "input_order": true
        }
        ```

??? note "Later parts must not go back to earlier sheets"

    Nest in groups; each group gets its own sheets.

    | Interface | How |
    | --- | --- |
    | Grasshopper 1 | One data-tree branch per group, **Batch** on. See [Batches](sheets_and_clearance.md#batches). |
    | Grasshopper 2 | One OpenNest2 component per group |
    | Others | Nest each group on its own |

## Example file

- [⬇ fixed_order.ghx](files/fixed_order/fixed_order.ghx) (Grasshopper 1)
- [⬇ fixed_order.ghz](files/examples_gh2/fixed_order/fixed_order.ghz) (Grasshopper 2)

??? note "Pictures from Rhino"

    <figure class="shot" markdown>
    [![Rhino with numbered parts on sheets, and the definition in Grasshopper 1](img/fixed_order/workspace.webp)](img/fixed_order/workspace.webp){ target=_blank }
    <figcaption markdown>**Input Order** on. Click a picture to see it in full size.</figcaption>
    </figure>

    === "Grasshopper 1"

        <figure class="shot" markdown>
        [![Grasshopper 1 definition with two OpenNest2 components](img/fixed_order/fixed_order_canvas.webp)](img/fixed_order/fixed_order_canvas.webp){ target=_blank }
        <figcaption markdown>Top: on. Bottom: off. The panels show the sheet of every part.</figcaption>
        </figure>

        <figure class="shot" markdown>
        [![Numbered parts on four sheets, in their order](img/fixed_order/fixed_order_on_rhino.webp)](img/fixed_order/fixed_order_on_rhino.webp){ target=_blank }
        <figcaption markdown>On: in the given order.</figcaption>
        </figure>

        <figure class="shot" markdown>
        [![Numbered parts on three sheets, mixed](img/fixed_order/fixed_order_off_rhino.webp)](img/fixed_order/fixed_order_off_rhino.webp){ target=_blank }
        <figcaption markdown>Off: one sheet less, numbers mixed.</figcaption>
        </figure>

    === "Grasshopper 2"

        <figure class="shot" markdown>
        [![Grasshopper 2 definition with two OpenNest2 components](img/fixed_order/gh2_fixed_order_canvas.webp)](img/fixed_order/gh2_fixed_order_canvas.webp){ target=_blank }
        <figcaption markdown>The same file in Grasshopper 2.</figcaption>
        </figure>

        <figure class="shot" markdown>
        [![Numbered parts on four sheets, in their order](img/fixed_order/gh2_fixed_order_rhino.webp)](img/fixed_order/gh2_fixed_order_rhino.webp){ target=_blank }
        <figcaption markdown>On: the same result.</figcaption>
        </figure>
