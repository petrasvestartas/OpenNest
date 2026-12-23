# Inscribed Circle

Finds the largest circle inside an outline, a good place for a label.

--8<-- "player_inscribed_circle.html"

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Polylines** (P) | Curve | list | Closed polylines. Turn smooth curves into polylines first. |
| **Tolerance** (T) | Number | item | Higher = finer. The radius is at most 1/T units or 0.1 % of the width too small. _Default: 10._ |

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **Circle** (C) | Circle | The circle |

## Example files

- [⬇ inscribed_circle.ghx](files/inscribe_circle/inscribed_circle.ghx) (Grasshopper 1)
- [⬇ inscribed_circle.ghz](files/examples_gh2/inscribe_circle/inscribed_circle.ghz) (Grasshopper 2)
