# All solvers with one class

Distance, holes, rotation limits and order, the same for all three solvers.

[Download `14_all_solvers.zip`](downloads/14_all_solvers.zip): Windows `run.bat`, macOS and Linux `./run.command`.

```csharp
// 14 all solvers — one job for all three solvers with the class Nesting, without Rhino and without
// declaring C functions.
// engines: nfp_nest nest_physics nest_constructive
using System;
using opennest_2;
using OpenNestCore;

double[] frame =  { 0, 0, 300, 0, 300, 200, 0, 200 },
    window =  { 50, 40, 250, 40, 250, 160, 50, 160 },
    triangle =  { 0, 0, 120, 0, 0, 90 };

var nest = new Nesting
{
    Spacing = 4,
    Rotations = 4,
    Seconds = 3,
}; // 4 = quarter turns, Seconds is for Constructive

// as many as needed; copies: 6 is a limit
nest.AddSheet(new double[] { 0, 0, 600, 0, 600, 400, 0, 400 });
nest.AddPart(frame, new[] { window }, copies: 3, rotations: 2); // this part: half turns only
nest.AddPart(triangle, copies: 16);
nest.AddPart(new double[] { 0, 0, 500, 0, 500, 150, 0, 150 }, copies: 2); // plates
nest.AddPart(new double[] { 0, 0, 70, 0, 70, 40, 0, 40 }, copies: 8); // small ones

foreach (Solver solver in Enum.GetValues<Solver>())
{
    NestingResult result = nest.Solve(solver);
    Console.WriteLine(
        $"{solver}: placed {result.Placed}/{result.Parts.Length} on {result.SheetsUsed} sheet(s)"
    );
}

// order of the parts, not with Collision
foreach (PartOrder order in Enum.GetValues<PartOrder>())
{
    nest.Order = order;
    NestingResult result = nest.Solve(Solver.NoFitPolygon);
    Console.WriteLine(
        $"order {order}: sheets " + string.Join(" ", Array.ConvertAll(result.Parts, p => p.Sheet))
    );

    if (order != PartOrder.Strict)
        continue;

    // Apply moves the outline, or anything drawn on the part
    NestedPart first = Array.Find(result.Parts, p => p.Part == 1);
    Console.WriteLine(
        $"first triangle at {first.Angle:F0} deg: "
            + string.Join(", ", Array.ConvertAll(first.Apply(triangle), v => v.ToString("F1")))
    );
}
```
