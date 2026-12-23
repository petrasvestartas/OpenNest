# Inscribed Circle

Finds the largest circle inside an outline, a good place for a label.

--8<-- "player_inscribed_circle.html"

## Inputs { .fold }

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Polylines** (P) | Curve | list | Closed polylines. Turn smooth curves into polylines first. |
| **Tolerance** (T) | Number | item | Higher = finer. The radius is at most 1/T units or 0.1 % of the width too small. _Default: 10._ |

## Outputs { .fold }

| Parameter | Type | Description |
| --- | --- | --- |
| **Circle** (C) | Circle | The circle |

<div class="files" markdown>

<b>Example</b> [Grasshopper 1](files/inscribe_circle/inscribed_circle.ghx){ title="inscribed_circle.ghx" } [Grasshopper 2](files/examples_gh2/inscribe_circle/inscribed_circle.ghz){ title="inscribed_circle.ghz" }

</div>
