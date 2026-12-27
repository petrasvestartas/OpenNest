# opennest-mcp

<!-- mcp-name: io.github.petrasvestartas/opennest-mcp -->

Nest parts on sheets from AI assistants. A local [MCP](https://modelcontextprotocol.io) server with the solvers of
[OpenNest](https://github.com/petrasvestartas/OpenNest). Rhino is not needed.

![Parts on one sheet, small parts inside the frames](https://raw.githubusercontent.com/petrasvestartas/OpenNest/main/docs/assets/mcp/shapes.png)

Examples, file formats and limits: **https://petrasvestartas.github.io/OpenNest/mcp/**

## Install

You need [uv](https://docs.astral.sh/uv/getting-started/installation/). Run `uvx opennest-mcp --version` once: the first download can take longer than
some programs wait.

**Antigravity**: `agy mcp add opennest uvx opennest-mcp`

**Codex**: `codex mcp add opennest -- uvx opennest-mcp`

**Other programs** with local MCP servers, in their MCP settings:

```json
{
  "mcpServers": {
    "opennest": { "command": "uvx", "args": ["opennest-mcp"] }
  }
}
```

**Update**: `uvx opennest-mcp@latest --version`, then start your program again. The settings stay as they are.

## Tools

| Tool | What it does |
|---|---|
| `inspect_parts` | Lists parts, holes, unit and broken outlines of a drawing |
| `nest` | Places the parts, checks the result, returns a picture, writes files if asked. Can cut shared edges of touching parts only once, and write names or numbers on the parts |
| `compare_solvers` | Runs the same job with every solver and compares |
| `pack_rows` | Lays parts out in rows, without nesting |
| `validate_layout` | Checks a layout for overlaps, spacing, margin and rotation limits, and says what would go wrong when it is cut |

Also a guide (`opennest://guide`) and a prompt (`nest_this_file`).

Reads DXF, SVG, session files (`.pb`) and COMPAS JSON. Writes DXF, SVG, `.pb`, JSON and PNG.

Files are overwritten only when asked. Python 3.12 or newer.

## Try it

Sample drawing with 35 parts: [parts.svg](https://petrasvestartas.github.io/OpenNest/assets/mcp/drawing/parts.svg). Give its full path.

- "What is in /path/to/parts.svg? Are all outlines closed?"
- "Nest the parts of /path/to/parts.svg on sheets of 1000 x 1000 mm, 3 mm apart, and write nest.dxf beside it."
- "Place 10 rectangles of 200 x 100 mm and 8 discs of 60 mm on a sheet of 1000 x 500 mm, 2 mm apart, and compare the solvers."

## Privacy

Works on your computer: no network, no usage data, your files stay where they are. The assistant sees the results.
[Privacy](https://petrasvestartas.github.io/OpenNest/mcp_privacy/)

## Develop

```sh
cd src/api/mcp
uv run --group dev pytest
```

The solvers are C++ and come from [compas_nest](https://github.com/petrasvestartas/compas_nest). `desktop/` is a desktop bundle (`.mcpb`).

MIT License.
