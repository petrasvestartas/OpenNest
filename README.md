# OpenNest

**Fits your parts onto as few sheets as possible.** For laser, CNC and water jet cutting. Free and open source.

[<img src="docs/assets/support.png" alt="Support me on Ko-fi" height="60">](https://ko-fi.com/petrasvestartas)

**Start with:** [Rhino and Grasshopper](#rhino-and-grasshopper) · [C++](#c) · [Python](#python) · [C#](#c-1) · [AI assistants](#ai-assistants)<br>**Read more:** [Documentation](https://petrasvestartas.github.io/OpenNest/) · [Forum](https://discourse.mcneel.com/c/grasshopper/opennest/131) · [Changes](CHANGELOG.md)

## Four solvers

<table>
<tr><th colspan="2">OpenNest (in Grasshopper: OpenNest2)</th></tr>
<tr align="center">
<td width="50%"><img src="docs/assets/readme/cardboard_shell.svg" alt="Cardboard shell, 56 plates, 2 sheets"><br><b>Cardboard shell</b><br>56 plates, 2 sheets, 4 s</td>
<td width="50%"><img src="docs/assets/readme/steel_parts.svg" alt="Steel parts, 71 parts, 1 sheet"><br><b>Steel parts</b><br>71 parts, 1 sheet, 6 s</td>
</tr>
<tr><th colspan="2">OpenNestCollision</th></tr>
<tr align="center">
<td width="50%"><img src="docs/assets/readme/strips.svg" alt="Curved strips, 48 strips, 1 sheet"><br><b>Curved strips</b><br>48 strips, 1 sheet, 19 min</td>
<td width="50%"><img src="docs/assets/readme/gaskets.svg" alt="Gaskets, 53 gaskets, 1 sheet"><br><b>Gaskets</b><br>53 gaskets, 1 sheet, 21 s</td>
</tr>
<tr><th colspan="2">OpenNestConstructive</th></tr>
<tr align="center">
<td width="50%"><img src="docs/assets/readme/furniture.svg" alt="Plywood furniture, 33 parts, 1 sheet"><br><b>Plywood furniture</b><br>33 parts, 1 sheet, 30 s</td>
<td width="50%"><img src="docs/assets/readme/kitchen.svg" alt="Kitchen cabinets, 68 panels, 4 boards"><br><b>Kitchen cabinets</b><br>68 panels, 4 boards, 20 s</td>
</tr>
<tr><th colspan="2">OpenNest3D</th></tr>
<tr align="center">
<td width="50%"><img src="docs/assets/readme/machine_parts.webp" alt="Machine parts, 72 parts, 1 box"><br><b>Machine parts</b><br>72 parts, 1 box, 0.4 s</td>
<td width="50%"><img src="docs/assets/readme/blocks.webp" alt="Blocks, 20 parts, 1 box"><br><b>Blocks</b><br>20 parts, 1 box, 1.3 s</td>
</tr>
</table>

Times on a Lenovo Legion Pro 7 (Intel Core i9-13900HX, 32 GB), Ubuntu 26.04. OpenNestConstructive uses all the time it is given.

Small parts also go into the openings of large ones. [The files of these pictures and the command for each](examples/cpp_files/README.md#the-pictures-of-the-first-page)

## Rhino and Grasshopper

For Rhino 8 and 9, on Windows and Mac.

1. Type `PackageManager` in Rhino.
2. Search **OpenNest**, press **Install**, restart Rhino.
3. Type `OpenNest`, or open an [example for Grasshopper](https://petrasvestartas.github.io/OpenNest/install/).

## C++

For Windows, Mac and Linux. You need [Git, CMake and a compiler](examples/README.md#what-you-need).

```sh
git clone https://github.com/petrasvestartas/OpenNest
cd OpenNest
cmake -S examples/cpp_files -B build/files
cmake --build build/files --config Release
build/files/bin/hello
```

It nests the steel parts of the picture. They are in the file [steel_parts.txt](examples/hello/steel_parts.txt), beside the program: one line for each sheet or part, first its outline, then its holes.

```text
sheet; 0 0 1200 0 1200 900 0 900
part; outline as x y x y ...; hole; hole
```

```cpp
#include <fstream>
#include <iostream>
#include <sstream>
#include "opennest.hpp"

opennest::Ring ring(const std::string& text) {
    std::istringstream numbers(text);
    opennest::Ring points;
    for (opennest::Point p; numbers >> p.x >> p.y;)
        points.push_back(p);
    return points;
}

int main() {
    opennest::nesting nest;
    nest.spacing = 4;
    std::ifstream file("examples/hello/steel_parts.txt");
    for (std::string line; std::getline(file, line);) {
        std::istringstream rings(line);
        std::string kind, outline, hole;
        std::vector<opennest::Ring> holes;
        std::getline(rings, kind, ';');
        std::getline(rings, outline, ';');
        while (std::getline(rings, hole, ';'))
            holes.push_back(ring(hole));
        if (kind == "sheet")
            nest.add_sheet(ring(outline), holes);
        else
            nest.add_part(ring(outline), holes);
    }

    auto result = nest.solve(opennest::solver::opennest);
    for (auto& p : result.parts)
        std::cout << p.sheet << " " << p.x << " " << p.y
                  << " " << p.angle() << "\n";
}
```

Other solvers: `solver::collision`, `solver::constructive`.

## Python

For Python 3.12 and newer, on Windows, Mac and Linux.

```sh
pip install compas_nest
```

The same parts. Save [steel_parts.txt](examples/hello/steel_parts.txt) next to your script:

```python
from compas.geometry import Polyline
from compas_nest import nest_geo, nest_sheets, opennest


def ring(text):
    n = [float(number) for number in text.split()]
    points = [[x, y, 0] for x, y in zip(n[::2], n[1::2])]
    return Polyline(points + points[:1])


parts, sheets = nest_geo(), nest_sheets()
for line in open("steel_parts.txt"):
    kind, *rings = line.split(";")
    outline, *holes = [ring(text) for text in rings]
    if kind == "sheet":
        sheets.add_sheet(outline, holes)
    else:
        parts.add_part(outline, holes)

solver = opennest(spacing=4, verbose=False)
result = solver.solve(parts, sheets)
for p in result.placements:
    print(p["sheet_id"], p["tx"], p["ty"], p["angle"])
```

Other solvers: `opennest_collision`, `opennest_constructive`.

## C#

For Windows, Mac and Linux. You need [.NET, Git, CMake and a compiler](examples/README.md#what-you-need).

```sh
git clone https://github.com/petrasvestartas/OpenNest
cd OpenNest
cmake -S examples/cpp_files -B build/files
cmake --build build/files --config Release
dotnet run --project examples/hello
```

The same parts, from the same file [steel_parts.txt](examples/hello/steel_parts.txt):

```csharp
using System;
using System.Globalization;
using System.IO;
using System.Linq;
using OpenNestCore;

var nest = new Nesting { Spacing = 4 };
var file = "examples/hello/steel_parts.txt";
foreach (var line in File.ReadLines(file))
{
    var text = line.Split(';');
    var rings = text.Skip(1).Select(Ring).ToArray();
    if (text[0] == "sheet") nest.AddSheet(rings[0], rings[1..]);
    else nest.AddPart(rings[0], rings[1..]);
}

var result = nest.Solve(Solver.OpenNest);
foreach (var p in result.Parts)
    Console.WriteLine($"{p.Sheet} {p.X} {p.Y} {p.Angle}");

static double[] Ring(string text) => text
    .Split(' ', StringSplitOptions.RemoveEmptyEntries)
    .Select(n => double.Parse(n, CultureInfo.InvariantCulture))
    .ToArray();
```

Other solvers: `Solver.Collision`, `Solver.Constructive`.

## AI assistants

OpenNest as an MCP server, for Windows, Mac and Linux.

**1.** Install [uv](https://docs.astral.sh/uv/getting-started/installation/), then open a new terminal.

Windows:

```powershell
winget install astral-sh.uv
```

Mac and Linux:

```sh
curl -LsSf https://astral.sh/uv/install.sh | sh
```

**2.** Download the solvers, about 330 MB:

```sh
uvx opennest-mcp --version
```

**3.** Add OpenNest to your assistant, with one of these lines:

```sh
claude mcp add opennest -- uvx opennest-mcp   # Claude Code
codex mcp add opennest -- uvx opennest-mcp    # Codex
agy mcp add opennest uvx opennest-mcp         # Antigravity
```

Any other program: add this to its MCP settings.

```json
{
  "mcpServers": {
    "opennest": {
      "command": "uvx",
      "args": ["opennest-mcp"]
    }
  }
}
```

**4.** Say what you need:

> Nest parts.dxf on sheets of 2500 x 1250, 5 mm apart, and write a DXF and a picture.

[Help and examples](https://petrasvestartas.github.io/OpenNest/mcp/)

## License

[MIT](LICENSE), by Petras Vestartas.
