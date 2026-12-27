# From drawing to cutting

68 panels of a kitchen on four boards: kerf, grain, the path of the tool and a check.

<figure class="shot" markdown>
[![Drawing of the nest: black panels, the path of the tool in pink](../img/fabrication.svg)](../img/fabrication.svg){ target=_blank }
<figcaption>Drawing</figcaption>
</figure>

The path is the middle of the cut: set the kerf offset of your cutting software to 0. The [check](../../components/check.md) is geometry only, so make a test cut first.

[Download `18_fabrication.zip`](downloads/18_fabrication.zip): Windows `run.bat`, macOS and Linux `./run.command`.

```csharp
// 18 fabrication: from the drawing to the path of the tool, for the panels of a kitchen.
// engines: nfp_nest nest_physics nest_constructive
using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using OpenNestCore;

CultureInfo.CurrentCulture = CultureInfo.InvariantCulture; // a point in every number

// 1. one cut of 8 mm between two panels, 10 mm to the edge of the board
Nesting nest = new Nesting { Kerf = 8, Margin = 10 };

// 2. boards, as many as needed, and panels with the grain along x
nest.AddSheet(new double[] { 0, 0, 2800, 0, 2800, 2070, 0, 2070 });

foreach (Polygon panel in Polygon.Read("kitchen.json"))
{
    int number = nest.AddPart(panel.Outline, panel.Holes);
    nest.Grain(number, 0);
}

// 3. nest
NestingResult result = nest.Solve(Solver.OpenNest);
Console.WriteLine($"{result.Placed} panels on {result.SheetsUsed} boards");

// 4. the path of the tool, a line that two panels share is cut once
List<double[]>[] boards = result.CutLines();

// 5. check before cutting
using CheckCuts check = result.Check();
check.Lines(boards.SelectMany(lines => lines).ToList());

foreach (Finding fault in check.Run())
    Console.WriteLine(fault.Text);

Console.WriteLine(check.Summary);

// 6. one line of the file for every line to cut
using StreamWriter file = new StreamWriter("kitchen_path.csv");

for (int board = 0; board < boards.Length; board++)
    foreach (double[] line in boards[board])
        file.WriteLine(board + "," + string.Join(",", line));
```
