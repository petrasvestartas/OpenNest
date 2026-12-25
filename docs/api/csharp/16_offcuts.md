# 16 · Offcuts, rest and report

What is left of a sheet becomes the first sheet of the next job. With a report and cut lines.

Project: [Download `16_offcuts.zip`](downloads/16_offcuts.zip) — Windows `run.bat`, macOS/Linux `./run.command`.

```csharp
// 16 offcuts — keep the rest of a sheet, use it first in the next job, and write the report.
// engines: nfp_nest nest_physics nest_constructive
using System;
using OpenNestCore;

double[] plate = { 0,0, 1000,0, 1000,600, 0,600 };
var first = new Nesting { Spacing = 5, Margin = 10 };
first.AddSheet(plate);
first.AddPart(new double[] { 0,0, 240,0, 240,180, 0,180 }, copies: 6);
NestingResult done = first.Solve(Solver.NoFitPolygon);

double[] rest = done.Rests(gap: 5)[0];                                    // behind one straight cut; null = nothing worth keeping
Console.WriteLine("rest: " + string.Join(", ", Array.ConvertAll(rest, v => v.ToString("F0"))));

var next = new Nesting { Spacing = 5, Margin = 10, Seconds = 3 };
next.AddSheet(rest, copies: 1);                                           // exists once; sheets are filled in the order they are added
next.AddSheet(plate);                                                     // as many as needed
next.AddPart(new double[] { 0,0, 150,0, 0,120 }, copies: 40);
NestingResult result = next.Solve(Solver.Constructive);

Console.WriteLine(result.ReportText(names: new[] { "gusset" }));
Console.WriteLine($"{result.CutLines()[0].Count} lines to cut on the rest");
```
