# console

A C# program that calls `nfp_nest` and `nest_physics` without Rhino and writes the layouts as SVG. Build both libraries first (see
[DEVELOPING.md](../../../DEVELOPING.md)).

```bash
dotnet build src/api/console/opennest_console.csproj -c Release
dotnet src/api/console/bin/Release/net9.0/opennest_console.dll [parts.svg] [rounds]
```

Without a file it nests a set of rectangles.
