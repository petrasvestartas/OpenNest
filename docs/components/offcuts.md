# Offcuts first

New in release 2.108.

Keep the rest of a sheet, and the next job starts on it. A full sheet is opened only when nothing more fits.

<figure class="shot" markdown>
[![Job 1: a sheet of black parts, its rest outlined in pink. Job 2: the same rest filled with parts, then a full sheet](img/offcuts/offcuts_rhino.webp)](img/offcuts/offcuts_rhino.webp){ target=_blank }
<figcaption markdown>**Rest** of job 1 is the first sheet of job 2.</figcaption>
</figure>

## Example

**Files to download:**

- [⬇ offcuts.ghx](files/offcuts/offcuts.ghx) (Grasshopper 1)
- [⬇ offcuts.ghz](files/examples_gh2/offcuts/offcuts.ghz) (Grasshopper 2)

=== "Grasshopper 1"

    <figure class="shot" markdown>
    [![Grasshopper 1 definition: the output Rest of Nest Report goes into Offcuts of a second Sheets](img/offcuts/offcuts_canvas.webp)](img/offcuts/offcuts_canvas.webp){ target=_blank }
    <figcaption markdown>**Rest** of [Nest Report](nest_report.md) goes into **Offcuts** of [Sheets](sheets.md). To keep a rest for another day, bake it.</figcaption>
    </figure>

=== "Grasshopper 2"

    <figure class="shot" markdown>
    [![The same definition in Grasshopper 2](img/offcuts/gh2_offcuts_canvas.webp)](img/offcuts/gh2_offcuts_canvas.webp){ target=_blank }
    <figcaption markdown>Grasshopper 2. Switch **Run** of job 2 on when job 1 is done.</figcaption>
    </figure>

It works with OpenNest2, OpenNestCollision and OpenNestConstructive.

## The rest

One straight cut across the sheet, behind the last part, on the side that leaves the most. Every machine can make it. A rest narrower
than **Smallest Rest** is waste.

The [Rhino command](../rhino/index.md) does the same with the option **Rest**.
