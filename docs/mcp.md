# Claude (MCP)

Tell Claude which parts you need and which sheets you have. Claude passes the job to OpenNest and gives you a checked layout as a picture
and a cutting file.

This is how it looks. Press **Play**, or step through with **Next**:

--8<-- "mcp_shelves.html"

The connection is called [MCP](https://modelcontextprotocol.io), a common protocol for such tools. The server `opennest-mcp` runs on your
own computer. Rhino is not needed.

## Install

### 1. Get uv

[uv](https://docs.astral.sh/uv/getting-started/installation/) starts the server and fetches Python by itself. Then open a terminal and run
this once:

```sh
uvx opennest-mcp --version
```

The first time it downloads the solvers, which can take a while. When it works, you see one line with a version, such as `opennest-mcp 0.2.2`.

### 2. Connect your program

=== "Claude Code"

    **With the plugin** (recommended). It holds the server and a short guide for Claude on how to nest well. Type these two lines in Claude Code:

    ```text
    /plugin marketplace add petrasvestartas/OpenNest
    /plugin install opennest@opennest
    ```

    You see `Successfully added marketplace: opennest` and `Successfully installed plugin: opennest@opennest`. Start Claude Code again.

    **Or only the server.** Type this in a terminal:

    ```sh
    claude mcp add --scope user opennest -- uvx opennest-mcp
    ```

    Without `--scope user` it works only in the folder where you typed it.

    **Check it.** `claude mcp list` in a terminal shows:

    ```text
    opennest: uvx opennest-mcp - ✔ Connected
    ```

    With the plugin the line starts with `plugin:opennest:opennest`. Inside Claude Code, type `/mcp` to see the server and its tools.

=== "Claude Desktop"

    1. Open the settings of Claude Desktop, then **Developer**, then **Edit Config**. This opens the folder with `claude_desktop_config.json`.
    2. Put this in the file. If other servers are there already, add only the line with `opennest`:

        ```json
        {
          "mcpServers": {
            "opennest": { "command": "uvx", "args": ["opennest-mcp"] }
          }
        }
        ```

    3. Quit Claude Desktop completely and start it again.
    4. **Check it.** Press the plus sign below the message box, then **Connectors**. `opennest` is in the list.

    If it is missing, Claude Desktop may not find `uvx`. Write the full path in place of `uvx`. `which uvx` shows it, on Windows `where uvx`.
    In the file a Windows path needs two backslashes: `C:\\Users\\...`.

    Always write the full path of a drawing in your message. The server cannot read a file that you only drop into the chat.

=== "Other programs"

    Any program that can start a local MCP server (stdio) works. Enter the command `uvx` with the argument `opennest-mcp`. Many programs read the
    same text as Claude Desktop:

    ```json
    {
      "mcpServers": {
        "opennest": { "command": "uvx", "args": ["opennest-mcp"] }
      }
    }
    ```

    **Check it.** The program lists five tools: `inspect_parts`, `nest`, `compare_solvers`, `pack_rows` and `validate_layout`.

### 3. Ask

Start Claude Code in the folder with your drawings and type, for example:

> Nest 20 rectangles of 200 x 100 on a sheet of 1000 x 600 mm, 3 mm apart. Save a picture as test.png.

Claude asks if it may use the tool `nest`. Allow it. After a few seconds you get the result, and `test.png` is in the folder.
A terminal does not show pictures, so ask for a `.png` file there.

!!! note "What was tested"
    Claude Code 2.1 on Linux: both ways to install, the example above with the plugin, and every talk below with the server alone. The steps for Claude Desktop follow
    [its official guide](https://modelcontextprotocol.io/docs/develop/connect-local-servers) and were not tried for this page.

## Real talks

These are recordings, not drawings of how it could be. Claude Code (model Claude Sonnet 5.6) and OpenNest did these jobs on 23 December 2026.
The questions are complete. Answers are shortened, but no word is changed; **The whole answer** shows all of it. Folder names are replaced.

Open the line with the tool name to see the settings that Claude chose. In the drawing the parts slide in one after the other for show; only
in [Parts in a given order](#parts-in-a-given-order) this is the order in which the solver placed them.

### Sizes in words, then a change

This is the talk at the [top of the page](#talk-shelves). Its second question changes the job: *leave 10 mm at the edge and use the left-over
sheet too*. You do not repeat the parts, Claude still knows them.

### A drawing with wood grain

The drawing is checked first. Then the sides are turned, so that the grain runs along them, and they may only make half turns.

--8<-- "mcp_shelf.html"

### Parts in a given order

The same 12 panels three times: free, in the order 1 to 12, and in two groups, each on its own sheet.

--8<-- "mcp_panels.html"

"In order" means that part 1 is placed first, then part 2, and so on. A small later part may still fill a gap on an earlier sheet. If a sheet
must hold certain parts only, say which ones, as in the last question.

### Which solver?

OpenNest has three solvers. If you name none, the server takes `nfp`, and also tries `collision` if that may save material. You can also let
all three do the job:

--8<-- "mcp_leaves.html"

### Cut shared edges once

If parts touch, one cut can serve two of them. The shared edges are pink:

--8<-- "mcp_doors.html"

!!! warning "Before you cut"
    - **The cut width (kerf) cannot be compensated on a shared edge**, because there is a part on both sides. Each of them loses half of it.
      For exact sizes use a distance between the parts.
    - **Parts can move once they are cut loose**, and the neighbour is then cut wrong. Use tabs, or hold the sheet down.

Straight parts of similar size save the most, round parts almost nothing. More about it: [Cut Lines](components/cut_lines.md).

## Say this, get that

| Say this | Get that | Setting |
|---|---|---|
| "What is in parts.dxf? Is anything wrong?" | List of parts, unit, open or crossing outlines | `inspect_parts` |
| "4 of part 1, 10 of part 2" | Number of copies | `copies` |
| "5 mm apart" | Distance between parts | `spacing` |
| "10 mm to the edge" | Distance to the sheet edge. Not said: same as between parts | `sheet_margin` |
| "I have 3 sheets and a left-over piece of 800 x 600. Use the piece first" | Sheets of different sizes, filled in this order | `sheets` |
| "The sheet has a hole at ..." or "Keep the clamps free" | Areas without parts | `holes` of a sheet |
| "The grain runs along the sheet and along the sides" | Sides turned along the grain, only half turns | `turn`, `rotations` 2 |
| "Do not turn the parts", "Only quarter turns" | Limit for all parts, or for single ones | `rotations` 1 or 4 |
| "Place them in the order 1, 2, 3" | Fixed order | `input_order` |
| "Let them touch and cut shared edges once" | Fewer and shorter cuts | `spacing` 0, `cut_shared_once` |
| "Compare the solvers" | Table and the best layout | `compare_solvers` |
| "Search for 3 minutes" | Often a tighter layout. Not said: 20 seconds | `time_limit` |
| "Write it as DXF and save a picture" | Files in your folder | `output_files` |
| "The drawing is in inches", "Read only the layer CUT" | Right unit, right parts | `file_options` |
| "Only lay the parts out in rows" | Overview without nesting | `pack_rows` |
| "Is layout.dxf safe to cut with 2 mm between the parts?" | Check for overlaps and distances | `validate_layout` |

Every layout is checked by separate code, not by the solver. A layout that fails the check is not written to a file.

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

In a drawing with shared edges cut once, all cuts are on the layer `CUT_LINES`, every line once and in cutting order, holes before the outline
around them. Such a drawing no longer has single parts, so `validate_layout` cannot check it and says so. Write a `.json` in the same call:
it can be checked.

## Problems and solutions

| Problem | Solution |
|---|---|
| The server does not connect at the first start | The download took too long. Run `uvx opennest-mcp --version` in a terminal, then start your program again |
| Claude says that OpenNest is still connecting | This happens in the first seconds after the start. Say "try again with OpenNest" |
| `uvx` is not found | Install uv, open a new terminal. In Claude Desktop write the full path of `uvx` |
| It works in one folder only | Add it again with `--scope user`, see [Install](#2-connect-your-program) |
| You see no picture | A terminal cannot show it. Say "save a picture as layout.png" |
| "is not an absolute path" or "There is no file" | Give the full path of the drawing, such as `/home/you/parts.dxf` |
| "has 3 broken outlines" | Outlines are open or cross themselves. Ask "where?", repair the drawing, or say "leave the broken ones out" |
| Parts are 25.4 times too large or small | The unit is wrong. Say "the drawing is in inches" or "in millimetres" |
| Parts are left out | The answer gives the reason: too large for the sheet, or no room left. Add sheets, or make the margin smaller |
| The last sheet is nearly empty | Say "search longer", "try all solvers", or give a left-over piece in place of the last sheet |
| "... exists" | Files are not overwritten. Say "replace it", or give a new name |
| Claude uses another tool or writes its own program | Say "use OpenNest" |

To remove it: `/plugin uninstall opennest@opennest`, or `claude mcp remove --scope user opennest`.

## Limits

- Local files only. The server opens no network connection and sends no usage data. The AI program you use does see the results, including
  the picture and the names of the parts.
- It reads and writes only the files named in the request, and overwrites one only when told to.
- Up to 600 seconds and 16 threads for a run (default 20 seconds, 2 threads), 20 MB for a file, 1000 different parts, 3000 copies, 200 sheets.
- Parts are never mirrored.
- Python 3.12 or newer. Rhino is not needed, and `.3dm` files are not read: export DXF from Rhino.
