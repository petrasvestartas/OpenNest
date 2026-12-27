using System;
using System.Collections.Generic;
using System.Linq;
using System.Reflection;
using nest_lib;
using nest_rhino_lib;
using opennest_2;
using OpenNestCore;
using Rhino.Geometry;

// Fewer Sheets in the three solvers of the plug-in: 16 parts, cut from 4 sheets and turned by any
// angle.
internal static class FewerSheetsTest
{
    private static readonly double[][] Outlines =
    {
        new double[] { 156.41, 38.49, 271.50, -228.86, 475.44, -255.90, 388.09, 96.00 },
        new double[] { -227.33, -60.77, -579.43, -154.51, -509.78, -416.10, -254.32, -272.51 },
        new double[] { -148.51, 226.89, -123.08, 616.13, -333.92, 638.62, -377.64, 228.75 },
        new double[] { -85.28, -91.68, -366.11, 68.60, -562.09, -24.65, -271.70, -293.23 },
        new double[] { -232.26, 5.93, -599.42, 15.60, -604.34, -171.50, -214.31, -165.76 },
        new double[] { 367.12, 66.11, 657.68, 27.98, 705.62, 147.20, 517.05, 223.03 },
        new double[] { 202.95, 2.83, 599.59, 8.08, 597.95, 132.35, 289.72, 160.56 },
        new double[] { 2.81, -355.59, -139.27, -636.92, -21.83, -720.46, 115.10, -527.97 },
        new double[] { -202.13, 66.15, -569.78, 186.90, -649.38, -55.44, -338.58, -107.74 },
        new double[] { 0.25, 0.20, 231.69, 37.53, 279.75, 245.50, -19.60, 123.26 },
        new double[] { -327.75, -49.74, -606.77, 84.23, -699.26, -174.66, -493.05, -248.33 },
        new double[] { -0.26, -0.18, -211.99, 5.90, -293.30, -199.64, -4.86, -160.60 },
        new double[] { 0.19, -0.23, 15.77, -201.75, 178.73, -278.27, 188.49, 14.32 },
        new double[] { -154.58, 18.87, -145.39, 228.34, -374.48, 233.39, -396.85, 48.14 },
        new double[] { -0.27, -0.07, -214.38, 88.01, -258.72, -78.83, -59.29, -143.56 },
        new double[] { 186.36, -34.03, 102.83, -314.61, 325.78, -445.20, 393.34, -71.44 },
    };

    private static Polyline Ring(double[] xy)
    {
        Polyline ring = new Polyline(
            Enumerable.Range(0, xy.Length / 2).Select(i => new Point3d(xy[2 * i], xy[2 * i + 1], 0))
        );
        ring.Add(ring[0]);

        return ring;
    }

    // The sheets used and the parts left out.
    private static (int Sheets, int Left) Nest(int solver, bool fewer)
    {
        nest_geo parts = new nest_geo();

        for (int i = 0; i < Outlines.Length; i++)
        {
            Polyline p = Ring(Outlines[i]);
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
                new List<Polyline> { Ring(new double[] { 0, 0, 600, 0, 600, 400, 0, 400 }) },
            },
            new List<double> { 1 },
            new List<int>(),
            12
        );
        List<List<int>> ids;

        if (solver == 0)
        {
            rhino_example nest = new rhino_example(
                ref sheets,
                ref parts,
                new List<double> { 4, 0, 1, 0, 1, 0, 10, 10, 0 },
                2
            )
            {
                FewerSheets = fewer,
                AnyAngle = true,
            };
            nest.static_solver(ref parts);
            ids = nest.output_polygon_sheet_ids;
        }
        else
        {
            SheetRun run;

            if (solver == 1)
            {
                NpRun c = new NpRun();
                c.SetParameters(new List<double> { 4, 1, 1 }, 300);
                run = c;
            }
            else
            {
                NcRun c = new NcRun();
                c.SetParameters(10, 4, 1, 2, true, false, true, true);
                run = c;
            }

            run.FewerSheets = fewer;
            run.AnyAngle = true;
            run.Setup(sheets, parts);
            run.Solve();
            run.Assemble();
            ids = run.output_polygon_sheet_ids;
        }

        List<int> all = ids.SelectMany(s => s).ToList();

        return (
            all.Where(s => s >= 0).Distinct().Count(),
            Outlines.Length - all.Count(s => s >= 0)
        );
    }

    public static bool Run()
    {
        bool ok = true;

        for (int solver = 0; solver < 3; solver++)
        {
            (int Sheets, int Left) off = Nest(solver, false);
            (int Sheets, int Left) on = Nest(solver, true);
            Console.WriteLine(
                new[] { "OpenNest2", "OpenNestCollision", "OpenNestConstructive" }[solver]
                    + ": "
                    + off.Sheets
                    + " -> "
                    + on.Sheets
                    + " sheets, left out "
                    + off.Left
                    + ", "
                    + on.Left
            );
            ok &= on.Left == 0 && on.Sheets <= off.Sheets && on.Sheets <= 5;
        }

        return ok;
    }

    // Older definitions have stored the default: it is no limit for the search.
    public static bool StoredSeconds()
    {
        double Limit(double seconds)
        {
            NcRun run = new NcRun();
            run.SetParameters(seconds, 4, 1, 2, true, false, false, true);

            return (
                (CoreNative.NestOptions)
                    typeof(NcRun)
                        .GetField("_options", BindingFlags.Instance | BindingFlags.NonPublic)
                        .GetValue(run)
            ).seconds;
        }
        return Limit(10) == 0
            && Limit(0) == 0
            && Limit(5) == 5
            && Limit(30) == 30
            && Limit(0.5) == 1;
    }
}
