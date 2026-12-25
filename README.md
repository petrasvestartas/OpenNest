# OpenNest

**Packs parts onto sheets with little waste**, for laser, CNC and water jet cutting. For Rhino, Grasshopper, Python, .NET, C++ and AI assistants.

[![Support me on Ko-fi](docs/assets/support.svg)](https://ko-fi.com/petrasvestartas)

![Blocks of a shell, nested inside the outline of a rhino head](docs/assets/shell_to_rhino.png)

**[Documentation and examples](https://petrasvestartas.github.io/OpenNest/)**

## Install

| For | How |
|---|---|
| **Rhino 8 and 9** | Command `PackageManager`, search **OpenNest** |
| **Python** | `pip install compas_nest` |
| **AI assistants** | See below |
| **.NET, C++** | [C# API](https://petrasvestartas.github.io/OpenNest/api/csharp/), [C++ API](https://petrasvestartas.github.io/OpenNest/api/cpp/) |

### AI assistants (MCP)

1. Install [uv](https://docs.astral.sh/uv/getting-started/installation/) and open a new terminal.

    Windows: `powershell -ExecutionPolicy ByPass -c "irm https://astral.sh/uv/install.ps1 | iex"`<br>
    Mac, Linux: `curl -LsSf https://astral.sh/uv/install.sh | sh`

2. Download the solvers once (330 MB): `uvx opennest-mcp --version`

3. Add the server:

    Claude Code: `claude mcp add opennest -- uvx opennest-mcp`<br>
    Codex: `codex mcp add opennest -- uvx opennest-mcp`<br>
    Antigravity: `agy mcp add opennest uvx opennest-mcp`

**Update:** `uvx opennest-mcp@latest --version`, then start your program again. The settings stay as they are.

[Guide for AI assistants](https://petrasvestartas.github.io/OpenNest/mcp/)

## License

[MIT](LICENSE), by Petras Vestartas. Built on published nesting methods: [CREDITS.md](CREDITS.md).
