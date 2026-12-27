# Examples

[`hello`](hello) is the smallest program in [Python](hello/hello.py), [C#](hello/hello.cs) and [C++](hello/hello.cpp), as shown in the [README](../README.md). It reads [`sheet.obj`](hello/sheet.obj) and [`parts.obj`](hello/parts.obj), in Python the same as JSON of COMPAS.

Two programs without Rhino, in C++ (`cpp_console`, uses [opennest.hpp](../src/api/cpp/opennest.hpp)) and in C# (`csharp_console`). Each nests a few
parts on a sheet with a hole and prints the layout.

[`cpp_files`](cpp_files/README.md) nests real data: SVG, DXF, JSON and OBJ files, or points in the source. It checks the layout and draws it. One of its
programs downloads a header; `-DOPENNEST_UV_ATLAS=OFF` leaves it out.

```bash
cmake -S examples -B examples/build            # Windows: add -A x64
cmake --build examples/build --config Release
cmake --build examples/build --target run_examples --config Release
```

## What you need

Only C# needs .NET.

| Windows | Mac | Linux |
| --- | --- | --- |
| Visual Studio 2022 with C++, then<br>`winget install Git.Git Kitware.CMake Microsoft.DotNet.SDK.8` | `xcode-select --install`<br>`brew install cmake dotnet` | `sudo apt install git g++ cmake dotnet-sdk-8.0` |

On Windows the programs are in the folder `Release` of `bin`.

## Downloads

`downloads/` has small projects in C++ and C#, one for each topic. Six of them have a page on the website, for example
[from drawing to cutting](https://petrasvestartas.github.io/OpenNest/api/cpp/18_fabrication/); the others show single C functions and are tests.
After a change: `python tools/docs/pack_examples.py`, `python tools/docs/gen_example_docs.py`.
