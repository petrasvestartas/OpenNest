# Command line

OpenNest without Rhino, with the collision solver: one JSON job in, one JSON result out. Built from source.

## opennest_job

Build and run it from the repository root (on Windows add `-A x64` and `--config Release`):

```sh
cmake -S src/cpp/command_line -B build/opennest_job -DCMAKE_BUILD_TYPE=Release
cmake --build build/opennest_job -j
./build/opennest_job/opennest_job src/cpp/command_line/examples/clearance.json result.json
```

The repository has two example jobs:
[small.json](https://github.com/petrasvestartas/OpenNest/blob/main/src/cpp/command_line/examples/small.json) (mixed parts,
sheet with a hole) and
[clearance.json](https://github.com/petrasvestartas/OpenNest/blob/main/src/cpp/command_line/examples/clearance.json) (spacing
and margin).

## A job

```json
{
  "schema": "opennest.job/1",
  "units": "mm",
  "spacing": 10,
  "margin": 15,
  "parts": [
    {"id": "A", "qty": 4, "rotations": 0,
     "outer": [[0, 0], [200, 0], [200, 100], [0, 100]],
     "holes": [[[50, 25], [150, 25], [150, 75], [50, 75]]]}
  ],
  "sheets": [
    {"id": "steel", "count": 2, "outer": [[0, 0], [1000, 0], [1000, 500], [0, 500]]}
  ],
  "params": {"fit_mode": 0, "iter_budget": 1000, "seed": 1},
  "limits": {"wall_seconds": 600}
}
```

| Key | Meaning |
| --- | --- |
| `spacing` | Smallest distance between two parts. This is the gap itself, not half of it. |
| `margin` | Smallest distance from a part to a sheet edge or sheet hole. A sheet that is too small for it is not used and listed in `sheets_not_used`. |
| `parts[].rotations` | `0` any angle, `N` only N angles, `1` as drawn |
| `parts[].holes` | Holes; small parts may go into them |
| `sheets[].count` | Number of equal sheets. The outline can be any simple polygon. |
| `params.fit_mode` | `0` fewest sheets, `1` one sheet, `2` global bin pack, `3` group & fill. See [Fit](../components/sheets_and_clearance.md#fit). |
| `params.iter_budget` | Solver rounds, 4000 by default. Below 500 is a quick preview. |
| `limits.wall_seconds` | Time limit |

Unknown keys are refused, so a typing error cannot go unnoticed. The
[format page](https://github.com/petrasvestartas/OpenNest/blob/main/src/cpp/command_line/FORMAT.md) lists every parameter.

## The result

```json
{
 "schema": "opennest.result/1",
 "status": "ok",
 "strategy_used": "sheet by sheet",
 "n_sheets": 1,
 "quality": {"clean": true, "overlap_pairs": 0, "out_of_bounds": 0, "unplaced": 0, "demoted": 0},
 "placements": [
  {"part": "A", "copy": 0, "sheet": 0, "sheet_id": "steel", "sheet_copy": 0, "tx": 251.7, "ty": 334.8, "angle": -0.937}
 ]
}
```

- To place a part, rotate it about the origin by `angle` (radians, counter-clockwise), then move it by `(tx, ty)`.
- `status` is `ok`, `partial` (some parts fit on no sheet), `cancelled` (stopped early, best layout kept) or `error`.
- `sheet` is `-1` for a part that was not placed.
- With `fit_mode` 2 or 3 the worker first makes a quick *sheet by sheet* layout, in at most 40 % of the time limit, and
  then tries to improve it. You get the better of the two; `strategy_used` says which.

## Options

| Option | Meaning |
| --- | --- |
| `--events <file>` | Write progress, one JSON object per line |
| `--events-layout` | Add the current layout to each progress line |
| `--interval <s>` | Seconds between progress lines. _Default: 2._ |
| `--max-wall <s>` | Upper time limit. The job can only lower it. |
| `--cancel-file <path>` | Stop and keep the best layout as soon as this file exists |
| `--quiet` | No messages |

Use `-` as file name to read the job from standard input or write the result to standard output.
Exit codes: `0` finished, `1` error, `2` wrong usage, `124` stopped early.
