# OpenNest

**Packs parts onto sheets with little waste**, for laser, CNC and water jet cutting. For Rhino, Grasshopper, Python, C#, C++ and AI assistants.

[<img src="docs/assets/support.png" alt="Support me on Ko-fi" height="60">](https://ko-fi.com/petrasvestartas)

| | |
|---|---|
| **OpenNest2**, [tangram.svg](examples/cpp_files/data/tangram.svg)<br><img src="docs/assets/readme/tangram.svg" alt="Seven pieces fill the square" width="420"> | **OpenNestConstructive**, [boxes.svg](examples/cpp_files/data/boxes.svg)<br><img src="docs/assets/readme/boxes.svg" alt="Twelve boxes fill three sheets" width="420"> |
| **OpenNestCollision**, [brackets.dxf](examples/cpp_files/data/brackets.dxf)<br><img src="docs/assets/readme/brackets.svg" alt="Eleven parts beside the hole of the sheet" width="420"> | **OpenNest3D**, [blocks.stl](examples/cpp_files/data/blocks.stl), [turn the result](docs/assets/readme/blocks_packed.stl)<br><img src="docs/assets/readme/blocks.webp" alt="Twenty blocks in a box" width="420"> |

**[Documentation and examples](https://petrasvestartas.github.io/OpenNest/)**

## Install

### Rhino and Grasshopper

In Rhino 8 or 9, on Windows or Mac: command `PackageManager`, search **OpenNest**.

### Python

Python 3.12 or newer, on every system:

```sh
pip install compas_nest
```

### C++ and C#

The tools first. Only C# needs .NET.

| Windows | Mac | Linux |
|---|---|---|
| Visual Studio 2022 with C++, then<br>`winget install Git.Git Kitware.CMake Microsoft.DotNet.SDK.8` | `xcode-select --install`<br>`brew install cmake dotnet` | `sudo apt install git g++ cmake dotnet-sdk-8.0` |

Then build the solvers and the examples below:

```sh
git clone --depth 1 https://github.com/petrasvestartas/OpenNest
cd OpenNest
cmake -S examples/cpp_files -B build/files
cmake --build build/files --config Release
```

### AI assistants

First [uv](https://docs.astral.sh/uv/), which starts the server:

| Windows | Mac | Linux |
|---|---|---|
| `winget install astral-sh.uv` | `brew install uv` | `curl -LsSf https://astral.sh/uv/install.sh \| sh` |

Open a new terminal, download the solvers once (330 MB), then add the server to your program:

```sh
uvx opennest-mcp --version
claude mcp add opennest -- uvx opennest-mcp     # Claude Code
codex mcp add opennest -- uvx opennest-mcp      # Codex
agy mcp add opennest uvx opennest-mcp           # Antigravity
```

[Other programs, and what you can say](https://petrasvestartas.github.io/OpenNest/mcp/)

## First nest

30 triangles on sheets of 100 x 50, 1 apart. For every triangle you get its sheet, the move and the turn about (0, 0), which comes first: in radians, in C# in degrees.

**Python**: `python examples/hello/hello.py`

```python
from compas.geometry import Polyline
from compas_nest import nest_geo, nest_sheets, opennest

parts = nest_geo()
parts.add_part(Polyline([[0, 0, 0], [20, 0, 0], [0, 10, 0], [0, 0, 0]]), copies=30)
sheets = nest_sheets.from_size(100, 50)  # as many as needed
solver = opennest(spacing=1, verbose=False)  # or opennest_collision, opennest_constructive
result = solver.solve(parts, sheets)
for part in result.placements:
    print(part["sheet_id"], part["tx"], part["ty"], part["angle"])
```

**C#**: `dotnet run --project examples/hello`

```csharp
using System;
using OpenNestCore;

var nest = new Nesting { Spacing = 1 };
nest.AddSheet(new double[] { 0,0, 100,0, 100,50, 0,50 });     // as many as needed
nest.AddPart(new double[] { 0,0, 20,0, 0,10 }, copies: 30);
var result = nest.Solve(Solver.NoFitPolygon);                 // or Collision, Constructive
foreach (var part in result.Parts)
    Console.WriteLine($"{part.Sheet}: {part.X} {part.Y} {part.Angle}");
```

**C++**: `build/files/bin/hello`, on Windows `build\files\bin\Release\hello`

```cpp
#include <iostream>
#include "opennest.hpp"

int main() {
    opennest::nesting nest;
    nest.spacing = 1;
    nest.add_sheet({{0, 0}, {100, 0}, {100, 50}, {0, 50}});   // as many as needed
    nest.add_part({{0, 0}, {20, 0}, {0, 10}}, {}, 30);        // outline, holes, copies
    auto result = nest.solve(opennest::solver::nfp);          // or collision, constructive
    for (auto& part : result.parts)
        std::cout << part.sheet << ": " << part.x << " " << part.y << " " << part.angle() << "\n";
}
```

**AI assistant**: say

> Nest parts.dxf on sheets of 2500 x 1250, 5 mm apart, and write a DXF and a picture.

**Rhino**: command `OpenNest`. **Grasshopper**: [example files](https://petrasvestartas.github.io/OpenNest/install/).

## See that it works

One small file for each solver, with the results shown at the top. The answer is easy to check by eye: the two puzzles fill their sheets again, and the other parts lie clear of each other.

```sh
build/files/bin/from_file examples/cpp_files/data/tangram.svg  --solver opennest2
build/files/bin/from_file examples/cpp_files/data/boxes.svg    --solver constructive
build/files/bin/from_file examples/cpp_files/data/brackets.dxf --solver collision
build/files/bin/pack_3d   examples/cpp_files/data/blocks.stl 100 100 70 2
```

`from_file` writes such a picture and checks overlaps, distances and edges without the solvers. It also takes [your own SVG, DXF, JSON and OBJ files](examples/cpp_files/README.md).

## License

[MIT](LICENSE), by Petras Vestartas. Built on published nesting methods: [CREDITS.md](CREDITS.md).
