# C++

```cpp
--8<-- "hello.cpp"
```

[`sheet.obj`](https://github.com/petrasvestartas/OpenNest/blob/main/examples/hello/sheet.obj) and [`parts.obj`](https://github.com/petrasvestartas/OpenNest/blob/main/examples/hello/parts.obj) lie beside the program. The other solvers: `solver::collision`, `solver::constructive`.

One header, [`opennest.hpp`](https://github.com/petrasvestartas/OpenNest/blob/main/src/api/cpp/opennest.hpp); it has every option. The engine libraries lie next to the program: [build from source](../../developing.md).

## Examples

| | |
| --- | --- |
| [From drawing to cutting](18_fabrication.md) | Kerf, grain, the path of the tool and a check |
| [Files](files.md) | SVG, DXF, JSON and OBJ |
| [Timber plates](17_timber_plates.md) | From 3D plates to sheets and back |
| [Live animation](03_live.md) | See the layout while the solver runs |
| [3D nesting](11_nest_3d.md) | Meshes in a box |

You need CMake 3.20, git and a C++20 compiler.

More, with the plain C functions: [sources](https://github.com/petrasvestartas/OpenNest/tree/main/examples/downloads/cpp), [C API reference](../reference.md).
