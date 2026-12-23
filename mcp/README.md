# opennest-mcp

<!-- mcp-name: io.github.petrasvestartas/opennest-mcp -->

Nest parts on sheets from Claude and other AI programs. A local [MCP](https://modelcontextprotocol.io) server with the solvers of
[OpenNest](https://github.com/petrasvestartas/OpenNest). Rhino is not needed.

![Parts on one sheet, small parts inside the frames](https://raw.githubusercontent.com/petrasvestartas/OpenNest/main/docs/assets/mcp/shapes.png)

Examples, file formats and limits: **https://petrasvestartas.github.io/OpenNest/mcp/**

## Install

You need [uv](https://docs.astral.sh/uv/getting-started/installation/). Run `uvx opennest-mcp --version` once: the first download can take longer than
some programs wait.

**Claude Code**, with a skill on how to nest well:

```text
/plugin marketplace add petrasvestartas/OpenNest
/plugin install opennest@opennest
```

or only the server: `claude mcp add --scope user opennest -- uvx opennest-mcp` (without `--scope user` it works in one folder only)

**Antigravity**: `agy mcp add opennest uvx opennest-mcp`

**Codex**: `codex mcp add opennest -- uvx opennest-mcp`

**Claude Desktop** (Settings → Developer → Edit Config) and other programs with local MCP servers:

```json
{
  "mcpServers": {
    "opennest": { "command": "uvx", "args": ["opennest-mcp"] }
  }
}
```

## Tools

| Tool | What it does |
|---|---|
| `inspect_parts` | Lists parts, holes, unit and broken outlines of a drawing |
| `nest` | Places the parts, checks the result, returns a picture, writes files if asked. Can cut shared edges of touching parts only once, and write names or numbers on the parts |
| `compare_solvers` | Runs the same job with every solver and compares |
| `pack_rows` | Lays parts out in rows, without nesting |
| `validate_layout` | Checks a layout for overlaps, spacing, margin and rotation limits |

Also a guide (`opennest://guide`) and a prompt (`nest_this_file`).

Reads DXF, SVG, session files (`.pb`) and COMPAS JSON. Writes DXF, SVG, `.pb`, JSON and PNG.

Local files only, no network, no usage data. Files are overwritten only when asked. Python 3.12 or newer.

## Develop

```sh
cd mcp
uv run --group dev pytest
```

The solvers are C++ and come from [compas_nest](https://github.com/petrasvestartas/compas_nest). `desktop/` is a bundle for Claude Desktop:
`npx @anthropic-ai/mcpb pack desktop opennest.mcpb`.

MIT License.
