using System;
using System.Collections.Generic;
using System.Linq;
using nest_lib;
using nest_rhino_lib;
using opennest_2;
using Rhino.Geometry;

// The number of sheets is left empty (forum topic 223887): as many as the parts need, more than 100
// too, and no sheet lies on another one. Both Grasshopper versions make and nest their sheets with
// these calls.
internal static class AutoSheetsTest
{
    private const int NFP = 0;
    private const int COLLISION = 1;
    private const int CONSTRUCTIVE = 2;
    private static readonly string[] Names = { "OpenNest2", "Collision", "Constructive" };

    private static Polyline Box(double x, double y, double w, double h) =>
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

    private static List<Polyline> Sheet(
        double x,
        double y,
        double w,
        double h,
        params Polyline[] holes
    ) => new[] { Box(x, y, w, h) }.Concat(holes).ToList();

    private static List<List<Polyline>> All(params List<Polyline>[] sheets) =>
        sheets.Select(s => s.Select(r => new Polyline(r)).ToList()).ToList();

    private static List<double> Gap(params double[] gap) => gap.ToList();

    private static List<int> Rows(params int[] rows) => rows.ToList();

    // width, height, copies of every part
    private static nest_geo Parts(params double[][] sizes)
    {
        nest_geo parts = new nest_geo();

        for (int i = 0; i < sizes.Length; i++)
        {
            Polyline p = Box(-5000 - 700 * i, 3000, sizes[i][0], sizes[i][1]); // drawn elsewhere
            parts.boundary_sorted.Add(
                new List<Tuple<int, Polyline, BoundingBox, Curve>>
                {
                    Tuple.Create(i, p, p.BoundingBox, (Curve)null),
                }
            );
            parts.geometry_sorted.Add(new List<int> { i });
            parts.copies.Add((int)sizes[i][2]);
            parts.rotations.Add(0);
        }

        return parts;
    }

    private sealed class Result
    {
        public List<List<Polyline>> Sheets;
        public List<(int Part, int Sheet, Transform Move)> Copies =
            new List<(int, int, Transform)>();
        public nest_geo Parts;
        public bool Counted;
        public int LeftOut => Copies.Count(c => c.Sheet < 0);
        public int Used => Copies.Where(c => c.Sheet >= 0).Select(c => c.Sheet).Distinct().Count();
        public string Message =>
            NestMessages.LeftOut(new[] { Copies.Select(c => c.Sheet) }, Counted);
        public string Places => string.Join(" ", Sheets.Select(s => At(s[0])));
        public string Layout =>
            string.Join(
                " ",
                Copies.Select(c =>
                    c.Sheet + ":" + Math.Round(c.Move.M03, 6) + "," + Math.Round(c.Move.M13, 6)
                )
            );
    }

    private static string At(Polyline ring) =>
        Math.Round(ring.BoundingBox.Min.X, 6) + "," + Math.Round(ring.BoundingBox.Min.Y, 6);

    private static Result Nest(
        int solver,
        List<List<nest_sheets>> branches,
        List<nest_geo> parts,
        PartOrder order = PartOrder.Off
    )
    {
        int batches = OpenNestCore.NestJob.BatchRanges(parts, out int[] batch, out _);
        List<nest_sheets> sheets = nest_sheets.for_nest(
            branches,
            parts,
            batches,
            order == PartOrder.Strict
        );
        nest_geo geo;

        if (parts.Count == 1)
            geo = parts[0];
        else
            geo = nest_geo.Merge(parts);

        if (batches < 2)
            batch = null;

        Result result = new Result { Parts = geo };
        List<List<Transform>> moves;
        List<List<int>> ids;

        if (solver == NFP)
        {
            rhino_example nest = new rhino_example(
                sheets,
                geo,
                batch,
                new List<double> { 4, 0, 1, 0, 1, 0.1, 10, 10, 0 },
                1
            )
            {
                InputOrder = (int)order,
                FewerSheets = false,
            };
            nest.static_solver(ref geo);
            result.Sheets = nest.output_sheets;
            result.Counted = nest.SheetsCounted;
            moves = nest.output_transforms;
            ids = nest.output_polygon_sheet_ids;
        }
        else
        {
            SheetRun run;

            if (solver == COLLISION)
            {
                NpRun c = new NpRun();
                c.SetParameters(new List<double> { 4, 1, 1 }, 300);
                run = c;
            }
            else
            {
                NcRun c = new NcRun();
                c.SetParameters(1, 4, 1, 1, true, false, false, true, order);
                run = c;
            }

            run.FewerSheets = false;
            run.Setup(sheets, geo, batch, Math.Max(1, batches));
            run.Solve();
            run.Assemble();
            result.Sheets = run.output_sheets;
            result.Counted = run.SheetsCounted;
            moves = run.output_transforms;
            ids = run.output_polygon_sheet_ids;
        }

        for (int g = 0; g < moves.Count; g++)
        for (int k = 0; k < moves[g].Count; k++)
            result.Copies.Add((g, ids[g][k], moves[g][k]));

        return result;
    }

