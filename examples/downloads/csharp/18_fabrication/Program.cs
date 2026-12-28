// 18 fabrication: timber plates with slanted edges, from both faces to the path of a leaning tool.
// The plates of the Annen arch. Research: IBOIS, EPFL
// engines: nfp_nest nest_physics nest_constructive
using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using OpenNestCore;

CultureInfo.CurrentCulture = CultureInfo.InvariantCulture; // a point in every number

const double Thickness = 40;
const double Diameter = 16;

// 1. the lower and the upper face of every plate, both seen from above
List<Polygon> below = Polygon.Read("annen_below.json");
List<Polygon> above = Polygon.Read("annen_above.json");

// 2. the way of the tool around every plate, and the room it needs on the sheet
Nesting nest = new Nesting { Kerf = Diameter, Margin = Diameter };
nest.AddSheet(new double[] { 0, 0, 5000, 0, 5000, 2000, 0, 2000 });

List<ToolPath> paths = new List<ToolPath>();

for (int i = 0; i < below.Count; i++)
{
    paths.Add(new ToolPath(below[i], above[i], Thickness, Diameter));
    Polygon room = paths[i].Room();
    nest.AddPart(room.Outline, room.Holes);
}

// 3. nest, both sheets at once: better for few large parts
nest.Fit = 2;
NestingResult result = nest.Solve(Solver.Collision);
Console.WriteLine($"{result.Placed} plates on {result.SheetsUsed} sheets");

// 4. the path where the plates lie: the tip of the tool and its direction
using StreamWriter file = new StreamWriter("annen_path.csv");
file.WriteLine("sheet,plate,move,x,y,z,ax,ay,az");

foreach (NestedPart plate in result.Parts)
{
    int number = 0;

    foreach (ToolMove move in paths[plate.Part].Moves(plate))
    {
        foreach (double[] pose in move.Poses)
            file.WriteLine($"{plate.Sheet},{plate.Part},{number},{string.Join(",", pose)}");

        number++;
    }
}

// 5. check before cutting: does the leaning tool damage a neighbour or leave material
using CheckCuts check = result.Check();

for (int i = 0; i < below.Count; i++)
    check.Faces(i, below[i], above[i], Thickness);

foreach (Finding fault in check.Run())
    Console.WriteLine(fault.Text);

Console.WriteLine(check.Summary);
