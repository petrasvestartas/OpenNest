using System;
using System.Collections.Generic;
using System.Linq;
using nest_lib;
using nest_rhino_lib;
using Rhino.Geometry;

// The tidy finish of OpenNest2: rectangles and right triangles on 1500 x 1250. The parts stay on
// their sheets and in the box around them.
internal static class TidyTest
{
    private static Polyline Ring(params double[] xy)
    {
        Polyline p = new Polyline();

        for (int i = 0; i < xy.Length; i += 2)
            p.Add(xy[i], xy[i + 1], 0);

        p.Add(xy[0], xy[1], 0);

        return p;
    }

    // Sheet ids and the box around all parts.
    private static (string ids, double[] box) Nest(bool tidy)
    {
        nest_geo parts = new nest_geo();
        (Polyline, int)[] kinds = new[]
        {
            (Ring(0, 0, 400, 0, 400, 300, 0, 300), 6),
            (Ring(0, 0, 300, 0, 300, 200, 0, 200), 8),
            (Ring(0, 0, 200, 0, 0, 200), 12),
            (Ring(0, 0, 300, 0, 300, 100, 0, 100), 6),
        };

        for (int i = 0; i < kinds.Length; i++)
        {
            Polyline p = kinds[i].Item1;
            parts.boundary_sorted.Add(
                new List<Tuple<int, Polyline, BoundingBox, Curve>>
                {
                    Tuple.Create(i, p, p.BoundingBox, (Curve)null),
                }
            );
            parts.geometry_sorted.Add(new List<int> { i });
            parts.copies.Add(kinds[i].Item2);
            parts.rotations.Add(0);
        }

        nest_sheets sheets = new nest_sheets(
            new List<List<Polyline>>
            {
                new List<Polyline> { Ring(0, -2000, 1500, -2000, 1500, -750, 0, -750) },
            },
            new List<double> { 1 },
            new List<int>(),
            1
        );
        rhino_example nest = new rhino_example(
            ref sheets,
            ref parts,
            new List<double> { 4, 0, 1, 0, 1, 0, 10, 10, 0 },
            10
        )
        {
            Tidy = tidy,
        };
        nest.static_solver(ref parts);
        double[] box = new[] { double.MaxValue, double.MaxValue, double.MinValue, double.MinValue };

        for (int g = 0; g < kinds.Length; g++)
            foreach (Transform t in nest.output_transforms[g])
            foreach (Point3d p in kinds[g].Item1)
            {
                double x = t.M00 * p.X + t.M01 * p.Y + t.M03;
                double y = t.M10 * p.X + t.M11 * p.Y + t.M13;
                box = new[]
                {
                    Math.Min(box[0], x),
                    Math.Min(box[1], y),
                    Math.Max(box[2], x),
                    Math.Max(box[3], y),
                };
            }

        return (string.Join(",", nest.output_polygon_sheet_ids.SelectMany(x => x)), box);
    }

    // Stop during the finish of a solver that hands its layout over (here OpenNestConstructive):
    // the finish ends at once.
    private static opennest_2.NcRun Combs()
    {
        // rectangles and many right triangles: the solver leaves the triangles loose, so the finish
        // has work
        nest_geo parts = new nest_geo();
        (Polyline, int)[] kinds = new[]
        {
            (Ring(0, 0, 400, 0, 400, 300, 0, 300), 12),
            (Ring(0, 0, 300, 0, 300, 200, 0, 200), 16),
            (Ring(0, 0, 200, 0, 0, 200), 40),
            (Ring(0, 0, 260, 0, 0, 150), 22),
        };

        for (int i = 0; i < kinds.Length; i++)
        {
            Polyline p = kinds[i].Item1;
            parts.boundary_sorted.Add(
                new List<Tuple<int, Polyline, BoundingBox, Curve>>
                {
                    Tuple.Create(i, p, p.BoundingBox, (Curve)null),
                }
            );
            parts.geometry_sorted.Add(new List<int> { i });
            parts.copies.Add(kinds[i].Item2);
            parts.rotations.Add(0);
        }

        nest_sheets sheets = new nest_sheets(
            new List<List<Polyline>>
            {
                new List<Polyline> { Ring(0, 0, 3400, 0, 3400, 1250, 0, 1250) },
            },
            new List<double> { 1 },
            new List<int>(),
            1
        );
        opennest_2.NcRun run = new opennest_2.NcRun();
        run.SetParameters(1.0, 4, 1, 2, false, false, false, true);
        run.Setup(sheets, parts);

        return run;
    }

