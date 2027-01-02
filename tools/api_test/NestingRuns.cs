using System;
using System.Diagnostics;
using System.Linq;
using System.Threading;
using System.Threading.Tasks;
using opennest_2;
using OpenNestCore;

// Nests with OpenNestCore.Nesting and all solvers; nesting_test.py checks the layouts.
internal static class NestingRuns
{
    private static readonly Solver[] Solvers =
    {
        Solver.OpenNest,
        Solver.Collision,
        Solver.Constructive,
    };
    private static readonly double[] Plate = { 0, 0, 300, 0, 300, 200, 0, 200 };
    private static readonly double[] Window = { 50, 40, 250, 40, 250, 160, 50, 160 };
    private static readonly double[] Triangle = { 0, 0, 120, 0, 0, 90 };
    private static readonly double[] Ell = { 10, 10, 110, 10, 110, 40, 40, 40, 40, 130, 10, 130 };
    private static readonly double[] Strip = { 0, 0, 180, 0, 180, 25, 0, 25 };

    public static object Run() =>
        new
        {
            layouts = Solvers
                .SelectMany(solver =>
                    new[]
                    {
                        Layout(solver, "plain", n => { }),
                        Layout(
                            solver,
                            "spacing",
                            n =>
                            {
                                n.Spacing = 4;
                                n.Margin = 6;
                            }
                        ),
                        Layout(
                            solver,
                            "quarter turns",
                            n =>
                            {
                                n.Rotations = 4;
                                n.Spacing = 2;
                            }
                        ),
                        Layout(solver, "no holes", n => n.UseHoles = false),
                        Layout(solver, "as needed", n => n.Spacing = 3, counted: false),
                        Layout(
                            solver,
                            "kerf",
                            n =>
                            {
                                n.Kerf = 3;
                                n.Rotations = 4;
                            }
                        ),
                        Layout(
                            solver,
                            "grain",
                            n =>
                            {
                                n.Kerf = 2;
                                n.Spacing = 4;
                                n.Grain(1, 30, true);
                                n.Grain(2, 90);
                                n.SheetGrain(0, 90);
                                n.SheetGrain(1, 90);
                            }
                        ),
                    }
                )
                .Concat(
                    new[] { Solver.OpenNest, Solver.Constructive }.SelectMany(solver =>
                        new[]
                        {
                            Layout(solver, "loose", n => n.Order = PartOrder.Loose),
                            Layout(solver, "strict", n => n.Order = PartOrder.Strict),
                        }
                    )
                )
                .Append(
                    Layout(
                        Solver.Constructive,
                        "mirror",
                        n =>
                        {
                            n.Mirror = true;
                            n.Tidy = false;
                        }
                    )
                )
                .ToList(),
            stopped = Solvers.Select(s => Stopped(s)).ToList(),
            too_small = Solvers
                .SelectMany(s => new[] { TooSmall(s, true), TooSmall(s, false) })
                .ToList(),
            faults = Faults(),
            unroll = UnrollRuns.Run(),
            mesh_unroll = MeshUnrollRuns.Run(),
        };

    // counted: the offcut once and 5 sheets, otherwise the offcut once and both sheets as often as
    // needed, drawn at the same place.
    private static Nesting Job(bool counted = true)
    {
        Nesting nest = new Nesting { Seconds = 1, Rounds = 200 };
        nest.AddSheet(
            new double[] { 100, 50, 500, 50, 500, 250, 250, 250, 250, 450, 100, 450 },
            copies: 1
        ); // an offcut
        nest.AddSheet(
            new double[] { 1000, 0, 1600, 0, 1600, 400, 1000, 400 },
            new[] { new double[] { 1500, 300, 1560, 300, 1560, 360, 1500, 360 } },
            copies: counted ? 5 : 0
        );

        if (!counted)
            nest.AddSheet(new double[] { 1000, 0, 1400, 0, 1400, 300, 1000, 300 });

        nest.AddPart(Plate, new[] { Window }, copies: 3, rotations: 2);
        nest.AddPart(Triangle, copies: 9);
        nest.AddPart(Ell, copies: 6);
        // closed, not turned
        nest.AddPart(Strip.Concat(new double[] { 0, 0 }).ToArray(), copies: 4, rotations: 1);

        return nest;
    }