    private static Result Nest(
        int solver,
        nest_sheets sheets,
        nest_geo parts,
        PartOrder order = PartOrder.Off
    ) =>
        Nest(
            solver,
            new List<List<nest_sheets>> { new List<nest_sheets> { sheets } },
            new List<nest_geo> { parts },
            order
        );

    private static bool Overlap(BoundingBox a, BoundingBox b, double e) =>
        a.Min.X < b.Max.X - e
        && b.Min.X < a.Max.X - e
        && a.Min.Y < b.Max.Y - e
        && b.Min.Y < a.Max.Y - e;

    // Sheets lie clear of each other, and every part, moved by its transform, inside the sheet its
    // id names and beside the holes.
    private static string Fault(Result r)
    {
        double size = r.Sheets.Max(s =>
                Math.Max(Math.Abs(s[0].BoundingBox.Max.X), s[0].BoundingBox.Diagonal.Length)
            ),
            e = 1e-3 + 1e-9 * size;

        for (int a = 0; a < r.Sheets.Count; a++)
        for (int b = 0; b < a; b++)
            if (Overlap(r.Sheets[a][0].BoundingBox, r.Sheets[b][0].BoundingBox, 1e-6 + 1e-9 * size))
                return "sheets " + b + " and " + a + " overlap: " + r.Places;

        foreach ((int Part, int Sheet, Transform Move) copy in r.Copies.Where(c => c.Sheet >= 0))
        {
            if (copy.Sheet >= r.Sheets.Count)
                return "sheet id " + copy.Sheet + " of " + r.Sheets.Count;

            Polyline moved = new Polyline(r.Parts.boundary_sorted[copy.Part][0].Item2);
            moved.Transform(copy.Move);
            BoundingBox part = moved.BoundingBox;
            BoundingBox sheet = r.Sheets[copy.Sheet][0].BoundingBox;

            if (
                part.Min.X < sheet.Min.X - e
                || part.Min.Y < sheet.Min.Y - e
                || part.Max.X > sheet.Max.X + e
                || part.Max.Y > sheet.Max.Y + e
            )
                return "part "
                    + copy.Part
                    + " is not on sheet "
                    + copy.Sheet
                    + ": "
                    + At(moved)
                    + " and "
                    + At(r.Sheets[copy.Sheet][0]);

            if (r.Sheets[copy.Sheet].Skip(1).Any(hole => Overlap(part, hole.BoundingBox, e)))
                return "part " + copy.Part + " lies on a hole of sheet " + copy.Sheet;
        }

        return null;
    }

    private static bool Say(string what, bool ok)
    {
        if (!ok)
            Console.WriteLine("  FAIL " + what);

        return ok;
    }

    // One part to a sheet, so every part needs its own.
    public static bool MoreThanHundred()
    {
        bool ok = true;

        for (int solver = 0; solver < 3; solver++)
        {
            Result before = Nest(
                solver,
                new nest_sheets(All(Sheet(0, 0, 100, 100)), Gap(10), Rows(), 100),
                Parts(new double[] { 60, 60, 130 })
            );
            Result r = Nest(
                solver,
                nest_sheets.as_many_as_needed(All(Sheet(0, 0, 100, 100)), Gap(10), Rows()),
                Parts(new double[] { 60, 60, 130 })
            );
            Console.WriteLine(
                Names[solver]
                    + ": 130 parts, with 100 sheets "
                    + before.LeftOut
                    + " left out, with an empty input "
                    + r.LeftOut
                    + " on "
                    + r.Used
                    + " sheets"
            );
            ok &= Say(
                Names[solver] + " " + Fault(r),
                before.LeftOut == 30
                    && r.LeftOut == 0
                    && r.Used == 130
                    && r.Sheets.Count == 130
                    && Fault(r) == null
                    && r.Message == null
            );
        }

        return ok;
    }

