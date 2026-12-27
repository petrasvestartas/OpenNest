using System;
using System.Collections.Generic;
using System.Linq;
using nest_lib;
using nest_rhino_lib;
using opennest_2;
using OpenNestCore;
using Rhino.Geometry;

// Kerf and grain through the solvers of the plug-in, and what Cut Lines and the Rhino command make
// of a kerf.
internal static class KerfGrainTest
{
    private static Polyline Ring(params double[] xy)
    {
        Polyline ring = new Polyline(
            Enumerable.Range(0, xy.Length / 2).Select(i => new Point3d(xy[2 * i], xy[2 * i + 1], 0))
        );
        ring.Add(ring[0]);

        return ring;
    }

    private static Polyline Box(double w, double h, double x = 0, double y = 0) =>
        Ring(x, y, x + w, y, x + w, y + h, x, y + h);

    // A flag, a wedge and a rectangle, twice each.
    private static readonly Polyline[] Outlines = Enumerable
        .Range(0, 2)
        .SelectMany(i =>
            new[]
            {
                Ring(0, 0, 150, 0, 150, 40, 60, 40, 60, 95, 0, 80),
                Ring(500, 700, 590, 720, 560, 790),
                Box(80, 25),
            }
        )
        .ToArray();

    private static nest_geo Parts()
    {
        nest_geo parts = new nest_geo();

        for (int i = 0; i < Outlines.Length; i++)
        {
            Polyline p = new Polyline(Outlines[i]);
            parts.boundary_sorted.Add(
                new List<Tuple<int, Polyline, BoundingBox, Curve>>
                {
                    Tuple.Create(i, p, p.BoundingBox, (Curve)null),
                }
            );
            parts.geometry_sorted.Add(new List<int> { i });
            parts.copies.Add(2);
            parts.rotations.Add(0);
        }

        return parts;
    }

    // The outlines as drawn where they lie, with their part.
    private static List<(int Part, Polyline Ring)> Nest(
        int solver,
        nest_geo parts,
        double sheetGrain
    )
    {
        nest_sheets sheets = new nest_sheets(
            new List<List<Polyline>> { new List<Polyline> { Box(500, 400) } },
            new List<double> { 10 },
            new List<int>(),
            3
        )
        {
            grain = sheetGrain,
        };
        List<List<Transform>> moves;

        if (solver == 0)
        {
            rhino_example nest = new rhino_example(
                ref sheets,
                ref parts,
                new List<double> { 4, 0, 1, 0, 1, 0, 10, 10, 0 },
                2
            );
            nest.static_solver(ref parts);
            moves = parts.xforms;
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
                c.SetParameters(2, 4, 1, 1, true, false, true, true);
                run = c;
            }

            run.Setup(sheets, parts);
            run.Solve();
            run.Assemble();
            moves = parts.xforms;
        }

