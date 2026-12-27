# grasshopper2

The plug-in for Grasshopper 2 in Rhino 9, `opennest_gh2.rhp`. It has the components only and calls the classes of `opennest_2.gha`: both files and the
solver libraries lie in one folder. `migration/` turns components of a Grasshopper 1 file into these.

```bash
dotnet build src/api/grasshopper2/opennest_gh2.csproj -c Release      # needs .NET SDK 9
python tools/run_tests.py --only plug-in
```

The test compares names, inputs and outputs with Grasshopper 1. No test runs a component inside Rhino; try it there.
