using System;
using System.Collections.Generic;
using System.Linq;
using nest_rhino_lib;
using Rhino.Geometry;

// Offcuts of the Sheets component: each exists once, before the other sheets.
internal static class OffcutsTest
{
    private static Polyline Ring(params double[] xy)
    {
        Polyline ring = new Polyline(
            Enumerable.Range(0, xy.Length / 2).Select(i => new Point3d(xy[2 * i], xy[2 * i + 1], 0))
        );
        ring.Add(ring[0]);

        return ring;
    }

    private static nest_sheets Sheets()
    {
        nest_sheets sheets = new nest_sheets(
            new List<List<Polyline>>
            {
                new List<Polyline> { Ring(1000, 500, 1100, 500, 1100, 560, 1000, 560) },
            },
            new List<double> { 5 },
            new List<int>(),
            4
        );
        sheets.put_offcuts_first(
            new List<List<Polyline>>
            {
                new List<Polyline> { Ring(0, 0, 90, 0, 90, 20, 30, 20, 30, 50, 0, 50) },
                new List<Polyline>
                {
                    Ring(0, 0, 40, 0, 40, 30, 0, 30),
                    Ring(30, 20, 38, 20, 38, 28, 30, 28),
                },
            },
            5
        );

        return sheets;
    }

    public static bool Order()
    {
        nest_sheets one = Sheets();
        string At(Polyline ring)
        {
            BoundingBox b = ring.BoundingBox;
            return b.Min.X + "," + b.Min.Y + " " + (b.Max.X - b.Min.X) + "x" + (b.Max.Y - b.Min.Y);
        }
        nest_sheets two = nest_sheets.Merge(new[] { Sheets(), Sheets() });

        return one.offcuts == 2
            && string.Join("; ", one.sheets.Select(s => At(s[0])))
                == "860,500 90x50; 955,500 40x30; 1000,500 100x60; 1105,500 100x60; 1210,500 100x60; 1315,500 100x60"
            && At(one.sheets[1][1]) == "985,520 8x8"
            && two.offcuts == 4
            && two.sheets.Length == 12
            && string.Join(
                " ",
                two.sheets.Select(s => s[0].BoundingBox.Max.X - s[0].BoundingBox.Min.X)
            ) == "90 40 90 40 100 100 100 100 100 100 100 100";
    }

    public static bool Constructive()
    {
        Polyline small = Ring(0, 0, 19, 0, 19, 14, 0, 14);
        Polyline large = Ring(0, 0, 70, 0, 70, 55, 0, 55);
        nest_geo parts = new nest_geo();

        foreach (
            Tuple<Polyline, int> part in new[] { Tuple.Create(large, 2), Tuple.Create(small, 14) }
        )
        {
            parts.boundary_sorted.Add(
                new List<Tuple<int, Polyline, BoundingBox, Curve>>
                {
                    Tuple.Create(
                        parts.copies.Count,
                        part.Item1,
                        part.Item1.BoundingBox,
                        (Curve)null
                    ),
                }
            );
            parts.geometry_sorted.Add(new List<int> { parts.copies.Count });
            parts.copies.Add(part.Item2);
            parts.rotations.Add(0);
        }

        opennest_2.NcRun run = new opennest_2.NcRun();
        run.SetParameters(2, 4, 1, 1, true, false, false, true);
        run.Setup(Sheets(), parts);
        run.Solve();
        run.Assemble();
        List<int> big = run.output_polygon_sheet_ids[0];
        List<int> rest = run.output_polygon_sheet_ids[1];
        int first = rest.Count(id => id == 0),
            second = rest.Count(id => id == 1);
        Console.WriteLine(
            "on the offcuts "
                + first
                + " and "
                + second
                + ", sheets used "
                + run.output_sheets.Count
                + ", left out "
                + run.UnplacedCount
        );

        return run.Ready
            && run.UnplacedCount == 0
            && first >= 7
            && second >= 2
            && big.All(id => id >= 2)
            && run.output_sheets.Count == 4
            && run.output_sheets[1].Count == 2;
    }
}
