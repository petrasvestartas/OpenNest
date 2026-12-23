using System;
using System.Collections.Generic;
using System.Linq;
using nest_lib;
using nest_rhino_lib;
using Rhino.Geometry;

// The tidy finish of OpenNest2: rectangles and right triangles on 1500 x 1250. The parts stay on their sheets and in
// the box around them.
internal static class TidyTest
{
    private static Polyline Ring(params double[] xy)
    {
        var p = new Polyline();
        for (int i = 0; i < xy.Length; i += 2) p.Add(xy[i], xy[i + 1], 0);
        p.Add(xy[0], xy[1], 0);
        return p;
    }

    // Sheet ids and the box around all parts.
    private static (string ids, double[] box) Nest(bool tidy)
    {
        var parts = new nest_geo();
        var kinds = new[] { (Ring(0, 0, 400, 0, 400, 300, 0, 300), 6), (Ring(0, 0, 300, 0, 300, 200, 0, 200), 8),
                            (Ring(0, 0, 200, 0, 0, 200), 12), (Ring(0, 0, 300, 0, 300, 100, 0, 100), 6) };
        for (int i = 0; i < kinds.Length; i++)
        {
            Polyline p = kinds[i].Item1;
            parts.boundary_sorted.Add(new List<Tuple<int, Polyline, BoundingBox, Curve>> { Tuple.Create(i, p, p.BoundingBox, (Curve)null) });
            parts.geometry_sorted.Add(new List<int> { i });
            parts.copies.Add(kinds[i].Item2);
            parts.rotations.Add(0);
        }
        var sheets = new nest_sheets(new List<List<Polyline>> { new List<Polyline> { Ring(0, -2000, 1500, -2000, 1500, -750, 0, -750) } },
            new List<double> { 1 }, new List<int>(), 1);
        var nest = new rhino_example(ref sheets, ref parts, new List<double> { 4, 0, 1, 0, 1, 0, 10, 10, 0 }, 10) { Tidy = tidy };
        nest.static_solver(ref parts);
        var box = new[] { double.MaxValue, double.MaxValue, double.MinValue, double.MinValue };
        for (int g = 0; g < kinds.Length; g++)
            foreach (Transform t in nest.output_transforms[g])
                foreach (Point3d p in kinds[g].Item1)
                {
                    double x = t.M00 * p.X + t.M01 * p.Y + t.M03, y = t.M10 * p.X + t.M11 * p.Y + t.M13;
                    box = new[] { Math.Min(box[0], x), Math.Min(box[1], y), Math.Max(box[2], x), Math.Max(box[3], y) };
                }
        return (string.Join(",", nest.output_polygon_sheet_ids.SelectMany(x => x)), box);
    }

    public static bool Run()
    {
        var plain = Nest(false);
        var tidy = Nest(true);
        Console.WriteLine("box around the parts " + string.Join(" ", plain.box.Select(v => v.ToString("0.#"))) + " -> "
                          + string.Join(" ", tidy.box.Select(v => v.ToString("0.#"))));
        return plain.ids == tidy.ids && plain.ids.Split(',').Length == 32 && plain.ids.Split(',').All(id => id == "0")
            && tidy.box[0] >= plain.box[0] - 0.01 && tidy.box[1] >= plain.box[1] - 0.01
            && tidy.box[2] <= plain.box[2] + 0.01 && tidy.box[3] <= plain.box[3] + 0.01;
    }
}