    // The component gives out every sheet once. The nest is the one that 100 sheets gave, and lies
    // at the same place.
    public static bool SameAsHundred()
    {
        bool ok = true;
        (string Name, Func<List<List<Polyline>>> Sheets, List<int> Rows, double[][] Parts)[] jobs =
            new (string Name, Func<List<List<Polyline>>> Sheets, List<int> Rows, double[][] Parts)[]
            {
                (
                    "5 sheets",
                    () => All(Sheet(200, -50, 300, 200)),
                    Rows(),
                    new[] { new double[] { 140, 90, 14 }, new double[] { 60, 45, 20 } }
                ),
                (
                    "rows",
                    () => All(Sheet(0, 0, 300, 200)),
                    Rows(2, 3),
                    new[] { new double[] { 160, 110, 6 } }
                ),
                (
                    "two different sheets",
                    () => All(Sheet(0, 0, 300, 200), Sheet(900, 400, 200, 150)),
                    Rows(),
                    new[] { new double[] { 170, 120, 6 }, new double[] { 60, 45, 10 } }
                ),
            };

        foreach (
            (
                string Name,
                Func<List<List<Polyline>>> Sheets,
                List<int> Rows,
                double[][] Parts
            ) job in jobs
        )
        {
            nest_sheets one = nest_sheets.as_many_as_needed(job.Sheets(), Gap(10), job.Rows);
            nest_sheets hundred = new nest_sheets(job.Sheets(), Gap(10), job.Rows, 100);
            string shown = string.Join(" ", one.sheets.Select(s => At(s[0])));
            ok &= Say(
                job.Name + ": shown at " + shown,
                one.sheets.Length == job.Sheets().Count
                    && shown
                        == string.Join(
                            " ",
                            hundred.sheets.Take(one.sheets.Length).Select(s => At(s[0]))
                        )
            );

            for (int solver = 0; solver < 3; solver++)
            {
                Result old = Nest(solver, hundred, Parts(job.Parts));
                Result now = Nest(solver, one, Parts(job.Parts));
                // its time limit ends it anywhere
                bool same;

                if (solver == CONSTRUCTIVE)
                    same = now.Used == old.Used;
                else
                    same = now.Layout == old.Layout;

                ok &= Say(
                    Names[solver] + ", " + job.Name + ": " + now.Places + " | " + old.Places,
                    same && now.LeftOut == 0 && now.Places == old.Places && Fault(now) == null
                );
            }
        }

        return ok;
    }

    public static bool TypedLimit()
    {
        bool ok = true;

        for (int solver = 0; solver < 3; solver++)
        {
            Result r = Nest(
                solver,
                new nest_sheets(All(Sheet(0, 0, 100, 100)), Gap(10), Rows(), 3),
                Parts(new double[] { 60, 60, 10 })
            );
            ok &= Say(
                Names[solver] + ": " + r.LeftOut + " left out. " + r.Message,
                r.LeftOut == 7
                    && r.Used == 3
                    && r.Message.StartsWith("7 of 10")
                    && r.Message.Contains("empty")
            );
            r = Nest(
                solver,
                nest_sheets.as_many_as_needed(All(Sheet(0, 0, 100, 100)), Gap(10), Rows()),
                Parts(new double[] { 60, 60, 10 }, new double[] { 400, 300, 1 })
            );
            ok &= Say(
                Names[solver] + ": too large. " + r.Message,
                r.LeftOut == 1
                    && r.Message.StartsWith("1 of 11")
                    && !r.Message.Contains("empty to get")
                    && Fault(r) == null
            );
        }

        return ok;
    }

    public static bool OffcutsFirst()
    {
        bool ok = true;

        for (int solver = 0; solver < 3; solver++)
        {
            nest_sheets sheets = nest_sheets.as_many_as_needed(
                All(Sheet(500, 0, 100, 100)),
                Gap(10),
                Rows()
            );
            sheets.put_offcuts_first(All(Sheet(0, 0, 70, 65), Sheet(0, 0, 66, 70)), 10);
            Result r = Nest(solver, sheets, Parts(new double[] { 60, 60, 120 }));
            ok &= Say(
                Names[solver] + ": " + r.LeftOut + " left out, " + r.Used + " used. " + Fault(r),
                sheets.sheets.Length == 3
                    && r.LeftOut == 0
                    && r.Used == 120
                    && Fault(r) == null
                    && r.Sheets.Count(s => s[0].BoundingBox.Max.X < 500) == 2
                    && r.Sheets[0][0].BoundingBox.Diagonal.X < 71
                    && r.Sheets[1][0].BoundingBox.Diagonal.X < 71
            );
        }

        return ok;
    }

