using System;
using System.Collections.Generic;
using System.Linq;
using nest_lib;
using nest_rhino_lib;
using Rhino.Geometry;

// Forum topics 174474 and 123926: with sheets of different sizes the first one can stay empty. The
// output lists only the sheets that hold parts, and the Sheet Ids count through that list.
internal static class MixedSheetsTest
{
    private static Polyline Rectangle(double x, double y, double w, double h) =>
        new Polyline(
            new[]
            {
                new Point3d(x, y, 0),
                new Point3d(x + w, y, 0),
                new Point3d(x + w, y + h, 0),
                new Point3d(x, y + h, 0),
                new Point3d(x, y, 0),
            }
        );

    public static bool Run()
    {
        nest_geo parts = new nest_geo();

        for (int i = 0; i < 3; i++)
        {
            Polyline p = Rectangle(100 * i, 200, 30, 20);
            parts.boundary_sorted.Add(
                new List<Tuple<int, Polyline, BoundingBox, Curve>>
                {
                    Tuple.Create(i, p, p.BoundingBox, (Curve)null),
                }
            );
            parts.geometry_sorted.Add(new List<int> { i });
            parts.copies.Add(1);
            parts.rotations.Add(0);
        }

        nest_sheets sheets = new nest_sheets(
            new List<List<Polyline>>
            {
                new List<Polyline> { Rectangle(0, 0, 10, 10) },
                new List<Polyline> { Rectangle(50, 0, 100, 60) },
            },
            new List<double> { 1 },
            new List<int>(),
            2
        );
        rhino_example nest = new rhino_example(
            ref sheets,
            ref parts,
            new List<double> { 4, 0, 1, 0, 1, 0.1, 10, 10, 0 },
            3
        );
        nest.static_solver(ref parts);

        List<int> ids = nest.output_polygon_sheet_ids.SelectMany(x => x).ToList();
        Console.WriteLine(
            "sheet ids "
                + string.Join(", ", ids)
                + "; sheets in the output "
                + nest.output_sheets.Count
        );

        return ids.All(id => id == 0)
            && nest.output_sheets.Count == 1
            && nest.output_sheets[0][0].BoundingBox.Diagonal.X > 99;
    }
}