        return moves
            .SelectMany(
                (list, i) =>
                    list.Select(t =>
                    {
                        Polyline r = new Polyline(Outlines[i]);
                        r.Transform(t);
                        return (i, r);
                    })
            )
            .ToList();
    }

    private static double Turn(Polyline drawn, Polyline placed)
    {
        Vector3d a = drawn[1] - drawn[0];
        Vector3d b = placed[1] - placed[0];

        return (Math.Atan2(b.Y, b.X) - Math.Atan2(a.Y, a.X)) * 180 / Math.PI;
    }

    private static double Off(double angle, double step) =>
        Math.Abs(angle - step * Math.Round(angle / step));

    public static bool Grain()
    {
        bool ok = true;
        double[] given = { 0, 40, double.NaN }; // repeats

        for (int solver = 0; solver < 3; solver++)
            foreach (bool oneWay in new[] { false, true })
            foreach (double along in new[] { 0.0, 90 })
            {
                nest_geo parts = Parts();
                parts.set_grain(given, oneWay);
                List<(int Part, Polyline Ring)> placed = Nest(solver, parts, along);
                double worst = placed
                    .Where(p => p.Part % 3 != 2)
                    .Max(p =>
                        Off(
                            Turn(Outlines[p.Part], p.Ring) + given[p.Part % 3] - along,
                            oneWay ? 360 : 180
                        )
                    );
                Console.WriteLine(
                    $"  solver {solver}, one way {oneWay}, sheet {along}: {placed.Count} placed, at most {worst:0.######} degrees off"
                );
                ok &= placed.Count == 12 && worst < 1e-4;
            }

        return ok;
    }

    public static bool Kerf()
    {
        const double KERF = 3;
        bool ok = true;

        for (int solver = 0; solver < 3; solver++)
        {
            nest_geo parts = Parts();
            string told = nest_geo_util.room_for_kerf(new[] { parts }, parts, KERF),
                again = nest_geo_util.room_for_kerf(new[] { parts }, parts, KERF);
            List<(int Part, Polyline Ring)> placed = Nest(solver, parts, 0);
            KerfLines path = Path(placed.Select(p => p.Ring), KERF),
                wide = Path(placed.Select(p => p.Ring), 4 * KERF);
            Console.WriteLine(
                $"  solver {solver}: {placed.Count} placed, {told}; smallest gap {path.Report.smallest_gap:0.####}, {path.Close ?? "room everywhere"}"
            );
            ok &=
                placed.Count == 12
                && told != null
                && again == null
                && path.Close == null
                && path.Remark == null
                && wide.Close == KerfLines.TOO_CLOSE;
        }

        nest_geo grown = Parts();
        grown.offset_nesting_boundary(2);
        grown.boundary_sorted.ForEach(p =>
            ok &=
                p[0].Item2.BoundingBox.Diagonal.X
                > Outlines[p[0].Item1].BoundingBox.Diagonal.X + 3.9
        );

        return ok & grown.room_for_kerf(KERF) == null; // the offset of Geometry is room enough
    }

    private static KerfLines Path(IEnumerable<Polyline> closed, double kerf, params int[] kinds)
    {
        List<Polyline> rings = closed.ToList();
        return new KerfLines(
            rings.Select(r => r.Count).ToArray(),
            CoreGeometry.FlattenXY(rings.SelectMany(r => r).ToList(), rings.Sum(r => r.Count)),
            kinds.Length > 0 ? kinds : new int[rings.Count],
            null,
            kerf
        );
    }

    // The path of one part: outline outside, hole inside, a hole that is too small left out, an
    // open line as it is. The curves of the command and of Cut Lines need Rhino, this is the core
    // below them.
    public static bool ToolPath()
    {
        KerfLines path = Path(
            new[]
            {
                Box(100, 60),
                Box(20, 10, 20, 20),
                Box(1, 1, 60, 20),
                new Polyline(new[] { new Point3d(70, 30, 0), new Point3d(90, 30, 0) }),
            },
            2,
            0,
            0,
            0,
            1
        );
        List<string> sizes = new List<string>();

        for (int i = 0, at = 0; i < path.Sizes.Length; at += path.Sizes[i++])
        {
            List<double> x = Enumerable
                .Range(at, path.Sizes[i])
                .Select(k => path.XY[2 * k])
                .ToList();
            sizes.Add(path.Sources[i] + ": " + Math.Round(x.Max() - x.Min(), 6));
        }

        Console.WriteLine("  " + string.Join(", ", sizes) + "; " + path.Remark);

        return string.Join(", ", sizes.OrderBy(t => t)) == "0: 102, 1: 18, 3: 20"
            && path.Remark == "1 hole is not cut: narrower than the kerf.";
    }

    public static bool CommandLimit()
    {
        nest_geo parts = Parts();
        parts.set_grain(new[] { 0, double.NaN }, false);
        command_result.limit_rotations(parts, 1, 8, out bool limited);

        return limited && string.Join(" ", parts.rotations) == "0 1 0 1 0 1";
    }
}