    // No sheet on another one, every part on its sheet, copies one gap apart.
    public static bool Places()
    {
        bool ok = true;
        double[][] few = { new double[] { 60, 60, 7 } };
        nest_sheets Auto(
            List<List<Polyline>> sheets,
            List<double> gap,
            List<int> rows = null,
            bool drawn = false
        ) => nest_sheets.as_many_as_needed(sheets, gap, rows ?? Rows(), drawn);
        void Check(
            string name,
            double gap,
            Func<List<List<nest_sheets>>> branches,
            Func<List<nest_geo>> parts,
            Func<Result, bool> also = null
        )
        {
            for (int solver = 0; solver < 3; solver++)
            {
                Result r = Nest(solver, branches(), parts());
                string fault =
                    Fault(r)
                    ?? (
                        r.LeftOut > 0 ? r.LeftOut + " left out"
                        : also != null && !also(r) ? "at " + r.Places
                        : null
                    );
                List<BoundingBox> x = r
                    .Sheets.Select(s => s[0].BoundingBox)
                    .OrderBy(b => b.Min.X)
                    .ToList();

                if (fault == null && !double.IsNaN(gap))
                    for (int i = 1; i < x.Count; i++)
                        if (
                            Math.Abs(x[i].Min.X - x[i - 1].Max.X - gap)
                            > 1e-6 + 1e-9 * Math.Abs(x[i].Max.X)
                        )
                            fault = "distance " + (x[i].Min.X - x[i - 1].Max.X);

                ok &= Say(Names[solver] + ", " + name + ": " + fault, fault == null);
            }
        }
        List<List<nest_sheets>> One(params nest_sheets[] sheets) =>
            new List<List<nest_sheets>> { sheets.ToList() };
        List<List<nest_sheets>> Each(params nest_sheets[] sheets) =>
            sheets.Select(s => new List<nest_sheets> { s }).ToList();
        List<nest_geo> Few() => new List<nest_geo> { Parts(few) };
        List<nest_geo> Two() => new List<nest_geo> { Parts(few), Parts(few) };

        Check("gap 0", 0, () => One(Auto(All(Sheet(0, 0, 100, 100)), Gap(0))), Few);
        Check("negative gap", 0, () => One(Auto(All(Sheet(0, 0, 100, 100)), Gap(-20))), Few);
        Check("no gap given", 1, () => One(Auto(All(Sheet(0, 0, 100, 100)), Gap())), Few);
        Check(
            "far from the origin",
            5,
            () => One(Auto(All(Sheet(2e6, -3e6, 100, 100)), Gap(5))),
            Few
        );
        Check(
            "a hole",
            5,
            () => One(Auto(All(Sheet(0, 0, 150, 100, Box(90, 20, 40, 40))), Gap(5))),
            Few
        );
        Check(
            "different sizes",
            5,
            () => One(Auto(All(Sheet(0, 0, 100, 100), Sheet(300, 0, 70, 130)), Gap(5))),
            Few
        );
        Check(
            "different sizes in rows of one",
            double.NaN,
            () => One(Auto(All(Sheet(0, 0, 100, 62), Sheet(300, 0, 70, 260)), Gap(5), Rows(1))),
            () => new List<nest_geo> { Parts(new double[] { 60, 60, 20 }) }
        );
        Check(
            "as drawn, the first one is not at the left",
            double.NaN,
            () =>
                One(
                    Auto(
                        All(
                            Sheet(500, 0, 100, 100),
                            Sheet(0, 40, 80, 80),
                            Sheet(250, -300, 90, 90)
                        ),
                        Gap(5),
                        null,
                        true
                    )
                ),
            Few,
            r => r.Places.StartsWith("500,0 0,40 250,-300 605,0 ")
        );
        Check(
            "two Sheets components side by side",
            double.NaN,
            () =>
                One(
                    Auto(All(Sheet(0, 0, 100, 100)), Gap(5)),
                    Auto(All(Sheet(150, 0, 100, 100)), Gap(5))
                ),
            Few
        );
        Check(
            "beside sheets that are counted",
            double.NaN,
            () =>
                One(
                    new nest_sheets(All(Sheet(120, 0, 100, 100)), Gap(5), Rows(), 2),
                    Auto(All(Sheet(0, 0, 100, 100)), Gap(5))
                ),
            Few
        );
        Check(
            "batches side by side",
            5,
            () =>
                Each(
                    Auto(All(Sheet(0, 0, 100, 100)), Gap(5)),
                    Auto(All(Sheet(105, 0, 100, 100)), Gap(5))
                ),
            Two
        );
        Check(
            "batches with the same sheet",
            double.NaN,
            () =>
                Each(
                    Auto(All(Sheet(0, 0, 100, 100)), Gap(5)),
                    Auto(All(Sheet(0, 0, 100, 100)), Gap(5))
                ),
            Two
        );
        Check(
            "batches below each other stay in their rows",
            double.NaN,
            () =>
                Each(
                    Auto(All(Sheet(0, 0, 100, 100)), Gap(5)),
                    Auto(All(Sheet(0, -200, 100, 100)), Gap(5))
                ),
            Two,
            r =>
                r.Sheets.All(s => s[0].BoundingBox.Min.Y == 0 || s[0].BoundingBox.Min.Y == -200)
                && r.Sheets.Count == 14
                && r.Sheets.Max(s => s[0].BoundingBox.Max.X) == 730
        );
        nest_sheets.offset_ring = SheetMarginTest.CoreOffset;
        nest_sheets Smaller(nest_sheets sheets)
        {
            sheets.offset_sheet_boundary(8);
            return sheets;
        }
        Check(
            "batches with a margin, one set of sheets each",
            double.NaN,
            () =>
                Each(
                    Smaller(Auto(All(Sheet(0, 0, 100, 100)), Gap(5))),
                    Smaller(Auto(All(Sheet(0, 0, 100, 100)), Gap(5)))
                ),
            Two
        );
        Check(
            "batches with a margin that share one sheet",
            double.NaN,
            () => One(Smaller(Auto(All(Sheet(0, 0, 100, 100)), Gap(5)))),
            Two,
            r => r.Sheets.Count == 14
        );
        Check(
            "batches that share one sheet",
            double.NaN,
            () => One(Auto(All(Sheet(0, 0, 100, 100)), Gap(5))),
            Two,
            r => r.Sheets.Count == 14
        );

        return ok;
    }