    private static object Layout(
        Solver solver,
        string name,
        Action<Nesting> set,
        bool counted = true
    )
    {
        Nesting nest = Job(counted);
        set(nest);
        NestingResult result = nest.Solve(solver);
        CoreNative.SheetReport total = new CoreNative.SheetReport();
        CheckCuts check = result.Check();
        CoreNative.SheetReport[] sheets = result.Report(out total);

        return new
        {
            solver = solver.ToString(),
            name,
            counted,
            sheets = result.Sheets,
            spacing = nest.Spacing,
            margin = nest.Margin,
            kerf = nest.Kerf,
            messages = result.Messages,
            rotations = nest.Rotations,
            order = (int)nest.Order,
            holes = nest.UseHoles,
            overlaps = result.Overlaps,
            placed = result.Placed,
            used = result.SheetsUsed,
            parts = result
                .Parts.Select(p => new
                {
                    part = p.Part,
                    copy = p.Copy,
                    sheet = p.Sheet,
                    angle = p.Angle,
                    mirrored = p.Mirrored,
                    outline = p.Apply(new[] { Plate, Triangle, Ell, Strip }[p.Part]),
                    hole = p.Part == 0 ? p.Apply(Window) : null,
                })
                .ToList(),
            rests = result.Rests(gap: 5),
            cut = result.CutLines(),
            part_area = total.part_area,
            cut_length = total.cut_length,
            on_sheet = sheets.Select(s => s.parts).ToList(),
            check = check
                .Run()
                .Select(f => new
                {
                    kind = f.Kind.ToString(),
                    level = f.Level,
                    part = f.Part,
                    text = f.Text,
                })
                .ToList(),
            checked_text = check.Summary,
            csv = result.ReportText(true, new[] { "Plätte", "b", "c", "d" }),
        };
    }

    // Sheets 0 and 2 cannot be used with this margin: too small, and a hole that cannot be grown.
    private static object TooSmall(Solver solver, bool counted)
    {
        double[] Box(double x, double w, double h) =>
            new double[] { x, 0, x + w, 0, x + w, h, x, h };
        Nesting nest = new Nesting
        {
            Seconds = 1,
            Rounds = 200,
            Spacing = 4,
            Margin = 20,
        };
        nest.AddSheet(Box(0, 30, 30), copies: counted ? 1 : 0);
        nest.AddSheet(Box(100, 400, 300));
        nest.AddSheet(
            Box(600, 600, 400),
            new[] { new double[] { 700, 100, 710, 100, 720, 100 } },
            copies: counted ? 1 : 0
        );
        nest.AddSheet(Box(1300, 400, 300), copies: counted ? 1 : 0);
        nest.AddPart(Plate, copies: counted ? 2 : 4);
        nest.AddPart(Strip, copies: 2);
        NestingResult result = nest.Solve(solver);

        return new
        {
            solver = solver.ToString(),
            counted,
            not_used = result.NotUsed,
            sheets = result.Sheets.Select(s => s[0]).ToList(),
            on = result.Parts.Select(p => p.Sheet).ToList(),
            outlines = result.Parts.Select(p => p.Apply(new[] { Plate, Strip }[p.Part])).ToList(),
        };
    }

    // A solve that would take minutes, stopped after half a second. On a busy computer the first
    // layout can take longer: then again with twice the wait, up to 8 seconds.
    private static object Stopped(Solver solver, int wait = 500)
    {
        Nesting nest = Job();
        nest.Seconds = 300;
        nest.Rounds = 100000000;
        nest.Generations = 100000000;

        for (int i = 0; i < 40; i++)
            nest.AddPart(new double[] { 0, 0, 40 + i, 0, 40, 30 + i, 7, 25 }, copies: 2);

        for (int i = 0; i < 6; i++)
            nest.AddSheet(new double[] { 0, 0, 600, 0, 600, 400, 0, 400 }, copies: 1);

        Stopwatch clock = Stopwatch.StartNew();
        Task<NestingResult> solve = Task.Run(() => nest.Solve(solver));
        Thread.Sleep(wait);
        string busy = "";

        try
        {
            Job().Solve(solver);
        }
        catch (InvalidOperationException e)
        {
            busy = e.Message;
        }

        nest.Stop();
        bool ended = solve.Wait(60000);

        if (ended && solve.Result.Placed == 0 && wait < 8000)
            return Stopped(solver, 2 * wait);

        return new
        {
            solver = solver.ToString(),
            ended,
            seconds = clock.Elapsed.TotalSeconds,
            placed = ended ? solve.Result.Placed : -1,
            busy,
        };
    }

    private static object Faults()
    {
        string Say(Action act)
        {
            try
            {
                act();
                return "";
            }
            catch (Exception e)
            {
                return e.GetType().Name + ": " + e.Message;
            }
        }
        Nesting small = new Nesting { Margin = 50 };
        small.AddSheet(new double[] { 0, 0, 80, 0, 80, 80, 0, 80 });
        small.AddPart(Triangle);

        return new[]
        {
            Say(() => new Nesting().Solve(Solver.Collision)),
            Say(() => new Nesting().AddPart(new double[] { 0, 0, 1, 1 })),
            Say(() =>
            {
                Nesting n = Job();
                n.Order = PartOrder.Loose;
                n.Solve(Solver.Collision);
            }),
            Say(() => small.Solve(Solver.Constructive)),
        };
    }
}
