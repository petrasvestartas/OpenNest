# C# Examples

```csharp
// engines: nfp_nest nest_constructive
using System;
using OpenNestCore;

var nest = new Nesting { Spacing = 4 };    // parts turn to any angle; Rotations = 4: quarter turns
nest.AddSheet(new double[] { 0,0, 600,0, 600,400, 0,400 });    // as many as needed; copies: 4 is a limit
nest.AddPart(new double[] { 0,0, 120,0, 0,90 }, copies: 30);
NestingResult result = nest.Solve(Solver.Constructive);    // or NoFitPolygon, Collision
Console.WriteLine($"{result.Placed} parts on {result.SheetsUsed} sheet(s)");
```

Add `src/api/dotnet/opennest_net/opennest_net.csproj` to your program and put the libraries `nfp_nest`, `nest_physics` and `nest_constructive`
next to it. In Rhino the class is in `opennest_2.gha` (namespace `OpenNestCore`). [Full example](14_all_solvers.md).

01 to 13 call the C functions directly.

| # | Example | |
| --- | --- | --- |
| 01 | [Collision](01_collision.md) | Nest with OpenNestCollision. |
| 02 | [NFP + GA](02_nfp.md) | Nest with the no-fit polygon solver of OpenNest1 and OpenNest2. |
| 03 | [Live animation (NFP)](03_live.md) | Read the best layout while the solver runs on another thread, then stop it. |
| 04 | [Clearance offset](04_offset.md) | A gap between parts: grow the parts and shrink the sheet before nesting. |
| 05 | [Attributes](05_attributes.md) | Move a point, a text or a hole with its part. |
| 06 | [Pack (array)](06_pack_array.md) | Parts in a grid with a fixed number of columns, without nesting. |
| 07 | [Pack (distance)](07_pack_distance.md) | Parts in rows of a given width, without nesting. |
| 08 | [Text (font)](08_text.md) | Text as single lines for engraving. |
| 09 | [Multi-sheet](09_multi_sheet.md) | Several sheets with OpenNestCollision: the four values of `fit_mode`, and the check for overlaps. |
| 10 | [Constructive](10_constructive.md) | `nc_solve`: equal rectangular sheets, only the angles you list. |
| 11 | [3D nesting](11_nest_3d.md) | Pack meshes into a box. |
| 12 | [Rotation limits and fixed order](12_rotation_and_order.md) | A rotation limit per part, and the order of the parts: off, loose or strict. |
| 13 | [Zero distance and common cut lines](13_cut_lines.md) | Parts without a gap: a line that two parts share is cut once. |
| 14 | [All solvers with one class](14_all_solvers.md) | The class `Nesting`: distance, holes, rotation limits and order, the same for all three solvers. No Rhino needed. |
| 15 | [Exact fit](15_exact_fit.md) | Parts that fill a sheet exactly. `Nesting` always does this; here it is the option `exactFit` of the C function. |
| 16 | [Offcuts, rest and report](16_offcuts.md) | What is left of a sheet becomes the first sheet of the next job. With a report and cut lines. |
| 17 | [Timber plates](17_timber_plates.md) | An arch and a folding: the plates laid flat, nested, and back in their places. |

Download an example and run `run.bat` or `./run.command`: the first run builds the solvers. You need the .NET 8 SDK, CMake 3.20, git and a C++20 compiler. All functions: [C API reference](../reference.md).
