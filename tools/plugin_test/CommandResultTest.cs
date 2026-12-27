using System;
using System.Collections.Generic;
using System.Linq;
using nest_rhino_lib;
using Rhino.Geometry;

// What the Rhino command decides about its result without Rhino objects.
internal static class CommandResultTest
{
    // Cut: curves on the layer of the outline. Text there and curves on other layers are engraved.
    public static bool CutRule() =>
        command_result.is_cut(true, 3, 3)
        && !command_result.is_cut(true, 4, 3)
        && !command_result.is_cut(false, 3, 3);

    // Only the objects of the newest run, and only those that carry the mark for their own id.
    public static bool LastRun()
    {
        Guid older = Guid.NewGuid();
        Guid a = Guid.NewGuid();
        Guid b = Guid.NewGuid();
        Guid copy = Guid.NewGuid();
        Guid drawn = Guid.NewGuid();
        Guid odd = Guid.NewGuid();
        List<KeyValuePair<Guid, string>> objects = new List<KeyValuePair<Guid, string>>
        {
            KeyValuePair.Create(older, command_result.mark(9, older)),
            KeyValuePair.Create(a, command_result.mark(10, a)),
            KeyValuePair.Create(b, command_result.mark(10, b)),
            KeyValuePair.Create(copy, command_result.mark(11, a)),
            KeyValuePair.Create(drawn, (string)null),
            KeyValuePair.Create(odd, "x " + odd.ToString("N")),
        };

        return command_result.last_run(objects).SetEquals(new[] { a, b })
            && command_result.last_run(objects.GetRange(3, 3)).Count == 0;
    }

    // Rotations = n: every part of every engine at a multiple of 360 / n degrees; 0 = the steps the
    // solver always had, no limit.
    public static bool Rotations()
    {
        Polyline Ring(params double[] xy)
        {
            Polyline ring = new Polyline(
                Enumerable
                    .Range(0, xy.Length / 2)
                    .Select(i => new Point3d(xy[2 * i], xy[2 * i + 1], 0))
            );
            ring.Add(ring[0]);

            return ring;
        }
        (Polyline, int)[] kinds = new[]
        {
            (Ring(500, 80, 740, 150, 720, 218, 480, 148), 7),
            (Ring(0, 0, 150, 20, 140, 60, 50, 50, 40, 160, 0, 150), 9),
            (Ring(3000, 0, 3120, 10, 3010, 95), 14),
        };
        bool ok = true;

        foreach (int engine in new[] { 0, 1, 2 })
        foreach (int n in new[] { 0, 1, 2, 4, 5, 8 })
        {
            nest_geo parts = new nest_geo();

            foreach ((Polyline ring, int copies) in kinds)
            {
                parts.boundary_sorted.Add(
                    new List<Tuple<int, Polyline, BoundingBox, Curve>>
                    {
                        Tuple.Create(parts.copies.Count, ring, ring.BoundingBox, (Curve)null),
                    }
                );
                parts.geometry_sorted.Add(new List<int> { parts.copies.Count });
                parts.copies.Add(copies);
                parts.rotations.Add(0);
            }

            nest_sheets sheets = new nest_sheets(
                new List<List<Polyline>>
                {
                    new List<Polyline> { Ring(0, 0, 700, 0, 700, 500, 0, 500) },
                },
                new List<double> { 10 },
                new List<int>(),
                6
            );
            int free;

            if (engine == 1)
                free = 3600;
            else
                free = 8;

            int turns = command_result.limit_rotations(parts, n, free, out bool limited);

            if (turns != (n == 0 ? free : n) || limited != n > 0)
            {
                Console.WriteLine("steps " + turns);
                ok = false;
            }

            List<List<Transform>> moves;
            List<List<int>> ids;

            if (engine == 0)
            {
                nest_lib.rhino_example nest = new nest_lib.rhino_example(
                    ref sheets,
                    ref parts,
                    new List<double> { turns, 0, 1, 0, 1, 1, 10, 10, 0 },
                    3
                );
                nest.static_solver(ref parts);
                moves = nest.output_transforms;
                ids = nest.output_polygon_sheet_ids;
            }
            else
            {
                opennest_2.SheetRun run;

                if (engine == 1)
                {
                    opennest_2.NpRun c = new opennest_2.NpRun();
                    c.SetParameters(new List<double> { turns, 1, 1 }, 500);
                    run = c;
                }
                else
                {
                    opennest_2.NcRun c = new opennest_2.NcRun();
                    c.SetParameters(1.0, turns, 1, 1, true, false, !limited, true);
                    run = c;
                }

                run.Setup(sheets, parts);
                run.Solve();
                run.Assemble();
                moves = run.output_transforms;
                ids = run.output_polygon_sheet_ids;
            }

            double worst = 0;
            int placed = 0;

            for (int g = 0; g < kinds.Length; g++)
            for (int k = 0; k < moves[g].Count; k++)
            {
                if (ids[g][k] < 0)
                    continue;

                placed++;
                double steps =
                    Math.Atan2(moves[g][k].M10, moves[g][k].M00) / (2 * Math.PI) * Math.Max(1, n);
                worst = Math.Max(worst, Math.Abs(steps - Math.Round(steps)) / Math.Max(1, n));
            }

            Console.WriteLine(
                "      "
                    + new[] { "NFP", "Collision", "Constructive" }[engine]
                    + ", Rotations "
                    + n
                    + ": "
                    + placed
                    + " placed, off by "
                    + worst.ToString("0.0e0")
                    + " of a turn"
            );

            if (placed != 30 || n > 0 && worst > 1e-9)
                ok = false;
        }

        return ok;
    }

    public static bool NoPart() =>
        command_result.in_no_part(0, 0, 0, 0) == null
        && command_result.in_no_part(2, 0, 1, 0)
            == "2 open curve(s), 1 point(s) in no part: left out and now selected. An outline must be closed to be a part."
        && command_result.in_no_part(0, 1, 0, 0)
            == "1 text(s) in no part: left out and now selected.";
}
