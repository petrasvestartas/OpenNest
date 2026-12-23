# Sheets

Defines the sheets to nest onto (with optional holes) from closed polylines; supports gap, rows and copies.

## Example

**Files to download:**

- [⬇ sheets.ghx](files/sheets/sheets.ghx) (Grasshopper 1)

<figure class="shot" markdown>
[![Rhino with five irregular nested sheets on the left and the Sheets definition in Grasshopper 1 on the right](img/sheets/workspace.webp)](img/sheets/workspace.webp){ target=_blank }
<figcaption markdown>The whole workspace: the nested sheets in Rhino, the definition in Grasshopper. Click a picture to see it in full size.</figcaption>
</figure>

<figure class="shot" markdown>
[![Grasshopper 1 definition with Sheets, Geometry and OpenNest2](img/sheets/sheets_canvas.webp)](img/sheets/sheets_canvas.webp){ target=_blank }
<figcaption markdown>Three outlines with holes go into **Polylines**. **Gap**, **Rows**, **Copies** and **Offset** have sliders.</figcaption>
</figure>

<figure class="shot" markdown>
[![Square parts nested on five irregular sheets with holes](img/sheets/sheets_rhino.webp)](img/sheets/sheets_rhino.webp){ target=_blank }
<figcaption markdown>Irregular sheets. The solver keeps the parts out of the holes, and **Offset** keeps them away from the edges.</figcaption>
</figure>

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Polylines** | Curve | tree | Closed sheet outlines. Curved ones become polylines that stay inside the sheet. A curve inside another one in the same branch is a hole (keep-out). An open polyline is closed with a straight line, other open curves are left out; both give a warning. Up to release 2.96 only polylines work. |
| **Gap** | Number | list | Distance between the sheets when they are laid out; one value, or X and Y. _Default: 0.1._ |
| **Rows** | Number | list | Number of sheets per row; a list sets each row in turn. Empty = one row. |
| **Copies** | Number | item | **Total** number of sheets, not copies of each: with several different sheets they are repeated in turn until this number is reached. _Default when unwired: 100_, so set it if you have fewer. |
| **Offset** | Number | item | Inward MARGIN for nesting (model units; 0 = OFF, fast). Parts keep this setback from the sheet edge; any sheet holes grow by it. _Default: 0._ |

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **Sheets** | Generic | OpenNest nest_sheets data type. |
| **Polylines** | Curve | Generated sheet outline polylines. |
