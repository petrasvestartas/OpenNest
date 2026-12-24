# OpenNest

[![Support me on Ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/petrasvestartas)

**Packs parts onto sheets with little waste.** Parts and sheets may have holes, and parts can lie inside the holes of others.

![Hexagon panels of a shell, nested on a sheet](docs/assets/home/shell_to_sheet.webp)

[Film](https://petrasvestartas.github.io/OpenNest/#film)

One engine in **C++**, used from:

| | |
|---|---|
| **Rhino, Grasshopper 1 and 2** | [Install](https://petrasvestartas.github.io/OpenNest/install/) with the Package Manager |
| **Python** | `pip install compas_nest`, [documentation](https://petrasvestartas.github.io/compas_nest/) |
| **.NET** | [C# API](https://petrasvestartas.github.io/OpenNest/api/csharp/) |
| **AI assistants (MCP)** | `uvx opennest-mcp`, [guide](https://petrasvestartas.github.io/OpenNest/mcp/) |
| **C++** | [C++ API](https://petrasvestartas.github.io/OpenNest/api/cpp/) |

### Install for AI assistants

1. Install [uv](https://docs.astral.sh/uv/getting-started/installation/), then open a new terminal:

    **Windows** (PowerShell)
    ```powershell
    powershell -ExecutionPolicy ByPass -c "irm https://astral.sh/uv/install.ps1 | iex"
    ```
    **Mac and Linux**
    ```sh
    curl -LsSf https://astral.sh/uv/install.sh | sh
    ```

2. Download the solvers once (about 330 MB), the same on every system: `uvx opennest-mcp --version`
3. Add the server, the same on every system. Then restart the program:

| | |
|---|---|
| **Claude Code** | `claude mcp add opennest -- uvx opennest-mcp` |
| **Codex** | `codex mcp add opennest -- uvx opennest-mcp` |
| **Antigravity** | `agy mcp add opennest uvx opennest-mcp` |

Without step 2 the first start takes too long and the assistant gives up. Claude Code adds it for the present folder; for all folders write
`claude mcp add -s user opennest -- uvx opennest-mcp`. Windows, Mac and Linux; not on Windows or Linux with ARM processors.

**Privacy:** the server works on your computer and sends nothing. [More](https://petrasvestartas.github.io/OpenNest/mcp_privacy/)

Sheets can have any shape:

![The 256 blocks of a shell, nested inside the outline of a rhino head](docs/assets/shell_to_rhino.png)

Documentation: **https://petrasvestartas.github.io/OpenNest/**

## License

OpenNest is released under the **MIT License** — see [LICENSE](LICENSE).

## Credits

Developed by Petras Vestartas.

Builds on published nesting methods — see **[CREDITS.md](CREDITS.md)**. 
