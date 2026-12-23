# Offcuts first

Keep the rest of a sheet, and the next job starts on it. A full sheet is opened only when nothing more fits.

<figure class="shot" markdown>
[![Job 1: a sheet of black parts, its rest outlined in pink. Job 2: the same rest filled with parts, then a full sheet](img/offcuts/offcuts_rhino.webp)](img/offcuts/offcuts_rhino.webp){ target=_blank }
</figure>

**Rest** of [Nest Report](nest_report.md) goes into **Offcuts** of [Sheets](sheets.md). To keep a rest for another day, bake it.

## The definition { .fold }

<figure class="shot" markdown>
[![Grasshopper 1 definition: the output Rest of Nest Report goes into Offcuts of a second Sheets](img/offcuts/offcuts_canvas.webp)](img/offcuts/offcuts_canvas.webp){ target=_blank }
</figure>

## Good to know { .fold }

- New in release 2.108. It works with OpenNest2, OpenNestCollision and OpenNestConstructive.
- The rest is one straight cut across the sheet, behind the last part, on the side that leaves the most. Every machine can make it.
- A rest narrower than **Smallest Rest** is waste.
- Grasshopper 2: switch **Run** of job 2 on when job 1 is done.
- The [Rhino command](../rhino/index.md) does the same with the option **Rest**.

<div class="files" markdown>

<b>Example</b> [Grasshopper 1](files/offcuts/offcuts.ghx){ title="offcuts.ghx" } [Grasshopper 2](files/examples_gh2/offcuts/offcuts.ghz){ title="offcuts.ghz" }

</div>