    public static bool StopEndsFinish()
    {
        opennest_2.NcRun whole = Combs();
        whole.Solve();

        for (int attempt = 0; attempt < 5; attempt++)
        {
            opennest_2.NcRun run = Combs();
            System.Threading.Tasks.Task solve = System.Threading.Tasks.Task.Run(() => run.Solve());

            while (!run.Finishing && !solve.IsCompleted)
                System.Threading.Thread.Yield();

            if (!run.Finishing)
                continue; // the finish was over before it was seen

            System.Diagnostics.Stopwatch clock = System.Diagnostics.Stopwatch.StartNew();
            TimeSpan before = System.Diagnostics.Process.GetCurrentProcess().TotalProcessorTime;
            run.Stop();
            solve.Wait();
            // the work, when the computer is busy with something else
            double seconds = Math.Min(
                clock.Elapsed.TotalSeconds,
                (
                    System.Diagnostics.Process.GetCurrentProcess().TotalProcessorTime - before
                ).TotalSeconds
            );
            run.Assemble();
            Console.WriteLine(
                "finish alone moves "
                    + whole.TidyMoved
                    + " copies; stopped: "
                    + run.TidyMoved
                    + ", back after "
                    + seconds.ToString("0.000")
                    + " s, "
                    + run.output_transforms.Sum(t => t.Count)
                    + " positions"
            );

            return whole.TidyMoved >= 4
                && run.TidyMoved * 2 < whole.TidyMoved
                && seconds < 0.25
                && run.output_transforms.Sum(t => t.Count) == 90;
        }

        Console.WriteLine("the finish was never seen running");

        return false;
    }

    // Element Holes Off: nothing in the windows of the frames, also not after the finish.
    public static bool HolesStayEmpty()
    {
        nest_geo parts = new nest_geo();
        Polyline window = Ring(50, 40, 250, 40, 250, 160, 50, 160);
        (Polyline, int)[] kinds = new[]
        {
            (Ring(0, 0, 300, 0, 300, 200, 0, 200), 3),
            (Ring(0, 0, 120, 0, 0, 90), 9),
            (Ring(10, 10, 110, 10, 110, 40, 40, 40, 40, 130, 10, 130), 6),
        };

        for (int i = 0; i < kinds.Length; i++)
        {
            Polyline p = kinds[i].Item1;
            parts.boundary_sorted.Add(
                new List<Tuple<int, Polyline, BoundingBox, Curve>>
                {
                    Tuple.Create(i, p, p.BoundingBox, (Curve)null),
                }
            );

            if (i == 0)
                parts
                    .boundary_sorted[0]
                    .Add(Tuple.Create(0, window, window.BoundingBox, (Curve)null));

            parts.geometry_sorted.Add(new List<int> { i });
            parts.copies.Add(kinds[i].Item2);
            parts.rotations.Add(4);
        }

        nest_sheets sheets = new nest_sheets(
            new List<List<Polyline>>
            {
                new List<Polyline> { Ring(0, 0, 600, 0, 600, 400, 0, 400) },
            },
            new List<double> { 1 },
            new List<int>(),
            5
        );
        opennest_2.NcRun constructive = new opennest_2.NcRun();
        constructive.SetParameters(1.0, 4, 1, 2, false, false, false, true);
        opennest_2.NpRun collision = new opennest_2.NpRun();
        collision.SetParameters(new List<double> { 4, 1, 1 }, 1000, partHolesMode: 0);

        foreach (opennest_2.SheetRun run in new opennest_2.SheetRun[] { constructive, collision })
        {
            run.Setup(sheets, parts);
            run.Solve();
            run.Assemble();
            Point3d Middle(Transform t, Polyline p)
            {
                BoundingBox b = p.BoundingBox;
                double x = (b.Min.X + b.Max.X) / 2;
                double y = (b.Min.Y + b.Max.Y) / 2;

                return new Point3d(t.M00 * x + t.M01 * y + t.M03, t.M10 * x + t.M11 * y + t.M13, 0);
            }
            int inside = 0;

            foreach (Transform frame in run.output_transforms[0])
                for (int g = 1; g < kinds.Length; g++)
                    foreach (Transform t in run.output_transforms[g])
                    {
                        Point3d a = Middle(frame, window);
                        Point3d b = Middle(t, kinds[g].Item1);

                        if (Math.Abs(a.X - b.X) < 60 && Math.Abs(a.Y - b.Y) < 60)
                            inside++;
                    }

            Console.WriteLine(
                run.GetType().Name
                    + ": "
                    + inside
                    + " parts in the windows, left out "
                    + run.UnplacedCount
            );

            if (inside > 0 || run.UnplacedCount > 0)
                return false;
        }

        return true;
    }

    public static bool Run()
    {
        (string ids, double[] box) plain = Nest(false);
        (string ids, double[] box) tidy = Nest(true);
        Console.WriteLine(
            "box around the parts "
                + string.Join(" ", plain.box.Select(v => v.ToString("0.#")))
                + " -> "
                + string.Join(" ", tidy.box.Select(v => v.ToString("0.#")))
        );

        return plain.ids == tidy.ids
            && plain.ids.Split(',').Length == 32
            && plain.ids.Split(',').All(id => id == "0")
            && tidy.box[0] >= plain.box[0] - 0.01
            && tidy.box[1] >= plain.box[1] - 0.01
            && tidy.box[2] <= plain.box[2] + 0.01
            && tidy.box[3] <= plain.box[3] + 0.01;
    }
}
