using System;
using OpenNestCore;

Nesting nest = new Nesting { Spacing = 4 };

foreach (Polygon sheet in Polygon.Read("examples/hello/sheet.obj"))
    nest.AddSheet(sheet.Outline, sheet.Holes);

foreach (Polygon part in Polygon.Read("examples/hello/parts.obj"))
    nest.AddPart(part.Outline, part.Holes);

NestingResult result = nest.Solve(Solver.OpenNest);

foreach (NestedPart part in result.Parts)
    Console.WriteLine($"{part.Sheet} {part.X} {part.Y} {part.Angle}");
