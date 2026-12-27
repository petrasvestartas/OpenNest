using System;
using OpenNestCore;

var nest = new Nesting { Spacing = 4 };
foreach (var s in Polygon.Read("examples/hello/sheet.obj"))
    nest.AddSheet(s.Outline, s.Holes);
foreach (var p in Polygon.Read("examples/hello/parts.obj"))
    nest.AddPart(p.Outline, p.Holes);

var result = nest.Solve(Solver.OpenNest);
foreach (var p in result.Parts)
    Console.WriteLine($"{p.Sheet} {p.X} {p.Y} {p.Angle}");
