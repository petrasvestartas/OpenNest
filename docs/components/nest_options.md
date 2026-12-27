# NestOptions

Sets the options of a solver from the canvas. A wired option wins over the same option on the component.

--8<-- "player_nest_options.html"

## Inputs

The first input chooses the solver. The other inputs change with it.

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Solver** | Integer | item | `-1` Auto: follow the solver this is wired into. `0` OpenNest2. `1` OpenNestCollision. `2` OpenNestConstructive. _Default: -1._ |

When Auto is wired to several solvers, or to none, it shows the OpenNest2 options. Changing the solver replaces the inputs
below, and their wires are lost.

### OpenNest2

| Parameter | Type | Default | Values |
| --- | --- | --- | --- |
| **Rotations** | Integer | 4 | 1 to 3600. Even steps of a full turn; 1 = not turned. |
| **Packing** | Integer | 1 | 0 Box, 1 Gravity, 2 Squeeze, 3 Bottom Left |
| **Seed** | Integer | 30 | 0 to 100000. Same seed, same layout. |
| **Mutation** | Integer | 10 | 0 to 100. Chance of a change in the order or an angle, in percent. |
| **Population** | Integer | 10 | 1 to 100000. Layouts tried per generation. |
| **All Rotations** | Integer | 1 | 0 Off, 1 On. Compare up to 12 angles at each placement. |
| **Element Holes** | Integer | 1 | 0 Off, 1 Fill |
| **Batch** | Integer | 1 | 0 Off, 1 On. See [Batches](sheets_and_clearance.md#batches). |
| **Sheet Font** | Text | `MecSoft_Font-1 1` | Font name and text size of the sheet numbers. See [Sheet numbers](sheets_and_clearance.md#sheet-numbers). |
| **Input Order** | Integer | 0 | 0 Off, 1 Loose, 2 Strict. Whether the parts keep your order. See [Nest in a given order](fixed_order.md). |
| **Any Sheet Order** | Integer | 0 | 0 Off, 1 On. The largest sheets first are tried as well. |
| **Fewer Sheets** | Integer | 1 | 0 Off, 1 On. For equal sheets that hold up to about 13 parts each, or 30 without waste: a search after the solve tries which parts share a sheet. |
| **Kerf** | Number | 0 | 0 to 1000. Full width of the cut. See [Kerf](sheets_and_clearance.md#kerf). |

### OpenNestCollision

| Parameter | Type | Default | Values |
| --- | --- | --- | --- |
| **Rotations** | Integer | 3600 | 1 to 3600. Number of start angles; parts end at any angle. 1 = parts are not turned. |
| **Seed** | Integer | 100 | 0 to 100000. Change it if a run needs one sheet more than expected. |
| **Starts** | Integer | 1 | 1 to 64. Number of seeds to run; the best layout is kept. |
| **Element Holes** | Integer | 1 | 0 Off, 1 Fill, 2 Fill First |
| **Poles** | Integer | 48 | 4 to 64. Circles per part that measure the overlap. More describe thin parts better. |
| **Compact** | Integer | 1 | 0 Off, 1 Bottom-Left, 2 Multi |
| **Fit** | Integer | 0 | 0 fewest sheets, 1 one sheet, 2 global bin pack, 3 group & fill. See [Fit](sheets_and_clearance.md#fit). |
| **Batch** | Integer | 1 | 0 Off, 1 On. See [Batches](sheets_and_clearance.md#batches). |
| **Sheet Font** | Text | `MecSoft_Font-1 1` | Font name and text size of the sheet numbers |
| **Fewer Sheets** | Integer | 1 | 0 Off, 1 On. For equal sheets that hold up to about 13 parts each, or 30 without waste: a search after the solve tries which parts share a sheet. |
| **Kerf** | Number | 0 | 0 to 1000. Full width of the cut. See [Kerf](sheets_and_clearance.md#kerf). |

### OpenNestConstructive

| Parameter | Type | Default | Values |
| --- | --- | --- | --- |
| **Rotations** | Integer | 8 | 1 to 360. Even steps of a full turn; 1 = not turned. |
| **Extra Angles** | Integer | 1 | 0 Off, 1 On. Also line up tilted parts, and tilt parts that fit in no other way. |
| **Layout Search** | Integer | 1 | 0 Off, 1 On. Improve the best layout for most of the time. |
| **Seed** | Integer | 100 | 0 to 100000 |
| **Threads** | Integer | 2 | 1 to 32 |
| **Element Holes** | Integer | 1 | 0 Off, 1 Fill |
| **Mirror** | Integer | 0 | 0 Off, 1 On. On lets parts be turned over. |
| **Batch** | Integer | 1 | 0 Off, 1 On. See [Batches](sheets_and_clearance.md#batches). |
| **Sheet Font** | Text | `MecSoft_Font-1 1` | Font name and text size of the sheet numbers |
| **Input Order** | Integer | 0 | 0 Off, 1 Loose, 2 Strict. Whether the parts keep your order. See [Nest in a given order](fixed_order.md). |
| **Fewer Sheets** | Integer | 1 | 0 Off, 1 On. For equal sheets that hold up to about 13 parts each, or 30 without waste: a search after the solve tries which parts share a sheet. |
| **Kerf** | Number | 0 | 0 to 1000. Full width of the cut. See [Kerf](sheets_and_clearance.md#kerf). |

## Outputs

| Parameter | Type | Description |
| --- | --- | --- |
| **Options** | Text | One line per option, for the solver's **Options** input |

## What the options change

--8<-- "solver_settings.html"

- More **time** helps OpenNestCollision and OpenNestConstructive. OpenNest2 is close to its best after a few **Iterations**.
- More **Rotations** often do not help.
- A smaller **gap** saves the most.
- **Simplify** on [Geometry](geometry.md) makes curved parts much faster: see [Make it faster](outline_detail.md).

## A panel instead of the component

**Options** also takes plain text, one option per line as `key value`:

```text
num_of_rotations 8
placement_type 1
batch 0
```

- **OpenNest2:** `num_of_rotations`, `placement_type`, `seed`, `mutation`, `population`, `all_rotations`,
`element_holes`, `batch`, `font`, `input_order`, `any_sheet_order`, `fewer_sheets`, `kerf`.
- **OpenNestCollision:** `num_of_rotations`, `seed`, `starts`, `element_holes`,
`poles`, `compact`, `fit`, `batch`, `font`, `fewer_sheets`, `kerf`.
- **OpenNestConstructive:** `num_of_rotations`, `extra_angles`, `layout_search`,
`seed`, `threads`, `element_holes`, `mirror`, `batch`, `font`, `input_order`, `fewer_sheets`, `kerf`.

The solver warns about lines it does not know.

<div class="files" markdown>

<b>Example</b> [Grasshopper 1](files/nest_options/small_nest_options.ghx){ title="small_nest_options.ghx" } [Grasshopper 2](files/examples_gh2/nest_options/small_nest_options.ghz){ title="small_nest_options.ghz" }

<b>Larger example</b> [Grasshopper 1](files/nest_options/nest_options.ghx){ title="nest_options.ghx" }

</div>
