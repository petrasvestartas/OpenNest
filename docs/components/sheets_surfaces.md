# Sheets (Surfaces)

Defines the sheets to nest onto from planar surfaces instead of polylines; holes come from the surface boundaries.

## Example

**Files to download:**

- [⬇ sheet_surface.ghx](files/sheets_surfaces/sheet_surface.ghx) (Grasshopper 1)
- [⬇ sheet_surface.ghz](files/examples_gh2/sheets_surfaces/sheet_surface.ghz) (Grasshopper 2)

=== "Grasshopper 1"

    <figure class="shot" markdown>
    [![Grasshopper 1 definition with Sheets (Surfaces), Geometry (Surfaces) and OpenNestCollision](img/sheets_surfaces/sheet_surface_canvas.webp)](img/sheets_surfaces/sheet_surface_canvas.webp){ target=_blank }
    <figcaption markdown>Pack Objects lays the sheet surfaces flat, then they go into **Surfaces**. Click a picture to see it in full size.</figcaption>
    </figure>

    <figure class="shot" markdown>
    [![Small parts nested on sheets with holes](img/sheets_surfaces/sheet_surface_rhino.webp)](img/sheets_surfaces/sheet_surface_rhino.webp){ target=_blank }
    <figcaption markdown>The sheets keep the shape and the holes of the surfaces, and parts stay out of the holes.</figcaption>
    </figure>

=== "Grasshopper 2"

    <figure class="shot" markdown>
    [![Grasshopper 2 definition with Sheets (Surfaces) and OpenNest2](img/sheets_surfaces/gh2_sheet_surface_canvas.webp)](img/sheets_surfaces/gh2_sheet_surface_canvas.webp){ target=_blank }
    <figcaption markdown>The Grasshopper 2 example uses OpenNest2. Click a picture to see it in full size.</figcaption>
    </figure>

    <figure class="shot" markdown>
    [![80 parts nested on one sheet](img/sheets_surfaces/gh2_sheet_surface_rhino.webp)](img/sheets_surfaces/gh2_sheet_surface_rhino.webp){ target=_blank }
    <figcaption markdown>The result in Rhino.</figcaption>
    </figure>

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Surfaces** | Brep | list | Planar surfaces with optional holes. Curved edges become polylines that stay inside the sheet. Up to release 2.96 edges must be straight. |
| **Gap** | Number | list | Distance between the sheets when they are laid out; one value, or X and Y. _Default: 0.1._ |
| **Rows** | Number | list | Number of sheets per row; a list sets each row in turn. Empty = one row. |
| **Count** | Number | list | **Total** number of sheets, not copies of each; only the first value is used. _Default when unwired: 1._ |
| **Offset** | Number | item | Inward MARGIN for nesting (model units; 0 = OFF, fast). Parts keep this setback from the sheet edge; any sheet holes grow by it. _Default: 0._ |

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **Sheets** | Generic | OpenNest nest_sheets data type. |
| **Polylines** | Curve | Sheet boundary polylines. |
