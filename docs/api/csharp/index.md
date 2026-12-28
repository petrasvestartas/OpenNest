# C#

```csharp
--8<-- "hello.cs"
```

Add `src/api/dotnet/opennest_net/opennest_net.csproj` to your program and put the libraries `nfp_nest`, `nest_physics` and `nest_constructive` next to it. In Rhino the class is in `opennest_2.gha`.

## Examples

| | |
| --- | --- |
| [Kerf and fabrication](18_fabrication.md) | Annen timber plates: room for the tool, its path and a check |
| [All solvers with one class](14_all_solvers.md) | Distance, holes, rotation limits and order |
| [Offcuts, rest and report](16_offcuts.md) | The rest of a sheet is the first sheet of the next job |
| [Timber plates](17_timber_plates.md) | From 3D plates to sheets and back |
| [Live animation](03_live.md) | See the layout while the solver runs |
| [3D nesting](11_nest_3d.md) | Meshes in a box |

You need the .NET 8 SDK, CMake 3.20, git and a C++20 compiler.

More, with the plain C functions: [sources](https://github.com/petrasvestartas/OpenNest/tree/main/examples/downloads/csharp), [C API reference](../reference.md).
