# Kerf and fabrication

The timber plates of the Annen arch: room for the tool, its path and a check before cutting.

<figure class="shot pair" markdown>
[![Drawing: an arch of timber plates, 16 of them black](../img/timber_arch_model.webp)](../img/timber_arch_model.webp){ target=_blank }
[![Drawing of the nest: 16 black plates on two sheets, the path of the tool in pink](../img/fabrication.svg)](../img/fabrication.svg){ target=_blank }
</figure>

The tool is 16 mm wide and cuts upright, around the widest outline of a plate. The slanted edges are a second cut.

The path is the middle of the cut: set the kerf offset of your cutting software to 0. The [check](../../components/check.md) names the inside corners that a round tool cannot reach. It is geometry only, so make a test cut first.

Research: IBOIS, EPFL ([Annen](https://www.epfl.ch/labs/ibois/techtransfers/ongoing-projects/annen-head-office/)).

[Download `18_fabrication.zip`](downloads/18_fabrication.zip): Windows `run.bat`, macOS and Linux `./run.command`.

```csharp
// 18 fabrication: the timber plates of the Annen arch, from the outlines to the path of the tool.
// Research: IBOIS, EPFL
// engines: nfp_nest nest_physics nest_constructive
using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using OpenNestCore;

CultureInfo.CurrentCulture = CultureInfo.InvariantCulture; // a point in every number

// 1. a tool of 16 mm between two plates, 10 mm to the edge of the sheet
Nesting nest = new Nesting { Kerf = 16, Margin = 10 };

// 2. sheets, as many as needed, and the plates with their slots
nest.AddSheet(new double[] { 0, 0, 5000, 0, 5000, 2000, 0, 2000 });

foreach (Polygon plate in Polygon.Read("annen_plates.json"))
    nest.AddPart(plate.Outline, plate.Holes);

// 3. nest, both sheets at once: better for few large parts
nest.Fit = 2;
NestingResult result = nest.Solve(Solver.Collision);
Console.WriteLine($"{result.Placed} plates on {result.SheetsUsed} sheets");

// 4. the path of the tool: half a cut outside the outlines and inside the slots
List<double[]>[] sheets = result.CutLines();

// 5. check before cutting: where the tool damages a plate or leaves material
using CheckCuts check = result.Check();
check.Lines(sheets.SelectMany(lines => lines).ToList());

foreach (Finding fault in check.Run())
    Console.WriteLine(fault.Text);

Console.WriteLine(check.Summary);

// 6. one line of the file for every line to cut
using StreamWriter file = new StreamWriter("annen_path.csv");

for (int sheet = 0; sheet < sheets.Length; sheet++)
    foreach (double[] line in sheets[sheet])
        file.WriteLine(sheet + "," + string.Join(",", line));
```
