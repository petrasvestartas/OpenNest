# dotnet

The C# classes that call the solvers. They convert data; the calculation is in `src/cpp`.

| Folder | What is in it |
|---|---|
| `nest_lib` | the C functions of the solvers and the core as C# classes; `OpenNestCore/Nesting.cs` is the simple way in |
| `nest_rhino_lib` | Rhino geometry to plain numbers and back; only for the plug-ins |
| `opennest_net` | project of the library `opennest_net`: the files of `nest_lib` that need no Rhino |

The plug-ins compile the first two folders into `opennest_2.gha`.

```bash
dotnet build src/api/dotnet/opennest_net/opennest_net.csproj -c Release
python tools/run_tests.py --only "C# API"
```

How to use it: [C# API](https://petrasvestartas.github.io/OpenNest/api/csharp/)
