# NestOptions

Sets the options of a solver from the canvas. A wired option wins over the same option on the component.

--8<-- "player_nest_options.html"

## Inputs

The first input chooses the solver. The other inputs change with it.

| Parameter | Type | Access | Description |
| --- | --- | --- | --- |
| **Solver** | Integer | item | `-1` Auto: follow the solver this is wired into. `0` OpenNest2. `1` OpenNestCollision. `2` OpenNestConstructive. _Default: -1._ |

Changing the solver replaces the inputs below, and their wires are lost.

### All solvers

Where there are three defaults, they are for OpenNest2, OpenNestCollision and OpenNestConstructive.

| Parameter | Type | Default | Values |
| --- | --- | --- | --- |
| **Rotations** | Integer | 4, 3600, 8 | Even steps of a full turn; 1 = not turned. For OpenNestCollision the number of start angles; parts end at any angle. |
| **Seed** | Integer | 30, 100, 100 | Another number gives another layout, the same number the same one. |
| **Element Holes** | Integer | 1 | 0 Off, 1 Fill. OpenNestCollision also 2 Fill First. |
| **Batch** | Integer | 1 | 0 Off, 1 On. See [Batches](sheets_and_clearance.md#batches). |
| **Fewer Sheets** | Integer | 1 | 0 Off, 1 On. With few parts per sheet: a search after the solve tries which parts share a sheet. |
| **Kerf** | Number | 0 | Full width of the cut. See [Kerf](sheets_and_clearance.md#kerf). |
| **Sheet Font** | Text | `MecSoft_Font-1 1` | Font name and text size of the [sheet numbers](sheets_and_clearance.md#sheet-numbers). |

### OpenNest2

| Parameter | Type | Default | Values |
| --- | --- | --- | --- |
| **Packing** | Integer | 1 | 0 Box, 1 Gravity, 2 Squeeze, 3 Bottom Left |
| **Population** | Integer | 10 | Layouts tried per generation. |
| **Mutation** | Integer | 10 | Chance of a change in the order or an angle, in percent. |
| **All Rotations** | Integer | 1 | 0 Off, 1 On. Compare up to 12 angles at each placement. |
| **Input Order** | Integer | 0 | 0 Off, 1 Loose, 2 Strict. See [Nest in a given order](fixed_order.md). |
| **Any Sheet Order** | Integer | 0 | 0 Off, 1 On. The largest sheets first are tried as well. |

### OpenNestCollision

| Parameter | Type | Default | Values |
| --- | --- | --- | --- |
| **Starts** | Integer | 1 | 1 to 64. Number of seeds to run; the best layout is kept. |
| **Poles** | Integer | 48 | 4 to 64. Circles per part that measure the overlap. More describe thin parts better. |
| **Compact** | Integer | 1 | 0 Off, 1 Bottom-Left, 2 Multi |
| **Fit** | Integer | 0 | 0 fewest sheets, 1 one sheet, 2 global bin pack, 3 group & fill. See [Fit](sheets_and_clearance.md#fit). |

### OpenNestConstructive

| Parameter | Type | Default | Values |
| --- | --- | --- | --- |
| **Extra Angles** | Integer | 1 | 0 Off, 1 On. Also line up tilted parts, and tilt parts that fit in no other way. |
| **Layout Search** | Integer | 1 | 0 Off, 1 On. Improve the best layout for most of the time. |
| **Input Order** | Integer | 0 | As for OpenNest2. |
| **Threads** | Integer | 2 | 1 to 32 |
| **Mirror** | Integer | 0 | 0 Off, 1 On. On lets parts be turned over. |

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

- **All:** `num_of_rotations`, `seed`, `element_holes`, `batch`, `font`, `fewer_sheets`, `kerf`
- **OpenNest2:** `placement_type`, `mutation`, `population`, `all_rotations`, `input_order`, `any_sheet_order`
- **OpenNestCollision:** `starts`, `poles`, `compact`, `fit`
- **OpenNestConstructive:** `extra_angles`, `layout_search`, `threads`, `mirror`, `input_order`

The solver warns about lines it does not know.

<div class="files" markdown>

<b>Example</b> [Grasshopper 1](files/nest_options/small_nest_options.ghx){ title="small_nest_options.ghx" } [Grasshopper 2](files/examples_gh2/nest_options/small_nest_options.ghz){ title="small_nest_options.ghz" }

<b>Larger example</b> [Grasshopper 1](files/nest_options/nest_options.ghx){ title="nest_options.ghx" }

</div>
