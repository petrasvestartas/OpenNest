using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Runtime.CompilerServices;
using Rhino.Geometry;

internal static class Program
{
    private static int Main(string[] args)
    {
        string examples;

        if (args.Length > 0 && !args[0].StartsWith("--"))
            examples = args[0];
        else
            examples = Path.Combine(Directory.GetCurrentDirectory(), "docs", "components", "files");

        // Load the plug-in as Grasshopper does with COFF loading: from memory, so it has no folder
        // of its own.
        string plugin = Path.Combine(AppContext.BaseDirectory, "plugin", "opennest_2.gha");
        Assembly loaded = null;
        AppDomain.CurrentDomain.AssemblyResolve += (s, e) =>
            new AssemblyName(e.Name).Name == "opennest_2"
                ? loaded ??= Assembly.Load(File.ReadAllBytes(plugin))
                : null;

        return RunAll(examples, plugin);
    }

    [MethodImpl(MethodImplOptions.NoInlining)] // needs the resolver above
    private static int RunAll(string examples, string plugin)
    {
        string older = Path.Combine(
            Directory.GetCurrentDirectory(),
            "tools",
            "plugin_test",
            "older_files"
        );
        string list = Path.Combine(older, "..", "compat.txt");
        CompatTest.UseStub();

        if (Environment.GetCommandLineArgs().Contains("--write"))
        {
            CompatTest.Write(list);
            return 0;
        }

        int failed = 0;
        void Test(string name, Func<bool> run)
        {
            bool ok;

            try
            {
                ok = run();
            }
            catch (Exception e)
            {
                Console.WriteLine(e);
                ok = false;
            }

            Console.WriteLine((ok ? "ok    " : "FAIL  ") + name);

            if (!ok)
                failed++;
        }
        Test("inputs of older definitions", () => SavedInputsTest.Run(examples, older));
        Test(
            "Nest Report of older definitions: opens without messages, with the new inputs and output",
            () => SavedInputsTest.NestReport(examples, older)
        );
        Test(
            "Input Order: True and False of older definitions",
            () => PartOrderTest.SavedInputs(examples)
        );
        Test("Input Order: Booleans, numbers and words on the wire", PartOrderTest.Wires);
        Test("Input Order: option lines", PartOrderTest.OptionLines);
        // before the next one, which loads it
        Test("library missing: the reason is shown", () => SolverLibraryTest.Missing());
        Test("library found although loaded from memory", () => SolverLibraryTest.Found(plugin));
        Test("every declared function is in its library", () => NativeFunctionsTest.Run(plugin));
        Test("parts left out are counted", SolverLibraryTest.LeftOut);
        Test("only sheets with parts are in the output", MixedSheetsTest.Run);
        Test("tidy finish: parts stay on their sheets and in their box", TidyTest.Run);
        Test("tidy finish: Stop ends a running finish", TidyTest.StopEndsFinish);
        Test("Element Holes Off: the finish leaves them empty", TidyTest.HolesStayEmpty);
        Test("Input Order Strict: sheet numbers never fall", PartOrderTest.StrictSheets);
        Test(
            "items left out are named",
            () =>
            {
                nest_rhino_lib.input_report report = new nest_rhino_lib.input_report();
                report.used();
                bool quiet = report.text("curves were") == null;
                report.left_out("{0} 1", "empty");
                return quiet
                    && report.text("curves were") == "1 of 2 curves were left out: {0} 1 (empty).";
            }
        );
        Test(
            "Copies and Rotations of a flat list: one value per part",
            () =>
            {
                string Read(params int[] values) // plate, its hole, disc, ring, its hole
                {
                    List<int> each = nest_rhino_lib.nest_geo_util.per_part(
                        values.ToList(),
                        new[] { false, true, false, false, true },
                        7
                    );
                    if (each == null)
                        return "per outline";

                    return string.Join(" ", each);
                }
                return Read() == "7 0 7 7 0"
                    && Read(4) == "4 0 4 4 0"
                    && Read(4, 1) == "4 0 1 4 0"
                    && Read(1, 2, 3) == "1 0 2 3 0"
                    && Read(1, 2, 3, 4) == "1 0 2 3 0"
                    && Read(1, 9, 2, 3, 9) == "per outline"
                    && Read(4, 4, 4, 4, 4) == "4 0 4 4 0";
            }
        );
        Test(
            "Outlines: files in mm and inch keep their tolerance, coarse ones in metres get a finer one",
            () =>
            {
                double Mm(double file, double millimeter) =>
                    nest_rhino_lib.outline_input.sampling_tolerance(file, millimeter) / millimeter;
                return Mm(0.01, 1) == 0.01
                    && Mm(0.001, 1) == 0.001
                    && Math.Abs(Mm(0.001, 1 / 25.4) - 0.0254) < 1e-12 // the templates of Rhino
                    && Math.Abs(Mm(0.001, 0.001) - 0.0254) < 1e-12
                    && Math.Abs(Mm(0.01, 0.001) - 0.0254) < 1e-12;
            }
        );
        Test(
            "Geometry (Rhino): no curve of a part is lost when its curves are sorted",
            () =>
            {
                // an outline (1) around a circle with a cross: the sorting returns the circle and
                // the cross
                List<int> order = new List<int> { 2, 0 };
                nest_rhino_lib.nest_geo.add_missing(order, Enumerable.Range(0, 4));
                return string.Join(" ", order) == "2 0 1 3";
            }
        );
        Test(
            "Batches: a message only when the branches of Sheets do not fit",
            () =>
                nest_lib.NestMessages.Branches(3, 1, true) == null
                && nest_lib.NestMessages.Branches(3, 3, true) == null
                && nest_lib.NestMessages.Branches(0, 4, false) == null
                && nest_lib.NestMessages.Branches(3, 2, true).EndsWith("below.")
                && nest_lib.NestMessages.Branches(3, 2, false).EndsWith("to the right.")
                && nest_lib.NestMessages.Branches(2, 3, false).Contains("not used")
        );
        Test(
            "Offcuts: a message only when batches share them",
            () =>
                nest_lib.NestMessages.OffcutsTwice(3, 1, 0) == null
                && nest_lib.NestMessages.OffcutsTwice(3, 3, 2) == null
                && nest_lib.NestMessages.OffcutsTwice(0, 1, 2) == null
                && nest_lib.NestMessages.OffcutsTwice(3, 2, 1).Contains("2 batches")
        );
        Test(
            "Offcuts: one of each, first and to the left, the other sheets stay",
            OffcutsTest.Order
        );
        Test("Offcuts: filled before the full sheets, part by part", OffcutsTest.Constructive);
        Test(
            "Offset larger than a sheet: the sheet is not used, the others are",
            SheetMarginTest.BeforeCopies
        );
        Test("Rhino command: the rule for cut and engraved", CommandResultTest.CutRule);
        Test(
            "Rhino command: only the marked objects of the last result are replaced",
            CommandResultTest.LastRun
        );
        Test(
            "Rhino command: Rotations is a limit for all three engines, 0 = none",
            CommandResultTest.Rotations
        );
        Test("Rhino command: objects in no part are counted by kind", CommandResultTest.NoPart);
        Test("Offset below 0: the sheet grows, its holes shrink", SheetMarginTest.BelowZero);
        Test(
            "Offset larger than a sheet: counted sheets, offcuts, Copies empty",
            SheetMarginTest.FinishedList
        );
        Test(
            "No sheet can be used: the offcuts alone, once, where they lie beside the sheets",
            SheetMarginTest.OffcutsAlone
        );

        if (!Environment.GetCommandLineArgs().Contains("--quick"))
            Test(
                "Copies empty: a job for more than 100 sheets loses no part",
                AutoSheetsTest.MoreThanHundred
            );

        Test(
            "Copies empty: every sheet shown once, the nest as with 100 sheets",
            AutoSheetsTest.SameAsHundred
        );
        Test(
            "Copies given: a limit, and the message says how to get more",
            AutoSheetsTest.TypedLimit
        );
        Test("Copies empty: offcuts once and first", AutoSheetsTest.OffcutsFirst);
        Test(
            "Copies empty: no sheet on another one, parts on their sheets, copies one gap apart",
            AutoSheetsTest.Places
        );
        Test("Copies empty: strict order", AutoSheetsTest.Strict);
        Test("Copies empty: a change of Copies, Gap or Rows is seen", AutoSheetsTest.Watched);
        Test(
            "Fewer Sheets: no solver uses more sheets with it, all parts are placed",
            FewerSheetsTest.Run
        );
        Test("Grain: along the grain of the sheet in all three solvers", KerfGrainTest.Grain);
        Test(
            "Kerf: room in all three solvers, once, and a warning where the kerf is wider",
            KerfGrainTest.Kerf
        );
        Test("Kerf: outline, hole, small hole and open line", KerfGrainTest.ToolPath);
        Test(
            "Rhino command: Rotations does not count for parts with a grain",
            KerfGrainTest.CommandLimit
        );
        Test("Check: a nest without a fault, and three with one", CheckTest.Faults);
        Test(
            "Seconds 10 of older definitions is the default, not a limit",
            FewerSheetsTest.StoredSeconds
        );
        Test(
            "Keep Order: parts in the order of the input, their geometry with them",
            () =>
            {
                nest_rhino_lib.nest_geo geo = new nest_rhino_lib.nest_geo();
                // largest first, as identify_groups leaves them
                foreach (int outline in new[] { 4, 0, 2 })
                {
                    geo.boundary_sorted.Add(
                        new List<Tuple<int, Polyline, BoundingBox, Curve>>
                        {
                            Tuple.Create(outline, (Polyline)null, new BoundingBox(), (Curve)null),
                        }
                    );
                    geo.geometry_sorted.Add(new List<int> { outline, 10 + outline });
                    geo.disply_texts.Add(null);
                }
                geo.restore_input_order();
                return string.Join(" ", geo.boundary_sorted.Select(g => g[0].Item1)) == "0 2 4"
                    && string.Join(" ", geo.geometry_sorted.Select(g => g[1])) == "10 12 14";
            }
        );
        Test(
            "Label: numbers follow the input, holes not counted, also in merged geometry",
            () =>
            {
                nest_rhino_lib.nest_geo Geo(int outlines, params int[] largestFirst)
                {
                    nest_rhino_lib.nest_geo geo = new nest_rhino_lib.nest_geo();
                    foreach (int outline in largestFirst)
                    {
                        geo.boundary_sorted.Add(
                            new List<Tuple<int, Polyline, BoundingBox, Curve>>
                            {
                                Tuple.Create(
                                    outline,
                                    (Polyline)null,
                                    new BoundingBox(),
                                    (Curve)null
                                ),
                            }
                        );
                        geo.geometry_sorted.Add(new List<int> { outline });
                    }
                    for (int k = 0; k < outlines; k++)
                    {
                        geo.geometry.Add(null);
                        geo.copies.Add(1);
                    }
                    return geo;
                }
                string Say(nest_rhino_lib.nest_geo geo) => string.Join(" ", geo.numbers());
                nest_rhino_lib.nest_geo plates = Geo(5, 3, 0, 2); // outlines 1 and 4 are holes
                nest_rhino_lib.nest_geo known = Geo(2, 1, 0);
                // the outline between them was left out
                known.part_numbers.AddRange(new[] { 0, 2 });
                return Say(plates) == "2 0 1"
                    && Say(known) == "2 0"
                    && Say(
                        nest_rhino_lib.nest_geo.Merge(
                            new List<nest_rhino_lib.nest_geo> { known, plates }
                        )
                    ) == "2 0 5 3 4";
            }
        );
        Test(
            "Report: C# and C++ agree on the data, and names keep their letters",
            () =>
            {
                OpenNestCore.CoreNative.SheetReport[] sheets =
                    new OpenNestCore.CoreNative.SheetReport[1];
                int[] on = new int[2];
                double[] square =  { 0, 0, 10, 0, 10, 10, 0, 10 },
                    sheet =  { 0, 0, 100, 0, 100, 50, 0, 50 };
                double[] parts = square
                    .Concat(square.Select((v, i) => i % 2 == 0 ? v - 40 : v))
                    .ToArray(); // the second one beside the sheet
                int placed = OpenNestCore.CoreNative.on_nest_report(
                    2,
                    new[] { 1, 1 },
                    new[] { 4, 4 },
                    parts,
                    null,
                    1,
                    new[] { 1 },
                    new[] { 4 },
                    sheet,
                    -1,
                    null,
                    null,
                    sheets,
                    on,
                    out OpenNestCore.CoreNative.SheetReport total
                );
                byte[] names = System.Text.Encoding.UTF8.GetBytes("T\u00fcr\0b\0");
                byte[] text = null;
                int Fill(int size) =>
                    OpenNestCore.CoreNative.on_report_text(
                        2,
                        1,
                        sheets,
                        2,
                        new[] { 0, 1 },
                        on,
                        2,
                        names,
                        0,
                        size,
                        text
                    );
                text = new byte[-Fill(0)];
                string csv = System.Text.Encoding.UTF8.GetString(text, 0, Fill(text.Length));
                return placed == 1
                    && on[0] == 0
                    && on[1] == -1
                    && sheets[0].part_area == 100
                    && sheets[0].parts == 1
                    && sheets[0].starts == 1
                    && total.cut_length == 40
                    && sheets[0].free_width == 90
                    && sheets[0].free_height == 50
                    && csv.Contains("\r\n0,100,50,1,2.0,90,50,40,1\r\n")
                    && csv.EndsWith("T\u00fcr,0,1\r\nb,left out,1\r\n");
            }
        );
        Test(
            "Label: transforms go to the copies of their part, others are refused; a wrong number of names is told",
            () =>
            {
                List<OpenNestCore.PartLabels.Part> parts = new[] { 2, 0, 1 }
                    .Select(
                        (copies, i) =>
                            new OpenNestCore.PartLabels.Part { Copies = copies, Number = i }
                    )
                    .ToList();
                List<Transform> moves = new[] { 5.0, 6.0, 7.0 }
                    .Select(x =>
                    {
                        Transform t = new Transform(1.0);
                        t.M03 = x;
                        return t;
                    })
                    .ToList();
                List<List<Transform>> split = OpenNestCore.PartLabels.Split(parts, moves);
                return string.Join("|", split.Select(p => string.Join(" ", p.Select(t => t.M03))))
                        == "5 6||7"
                    && OpenNestCore.PartLabels.Split(parts, moves.Take(2).ToList()) == null
                    && OpenNestCore.PartLabels.NamesNote(parts, new[] { "a", "b", "c" }) == null
                    && OpenNestCore.PartLabels.NamesNote(parts, new[] { "a" }) == null
                    && OpenNestCore
                        .PartLabels.NamesNote(parts, new[] { "a", "b" })
                        .Contains("repeat")
                    && OpenNestCore.PartLabels.NamesNote(parts, new string[4]).Contains("not used");
            }
        );
        Test(
            "boundary of a surface: missing, doubled and open edges are found",
            () =>
            {
                // a frame: vertices 0-3 the outline, 4-7 the hole
                List<(int, int, double)> frame = new List<(int, int, double)>
                {
                    (0, 1, 17),
                    (1, 2, 4),
                    (2, 3, 17),
                    (3, 0, 4),
                    (4, 5, 15),
                    (5, 6, 3),
                    (6, 7, 15),
                    (7, 4, 3),
                };
                List<(double, bool)> good = new List<(double, bool)> { (42, true), (36, true) };
                string Say(List<(int, int, double)> edges, params (double, bool)[] loops) =>
                    OpenNestCore.boundary_check.problem(edges, loops, 0.002);
                List<(int, int, double)> doubled = frame.ToList();
                doubled[7] = doubled[0]; // one edge twice, another one missing
                List<(int, int, double)> shuffled = frame.AsEnumerable().Reverse().ToList();
                List<(int, int, double)> touching = new List<(int, int, double)>
                {
                    (0, 1, 3),
                    (1, 2, 3),
                    (2, 0, 3),
                    (0, 3, 1),
                    (3, 4, 1),
                    (4, 0, 1),
                };
                // the outline twice instead of the hole
                // a circle
                return OpenNestCore.boundary_check.problem(frame, good, 0.002) == null
                    && Say(shuffled, (36, true), (42, true)) == null
                    && Say(doubled, (42, true), (36, true)) != null // the defect of version 2.98
                    && Say(frame, (42, true)) != null // the hole is missing
                    && Say(frame, (42, true), (42, true)) != null
                    && Say(frame, (42, true), (36, false)) != null
                    && Say(new List<(int, int, double)> { (0, 0, 5) }, (5, true)) == null
                    && Say(touching, (12, true)) == null
                    && Say(touching, (9, true), (3, true)) == null;
            }
        );
        Test("nothing that others rely on is gone (compat.txt)", () => CompatTest.List(list));
        Test("signatures of older versions", CompatTest.Signatures);

        foreach (string version in new[] { "2.12", "2.96" })
            Test(
                "components saved by version " + version + " open and compute",
                () => CompatTest.Archive(Path.Combine(older, "components_" + version + ".xml"))
            );

        foreach (
            string guid in new[]
            {
                "55F51CCA-4E86-4498-8FCE-38ABBE131C8C",
                "B3D9F2A7-5C41-4E8A-9D6B-2A0F1C3E4D58",
                "7B25F695-9C08-4F48-8B9C-872A720628D1",
            }
        )
            Test("computed once by code: result", () => CompatTest.Once(guid));

        Test(
            "OpenNest1: a stored Reset does not stop the solve, the button clears",
            () => CompatTest.Reset("30400898-3A5A-434F-A703-864B9309D79E")
        );

        return failed;
    }
}
