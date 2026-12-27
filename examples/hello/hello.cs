using System;
using OpenNestCore;

var nest = new Nesting { Spacing = 1 };
nest.AddSheet(new double[] { 0,0, 100,0, 100,50, 0,50 });
nest.AddPart(new double[] { 0,0, 20,0, 0,10 }, copies: 30);

var result = nest.Solve(Solver.NoFitPolygon);
foreach (var p in result.Parts)
    Console.WriteLine($"{p.Sheet} {p.X} {p.Y} {p.Angle}");