    // A change of Copies, Gap or Rows shows neither in the outlines nor in their number.
    public static bool Watched()
    {
        string Key(nest_sheets s) => string.Join(" ", s.pattern_numbers());
        nest_sheets Auto(double gap, params int[] rows) =>
            nest_sheets.as_many_as_needed(All(Sheet(0, 0, 100, 100)), Gap(gap), Rows(rows));

        return new[]
            {
                Key(new nest_sheets(All(Sheet(0, 0, 100, 100)), Gap(5), Rows(), 1)),
                Key(Auto(5)),
                Key(Auto(6)),
                Key(Auto(5, 2)),
            }
                .Distinct()
                .Count() == 4
            && Key(Auto(5)) == Key(Auto(5));
    }

    // Strict order: never short of sheets either.
    public static bool Strict()
    {
        bool ok = true;

        foreach (int solver in new[] { NFP, CONSTRUCTIVE })
        {
            Result r = Nest(
                solver,
                nest_sheets.as_many_as_needed(All(Sheet(0, 0, 100, 100)), Gap(5), Rows()),
                Parts(
                    Enumerable
                        .Range(0, 120)
                        .Select(i =>
                            i % 2 == 0 ? new double[] { 95, 95, 1 } : new double[] { 30, 30, 1 }
                        )
                        .ToArray()
                ),
                PartOrder.Strict
            );
            ok &= Say(
                Names[solver] + ": " + r.LeftOut + " left out, " + r.Used + " used, " + Fault(r),
                r.LeftOut == 0
                    && r.Used == 120
                    && Fault(r) == null
                    && r.Copies.Zip(r.Copies.Skip(1), (a, b) => a.Sheet <= b.Sheet).All(x => x)
            );
        }

        return ok;
    }
}
