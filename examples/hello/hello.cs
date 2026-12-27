using System;
using OpenNestCore;

var nest = new Nesting { Spacing = 4 };

foreach (var sheet in Polygon.Read("examples/hello/sheet.obj"))
    nest.AddSheet(sheet.Outline, sheet.Holes);

foreach (var part in Polygon.Read("examples/hello/parts.obj"))
    nest.AddPart(part.Outline, part.Holes);

var result = nest.Solve(Solver.OpenNest);

foreach (var part in result.Parts)
    Console.WriteLine(
        $"{part.Sheet} {part.X} {part.Y} {part.Angle}");
