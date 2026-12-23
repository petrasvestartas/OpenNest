# 15 · Exact fit

Parts that fill a sheet exactly. `Nesting` always does this; here it is the option `exactFit` of the C function.

Project: [Download `15_exact_fit.zip`](downloads/15_exact_fit.zip) — Windows `run.bat`, macOS/Linux `./run.command`.

```csharp
// 15 exact fit — parts that fill a sheet exactly: two L and two strips on 200 x 60, without and with NfpOptions.exactFit.
// engines: nfp_nest
using System;
using System.Runtime.InteropServices;
using NfpNest;

double[] xy = { 0,0, 100,0, 100,40, 40,40, 40,60, 0,60,                   // L
                0,0, 60,0, 60,20, 0,20 };                                 // strip
double[] sheet = { 0,0, 200,0, 200,60, 0,60 };

var p = new NfpParams { placementType = 1, rotations = 4, mutationRate = 10, populationSize = 10, seed = 1, clipperScale = 1e7,
                        rotationLimit = 360, mode = 1, generations = 10, useParallel = 1, tryAllRotations = 1, exactNfp = 1 };
double[] tx = new double[4], ty = new double[4], angle = new double[4];
int[] sheetId = new int[4], part = new int[4];

for (int exact = 0; exact < 2; exact++) {
    var o = new NfpOptions { structSize = Marshal.SizeOf<NfpOptions>(), exactFit = exact };
    int placed = NfpNestWrapper.nfp_nest_ex(2, new[] { 6, 4 }, xy, new[] { 2, 2 }, null, new int[2], null, null,
                                            1, new[] { 4 }, sheet, new int[1], null, null, ref p, ref o,
                                            tx, ty, angle, sheetId, part, out _, out _);
    Console.WriteLine($"exactFit {exact}: placed {placed}/4");
}
for (int i = 0; i < 4; i++) Console.WriteLine($"  part {part[i]} ({tx[i]:F1}, {ty[i]:F1}) @ {angle[i]:F0} deg");
```
