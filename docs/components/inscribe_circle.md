# Inscribed Circle

Finds the largest circle that fits inside each closed polyline.

## Example

**Files to download:**

- [⬇ inscribed_circle.ghx](files/inscribe_circle/inscribed_circle.ghx) (Grasshopper 1)
- [⬇ inscribed_circle.ghz](files/examples_gh2/inscribe_circle/inscribed_circle.ghz) (Grasshopper 2)

![inscribe_circle — inscribed_circle](img/inscribe_circle/inscribed_circle.png)

![inscribe_circle — inscribed_circle_screenshot](img/inscribe_circle/inscribed_circle_screenshot.png)

## Inputs

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Polylines** (P) | Curve | list | Closed polylines to inscribe a circle in; smooth curves must be converted to polylines first |
| **Tolerance** (T) | Number | item | Precision of the fit _Default: 10._ |

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **Circle** (C) | Circle | Largest inscribed circle |
