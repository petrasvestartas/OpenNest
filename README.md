# OpenNest

**Fits your parts onto as few sheets as possible.** For laser, CNC and water jet cutting. Free and open source.

[<img src="docs/assets/support.png" alt="Support me on Ko-fi" height="60">](https://ko-fi.com/petrasvestartas)

**Start with:** [Rhino and Grasshopper](#rhino-and-grasshopper) · [Python](#python) · [C# and C++](#c-and-c) · [AI assistants](#ai-assistants)<br>**Read more:** [Documentation](https://petrasvestartas.github.io/OpenNest/) · [Forum](https://discourse.mcneel.com/c/grasshopper/opennest/131) · [Changes](CHANGELOG.md)

## Four solvers

<table>
<tr><th colspan="2">OpenNest2</th></tr>
<tr align="center">
<td width="50%"><img src="docs/assets/readme/cardboard_shell.svg" alt="Cardboard shell, 56 plates, 2 sheets"><br><b>Cardboard shell</b><br>56 plates, 2 sheets</td>
<td width="50%"><img src="docs/assets/readme/steel_parts.svg" alt="Steel parts, 71 parts, 1 sheet"><br><b>Steel parts</b><br>71 parts, 1 sheet</td>
</tr>
<tr><th colspan="2">OpenNestCollision</th></tr>
<tr align="center">
<td width="50%"><img src="docs/assets/readme/strips.svg" alt="Curved strips, 48 strips, 1 sheet"><br><b>Curved strips</b><br>48 strips, 1 sheet</td>
<td width="50%"><img src="docs/assets/readme/gaskets.svg" alt="Gaskets, 53 gaskets, 1 sheet"><br><b>Gaskets</b><br>53 gaskets, 1 sheet</td>
</tr>
<tr><th colspan="2">OpenNestConstructive</th></tr>
<tr align="center">
<td width="50%"><img src="docs/assets/readme/reciprocal_shell.svg" alt="Reciprocal shell, 101 parts, 1 sheet"><br><b>Reciprocal shell</b><br>101 parts, 1 sheet</td>
<td width="50%"><img src="docs/assets/readme/kitchen.svg" alt="Kitchen cabinets, 68 panels, 4 boards"><br><b>Kitchen cabinets</b><br>68 panels, 4 boards</td>
</tr>
<tr><th colspan="2">OpenNest3D</th></tr>
<tr align="center">
<td width="50%"><img src="docs/assets/readme/machine_parts.webp" alt="Machine parts, 72 parts, 1 box"><br><b>Machine parts</b><br>72 parts, 1 box</td>
<td width="50%"><img src="docs/assets/readme/blocks.webp" alt="Blocks, 20 parts, 1 box"><br><b>Blocks</b><br>20 parts, 1 box</td>
</tr>
</table>

Small parts also go into the openings of large ones. [The files of these pictures and the command for each](examples/cpp_files/README.md#the-pictures-of-the-first-page)

## Rhino and Grasshopper

For Rhino 8 and 9, on Windows and Mac.

1. Type `PackageManager` in Rhino.
2. Search **OpenNest**, press **Install**, restart Rhino.
3. Type `OpenNest`, or open an [example for Grasshopper](https://petrasvestartas.github.io/OpenNest/install/).

## Python

For Python 3.12 and newer, on Windows, Mac and Linux.

```sh
pip install compas_nest
```

30 triangles, 1 apart, on sheets of 100 x 50:

```python
from compas.geometry import Polyline
from compas_nest import nest_geo, nest_sheets, opennest

triangle = [[0, 0, 0], [20, 0, 0], [0, 10, 0], [0, 0, 0]]
parts = nest_geo()
parts.add_part(Polyline(triangle), copies=30)
sheets = nest_sheets.from_size(100, 50)

solver = opennest(spacing=1, verbose=False)
result = solver.solve(parts, sheets)
for p in result.placements:
    print(p["sheet_id"], p["tx"], p["ty"], p["angle"])
```

Other solvers: `opennest_collision`, `opennest_constructive`.

## C# and C++

For Windows, Mac and Linux. You need [Git, CMake and a compiler](examples/README.md#what-you-need).

```sh
git clone https://github.com/petrasvestartas/OpenNest
cd OpenNest
cmake -S examples/cpp_files -B build/files
cmake --build build/files --config Release
```

The same 30 triangles in **C#**, run with `dotnet run --project examples/hello`:

```csharp
using System;
using OpenNestCore;

var nest = new Nesting { Spacing = 1 };
nest.AddSheet(new double[] { 0,0, 100,0, 100,50, 0,50 });
nest.AddPart(new double[] { 0,0, 20,0, 0,10 }, copies: 30);

var result = nest.Solve(Solver.NoFitPolygon);
foreach (var p in result.Parts)
    Console.WriteLine($"{p.Sheet} {p.X} {p.Y} {p.Angle}");
```

Other solvers: `Solver.Collision`, `Solver.Constructive`.

And in **C++**, run with `build/files/bin/hello`:

```cpp
#include <iostream>
#include "opennest.hpp"

int main() {
    opennest::nesting nest;
    nest.spacing = 1;
    nest.add_sheet({{0, 0}, {100, 0}, {100, 50}, {0, 50}});
    nest.add_part({{0, 0}, {20, 0}, {0, 10}}, {}, 30);

    auto result = nest.solve(opennest::solver::nfp);
    for (auto& p : result.parts)
        std::cout << p.sheet << " " << p.x << " " << p.y
                  << " " << p.angle() << "\n";
}
```

Other solvers: `solver::collision`, `solver::constructive`.

## AI assistants

For Codex, Antigravity and other assistants.

1. Install [uv](https://docs.astral.sh/uv/getting-started/installation/).
2. [Add OpenNest to your assistant](https://petrasvestartas.github.io/OpenNest/mcp/).
3. Say what you need:

> Nest parts.dxf on sheets of 2500 x 1250, 5 mm apart, and write a DXF and a picture.

## License

[MIT](LICENSE), by Petras Vestartas.
