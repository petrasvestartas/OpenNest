# AI assistants (MCP)

Tell Claude, Antigravity, Codex or another assistant which parts and sheets you have. It nests them with OpenNest. Press **Play**:

--8<-- "mcp_shelves.html"

## Install

Install [uv](https://docs.astral.sh/uv/getting-started/installation/), then run this once. It downloads the solvers:

```sh
uvx opennest-mcp --version
```

=== "Claude Code"

    Type in Claude Code, then start it again:

    ```text
    /plugin marketplace add petrasvestartas/OpenNest
    /plugin install opennest@opennest
    ```

    **Check it:** `/mcp` lists `opennest` as connected.

    ??? plain "Without the plugin"
        ```sh
        claude mcp add --scope user opennest -- uvx opennest-mcp
        ```

        Without `--scope user` it works only in the folder where you typed it.

=== "Claude Desktop"

    Settings → Developer → Edit Config. Add this, then quit Claude Desktop and start it again:

    ```json
    {
      "mcpServers": {
        "opennest": { "command": "uvx", "args": ["opennest-mcp"] }
      }
    }
    ```

    **Check it:** plus sign below the message box → Connectors lists `opennest`.

    ??? plain "It is not in the list, or it finds no drawing"
        - Write the full path in place of `uvx`. `which uvx` shows it, on Windows `where uvx`. Windows paths need `\\` for each `\`.
        - Give the full path of a drawing. A file dropped into the chat cannot be read.
        - These steps follow the [official guide](https://modelcontextprotocol.io/docs/develop/connect-local-servers). We tested Claude Code,
          Codex and the terminal version of Antigravity, on Linux.

=== "Antigravity"

    In the terminal:

    ```sh
    agy mcp add opennest uvx opennest-mcp
    ```

    **Check it:** `agy mcp list` lists `opennest`. In the editor, open the raw MCP config and add the lines of the Claude Desktop tab.

=== "Codex"

    ```sh
    codex mcp add opennest -- uvx opennest-mcp
    ```

    **Check it:** `codex mcp list` lists `opennest`.

    ??? plain "Searches longer than a minute"
        Codex stops a tool after 60 seconds. For more, add this line under `[mcp_servers.opennest]` in `~/.codex/config.toml`:

        ```toml
        tool_timeout_sec = 600
        ```

=== "Other programs"

    Any program with local MCP servers (stdio): command `uvx`, argument `opennest-mcp`.

    **Check it:** the program lists five tools, one of them is `nest`.

## Examples

### Drawing in, nest out

A drawing goes in, a layout comes out: `nest.pb` and `nest.svg`. The SVG holds the outlines to cut and opens in any drawing program or browser.

[![In the terminal the request to nest parts.svg, beside it the drawing with 35 loose parts and the finished sheet](assets/mcp/drawing/drawing_to_nest.webp)](assets/mcp/drawing/drawing_to_nest.webp){ target=_blank }

[parts.svg](assets/mcp/drawing/parts.svg){ download } · [nest.pb](assets/mcp/drawing/nest.pb){ download } · [nest.svg](assets/mcp/drawing/nest.svg){ download } · real talk with Antigravity, opennest-mcp 0.4.0

## Talks with Claude

Real talks. Open the line with the tool name to see the settings.

### Wood grain

--8<-- "mcp_shelf.html"

### Given order

First free, then in the order 1 to 12.

--8<-- "mcp_panels.html"

### Which solver?

--8<-- "mcp_leaves.html"

### Cut shared edges once

Shared edges are pink. Each part loses half of the cut width there, and loose parts can move. [More](components/cut_lines.md)

--8<-- "mcp_doors.html"

## Say this, get that

| Say this | Get that |
|---|---|
| "What is in parts.dxf?" | Parts, unit, broken outlines |
| "4 of part 1, 10 of part 2" | Copies |
| "5 mm apart, 10 mm to the edge" | Distances |
| "Use the left-over piece of 800 x 600 first" | Different sheets, in this order |
| "Keep the clamp at ... free" | Areas without parts |
| "The grain runs along the sheet and the sides" | Only half turns |
| "Do not turn the parts" | No rotation |
| "Place them in the order 1, 2, 3" | [Fixed order](components/fixed_order.md) |
| "Finish one sheet before the next, do not mix the order" | Strict order |
| "Let them touch, cut shared edges once" | Less cutting |
| "Write the names on the parts" | Names as single lines for engraving, on their own layer |
| "Compare the solvers" | Table and best layout |
| "Search for 3 minutes" | Often a tighter layout. Normal: 20 seconds |
| "Write a DXF and a picture" | Files in your folder |
| "The drawing is in inches" | Right unit |
| "Only lay the parts out in rows" | Overview without nesting |
| "Is layout.dxf safe to cut?" | Check for overlaps and distances |

??? plain "Problems"
    | Problem | Solution |
    |---|---|
    | Does not connect | Run `uvx opennest-mcp --version`, then start your program again |
    | "Still connecting" | Say "try again with OpenNest" |
    | Works in one folder only | Add it with `--scope user` |
    | No picture in the terminal | Say "save it as layout.png" |
    | Drawing not found | Give the full path |
    | Broken outlines | Repair them, or say "leave them out" |
    | Parts 25.4 times too large or small | Say "the drawing is in inches" or "in millimetres" |
    | Parts left out | More sheets or a smaller margin |
    | Last sheet nearly empty | Say "search longer" or give a left-over piece |
    | File exists | Say "replace it", or give a new name |
    | Remove it | `/plugin uninstall opennest@opennest`, or `claude mcp remove opennest` |

??? plain "Files"
    | Format | Read | Write |
    |---|---|---|
    | DXF | Lines, arcs, polylines, splines, ellipses, blocks | Layers `SHEET`, `CUT`, `HOLES`, `MARKS`, `LABELS` |
    | SVG | Paths and basic shapes | Same layers |
    | `.pb` | Session file | Session file, and an SVG of the same name beside it |
    | JSON | COMPAS shapes, layouts | Layout, to check or repeat it |
    | PNG | no | Picture |

    - A closed curve inside a part is a hole. Open curves inside, such as engraving, move with it to `MARKS`.
    - With shared edges cut once, all cuts are on `CUT_LINES`. Check such a layout with the `.json`.

??? plain "Session files (.pb)"
    The format of `session_py`, `session_rust` and `laika_cpp`, with the rules of the [web service](api/web_service.md). Closed polylines in a
    group `sheets` are sheets, all others are parts. A result has a group for each sheet, and `cut lines 1`, `cut lines 2` with shared edges. Black faces
    below the outlines are only for viewing.

    A component of the type `opennest` holds settings as JSON:

    | Key | Content |
    |---|---|
    | `spacing`, `margin`, `rotations` | Settings of the job |
    | `units` | Unit, millimetres if missing |
    | `parts` | `guid` or `name`, `copies`, `rotations` (0 = free), `turn` in degrees |
    | `placements` | Result: `guid`, `part`, `copy`, `sheet`, `x`, `y`, `angle`. Counted from 0, from the lower left corner of the sheet |

??? plain "Limits"
    - Works on your computer, without network. Claude does see the results and names of parts.
    - 600 seconds, 16 threads, 20 MB for a file, 1000 different parts, 3000 copies, 200 sheets.
    - Parts are never mirrored. A layout that fails the check is not written.
    - No `.3dm` files: export DXF from Rhino.
