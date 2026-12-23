# Claude (MCP)

Ask Claude, or another AI program, to nest your parts. `opennest-mcp` gives it the OpenNest solvers. It speaks
[MCP](https://modelcontextprotocol.io), the common protocol for such tools. It runs on your computer and does not need Rhino.

## Install

You need [uv](https://docs.astral.sh/uv/getting-started/installation/). It fetches Python 3.12 or newer by itself.

Run this once. It downloads the solvers, which can take longer than some programs wait at their first start:

```sh
uvx opennest-mcp --version
```

=== "Claude Code"

    The plugin holds the server and a short skill on how to nest well. Type in Claude Code:

    ```text
    /plugin marketplace add petrasvestartas/OpenNest
    /plugin install opennest@opennest
    ```

    Only the server, without the skill:

    ```sh
    claude mcp add opennest -- uvx opennest-mcp
    ```

=== "Claude Desktop"

    Settings → Developer → Edit Config, add this and restart Claude Desktop:

    ```json
    {
      "mcpServers": {
        "opennest": { "command": "uvx", "args": ["opennest-mcp"] }
      }
    }
    ```

    If it does not find `uvx`, write its full path. `which uvx` shows it, on Windows `where uvx`.

=== "Other programs"

    Any program with local MCP servers (stdio) works. Command `uvx`, argument `opennest-mcp`.

## What you can ask

- "What is in this drawing? Is anything wrong with it?"
- "Nest parts.dxf on 2500 x 1250 sheets, 3 mm apart, and write the result as DXF."
- "The grain runs along the sheet. Parts 1 and 2 must follow it."
- "Which solver is best for this job?"
- "Nest these panels edge to edge and cut every shared edge only once."
- "Is this layout safe to cut with 2 mm between the parts?"

| Tool | What it does |
|---|---|
| `inspect_parts` | Lists parts, holes, unit and broken outlines of a drawing |
| `nest` | Places the parts, checks the result, returns a picture, writes files if asked. Can cut shared edges only once |
| `compare_solvers` | Runs the same job with every solver and compares |
| `pack_rows` | Lays parts out in rows, without nesting |
| `validate_layout` | Checks a layout for overlaps, spacing, margin and rotation limits |

Every layout is checked by separate code, not by the solver. A layout that fails the check is not written to a file.

## Four examples

The pictures come from the server. Drawing and script are in the repository:
[shelf.dxf](assets/mcp/shelf.dxf), [make_docs_examples.py](https://github.com/petrasvestartas/OpenNest/blob/main/mcp/examples/make_docs_examples.py).

### Sizes in words

> I need 6 shelves 800 x 250, 12 triangular gussets 250 x 250, 8 discs of 180 and 4 frames 400 x 400 with a 60 wide border.
> Sheets are 2500 x 1250 mm. 8 mm between parts, 15 mm to the edge.

```json title="nest"
{
  "parts": [
    {"name": "shelf", "width": 800, "height": 250, "copies": 6},
    {"name": "gusset", "outline": [[0, 0], [250, 0], [0, 250]], "copies": 12},
    {"name": "disc", "diameter": 180, "copies": 8},
    {"name": "frame", "width": 400, "height": 400, "copies": 4,
     "holes": [[[60, 60], [340, 60], [340, 340], [60, 340]]]}
  ],
  "sheets": [{"width": 2500, "height": 1250, "count": 3}],
  "spacing": 8, "sheet_margin": 15, "units": "mm", "time_limit": 30
}
```

All 30 parts fit on one sheet. Eight gussets lie inside the frames.

![30 parts on one sheet, gussets inside the frames](assets/mcp/shapes.png)

### A drawing, with wood grain

> Nest shelf.dxf: 4 sides, 4 boards, 12 knobs, 10 hooks. Plywood 1200 x 800, 4 mm apart, 10 mm to the edge. The grain runs along the
> sheet and must run along the sides and boards. Write a DXF.

Claude first looks at the drawing with `inspect_parts`. It finds four parts with their holes and one engraved line:

![The four parts of the drawing](assets/mcp/shelf_drawing.png)

The sides are drawn upright, so they are turned by 90 degrees first. After that sides and boards may only make half turns.

```json title="nest"
{
  "file": "/path/to/shelf.dxf",
  "file_options": {"part_settings": [
    {"part": 1, "copies": 4, "turn": 90, "rotations": 2},
    {"part": 2, "copies": 4, "rotations": 2},
    {"part": 3, "copies": 12},
    {"part": 4, "copies": 10}
  ]},
  "sheets": [{"width": 1200, "height": 800, "count": 4}],
  "spacing": 4, "sheet_margin": 10, "time_limit": 60,
  "output_files": ["/path/to/shelf_nested.dxf"]
}
```

All 30 parts fit on two sheets, and most of the second one is left over. The engraving moves with its part.

![Sides and boards along the grain, small parts between them](assets/mcp/shelf_nested.png)

### Which solver?

> 10 leaves, 12 clovers and 12 stars on offcuts with a cut corner. Which solver is best?

`compare_solvers` gives each solver a share of the time (here 60 seconds for all):

| Solver | Placed | Sheets | Valid |
|---|---|---|---|
| `nfp` | 34 of 34 | 2 | yes |
| `collision` | 34 of 34 | 1 | yes |
| `constructive` (OpenNestConstructive) | not run, it needs equal rectangular sheets | | |

![34 curved parts on one sheet with a cut corner](assets/mcp/curved.png)

### Cut shared edges once

> Laser, cardboard: 6 doors 400 x 300, 8 drawers 300 x 200, 12 triangles 200 x 200 and 6 strips 300 x 100 on 1500 x 1250 mm. Let the
> parts touch and cut every shared edge only once. The exact size is not critical.

```json title="nest"
{
  "parts": [
    {"name": "door", "width": 400, "height": 300, "copies": 6},
    {"name": "drawer", "width": 300, "height": 200, "copies": 8},
    {"name": "gusset", "outline": [[0, 0], [200, 0], [0, 200]], "copies": 12},
    {"name": "strip", "width": 300, "height": 100, "copies": 6}
  ],
  "sheets": [{"width": 1500, "height": 1250, "count": 2}],
  "spacing": 0, "sheet_margin": 10, "units": "mm",
  "solver": "nfp", "rotations": 4, "cut_shared_once": true, "time_limit": 30
}
```

The laser cuts 17.8 m instead of 29.4 m, 39.5 % less, and starts 18 times instead of 32. Shared edges are orange.

![32 parts that touch, shared edges orange](assets/mcp/cut_once.png)

It needs spacing 0 and works best with the solver `nfp` and 4 rotations. Straight parts of similar size save the most. Round parts
save almost nothing, and the number of starts can even grow.

!!! warning "Before you cut"
    - **The kerf cannot be compensated on a shared edge**, because there is a part on both sides. Each of them loses half of the cut width.
      For exact sizes use a spacing.
    - **Parts can move once they are cut loose**, and the neighbour is then cut wrong. Use tabs, or hold the sheet down.

In DXF and SVG all cuts are on the layer `CUT_LINES`, every line once and in cutting order, holes before the outline around them. `CUT` and
`HOLES` are not there. Such a drawing no longer has single parts, so `validate_layout` cannot check it and says so. Write a `.json` in the
same call: it can be checked. More about it: [Cut Lines](components/cut_lines.md).

## Files

| Format | Read | Write |
|---|---|---|
| DXF | Lines, arcs, circles, polylines, splines, ellipses, blocks | Layers `SHEET`, `CUT`, `HOLES`, `MARKS`. With shared edges cut once: `CUT_LINES` in place of `CUT` and `HOLES` |
| SVG | Paths and basic shapes | Same layers |
| Session file `.pb` | Polylines, see below | yes |
| JSON | COMPAS polygons and polylines, layouts of this server | Layout, to check or repeat it |
| PNG | no | Picture |

A closed curve inside a part is a hole. Lines whose ends meet are joined. Open curves inside a part, such as engraving, move with it. Arcs
become short lines, and the spacing takes that into account.

### Session files

A `.pb` file is the session format of `session_py`, `session_rust` and `laika_cpp`. The rules are those of the
[web service](api/web_service.md): closed polylines are outlines, those under a tree group named `sheets` are the sheets, all others are
parts, a polyline inside another is its hole. Transforms are applied, z is dropped. Meshes, breps and other objects are left out, and the
answer says so.

A result has one group per sheet in use, `sheet 1`, `sheet 2` and so on. It holds the outline `sheet`, the areas `keep-out` and the parts,
named `<name> #<copy>`. With shared edges cut once, a group `cut lines 1`, `cut lines 2` and so on for each sheet has the lines to cut. They
lie on the parts, so this server skips the group when it reads the file. Other readers may take closed lines in it for parts.

A component of the type `opennest` holds settings as JSON. The web service reads the first three; other readers ignore what they do not know.

| Key | Content |
|---|---|
| `spacing`, `margin`, `rotations` | Settings of the job |
| `units` | Unit of the coordinates, millimetres if missing |
| `parts` | `guid` or `name` of the outline, `copies`, `rotations` (0 = free), `turn` in degrees |
| `placements` | For a result: `guid`, `part`, `copy`, `sheet`, `x`, `y`, `angle`. Numbers count from 0, degrees, measured from the lower left corner of the sheet |

## Limits

- Local files only. The server opens no network connection and sends no usage data. The AI program you use does see the results, including
  the picture and the names of the parts.
- It reads and writes only the files named in the request, and overwrites one only when told to.
- Up to 600 seconds and 16 threads for a run (default 20 seconds, 2 threads), 20 MB for a file, 1000 different parts, 3000 copies, 200 sheets.
- Parts are never mirrored.
- Python 3.12 or newer. Rhino is not needed, and `.3dm` files are not read: export DXF from Rhino.
