# Timber plates

An arch and a folding: the plates laid flat, nested, and back in their places.

<figure class="shot pair" markdown>
[![Drawing: an arch of timber plates, 16 of them black](../img/timber_arch_model.webp)](../img/timber_arch_model.webp){ target=_blank }
[![The nest that the example writes: 16 plates on two sheets](../img/timber_arch_nest.webp)](../img/timber_arch_nest.webp){ target=_blank }
[![The nest that the example writes: 20 plates of the folding on two sheets](../img/timber_folding_nest.webp)](../img/timber_folding_nest.webp){ target=_blank }
</figure>

The edges are slanted by up to 58 degrees. Cut upright along the outline they are too large; a tool that leans needs more spacing.

Research: IBOIS, EPFL ([Annen](https://www.epfl.ch/labs/ibois/techtransfers/ongoing-projects/annen-head-office/)).

[Download `17_timber_plates.zip`](downloads/17_timber_plates.zip): Windows `run.bat`, macOS and Linux `./run.command`.

```csharp
// 17 timber plates — an arch and a folding: from the 3D plates to nested sheets and back into the
// model. Plates: annen.txt, folding.txt. Research: IBOIS, EPFL
// engines: nfp_nest nest_physics
using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using OpenNestCore;

CultureInfo.CurrentCulture = CultureInfo.InvariantCulture;
Nest("annen", 5000, 2000, 10);
Nest("folding", 1000, 600, 3);

static void Nest(string name, double width, double height, double gap)
{
    // 1. the plates in the model. Point i of the lower outline belongs to point i of the upper one
    var plates = new List<Plate>();
    string[] text = File.ReadAllLines(name + ".txt");

    for (int at = 0; at < text.Length; )
    {
        string[] words = text[at++].Split(' ');

        if (words[0] == "plate")
            plates.Add(new Plate { Number = int.Parse(words[1]) });

        if (words[0] != "ring")
            continue;

        double[][] rows = text.Skip(at)
            .Take(int.Parse(words[1]))
            .Select(l => l.Split(' ').Select(double.Parse).ToArray())
            .ToArray();
        at += rows.Length;
        plates[^1].Low.Add(rows.Select(r => r[..3]).ToArray());
        plates[^1].High.Add(rows.Select(r => r[3..]).ToArray());
    }

    int n = plates.Count;

    // 2. laid flat: every plate as a body with flat faces, two sides and one wall per edge
    var state = new int[n];
    var part = new int[n];
    var thickness = new double[n];
    var move = new double[16 * n];
    var slant = new double[n];
    var count = new int[4]; // parts, thicknesses, rings, points
    int[] rings;
    int[] sizes;
    double[] xy;

    using (CoreNative.BodiesHandle bodies = CoreNative.on_bodies_new())
    {
        foreach (Plate p in plates)
        {
            var faces = new List<(double[][][] Rings, double[] Out)>();
            var edges = new List<double[]>();
            double[] up = Area(p.High[0]); // from the lower to the upper side

            if (Dot(up, Minus(p.High[0][0], p.Low[0][0])) < 0)
                up = Times(up, -1);

            faces.Add((p.High.ToArray(), up));
            faces.Add((p.Low.ToArray(), Times(up, -1)));

            for (int r = 0; r < p.Low.Count; r++)
            {
                double[][] l = p.Low[r],
                    h = p.High[r];
                // walls look away from the wood
                double way;

                if (Dot(Area(l), up) > 0 == (r == 0))
                    way = 1;
                else
                    way = -1;

                for (int i = 0, j = l.Length - 1; i < l.Length; j = i++)
                {
                    double[] normal = Area(new[] { l[j], l[i], h[i], h[j] });
                    faces.Add((new[] { new[] { l[j], l[i], h[i], h[j] } }, Times(normal, way)));
                    edges.Add(l[j]);
                    edges.Add(l[i]);
                    edges.Add(h[j]);
                    edges.Add(h[i]);
                    edges.Add(l[i]);
                    edges.Add(h[i]);
                }
            }

            CoreNative.on_bodies_add(
                bodies,
                faces.Count,
                faces.Select(f => 1).ToArray(),
                faces.Select(f => f.Rings.Length).ToArray(),
                faces.SelectMany(f => f.Rings).Select(r => r.Length).ToArray(),
                faces.SelectMany(f => f.Rings).SelectMany(r => r).SelectMany(q => q).ToArray(),
                faces.Select(f => 1).ToArray(),
                faces.SelectMany(f => f.Rings[0][0]).ToArray(),
                faces.SelectMany(f => f.Out).ToArray(),
                edges.Count / 2,
                Enumerable.Repeat(2, edges.Count / 2).ToArray(),
                edges.SelectMany(q => q).ToArray()
            );
        }

        using CoreNative.PlatesHandle flat = CoreNative.on_bodies_solve(
            bodies,
            null,
            0.01,
            0.1,
            0,
            0,
            0,
            100
        );
        CoreNative.on_plates_counts(flat, count);
        rings = new int[count[0]];
        sizes = new int[count[2]];
        xy = new double[2 * count[3]];
        CoreNative.on_plates_solids(flat, state, part, thickness, move);
        CoreNative.on_plates_parts(flat, null, null, rings, sizes, null, null, xy, null);
        CoreNative.on_bodies_slants(flat, slant);
    }

    Console.WriteLine(
        $"{n} plates, {count[0]} different, {thickness[0]:F0} mm thick, edges up to {slant.Max():F1} degrees from upright"
    );

    // 3. the nest. The gap is enough for an upright tool of that diameter; one that leans needs
    //    more room
    var nest = new Nesting
    {
        Spacing = gap,
        Rotations = 0,
        Rounds = 1000,
        Fit = 2,
    }; // a quarter of the default rounds; 2 = all sheets at once
    nest.AddSheet(new double[] { 0, 0, width, 0, width, height, 0, height }, copies: 2);

    for (int p = 0, r = 0, at = 0; p < count[0]; r += rings[p++])
    {
        var outline = new List<double[]>();

        for (int k = r; k < r + rings[p]; at += sizes[k++])
            outline.Add(xy[(2 * at)..(2 * (at + sizes[k]))]);

        nest.AddPart(outline[0], outline.Skip(1).ToArray(), copies: part.Count(q => q == p));
    }

    NestingResult result = nest.Solve(Solver.Collision);
    Console.WriteLine($"placed {result.Placed}/{n} on {result.SheetsUsed} sheets, see {name}.svg");

    // 4. every plate from the model to its sheet, drawn, and back into the model
    double row = 1.1 * height; // from one sheet to the next
    var svg = new List<string>
    {
        $"<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 {width} {row + height}'>",
    };

    for (int s = 0; s < 2; s++)
        svg.Add($"<rect y='{row * s}' width='{width}' height='{height}' fill='#f6f6f6'/>");

    double away = 0;
    var free = result.Parts.ToList();

    for (int k = 0; k < n; k++)
    {
        NestedPart a = free.First(q => q.Part == part[k]); // copies are equal
        free.Remove(a);

        if (a.Sheet < 0)
        {
            Console.WriteLine($"plate {plates[k].Number} is left out");
            continue;
        }

        double[] m = move[(16 * k)..(16 * k + 16)];
        double[] ToSheet(double[] q)
        {
            double x = m[0] * q[0] + m[1] * q[1] + m[2] * q[2] + m[3];
            double y = m[4] * q[0] + m[5] * q[1] + m[6] * q[2] + m[7];

            return new[]
            {
                a.M00 * x + a.M01 * y + a.X,
                a.M10 * x + a.M11 * y + a.Y,
                m[8] * q[0] + m[9] * q[1] + m[10] * q[2] + m[11],
            };
        }
        double[] ToModel(double[] q)
        { // both are turns and shifts: backwards with the transposed matrix
            double u = q[0] - a.X;
            double v = q[1] - a.Y;
            double x = a.M00 * u + a.M10 * v - m[3];
            double y = a.M01 * u + a.M11 * v - m[7];
            double z = q[2] - m[11];

            return new[]
            {
                m[0] * x + m[4] * y + m[8] * z,
                m[1] * x + m[5] * y + m[9] * z,
                m[2] * x + m[6] * y + m[10] * z,
            };
        }

        foreach (List<double[][]> side in new[] { plates[k].Low, plates[k].High })
        {
            svg.Add(
                "<path fill-rule='evenodd' d='"
                    + string.Concat(
                        side.Select(r =>
                            "M"
                            + string.Join(
                                "L",
                                r.Select(ToSheet)
                                    .Select(q => $"{q[0]:F3} {row * a.Sheet + height - q[1]:F3}")
                            )
                            + "Z"
                        )
                    )
                    + "'/>"
            );

            foreach (double[] q in side.SelectMany(r => r))
                away = Math.Max(away, Minus(ToModel(ToSheet(q)), q).Max(Math.Abs));
        }
    }

    File.WriteAllLines(name + ".svg", svg.Append("</svg>"));
    Console.WriteLine($"back in the model to {away:F6} mm");
}

static double Dot(double[] a, double[] b) => a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
static double[] Minus(double[] a, double[] b) => new[] { a[0] - b[0], a[1] - b[1], a[2] - b[2] };
static double[] Times(double[] a, double f) => new[] { a[0] * f, a[1] * f, a[2] * f };
static double[] Area(double[][] r)
{ // direction and twice the size
    var sum = new double[3];

    for (int i = 1; i + 1 < r.Length; i++)
    {
        double[] u = Minus(r[i], r[0]);
        double[] v = Minus(r[i + 1], r[0]);
        sum[0] += u[1] * v[2] - u[2] * v[1];
        sum[1] += u[2] * v[0] - u[0] * v[2];
        sum[2] += u[0] * v[1] - u[1] * v[0];
    }

    return sum;
}

class Plate
{
    public int Number;
    public List<double[][]> Low = new();
    public List<double[][]> High = new();
}
```
