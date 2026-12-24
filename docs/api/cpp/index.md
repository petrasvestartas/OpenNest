# C++

```cpp
#include <iostream>
#include "opennest.hpp"
using namespace opennest;

int main() {
    nest_geo parts;
    parts.add_part({{0,0}, {9,0}, {9,3}, {3,3}, {3,9}, {0,9}}, 9);
    parts.add_part({{0,0}, {8,0}, {0,6}}, 12);
    parts.add_part({{0,0}, {6,0}, {6,3}, {0,3}}, 9);
    auto sheets = nest_sheets::from_size(42, 29);

    auto result = opennest_nfp().solve(parts, sheets);
    std::cout << result.placed().size() << " parts\n";
}
```

`nesting` has all three solvers, with the options and defaults of the C# class [`Nesting`](../csharp/14_all_solvers.md):

```cpp
nesting nest;
nest.spacing = 1;
nest.add_sheet({{0,0}, {42,0}, {42,29}, {0,29}}, {}, 2);
nest.add_part({{0,0}, {8,0}, {0,6}}, {}, 12);
nesting_result r = nest.solve(solver::constructive);   // or solver::nfp, solver::collision
std::cout << r.placed() << " parts on " << r.sheets_used() << " sheets\n";
```

One header: [`opennest.hpp`](https://github.com/petrasvestartas/OpenNest/blob/main/examples/cpp_console/opennest.hpp). The engine libraries lie next to the program.

## Examples with the plain C functions

Four engines with plain C functions. Every example is a small project: download it and run `run.bat` (Windows) or
`run.command` (macOS, Linux). You need CMake 3.20, git and a C++20 compiler. [C API reference](../reference.md)

| # | Example |
| --- | --- |
| 01 | [Collision](01_collision.md) |
| 02 | [NFP + GA](02_nfp.md) |
| 03 | [Live animation (NFP)](03_live.md) |
| 04 | [Clearance offset](04_offset.md) |
| 05 | [Attributes](05_attributes.md) |
| 06 | [Pack (array)](06_pack_array.md) |
| 07 | [Pack (distance)](07_pack_distance.md) |
| 08 | [Text (font)](08_text.md) |
| 09 | [Multi-sheet](09_multi_sheet.md) |
| 10 | [Constructive](10_constructive.md) |
| 11 | [3D nesting](11_nest_3d.md) |
| 12 | [Rotation limits and fixed order](12_rotation_and_order.md) |
| 13 | [Zero distance and common cut lines](13_cut_lines.md) |

## Which engine is in which example

| Engine | What it does | Examples |
| --- | --- | --- |
| `nfp_nest` | 2D, no-fit polygon + genetic algorithm, with a rectangle fast path | 02, 03, 04, 08, 12, 13 |
| `nest_physics` | 2D, collision / overlap relaxation | 01, 05, 09 |
| `nest_constructive` | 2D, constructive search. `nc_solve` alone takes identical rectangular sheets | 10 |
| `nest_spectral` | 3D, triangle meshes into a box | 11 |

06 and 07 are plain grid layouts and call no solver.

You give part and sheet polygons. You get back, per part, *rotate by an angle*, *move by (tx, ty)* and
*which sheet*. The angle is in **degrees** for `nfp_nest` and in **radians** for `np_nest` and `nc_solve`;
sheet id `-1` means the part did not fit.
