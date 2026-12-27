# Examples

Two programs without Rhino, in C++ (`cpp_console`, uses [opennest.hpp](../src/api/cpp/opennest.hpp)) and in C# (`csharp_console`). Each nests a few
parts on a sheet with a hole and prints the layout.

```bash
cmake -S examples -B examples/build            # Windows: add -A x64
cmake --build examples/build --config Release
cmake --build examples/build --target run_examples --config Release
```

`downloads/` has the projects behind the pages [C++](https://petrasvestartas.github.io/OpenNest/api/cpp/),
[C#](https://petrasvestartas.github.io/OpenNest/api/csharp/) and [Python](https://petrasvestartas.github.io/OpenNest/api/python/), one for each topic.
After a change: `python tools/docs/pack_examples.py`, `python tools/docs/gen_example_docs.py`.
