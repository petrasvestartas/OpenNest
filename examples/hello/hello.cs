using System;
using OpenNestCore;

var nest = new Nesting { Spacing = 1 };
nest.AddSheet(new double[] { 0,0, 100,0, 100,50, 0,50 });     // as many as needed
nest.AddPart(new double[] { 0,0, 20,0, 0,10 }, copies: 30);
var result = nest.Solve(Solver.NoFitPolygon);                 // or Collision, Constructive
foreach (var part in result.Parts)
    Console.WriteLine($"{part.Sheet}: {part.X} {part.Y} {part.Angle}");
