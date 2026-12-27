using System;
using System.Globalization;
using System.IO;
using System.Linq;
using OpenNestCore;

var nest = new Nesting { Spacing = 4 };
var file = "examples/hello/steel_parts.txt";
foreach (var line in File.ReadLines(file))
{
    var text = line.Split(';');
    var rings = text.Skip(1).Select(Ring).ToArray();
    if (text[0] == "sheet") nest.AddSheet(rings[0], rings[1..]);
    else nest.AddPart(rings[0], rings[1..]);
}

var result = nest.Solve(Solver.OpenNest);
foreach (var p in result.Parts)
    Console.WriteLine($"{p.Sheet} {p.X} {p.Y} {p.Angle}");

static double[] Ring(string text) => text
    .Split(' ', StringSplitOptions.RemoveEmptyEntries)
    .Select(n => double.Parse(n, CultureInfo.InvariantCulture))
    .ToArray();
