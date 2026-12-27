# grasshopper1

The plug-in for Grasshopper 1 in Rhino 8 and 9, `opennest_2.gha`: the components in `components/` and the classes of `../dotnet`. The other two plug-ins
use it too.

Build the solvers first ([DEVELOPING.md](../../../DEVELOPING.md#3-build-the-native-engines)), the build copies them beside the `.gha`.

```bash
dotnet build src/api/grasshopper1/opennest_2.csproj -c Release
python tools/run_tests.py --only plug-in
```

The test keeps old definitions working: ids, names, inputs and outputs of the components may only be added to. No test runs a component inside Rhino;
try it there.

What each component does: [components](https://petrasvestartas.github.io/OpenNest/components/)
